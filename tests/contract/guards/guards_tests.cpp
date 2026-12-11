// Contract tests for core/guards: guard policy [LH-09], guard detours [LH-10, LH-11, SP-03].
// Standalone: builds on Linux with g++ C++20 (no Windows APIs, no Wine).

#include <openloader_guards/guard_policy.hpp>
#include <openloader_guards/guard_lane.hpp>
#include <openloader_internal/hook_service.h>

#include <openloader_boot/attach_plan.hpp>

#include "guard_settings.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <functional>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

// ---- minimal test runner (no Windows deps) ----

namespace {

struct TestFailure { std::string text; };
struct Case { const char* name; void (*run)(); };

void fail(const char* file, int line, const std::string& what) {
    throw TestFailure{std::string(file) + ":" + std::to_string(line) + ": " + what};
}

#define CHECK(cond) do { if (!(cond)) fail(__FILE__, __LINE__, #cond); } while (0)
#define CHECK_EQ(actual, expected) do {                            \
    const auto a_ = (actual); const auto e_ = (expected);         \
    if (!(a_ == e_)) {                                            \
        std::ostringstream s_;                                     \
        s_ << #actual << " == " << #expected << " (actual: " << a_ << ", expected: " << e_ << ")"; \
        fail(__FILE__, __LINE__, s_.str());                        \
    }                                                              \
} while (0)

int runAll(const std::vector<Case>& cases, int argc, char** argv) {
    int failed = 0;
    for (const Case& c : cases) {
        if (argc > 1 && std::strcmp(argv[1], c.name) != 0) continue;
        try {
            c.run();
            std::printf("PASS %s\n", c.name);
        } catch (const TestFailure& f) {
            std::printf("FAIL %s: %s\n", c.name, f.text.c_str());
            ++failed;
        } catch (...) {
            std::printf("FAIL %s: unexpected exception\n", c.name);
            ++failed;
        }
        std::fflush(stdout);
    }
    std::printf("%s: %d failed of %zu\n", failed == 0 ? "OK" : "FAILED", failed, cases.size());
    return failed == 0 ? 0 : 1;
}

// ---- mock host services ----

using namespace openloader;
using namespace openloader::internal;
using namespace openloader::guards;

struct LogEntry {
    int32_t level;
    std::string subsystem;
    std::string message;
};

std::vector<LogEntry> g_logs;
std::mutex g_logMutex;

class MockHostServices final : public HostServices {
public:
    struct Snap : AttachSnapshot {};
    Snap snap_;

    const AttachSnapshot& attach() const noexcept override { return snap_; }
    bool hasLogSink() const noexcept override { return true; }
    bool hasPostToGameThread() const noexcept override { return false; }
    bool hasVfsRead() const noexcept override { return false; }
    bool hasGameSymbols() const noexcept override { return false; }
    int32_t resolveGameSymbol(const char*, ol_symbol_kind_t, uint64_t*) noexcept override { return OL_SYM_NOT_FOUND; }

    void log(ol_log_level_t level, const char* subsystem, const char* message) noexcept override {
        std::lock_guard<std::mutex> lock(g_logMutex);
        g_logs.push_back({level, subsystem ? subsystem : "", message ? message : ""});
    }
    int32_t postToGameThread(ol_task_fn, void*) noexcept override { return OL_ERR_UNAVAILABLE; }
    int32_t vfsRead(const char*, void*, size_t, size_t*) noexcept override { return OL_ERR_UNAVAILABLE; }
};

// ---- mock hook service ----

struct MockHookCall {
    std::string site;
    HookPlacement placement;
    int32_t priority;
    void* detour;
    void** next;
};

std::vector<MockHookCall> g_hookCalls;
HookStatus g_installStatus = HookStatus::Ok;
HookLinkId g_nextLinkId = 0;

