// ABI 4/5 compat contract suite. One source, built twice:
//   COMPAT_TEST_ABI=4  against the v0.3.0 SDK and the ABI 4 adapter
//   COMPAT_TEST_ABI=5  against the v0.4.0 (ABI 5) SDK and the ABI 5 adapter
// Run: <exe> <case>|all. Cases are registered one by one with ctest.

#include "check.h"
#include "fake_session.h"
#include "provider.h"
#include "test_host.h"

#include <openloader_compat/abi4/abi4_adapter.h>
#if COMPAT_TEST_ABI == 5
#include <openloader_compat/abi5/abi5_adapter.h>

#include "compose.h"
#endif

#include COMPAT_PATHS_HEADER

#include <algorithm>
#include <atomic>
#include <set>
#include <thread>

using namespace ol_compat_test;
namespace ic = openloader::internal::compat;

namespace {

constexpr uint32_t kSuccess = 0, kInvalid = 1, kUnknown = 2, kBadVersion = 3, kUnavailable = 4, kInactive = 5;

constexpr uint32_t kMvp[] = {1, 2, 9, 10, 13, 19, 21};
constexpr uint32_t kUnsupportedAbi4[] = {3, 4, 5, 6, 7, 8, 11, 12, 14, 15, 16, 17, 18, 20};
constexpr uint32_t kUnsupportedAbi5Only[] = {22, 23, 24};

#if COMPAT_TEST_ABI == 5
using Adapter = ic::abi5::Abi5Adapter;
constexpr ic::AbiRange kRange = ic::abi5::kAbiRange;
#else
using Adapter = ic::abi4::Abi4Adapter;
constexpr ic::AbiRange kRange = ic::abi4::kAbiRange;
#endif

std::wstring dll(const wchar_t* path) { return path; }

// Everything a case needs: an adapter wired to the table double and the line log.
struct Rig {
    Adapter adapter;
    TestTables tables;
    LineLog log;
    TestHost host{adapter, kRange};

