// PRIVATE. core.* host interfaces the compat core calls on the boot, UI and game-session paths (TITLE_STARTUP.md); none opens a network connection.

#include "game_symbols.hpp"
#include "host_internal.hpp"
#include "olp/core_fns.h"
#include "save_dir.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_set>

extern "C" void olp_site_event(uint32_t kind, uint64_t) noexcept;

namespace olp::host {
namespace {

std::atomic<uint32_t> g_uiThread{0};
std::atomic<bool> g_debugModePolicyDisabled{false};
std::atomic<olp_stage_shutdown_fn> g_shutdownStageCb{nullptr};
std::atomic<void*> g_shutdownStageCtx{nullptr};

void stageLog(const char* label) noexcept {
    session().log.write(OL_LOG_INFO, "olp-stage", label ? label : "?");
    if (label && std::strcmp(label, "Shutdown") == 0) {
        const olp_stage_shutdown_fn cb = g_shutdownStageCb.exchange(nullptr, std::memory_order_acq_rel);
        void* const ctx = g_shutdownStageCtx.exchange(nullptr, std::memory_order_acq_rel);
        if (cb) cb(ctx);
    }
}

void compatInfo(const char* m) noexcept { session().log.write(OL_LOG_INFO, "compat", m); }
void compatWarn(const char* m) noexcept { session().log.write(OL_LOG_WARN, "compat", m); }
void compatError(const char* m) noexcept { session().log.write(OL_LOG_ERROR, "compat", m); }

void setUiThread(uint32_t threadId) noexcept {
    if (g_uiThread.exchange(threadId) != threadId) logf(OL_LOG_INFO, "OLP-UI-THREAD tid=%u", threadId);
}

void uiFrame() noexcept { olp_site_event(kSiteUi, 0); }

// FinalizeImGuiFrameWithPluginOverlays runs this before the game's own finalize; a core without onOverlayFrame draws nothing.
void renderPluginFrame() noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onOverlayFrame) && cb.onOverlayFrame) cb.onOverlayFrame();
}

// Called by the compat key-down and key-up overrides; true = a plugin consumed the key and the game must not see it.
bool keyEvent(uint32_t virtualKey, uint32_t down) noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    return OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onKeyEvent) && cb.onKeyEvent &&
           cb.onKeyEvent(virtualKey, down) != 0;
}
void serverGameTick(void* game) noexcept { olp_site_event(kSiteFrame, reinterpret_cast<uintptr_t>(game)); }
void gameCreated(void* game) noexcept {
    combatGameplay(true);
    olp_site_event(kSiteCreate, reinterpret_cast<uintptr_t>(game));
}
void regionsReleasing(void* regions) noexcept {
    combatGameplay(false);
    olp_site_event(kSiteDestroy, reinterpret_cast<uintptr_t>(regions));
}

// Shipped behavior with no reload, herald or mirror feature active; the world group calls these without null checks.
void forgetGame(void*) noexcept {}
uint32_t roomFlags(void*, void*, uint32_t flags) noexcept { return flags; }
bool suppressRoomPopulation(void*, void*) noexcept { return false; }
void suppressUnit(uint32_t) noexcept {}
void suppressInstance(void*) noexcept {}
bool modDisabledDebug() noexcept { return combatModDisabledDebug(); }
bool policyDisabledDebug() noexcept { return g_debugModePolicyDisabled.load(std::memory_order_acquire); }

void dispatchMonsterDeath(const void* event) noexcept {
    if (!event) return;
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onDispatchMonsterDeath) || !cb.onDispatchMonsterDeath) return;
    uint32_t structSize = 0;
    std::memcpy(&structSize, event, sizeof structSize);
    cb.onDispatchMonsterDeath(event, structSize ? structSize : 0x38u);
}

// ---- console group ----------------------------------------------------------

struct LocalTime {
    uint16_t hour, minute, second, milliseconds;
};