class MockHookService final : public HookService {
public:
    HookStatus install(const HookRequest& request, HookLinkId& outId) noexcept override {
        MockHookCall call;
        call.site = std::string(request.site);
        call.placement = request.placement;
        call.priority = request.priority;
        call.detour = request.detour;
        call.next = request.next;
        g_hookCalls.push_back(call);
        if (g_installStatus != HookStatus::Ok) return g_installStatus;
        outId = ++g_nextLinkId;
        return HookStatus::Ok;
    }
    HookStatus remove(HookLinkId, std::chrono::milliseconds) noexcept override {
        return HookStatus::Ok;
    }
    HookStatus removeOwner(OwnerToken, std::chrono::milliseconds) noexcept override {
        return HookStatus::Ok;
    }
    size_t queryChain(std::string_view, HookLinkInfo*, size_t) const noexcept override { return 0; }
    bool attachPhaseOpen() const noexcept override { return true; }
};

void resetMocks() {
    g_logs.clear();
    g_hookCalls.clear();
    g_installStatus = HookStatus::Ok;
    g_nextLinkId = 0;
}

int logCount(const std::string& prefix) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    int count = 0;
    for (const auto& e : g_logs) {
        if (e.message.find(prefix) == 0) ++count;
    }
    return count;
}

std::string firstLog(const std::string& prefix) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    for (const auto& e : g_logs) {
        if (e.message.find(prefix) != std::string::npos) return e.message;
    }
    return "";
}

// ---- generic site function for detour tests ----

using SiteFn = uint64_t(*)(uint64_t, uint64_t, uint64_t, uint64_t);

uint64_t g_originalCalls = 0;
uint64_t g_originalReturn = 42;

uint64_t originalFn(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
    ++g_originalCalls;
    (void)a0; (void)a1; (void)a2; (void)a3;
    return g_originalReturn;
}

// ---- tests ----

void policyParsing() {
    GuardPolicy p;
    CHECK(parseGuardPolicy("log", p)); CHECK(p == GuardPolicy::Log);
    CHECK(parseGuardPolicy("abort", p)); CHECK(p == GuardPolicy::Abort);
    CHECK(parseGuardPolicy("ignore", p)); CHECK(p == GuardPolicy::Ignore);
    CHECK(parseGuardPolicy("LOG", p)); CHECK(p == GuardPolicy::Log);
    CHECK(!parseGuardPolicy("invalid", p));
    CHECK(!parseGuardPolicy("", p));
}

void kindParsing() {
    GuardKind k;
    CHECK(parseGuardKind("null_arg", k)); CHECK(k == GuardKind::NullArg);
    CHECK(parseGuardKind("range_arg", k)); CHECK(k == GuardKind::RangeArg);
    CHECK(parseGuardKind("null_return", k)); CHECK(k == GuardKind::NullReturn);
    CHECK(parseGuardKind("fail_return", k)); CHECK(k == GuardKind::FailReturn);
    CHECK(!parseGuardKind("invalid", k));
}

void policyNames() {
    CHECK_EQ(std::string(guardPolicyName(GuardPolicy::Log)), std::string("log"));
    CHECK_EQ(std::string(guardPolicyName(GuardPolicy::Abort)), std::string("abort"));
    CHECK_EQ(std::string(guardPolicyName(GuardPolicy::Ignore)), std::string("ignore"));
}

void kindNames() {
    CHECK_EQ(std::string(guardKindName(GuardKind::NullArg)), std::string("null_arg"));
    CHECK_EQ(std::string(guardKindName(GuardKind::RangeArg)), std::string("range_arg"));
    CHECK_EQ(std::string(guardKindName(GuardKind::NullReturn)), std::string("null_return"));
    CHECK_EQ(std::string(guardKindName(GuardKind::FailReturn)), std::string("fail_return"));
}

