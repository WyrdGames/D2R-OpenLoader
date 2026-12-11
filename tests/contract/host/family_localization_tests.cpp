// Contract test: the localization family over fake compat string lookups. Localization (14) enables only when every lookup symbol resolves.
// One scenario per run: ol_host_family_localization_tests <scenario>.
#include <openloader/core/game_symbols.h>
#include <openloader/core/host_session.h>
#include <openloader/core/log.h>
#include <openloader/core/service_family.h>
#include <openloader/gamedata/gamedata.h>
#include <openloader/runtime/runtime_services.h>

#include <openloader_internal/plugin_strings.h>

#include <D2RLPlugin/localization.h>
#include <D2RLPlugin/resources.h>

#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "test_support.h"
#include "seam_fakes.h"

using namespace openloader;
using D2RL::ServiceId;
using QueryResult = internal::compat::QueryResult;
namespace Loc     = D2RL::Localization;
namespace Res     = D2RL::Resources;

namespace {

// The fake string view layout; any coherent offsets do.
constexpr size_t kViewData = 24, kViewLength = 8;

const char* const kRequired[] = {"compat.fn.get_namespaced_string_by_id", "compat.fn.resolve_namespaced_string_key",
                                 "game.field.str_view.data", "game.field.str_view.length", "game.var.missing_text"};
constexpr const char* kSetPlugins = "compat.fn.set_plugin_string_sources";

// Stands in for compat's string store.
struct Store {
	struct Source {
		std::string nameSpace, path, json;
		bool operator==(const Source&) const = default;
	};
	std::map<uint32_t, std::string>    byId;
	std::map<std::string, std::string> byKey;
	const char*                        missing = "<missing>";
	std::vector<Source>                plugins;
	int                                pushes = 0;
	bool                               accept = true;
} g_store;

const char* Miss() {
	return g_store.missing != nullptr ? g_store.missing : "";
}

const char* ById(uint32_t id) {
	const auto it = g_store.byId.find(id);
	return it != g_store.byId.end() ? it->second.c_str() : Miss();
}

const char* ByKey(const void* view) {
	const char* data   = nullptr;
	size_t      length = 0;
	std::memcpy(&data, static_cast<const char*>(view) + kViewData, sizeof(data));
	std::memcpy(&length, static_cast<const char*>(view) + kViewLength, sizeof(length));
	const auto it = g_store.byKey.find(std::string(data, length));
	return it != g_store.byKey.end() ? it->second.c_str() : Miss();
}

int32_t SetPlugins(const ol_plugin_string_source* sources, size_t count) {
	++g_store.pushes;
	if (!g_store.accept && count != 0) {
		return 0;
	}
	g_store.plugins.clear();
	for (size_t i = 0; i < count; ++i) {
		g_store.plugins.push_back({sources[i].nameSpace, sources[i].path, std::string(sources[i].json, sources[i].jsonSize)});
	}
	return 1;
}

class FakeHost final : public internal::HostServices {
public:
	std::string              omit;
	internal::AttachSnapshot snapshot;

	const internal::AttachSnapshot& attach() const noexcept override { return snapshot; }
	bool hasLogSink() const noexcept override { return false; }
	bool hasPostToGameThread() const noexcept override { return false; }
	bool hasVfsRead() const noexcept override { return false; }
	bool hasGameSymbols() const noexcept override { return true; }
	void log(ol_log_level_t, const char*, const char*) noexcept override {}
	int32_t postToGameThread(ol_task_fn, void*) noexcept override { return OL_ERR_UNAVAILABLE; }
	int32_t vfsRead(const char*, void*, size_t, size_t*) noexcept override { return OL_ERR_UNAVAILABLE; }

	int32_t resolveGameSymbol(const char* name, ol_symbol_kind_t kind, uint64_t* outValue) noexcept override {
		struct Symbol {
			const char*      name;
			ol_symbol_kind_t kind;
			uint64_t         value;
		};
		const Symbol symbols[] = {
			{kRequired[0], OL_SYM_FN, reinterpret_cast<uintptr_t>(&ById)},
			{kRequired[1], OL_SYM_FN, reinterpret_cast<uintptr_t>(&ByKey)},
			{kRequired[2], OL_SYM_FIELD, kViewData},
			{kRequired[3], OL_SYM_FIELD, kViewLength},
			{kRequired[4], OL_SYM_VAR, reinterpret_cast<uintptr_t>(&g_store.missing)},
			{kSetPlugins, OL_SYM_FN, reinterpret_cast<uintptr_t>(&SetPlugins)},
		};
		for (const Symbol& symbol : symbols) {
			if (symbol.kind == kind && std::strcmp(symbol.name, name) == 0 && omit != name) {
				*outValue = symbol.value;
				return OL_SYM_OK;
			}
		}
		return OL_SYM_NOT_FOUND;
	}
};

struct CaptureLog final : core::LogSink {
	std::vector<std::string> lines;
	void Write(core::LogLevel, std::string_view message) noexcept override { lines.emplace_back(message); }
	bool Has(std::string_view text) const {
		for (const auto& line : lines) {
			if (line.find(text) != std::string::npos) {
				return true;
			}
		}
		return false;
	}
};

struct Plugin {
	D2RL::PluginContext context {};
	core::OwnerKey      key;
};

struct Rig {
	CaptureLog                           log;
	std::unique_ptr<core::Core>          core;
	core::ServiceTables                  tables;
	FakeHost                             host;
	core::GameSymbols                    symbols {host};
	gamedata::GameData                   data;
	fake::ThreadQueues                   queues;
	fake::LifecycleHub                   hub;
	Plugin                               alpha;
	std::unique_ptr<core::ServiceFamily> family;

