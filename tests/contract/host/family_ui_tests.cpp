// UI family contract tests: the real host against a fake symbol resolver. One scenario per run.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <compose.h>

#include <openloader/core/core_event_hub.h>
#include <openloader/core/host_session.h>
#include <openloader/frontend/input.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>

#include "seam_fakes.h"
#include "test_support.h"

namespace fs = std::filesystem;
using namespace openloader;
using openloader::test::HasRecord;

namespace {

constexpr const char* KeyStateSymbol = "core.fn.get_async_key_state";
constexpr uint32_t    VkF5 = 0x74, VkF6 = 0x75, VkF7 = 0x76, VkShift = 0x10;
constexpr uint32_t    ServiceQuerySuccess = 0, ServiceQueryUnavailable = 4;

std::set<uint32_t> g_down;

uint32_t FakeKeyState(uint32_t virtualKey) {
	return g_down.contains(virtualKey) ? 0x8001u : 0x0001u;
}

// The fake host with a symbol resolver; the shared fake has none.
class SymbolHost final : public internal::HostServices {
public:
	internal::AttachSnapshot            snapshot;
	std::map<std::string, uint64_t>     symbols;
	bool                                hasSymbols = true;
	std::vector<std::string>            lines;
	mutable std::mutex                  mutex;

	const internal::AttachSnapshot& attach() const noexcept override { return snapshot; }
	bool hasLogSink() const noexcept override { return true; }
	bool hasPostToGameThread() const noexcept override { return false; }
	bool hasVfsRead() const noexcept override { return false; }
	bool hasGameSymbols() const noexcept override { return hasSymbols; }
	int32_t resolveGameSymbol(const char* name, ol_symbol_kind_t, uint64_t* out) noexcept override {
		const auto it = symbols.find(name);
		if (!hasSymbols || it == symbols.end()) {
			return OL_SYM_NOT_FOUND;
		}
		*out = it->second;
		return OL_SYM_OK;
	}
	void log(ol_log_level_t level, const char* subsystem, const char* message) noexcept override {
		std::lock_guard lock(mutex);
		lines.push_back(std::to_string(level) + " " + subsystem + " " + message);
	}
	int32_t postToGameThread(ol_task_fn, void*) noexcept override { return OL_ERR_UNAVAILABLE; }
	int32_t vfsRead(const char*, void*, size_t, size_t*) noexcept override { return OL_ERR_UNAVAILABLE; }
	size_t Count(const std::string& text) const {
		std::lock_guard lock(mutex);
		return static_cast<size_t>(std::count_if(lines.begin(), lines.end(), [&](const std::string& l) { return l.find(text) != std::string::npos; }));
	}
};

// One attach session with the input fixture plugin loaded.
struct Session {
	fs::path                 root;
	std::string              pluginDirText, configText, keyText = "fakegame", manifestText = "manifest";
	fake::Registry           registry;
	SymbolHost               host;
	fake::ThreadQueues       queues;
	fake::LifecycleHub       hub;
	fake::HookService        hooks;
	fake::CompatAdapter      adapter;
	internal::AttachSnapshot snapshot;
	compose::ComposeContext  context {registry, snapshot};
	internal::PluginHost*    plugins = nullptr;
	bool                     started = false;

	Session(const std::string& name, bool bindKeyState) {
		root = fs::path(FAMILY_UI_WORK_DIR) / name;
		std::error_code error;
		fs::remove_all(root, error);
		fs::create_directories(root / L"plugins");
		std::ofstream(root / L"OpenLoader.toml");
		openloader::test::CopyFile(FAMILY_UI_FIXTURE_DLL, root / L"plugins" / L"input.dll");
		pluginDirText             = core::Narrow((root / L"plugins").wstring());
		configText                = core::Narrow((root / L"OpenLoader.toml").wstring());
		snapshot.interfaceVersion = 1;
		snapshot.moduleBase       = 0x140000000;
		snapshot.moduleSize       = 0x1000;
		snapshot.imageKey         = keyText;
		snapshot.manifestPath     = manifestText;
		snapshot.configPath       = configText;
		snapshot.pluginDir        = pluginDirText;
		host.snapshot             = snapshot;
		if (bindKeyState) {
			host.symbols[KeyStateSymbol] = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&FakeKeyState));
		}
		g_down.clear();
		openloader::test::ClearRecords();
	}
	~Session() { Stop(); }

	void Attach() {
		CHECK(registry.publishAs<internal::HostServices>(host));
		CHECK(registry.publishAs<internal::ThreadQueues>(queues));
		CHECK(registry.publishAs<internal::LifecycleHub>(hub));
		CHECK(registry.publishAs<internal::HookService>(hooks));
		CHECK(registry.publishAs<internal::compat::CompatAdapter>(adapter));
		CHECK_EQ(compose::composeHost(context), static_cast<int32_t>(OL_OK));
		started = true;
		adapter.source = registry.findAs<internal::compat::ServiceTableSource>();
		adapter.log    = &host;
		CHECK_EQ(compose::linkHost(context), static_cast<int32_t>(OL_OK));
		plugins = registry.findAs<internal::PluginHost>();
		CHECK_EQ(plugins->loadAll(), static_cast<int32_t>(OL_OK));
	}

	void Stop() {
		if (!started) {
			return;
		}
		started = false;
		hub.shutdown();
		plugins->unloadAll();
		compose::unlinkHost(context);
		compose::decomposeHost(context);
	}

	[[nodiscard]] core::HostSession& Host() const { return *static_cast<core::HostSession*>(plugins); }

	[[nodiscard]] const D2RL::PluginContext* PluginContext() const {
		const auto loaded = openloader::test::FindLoaded(Host().CoreRef().LoadedPlugins(), "fx.input");
		CHECK(loaded.has_value());
		return loaded->context;
	}

	internal::compat::QueryResult Query(uint32_t id, uint32_t version, const void** table) const {
		return adapter.source->query(PluginContext(), id, version, table);
	}
};