int32_t levelOf(const char* level) noexcept {
    const std::string_view l = level ? level : "";
    if (l == "ERROR") return OL_LOG_ERROR;
    if (l == "WARN") return OL_LOG_WARN;
    if (l == "DEBUG") return OL_LOG_DEBUG;
    if (l == "TRACE") return OL_LOG_TRACE;
    return OL_LOG_INFO;
}

void consoleLog(const char* level, const char* message) noexcept {
    session().log.write(levelOf(level), "compat", message ? message : "");
}

// No developer log channel is on in the private host, so native Blizzard lines below ERROR stay out of the sink.
bool devlogEnabled(const char*) noexcept { return false; }

const char* consoleSuppression() noexcept { return nullptr; }

void localTime(LocalTime* out) noexcept {
    if (!out) return;
    SYSTEMTIME t{};
    GetLocalTime(&t);
    *out = {t.wHour, t.wMinute, t.wSecond, t.wMilliseconds};
}

std::string toUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::filesystem::path selfModuleDir() {
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&selfModuleDir), &self))
        return {};
    std::wstring buf(MAX_PATH, L'\0');
    DWORD n = 0;
    while ((n = GetModuleFileNameW(self, buf.data(), static_cast<DWORD>(buf.size()))) == buf.size())
        buf.resize(buf.size() * 2);
    if (!n) return {};
    buf.resize(n);
    return std::filesystem::path(buf).parent_path();
}

// <OpenLoader>\config, where <OpenLoader> is the folder ol_private_host.dll was loaded from; "" when it cannot be made.
std::string makeConfigDir() {
    const std::filesystem::path base = selfModuleDir();
    if (base.empty()) return {};
    const std::filesystem::path dir = base / L"config";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec || !std::filesystem::is_directory(dir, ec)) {
        logf(OL_LOG_ERROR, "OLP-CONFIG-DIR cannot create %s (error %d)", toUtf8(dir.native()).c_str(), ec.value());
        return {};
    }
    std::string utf8 = toUtf8(dir.native());
    logf(OL_LOG_INFO, "OLP-CONFIG-DIR %s", utf8.c_str());
    return utf8;
}

const char* configDirUtf8() noexcept {
    try {
        static const std::string dir = makeConfigDir();
        return dir.c_str();
    } catch (...) {
        return "";
    }
}

std::string makeStashPlaceholderPath() {
    const std::filesystem::path base = selfModuleDir();
    if (base.empty()) return {};
    const std::filesystem::path file = base / L"data" / L"stash" / L"openloader_stash_tab_body.json";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(file, ec)) {
        logf(OL_LOG_WARN, "OLP-STASH-PLACEHOLDER missing %s", toUtf8(file.native()).c_str());
        return {};
    }
    std::string utf8 = toUtf8(file.native());
    logf(OL_LOG_INFO, "OLP-STASH-PLACEHOLDER %s", utf8.c_str());
    return utf8;
}

const char* stashPlaceholderDefinitionPath() noexcept {
    try {
        static const std::string path = makeStashPlaceholderPath();
        return path.c_str();
    } catch (...) {
        return "";
    }
}

// d2r-91923-clean 0xe1b340: model = *(void**)modelRef, asset name = *(const char**)(model + 0x8).
const char* modelComponentAssetName(void* modelRef) noexcept {
    if (!modelRef) return nullptr;
    const auto* model = *reinterpret_cast<const uint8_t* const*>(modelRef);
    if (!model) return nullptr;
    return *reinterpret_cast<const char* const*>(model + 0x8);
}

// ---- noname group: features the private host does not carry ----------------

// No cheatsettings file, encounter helper, id remap or mod icon renderer in the private host.
void parseCheatsettings() noexcept {}
bool checkInventoryPage(intptr_t owner) noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onCheckInventoryPage) || !cb.onCheckInventoryPage) return false;
    return cb.onCheckInventoryPage(owner);
}
void encounterCheatHelper(intptr_t, intptr_t, intptr_t, intptr_t) noexcept {}
void mapIdRanges(intptr_t, intptr_t, intptr_t, intptr_t) noexcept {}
bool drawModIcon(const void*, const void*, const void*, void*, void*) noexcept { return false; }
// NONAME_192 passes a 16-byte PluginPacketSpan; plugin frames use core.fn.plugin_channel_client_packet -> cb.onPluginPacket, and native UIMessages enter cb.onUiMessage via uiMessagePostDetour.
bool isLoaderPluginMessage(void*) noexcept { return false; }