void installGuardsOnHookService() {
    resetMocks();
    MockHookService hooks;
    MockHostServices services;

    GuardSettings settings;
    settings.enable = true;
    settings.defaultPolicy = GuardPolicy::Log;
    settings.guards.push_back({"guard.null_dispatch", GuardKind::NullArg, 0, 0, 0, GuardPolicy::Log});
    settings.guards.push_back({"guard.get_act", GuardKind::NullReturn, 0, 0, 0, GuardPolicy::Log});
    settings.guards.push_back({"guard.table_load", GuardKind::FailReturn, 0, 0, 0, GuardPolicy::Log});

    GuardLane lane;
    const auto counts = lane.install(hooks, services, settings);

    CHECK_EQ(counts.installed, 3u);
    CHECK_EQ(counts.failed, 0u);
    CHECK_EQ(lane.installed(), 3u);
    CHECK_EQ(g_hookCalls.size(), size_t{3});

    for (const auto& call : g_hookCalls) {
        CHECK(call.placement == HookPlacement::Replace);
        CHECK(call.priority == -1000);
        CHECK(call.detour != nullptr);
        CHECK(call.next != nullptr);
    }
    CHECK_EQ(g_hookCalls[0].site, std::string("guard.null_dispatch"));
    CHECK_EQ(g_hookCalls[1].site, std::string("guard.get_act"));
    CHECK_EQ(g_hookCalls[2].site, std::string("guard.table_load"));

    CHECK_EQ(logCount("OL-GUARD-INSTALLED"), 3);
}

void disabledGuardsInstallNothing() {
    resetMocks();
    MockHookService hooks;
    MockHostServices services;

    GuardSettings settings;
    settings.enable = false;
    settings.guards.push_back({"guard.null_dispatch", GuardKind::NullArg, 0, 0, 0, GuardPolicy::Log});

    GuardLane lane;
    const auto counts = lane.install(hooks, services, settings);

    CHECK_EQ(counts.installed, 0u);
    CHECK_EQ(lane.installed(), 0u);
    CHECK(g_hookCalls.empty());
}

void emptyGuardsInstallNothing() {
    resetMocks();
    MockHookService hooks;
    MockHostServices services;

    GuardSettings settings;
    settings.enable = true;

    GuardLane lane;
    const auto counts = lane.install(hooks, services, settings);

    CHECK_EQ(counts.installed, 0u);
    CHECK(g_hookCalls.empty());
}

void installFailureIsLogged() {
    resetMocks();
    g_installStatus = HookStatus::UnknownSite;
    MockHookService hooks;
    MockHostServices services;

    GuardSettings settings;
    settings.enable = true;
    settings.guards.push_back({"guard.nonexistent", GuardKind::NullArg, 0, 0, 0, GuardPolicy::Log});

    GuardLane lane;
    const auto counts = lane.install(hooks, services, settings);

    CHECK_EQ(counts.installed, 0u);
    CHECK_EQ(counts.failed, 1u);
    CHECK_EQ(logCount("OL-GUARD-FAILED"), 1);
    CHECK(firstLog("OL-GUARD-FAILED").find("unknown-site") != std::string::npos);
}

void nullArgGuardFiresOnZero() {
    resetMocks();
    MockHookService hooks;
    MockHostServices services;

    GuardSettings settings;
    settings.enable = true;
    settings.guards.push_back({"guard.null_dispatch", GuardKind::NullArg, 0, 0, 99, GuardPolicy::Log});

    GuardLane lane;
    lane.install(hooks, services, settings);
    CHECK_EQ(g_hookCalls.size(), size_t{1});

    // Wire up the original function
    *g_hookCalls[0].next = reinterpret_cast<void*>(&originalFn);
    g_originalCalls = 0;
    g_originalReturn = 42;
    auto detour = reinterpret_cast<SiteFn>(g_hookCalls[0].detour);

    // arg0 == 0: guard should fire, return safe value, NOT call original
    g_logs.clear();
    uint64_t result = detour(0, 1, 2, 3);
    CHECK_EQ(result, uint64_t{99});
    CHECK_EQ(g_originalCalls, uint64_t{0});
    CHECK_EQ(logCount("OL-GUARD site=guard.null_dispatch"), 1);

    // arg0 != 0: guard should forward to original
    g_logs.clear();
    result = detour(1, 2, 3, 4);
    CHECK_EQ(result, uint64_t{42});
    CHECK_EQ(g_originalCalls, uint64_t{1});
    CHECK_EQ(logCount("OL-GUARD site=guard.null_dispatch"), 0);
}