	Rig() {
		g_store = {};
		core::CoreOptions options;
		options.log = &log;
		core        = std::make_unique<core::Core>(options);
		tables.Bind(core.get());
		alpha.context.contextSize = sizeof(alpha.context);
		alpha.context.pluginId    = "test.alpha";
		alpha.context.loadScope   = D2RL::LoadScope::Mod;
		const auto registered = core->Owners().Register(&alpha.context);
		CHECK(registered.has_value());
		alpha.key = *registered;
	}
	~Rig() {
		family.reset();
		tables.Bind(nullptr);
	}

	void Start(bool withSymbols = true) {
		core::ServiceFamilyContext context {*core, tables, data, withSymbols ? &symbols : nullptr, nullptr, log, host, queues, hub};
		family = core::CreateLocalizationFamily(context);
	}
	void Publish() { CHECK(core->Owners().Publish(alpha.key)); }

	QueryResult Query(uint32_t version, const void** table) {
		return tables.query(&alpha.context, static_cast<uint32_t>(ServiceId::Localization), version, table);
	}
	const D2RL::LocalizationService* Strings() {
		const void* table = nullptr;
		CHECK(Query(2, &table) == QueryResult::Success);
		return static_cast<const D2RL::LocalizationService*>(table);
	}
	const D2RL::ResourceService* Resources() {
		const void* table = nullptr;
		CHECK(core->Services().Query(&alpha.context, ServiceId::Resource, 1, &table) == D2RL::ServiceQueryResult::Success);
		return static_cast<const D2RL::ResourceService*>(table);
	}
	Res::Result Register(const char* path, const std::string& bytes, Res::RegistrationHandle& handle) {
		const Res::ResourceRegistration registration {Res::ResourceRegistrationSize, 0, path, bytes.data(), bytes.size()};
		return Resources()->registerResource(&alpha.context, &registration, &handle);
	}