void MissingSymbol() {
	Session s("missing_symbol", false);
	s.Attach();
	const void* table = &s;
	CHECK(s.Query(7, 1, &table) == internal::compat::QueryResult::Unavailable);
	CHECK(table == nullptr);
	CHECK(!s.Host().Tables().IsEnabled(7));
	CHECK(HasRecord("query:7:" + std::to_string(ServiceQueryUnavailable)));
	CHECK_EQ(s.host.Count(KeyStateSymbol), size_t {1});
	CHECK(!s.Host().Events().onKeyEvent(VkF5, true));
	CHECK(frontend::InputProvider::Instance() == nullptr);
}

void NoSymbolTable() {
	Session s("no_symbol_table", true);
	s.host.hasSymbols = false;
	s.Attach();
	const void* table = nullptr;
	CHECK(s.Query(7, 1, &table) == internal::compat::QueryResult::Unavailable);
	CHECK(!s.Host().Tables().IsEnabled(7));
	CHECK_EQ(s.host.Count(KeyStateSymbol), size_t {1});
}

void FullResolver() {
	Session s("full_resolver", true);
	s.Attach();
	const void* table = nullptr;
	CHECK(s.Query(7, 1, &table) == internal::compat::QueryResult::Success);
	CHECK(table != nullptr);
	CHECK(static_cast<const D2RL::InputService*>(table)->serviceVersion == 1);
	table = &s;
	CHECK(s.Query(7, 2, &table) == internal::compat::QueryResult::UnsupportedVersion);
	CHECK(table == nullptr);
	CHECK(s.Host().Tables().IsEnabled(7));
	CHECK(HasRecord("query:7:" + std::to_string(ServiceQuerySuccess)));
	CHECK(HasRecord("register:fire:0"));
	CHECK(HasRecord("register:pass:0"));
	CHECK_EQ(s.host.Count(KeyStateSymbol), size_t {0});
}

void KeyDispatch() {
	Session s("key_dispatch", true);
	s.Attach();
	core::CoreEventHub& events = s.Host().Events();
	CHECK(events.onKeyEvent(VkF5, true));                // "fire" handles the press: consumed
	CHECK(HasRecord("action:fire:1"));
	CHECK(!events.onKeyEvent(VkF5, false));              // releases are never consumed
	CHECK(HasRecord("action:fire:2"));
	CHECK(!events.onKeyEvent(VkF6, true));               // "pass" sees the key and ignores it
	CHECK(HasRecord("action:pass:1"));
	CHECK(!events.onKeyEvent(VkF7, true));               // nothing bound
	g_down.insert(VkShift);                              // the modifier mask comes from the key-state symbol
	CHECK(!events.onKeyEvent(VkF5, true));
	s.Stop();
	CHECK(frontend::InputProvider::Instance() == nullptr);
}

void BindingsFile() {
	Session s("bindings_file", true);
	s.Attach();
	frontend::InputProvider* provider = frontend::InputProvider::Instance();
	CHECK(provider != nullptr);
	CHECK_EQ(provider->ActionCount(), size_t {2});
	CHECK(provider->SaveBindings());
	CHECK(fs::is_regular_file(s.root / L"config" / L"input-bindings.toml"));
}

}

int main(int argc, char** argv) {
	openloader::test::DisableErrorDialogs();
	const std::map<std::string, void (*)()> scenarios {
		{"missing_symbol", MissingSymbol}, {"no_symbol_table", NoSymbolTable}, {"full_resolver", FullResolver},
		{"key_dispatch", KeyDispatch},     {"bindings_file", BindingsFile}};
	const auto scenario = argc > 1 ? scenarios.find(argv[1]) : scenarios.end();
	if (scenario == scenarios.end()) {
		std::fprintf(stderr, "usage: ol_family_ui_contract_tests <scenario>\n");
		return 2;
	}
	scenario->second();
	std::printf("scenario %s passed\n", argv[1]);
	return 0;
}