    Rig() {
        adapter.setServiceTableSource(&tables);
        adapter.setUnsupportedLog(&LineLog::sink, &log);
        ic::setQueryEntryTarget(&adapter);
    }
    ~Rig() { ic::setQueryEntryTarget(nullptr); }
};

const QueryRecord* find(const ExampleReport& r, uint32_t id, uint32_t pass) {
    for (uint32_t i = 0; i < r.queryCount; ++i) {
        if (r.queries[i].serviceId == id && r.queries[i].pass == pass) return &r.queries[i];
    }
    return nullptr;
}

std::string unsupportedLine(uint32_t id, const std::string& plugin) {
    return "OL-UNSUPPORTED " + std::to_string(id) + " plugin=" + plugin;
}

size_t countLines(const std::vector<std::string>& lines, const std::string& line) {
    return static_cast<size_t>(std::count(lines.begin(), lines.end(), line));
}

// Opens, binds, loads and finishes one example plugin.
bool runPlugin(Rig& rig, LoadedPlugin& p, const wchar_t* path) {
    rig.host.open(p, dll(path));
    CHECK(p.probe.status == ic::ProbeStatus::Ok);
    CHECK(p.bound);
    if (!rig.host.load(p)) return false;
    rig.host.finish(p);
    CHECK(p.haveReport);
    return p.haveReport;
}

// ---- MVP ids reach the provider tables; every other id is unsupported ------

void checkSweep(Rig& rig, LoadedPlugin& p, uint32_t abi) {
    const ExampleReport& r = p.report;
    CHECK(r.loadCalls == 1);
    CHECK(r.unloadCalls == 1);
    CHECK(p.probe.infoAbi == abi && p.probe.manifestAbi == abi);

    // The seven MVP ids: provider table, exact pointer, once each.
    for (const uint32_t id : kMvp) {
        const QueryRecord* q = find(r, id, 1);
        CHECK(q != nullptr);
        if (q == nullptr) continue;
        CHECK(q->result == kSuccess);
        CHECK(q->table == rig.tables.table(id) && q->table != nullptr);
        CHECK(q->serviceSize > 0 && q->serviceVersion == 1);
        // Mutation 19 is also asked once more from the unload export.
        CHECK(rig.tables.callsFor(&p.context, id) == (id == 19 ? 2u : 1u));
    }

    // Every unsupported id: provider is queried and returns Unavailable, no table, one log line.
    std::vector<uint32_t> unsupported(std::begin(kUnsupportedAbi4), std::end(kUnsupportedAbi4));
    if (abi == 5) unsupported.insert(unsupported.end(), std::begin(kUnsupportedAbi5Only), std::end(kUnsupportedAbi5Only));
    const std::vector<std::string> lines = rig.log.snapshot();
    for (const uint32_t id : unsupported) {
        const QueryRecord* q = find(r, id, 1);
        CHECK(q != nullptr);
        if (q != nullptr) {
            CHECK(q->result == kUnavailable);
            CHECK(q->table == nullptr);
        }
        CHECK(rig.tables.callsFor(&p.context, id) >= 1);
        CHECK(countLines(lines, unsupportedLine(id, p.id)) == 1);
    }
    CHECK(lines.size() == unsupported.size());

    // Ids the plugin's ABI does not define: UnknownService, no table, no line.
    std::vector<uint32_t> undefined = {0, 25, 99};
    if (abi == 4) undefined.insert(undefined.end(), std::begin(kUnsupportedAbi5Only), std::end(kUnsupportedAbi5Only));
    for (const uint32_t id : undefined) {
        const QueryRecord* q = find(r, id, 1);
        CHECK(q != nullptr);
        if (q != nullptr) {
            CHECK(q->result == kUnknown);
            CHECK(q->table == nullptr);
        }
        CHECK(rig.tables.callsFor(&p.context, id) == 0);
        for (const std::string& line : lines) CHECK(line != unsupportedLine(id, p.id));
    }

    // The unload export still reaches the Mutation table (Mutation 19).
    CHECK(r.unloadQueryResult == kSuccess);
}

void abi4Sweep() {
    Rig rig;
    LoadedPlugin p;
    if (!runPlugin(rig, p, COMPAT_DLL_abi4_sweep)) return;
    checkSweep(rig, p, 4);
}

void abi5Sweep() {
#if COMPAT_TEST_ABI == 5
    Rig rig;
    LoadedPlugin p;
    if (!runPlugin(rig, p, COMPAT_DLL_abi5_sweep)) return;
    checkSweep(rig, p, 5);
    // The typed ABI 5 services are present in the SDK and unsupported here.
    CHECK(p.report.typedTried == 0x7 && p.report.typedOk == 0);
    // Repeating the ABI 5 ids adds no further lines.
    for (const uint32_t id : kUnsupportedAbi5Only) {
        const QueryRecord* q = find(p.report, id, 2);
        CHECK(q != nullptr && q->result == kUnavailable && q->table == nullptr);
    }
#endif
}

// ---- Once per plugin and id, per session --------------------------------------

void logOncePerPluginAndId() {
    Rig rig;
    LoadedPlugin sweep, denied;
    if (!runPlugin(rig, sweep, COMPAT_DLL_abi4_sweep)) return;
    if (!runPlugin(rig, denied, COMPAT_DLL_abi4_denied)) return;
    const std::vector<std::string> lines = rig.log.snapshot();

    // Each plugin asked every unsupported id twice and was told once.
    for (const uint32_t id : kUnsupportedAbi4) {
        CHECK(countLines(lines, unsupportedLine(id, "compat.abi4.sweep")) == 1);
        CHECK(countLines(lines, unsupportedLine(id, "compat.abi4.denied")) == 1);
        const QueryRecord* again = find(denied.report, id, 2);
        CHECK(again != nullptr && again->result == kUnavailable && again->table == nullptr);
    }
    CHECK(lines.size() == 2 * std::size(kUnsupportedAbi4));

    // The denied plugin asked every unsupported id twice through the provider (which answered Unavailable).
    for (const uint32_t id : kUnsupportedAbi4) CHECK(rig.tables.callsFor(&denied.context, id) == 2);
    // Both plugins' queries (MVP + unsupported + unload) reached the provider.
    CHECK(rig.tables.calls().size() >= std::size(kMvp) + 2 + 2 * std::size(kUnsupportedAbi4));
}

void sessionReset() {
    Rig rig;
    LoadedPlugin p;
    rig.host.open(p, dll(COMPAT_DLL_abi4_denied));
    CHECK(p.bound);
    const void* table = &p;
    CHECK(ic::queryServiceEntry(&p.context, D2RL::ServiceId::Panel, 1, &table) == D2RL::ServiceQueryResult::Unavailable);
    CHECK(ic::queryServiceEntry(&p.context, D2RL::ServiceId::Panel, 1, &table) == D2RL::ServiceQueryResult::Unavailable);
    CHECK(table == nullptr);
    CHECK(rig.log.snapshot().size() == 1);
    rig.adapter.resetSession();
    CHECK(ic::queryServiceEntry(&p.context, D2RL::ServiceId::Panel, 1, &table) == D2RL::ServiceQueryResult::Unavailable);
    const std::vector<std::string> lines = rig.log.snapshot();
    CHECK(lines.size() == 2);
    CHECK(countLines(lines, unsupportedLine(4, "compat.abi4.denied")) == 2);
    CHECK(rig.adapter.boundCount() == 1);
    rig.adapter.unbindPlugin(&p.context);
    p.bound = false;
}

// ---- Typed SDK queries, wrong version, null output ------------------------------

void typedQueries() {
    Rig rig;
    LoadedPlugin p;
    if (!runPlugin(rig, p, COMPAT_DLL_abi4_typed)) return;
    CHECK(p.report.typedTried == 0x7F);
    CHECK(p.report.typedOk == 0x7F);
    CHECK(p.report.wrongVersionResult == kBadVersion); // the provider's answer passes through
    CHECK(p.report.nullServiceResult == kInvalid);
    CHECK(rig.log.snapshot().empty());
}

// ---- Binding contract (compat_adapter.h) ----------------------------------------

void bindContract() {
    Adapter adapter;
    CHECK(adapter.supportsAbi(4));
#if COMPAT_TEST_ABI == 5
    CHECK(adapter.supportsAbi(5));
#else
    CHECK(!adapter.supportsAbi(5));
#endif
    for (const uint32_t abi : {0u, 1u, 2u, 3u, 6u, 32u, 4000u}) CHECK(!adapter.supportsAbi(abi));

    int a = 0, b = 0;
    ic::PluginBinding binding;
    binding.pluginContext = &a;
    binding.pluginId = "bind.one";
    binding.abi = 4;
    binding.owner = 7;
    CHECK(adapter.bindPlugin(binding));
    CHECK(!adapter.bindPlugin(binding)); // already bound
    CHECK(adapter.boundCount() == 1);

    ic::PluginBinding found;
    CHECK(adapter.findBinding(&a, found));
    CHECK(found.pluginContext == &a && found.pluginId == "bind.one" && found.abi == 4 && found.owner == 7);
    CHECK(!adapter.findBinding(&b, found));

    ic::PluginBinding nullContext;
    nullContext.pluginId = "x";
    nullContext.abi = 4;
    CHECK(!adapter.bindPlugin(nullContext));
    ic::PluginBinding badAbi = binding;
    badAbi.pluginContext = &b;
    badAbi.abi = 3;
    CHECK(!adapter.bindPlugin(badAbi));
    badAbi.abi = 6;
    CHECK(!adapter.bindPlugin(badAbi));
    CHECK(adapter.boundCount() == 1);

    // The binding keeps its own copy of the id.
    std::string transient = "bind.two";
    ic::PluginBinding two;
    two.pluginContext = &b;
    two.pluginId = transient;
    two.abi = 4;
    CHECK(adapter.bindPlugin(two));
    transient.assign(transient.size(), '?');
    CHECK(adapter.findBinding(&b, found) && found.pluginId == "bind.two");

    adapter.unbindPlugin(&a);
    CHECK(!adapter.findBinding(&a, found));
    adapter.unbindPlugin(&a); // unknown: no effect
    adapter.unbindPlugin(nullptr);
    CHECK(adapter.boundCount() == 1);
    CHECK(adapter.bindPlugin(binding)); // can be bound again after unbind
    adapter.unbindPlugin(&a);
    adapter.unbindPlugin(&b);
    CHECK(adapter.boundCount() == 0);

#if COMPAT_TEST_ABI == 5
    ic::PluginBinding five = binding;
    five.abi = 5;
    CHECK(adapter.bindPlugin(five));
    CHECK(adapter.findBinding(&a, found) && found.abi == 5);
    adapter.unbindPlugin(&a);
#endif
}

// ---- The query entry's edge paths ------------------------------------------------

void queryEntryEdges() {
    D2RL::PluginContext stray{};
    const void* table = &stray;

    // No target set: unavailable, output cleared.
    ic::setQueryEntryTarget(nullptr);
    CHECK(ic::queryServiceEntry(&stray, D2RL::ServiceId::Thread, 1, &table) == D2RL::ServiceQueryResult::Unavailable);
    CHECK(table == nullptr);

    Rig rig;
    table = &stray;
    CHECK(ic::queryServiceEntry(nullptr, D2RL::ServiceId::Thread, 1, &table) == D2RL::ServiceQueryResult::InvalidArgument);
    CHECK(table == nullptr);
    CHECK(ic::queryServiceEntry(&stray, D2RL::ServiceId::Thread, 1, nullptr) == D2RL::ServiceQueryResult::InvalidArgument);

    // A context nobody bound.
    table = &stray;
    CHECK(ic::queryServiceEntry(&stray, D2RL::ServiceId::Thread, 1, &table) == D2RL::ServiceQueryResult::OwnerInactive);
    CHECK(table == nullptr);
    CHECK(rig.tables.calls().empty());

    // Bound, then unbound: a late query is refused.
    ic::PluginBinding binding;
    binding.pluginContext = &stray;
    binding.pluginId = "edge.plugin";
    binding.abi = 4;
    CHECK(rig.adapter.bindPlugin(binding));
    table = nullptr;
    CHECK(ic::queryServiceEntry(&stray, D2RL::ServiceId::Thread, 1, &table) == D2RL::ServiceQueryResult::Success);
    CHECK(table == rig.tables.table(13));
    // The provider's own refusals pass through unchanged.
    CHECK(ic::queryServiceEntry(&stray, D2RL::ServiceId::Thread, 2, &table) == D2RL::ServiceQueryResult::UnsupportedVersion);
    CHECK(table == nullptr);
    rig.tables.setInactiveContext(&stray);
    CHECK(ic::queryServiceEntry(&stray, D2RL::ServiceId::Thread, 1, &table) == D2RL::ServiceQueryResult::OwnerInactive);
    rig.tables.setInactiveContext(nullptr);
    rig.adapter.unbindPlugin(&stray);
    table = &stray;
    CHECK(ic::queryServiceEntry(&stray, D2RL::ServiceId::Thread, 1, &table) == D2RL::ServiceQueryResult::OwnerInactive);
    CHECK(table == nullptr);

    // Without a provider, all defined ids return Unavailable with no log line.
    CHECK(rig.adapter.bindPlugin(binding));
    rig.adapter.setServiceTableSource(nullptr);
    CHECK(ic::queryServiceEntry(&stray, D2RL::ServiceId::Thread, 1, &table) == D2RL::ServiceQueryResult::Unavailable);
    CHECK(table == nullptr);
    CHECK(ic::queryServiceEntry(&stray, D2RL::ServiceId::Http, 1, &table) == D2RL::ServiceQueryResult::Unavailable);
    CHECK(rig.log.snapshot().empty());
    rig.adapter.unbindPlugin(&stray);
}

// ---- Probe: manifest and entry points -----------------------------------------------

void probeMatrix() {
    CHECK(!ic::parseManifestAbi(nullptr, 4).has_value());
    const unsigned char three[3] = {4, 0, 0};
    CHECK(!ic::parseManifestAbi(three, sizeof(three)).has_value());
    const unsigned char four[4] = {4, 0, 0, 0};
    CHECK(ic::parseManifestAbi(four, sizeof(four)) == 4u);
    const unsigned char eight[8] = {5, 0, 0, 0, 9, 9, 9, 9};
    CHECK(ic::parseManifestAbi(eight, sizeof(eight)) == 5u);
    CHECK(!ic::readManifestAbi(L"does-not-exist.dll").has_value());
    CHECK(!ic::readManifestAbi(nullptr).has_value());

    struct Row {
        const wchar_t* path;
        ic::ProbeStatus abi4;
        ic::ProbeStatus abi5;
        uint32_t manifest;
    };
    using S = ic::ProbeStatus;
    const Row rows[] = {
        {FIXTURE_DLL_good, S::Ok, S::Ok, 4},
        {FIXTURE_DLL_abi2, S::AbiTooOld, S::AbiTooOld, 2},
        {FIXTURE_DLL_abi_old, S::AbiTooOld, S::AbiTooOld, 1},
        {FIXTURE_DLL_no_manifest, S::NoManifest, S::NoManifest, 0},
        {FIXTURE_DLL_missing_load, S::MissingEntryPoints, S::MissingEntryPoints, 4},
        {FIXTURE_DLL_info_abi_old, S::InfoAbiMismatch, S::InfoAbiMismatch, 4},
        {FIXTURE_DLL_info_abi_new, S::InfoAbiMismatch, S::InfoAbiMismatch, 4},
        // Manifest 5 with a plugin info that still says ABI 4.
        {FIXTURE_DLL_abi_new, S::AbiTooNew, S::InfoAbiMismatch, 5},
        {COMPAT_DLL_abi4_sweep_manifest6, S::AbiTooNew, S::AbiTooNew, 6},
        {COMPAT_DLL_abi4_sweep, S::Ok, S::Ok, 4},
        {COMPAT_DLL_abi5_sweep, S::AbiTooNew, S::Ok, 5},
    };
    for (const Row& row : rows) {
        ic::PluginProbe probe = ic::probePlugin(row.path, kRange);
        const ic::ProbeStatus expected = kRange.max >= 5 ? row.abi5 : row.abi4;
        if (probe.status != expected) {
            std::printf("  probe %ls: got %s, expected %s\n", row.path, ic::probeStatusName(probe.status),
                        ic::probeStatusName(expected));
        }
        CHECK(probe.status == expected);
        CHECK(probe.manifestAbi == row.manifest || probe.manifestAbi == 0);
        // The DLL stays loaded only for an accepted plugin.
        CHECK((probe.module != nullptr) == (probe.status == S::Ok));
        CHECK((probe.info != nullptr) == (probe.status == S::Ok));
        ic::releaseProbe(probe);
        CHECK(probe.module == nullptr);
    }
    CHECK(std::string(ic::probeStatusName(S::Ok)) == "ok");
}

// ---- ABI 4 vs ABI 5 adapters ------------------------------------------------------------

void abiScope() {
#if COMPAT_TEST_ABI == 5
    // An ABI 5 adapter runs the ABI 4 examples too (checked in abi4Sweep) and
    // the ABI 5 example binds.
    Rig rig;
    LoadedPlugin p;
    rig.host.open(p, dll(COMPAT_DLL_abi5_sweep));
    CHECK(p.probe.status == ic::ProbeStatus::Ok && p.bound);
    rig.host.finish(p);
#else
    // The ABI 4 adapter refuses an ABI 5 plugin at the probe and at bind.
    Rig rig;
    LoadedPlugin p;
    rig.host.open(p, dll(COMPAT_DLL_abi5_sweep));
    CHECK(p.probe.status == ic::ProbeStatus::AbiTooNew && !p.bound);
    int context = 0;
    ic::PluginBinding five;
    five.pluginContext = &context;
    five.pluginId = "compat.abi5.sweep";
    five.abi = 5;
    CHECK(!rig.adapter.bindPlugin(five));
    CHECK(rig.adapter.boundCount() == 0);
#endif
}

// ---- Concurrency: queries while plugins bind and unbind -------------------------------------

void concurrentQueries() {
    Rig rig;
    constexpr int kThreads = 6;
    constexpr int kRounds = 3000;
    std::vector<D2RL::PluginContext> contexts(kThreads);
    std::vector<std::string> ids;
    for (int i = 0; i < kThreads; ++i) ids.push_back("thread.plugin." + std::to_string(i));
    for (int i = 0; i < kThreads; ++i) {
        ic::PluginBinding binding;
        binding.pluginContext = &contexts[i];
        binding.pluginId = ids[i];
        binding.abi = 4;
        CHECK(rig.adapter.bindPlugin(binding));
    }

    std::atomic<int> wrong{0};
    std::atomic<bool> stop{false};
    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&, t] {
            for (int round = 0; round < kRounds; ++round) {
                const uint32_t mvp = kMvp[static_cast<size_t>(round) % std::size(kMvp)];
                const void* table = nullptr;
                if (ic::queryServiceEntry(&contexts[t], static_cast<D2RL::ServiceId>(mvp), 1, &table) !=
                        D2RL::ServiceQueryResult::Success ||
                    table != rig.tables.table(mvp)) {
                    ++wrong;
                }
                if (ic::queryServiceEntry(&contexts[t], D2RL::ServiceId::Http, 1, &table) !=
                        D2RL::ServiceQueryResult::Unavailable ||
                    table != nullptr) {
                    ++wrong;
                }
            }
        });
    }
    // One thread churns other contexts while the queries run.
    std::thread churn([&] {
        std::vector<D2RL::PluginContext> extra(8);
        int n = 0;
        while (!stop.load()) {
            ic::PluginBinding binding;
            binding.pluginContext = &extra[static_cast<size_t>(n) % extra.size()];
            binding.pluginId = "churn.plugin";
            binding.abi = 4;
            (void)rig.adapter.bindPlugin(binding);
            rig.adapter.unbindPlugin(binding.pluginContext);
            ++n;
        }
    });
    for (std::thread& t : threads) t.join();
    stop = true;
    churn.join();
    CHECK(wrong.load() == 0);
    // One unsupported line per bound thread plugin, however many queries.
    CHECK(rig.log.snapshot().size() == static_cast<size_t>(kThreads));
    for (int i = 0; i < kThreads; ++i) rig.adapter.unbindPlugin(&contexts[i]);
    CHECK(rig.adapter.boundCount() == 0);
}