	std::string ByKeyText(const char* key) {
		char     out[64] {};
		uint32_t required = 0;
		const auto result = Strings()->getStringByKey(&alpha.context, key, out, sizeof(out), &required);
		CHECK(result == Loc::Result::Success || result == Loc::Result::NotFound);
		return result == Loc::Result::Success ? out : "<not found>";
	}
	std::string ByIdText(uint32_t id) {
		char     out[64] {};
		uint32_t required = 0;
		const auto result = Strings()->getStringById(&alpha.context, id, out, sizeof(out), &required);
		CHECK(result == Loc::Result::Success || result == Loc::Result::NotFound);
		return result == Loc::Result::Success ? out : "<not found>";
	}
};

void CheckUnavailable(Rig& rig) {
	const void* table = nullptr;
	CHECK(rig.family == nullptr);
	CHECK(!rig.tables.IsEnabled(14));
	CHECK(rig.Query(2, &table) == QueryResult::Unavailable && table == nullptr);
}

void NoSymbolsUnavailable() {
	Rig rig;
	rig.Publish();
	rig.Start(false);
	CheckUnavailable(rig);
}

void AnyMissingLookupSymbolUnavailable() {
	for (const char* name : kRequired) {
		Rig rig;
		rig.Publish();
		rig.host.omit = name;
		rig.Start();
		CheckUnavailable(rig);
		CHECK(rig.log.Has(std::string("the game symbol ") + name + " is not bound"));
	}
}

void LookupsReachCompat() {
	Rig rig;
	rig.Publish();
	rig.Start();
	CHECK(rig.family != nullptr);
	g_store.byKey = {{"d2r:Gold", "Gold"}, {"test.alpha:Hello", "Hi"}, {"mod:Empty", ""}};
	g_store.byId  = {{5, "Five"}};
	CHECK_EQ(rig.ByKeyText("d2r:Gold"), std::string("Gold"));
	CHECK_EQ(rig.ByKeyText("Hello"), std::string("Hi")); // a plain key takes the plugin's namespace
	CHECK_EQ(rig.ByKeyText("mod:Empty"), std::string());
	CHECK_EQ(rig.ByKeyText("d2r:Absent"), std::string("<not found>"));
	CHECK_EQ(rig.ByIdText(5), std::string("Five"));
	CHECK_EQ(rig.ByIdText(6), std::string("<not found>"));
	g_store.missing = nullptr; // compat answers "" until the game has a missing text
	CHECK_EQ(rig.ByKeyText("d2r:Absent"), std::string("<not found>"));
	CHECK_EQ(rig.ByIdText(6), std::string("<not found>"));
	const void* table = nullptr;
	CHECK(rig.Query(1, &table) == QueryResult::UnsupportedVersion && table == nullptr);
}

void PluginStringsReachStore() {
	Rig rig;
	rig.Start();
	const std::string first = R"([{"Key":"Hello","enUS":"Hi"}])";
	const std::string late  = R"([{"Key":"Late","enUS":"Later"}])";
	const Store::Source firstSource {"test.alpha", "data/local/lng/strings/d2rloader/test.alpha/ui.json", first};
	const Store::Source lateSource {"test.alpha", "data/local/lng/strings/d2rloader/test.alpha/late.json", late};
	Res::RegistrationHandle ui = 0, other = 0, lateHandle = 0, refused = 0;
	CHECK(rig.Register(firstSource.path.c_str(), first, ui) == Res::Result::Success);
	CHECK(rig.Register("data/global/excel/d2rloader/test.alpha/table.txt", "x", other) == Res::Result::Success);
	CHECK(g_store.plugins.empty()); // staged resources are not published yet
	rig.Publish();
	CHECK((g_store.plugins == std::vector<Store::Source> {firstSource}));
	CHECK(rig.Register(lateSource.path.c_str(), late, lateHandle) == Res::Result::Success);
	CHECK((g_store.plugins == std::vector<Store::Source> {firstSource, lateSource}));

	g_store.accept = false; // a rejected set fails the registration that caused it
	CHECK(rig.Register("data/local/lng/strings/d2rloader/test.alpha/bad.json", "[", refused) == Res::Result::Conflict);
	g_store.accept = true;
	CHECK((g_store.plugins == std::vector<Store::Source> {firstSource, lateSource}));

	CHECK(rig.Resources()->unregisterResource(&rig.alpha.context, lateHandle) == Res::Result::Success);
	CHECK((g_store.plugins == std::vector<Store::Source> {firstSource}));
	CHECK(rig.core->Owners().Drain(rig.alpha.key));
	CHECK(g_store.plugins.empty());
}

void MissingPluginStringSymbolStillServes() {
	Rig rig;
	rig.host.omit = kSetPlugins;
	rig.Start();
	CHECK(rig.family != nullptr);
	CHECK(rig.log.Has(std::string("Plugin strings are not in the string store: the game symbol ") + kSetPlugins));
	Res::RegistrationHandle handle = 0;
	CHECK(rig.Register("data/local/lng/strings/d2rloader/test.alpha/ui.json", "[]", handle) == Res::Result::Success);
	rig.Publish();
	CHECK_EQ(g_store.pushes, 0);
	g_store.byId = {{1, "One"}};
	CHECK_EQ(rig.ByIdText(1), std::string("One"));
}

void TeardownRestoresDefaults() {
	Rig rig;
	rig.Publish();
	rig.Start();
	runtime::RuntimeServices* services = runtime::ActiveRuntimeServices();
	CHECK(services != nullptr);
	g_store.byId = {{1, "One"}};
	CHECK(services->Hooks().StringById(1) != nullptr);
	rig.family.reset();
	CheckUnavailable(rig);
	CHECK(services->Hooks().StringById(1) == nullptr);
}

}

int main(int argc, char** argv) {
	openloader::test::DisableErrorDialogs();
	const std::map<std::string, void (*)()> scenarios = {
		{"no_symbols_unavailable", NoSymbolsUnavailable},
		{"any_missing_lookup_symbol_unavailable", AnyMissingLookupSymbolUnavailable},
		{"lookups_reach_compat", LookupsReachCompat},
		{"plugin_strings_reach_store", PluginStringsReachStore},
		{"missing_plugin_string_symbol_still_serves", MissingPluginStringSymbolStillServes},
		{"teardown_restores_defaults", TeardownRestoresDefaults},
	};
	const auto it = argc == 2 ? scenarios.find(argv[1]) : scenarios.end();
	if (it == scenarios.end()) {
		std::fprintf(stderr, "unknown scenario\n");
		return 2;
	}
	it->second();
	return 0;
}
