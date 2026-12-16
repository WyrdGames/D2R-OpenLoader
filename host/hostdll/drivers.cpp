// PRIVATE. Frame, UI and session drivers on manifest-named sites, through the public host hook API.

#include "game_symbols.hpp"
#include "host_internal.hpp"
#include "render_audio_aspect.hpp"
#include "vfs_read.hpp"

#include "openloader/patching/patching.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <mutex>

extern "C" {
void* olp_site_originals[olp::host::kSiteCount] = {};
void olp_site_stub_frame(void);
void olp_site_stub_ui(void);
void olp_site_stub_create(void);
void olp_site_stub_destroy(void);
}

namespace olp::host {
namespace {

std::atomic<bool> g_active{false};
std::atomic<bool> g_identityLogged{false};

using UiMessagePostFn = void (*)(void* message);
void* g_origUiMessagePost = nullptr;
uint8_t* g_uiMessagePostTarget = nullptr;
uint64_t g_uiMessagePostRva = 0;
uint8_t g_uiMessagePostSnapshot[16]{};
bool g_uiMessagePostInstalled = false;
bool g_uiMessagePostWasInstalled = false;

using IsTownLevelFn = int32_t (*)(int32_t levelId);
std::atomic<void*> g_origIsTownLevel{nullptr};
std::atomic<void*> g_isTownLevelTargetFallback{nullptr};
std::atomic<ol_is_custom_town_level_cb> g_isCustomTownLevelCb{nullptr};
std::atomic<uint32_t> g_townLevelActiveCalls{0};
uint8_t* g_isTownLevelTarget = nullptr;
uint64_t g_isTownLevelRva = 0;
uint8_t g_isTownLevelSnapshot[16]{};
bool g_isTownLevelInstalled = false;
bool g_isTownLevelWasInstalled = false;

void drainTownLevelCalls() noexcept {
    while (g_townLevelActiveCalls.load(std::memory_order_seq_cst) != 0) {
        SwitchToThread();
    }
}

using ExitProcessFn = void(WINAPI*)(UINT);
std::mutex g_exitHookMutex;
uint8_t* g_exitProcessTarget = nullptr;
ExitProcessFn g_exitProcessReal = nullptr;
uint8_t g_exitProcessSnapshot[16]{};
std::atomic<void*> g_origExitProcess{nullptr};
std::atomic<bool> g_exitHookInstalled{false};
std::atomic<bool> g_exitHookRestored{false};
bool g_exitHookWasInstalled = false;
std::atomic<olp_exit_teardown_fn> g_exitTeardownCb{nullptr};
std::atomic<void*> g_exitTeardownCtx{nullptr};
std::atomic_flag g_exitTeardownFired = ATOMIC_FLAG_INIT;
std::atomic<DWORD> g_exitTeardownTid{0};
std::atomic<bool> g_exitTeardownDone{false};
int g_exitTeardownFinalCode = 0;
std::mutex g_exitTeardownMutex;
std::condition_variable g_exitTeardownCv;

[[noreturn]] void forwardExitProcess(UINT code) noexcept {
    if (g_exitHookRestored.load(std::memory_order_acquire) && g_exitProcessReal) {
        g_exitProcessReal(code);
    }
    const auto orig = reinterpret_cast<ExitProcessFn>(g_origExitProcess.load(std::memory_order_acquire));
    if (orig) orig(code);
    TerminateProcess(GetCurrentProcess(), code);
    ExitThread(code);
}

void WINAPI exitProcessDetour(UINT uExitCode) {
    const DWORD selfTid = GetCurrentThreadId();
    if (!g_exitTeardownFired.test_and_set(std::memory_order_acq_rel)) {
        g_exitTeardownTid.store(selfTid, std::memory_order_release);
        int finalCode = static_cast<int>(uExitCode);
        {
            std::lock_guard lock(g_exitTeardownMutex);
            const olp_exit_teardown_fn cb = g_exitTeardownCb.exchange(nullptr, std::memory_order_acq_rel);
            void* const ctx = g_exitTeardownCtx.exchange(nullptr, std::memory_order_acq_rel);
            if (cb) finalCode = cb(finalCode, ctx);
            removeExitProcessHook();
            g_exitTeardownFinalCode = finalCode;
            g_exitTeardownDone.store(true, std::memory_order_release);
        }
        g_exitTeardownCv.notify_all();
        forwardExitProcess(static_cast<UINT>(finalCode));
    }
    if (g_exitTeardownTid.load(std::memory_order_acquire) == selfTid) {
        forwardExitProcess(uExitCode);
    }
    int finalCode = static_cast<int>(uExitCode);
    {
        std::unique_lock lock(g_exitTeardownMutex);
        g_exitTeardownCv.wait(lock, [] { return g_exitTeardownDone.load(std::memory_order_acquire); });
        finalCode = g_exitTeardownFinalCode;
    }
    forwardExitProcess(static_cast<UINT>(finalCode));
}

void uiMessagePostDetour(void* message) noexcept {
    if (g_active.load(std::memory_order_acquire) && message != nullptr) {
        const ol_core_callbacks& cb = session().callbacks;
        if (OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onUiMessage) && cb.onUiMessage &&
            cb.onUiMessage(message) != 0) {
            return;
        }
    }
    if (g_origUiMessagePost != nullptr) {
        reinterpret_cast<UiMessagePostFn>(g_origUiMessagePost)(message);
    }
}

int32_t isTownLevelDetour(int32_t levelId) noexcept {
    struct CallScope {
        CallScope() noexcept { g_townLevelActiveCalls.fetch_add(1, std::memory_order_seq_cst); }
        ~CallScope() noexcept { g_townLevelActiveCalls.fetch_sub(1, std::memory_order_release); }
    } scope;
    const auto orig = reinterpret_cast<IsTownLevelFn>(g_origIsTownLevel.load(std::memory_order_seq_cst));
    if (orig != nullptr) {
        if (orig(levelId) != 0) return 1;
    } else if (void* const target = g_isTownLevelTargetFallback.load(std::memory_order_acquire)) {
        return reinterpret_cast<IsTownLevelFn>(target)(levelId);
    }
    if (levelId > 0 && levelId <= 65535 && g_active.load(std::memory_order_acquire)) {
        const ol_is_custom_town_level_cb cb = g_isCustomTownLevelCb.load(std::memory_order_seq_cst);
        if (cb != nullptr && cb(static_cast<uint32_t>(levelId)) != 0) return 1;
    }
    return 0;
}

void logLiveIdentity(const uint8_t* exeBase) noexcept {
    MEMORY_BASIC_INFORMATION mbi{};
    VirtualQuery(exeBase, &mbi, sizeof mbi);
    char type[16] = "MEM_IMAGE";
    if (mbi.Type != MEM_IMAGE) std::snprintf(type, sizeof type, "0x%lx", mbi.Type);

    char gmfn[800]{};
    wchar_t path[1024];
    const DWORD length = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
    if (length == 0 || length >= std::size(path)) {
        std::snprintf(gmfn, sizeof gmfn, "err:%lu", GetLastError());
    } else {
        const wchar_t* leaf = path;
        for (const wchar_t* p = path; *p; ++p)
            if (*p == L'\\' || *p == L'/') leaf = p + 1;
        std::memcpy(gmfn, "ok:", 3);
        WideCharToMultiByte(CP_UTF8, 0, leaf, -1, gmfn + 3, static_cast<int>(sizeof gmfn - 4), nullptr, nullptr);
    }

    logf(OL_LOG_INFO, "OLP-IDENTITY-LIVE thread=ui gmh_null_match=%d type=%s alloc_base_match=%d gmfn_null=%s",
         reinterpret_cast<const uint8_t*>(GetModuleHandleW(nullptr)) == exeBase ? 1 : 0, type,
         mbi.AllocationBase == exeBase ? 1 : 0, gmfn);
}

void* stubFor(uint32_t kind) {
    switch (kind) {
    case kSiteFrame: return reinterpret_cast<void*>(&olp_site_stub_frame);
    case kSiteUi: return reinterpret_cast<void*>(&olp_site_stub_ui);
    case kSiteCreate: return reinterpret_cast<void*>(&olp_site_stub_create);
    default: return reinterpret_cast<void*>(&olp_site_stub_destroy);
    }
}

}  // namespace