// ---- Compose / link steps (ABI 5 core only) --------------------------------------------------

#if COMPAT_TEST_ABI == 5
void composeLifecycle() {
    namespace oc = openloader::compose;
    TestRegistry registry;
    TestHostServices host;
    TestTables tables;
    oc::ComposeContext context{registry, host.attach()};

    // Link needs the provider and the host services.
    CHECK(oc::composeCompat(context) == OL_OK);
    auto* adapter = registry.findAs<ic::CompatAdapter>();
    CHECK(adapter != nullptr);
    CHECK(adapter != nullptr && adapter->supportsAbi(4) && adapter->supportsAbi(5) && !adapter->supportsAbi(3));
    CHECK(oc::composeCompat(context) == OL_ERR_INTERNAL); // already composed
    CHECK(oc::linkCompat(context) == OL_ERR_INTERNAL);    // no ServiceTableSource yet
    oc::unlinkCompat(context);

    CHECK(registry.publishAs<ic::ServiceTableSource>(tables));
    CHECK(oc::linkCompat(context) == OL_ERR_INTERNAL);    // no HostServices yet
    CHECK(registry.publishAs<oi::HostServices>(host));
    CHECK(oc::linkCompat(context) == OL_OK);

    // A bound plugin context now reaches the provider and the host log.
    D2RL::PluginContext plugin{};
    ic::PluginBinding binding;
    binding.pluginContext = &plugin;
    binding.pluginId = "compose.plugin";
    binding.abi = 5;
    CHECK(adapter != nullptr && adapter->bindPlugin(binding));
    const void* table = nullptr;
    CHECK(ic::queryServiceEntry(&plugin, D2RL::ServiceId::SharedEvent, 1, &table) == D2RL::ServiceQueryResult::Success);
    CHECK(table == tables.table(9));
    CHECK(ic::queryServiceEntry(&plugin, D2RL::ServiceId::Combat, 1, &table) == D2RL::ServiceQueryResult::Unavailable);
    CHECK(table == nullptr);
    CHECK(ic::queryServiceEntry(&plugin, D2RL::ServiceId::Combat, 1, &table) == D2RL::ServiceQueryResult::Unavailable);
    CHECK(host.lines.size() == 1);
    if (!host.lines.empty()) {
        CHECK(host.lines[0].level == OL_LOG_WARN);
        CHECK(host.lines[0].subsystem == "compat");
        CHECK(host.lines[0].message == "OL-UNSUPPORTED 23 plugin=compose.plugin");
    }

    // Unlink stops the entry; the session's unsupported set starts over.
    oc::unlinkCompat(context);
    CHECK(ic::queryServiceEntry(&plugin, D2RL::ServiceId::SharedEvent, 1, &table) == D2RL::ServiceQueryResult::Unavailable);
    CHECK(table == nullptr);
    if (adapter != nullptr) adapter->unbindPlugin(&plugin);

    oc::decomposeCompat(context);
    CHECK(registry.findAs<ic::CompatAdapter>() == nullptr);
    CHECK(oc::composeCompat(context) == OL_OK); // a new session composes again
    CHECK(registry.findAs<ic::CompatAdapter>() != nullptr);
    oc::decomposeCompat(context);
}
#endif