void rangeArgGuardFiresAboveThreshold() {
    resetMocks();
    MockHookService hooks;
    MockHostServices services;

    GuardSettings settings;
    settings.enable = true;
    // check arg1 > 100
    settings.guards.push_back({"guard.sound_range", GuardKind::RangeArg, 1, 100, 0, GuardPolicy::Log});

    GuardLane lane;
    lane.install(hooks, services, settings);
    *g_hookCalls[0].next = reinterpret_cast<void*>(&originalFn);
    g_originalCalls = 0;
    g_originalReturn = 55;
    auto detour = reinterpret_cast<SiteFn>(g_hookCalls[0].detour);

    // arg1 == 101 > 100: guard fires
    g_logs.clear();
    uint64_t result = detour(1, 101, 2, 3);
    CHECK_EQ(result, uint64_t{0});
    CHECK_EQ(g_originalCalls, uint64_t{0});
    CHECK_EQ(logCount("OL-GUARD site="), 1);

    // arg1 == 50 <= 100: forward to original
    g_logs.clear();
    result = detour(1, 50, 2, 3);
    CHECK_EQ(result, uint64_t{55});
    CHECK_EQ(g_originalCalls, uint64_t{1});
}

void nullReturnGuardFiresOnZeroReturn() {
    resetMocks();
    MockHookService hooks;
    MockHostServices services;

    GuardSettings settings;
    settings.enable = true;
    settings.guards.push_back({"guard.get_act", GuardKind::NullReturn, 0, 0, 1, GuardPolicy::Log});

    GuardLane lane;
    lane.install(hooks, services, settings);
    *g_hookCalls[0].next = reinterpret_cast<void*>(&originalFn);
    auto detour = reinterpret_cast<SiteFn>(g_hookCalls[0].detour);

    // Original returns 0: guard fires, substitutes safe return
    g_originalReturn = 0;
    g_originalCalls = 0;
    g_logs.clear();
    uint64_t result = detour(1, 2, 3, 4);
    CHECK_EQ(result, uint64_t{1});
    CHECK_EQ(g_originalCalls, uint64_t{1}); // original IS called (NullReturn checks AFTER)
    CHECK_EQ(logCount("OL-GUARD site="), 1);

    // Original returns 42: guard does not fire
    g_logs.clear();
    g_originalReturn = 42;
    g_originalCalls = 0;
    result = detour(1, 2, 3, 4);
    CHECK_EQ(result, uint64_t{42});
    CHECK_EQ(g_originalCalls, uint64_t{1});
    CHECK_EQ(logCount("OL-GUARD site="), 0);
}

void failReturnGuardFiresOnNegativeReturn() {
    resetMocks();
    MockHookService hooks;
    MockHostServices services;

    GuardSettings settings;
    settings.enable = true;
    settings.guards.push_back({"guard.table_load", GuardKind::FailReturn, 0, 0, 0, GuardPolicy::Log});

    GuardLane lane;
    lane.install(hooks, services, settings);
    *g_hookCalls[0].next = reinterpret_cast<void*>(&originalFn);
    auto detour = reinterpret_cast<SiteFn>(g_hookCalls[0].detour);

    // Original returns -1 (as int64): guard fires
    g_originalReturn = static_cast<uint64_t>(static_cast<int64_t>(-1));
    g_originalCalls = 0;
    g_logs.clear();
    uint64_t result = detour(1, 2, 3, 4);
    CHECK_EQ(result, uint64_t{0});
    CHECK_EQ(g_originalCalls, uint64_t{1});
    CHECK_EQ(logCount("OL-GUARD site="), 1);

    // Original returns 42 (positive): guard does not fire
    g_logs.clear();
    g_originalReturn = 42;
    g_originalCalls = 0;
    result = detour(1, 2, 3, 4);
    CHECK_EQ(result, uint64_t{42});
    CHECK_EQ(logCount("OL-GUARD site="), 0);
}

