// W1-L7 routing and core-export-twin tests.
// Builds on Linux (g++ C++20) without Windows APIs.
// Tests:
//   - All 24 ServiceIds routed to the provider (not just the MVP set)
//   - Unsupported log fires when the provider says Unavailable
//   - Undefined ids still get UnknownService
//   - Core export twins default to safe values
//   - Core export twins route through the bridge when set
//   - Twin table covers all 22 exports [LH-17]
//
// Run: <exe> <case>|all

#include <openloader_compat/abi4/binding_table.h>
#include <openloader_compat/abi4/routed_adapter.h>
#include <openloader_compat/abi5/core_export_twins.h>
#include <openloader_internal/compat_adapter.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
int g_checks = 0;

} // namespace

#define CHECK(cond)                                                            \
    do {                                                                       \
        ++g_checks;                                                            \
        if (!(cond)) {                                                         \
            ++g_failures;                                                      \
            std::printf("  FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
            std::fflush(stdout);                                               \
        }                                                                      \
    } while (0)

namespace ic = openloader::internal::compat;

namespace {

struct LineLog {
    std::mutex mutex;
    std::vector<std::string> lines;

    static void sink(void* user, const char* line) noexcept {
        auto* self = static_cast<LineLog*>(user);
        std::lock_guard lock(self->mutex);
        self->lines.emplace_back(line);
    }

    std::vector<std::string> snapshot() {
        std::lock_guard lock(mutex);
        return lines;
    }
};

// A provider that has tables for a configurable set of ServiceIds.
class FlexTables final : public ic::ServiceTableSource {
public:
    void addTable(uint32_t serviceId) {
        tables_.insert(serviceId);
        blobs_[serviceId] = {};
    }

    ic::QueryResult query(const void* pluginContext, uint32_t serviceId, uint32_t version,
                          const void** service) noexcept override {
        *service = nullptr;
        std::lock_guard lock(mutex_);
        calls_.push_back({pluginContext, serviceId, version});
        if (inactiveContext_ && pluginContext == inactiveContext_) return ic::QueryResult::OwnerInactive;
        if (tables_.find(serviceId) == tables_.end()) return ic::QueryResult::Unavailable;
        if (version != 1) return ic::QueryResult::UnsupportedVersion;
        *service = &blobs_[serviceId];
        return ic::QueryResult::Success;
    }

    const void* table(uint32_t id) const {
        auto it = blobs_.find(id);
        return it == blobs_.end() ? nullptr : &it->second;
    }

    size_t callCount() const {
        std::lock_guard lock(mutex_);
        return calls_.size();
    }

    size_t callsFor(const void* ctx, uint32_t id) const {
        std::lock_guard lock(mutex_);
        size_t n = 0;
        for (const auto& c : calls_) n += (c.context == ctx && c.serviceId == id) ? 1u : 0u;
        return n;
    }

    void setInactiveContext(const void* ctx) noexcept { inactiveContext_ = ctx; }

private:
    struct Call {
        const void* context;
        uint32_t serviceId;
        uint32_t version;
    };
    struct alignas(8) Blob { unsigned char bytes[256]{}; };

    std::set<uint32_t> tables_;
    std::map<uint32_t, Blob> blobs_;
    mutable std::mutex mutex_;
    std::vector<Call> calls_;
    const void* inactiveContext_ = nullptr;
};

std::string unsupportedLine(uint32_t id, const std::string& plugin) {
    return "OL-UNSUPPORTED " + std::to_string(id) + " plugin=" + plugin;
}

size_t countLines(const std::vector<std::string>& lines, const std::string& line) {
    return static_cast<size_t>(std::count(lines.begin(), lines.end(), line));
}

// An Abi5-like adapter for routing tests.
class TestAdapter : public ic::RoutedAdapter {
public:
    TestAdapter() noexcept : RoutedAdapter(ic::abiBit(4) | ic::abiBit(5)) {}
};

// ---- All 24 services routed to provider ----------------------------------

void allServicesRoutedAbi4() {
    TestAdapter adapter;
    FlexTables tables;
    LineLog log;

    for (uint32_t id = 1; id <= 21; ++id) tables.addTable(id);
    adapter.setServiceTableSource(&tables);
    adapter.setUnsupportedLog(&LineLog::sink, &log);

    int ctx = 0;
    ic::PluginBinding binding;
    binding.pluginContext = &ctx;
    binding.pluginId = "route.abi4";
    binding.abi = 4;
    CHECK(adapter.bindPlugin(binding));

    for (uint32_t id = 1; id <= 21; ++id) {
        const void* table = nullptr;
        ic::QueryResult r = adapter.query(&ctx, id, 1, &table);
        CHECK(r == ic::QueryResult::Success);
        CHECK(table == tables.table(id));
        CHECK(table != nullptr);
    }
    CHECK(log.snapshot().empty());
    CHECK(tables.callCount() == 21);

    for (uint32_t id : {0u, 22u, 23u, 24u, 25u, 99u}) {
        const void* table = nullptr;
        ic::QueryResult r = adapter.query(&ctx, id, 1, &table);
        CHECK(r == ic::QueryResult::UnknownService);
        CHECK(table == nullptr);
    }
    CHECK(log.snapshot().empty());

    adapter.unbindPlugin(&ctx);
}

void allServicesRoutedAbi5() {
    TestAdapter adapter;
    FlexTables tables;
    LineLog log;

    for (uint32_t id = 1; id <= 24; ++id) tables.addTable(id);
    adapter.setServiceTableSource(&tables);
    adapter.setUnsupportedLog(&LineLog::sink, &log);

    int ctx = 0;
    ic::PluginBinding binding;
    binding.pluginContext = &ctx;
    binding.pluginId = "route.abi5";
    binding.abi = 5;
    CHECK(adapter.bindPlugin(binding));

    for (uint32_t id = 1; id <= 24; ++id) {
        const void* table = nullptr;
        ic::QueryResult r = adapter.query(&ctx, id, 1, &table);
        CHECK(r == ic::QueryResult::Success);
        CHECK(table == tables.table(id));
    }
    CHECK(log.snapshot().empty());
    CHECK(tables.callCount() == 24);

    for (uint32_t id : {0u, 25u, 99u}) {
        const void* table = nullptr;
        ic::QueryResult r = adapter.query(&ctx, id, 1, &table);
        CHECK(r == ic::QueryResult::UnknownService);
        CHECK(table == nullptr);
    }
    CHECK(log.snapshot().empty());

    adapter.unbindPlugin(&ctx);
}

// ---- Unsupported log for missing backends --------------------------------

void unsupportedLogWhenBackendMissing() {
    TestAdapter adapter;
    FlexTables tables;
    LineLog log;

    tables.addTable(1);
    tables.addTable(2);
    adapter.setServiceTableSource(&tables);
    adapter.setUnsupportedLog(&LineLog::sink, &log);

    int ctx = 0;
    ic::PluginBinding binding;
    binding.pluginContext = &ctx;
    binding.pluginId = "log.plugin";
    binding.abi = 5;
    CHECK(adapter.bindPlugin(binding));

    const void* table = nullptr;
    CHECK(adapter.query(&ctx, 1, 1, &table) == ic::QueryResult::Success);
    CHECK(table != nullptr);

    CHECK(adapter.query(&ctx, 3, 1, &table) == ic::QueryResult::Unavailable);
    CHECK(table == nullptr);
    CHECK(adapter.query(&ctx, 22, 1, &table) == ic::QueryResult::Unavailable);
    CHECK(table == nullptr);

    std::vector<std::string> lines = log.snapshot();
    CHECK(lines.size() == 2);
    CHECK(countLines(lines, unsupportedLine(3, "log.plugin")) == 1);
    CHECK(countLines(lines, unsupportedLine(22, "log.plugin")) == 1);

    CHECK(adapter.query(&ctx, 3, 1, &table) == ic::QueryResult::Unavailable);
    CHECK(adapter.query(&ctx, 22, 1, &table) == ic::QueryResult::Unavailable);
    lines = log.snapshot();
    CHECK(lines.size() == 2);

    adapter.unbindPlugin(&ctx);
}

// ---- Provider pass-through for version and owner errors ------------------

void providerErrorsPassThrough() {
    TestAdapter adapter;
    FlexTables tables;
    LineLog log;

    tables.addTable(6);
    adapter.setServiceTableSource(&tables);
    adapter.setUnsupportedLog(&LineLog::sink, &log);

    int ctx = 0;
    ic::PluginBinding binding;
    binding.pluginContext = &ctx;
    binding.pluginId = "err.plugin";
    binding.abi = 4;
    CHECK(adapter.bindPlugin(binding));

    const void* table = nullptr;
    CHECK(adapter.query(&ctx, 6, 1, &table) == ic::QueryResult::Success);
    CHECK(table != nullptr);

    CHECK(adapter.query(&ctx, 6, 2, &table) == ic::QueryResult::UnsupportedVersion);
    CHECK(table == nullptr);
    CHECK(log.snapshot().empty());

    tables.setInactiveContext(&ctx);
    CHECK(adapter.query(&ctx, 6, 1, &table) == ic::QueryResult::OwnerInactive);
    CHECK(table == nullptr);
    CHECK(log.snapshot().empty());

    adapter.unbindPlugin(&ctx);
}

// ---- No provider: everything unavailable, no log -------------------------

void noProviderReturnsUnavailable() {
    TestAdapter adapter;
    LineLog log;
    adapter.setUnsupportedLog(&LineLog::sink, &log);

    int ctx = 0;
    ic::PluginBinding binding;
    binding.pluginContext = &ctx;
    binding.pluginId = "noprov.plugin";
    binding.abi = 5;
    CHECK(adapter.bindPlugin(binding));

    for (uint32_t id = 1; id <= 24; ++id) {
        const void* table = nullptr;
        CHECK(adapter.query(&ctx, id, 1, &table) == ic::QueryResult::Unavailable);
        CHECK(table == nullptr);
    }
    CHECK(log.snapshot().empty());

    adapter.unbindPlugin(&ctx);
}

// ---- MVP ids still work (backward compat) --------------------------------

void mvpIdsStillWork() {
    TestAdapter adapter;
    FlexTables tables;
    LineLog log;

    constexpr uint32_t mvp[] = {1, 2, 9, 10, 13, 19, 21};
    for (uint32_t id : mvp) tables.addTable(id);
    adapter.setServiceTableSource(&tables);
    adapter.setUnsupportedLog(&LineLog::sink, &log);

    int ctx = 0;
    ic::PluginBinding binding;
    binding.pluginContext = &ctx;
    binding.pluginId = "mvp.plugin";
    binding.abi = 4;
    CHECK(adapter.bindPlugin(binding));

    for (uint32_t id : mvp) {
        const void* table = nullptr;
        CHECK(adapter.query(&ctx, id, 1, &table) == ic::QueryResult::Success);
        CHECK(table == tables.table(id));
    }

    constexpr uint32_t nonMvp[] = {3, 4, 5, 6, 7, 8, 11, 12, 14, 15, 16, 17, 18, 20};
    for (uint32_t id : nonMvp) {
        const void* table = nullptr;
        CHECK(adapter.query(&ctx, id, 1, &table) == ic::QueryResult::Unavailable);
        CHECK(table == nullptr);
    }

    std::vector<std::string> lines = log.snapshot();
    CHECK(lines.size() == std::size(nonMvp));
    for (uint32_t id : nonMvp) {
        CHECK(countLines(lines, unsupportedLine(id, "mvp.plugin")) == 1);
    }

    adapter.unbindPlugin(&ctx);
}

// ---- Session reset clears the unsupported log ----------------------------

void sessionResetClearsLog() {
    TestAdapter adapter;
    FlexTables tables;
    LineLog log;
    adapter.setServiceTableSource(&tables);
    adapter.setUnsupportedLog(&LineLog::sink, &log);

    int ctx = 0;
    ic::PluginBinding binding;
    binding.pluginContext = &ctx;
    binding.pluginId = "reset.plugin";
    binding.abi = 4;
    CHECK(adapter.bindPlugin(binding));

    const void* table = nullptr;
    CHECK(adapter.query(&ctx, 3, 1, &table) == ic::QueryResult::Unavailable);
    CHECK(log.snapshot().size() == 1);

    adapter.resetSession();

    CHECK(adapter.query(&ctx, 3, 1, &table) == ic::QueryResult::Unavailable);
    CHECK(log.snapshot().size() == 2);

    adapter.unbindPlugin(&ctx);
}

// ---- Core-export twins: defaults -----------------------------------------

void twinDefaults() {
    ic::setCoreExportBridge(nullptr);

    CHECK(std::string(ol_version()) == "");
    CHECK(!ol_has_active_mod());
    CHECK(!ol_is_debug_mode_enabled());
    CHECK(!ol_register_command(nullptr));
    CHECK(!ol_register_cvar(nullptr));
    ol_write_console_message("test", 0);
    CHECK(ol_get_mod_build_version() == 0);
    CHECK(!ol_init_mod_integration(nullptr, nullptr, 0));
    CHECK(!ol_update_mod_integration(nullptr, nullptr, 0));
    CHECK(!ol_compile_mod_bins(nullptr, nullptr, nullptr, 0));
    CHECK(!ol_pack_mod_mpq(nullptr, nullptr));
    CHECK(!ol_is_in_game());
    CHECK(!ol_execute_console_command("test"));
    CHECK(!ol_prepare_host_environment(nullptr, 0));

    CHECK(ol_get_level_id_from_unit(nullptr) == 0);
    CHECK(ol_get_level_id_from_room_context(nullptr) == 0);
    CHECK(ol_get_item_handedness_for_unit(nullptr, nullptr, 0) == 0);
    CHECK(!ol_can_equip_item_pair(nullptr, nullptr, nullptr, 0, 0));
    CHECK(ol_generate_unit_cast_id(nullptr) == 0);
    ol_set_unit_cast_id(nullptr, 0);
    CHECK(!ol_try_get_monumod_constant(0, 0, nullptr));
    ol_cast_amplify_damage(nullptr, nullptr);
}

// ---- Core-export twins: bridge routing -----------------------------------

namespace {
int g_versionCalls = 0;
int g_isInGameCalls = 0;
int g_levelIdCalls = 0;
int g_consoleCalls = 0;

const char* testVersion() noexcept {
    ++g_versionCalls;
    return "1.2.3-test";
}
bool testIsInGame() noexcept {
    ++g_isInGameCalls;
    return true;
}
int32_t testGetLevelId(const void*) noexcept {
    ++g_levelIdCalls;
    return 42;
}
void testWriteConsole(const char*, int32_t) noexcept { ++g_consoleCalls; }
} // namespace

void twinBridgeRouting() {
    g_versionCalls = g_isInGameCalls = g_levelIdCalls = g_consoleCalls = 0;

    ic::CoreExportBridge bridge{};
    bridge.version = testVersion;
    bridge.isInGame = testIsInGame;
    bridge.getLevelIdFromUnit = testGetLevelId;
    bridge.writeConsoleMessage = testWriteConsole;
    ic::setCoreExportBridge(&bridge);

    CHECK(std::string(ol_version()) == "1.2.3-test");
    CHECK(g_versionCalls == 1);
    CHECK(ol_is_in_game());
    CHECK(g_isInGameCalls == 1);
    CHECK(ol_get_level_id_from_unit(nullptr) == 42);
    CHECK(g_levelIdCalls == 1);
    ol_write_console_message("test", 0);
    CHECK(g_consoleCalls == 1);

    CHECK(!ol_has_active_mod());
    CHECK(ol_get_level_id_from_room_context(nullptr) == 0);

    ic::setCoreExportBridge(nullptr);
    CHECK(std::string(ol_version()) == "");
    CHECK(g_versionCalls == 1);
}

// ---- Twin table covers all 22 exports ------------------------------------

void twinTableComplete() {
    const ic::TwinInfo* table = ic::coreExportTwinTable();
    CHECK(table != nullptr);

    std::set<std::string> olNames;
    std::set<std::string> coreNames;
    std::set<uint16_t> ordinals;

    for (uint32_t i = 0; i < ic::kCoreExportTwinCount; ++i) {
        CHECK(table[i].olName != nullptr && table[i].olName[0] != '\0');
        CHECK(table[i].coreName != nullptr && table[i].coreName[0] != '\0');
        CHECK(table[i].ordinal > 0);
        olNames.insert(table[i].olName);
        coreNames.insert(table[i].coreName);
        ordinals.insert(table[i].ordinal);
    }

    CHECK(olNames.size() == ic::kCoreExportTwinCount);
    CHECK(coreNames.size() == ic::kCoreExportTwinCount);
    CHECK(ordinals.size() == ic::kCoreExportTwinCount);

    CHECK(olNames.count("ol_version") == 1);
    CHECK(olNames.count("ol_get_level_id_from_unit") == 1);
    CHECK(olNames.count("ol_cast_amplify_damage") == 1);
    CHECK(coreNames.count("Version") == 1);
    CHECK(coreNames.count("CastAmplifyDamage") == 1);
    CHECK(ordinals.count(1) == 1);
    CHECK(ordinals.count(2007) == 1);
}

// ---- Edge cases -----------------------------------------------------------

void edgeCases() {
    TestAdapter adapter;
    FlexTables tables;
    LineLog log;
    adapter.setServiceTableSource(&tables);
    adapter.setUnsupportedLog(&LineLog::sink, &log);

    const void* table = nullptr;
    CHECK(adapter.query(nullptr, 1, 1, &table) == ic::QueryResult::InvalidArgument);
    CHECK(table == nullptr);

    int ctx = 0;
    CHECK(adapter.query(&ctx, 1, 1, nullptr) == ic::QueryResult::InvalidArgument);

    CHECK(adapter.query(&ctx, 1, 1, &table) == ic::QueryResult::OwnerInactive);
    CHECK(table == nullptr);
}

// ---- Case table -----------------------------------------------------------

struct Case {
    const char* name;
    void (*fn)();
};

const Case kCases[] = {
    {"all_services_routed_abi4", allServicesRoutedAbi4},
    {"all_services_routed_abi5", allServicesRoutedAbi5},
    {"unsupported_log_when_backend_missing", unsupportedLogWhenBackendMissing},
    {"provider_errors_pass_through", providerErrorsPassThrough},
    {"no_provider_returns_unavailable", noProviderReturnsUnavailable},
    {"mvp_ids_still_work", mvpIdsStillWork},
    {"session_reset_clears_log", sessionResetClearsLog},
    {"twin_defaults", twinDefaults},
    {"twin_bridge_routing", twinBridgeRouting},
    {"twin_table_complete", twinTableComplete},
    {"edge_cases", edgeCases},
};

} // namespace

int main(int argc, char** argv) {
    const std::string wanted = argc > 1 ? argv[1] : "all";
    int ran = 0;
    for (const Case& c : kCases) {
        if (wanted != "all" && wanted != c.name) continue;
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