int32_t OL_CALL readPluginResource(const char* path, void* buffer, size_t capacity, size_t* outSize) noexcept {
    if (outSize) *outSize = 0;
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, readPluginResource) || !cb.readPluginResource)
        return OL_ERR_NOT_FOUND;
    return cb.readPluginResource(path, buffer, capacity, outSize);
}

// noname.md §12.1.1: nonzero = the core consumed the frame; 0 sends it back to the game's own dispatcher.
int32_t OL_CALL pluginChannelServerPacket(uint32_t clientId, const uint8_t* data, uint32_t size) noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onPluginPacket) || !cb.onPluginPacket) return 0;
    cb.onPluginPacket(clientId, data, static_cast<size_t>(size));
    return 1;
}

int OL_CALL pluginChannelClientPacket(const uint8_t* packet, uint32_t size) noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onPluginPacket) && cb.onPluginPacket) {
        cb.onPluginPacket(0xFFFFFFFFu, packet, static_cast<size_t>(size));
    }
    return 1;
}

// The host keeps no debug queues and has no console of its own; printed lines go to the log.
uint32_t dbgQueueTakeDropped(int) noexcept { return 0; }
bool dbgQueuePopOldest(int, char*, uint32_t) noexcept { return false; }
void consolePrintLine(const char* text, uint32_t colour) noexcept {
    logf(OL_LOG_INFO, "OLP-CONSOLE colour=%06x %s", colour, text ? text : "");
}
void consoleClose() noexcept {}
void consoleTabComplete() noexcept {}
void consoleScrollUp() noexcept {}
void consoleScrollDown() noexcept {}

void logPluginFault(uint32_t index, const char* message) noexcept {
    logf(OL_LOG_ERROR, "OLP-PLUGIN-FAULT index=%u %s", index, message ? message : "");
}

// D2RLoader set this from its launcher's China-region flag; the private launcher has no China-region mode.
bool chinaRegion() noexcept { return false; }

// core.table.<id> readers; ids match the five core.table.* entries.
SRWLOCK g_tableLocks[5] = {SRWLOCK_INIT, SRWLOCK_INIT, SRWLOCK_INIT, SRWLOCK_INIT, SRWLOCK_INIT};
void srwAcquireShared(int id) noexcept {
    if (id >= 0 && id < 5) AcquireSRWLockShared(&g_tableLocks[id]);
}
void srwReleaseShared(int id) noexcept {
    if (id >= 0 && id < 5) ReleaseSRWLockShared(&g_tableLocks[id]);
}

void leaveCriticalSection(void* cs) noexcept {
    if (cs) LeaveCriticalSection(static_cast<CRITICAL_SECTION*>(cs));
}

// Mirrors the core.combat provider's debug-marker switch (no mod is active in the private host); no reload restart runs here.
bool g_debugDisabledByMod = false;
bool g_reloadRestartActive = false;

template <typename F>
olp_binding fn(const char* name, F* f) {
    return {name, OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(f)};
}

olp_binding var(const char* name, void* v) { return {name, OLP_BIND_VAR, 0, reinterpret_cast<intptr_t>(v)}; }

}  // namespace

namespace {

std::string readModSavePath(const std::wstring& gameDir, const std::wstring& mod) {
    const std::wstring path = gameDir + L"\\mods\\" + mod + L"\\" + mod + L".mpq\\modinfo.json";
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};
    std::string text(65536, '\0');
    DWORD got = 0;
    const BOOL ok = ReadFile(file, text.data(), static_cast<DWORD>(text.size()), &got, nullptr);
    CloseHandle(file);
    if (!ok) return {};
    text.resize(got);
    return modinfoSavePath(text);
}

