// PRIVATE. Internals of ol_private_host.dll.
#pragma once

#include "../clean91923/clean91923_loader.hpp"
#include "../clean91923/clean91923_patches.hpp"
#include "olp/bindings.h"
#include "olp/host_api.h"

#include <atomic>
#include <filesystem>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

struct sockaddr;
struct ol_ui_ext_core_hooks;

namespace olp::integrity {
struct VerifiedFile;
}

namespace olp::guard {

enum class BindAction : uint8_t {
    Allow = 0,
    RewriteToLoopback = 1,
    Refuse = 2,
};

struct BindDecision {
    BindAction action = BindAction::Refuse;
    int errorCode = 0;
};

struct PeerDecision {
    bool allow = false;
    int errorCode = 0;
};

bool isLoopback(const sockaddr* addr, int len) noexcept;
bool isPrivateLan(const sockaddr* addr, int len) noexcept;
bool isAllowedPeer(const sockaddr* addr, int len, olp_net_policy policy) noexcept;

BindDecision evaluateBind(const sockaddr* addr, int len, olp_net_policy policy) noexcept;
PeerDecision evaluateConnect(const sockaddr* addr, int len, olp_net_policy policy) noexcept;
PeerDecision evaluateSendTo(const sockaddr* addr, int len, olp_net_policy policy) noexcept;
PeerDecision evaluateAcceptPeer(const sockaddr* addr, int len, olp_net_policy policy) noexcept;
PeerDecision evaluateHostLookupA(const char* nodeName, bool allowNullPassive, olp_net_policy policy) noexcept;
PeerDecision evaluateHostLookupW(const wchar_t* nodeName, bool allowNullPassive, olp_net_policy policy) noexcept;

void setNetPolicy(olp_net_policy policy) noexcept;
olp_net_policy netPolicy() noexcept;

}  // namespace olp::guard