void prepareUiMessagePostHook(const olp_bindings_t* table, uint8_t* base, size_t size) noexcept {
    if (!table || !base || size == 0 || g_uiMessagePostTarget != nullptr) return;
    const size_t n = olp_bindings_count(table);
    for (size_t i = 0; i < n; ++i) {
        olp_binding_info_t info{};
        if (!olp_bindings_at(table, i, &info)) continue;
        if (info.kind != OL_CR_BIND_FN || info.source != OLP_SOURCE_RVA || !info.name) continue;
        if (std::strcmp(info.name, "game.fn.ui_message_post") != 0) continue;
        if (info.number == 0 || info.number + sizeof g_uiMessagePostSnapshot > size) return;
        g_uiMessagePostTarget = base + info.number;
        g_uiMessagePostRva = info.number;
        std::memcpy(g_uiMessagePostSnapshot, g_uiMessagePostTarget, sizeof g_uiMessagePostSnapshot);
        return;
    }
}

void installUiMessagePostHook() noexcept {
    if (g_uiMessagePostTarget == nullptr || g_uiMessagePostInstalled) return;
    g_origUiMessagePost = nullptr;
    const int rc = openloader::patching::InstallHostInlineHook(
        g_uiMessagePostTarget, reinterpret_cast<void*>(&uiMessagePostDetour), &g_origUiMessagePost);
    if (rc == 0 && g_origUiMessagePost != nullptr) {
        g_uiMessagePostInstalled = true;
        g_uiMessagePostWasInstalled = true;
        logf(OL_LOG_INFO, "OLP-UI ui_message_post hook installed at rva=0x%llx",
             static_cast<unsigned long long>(g_uiMessagePostRva));
    } else {
        g_origUiMessagePost = nullptr;
        logf(OL_LOG_WARN, "OLP-UI ui_message_post hook failed (status %d)", rc);
    }
}