struct Case {
    const char* name;
    void (*fn)();
};

const Case kCases[] = {
    {"abi4_sweep", abi4Sweep},
    {"abi5_sweep", abi5Sweep},
    {"log_once_per_plugin_and_id", logOncePerPluginAndId},
    {"session_reset", sessionReset},
    {"typed_queries", typedQueries},
    {"bind_contract", bindContract},
    {"query_entry_edges", queryEntryEdges},
    {"probe_matrix", probeMatrix},
    {"abi_scope", abiScope},
    {"concurrent_queries", concurrentQueries},
#if COMPAT_TEST_ABI == 5
    {"compose_lifecycle", composeLifecycle},
#endif
};

} // namespace

int main(int argc, char** argv) {
    const std::string wanted = argc > 1 ? argv[1] : "all";
    int ran = 0;
    for (const Case& c : kCases) {
        if (wanted != "all" && wanted != c.name) continue;
#if COMPAT_TEST_ABI != 5
        if (std::string(c.name) == "abi5_sweep") continue;
#endif
        std::printf("[ RUN  ] %s\n", c.name);
        std::fflush(stdout);
        const int before = g_failures;
        c.fn();
        std::printf("[ %s ] %s\n", g_failures == before ? " OK " : "FAIL", c.name);
        ++ran;
    }
    if (ran == 0) {
        std::printf("no such case: %s\n", wanted.c_str());
        return 2;
    }
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