std::string utf8(const std::wstring& w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(n > 0 ? n : 0), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring envW(const wchar_t* name) {
    wchar_t buf[MAX_PATH * 2];
    const DWORD n = GetEnvironmentVariableW(name, buf, static_cast<DWORD>(std::size(buf)));
    return n && n < std::size(buf) ? std::wstring(buf, n) : std::wstring();
}

// Resolves the game's file-handle holder (*holder = Win32 HANDLE) to a UTF-8 DOS path.
bool fsHandlePath(void* holder, char* out, size_t capacity) noexcept {
    if (out && capacity > 0) out[0] = '\0';
    if (!holder || !out || capacity == 0) return false;
    HANDLE h = INVALID_HANDLE_VALUE;
    std::memcpy(&h, holder, sizeof h);
    if (!h || h == INVALID_HANDLE_VALUE) return false;
    try {
        std::wstring wide(MAX_PATH, L'\0');
        DWORD len = GetFinalPathNameByHandleW(h, wide.data(), static_cast<DWORD>(wide.size()), VOLUME_NAME_DOS);
        if (len == 0) return false;
        if (len >= wide.size()) {
            wide.resize(static_cast<size_t>(len) + 1, L'\0');
            len = GetFinalPathNameByHandleW(h, wide.data(), static_cast<DWORD>(wide.size()), VOLUME_NAME_DOS);
            if (len == 0 || len >= wide.size()) return false;
        }
        wide.resize(len);
        if (wide.starts_with(L"\\\\?\\UNC\\")) {
            wide.replace(0, 8, L"\\\\");
        } else if (wide.starts_with(L"\\\\?\\")) {
            wide.erase(0, 4);
        }
        const std::string path = utf8(wide);
        if (path.empty() || path.size() + 1 > capacity) return false;
        std::memcpy(out, path.data(), path.size() + 1);
        return true;
    } catch (...) {
        out[0] = '\0';
        return false;
    }
}

intptr_t fieldOffset(const char* name) noexcept {
    uint64_t off = 0;
    if (!lookupGameSymbol(name, OL_CR_BIND_FIELD, off) || off > static_cast<uint64_t>(INTPTR_MAX)) return -1;
    return static_cast<intptr_t>(off);
}

// The game's server-side client id at game.field.client.id; false when the client is null or the field is unbound.
bool clientIdOf(const void* client, uint32_t& id) noexcept {
    if (!client) return false;
    const intptr_t off = fieldOffset("game.field.client.id");
    if (off < 0) {
        logf(OL_LOG_ERROR, "OLP-TCPENV game.field.client.id is unbound");
        return false;
    }
    std::memcpy(&id, static_cast<const uint8_t*>(client) + off, sizeof id);
    return true;
}

struct HostingState {
    std::mutex mutex;
    bool listenerReady = false;
    uint16_t boundPort = 0;
    void* lastSyncGame = nullptr;
    std::unordered_set<uint32_t> activePlayers;
};

HostingState& hostingState() {
    static HostingState state;
    return state;
}

constexpr int kPlayerJoined = 0;
constexpr int kPlayerLeft = 1;

// The core's environment handshake; null for a core that predates the tcpenv callbacks.
const ol_core_callbacks* tcpenvCallbacks() noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    return OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, tcpenvReset) ? &cb : nullptr;
}

bool tcpenvDeliverClientManifest() noexcept {
    const ol_core_callbacks* cb = tcpenvCallbacks();
    if (!cb || !cb->tcpenvDeliverClientManifest) {
        logf(OL_LOG_ERROR, "OLP-TCPENV core has no tcpenvDeliverClientManifest; refusing the TCP/IP join");
        return false;
    }
    return cb->tcpenvDeliverClientManifest(nullptr) != 0;
}