void removeUiMessagePostHook() noexcept {
    if (!g_uiMessagePostInstalled || g_uiMessagePostTarget == nullptr) return;
    const int rc = openloader::patching::RemoveHostInlineHook(g_uiMessagePostTarget);
    if (rc != 0) {
        logf(OL_LOG_ERROR, "ui_message_post hook not removed (status %d)", rc);
        return;
    }
    g_uiMessagePostInstalled = false;
    g_origUiMessagePost = nullptr;
}

void verifyUiMessagePostSite(uint32_t& checked, uint32_t& restored) noexcept {
    if (!g_uiMessagePostWasInstalled || g_uiMessagePostTarget == nullptr) {
        g_uiMessagePostTarget = nullptr;
        g_uiMessagePostWasInstalled = false;
        return;
    }
    ++checked;
    if (std::memcmp(g_uiMessagePostSnapshot, g_uiMessagePostTarget, sizeof g_uiMessagePostSnapshot) == 0) {
        ++restored;
    } else {
        logf(OL_LOG_ERROR, "site game.fn.ui_message_post differs from its pre-attach bytes after detach");
    }
    g_uiMessagePostTarget = nullptr;
    g_uiMessagePostWasInstalled = false;
}

void setCustomTownLevelCallback(ol_is_custom_town_level_cb cb) noexcept {
    g_isCustomTownLevelCb.store(cb, std::memory_order_seq_cst);
    if (cb == nullptr) {
        drainTownLevelCalls();
    }
}

void prepareTownLevelHook(const olp_bindings_t* table, uint8_t* base, size_t size) noexcept {
    if (!table || !base || size == 0 || g_isTownLevelTarget != nullptr) return;
    const size_t n = olp_bindings_count(table);
    for (size_t i = 0; i < n; ++i) {
        olp_binding_info_t info{};
        if (!olp_bindings_at(table, i, &info)) continue;
        if (info.kind != OL_CR_BIND_FN || info.source != OLP_SOURCE_RVA || !info.name) continue;
        if (std::strcmp(info.name, "host.fn.is_town_level") != 0) continue;
        if (info.number == 0 || info.number + sizeof g_isTownLevelSnapshot > size) return;
        g_isTownLevelTarget = base + info.number;
        g_isTownLevelRva = info.number;
        std::memcpy(g_isTownLevelSnapshot, g_isTownLevelTarget, sizeof g_isTownLevelSnapshot);
        return;
    }
}

void installTownLevelHook() noexcept {
    if (g_isTownLevelTarget == nullptr || g_isTownLevelInstalled) return;
    void* orig = nullptr;
    const int createRc = openloader::patching::CreateHostInlineHook(
        g_isTownLevelTarget, reinterpret_cast<void*>(&isTownLevelDetour), &orig);
    if (createRc != 0 || orig == nullptr) {
        logf(OL_LOG_WARN, "OLP-TOWN is_town_level hook create failed (status %d)", createRc);
        return;
    }
    // Publish the trampoline before patching the target so no caller observes a null orig.
    g_isTownLevelTargetFallback.store(g_isTownLevelTarget, std::memory_order_release);
    g_origIsTownLevel.store(orig, std::memory_order_seq_cst);
    const int enableRc = openloader::patching::EnableHostInlineHook(g_isTownLevelTarget);
    if (enableRc != 0) {
        g_origIsTownLevel.store(nullptr, std::memory_order_seq_cst);
        (void)openloader::patching::RemoveHostInlineHook(g_isTownLevelTarget);
        logf(OL_LOG_WARN, "OLP-TOWN is_town_level hook enable failed (status %d)", enableRc);
        return;
    }
    g_isTownLevelInstalled = true;
    g_isTownLevelWasInstalled = true;
    logf(OL_LOG_INFO, "OLP-TOWN is_town_level hook installed at rva=0x%llx",
         static_cast<unsigned long long>(g_isTownLevelRva));
}