void ignorePolicyNoLog() {
    resetMocks();
    MockHookService hooks;
    MockHostServices services;

    GuardSettings settings;
    settings.enable = true;
    settings.guards.push_back({"guard.null_dispatch", GuardKind::NullArg, 0, 0, 77, GuardPolicy::Ignore});

    GuardLane lane;
    lane.install(hooks, services, settings);
    *g_hookCalls[0].next = reinterpret_cast<void*>(&originalFn);
    auto detour = reinterpret_cast<SiteFn>(g_hookCalls[0].detour);

    // Guard fires but policy is Ignore: no log, returns safe value
    g_logs.clear();
    uint64_t result = detour(0, 1, 2, 3);
    CHECK_EQ(result, uint64_t{77});
    CHECK_EQ(logCount("OL-GUARD site="), 0);
    CHECK(lane.totalFired() > 0);
}

void guardRemoveCleansUp() {
    resetMocks();
    MockHookService hooks;
    MockHostServices services;

    GuardSettings settings;
    settings.enable = true;
    settings.guards.push_back({"guard.null_dispatch", GuardKind::NullArg, 0, 0, 0, GuardPolicy::Log});
    settings.guards.push_back({"guard.get_act", GuardKind::NullReturn, 0, 0, 0, GuardPolicy::Log});

    GuardLane lane;
    lane.install(hooks, services, settings);
    CHECK_EQ(lane.installed(), 2u);

    lane.remove(hooks, services);
    CHECK_EQ(lane.installed(), 0u);
}

void multipleGuardsIndependent() {
    resetMocks();
    MockHookService hooks;
    MockHostServices services;

    GuardSettings settings;
    settings.enable = true;
    settings.guards.push_back({"guard.null_dispatch", GuardKind::NullArg, 0, 0, 10, GuardPolicy::Log});
    settings.guards.push_back({"guard.get_act", GuardKind::NullReturn, 0, 0, 20, GuardPolicy::Log});

    GuardLane lane;
    lane.install(hooks, services, settings);
    CHECK_EQ(g_hookCalls.size(), size_t{2});

    // Set up both originals
    *g_hookCalls[0].next = reinterpret_cast<void*>(&originalFn);
    *g_hookCalls[1].next = reinterpret_cast<void*>(&originalFn);

    auto detour0 = reinterpret_cast<SiteFn>(g_hookCalls[0].detour);
    auto detour1 = reinterpret_cast<SiteFn>(g_hookCalls[1].detour);

    // Guard 0: null arg fires
    g_originalReturn = 42;
    g_originalCalls = 0;
    CHECK_EQ(detour0(0, 1, 2, 3), uint64_t{10});
    CHECK_EQ(g_originalCalls, uint64_t{0});

    // Guard 1: null return fires
    g_originalReturn = 0;
    g_originalCalls = 0;
    CHECK_EQ(detour1(1, 2, 3, 4), uint64_t{20});
    CHECK_EQ(g_originalCalls, uint64_t{1});

    // Guard 0 safe path
    g_originalReturn = 55;
    g_originalCalls = 0;
    CHECK_EQ(detour0(5, 1, 2, 3), uint64_t{55});
    CHECK_EQ(g_originalCalls, uint64_t{1});
}