int tcpenvClassifyOutgoing(void* packet) noexcept {
    const ol_core_callbacks* cb = tcpenvCallbacks();
    if (!cb || !cb->tcpenvClassifyOutgoing) {
        logf(OL_LOG_ERROR, "OLP-TCPENV core has no tcpenvClassifyOutgoing; ending the TCP/IP session");
        return OL_TCPENV_OUT_NO_SESSION;
    }
    const intptr_t beginOff = fieldOffset("game.field.byte_span.begin");
    const intptr_t endOff = fieldOffset("game.field.byte_span.end");
    if (!packet || beginOff < 0 || endOff < 0) {
        logf(OL_LOG_ERROR, "OLP-TCPENV classify_outgoing has no packet span (packet=%p begin=%lld end=%lld)", packet,
             static_cast<long long>(beginOff), static_cast<long long>(endOff));
        return OL_TCPENV_OUT_NO_SESSION;
    }
    const uint8_t* begin = nullptr;
    const uint8_t* end = nullptr;
    std::memcpy(&begin, static_cast<const uint8_t*>(packet) + beginOff, sizeof begin);
    std::memcpy(&end, static_cast<const uint8_t*>(packet) + endOff, sizeof end);
    if (end < begin || static_cast<uint64_t>(end - begin) > UINT32_MAX) {
        logf(OL_LOG_ERROR, "OLP-TCPENV classify_outgoing got a malformed span");
        return OL_TCPENV_OUT_NO_SESSION;
    }
    return cb->tcpenvClassifyOutgoing(nullptr, begin, static_cast<uint32_t>(end - begin));
}

bool tcpenvAdmit(void* client, void*) noexcept {
    uint32_t cid = 0;
    if (!clientIdOf(client, cid)) return false;
    const ol_core_callbacks* cb = tcpenvCallbacks();
    if (!cb || !cb->tcpenvAdmit) {
        logf(OL_LOG_ERROR, "OLP-TCPENV core has no tcpenvAdmit; refusing client %u", cid);
        return false;
    }
    return cb->tcpenvAdmit(nullptr, cid) != 0;
}

bool tcpenvIsAdmitted(void* client) noexcept {
    uint32_t cid = 0;
    if (!clientIdOf(client, cid)) return false;
    const ol_core_callbacks* cb = tcpenvCallbacks();
    return cb && cb->tcpenvIsAdmitted && cb->tcpenvIsAdmitted(nullptr, cid) != 0;
}

void tcpenvForgetClient(int32_t clientId) noexcept {
    const ol_core_callbacks* cb = tcpenvCallbacks();
    if (cb && cb->tcpenvForgetClient) cb->tcpenvForgetClient(nullptr, static_cast<uint32_t>(clientId));
}

void tcpenvReset() noexcept {
    const ol_core_callbacks* cb = tcpenvCallbacks();
    if (cb && cb->tcpenvReset) cb->tcpenvReset(nullptr);
}

void hostingListenerReady(uint16_t boundPort) noexcept {
    HostingState& st = hostingState();
    std::lock_guard<std::mutex> lock(st.mutex);
    st.listenerReady = true;
    st.boundPort = boundPort;
    logf(OL_LOG_INFO, "OLP-HOSTING listener_ready port=%u", static_cast<unsigned>(boundPort));
}

void hostingStop() noexcept {
    HostingState& st = hostingState();
    std::lock_guard<std::mutex> lock(st.mutex);
    const uint16_t prevPort = st.boundPort;
    const size_t prevPlayers = st.activePlayers.size();
    st.listenerReady = false;
    st.boundPort = 0;
    st.lastSyncGame = nullptr;
    st.activePlayers.clear();
    logf(OL_LOG_INFO, "OLP-HOSTING stop port=%u players=%zu", static_cast<unsigned>(prevPort), prevPlayers);
}

