/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ol_mapper/process_identity.h"
#include "ol_mapper/log.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <intrin.h>
#include <cstddef>

namespace ol::mapper {

namespace {

static_assert(sizeof(void*) == 8, "process identity alignment is x64 only");

struct PebPrefix {
    uint8_t        flags[4];
    uint8_t        pad[4];
    void*          Mutant;
    void* volatile ImageBaseAddress;
    void*          Ldr;
    void*          ProcessParameters;
};
static_assert(offsetof(PebPrefix, ImageBaseAddress) == 0x10, "PEB ImageBaseAddress offset");
static_assert(offsetof(PebPrefix, Ldr) == 0x18, "PEB Ldr offset");
static_assert(offsetof(PebPrefix, ProcessParameters) == 0x20, "PEB ProcessParameters offset");

PebPrefix* currentPeb() {
    return reinterpret_cast<PebPrefix*>(__readgsqword(0x60));
}

using LdrLockLoaderLockFn   = LONG (NTAPI*)(ULONG, ULONG*, ULONG_PTR*);
using LdrUnlockLoaderLockFn = LONG (NTAPI*)(ULONG, ULONG_PTR);

struct LoaderLockApi {
    LdrLockLoaderLockFn   lock{nullptr};
    LdrUnlockLoaderLockFn unlock{nullptr};
};

const LoaderLockApi& loaderLockApi() {
    static const LoaderLockApi api = [] {
        LoaderLockApi a;
        HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        if (!ntdll) return a;
        a.lock = reinterpret_cast<LdrLockLoaderLockFn>(
            reinterpret_cast<void*>(GetProcAddress(ntdll, "LdrLockLoaderLock")));
        a.unlock = reinterpret_cast<LdrUnlockLoaderLockFn>(
            reinterpret_cast<void*>(GetProcAddress(ntdll, "LdrUnlockLoaderLock")));
        return a;
    }();
    return api;
}

// Holds the loader lock so no module lookup reads the PEB image base mid-swap.
class ScopedLoaderLock {
public:
    ScopedLoaderLock() {
        const auto& api = loaderLockApi();
        if (!api.lock || !api.unlock) return;
        if (api.lock(0, nullptr, &lockToken_) < 0) return;
        held_ = true;
    }
    ~ScopedLoaderLock() {
        if (held_) loaderLockApi().unlock(0, lockToken_);
    }
    ScopedLoaderLock(const ScopedLoaderLock&) = delete;
    ScopedLoaderLock& operator=(const ScopedLoaderLock&) = delete;
    bool held() const { return held_; }

private:
    ULONG_PTR lockToken_{};
    bool      held_{false};
};

void* swapImageBase(void* expected, void* desired) {
    return InterlockedCompareExchangePointer(&currentPeb()->ImageBaseAddress, desired, expected);
}

bool isLoadedImage(const void* base) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (!base || VirtualQuery(base, &mbi, sizeof(mbi)) != sizeof(mbi)) return false;
    if (mbi.State != MEM_COMMIT || mbi.Type != MEM_IMAGE || mbi.AllocationBase != base) return false;
    HMODULE module = nullptr;
    return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                              static_cast<LPCWSTR>(base), &module) &&
           module == base;
}

IdentityResult identityError(std::string diagnostic) {
    IdentityResult r;
    r.exitCode = kExitIdentity;
    r.diagnostic = std::move(diagnostic);
    return r;
}

std::string leafUtf8(const wchar_t* leaf) {
    char buf[256]{};
    int n = WideCharToMultiByte(CP_UTF8, 0, leaf, -1, buf, sizeof(buf), nullptr, nullptr);
    return n > 0 ? std::string(buf) : std::string("?");
}

} // namespace