namespace olp::host {

// ---- log sink ------------------------------------------------------------

class LogSink {
public:
    bool open(const std::string& path, std::string& err);
    void write(int32_t level, const char* subsystem, const char* message) noexcept;
    void close() noexcept;
    bool readyVerified() const noexcept { return readyVerified_.load(); }
    bool readySeen() const noexcept { return readySeen_.load(); }
    uint32_t errorLines() const noexcept { return errorLines_.load(); }

private:
    std::mutex mutex_;
    void* file_ = nullptr; // FILE*
    std::atomic<bool> readySeen_{false};
    std::atomic<bool> readyVerified_{false};
    std::atomic<uint32_t> errorLines_{0};
};

void logf(int32_t level, const char* fmt, ...) noexcept;
std::filesystem::path utf8Path(const std::string& utf8);

// ---- game-thread task queue (many producers, one consumer) --------------

class TaskQueue {
public:
    int32_t post(ol_task_fn task, void* context) noexcept;
    void drain() noexcept;            // game thread only
    void closeAndDiscard() noexcept;  // no task runs after this returns
    uint64_t posted() const noexcept { return posted_.load(); }
    uint64_t ran() const noexcept { return ran_.load(); }
    uint64_t discarded() const noexcept { return discarded_.load(); }

private:
    struct Task {
        ol_task_fn fn;
        void* context;
    };
    std::mutex mutex_;
    std::vector<Task> pending_;
    bool open_ = true;
    std::atomic<uint64_t> posted_{0}, ran_{0}, discarded_{0};
};

// ---- manifest index and binding table -----------------------------------

struct ManifestEntry {
    std::string section;
    std::string name;
    std::string kind;
    uint32_t rva = 0;
    uint32_t length = 0;
    std::vector<uint8_t> mask; // length bytes, 0xFF or 0x00
    std::string sha256;
};

struct ManifestIndex {
    std::string imageKey;
    std::map<std::string, ManifestEntry> entries;
};

bool loadManifestIndex(const std::string& path, ManifestIndex& out, std::string& err);
// The same parse over bytes the pinned-integrity check already verified.
bool loadManifestIndex(const std::vector<olp::integrity::VerifiedFile>& files, ManifestIndex& out, std::string& err);
bool verifyManifestEntry(const ManifestEntry& e, const uint8_t* base, size_t size, std::string& err);

inline constexpr const char* kCmdLineW = "game.var.launch_command_line_w";
inline constexpr const char* kCmdLineA = "game.var.launch_command_line_a";
inline constexpr const char* kModulePathW = "game.var.launch_module_path_w";
inline constexpr const char* kModulePathA = "game.var.launch_module_path_a";

// ---- site drivers ---------------------------------------------------------

enum SiteKind : uint32_t { kSiteFrame = 0, kSiteUi = 1, kSiteCreate = 2, kSiteDestroy = 3, kSiteCount = 4 };

struct DriverSite {
    const char* manifestName = nullptr;
    uint8_t* target = nullptr;
    uint8_t snapshot[16]{};
    bool installed = false;
};

bool installDrivers(DriverSite (&sites)[kSiteCount], std::string& err);
void removeDrivers(DriverSite (&sites)[kSiteCount]) noexcept;
void setDriversActive(bool active) noexcept;
void prepareUiMessagePostHook(const olp_bindings_t* table, uint8_t* base, size_t size) noexcept;
void installUiMessagePostHook() noexcept;
void removeUiMessagePostHook() noexcept;
void verifyUiMessagePostSite(uint32_t& checked, uint32_t& restored) noexcept;
void setCustomTownLevelCallback(ol_is_custom_town_level_cb cb) noexcept;
void prepareTownLevelHook(const olp_bindings_t* table, uint8_t* base, size_t size) noexcept;
void installTownLevelHook() noexcept;
void removeTownLevelHook() noexcept;
void verifyTownLevelSite(uint32_t& checked, uint32_t& restored) noexcept;
bool installExitProcessHook(olp_exit_teardown_fn callback, void* context, std::string& err);
void removeExitProcessHook() noexcept;
void verifyExitProcessSite(uint32_t& checked, uint32_t& restored) noexcept;
void setShutdownStageCallback(olp_stage_shutdown_fn callback, void* context) noexcept;
void setCoreDebugModeConfig(bool enabled) noexcept;
bool coreDebugModeConfig() noexcept;
void setCoreDebugModePolicyDisabled(bool disabled) noexcept;

// ---- core.* host interfaces ----------------------------------------------

const olp_binding* coreCallbacks(size_t* count);
// Logs each core.fn the compat core queries that the bindings leave null; false (err set) when a required one is.
bool checkCoreFns(const olp_binding* bindings, size_t count, std::string& err);

// svc.item_interaction.* hooks: container, page, cell and modifiers for the core's onItemGridEvent.
const olp_binding* itemGridBindings(size_t* count);
void resetItemGridForTests() noexcept;
const olp_binding* inventoryPageBindings(size_t* count);

// ---- core.combat -------------------------------------------------------------

void* combatTable() noexcept;  // installs the public provider on first use and returns the core.combat table
bool combatModDisabledDebug() noexcept;
void combatGameplay(bool active) noexcept;  // between game create and destroy a provider fault ends the process
void combatRefresh() noexcept;
void combatUninstall() noexcept;
bool faultInGameplay() noexcept;  // core.fault.in_gameplay
[[noreturn]] void faultEndProcess(const char* where) noexcept;  // core.fault.end_process

// ---- [d2rcore.*] mod settings -----------------------------------------------

}  // namespace olp::host
namespace openloader::compat {
class ModSettingsSource;
}
namespace olp::host {
using SyncDisplayItemLevelsFn = void (*)(void);
openloader::compat::ModSettingsSource* modSettingsSource();  // the active mod's d2rloader.toml
const olp_binding* settingsBindings(size_t* count);  // installs the public SettingsHost on first use
void setSyncDisplayItemLevels(SyncDisplayItemLevelsFn fn) noexcept;
void refreshModSettings() noexcept;
void settingsUninstall() noexcept;

// ---- game allocator adapter ------------------------------------------------

// Resolves game.fn.default_allocator from the table; false (err set) when it is missing or not an in-image fn.
bool bindGameAllocator(const olp_bindings_t* table, uint8_t* base, size_t size, std::string& err);
const olp_binding* gameAllocatorBindings(size_t* count);

// ---- host.uiExt backend -----------------------------------------------------

const ol_ui_ext_backend* uiExtBackend() noexcept;
void resetUiExtBackend() noexcept;
// Test hook: copies the bound core hooks and context; false when none are bound.
bool uiExtBindingForTest(ol_ui_ext_core_hooks* hooks, void** context) noexcept;

// ---- DC-4 import guard ----------------------------------------------------

struct ImageGuardSlots {
    uint32_t socket = 0;         // WS2_32 slots under the net policy
    uint32_t processLaunch = 0;  // CreateProcessA/W, WinExec, ShellExecute[Ex]A/W slots that always refuse
};
// False (err set, nothing left patched) when the headers are unreadable or a slot cannot be written.
bool installImageGuard(uint8_t* base, size_t size, olp_net_policy policy, ImageGuardSlots& slots, std::string& err);
void removeImageGuard() noexcept;
uint64_t processLaunchRefusals() noexcept;  // refused launches since the process started

// ---- session ----------------------------------------------------------------

struct Session {
    const olp_profile_desc* profile = nullptr;
    olp_net_policy netPolicy = OLP_NET_LOOPBACK;
    bool crashDumps = true;           // [core] crash_dumps
    LogSink log;
    ManifestIndex manifest;
    std::string tableBytes;           // PV-BIND table as read once; the compat DLL applies these bytes, the host checks them
    olp_bindings_t* table = nullptr;
    uint8_t* base = nullptr;
    size_t size = 0;
    void* compatModule = nullptr;
    olp::clean91923::LoadedPatchTable clean91923Table;
    olp::clean91923::AppliedState clean91923;
    olp::clean91923::ApplyStats clean91923Stats{};
    std::atomic<bool> inExitProcessTeardown{false};
    ol_core_callbacks callbacks{};
    TaskQueue queue;
    DriverSite sites[kSiteCount];
    std::atomic<uint64_t> frames{0}, uiFrames{0}, creates{0}, destroys{0};
    std::atomic<uint32_t> sessionId{0};
    uint32_t bindingsLoaded = 0, bindingsStubbed = 0, anchorsVerified = 0, unanchored = 0, guardSites = 0;
    uint32_t driversInstalled = 0, sitesRestored = 0, sitesChecked = 0;
    olp_compat_report compat{};
};

Session& session();
const olp_profile_desc* findProfile(const char* name);
const olp_profile_desc* profileTable(size_t* count);

}  // namespace olp::host