void hostingPlayerEvent(void* client, int event) noexcept {
    uint32_t cid = 0;
    if (!clientIdOf(client, cid)) return;
    try {
        HostingState& st = hostingState();
        std::lock_guard<std::mutex> lock(st.mutex);
        if (event == kPlayerJoined) {
            st.activePlayers.insert(cid);
            logf(OL_LOG_INFO, "OLP-HOSTING player_joined cid=%u players=%zu", cid, st.activePlayers.size());
        } else if (event == kPlayerLeft) {
            st.activePlayers.erase(cid);
            logf(OL_LOG_INFO, "OLP-HOSTING player_left cid=%u players=%zu", cid, st.activePlayers.size());
        }
    } catch (...) {
    }
    if (event == kPlayerLeft) tcpenvForgetClient(static_cast<int32_t>(cid));
}

void hostingSyncPlayers(void* game) noexcept {
    HostingState& st = hostingState();
    std::lock_guard<std::mutex> lock(st.mutex);
    st.lastSyncGame = game;
}

// The compat export lookupGameSymbol serves under `name` (bound by bindCompatSymbols); null before that.
template <typename F>
F* compatExport(const char* name) noexcept {
    uint64_t address = 0;
    return lookupGameSymbol(name, OL_CR_BIND_FN, address) ? reinterpret_cast<F*>(static_cast<uintptr_t>(address))
                                                          : nullptr;
}

void setTcpIpHostPort(uint16_t port) noexcept {
    if (auto* f = compatExport<void(uint16_t)>("core.fn.set_tcpip_host_port")) f(port);
}

int32_t tcpipListenerState(uint16_t* port, int32_t* error, uint32_t* generation) noexcept {
    if (auto* f = compatExport<int32_t(uint16_t*, int32_t*, uint32_t*)>("core.fn.tcpip_listener_state"))
        return f(port, error, generation);
    if (port) *port = 0;
    if (error) *error = 0;
    if (generation) *generation = 0;
    return 0;
}

uint32_t tcpipJoinAttempts() noexcept {
    auto* f = compatExport<uint32_t()>("core.fn.tcpip_join_attempts");
    return f ? f() : 0u;
}

uint32_t OL_CALL keybindEnumActions(ol_keybind_action_visitor_fn visitor, void* visitorUserData) noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onKeybindEnumActions) || !cb.onKeybindEnumActions) return 0u;
    return cb.onKeybindEnumActions(nullptr, visitor, visitorUserData);
}

uint8_t OL_CALL keybindAssign(int32_t actionId, int32_t slot, uint32_t encodedKey, const char** errOut) noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onKeybindAssign) || !cb.onKeybindAssign) {
        if (errOut) *errOut = nullptr;
        return 0u;
    }
    return cb.onKeybindAssign(nullptr, actionId, slot, encodedKey, errOut);
}

uint8_t OL_CALL keybindClear(int32_t actionId, int32_t slot) noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onKeybindClear) || !cb.onKeybindClear) return 0u;
    return cb.onKeybindClear(nullptr, actionId, slot);
}

const char* OL_CALL keybindActionName(int32_t actionId) noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onKeybindActionName) || !cb.onKeybindActionName) return nullptr;
    return cb.onKeybindActionName(nullptr, actionId);
}

const char* OL_CALL keybindKeyText(int32_t actionId, int32_t slot) noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onKeybindKeyText) || !cb.onKeybindKeyText) return nullptr;
    return cb.onKeybindKeyText(nullptr, actionId, slot);
}

uint8_t OL_CALL keybindIsBound(int32_t actionId, int32_t slot) noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onKeybindIsBound) || !cb.onKeybindIsBound) return 0u;
    return cb.onKeybindIsBound(nullptr, actionId, slot);
}

void OL_CALL keybindPanelEvent(uint32_t eventKind, uint32_t arg) noexcept {
    const ol_core_callbacks& cb = session().callbacks;
    if (!OL_STRUCT_HAS_FIELD(&cb, ol_core_callbacks, onKeybindPanelEvent) || !cb.onKeybindPanelEvent) return;
    cb.onKeybindPanelEvent(nullptr, eventKind, arg);
}

}  // namespace