void abortPolicyWithNoDialogsLogsAndReturns() {
    resetMocks();
    MockHookService hooks;
    MockHostServices services;

    GuardSettings settings;
    settings.enable = true;
    settings.noDialogs = true;
    settings.guards.push_back({"guard.null_dispatch", GuardKind::NullArg, 0, 0, 13, GuardPolicy::Abort});

    GuardLane lane;
    const auto counts = lane.install(hooks, services, settings);
    CHECK_EQ(counts.installed, 1u);
    CHECK(firstLog("OL-GUARD-INSTALLED").find("policy=abort action=log no_dialogs=1") != std::string::npos);
    *g_hookCalls[0].next = reinterpret_cast<void*>(&originalFn);
    auto detour = reinterpret_cast<SiteFn>(g_hookCalls[0].detour);

    // Guard fires with Abort under no_dialogs: logged at ERROR, safe value returned, process keeps running.
    g_logs.clear();
    g_originalCalls = 0;
    const uint64_t result = detour(0, 1, 2, 3);
    CHECK_EQ(result, uint64_t{13});
    CHECK_EQ(g_originalCalls, uint64_t{0});
    CHECK_EQ(logCount("OL-GUARD site="), 1);
    CHECK_EQ(g_logs[0].level, static_cast<int32_t>(OL_LOG_ERROR));
    CHECK(g_logs[0].message.find("policy=abort") != std::string::npos);
    CHECK(g_logs[0].message.find("action=log no_dialogs=1") != std::string::npos);
    CHECK_EQ(lane.totalFired(), uint64_t{1});

    // Fires again: still no abort.
    CHECK_EQ(detour(0, 1, 2, 3), uint64_t{13});
    CHECK_EQ(logCount("OL-GUARD site="), 2);
    lane.remove(hooks, services);
}

void failReturnReads32BitInt() {
    resetMocks();
    MockHookService hooks;
    MockHostServices services;

    GuardSettings settings;
    settings.enable = true;
    GuardDesc narrow{"guard.table_load", GuardKind::FailReturn, 0, 0, 5, GuardPolicy::Log};
    CHECK_EQ(narrow.returnBits, 32u); // default: a C int
    GuardDesc wide = narrow;
    wide.site = "guard.get_act";
    wide.returnBits = 64;
    settings.guards.push_back(narrow);
    settings.guards.push_back(wide);

    GuardLane lane;
    CHECK_EQ(lane.install(hooks, services, settings).installed, 2u);
    *g_hookCalls[0].next = reinterpret_cast<void*>(&originalFn);
    *g_hookCalls[1].next = reinterpret_cast<void*>(&originalFn);
    auto detour32 = reinterpret_cast<SiteFn>(g_hookCalls[0].detour);
    auto detour64 = reinterpret_cast<SiteFn>(g_hookCalls[1].detour);

    // A 32-bit -1 zero-extended into the 64-bit return register.
    g_originalReturn = 0x00000000FFFFFFFFull;
    CHECK_EQ(detour32(1, 2, 3, 4), uint64_t{5});
    CHECK_EQ(detour64(1, 2, 3, 4), uint64_t{0x00000000FFFFFFFFull});

    // Upper half garbage with a positive int in the low half: not a failure for a 32-bit int.
    g_originalReturn = 0xFFFFFFFF00000007ull;
    CHECK_EQ(detour32(1, 2, 3, 4), uint64_t{0xFFFFFFFF00000007ull});
    CHECK_EQ(detour64(1, 2, 3, 4), uint64_t{5});

    // A sign-extended 64-bit -1 fails at both widths.
    g_originalReturn = ~0ull;
    CHECK_EQ(detour32(1, 2, 3, 4), uint64_t{5});
    CHECK_EQ(detour64(1, 2, 3, 4), uint64_t{5});
    lane.remove(hooks, services);
}