void removeTownLevelHook() noexcept {
    if (!g_isTownLevelInstalled || g_isTownLevelTarget == nullptr) return;
    const int disableRc = openloader::patching::DisableHostInlineHook(g_isTownLevelTarget);
    if (disableRc != 0) {
        logf(OL_LOG_ERROR, "is_town_level hook not disabled (status %d)", disableRc);
        return;
    }
    // Stop new callbacks and trampoline reads, then wait for in-flight readers before freeing.
    g_isCustomTownLevelCb.store(nullptr, std::memory_order_seq_cst);
    g_origIsTownLevel.store(nullptr, std::memory_order_seq_cst);
    drainTownLevelCalls();
    const int removeRc = openloader::patching::RemoveHostInlineHook(g_isTownLevelTarget);
    if (removeRc != 0) {
        logf(OL_LOG_ERROR, "is_town_level hook not removed (status %d)", removeRc);
        return;
    }
    g_isTownLevelInstalled = false;
}

void verifyTownLevelSite(uint32_t& checked, uint32_t& restored) noexcept {
    if (!g_isTownLevelWasInstalled || g_isTownLevelTarget == nullptr) {
        g_isTownLevelTarget = nullptr;
        g_isTownLevelWasInstalled = false;
        return;
    }
    ++checked;
    if (std::memcmp(g_isTownLevelSnapshot, g_isTownLevelTarget, sizeof g_isTownLevelSnapshot) == 0) {
        ++restored;
    } else {
        logf(OL_LOG_ERROR, "site host.fn.is_town_level differs from its pre-attach bytes after detach");
    }
    // Retain g_isTownLevelTargetFallback for the mapped image's lifetime so any delayed
    // thread that entered isTownLevelDetour prior to DisableHostInlineHook still reaches
    // the restored stock predicate cleanly.
    g_isTownLevelTarget = nullptr;
    g_isTownLevelWasInstalled = false;
}

bool installExitProcessHook(olp_exit_teardown_fn callback, void* context, std::string& err) {
    if (!callback) {
        err = "ExitProcess hook: null callback";
        return false;
    }
    const HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    void* const target = k32 ? reinterpret_cast<void*>(GetProcAddress(k32, "ExitProcess")) : nullptr;
    if (!target) {
        err = "ExitProcess hook: kernel32!ExitProcess not found";
        return false;
    }
    std::lock_guard lock(g_exitHookMutex);
    if (g_exitHookInstalled.load(std::memory_order_acquire)) {
        g_exitTeardownCb.store(callback, std::memory_order_release);
        g_exitTeardownCtx.store(context, std::memory_order_release);
        return true;
    }
    std::memcpy(g_exitProcessSnapshot, target, sizeof g_exitProcessSnapshot);
    g_exitTeardownFired.clear(std::memory_order_release);
    g_exitTeardownTid.store(0, std::memory_order_release);
    g_exitTeardownDone.store(false, std::memory_order_release);
    g_exitTeardownFinalCode = 0;
    g_exitTeardownCb.store(callback, std::memory_order_release);
    g_exitTeardownCtx.store(context, std::memory_order_release);
    g_exitProcessTarget = static_cast<uint8_t*>(target);
    g_exitProcessReal = reinterpret_cast<ExitProcessFn>(target);
    g_origExitProcess.store(nullptr, std::memory_order_release);
    g_exitHookRestored.store(false, std::memory_order_release);
    void* orig = nullptr;
    const int rc = openloader::patching::InstallHostInlineHook(target, reinterpret_cast<void*>(&exitProcessDetour), &orig);
    if (rc != 0 || !orig) {
        g_exitTeardownCb.store(nullptr, std::memory_order_release);
        g_exitTeardownCtx.store(nullptr, std::memory_order_release);
        g_exitProcessTarget = nullptr;
        g_exitProcessReal = nullptr;
        err = "ExitProcess hook failed (status " + std::to_string(rc) + ")";
        return false;
    }
    g_origExitProcess.store(orig, std::memory_order_release);
    g_exitHookInstalled.store(true, std::memory_order_release);
    g_exitHookWasInstalled = true;
    logf(OL_LOG_INFO, "OLP-EXIT-HOOK kernel32!ExitProcess installed");
    return true;
}