// The game's own save folder for this launch: <USERPROFILE>\Saved Games\Diablo II Resurrected[\mods\<modinfo savepath>].
const char* activeSaveDirectory() noexcept {
    static const std::string dir = [] {
        const std::wstring profile = envW(L"USERPROFILE");
        if (profile.empty()) return std::string();
        std::wstring root = profile + L"\\Saved Games\\Diablo II Resurrected";
        std::wstring mod = envW(L"OPENLOADER_ACTIVE_MOD");
        if (mod.empty()) mod = envW(L"D2RCORE_ACTIVE_MOD");
        if (!mod.empty()) {
            const std::string savePath = modSaveFolder(readModSavePath(envW(L"OPENLOADER_GAME_DIR"), mod), utf8(mod));
            std::wstring wide(savePath.size() + 1, L'\0');
            wide.resize(static_cast<size_t>(MultiByteToWideChar(CP_UTF8, 0, savePath.data(), static_cast<int>(savePath.size()), wide.data(), static_cast<int>(wide.size()))));
            root += L"\\mods\\" + wide;
        }
        return utf8(root);
    }();
    return dir.empty() ? nullptr : dir.c_str();
}

void setCoreDebugModePolicyDisabled(bool disabled) noexcept {
    g_debugModePolicyDisabled.store(disabled, std::memory_order_release);
}

void setShutdownStageCallback(olp_stage_shutdown_fn callback, void* context) noexcept {
    g_shutdownStageCtx.store(context, std::memory_order_release);
    g_shutdownStageCb.store(callback, std::memory_order_release);
}