void attachStepQuietWhenNothingConfigured() {
    using openloader::boot::Settings;
    Settings settings;
    CHECK(openloader::boot::attachStepIsQuiet(settings));

    // Hooks disabled with nothing configured: still quiet (no OL-HOOKS-DISABLED WARN).
    settings.enableHooks = false;
    CHECK(openloader::boot::attachStepIsQuiet(settings));

    // Dialog sites only count while no_dialogs is on.
    settings.dialogSites = {"site_a"};
    CHECK(openloader::boot::attachStepIsQuiet(settings));
    settings.noDialogs = true;
    CHECK(!openloader::boot::attachStepIsQuiet(settings));

    Settings hooksOnly;
    hooksOnly.attachHooks = {"site_a"};
    CHECK(openloader::boot::wantsAttachHooks(hooksOnly));
    CHECK(!openloader::boot::attachStepIsQuiet(hooksOnly));

    Settings guardsOnly;
    guardsOnly.guardSettings.guards.push_back({"guard.get_act", GuardKind::NullReturn, 0, 0, 0, GuardPolicy::Log});
    CHECK(!openloader::boot::wantsAttachHooks(guardsOnly));
    CHECK(openloader::boot::wantsGuards(guardsOnly));
    CHECK(!openloader::boot::attachStepIsQuiet(guardsOnly));
}

void effectiveGuardSettingsCarryNoDialogs() {
    openloader::boot::Settings settings;
    settings.guardSettings.guards.push_back({"guard.get_act", GuardKind::NullReturn, 0, 0, 0, GuardPolicy::Abort});
    CHECK(!openloader::boot::effectiveGuardSettings(settings).noDialogs);
    settings.noDialogs = true; // config or OPENLOADER_NO_DIALOGS
    const GuardSettings effective = openloader::boot::effectiveGuardSettings(settings);
    CHECK(effective.noDialogs);
    CHECK_EQ(effective.guards.size(), size_t{1});
}

GuardSettings parseGuards(const char* text, std::vector<std::string>& problems) {
    const toml::table root = toml::parse(text);
    GuardSettings out;
    const toml::table* table = root.get_as<toml::table>("guards");
    CHECK(table != nullptr);
    openloader::boot::parseGuardsTable(*table, out, problems);
    return out;
}

bool hasProblem(const std::vector<std::string>& problems, const std::string& text) {
    for (const auto& p : problems) {
        if (p.find(text) != std::string::npos) return true;
    }
    return false;
}

void guardSettingsParseValidEntries() {
    std::vector<std::string> problems;
    const GuardSettings settings = parseGuards(R"(
[guards]
enable = true
default_policy = "ignore"

[[guards.sites]]
site = "guard.null_dispatch"
kind = "null_arg"
check_index = 1
safe_return = 9

[[guards.sites]]
site = "guard.table_load"
kind = "fail_return"
policy = "abort"
return_bits = 64
)", problems);
    CHECK(problems.empty());
    CHECK_EQ(settings.guards.size(), size_t{2});
    CHECK(settings.defaultPolicy == GuardPolicy::Ignore);
    CHECK(settings.guards[0].kind == GuardKind::NullArg);
    CHECK_EQ(settings.guards[0].checkIndex, 1u);
    CHECK_EQ(settings.guards[0].safeReturn, uint64_t{9});
    CHECK(settings.guards[0].policy == GuardPolicy::Ignore);
    CHECK_EQ(settings.guards[0].returnBits, 32u);
    CHECK(settings.guards[1].kind == GuardKind::FailReturn);
    CHECK(settings.guards[1].policy == GuardPolicy::Abort);
    CHECK_EQ(settings.guards[1].returnBits, 64u);
}