IdentityResult alignProcessIdentity(MappedImage& mapped) {
    if (mapped.identityAligned) {
        IdentityResult ok;
        ok.ok = true;
        return ok;
    }
    if (!isLoadedImage(mapped.base))
        return identityError("process identity needs a loaded MEM_IMAGE view");

    void* prev = nullptr;
    {
        ScopedLoaderLock lock;
        if (!lock.held())
            return identityError("cannot take the loader lock to align process identity");
        for (;;) {
            void* cur = currentPeb()->ImageBaseAddress;
            if (cur == mapped.base)
                return identityError("process image base already points at the view");
            if (swapImageBase(cur, mapped.base) == cur) {
                prev = cur;
                break;
            }
        }
    }

    if (GetModuleHandleW(nullptr) != static_cast<HMODULE>(mapped.base)) {
        ScopedLoaderLock lock;
        if (!lock.held()) {
            globalLogger().log(LogLevel::Warn,
                               "OL-IMAGE-IDENTITY loader lock unavailable during failed-align rollback; attempting atomic restore");
        }
        if (swapImageBase(mapped.base, prev) != mapped.base) {
            globalLogger().log(LogLevel::Error, "OL-IMAGE-IDENTITY restore after failed align did not apply");
        }
        return identityError("platform ignored the PEB image base");
    }

    mapped.identityAligned = true;
    mapped.identityPrevious = prev;

    IdentitySnapshot snap = snapshotProcessIdentity(mapped.base);
    std::string gmfn = snap.moduleFileNameNullLen > 0
                           ? "ok:" + leafUtf8(snap.leaf)
                           : "err:" + std::to_string(snap.moduleFileNameNullError);
    globalLogger().log(LogLevel::Info,
                       "OL-IMAGE-IDENTITY aligned exe=%p launcher=%p gmh_null_match=%d type=%s "
                       "alloc_base_match=%d gmfn_null=%s",
                       mapped.base, prev, snap.match ? 1 : 0,
                       snap.regionType == MEM_IMAGE ? "MEM_IMAGE" : "other",
                       snap.allocationBaseMatch ? 1 : 0, gmfn.c_str());

    IdentityResult ok;
    ok.ok = true;
    return ok;
}

void restoreProcessIdentity(MappedImage& mapped) {
    if (!mapped.identityAligned) return;

    void* prev = mapped.identityPrevious;
    bool restored = false;
    {
        ScopedLoaderLock lock;
        if (!lock.held()) {
            globalLogger().log(LogLevel::Warn,
                               "OL-IMAGE-IDENTITY loader lock unavailable during restore; attempting atomic restore");
        }
        if (swapImageBase(mapped.base, prev) == mapped.base) {
            restored = true;
        } else {
            globalLogger().log(LogLevel::Error, "OL-IMAGE-IDENTITY PEB image base modified externally; left unchanged");
        }
    }

    mapped.identityAligned = false;
    mapped.identityPrevious = nullptr;
    if (restored) {
        globalLogger().log(LogLevel::Info, "OL-IMAGE-IDENTITY restored launcher=%p", prev);
    }
}

IdentitySnapshot snapshotProcessIdentity(const void* exeBase) {
    IdentitySnapshot s;
    s.moduleHandleNull = GetModuleHandleW(nullptr);
    s.match = s.moduleHandleNull == exeBase;

    MEMORY_BASIC_INFORMATION mbi{};
    if (exeBase && VirtualQuery(exeBase, &mbi, sizeof(mbi)) == sizeof(mbi)) {
        s.regionType = mbi.Type;
        s.allocationBaseMatch = mbi.AllocationBase == exeBase;
    }

    wchar_t path[MAX_PATH * 4]{};
    SetLastError(0);
    DWORD len = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(sizeof(path) / sizeof(path[0])));
    s.moduleFileNameNullLen = len;
    s.moduleFileNameNullError = len == 0 ? GetLastError() : 0;
    if (len > 0) {
        const wchar_t* leaf = path;
        for (const wchar_t* p = path; *p; ++p)
            if (*p == L'\\' || *p == L'/') leaf = p + 1;
        constexpr size_t cap = sizeof(s.leaf) / sizeof(s.leaf[0]);
        size_t i = 0;
        for (; i + 1 < cap && leaf[i]; ++i) s.leaf[i] = leaf[i];
        s.leaf[i] = L'\0';
    }
    return s;
}

} // namespace ol::mapper

#endif // _WIN32