const olp_binding* coreCallbacks(size_t* count) {
    void* const combat = combatTable();
    g_debugDisabledByMod = combatModDisabledDebug();
    static const olp_binding kCallbacks[] = {
        fn("core.log.info", &compatInfo),
        fn("core.log.warn", &compatWarn),
        fn("core.log.error", &compatError),
        fn("core.thread.set_ui_thread", &setUiThread),
        fn("core.lifecycle.ui_frame", &uiFrame),
        fn("core.overlay.render_plugin_frame", &renderPluginFrame),
        fn("core.input.key_event", &keyEvent),
        fn("core.plugins.server_game_tick", &serverGameTick),
        fn("core.reload.on_game_created", &gameCreated),
        fn("core.reload.on_regions_releasing", &regionsReleasing),
        fn("core.herald.forget_game", &forgetGame),
        fn("core.reload.room_flags", &roomFlags),
        fn("core.reload.suppress_room_population", &suppressRoomPopulation),
        fn("core.mirror.suppress_unit", &suppressUnit),
        fn("core.mirror.suppress_instance", &suppressInstance),
        fn("core.debug.mod_disabled_debug", &modDisabledDebug),
        fn("core.debug.policy_disabled_debug", &policyDisabledDebug),
        fn("core.fn.devlog", &devlogEnabled),
        fn("core.fn.dispatch_monster_death", &dispatchMonsterDeath),
        fn("core.fn.get_config_dir_utf8", &configDirUtf8),
        fn("core.fn.get_console_suppression", &consoleSuppression),
        fn("core.fn.get_local_time", &localTime),
        fn("core.fn.log", &consoleLog),
        fn("core.fn.check_inventory_page", &checkInventoryPage),
        fn("core.fn.console_close", &consoleClose),
        fn("core.fn.console_print_line", &consolePrintLine),
        fn("core.fn.console_scroll_down", &consoleScrollDown),
        fn("core.fn.console_scroll_up", &consoleScrollUp),
        fn("core.fn.console_tab_complete", &consoleTabComplete),
        fn("core.fn.dbg_queue_pop_oldest", &dbgQueuePopOldest),
        fn("core.fn.dbg_queue_take_dropped", &dbgQueueTakeDropped),
        fn("core.fn.draw_mod_icon", &drawModIcon),
        fn("core.fn.encounter_cheat_helper", &encounterCheatHelper),
        fn("core.fn.get_async_key_state", &asyncKeyState),
        fn("core.fn.is_loader_plugin_message", &isLoaderPluginMessage),
        fn("core.fn.active_save_directory", &activeSaveDirectory),
        fn("core.fn.leave_critical_section", &leaveCriticalSection),
        fn("core.fn.refresh_mod_settings", &refreshModSettings),
        fn("core.fn.set_tcpip_host_port", &setTcpIpHostPort),
        fn("core.fn.tcpip_listener_state", &tcpipListenerState),
        fn("core.fn.tcpip_join_attempts", &tcpipJoinAttempts),
        fn("core.fn.log_init_stage", &stageLog),
        fn("core.fn.log_plugin_fault", &logPluginFault),
        fn("core.fn.map_id_ranges", &mapIdRanges),
        fn("core.fn.parse_cheatsettings", &parseCheatsettings),
        fn("core.fn.plugin_channel_client_packet", &pluginChannelClientPacket),
        fn("core.fn.plugin_channel_server_packet", &pluginChannelServerPacket),
        fn("core.fn.read_plugin_resource", &readPluginResource),
        fn("core.fn.srw_acquire_shared", &srwAcquireShared),
        fn("core.fn.srw_release_shared", &srwReleaseShared),
        fn("core.paths.stash_placeholder_definition", &stashPlaceholderDefinitionPath),
        fn("core.fault.in_gameplay", &faultInGameplay),
        fn("core.fault.end_process", &faultEndProcess),
        fn("core.fs.handle_path", &fsHandlePath),
        fn("core.settings.china_region", &chinaRegion),
        fn("game.fn.model_component_asset_name", &modelComponentAssetName),
        fn("core.tcpenv.admit", &tcpenvAdmit),
        fn("core.tcpenv.classify_outgoing", &tcpenvClassifyOutgoing),
        fn("core.tcpenv.deliver_client_manifest", &tcpenvDeliverClientManifest),
        fn("core.tcpenv.forget_client", &tcpenvForgetClient),
        fn("core.tcpenv.is_admitted", &tcpenvIsAdmitted),
        fn("core.tcpenv.reset", &tcpenvReset),
        fn("core.hosting.listener_ready", &hostingListenerReady),
        fn("core.hosting.player_event", &hostingPlayerEvent),
        fn("core.hosting.stop", &hostingStop),
        fn("core.hosting.sync_players", &hostingSyncPlayers),
        fn("core.keybind.enum_actions", &keybindEnumActions),
        fn("core.keybind.assign", &keybindAssign),
        fn("core.keybind.clear", &keybindClear),
        fn("core.keybind.action_name", &keybindActionName),
        fn("core.keybind.key_text", &keybindKeyText),
        fn("core.keybind.is_bound", &keybindIsBound),
        fn("core.keybind.panel_event", &keybindPanelEvent),
        var("core.combat", combat),
        var("core.var.debug_disabled_by_mod", &g_debugDisabledByMod),
        var("core.var.reload_restart_active", &g_reloadRestartActive),
    };
    *count = sizeof kCallbacks / sizeof kCallbacks[0];
    return kCallbacks;
}

bool checkCoreFns(const olp_binding* bindings, size_t count, std::string& err) {
    uint32_t wired = 0;
    bool ok = true;
    for (const CoreFnSpec& spec : kCoreFns) {
        bool found = false;
        for (size_t i = 0; i < count && !found; ++i)
            found = bindings[i].kind == OLP_BIND_FN && bindings[i].value && std::strcmp(bindings[i].name, spec.name) == 0;
        if (found) {
            ++wired;
            continue;
        }
        logf(spec.required ? OL_LOG_ERROR : OL_LOG_WARN, "OLP-CORE-FN null name=%s group=%s required=%s", spec.name,
             spec.group, spec.required ? "yes" : "no");
        if (spec.required && ok) err = std::string("required host callback ") + spec.name + " is null";
        ok = ok && !spec.required;
    }
    logf(OL_LOG_INFO, "OLP-CORE-FN wired=%u/%zu", wired, std::size(kCoreFns));
    return ok;
}

}  // namespace olp::host