void guardSettingsSkipInvalidEntries() {
    std::vector<std::string> problems;
    const GuardSettings settings = parseGuards(R"(
[guards]

[[guards.sites]]
site = "bad.kind"
kind = "null_args"

[[guards.sites]]
site = "bad.index"
check_index = 4

[[guards.sites]]
site = "bad.threshold"
kind = "range_arg"
threshold = -1

[[guards.sites]]
site = "bad.policy"
policy = "panic"

[[guards.sites]]
site = "bad.bits"
kind = "fail_return"
return_bits = 16

[[guards.sites]]
site = "good.site"
kind = "null_return"
)", problems);
    // Only the valid entry survives; nothing falls back to null_arg or the default policy.
    CHECK_EQ(settings.guards.size(), size_t{1});
    CHECK_EQ(settings.guards[0].site, std::string("good.site"));
    CHECK(settings.guards[0].kind == GuardKind::NullReturn);

    CHECK(hasProblem(problems, "guards.sites[bad.kind].kind must be one of"));
    CHECK(hasProblem(problems, "guards.sites[bad.kind] skipped"));
    CHECK(hasProblem(problems, "guards.sites[bad.index].check_index must be an integer from 0 to 3"));
    CHECK(hasProblem(problems, "guards.sites[bad.index] skipped"));
    CHECK(hasProblem(problems, "guards.sites[bad.threshold].threshold must be a non-negative integer"));
    CHECK(hasProblem(problems, "guards.sites[bad.threshold] skipped"));
    CHECK(hasProblem(problems, "guards.sites[bad.policy].policy must be one of log, abort, ignore"));
    CHECK(hasProblem(problems, "guards.sites[bad.policy] skipped"));
    CHECK(hasProblem(problems, "guards.sites[bad.bits].return_bits must be 32 or 64"));
    CHECK(hasProblem(problems, "guards.sites[bad.bits] skipped"));
    CHECK(!hasProblem(problems, "good.site"));
}

void guardSettingsLimitSlots() {
    std::string text = "[guards]\n";
    for (size_t i = 0; i < kMaxGuardSlots + 2; ++i) {
        text += "[[guards.sites]]\nsite = \"guard.s" + std::to_string(i) + "\"\n";
    }
    std::vector<std::string> problems;
    const GuardSettings settings = parseGuards(text.c_str(), problems);
    CHECK_EQ(settings.guards.size(), kMaxGuardSlots);
    CHECK(hasProblem(problems, "guards.sites is limited to 8 entries"));
}

} // namespace

int main(int argc, char** argv) {
    const std::vector<Case> cases = {
        {"policy_parsing", policyParsing},
        {"kind_parsing", kindParsing},
        {"policy_names", policyNames},
        {"kind_names", kindNames},
        {"install_guards_on_hook_service", installGuardsOnHookService},
        {"disabled_guards_install_nothing", disabledGuardsInstallNothing},
        {"empty_guards_install_nothing", emptyGuardsInstallNothing},
        {"install_failure_is_logged", installFailureIsLogged},
        {"null_arg_guard_fires_on_zero", nullArgGuardFiresOnZero},
        {"range_arg_guard_fires_above_threshold", rangeArgGuardFiresAboveThreshold},
        {"null_return_guard_fires_on_zero_return", nullReturnGuardFiresOnZeroReturn},
        {"fail_return_guard_fires_on_negative_return", failReturnGuardFiresOnNegativeReturn},
        {"ignore_policy_no_log", ignorePolicyNoLog},
        {"guard_remove_cleans_up", guardRemoveCleansUp},
        {"multiple_guards_independent", multipleGuardsIndependent},
        {"abort_policy_with_no_dialogs_logs_and_returns", abortPolicyWithNoDialogsLogsAndReturns},
        {"fail_return_reads_32bit_int", failReturnReads32BitInt},
        {"attach_step_quiet_when_nothing_configured", attachStepQuietWhenNothingConfigured},
        {"effective_guard_settings_carry_no_dialogs", effectiveGuardSettingsCarryNoDialogs},
        {"guard_settings_parse_valid_entries", guardSettingsParseValidEntries},
        {"guard_settings_skip_invalid_entries", guardSettingsSkipInvalidEntries},
        {"guard_settings_limit_slots", guardSettingsLimitSlots},
    };
    return runAll(cases, argc, argv);
}