void removeExitProcessHook() noexcept {
    std::lock_guard lock(g_exitHookMutex);
    g_exitTeardownCb.store(nullptr, std::memory_order_release);
    g_exitTeardownCtx.store(nullptr, std::memory_order_release);
    if (!g_exitHookInstalled.load(std::memory_order_acquire)) return;
    if (g_exitProcessTarget != nullptr) {
        const int rc = openloader::patching::RemoveHostInlineHook(g_exitProcessTarget);
        if (rc != 0) {
            logf(OL_LOG_ERROR, "ExitProcess hook not removed (status %d)", rc);
            return;
        }
    }
    g_exitHookRestored.store(true, std::memory_order_release);
    g_origExitProcess.store(nullptr, std::memory_order_release);
    g_exitHookInstalled.store(false, std::memory_order_release);
}

void verifyExitProcessSite(uint32_t& checked, uint32_t& restored) noexcept {
    std::lock_guard lock(g_exitHookMutex);
    if (!g_exitHookWasInstalled || g_exitProcessTarget == nullptr) {
        g_exitHookWasInstalled = false;
        return;
    }
    ++checked;
    if (std::memcmp(g_exitProcessSnapshot, g_exitProcessTarget, sizeof g_exitProcessSnapshot) == 0) {
        ++restored;
    } else {
        logf(OL_LOG_ERROR, "site kernel32!ExitProcess differs from its pre-attach bytes after detach");
    }
    g_exitHookWasInstalled = false;
}

void setDriversActive(bool active) noexcept {
    g_active.store(active, std::memory_order_release);
}

bool installDrivers(DriverSite (&sites)[kSiteCount], std::string& err) {
    for (uint32_t k = 0; k < kSiteCount; ++k) {
        DriverSite& s = sites[k];
        if (!s.target) continue;
        const int rc = openloader::patching::InstallHostInlineHook(s.target, stubFor(k), &olp_site_originals[k]);
        if (rc != 0) {
            err = std::string("driver hook on ") + s.manifestName + " failed (status " + std::to_string(rc) + ")";
            removeDrivers(sites);
            return false;
        }
        s.installed = true;
    }
    return true;
}

void removeDrivers(DriverSite (&sites)[kSiteCount]) noexcept {
    setDriversActive(false);
    g_identityLogged.store(false);
    clearCurrentServerGame(nullptr);
    for (uint32_t k = kSiteCount; k-- > 0;) {
        DriverSite& s = sites[k];
        if (!s.installed) continue;
        const int rc = openloader::patching::RemoveHostInlineHook(s.target);
        if (rc != 0) logf(OL_LOG_ERROR, "driver hook on %s not removed (status %d)", s.manifestName, rc);
        s.installed = false;
    }
}

}  // namespace olp::host

extern "C" void olp_site_event(uint32_t kind, uint64_t arg) noexcept {
    using namespace olp::host;
    if (!g_active.load(std::memory_order_acquire)) return;
    vfsGameRunning();
    Session& s = session();
    const ol_core_callbacks& cb = s.callbacks;
    switch (kind) {
    case kSiteFrame:
        if (arg) setCurrentServerGame(reinterpret_cast<void*>(static_cast<uintptr_t>(arg)));
        if (cb.onFrame) cb.onFrame(s.frames.fetch_add(1));
        s.queue.drain();
        break;
    case kSiteUi:
        pollAspectRefresh();
        if (!g_identityLogged.exchange(true)) logLiveIdentity(s.base);
        if (cb.onUiFrame) cb.onUiFrame(s.uiFrames.fetch_add(1));
        break;
    case kSiteCreate:
        if (arg) setCurrentServerGame(reinterpret_cast<void*>(static_cast<uintptr_t>(arg)));
        s.creates.fetch_add(1);
        if (cb.onGameCreate) cb.onGameCreate(s.sessionId.fetch_add(1) + 1);
        s.queue.drain();
        break;
    case kSiteDestroy:
        clearCurrentServerGame(nullptr);
        s.destroys.fetch_add(1);
        if (cb.onGameDestroy) cb.onGameDestroy(s.sessionId.load());
        s.queue.drain();
        break;
    default:
        break;
    }
}
