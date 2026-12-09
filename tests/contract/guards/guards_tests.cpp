// Contract tests for core/guards: guard policy [LH-09], guard detours [LH-10, LH-11, SP-03].
// Standalone: builds on Linux with g++ C++20 (no Windows APIs, no Wine).

#include <openloader_guards/guard_policy.hpp>
#include <openloader_guards/guard_lane.hpp>
#include <openloader_internal/hook_service.h>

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
    };
    return runAll(cases, argc, argv);
}
