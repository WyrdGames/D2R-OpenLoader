// Plugin-host contract tests: the real host (composeHost/linkHost/loadAll) against fake seam
// interfaces and fixture plugins. One scenario per run: ol_host_contract_tests <scenario>.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <compose.h>

#include <openloader/api/ol_dispatch.h>
#include <openloader/core/host_session.h>
#include <openloader/core/plugin_order.h>
#include <openloader/runtime/runtime_services.h>

#include <ol_mapper/cli.h>
#include <ol_mapper/launch_env.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <sstream>
#include <thread>
#include <type_traits>

#include "handoff_drive.hpp"
#include "seam_fakes.h"
#include "test_support.h"
#include HOST_FIXTURE_PATHS_HEADER

namespace fs = std::filesystem;
using namespace openloader;
using openloader::test::CopyFile;
using openloader::test::Records;

extern "C" void __cdecl D2RLTestRecord(const char* line);

namespace {

void Record(const std::string& line) {
	D2RLTestRecord(line.c_str());
}

std::string Utf8(const fs::path& path) {
	return core::Narrow(path.wstring());
}

std::string ReadFile(const fs::path& path) {
	std::ifstream     in(path, std::ios::binary);
	std::stringstream text;
	text << in.rdbuf();
	return text.str();
}

void WriteFile(const fs::path& path, const std::string& text) {
	fs::create_directories(path.parent_path());
	std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
}

bool HasRecord(const std::string& line) {
	return openloader::test::HasRecord(line);
}

int Index(const std::string& line) {
	const auto records = Records();
	for (size_t i = 0; i < records.size(); ++i) {
		if (records[i] == line) {
			return static_cast<int>(i);
		}
	}
	return -1;
}

std::vector<std::string> RecordsWith(std::string_view prefix) {
	std::vector<std::string> out;
	for (const auto& record : Records()) {
		if (record.rfind(prefix, 0) == 0) {
			out.push_back(record);
		}
	}
	return out;
}

// One attach session: fake seam interfaces, a work directory with plugins, the real host.
struct Session {
	fs::path                 root;
	fs::path                 pluginDir;
	std::string              pluginDirText, configText, keyText = "fakegame", manifestText = "manifest";
	fake::Registry           registry;
	fake::HostServices       host;
	fake::ThreadQueues       queues;
	fake::LifecycleHub       hub;
	fake::HookService        hooks;
	fake::CompatAdapter      adapter;
	internal::AttachSnapshot snapshot;
	compose::ComposeContext  context {registry, snapshot};
	internal::PluginHost*    plugins = nullptr;
	core::HostSession*       session = nullptr;
	bool                     started = false;

	explicit Session(const std::string& name, const std::string& toml = {}, bool withConfig = true) {
		root = fs::path(HOST_FIXTURE_WORK_DIR) / name;
		std::error_code error;
		fs::remove_all(root, error);
		pluginDir = root / L"plugins";
		fs::create_directories(pluginDir);
		if (withConfig) {
			WriteFile(root / L"OpenLoader.toml", toml);
		}
		pluginDirText = Utf8(pluginDir);
		configText    = withConfig ? Utf8(root / L"OpenLoader.toml") : std::string();
		snapshot.interfaceVersion = 1;
		snapshot.moduleBase       = 0x140000000;
		snapshot.moduleSize       = 0x1000;
		snapshot.imageKey         = keyText;
		snapshot.manifestPath     = manifestText;
		snapshot.configPath       = configText;
		snapshot.pluginDir        = pluginDirText;
		adapter.trace = hooks.trace = queues.trace = [](const std::string& line) { Record(line); };
	}
	~Session() {
		Stop();
	}

	fs::path Put(const wchar_t* fixture, const wchar_t* fileName) {
		const fs::path target = pluginDir / fileName;
		CopyFile(fixture, target);
		return target;
	}

	// compose + link: the host is built and linked; nothing is loaded yet.
	void Start() {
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
		CHECK(plugins != nullptr);
		session = static_cast<core::HostSession*>(plugins);
	}
	void Load() {
		CHECK_EQ(plugins->loadAll(), static_cast<int32_t>(OL_OK));
	}
	void Attach() {
		Start();
		Load();
	}
	void Stop() {
		if (!started) {
			return;
		}
		started = false;
		if (!hub.down) {
			hub.shutdown();
		}
		plugins->unloadAll();
		compose::unlinkHost(context);
		compose::decomposeHost(context);
	}

	const D2RL::PluginContext* Context(const char* id) const {
		for (const auto& plugin : session->CoreRef().LoadedPlugins()) {
			if (plugin.id == id) {
				return plugin.context;
			}
		}
		return nullptr;
	}
	std::vector<std::string> LoadedIds() const {
		std::vector<std::string> ids;
		for (const auto& plugin : session->CoreRef().LoadedPlugins()) {
			ids.push_back(plugin.id);
		}
		return ids;
	}
	core::OwnerState State(const char* id) const {
		return session->CoreRef().Owners().Find(Context(id))->state;
	}
	uint64_t Token(const char* id) const {
		return session->CoreRef().Owners().Find(Context(id))->key.generation;
	}
	// The fixture's test hook: queues a task as the plugin and returns the Threads::Result.
	uint32_t Queue(const char* id, bool game) const {
		for (const auto& plugin : session->CoreRef().LoadedPlugins()) {
			if (plugin.id == id) {
				const auto fn = reinterpret_cast<uint32_t(__cdecl*)(int)>(
					reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(plugin.path.c_str()), "HostFixtureQueue")));
				CHECK(fn != nullptr);
				return fn(game ? 1 : 0);
			}
		}
		return 1000;
	}
};

std::vector<std::string> Ids(std::initializer_list<const char*> ids) {
	return {ids.begin(), ids.end()};
}

// --- scopes from the launcher's game folder and mod --------------------------------

struct ScopedEnv {
	std::vector<std::wstring> names;
	void Set(const wchar_t* name, const std::wstring& value) {
		names.emplace_back(name);
		CHECK(SetEnvironmentVariableW(name, value.c_str()) != 0);
	}
	~ScopedEnv() {
		for (const auto& name : names) {
			SetEnvironmentVariableW(name.c_str(), nullptr);
		}
	}
};

void ScopesFromLaunch() {
	Session s("scopes_from_launch");
	const auto put = [&](const wchar_t* fixture, const fs::path& directory, const wchar_t* name) {
		fs::create_directories(directory);
		CopyFile(fixture, directory / name);
	};
	const fs::path mod    = s.root / L"mods" / L"examplemod" / L"d2rloader";
	const fs::path global = s.root / L"d2rloader";
	put(HOST_FIXTURE_DLL_a, mod / L"plugins", L"a.dll");
	put(HOST_FIXTURE_DLL_good, mod / L"plugins", L"good.dll");
	put(HOST_FIXTURE_DLL_b, global / L"plugins", L"b.dll");
	put(HOST_FIXTURE_DLL_c, global / L"plugins", L"c.dll");
	s.Put(HOST_FIXTURE_DLL_d, L"d.dll"); // the supplied plugin directory
	WriteFile(mod / L"config" / L"d2rloader.toml", "[d2rloader.plugins]\nload_order = [\"fx.c\", \"*\"]\n");

	ScopedEnv env;
	env.Set(L"OPENLOADER_GAME_DIR", s.root.wstring());
	env.Set(L"OPENLOADER_ACTIVE_MOD", L"examplemod");
	s.Attach();
	// The mod's own order puts fx.c first; the rest follow mod-then-global.
	CHECK((s.LoadedIds() == Ids({"fx.c", "fx.a", "fx.good", "fx.b"})));
	for (const auto& plugin : s.session->CoreRef().LoadedPlugins()) {
		CHECK(plugin.scope == (plugin.id == "fx.b" || plugin.id == "fx.c" ? D2RL::LoadScope::Global : D2RL::LoadScope::Mod));
	}
	const D2RL::PluginContext* context = s.Context("fx.a");
	CHECK(context != nullptr && std::string(context->activeMod) == "examplemod");
	CHECK(fs::path(context->pluginConfigPath) == mod / L"config" / L"fx.a.toml");
	CHECK(s.Context("fx.d") == nullptr);
	CHECK(s.host.Logged("The supplied plugin directory is not used"));
	s.Stop();

	// suppress_global_extensions leaves the mod scope alone.
	Session suppressed("scopes_suppress_global");
	suppressed.snapshot.pluginDir = {};
	fs::create_directories(suppressed.root / L"mods" / L"examplemod" / L"d2rloader" / L"plugins");
	CopyFile(HOST_FIXTURE_DLL_a, suppressed.root / L"mods" / L"examplemod" / L"d2rloader" / L"plugins" / L"a.dll");
	fs::create_directories(suppressed.root / L"d2rloader" / L"plugins");
	CopyFile(HOST_FIXTURE_DLL_b, suppressed.root / L"d2rloader" / L"plugins" / L"b.dll");
	WriteFile(suppressed.root / L"mods" / L"examplemod" / L"d2rloader" / L"config" / L"d2rloader.toml",
	          "[d2rloader.advanced]\nsuppress_global_extensions = true\n");
	ScopedEnv env2;
	env2.Set(L"OPENLOADER_GAME_DIR", suppressed.root.wstring());
	env2.Set(L"OPENLOADER_ACTIVE_MOD", L"examplemod");
	suppressed.Attach();
	CHECK((suppressed.LoadedIds() == Ids({"fx.a"})));
	CHECK(suppressed.host.Logged("the active mod disables global plugins and patches"));
	suppressed.Stop();

	// OpenLoader.toml [plugins.requires] orders plugins across mod and global scopes.
	Session req("scopes_requires",
	            "[plugins.requires]\n\"fx.a\" = [\"fx.b\"]\n\"fx.b\" = [\"fx.c\"]\n\"fx.d\" = [\"fx.missing\"]\n");
	req.snapshot.pluginDir = {};
	const fs::path reqMod    = req.root / L"mods" / L"examplemod" / L"d2rloader";
	const fs::path reqGlobal = req.root / L"d2rloader";
	put(HOST_FIXTURE_DLL_a, reqMod / L"plugins", L"a.dll");
	put(HOST_FIXTURE_DLL_b, reqGlobal / L"plugins", L"b.dll");
	put(HOST_FIXTURE_DLL_c, reqMod / L"plugins", L"c.dll");
	put(HOST_FIXTURE_DLL_d, reqGlobal / L"plugins", L"d.dll");
	ScopedEnv env3;
	env3.Set(L"OPENLOADER_GAME_DIR", req.root.wstring());
	env3.Set(L"OPENLOADER_ACTIVE_MOD", L"examplemod");
	req.Attach();
	CHECK((req.LoadedIds() == Ids({"fx.c", "fx.b", "fx.a"})));
	CHECK(req.Context("fx.d") == nullptr);
	CHECK(req.host.Logged("OL-ORDER-MISSING fx.d requires fx.missing"));
	CHECK(!req.host.Logged("[plugins.requires] is not applied"));
	req.Stop();
}

// One launcher command line decides both the mod scope the host loads and what HasActiveMod answers.
void LaunchModFlag() {
	Session s("launch_mod_flag");
	const fs::path plugins = s.root / L"mods" / L"examplemod" / L"d2rloader" / L"plugins";
	fs::create_directories(plugins);
	CopyFile(HOST_FIXTURE_DLL_a, plugins / L"a.dll");

	const std::string root = s.root.string();
	const char*       argv[] = {"launch", "--image", "game.exe", "--game-dir", root.c_str(), "--mod", "examplemod"};
	const auto        args = ol::mapper::parseCli(static_cast<int>(std::size(argv)), argv);
	CHECK(args.valid);

	ScopedEnv env;
	env.names = {L"OPENLOADER_GAME_DIR", L"OPENLOADER_ACTIVE_MOD"};
	const fs::path previous = fs::current_path();
	std::string    gameRoot;
	CHECK(ol::mapper::applyLaunchEnvironment(args, gameRoot));
	fs::current_path(previous);

	s.Attach();
	CHECK((s.LoadedIds() == Ids({"fx.a"})));
	CHECK(s.session->CoreRef().LoadedPlugins().front().scope == D2RL::LoadScope::Mod);
	CHECK(handoff_drive::has_active_mod_after_handoff() == std::optional<bool>(true));
}

// --- [LH-07] load_order and declared dependencies --------------------------------

void Lh07OrderCycle() {
	Session s("lh07_cycle",
	          "[plugins.requires]\n\"fx.a\" = [\"fx.b\"]\n\"fx.b\" = [\"fx.a\"]\n\"fx.d\" = [\"fx.a\"]\n\"fx.e\" = [\"fx.missing\"]\n");
	for (const auto& [fixture, name] : std::vector<std::pair<const wchar_t*, const wchar_t*>> {
	         {HOST_FIXTURE_DLL_good, L"good.dll"}, {HOST_FIXTURE_DLL_a, L"a.dll"}, {HOST_FIXTURE_DLL_b, L"b.dll"},
	         {HOST_FIXTURE_DLL_c, L"c.dll"},       {HOST_FIXTURE_DLL_d, L"d.dll"}, {HOST_FIXTURE_DLL_e, L"e.dll"}}) {
		s.Put(fixture, name);
	}
	s.Attach();
	// The attach does not fail; the plugins outside the cycle still load, in discovery order.
	CHECK((s.LoadedIds() == Ids({"fx.c", "fx.good"})));
	CHECK(s.host.Logged("OL-ORDER-CYCLE fx.a -> fx.b -> fx.a"));
	CHECK(s.host.Logged("OL-ORDER-BLOCKED fx.d requires fx.a"));
	CHECK(s.host.Logged("OL-ORDER-MISSING fx.e requires fx.missing"));
	CHECK_EQ(s.session->Report().Count(core::LoadEventKind::DependencyIssue), size_t {3});
	// A plugin kept out is never mapped.
	CHECK(GetModuleHandleW((s.pluginDir / L"a.dll").c_str()) == nullptr);
	CHECK(!HasRecord("load:fx.a:4") && !HasRecord("load:fx.d:4"));
}

void Lh07OrderRules() {
	using core::OrderInput;
	const auto ids = [](const core::OrderResult& r, const std::vector<OrderInput>& in) {
		std::vector<std::string> out;
		for (const size_t i : r.ordered) {
			out.push_back(in[i].id);
		}
		return out;
	};
	// A dependency beats load_order; ties keep load_order.
	std::vector<OrderInput> in {{"p1", {"p3"}}, {"p2", {}}, {"p3", {}}};
	auto                    r = core::OrderPlugins(in, {"p1", "p2", "p3"});
	CHECK((ids(r, in) == Ids({"p2", "p3", "p1"})));
	CHECK(r.issues.empty());
	// Unlisted plugins take the "*" slot, as long as their dependencies come first.
	r = core::OrderPlugins(in, {"p3", "*", "p2"});
	CHECK((ids(r, in) == Ids({"p3", "p1", "p2"})));
	// A self-dependency and a three-way cycle are reported once each, smallest id first.
	in = {{"a", {"a"}}, {"b", {"c"}}, {"c", {"d"}}, {"d", {"b"}}, {"ok", {}}};
	r  = core::OrderPlugins(in, {});
	CHECK((ids(r, in) == Ids({"ok"})));
	CHECK_EQ(r.excluded.size(), size_t {4});
	std::vector<std::string> cycles;
	for (const auto& issue : r.issues) {
		if (issue.kind == core::OrderIssueKind::DependencyCycle) {
			cycles.push_back(issue.text);
		}
	}
	CHECK((cycles == Ids({"OL-ORDER-CYCLE a -> a", "OL-ORDER-CYCLE b -> c -> d -> b"})));
	// Duplicate ids and unmatched load_order entries are reported.
	in = {{"x", {}}, {"x", {}}};
	r  = core::OrderPlugins(in, {"ghost"});
	CHECK_EQ(r.ordered.size(), size_t {1});
	CHECK_EQ(r.dropped.size(), size_t {1});
	CHECK(r.issues.size() == 2 && r.issues[0].text == "OL-ORDER-DUPLICATE x" && r.issues[1].text == "OL-ORDER-UNMATCHED ghost");
}

// --- [LH-12] per-plugin fault policy ---------------------------------------------

void Lh12FaultPolicy() {
	Session s("lh12_policy", "[plugins.fault_policy]\n\"fx.report\" = \"report\"\n");
	s.Put(HOST_FIXTURE_DLL_faulttask, L"faulttask.dll");
	s.Put(HOST_FIXTURE_DLL_report, L"report.dll");
	s.Put(HOST_FIXTURE_DLL_good, L"good.dll");
	s.Attach();
	CHECK_EQ(s.plugins->loadedCount(), size_t {3});
	for (const char* id : {"fx.faulttask", "fx.report", "fx.good"}) {
		CHECK_EQ(s.Queue(id, false), 0u);
	}
	s.queues.drain(internal::ThreadRole::Ui);
	// The default policy disables the plugin that faulted: quiesced, tasks cancelled, hooks removed.
	CHECK(s.State("fx.faulttask") == core::OwnerState::Quiesced);
	CHECK(s.host.Logged("OL-PLUGIN-FAULT fx.faulttask policy=disable"));
	CHECK(std::count(s.queues.cancelled.begin(), s.queues.cancelled.end(), s.Token("fx.faulttask")) == 1);
	CHECK(std::count(s.hooks.removed.begin(), s.hooks.removed.end(), s.Token("fx.faulttask")) == 1);
	CHECK_EQ(s.Queue("fx.faulttask", false), 4u); // Threads::Result::OwnerInactive
	// Outside gameplay the report policy only changes the log label: that plugin is stopped too; other plugins are untouched.
	CHECK(s.host.Logged("OL-PLUGIN-FAULT fx.report policy=report"));
	CHECK(s.State("fx.report") == core::OwnerState::Quiesced);
	CHECK(s.State("fx.good") == core::OwnerState::Published);
	CHECK_EQ(s.Queue("fx.report", false), 4u);
	CHECK_EQ(s.Queue("fx.good", false), 0u);
	CHECK(std::count(s.hooks.removed.begin(), s.hooks.removed.end(), s.Token("fx.report")) == 1);
	CHECK_EQ(s.plugins->loadedCount(), size_t {3});
}

void Lh12LoadFault() {
	Session s("lh12_load");
	s.Put(HOST_FIXTURE_DLL_crashload, L"crashload.dll");
	s.Put(HOST_FIXTURE_DLL_good, L"good.dll");
	s.Attach(); // a plugin that crashes in its load export does not fail the attach
	// The session stays in the attach phase until the attach entry says it is over.
	CHECK_EQ(s.session->CoreRef().OpenApi().Phase(), static_cast<uint32_t>(OL_PHASE_ATTACH));
	s.plugins->attachEnded();
	CHECK_EQ(s.session->CoreRef().OpenApi().Phase(), static_cast<uint32_t>(OL_PHASE_RUNNING));
	CHECK((s.LoadedIds() == Ids({"fx.good"})));
	CHECK(s.session->Report().FindById(core::LoadEventKind::Failed, "fx.crashload") != nullptr);
	CHECK(HasRecord("bind:fx.crashload:4"));
	CHECK(HasRecord("unbind:fx.crashload"));
	CHECK_EQ(s.hooks.removed.size(), size_t {1});
	CHECK_EQ(s.session->CoreRef().Owners().Count(), size_t {1});
	CHECK(s.adapter.bound.size() == 1);
}

// --- [LH-14] worker threads and shutdown -----------------------------------------


void Lh14Workers() {
	Session s("lh14_workers");
	s.Put(HOST_FIXTURE_DLL_good, L"good.dll");
	s.Attach();
	auto&              workers = s.session->Workers();
	std::atomic<bool> started {false};
	std::atomic<bool> sawStop {false};
	CHECK(workers.Start(0, "core-worker", [&](const core::StopToken& token) {
		started = true;
		while (!token.WaitFor(std::chrono::milliseconds(5))) {
		}
		sawStop = true;
	}));
	// A worker of a plugin stops before that plugin's unload export.
	CHECK(workers.Start(s.Token("fx.good"), "plugin-worker", [&](const core::StopToken& token) {
		while (!token.WaitFor(std::chrono::milliseconds(5))) {
		}
		Record("worker-end");
	}));
	for (int i = 0; i < 500 && !started.load(); ++i) {
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	CHECK(started.load());
	CHECK_EQ(workers.Count(), size_t {2});

	s.hub.shutdown();      // LifecycleSink::onShutdown
	CHECK(sawStop.load()); // joined before onShutdown returned
	CHECK_EQ(workers.Count(), size_t {0});
	CHECK(workers.Closed());
	CHECK(!workers.Start(0, "late", [](const core::StopToken&) {}));
	CHECK(HasRecord("worker-end"));
	// After onShutdown the Thread service posts nothing.
	CHECK_EQ(s.Queue("fx.good", false), 2u); // Threads::Result::Unavailable
	s.plugins->unloadAll();
	CHECK(Index("worker-end") < Index("unload:fx.good"));
}

void Lh14WorkerStuck() {
	core::WorkerRegistry workers;
	std::string          stuckName;
	workers.onStuck = [&](const std::string& name) { stuckName = name; };
	std::atomic<bool> release {false};
	std::atomic<bool> exited {false};
	CHECK(workers.Start(0, "ignores-stop", [&](const core::StopToken&) {
		while (!release.load()) {
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		exited = true;
	}));
	CHECK_EQ(workers.StopAll(std::chrono::milliseconds(50)), size_t {1});
	CHECK_EQ(stuckName, std::string("ignores-stop"));
	release = true;
	for (int i = 0; i < 500 && !exited.load(); ++i) {
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	CHECK(exited.load());
}

void Lh14WorkerFault() {
	Session s("lh14_worker_fault");
	s.Put(HOST_FIXTURE_DLL_good, L"good.dll");
	s.Attach();
	auto&             workers = s.session->Workers();
	const uint64_t    owner   = s.Token("fx.good");
	std::atomic<bool> raised {false};
	CHECK(workers.Start(owner, "crash-worker", [&](const core::StopToken&) {
		raised.store(true, std::memory_order_release);
		RaiseException(0xE0001234u, 0, 0, nullptr);
	}));
	for (int i = 0; i < 500 && (!raised.load(std::memory_order_acquire) || workers.Count() != 0); ++i) {
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	// StopAll joins the retiring faulting worker so report() finishes before we assert logs and tear down.
	s.hub.shutdown();
	CHECK_EQ(workers.Count(), size_t {0});
	CHECK(s.host.Logged("OL-WORKER-FAULT crash-worker"));
	CHECK(s.host.Logged("Plugin 'fx.good' faulted in worker 'crash-worker'"));
	s.plugins->unloadAll();
}

// --- [LH-16] Resource reads through the host VFS ---------------------------------

enum class VfsMode { Serve, Unavailable };

void Lh16Vfs() {
	using runtime::ResourceServiceProvider;
	using Status = ResourceServiceProvider::ReadStatus;
	std::vector<uint8_t> bytes;
	const auto           text = [&] { return std::string(bytes.begin(), bytes.end()); };
	{
		// No host VFS: plain files under the data directory.
		Session s("lh16_plain");
		WriteFile(s.root / L"data" / L"global" / L"plain.txt", "plain");
		s.Attach();
		auto& resource = runtime::ActiveRuntimeServices()->resource;
		CHECK(resource.ReadVirtual("data/global/plain.txt", bytes) == Status::Ok && text() == "plain");
		CHECK(resource.ReadVirtual("Data\\Global\\PLAIN.txt", bytes) == Status::Ok && text() == "plain");
		CHECK(resource.ReadVirtual("data/global/none.txt", bytes) == Status::NotFound);
		CHECK(resource.ReadVirtual("data/global/../x.txt", bytes) == Status::InvalidPath);
		CHECK(resource.ReadVirtual("elsewhere/x.txt", bytes) == Status::InvalidPath);
	}
	{
		Session s("lh16_vfs");
		WriteFile(s.root / L"data" / L"global" / L"plain.txt", "plain");
		VfsMode mode  = VfsMode::Serve;
		int     calls = 0;
		s.host.vfsSupplied = true;
		s.host.vfs         = [&](const std::string& path, void* buffer, size_t capacity, size_t* out) -> int32_t {
            ++calls;
            if (mode == VfsMode::Unavailable) {
                return OL_ERR_UNAVAILABLE;
            }
            static const std::string content = "from-vfs";
            if (path != "data/global/vfs.txt") {
                return OL_ERR_NOT_FOUND;
            }
            *out = content.size();
            if (capacity < content.size()) {
                return OL_ERR_BUFFER_TOO_SMALL;
            }
            std::memcpy(buffer, content.data(), content.size());
            return OL_OK;
		};
		s.Attach();
		auto& resource = runtime::ActiveRuntimeServices()->resource;
		CHECK(resource.ReadVirtual("data/global/vfs.txt", bytes) == Status::Ok && text() == "from-vfs");
		CHECK_EQ(calls, 2); // a size query, then the read
		// The host's NotFound is final: the plain file is not consulted.
		CHECK(resource.ReadVirtual("data/global/plain.txt", bytes) == Status::NotFound);
		// A VFS that is unavailable falls back to plain files.
		mode = VfsMode::Unavailable;
		CHECK(resource.ReadVirtual("data/global/plain.txt", bytes) == Status::Ok && text() == "plain");
	}
}

// --- [CF-02] typed config, [CF-03] read-only loader settings ---------------------

void Cf02TypedConfig() {
	using core::ConfigStatus;
	const auto doc = core::ConfigDocument::Parse(
		"flag = true\ncount = 5\nratio = 2.5\nname = \"abc\"\nlist = [\"a\", \"b\"]\nmixed = [\"a\", 1]\n"
		"[table]\nvalue = 9\n[names]\n\"dotted.name\" = [\"x\"]\n");
	CHECK(doc.ok());
	CHECK(doc.GetBool("flag").ok() && doc.GetBool("flag").value);
	CHECK(doc.GetInt("count").value == 5 && doc.GetInt("table.value").value == 9);
	CHECK(doc.GetInt("count", 1, 4).status == ConfigStatus::OutOfRange);
	CHECK(doc.GetInt("count", 5, 5).ok());
	CHECK(doc.GetDouble("ratio").value == 2.5 && doc.GetDouble("count").value == 5.0);
	CHECK(doc.GetString("name").value == "abc");
	// No conversions between types.
	CHECK(doc.GetString("count").status == ConfigStatus::WrongType);
	CHECK(doc.GetInt("name").status == ConfigStatus::WrongType);
	CHECK(doc.GetBool("count").status == ConfigStatus::WrongType);
	CHECK(doc.GetInt("ratio").status == ConfigStatus::WrongType);
	CHECK(doc.GetString("nope").status == ConfigStatus::Missing && doc.GetString("nope").valueOr("dflt") == "dflt");
	CHECK((doc.GetStringList("list").value == Ids({"a", "b"})));
	CHECK(doc.GetStringList("mixed").status == ConfigStatus::WrongType);
	CHECK((doc.GetStringList("names", "dotted.name").value == Ids({"x"})));
	CHECK((doc.Keys("table").value == Ids({"value"})));
	const auto bad = core::ConfigDocument::Parse("a = = 1");
	CHECK(!bad.ok() && !bad.error().empty());
	CHECK(core::ConfigDocument::ReadFile(fs::path(HOST_FIXTURE_WORK_DIR) / L"absent.toml").fileMissing());

	// A plugin's own config file (written through its EnsureConfig) is read typed by the host.
	Session s("cf02");
	s.Put(HOST_FIXTURE_DLL_good, L"good.dll");
	s.Attach();
	const auto config = s.session->CoreRef().PluginConfig(s.Context("fx.good"));
	CHECK(config.has_value() && config->ok());
	CHECK(config->GetString("fixture.name").value == "default");
	CHECK(config->GetInt("fixture.limit", 1, 10).value == 7);
	CHECK(config->GetInt("fixture.limit", 10, 20).status == ConfigStatus::OutOfRange);
	CHECK(config->GetBool("fixture.limit").status == ConfigStatus::WrongType);
	CHECK(!s.session->CoreRef().PluginConfig(nullptr).has_value());
}

void Cf03LoaderSettings() {
	const std::string toml =
		"[core]\nlog_level = \"debug\"\nenable_hooks = \"yes\"\n[plugins]\nload_order = [\"fx.good\", \"*\"]\n"
		"default_fault_policy = \"report\"\n[plugins.fault_policy]\n\"fx.a\" = \"disable\"\n\"fx.b\" = \"bogus\"\n"
		"[plugins.requires]\n\"fx.a\" = [\"fx.good\"]\n[paths]\ndata_dir = \"assets\"\n";
	Session s("cf03", toml);
	s.Put(HOST_FIXTURE_DLL_good, L"good.dll");
	const std::string before = ReadFile(s.root / L"OpenLoader.toml");
	s.Attach();
	const core::HostSettings& settings = s.session->Settings();
	static_assert(std::is_const_v<std::remove_reference_t<decltype(s.session->Settings())>>);
	CHECK(settings.logLevel == core::LoaderLogLevel::Debug);
	CHECK(settings.enableHooks); // the wrong type keeps the default
	CHECK((settings.loadOrder == Ids({"fx.good", "*"})));
	CHECK(settings.defaultFaultPolicy == core::FaultPolicy::Report);
	CHECK(settings.FaultPolicyFor("fx.a") == core::FaultPolicy::Disable);
	CHECK(settings.FaultPolicyFor("fx.b") == core::FaultPolicy::Report); // bad value ignored
	CHECK((settings.dependencies.at("fx.a") == Ids({"fx.good"})));
	CHECK(settings.dataDirectory == s.root / L"assets");
	CHECK_EQ(settings.warnings.size(), size_t {2});
	CHECK(settings.fromFile);
	CHECK(s.host.Logged("OpenLoader.toml: core.enable_hooks"));
	// The snapshot is taken at attach: a later edit changes nothing, and the host writes nothing.
	WriteFile(s.root / L"OpenLoader.toml", "[core]\nlog_level = \"error\"\n");
	CHECK(s.session->Settings().logLevel == core::LoaderLogLevel::Debug);
	s.Stop();
	CHECK_EQ(ReadFile(s.root / L"OpenLoader.toml"), std::string("[core]\nlog_level = \"error\"\n"));
	CHECK(before != ReadFile(s.root / L"OpenLoader.toml"));

	// No file, a missing file and a broken file give defaults.
	const auto none = core::LoadHostSettings({}, s.root);
	CHECK(!none.fromFile && none.warnings.empty() && none.logLevel == core::LoaderLogLevel::Info && none.enableHooks);
	CHECK(none.FaultPolicyFor("any") == core::FaultPolicy::Disable);
	const auto missing = core::LoadHostSettings(s.root / L"absent.toml", s.root);
	CHECK(!missing.fromFile && missing.warnings.empty());
	WriteFile(s.root / L"broken.toml", "[core\n");
	const auto broken = core::LoadHostSettings(s.root / L"broken.toml", s.root);
	CHECK(!broken.fromFile && broken.warnings.size() == 1);
}

// --- Lifecycle (1), Thread (13), Resource (2), SharedEvent (9), PluginCommunication (21) ---

void Svc1Lifecycle() {
	Session s("svc1");
	s.Put(HOST_FIXTURE_DLL_good, L"good.dll");
	s.Attach();
	CHECK(HasRecord("listen:fx.good:0"));
	uint64_t   frame   = 0;
	const auto uiFrame = [&] { s.hub.uiFrame(++frame); };
	const auto generationOf = [](const std::string& record) { return std::stoull(record.substr(record.rfind(':') + 1)); };
	// Kind 1 = GameJoined, 2 = GameLeft: both wait for the UI frame after the host's create or destroy.
	s.hub.gameCreate(7);
	CHECK(RecordsWith("event:fx.good:").empty());
	uiFrame();
	CHECK((RecordsWith("event:fx.good:") == std::vector<std::string> {"event:fx.good:1:2"}));
	s.hub.gameDestroy(7);
	CHECK_EQ(RecordsWith("event:fx.good:").size(), size_t {1});
	uiFrame();
	uiFrame();
	CHECK((RecordsWith("event:fx.good:") == std::vector<std::string> {"event:fx.good:1:2", "event:fx.good:2:2"}));
	// A new session generation per game.
	s.hub.gameCreate(8);
	uiFrame();
	const auto events = RecordsWith("event:fx.good:");
	CHECK_EQ(events.size(), size_t {3});
	CHECK(events.size() == 3 && events[2].rfind("event:fx.good:1:", 0) == 0 && generationOf(events[2]) > 2);
	s.hub.shutdown();
	uiFrame();
	s.hub.gameCreate(9);
	uiFrame();
	s.hub.gameDestroy(9);
	uiFrame();
	CHECK_EQ(RecordsWith("event:fx.good:").size(), size_t {3}); // nothing after onShutdown
}

void Svc13Thread() {
	Session s("svc13");
	s.Put(HOST_FIXTURE_DLL_good, L"good.dll");
	s.Attach();
	CHECK_EQ(s.Queue("fx.good", false), 0u);
	CHECK(RecordsWith("task:").empty()); // never inline
	s.queues.drain(internal::ThreadRole::Ui);
	CHECK(HasRecord("task:fx.good:queued"));
	// Game work is bound to the session it was queued in.
	openloader::test::ClearRecords();
	s.hub.gameCreate(1);
	CHECK_EQ(s.Queue("fx.good", true), 0u);
	s.hub.gameCreate(2);
	s.queues.drain(internal::ThreadRole::Game);
	CHECK(RecordsWith("task:").empty());
	CHECK_EQ(s.Queue("fx.good", true), 0u);
	s.queues.drain(internal::ThreadRole::Game);
	CHECK_EQ(RecordsWith("task:").size(), size_t {1});
	// Unload cancels queued work: it never runs.
	openloader::test::ClearRecords();
	CHECK_EQ(s.Queue("fx.good", false), 0u);
	s.plugins->unloadAll();
	s.queues.drain(internal::ThreadRole::Ui);
	CHECK(RecordsWith("task:").empty());
	CHECK(!s.queues.cancelled.empty());
}

const std::array<uint32_t, 0x500>& MpqCryptTable() noexcept {
	static const std::array<uint32_t, 0x500> table = [] {
		std::array<uint32_t, 0x500> t {};
		uint32_t                     seed = 0x00100001;
		for (uint32_t low = 0; low < 0x100; ++low) {
			for (uint32_t high = 0; high < 5; ++high) {
				seed                  = (seed * 125 + 3) % 0x2AAAAB;
				const uint32_t upper  = (seed & 0xFFFF) << 16;
				seed                  = (seed * 125 + 3) % 0x2AAAAB;
				t[high * 0x100 + low] = upper | (seed & 0xFFFF);
			}
		}
		return t;
	}();
	return table;
}

uint32_t MpqHashName(std::string_view name, uint32_t kind) noexcept {
	const auto& t = MpqCryptTable();
	uint32_t    a = 0x7FED7FED, b = 0xEEEEEEEE;
	for (const char raw : name) {
		uint32_t c = static_cast<uint8_t>(raw);
		if (c >= 'a' && c <= 'z') {
			c -= 'a' - 'A';
		}
		a = t[(kind << 8) + c] ^ (a + b);
		b = c + a + b + (b << 5) + 3;
	}
	return a;
}

void MpqEncryptWords(uint32_t* words, size_t count, uint32_t key) noexcept {
	const auto& t    = MpqCryptTable();
	uint32_t    seed = 0xEEEEEEEE;
	for (size_t i = 0; i < count; ++i) {
		seed += t[0x400 + (key & 0xFF)];
		const uint32_t plain = words[i];
		words[i]             = plain ^ (key + seed);
		key                  = ((~key << 21) + 0x11111111) | (key >> 11);
		seed                 = plain + seed + (seed << 5) + 3;
	}
}

void WritePackedMpq(const fs::path& path, const std::vector<std::pair<std::string, std::string>>& files) {
	constexpr uint32_t headerSize     = 32;
	constexpr uint32_t fileExists     = 0x80000000u;
	constexpr uint32_t fileSingleUnit = 0x01000000u;
	uint32_t           hashCount      = 4;
	while (hashCount < files.size() * 2) {
		hashCount <<= 1;
	}
	std::vector<uint32_t> hashes(static_cast<size_t>(hashCount) * 4, 0xFFFFFFFFu);
	std::vector<uint32_t> blocks(files.size() * 4, 0);
	std::vector<uint8_t>  payload;
	for (size_t idx = 0; idx < files.size(); ++idx) {
		const auto& [name, content] = files[idx];
		const uint32_t offset       = headerSize + static_cast<uint32_t>(payload.size());
		payload.insert(payload.end(), content.begin(), content.end());
		blocks[idx * 4 + 0] = offset;
		blocks[idx * 4 + 1] = static_cast<uint32_t>(content.size());
		blocks[idx * 4 + 2] = static_cast<uint32_t>(content.size());
		blocks[idx * 4 + 3] = fileExists | fileSingleUnit;
		uint32_t slot       = MpqHashName(name, 0) % hashCount;
		while (hashes[static_cast<size_t>(slot) * 4 + 3] != 0xFFFFFFFFu) {
			slot = (slot + 1) % hashCount;
		}
		hashes[static_cast<size_t>(slot) * 4 + 0] = MpqHashName(name, 1);
		hashes[static_cast<size_t>(slot) * 4 + 1] = MpqHashName(name, 2);
		hashes[static_cast<size_t>(slot) * 4 + 2] = 0;
		hashes[static_cast<size_t>(slot) * 4 + 3] = static_cast<uint32_t>(idx);
	}
	const uint32_t hashPos     = headerSize + static_cast<uint32_t>(payload.size());
	const uint32_t blockPos    = hashPos + static_cast<uint32_t>(hashes.size() * 4);
	const uint32_t archiveSize = blockPos + static_cast<uint32_t>(blocks.size() * 4);
	MpqEncryptWords(hashes.data(), hashes.size(), MpqHashName("(hash table)", 3));
	MpqEncryptWords(blocks.data(), blocks.size(), MpqHashName("(block table)", 3));

	uint8_t header[headerSize] {};
	const auto put32 = [&](size_t off, uint32_t v) { std::memcpy(header + off, &v, 4); };
	const auto put16 = [&](size_t off, uint16_t v) { std::memcpy(header + off, &v, 2); };
	put32(0, 0x1A51504Du);
	put32(4, headerSize);
	put32(8, archiveSize);
	put16(12, 0);
	put16(14, 3);
	put32(16, hashPos);
	put32(20, blockPos);
	put32(24, hashCount);
	put32(28, static_cast<uint32_t>(files.size()));

	fs::create_directories(path.parent_path());
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	out.write(reinterpret_cast<const char*>(header), headerSize);
	if (!payload.empty()) {
		out.write(reinterpret_cast<const char*>(payload.data()), static_cast<std::streamsize>(payload.size()));
	}
	out.write(reinterpret_cast<const char*>(hashes.data()), static_cast<std::streamsize>(hashes.size() * 4));
	out.write(reinterpret_cast<const char*>(blocks.data()), static_cast<std::streamsize>(blocks.size() * 4));
	CHECK(static_cast<bool>(out));
}

void Svc2Resource() {
	using Status = runtime::ResourceServiceProvider::ReadStatus;
	std::vector<uint8_t> bytes;
	const auto           text = [&] { return std::string(bytes.begin(), bytes.end()); };
	{
		Session s("svc2");
		s.Put(HOST_FIXTURE_DLL_good, L"good.dll");
		s.Attach();
		CHECK(HasRecord("resource:fx.good:0"));
		auto& resource = runtime::ActiveRuntimeServices()->resource;
		CHECK(resource.ReadVirtual("data/global/d2rloader/fx.good/hello.txt", bytes) == Status::Ok);
		CHECK_EQ(text(), std::string("fx.good bytes"));
		s.plugins->unloadAll(); // a plugin's resources go with it
		CHECK(resource.ReadVirtual("data/global/d2rloader/fx.good/hello.txt", bytes) == Status::NotFound);
	}
	{
		// Folder-style companion archive with namespace isolation and unload cleanup.
		Session s("svc2_companion_folder");
		s.Put(HOST_FIXTURE_DLL_good, L"good.dll");
		const fs::path companion = s.pluginDir / L"d2rl-fx.good.mpq";
		WriteFile(companion / L"data" / L"global" / L"d2rloader" / L"fx.good" / L"companion.txt", "folder-companion");
		WriteFile(companion / L"data" / L"global" / L"ui" / L"layouts" / L"fx.good" / L"panel.json", "{\"ok\":true}");
		WriteFile(companion / L"data" / L"global" / L"d2rloader" / L"fx.other" / L"foreign.txt", "wrong-namespace");
		WriteFile(companion / L"modinfo.json", "{\"name\":\"ignored\"}");
		s.Attach();
		CHECK((s.LoadedIds() == Ids({"fx.good"})));
		CHECK(s.host.Logged("Mounted companion folder 'd2rl-fx.good.mpq' for plugin 'fx.good': 2 loaded, 2 skipped."));
		auto& resource = runtime::ActiveRuntimeServices()->resource;
		CHECK(resource.ReadVirtual("data/global/d2rloader/fx.good/companion.txt", bytes) == Status::Ok && text() == "folder-companion");
		CHECK(resource.ReadVirtual("data/global/ui/layouts/fx.good/panel.json", bytes) == Status::Ok && text() == "{\"ok\":true}");
		CHECK(resource.ReadVirtual("data/global/d2rloader/fx.good/hello.txt", bytes) == Status::Ok && text() == "fx.good bytes");
		CHECK(resource.ReadVirtual("data/global/d2rloader/fx.other/foreign.txt", bytes) == Status::NotFound);
		s.plugins->unloadAll();
		CHECK(resource.ReadVirtual("data/global/d2rloader/fx.good/companion.txt", bytes) == Status::NotFound);
		CHECK(resource.ReadVirtual("data/global/ui/layouts/fx.good/panel.json", bytes) == Status::NotFound);
	}
	{
		// Packed companion MPQ archive with (listfile), backslash paths, metadata skipping, and namespace isolation.
		Session s("svc2_companion_packed");
		s.Put(HOST_FIXTURE_DLL_good, L"good.dll");
		const std::string listfile =
			"(listfile)\r\n"
			"(attributes)\n"
			"  data\\global\\d2rloader\\fx.good\\packed.txt ; data/global/d2rloader/fx.other/foreign.txt\r\n"
			"modinfo.json\n";
		WritePackedMpq(s.pluginDir / L"d2rl-fx.good.mpq", {
			{"(listfile)", listfile},
			{"data\\global\\d2rloader\\fx.good\\packed.txt", "packed-companion"},
			{"data/global/d2rloader/fx.other/foreign.txt", "wrong-namespace"},
			{"modinfo.json", "{}"},
		});
		s.Attach();
		CHECK((s.LoadedIds() == Ids({"fx.good"})));
		CHECK(s.host.Logged("Mounted companion archive 'd2rl-fx.good.mpq' for plugin 'fx.good': 1 loaded, 2 skipped."));
		auto& resource = runtime::ActiveRuntimeServices()->resource;
		CHECK(resource.ReadVirtual("data/global/d2rloader/fx.good/packed.txt", bytes) == Status::Ok && text() == "packed-companion");
		CHECK(resource.ReadVirtual("data/global/d2rloader/fx.other/foreign.txt", bytes) == Status::NotFound);
		s.plugins->unloadAll();
		CHECK(resource.ReadVirtual("data/global/d2rloader/fx.good/packed.txt", bytes) == Status::NotFound);
	}
	{
		// Active-mod host VFS overrides companion resources; OL_ERR_NOT_FOUND falls back to companion and plugin resources.
		Session s("svc2_active_mod_precedence");
		s.Put(HOST_FIXTURE_DLL_good, L"good.dll");
		const fs::path companion = s.pluginDir / L"d2rl-fx.good.mpq";
		WriteFile(companion / L"data" / L"global" / L"d2rloader" / L"fx.good" / L"override.txt", "from-companion");
		WriteFile(companion / L"data" / L"global" / L"d2rloader" / L"fx.good" / L"fallback.txt", "from-companion-fallback");
		s.host.vfsSupplied = true;
		s.host.vfs         = [](const std::string& path, void* buffer, size_t capacity, size_t* out) -> int32_t {
            if (path != "data/global/d2rloader/fx.good/override.txt") {
                return OL_ERR_NOT_FOUND;
            }
            static const std::string content = "from-active-mod";
            *out                             = content.size();
            if (capacity < content.size()) {
                return OL_ERR_BUFFER_TOO_SMALL;
            }
            std::memcpy(buffer, content.data(), content.size());
            return OL_OK;
		};
		s.Attach();
		auto& resource = runtime::ActiveRuntimeServices()->resource;
		CHECK(resource.ReadVirtual("data/global/d2rloader/fx.good/override.txt", bytes) == Status::Ok && text() == "from-active-mod");
		CHECK(resource.ReadVirtual("data/global/d2rloader/fx.good/fallback.txt", bytes) == Status::Ok
		      && text() == "from-companion-fallback");
		CHECK(resource.ReadVirtual("data/global/d2rloader/fx.good/hello.txt", bytes) == Status::Ok && text() == "fx.good bytes");
	}
}

void Svc9And21Tables() {
	Session s("svc9_21");
	s.Put(HOST_FIXTURE_DLL_good, L"good.dll");
	s.Start();
	auto* source    = s.registry.findAs<internal::compat::ServiceTableSource>();
	auto* registrar = s.registry.findAs<internal::compat::ServiceTableRegistrar>();
	CHECK(source != nullptr && registrar != nullptr);
	static const int diagnostics = 10, mutation = 19, chat = 22, other = 0;
	CHECK(registrar->registerTable(10, 1, &diagnostics));
	CHECK(registrar->registerTable(19, 1, &mutation));
	CHECK(!registrar->registerTable(10, 1, &other));  // already registered
	CHECK(!registrar->registerTable(10, 1, nullptr)); // no table
	CHECK(!registrar->registerTable(0, 1, &other));   // not a ServiceId
	CHECK(!registrar->registerTable(25, 1, &other));  // beyond ABI 5 (1..24)
	CHECK(!registrar->registerTable(21, 1, &other));  // answered by the host's own provider
	CHECK(registrar->registerTable(22, 1, &chat));    // ABI 5 id outside the host catalog
	CHECK(!registrar->registerTable(22, 1, &other));  // once
	s.Load();
	// The ids 1, 2, 9, 10, 13, 19 and 21 each answer with a table.
	for (const char* id : {"1", "2", "9", "10", "13", "19", "21"}) {
		CHECK(HasRecord(std::string("query:fx.good:") + id + ":0:1"));
	}
	const D2RL::PluginContext* ctx   = s.Context("fx.good");
	const void*                table = nullptr;
	CHECK(source->query(ctx, 9, 1, &table) == internal::compat::QueryResult::Success && table != nullptr);
	CHECK(source->query(ctx, 21, 1, &table) == internal::compat::QueryResult::Success && table != nullptr);
	CHECK(source->query(ctx, 21, 2, &table) == internal::compat::QueryResult::UnsupportedVersion && table == nullptr);
	CHECK(source->query(ctx, 10, 1, &table) == internal::compat::QueryResult::Success && table == &diagnostics);
	CHECK(source->query(nullptr, 9, 1, &table) == internal::compat::QueryResult::InvalidArgument);
	CHECK(source->query(ctx, 3, 1, &table) == internal::compat::QueryResult::Unavailable);
	CHECK(source->query(ctx, 22, 1, &table) == internal::compat::QueryResult::Success && table == &chat);
	CHECK(source->query(ctx, 22, 2, &table) == internal::compat::QueryResult::UnsupportedVersion && table == nullptr);
	CHECK(source->query(ctx, 23, 1, &table) == internal::compat::QueryResult::Unavailable && table == nullptr);
	CHECK(source->query(ctx, 25, 1, &table) == internal::compat::QueryResult::Unavailable && table == nullptr);
	registrar->unregisterTable(10);
	CHECK(source->query(ctx, 10, 1, &table) == internal::compat::QueryResult::Unavailable && table == nullptr);
	registrar->unregisterTable(22);
	CHECK(source->query(ctx, 22, 1, &table) == internal::compat::QueryResult::Unavailable && table == nullptr);
}

void SeamUnsupportedIds() {
	Session s("unsupported");
	s.Put(HOST_FIXTURE_DLL_good, L"good.dll");
	s.Put(HOST_FIXTURE_DLL_abi5, L"abi5.dll");
	s.Attach();
	const auto count = [&](const std::string& text) {
		return std::count_if(s.host.lines.begin(), s.host.lines.end(), [&](const std::string& l) { return l.find(text) != std::string::npos; });
	};
	// ABI 4: the other known ids answer Unavailable (4) with one line each; undefined ids are UnknownService (2).
	for (const char* id : {"3", "4", "5", "6", "7", "8", "11", "12", "14", "15", "16", "17", "18", "20"}) {
		CHECK(HasRecord(std::string("query:fx.good:") + id + ":4:0"));
		CHECK_EQ(count(std::string("OL-UNSUPPORTED ") + id + " plugin=fx.good"), 1);
	}
	for (const char* id : {"22", "23", "24"}) {
		CHECK(HasRecord(std::string("query:fx.good:") + id + ":2:0"));
		CHECK_EQ(count(std::string("OL-UNSUPPORTED ") + id + " plugin=fx.good"), 0);
		CHECK(HasRecord(std::string("query:fx.abi5:") + id + ":4:0")); // ABI 5 defines them: unsupported
		CHECK_EQ(count(std::string("OL-UNSUPPORTED ") + id + " plugin=fx.abi5"), 1);
	}
	// Asking again adds no second line.
	const void* table = nullptr;
	CHECK(s.Context("fx.good")->QueryService(static_cast<D2RL::ServiceId>(3), 1, &table) == D2RL::ServiceQueryResult::Unavailable);
	CHECK_EQ(count("OL-UNSUPPORTED 3 plugin=fx.good"), 1);
}

// A provider with a fixed table, for the enablement gate.
class FakeProvider final : public core::ServiceProvider {
public:
	FakeProvider(D2RL::ServiceId id, uint32_t version, const void* table) noexcept : id_(id), version_(version), table_(table) {}
	[[nodiscard]] D2RL::ServiceId Id() const noexcept override { return id_; }
	[[nodiscard]] uint32_t Version() const noexcept override { return version_; }
	[[nodiscard]] const void* Table() const noexcept override { return table_; }

private:
	D2RL::ServiceId id_;
	uint32_t        version_;
	const void*     table_;
};

void SvcEnablementGate() {
	static const int inputTable = 7, otherTable = 0;
	FakeProvider     input(D2RL::ServiceId::Input, 1, &inputTable);
	FakeProvider     second(D2RL::ServiceId::Input, 1, &otherTable);
	FakeProvider     wrongVersion(D2RL::ServiceId::Input, 2, &otherTable);
	FakeProvider     outside(static_cast<D2RL::ServiceId>(22), 1, &otherTable);
	Session          s("svc_gate");
	s.Put(HOST_FIXTURE_DLL_good, L"good.dll");
	s.Start();
	core::ServiceTables& tables = s.session->Tables();
	const auto count = [&](const std::string& text) {
		return std::count_if(s.host.lines.begin(), s.host.lines.end(), [&](const std::string& l) { return l.find(text) != std::string::npos; });
	};
	CHECK(!tables.IsEnabled(7));
	CHECK(!tables.Enable(wrongVersion)); // the catalog says version 1
	CHECK(!tables.Enable(outside));      // outside the catalog
	CHECK(tables.Enable(input));
	CHECK(tables.Enable(input));         // idempotent for the same provider
	CHECK(!tables.Enable(second));       // another provider already serves the id
	CHECK(tables.IsEnabled(7));
	s.Load();
	CHECK(HasRecord("query:fx.good:7:0:1"));
	CHECK_EQ(count("OL-UNSUPPORTED 7 plugin=fx.good"), 0);
	auto*                      source = s.registry.findAs<internal::compat::ServiceTableSource>();
	const D2RL::PluginContext* ctx    = s.Context("fx.good");
	const void*                table  = nullptr;
	CHECK(source->query(ctx, 7, 1, &table) == internal::compat::QueryResult::Success && table == &inputTable);
	// The localization provider is registered but not enabled, so it still answers Unavailable.
	CHECK(s.session->CoreRef().Services().Find(D2RL::ServiceId::Localization) != nullptr);
	CHECK(!tables.IsEnabled(14));
	CHECK(HasRecord("query:fx.good:14:4:0"));
	CHECK_EQ(count("OL-UNSUPPORTED 14 plugin=fx.good"), 1);
	// The core's own ids stay enabled, and Disable leaves them alone.
	tables.Disable(D2RL::ServiceId::SharedEvent);
	CHECK(tables.IsEnabled(9));
	CHECK(source->query(ctx, 9, 1, &table) == internal::compat::QueryResult::Success && table != nullptr);
	// After Disable the id answers Unavailable with one line.
	tables.Disable(D2RL::ServiceId::Input);
	CHECK(!tables.IsEnabled(7));
	CHECK(ctx->QueryService(D2RL::ServiceId::Input, 1, &table) == D2RL::ServiceQueryResult::Unavailable);
	CHECK(table == nullptr);
	CHECK_EQ(count("OL-UNSUPPORTED 7 plugin=fx.good"), 1);
	CHECK(tables.Enable(second)); // the slot is free again
	tables.Disable(D2RL::ServiceId::Input);
}

// A family that enables one provider and gives it back when it is destroyed.
class FakeFamily final : public core::ServiceFamily {
public:
	struct Outcome {
		bool destroyed = false, slotRestored = false, disabled = false;
	};
	FakeFamily(core::Core& core, core::ServiceTables& tables, Outcome& outcome)
		: core_(core), tables_(tables), outcome_(outcome), provider_(D2RL::ServiceId::Widget, 1, &table_) {}
	~FakeFamily() override {
		tables_.Disable(D2RL::ServiceId::Widget);
		outcome_.disabled     = !tables_.IsEnabled(12);
		outcome_.slotRestored = core_.Services().Find(D2RL::ServiceId::Widget) != &provider_
		                        && core_.Services().Find(D2RL::ServiceId::Widget)->Table() == nullptr;
		outcome_.destroyed    = true;
	}
	bool Enable() { return tables_.Enable(provider_); }

private:
	core::Core&          core_;
	core::ServiceTables& tables_;
	Outcome&             outcome_;
	int                  table_ = 12;
	FakeProvider         provider_;
};

void SvcFamilyTeardown() {
	FakeFamily::Outcome outcome;
	{
		Session s("svc_family");
		s.Put(HOST_FIXTURE_DLL_good, L"good.dll");
		s.Start();
		auto family = std::make_unique<FakeFamily>(s.session->CoreRef(), s.session->Tables(), outcome);
		CHECK(family->Enable());
		CHECK(s.session->Tables().IsEnabled(12));
		s.session->AddFamily(std::move(family));
		s.Load();
		CHECK(HasRecord("query:fx.good:12:0:1"));
		CHECK(!outcome.destroyed);
		s.Stop();
		CHECK(outcome.destroyed); // the session destroyed the family before the core
	}
	CHECK(outcome.disabled);
	CHECK(outcome.slotRestored);
}

void SeamOwnerResolver() {
	Session s("owners");
	s.Put(HOST_FIXTURE_DLL_good, L"good.dll");
	s.Attach();
	auto* resolver = s.registry.findAs<internal::OwnerResolver>();
	CHECK(resolver != nullptr);
	const D2RL::PluginContext* ctx = s.Context("fx.good");
	internal::OwnerRef         ref;
	CHECK(resolver->find(ctx, ref));
	CHECK(ref.pluginId == "fx.good" && ref.abi == 4 && !ref.nativeHooks && ref.token == s.Token("fx.good") && ref.token != internal::kCoreOwner);
	int unknown = 0;
	CHECK(!resolver->find(&unknown, ref));
	uintptr_t use = 0;
	CHECK(!resolver->acquireUse(&unknown, ref, use));
	CHECK(resolver->acquireUse(ctx, ref, use) && use != 0);
	// The owner cannot finish unloading while a use is held.
	std::atomic<bool> unloaded {false};
	std::thread       unloader([&] {
        s.plugins->unloadAll();
        unloaded = true;
	});
	std::this_thread::sleep_for(std::chrono::milliseconds(150));
	CHECK(!unloaded.load());
	resolver->releaseUse(use);
	unloader.join();
	CHECK(unloaded.load());
	CHECK(!resolver->find(ctx, ref));
	// decompose withdraws the host interfaces.
	s.Stop();
	CHECK(s.registry.findAs<internal::PluginHost>() == nullptr);
	CHECK(s.registry.findAs<internal::OwnerResolver>() == nullptr);
	CHECK(s.registry.findAs<internal::compat::ServiceTableSource>() == nullptr);
	CHECK(s.registry.findAs<internal::compat::ServiceTableRegistrar>() == nullptr);
}

void SeamUnloadOrder() {
	Session s("unload_order");
	s.Put(HOST_FIXTURE_DLL_c, L"c.dll");
	s.Put(HOST_FIXTURE_DLL_good, L"good.dll");
	s.Attach();
	// The compat binding exists before the plugin's load export runs.
	CHECK(Index("bind:fx.c:4") >= 0 && Index("bind:fx.c:4") < Index("load:fx.c:4"));
	CHECK(Index("bind:fx.good:4") < Index("load:fx.good:4") && Index("load:fx.c:4") < Index("load:fx.good:4"));
	const auto goodToken = std::to_string(s.Token("fx.good")), cToken = std::to_string(s.Token("fx.c"));
	openloader::test::ClearRecords();
	s.plugins->unloadAll();
	// Reverse load order; per plugin: cancel tasks, remove hooks, unload export, unbind.
	const std::vector<std::string> expected {"cancel:" + goodToken, "removehooks:" + goodToken, "unload:fx.good", "unbind:fx.good",
	                                         "cancel:" + cToken,    "removehooks:" + cToken,    "unload:fx.c",    "unbind:fx.c"};
	CHECK(Records() == expected);
	CHECK_EQ(s.plugins->loadedCount(), size_t {0});
	s.plugins->unloadAll(); // idempotent
	CHECK(Records() == expected);
}

void SeamAbiProbe() {
	{
		Session s("abi");
		s.Put(HOST_FIXTURE_DLL_abi2, L"abi2.dll");
		s.Put(HOST_FIXTURE_DLL_abi3, L"abi3.dll");
		s.Put(HOST_FIXTURE_DLL_abi5, L"abi5.dll");
		s.Put(HOST_FIXTURE_DLL_abi6, L"abi6.dll");
		s.Put(HOST_FIXTURE_DLL_good, L"good.dll");
		s.Attach();
		CHECK((s.LoadedIds() == Ids({"fx.abi2", "fx.abi3", "fx.abi5", "fx.good"})));
		// ABI 2 and 3 plugins are served on the ABI 4 surface; ABI 5 binds as 5.
		CHECK(HasRecord("bind:fx.abi2:4") && HasRecord("bind:fx.abi3:4") && HasRecord("bind:fx.abi5:5") && HasRecord("bind:fx.good:4"));
		// ABI 6 is refused cleanly: not mapped, not bound, the attach goes on.
		const auto* event = s.session->Report().FindByFile(core::LoadEventKind::Rejected, L"abi6.dll");
		CHECK(event != nullptr && event->title == "Plugin needs a newer OpenLoader version");
		CHECK(event->detail == "Plugin ABI 6; this OpenLoader supports up to ABI 5");
		CHECK(GetModuleHandleW((s.pluginDir / L"abi6.dll").c_str()) == nullptr);
		CHECK(!HasRecord("bind:fx.abi6:6"));
	}
	// Without a compat adapter that supports the ABI the plugin is not loaded.
	Session none("abi_unsupported");
	none.adapter.abis = {4};
	none.Put(HOST_FIXTURE_DLL_abi5, L"abi5.dll");
	none.Put(HOST_FIXTURE_DLL_good, L"good.dll");
	none.Attach();
	CHECK((none.LoadedIds() == Ids({"fx.good"})));
}

} // namespace

int main(int argc, char** argv) {
	openloader::test::DisableErrorDialogs();
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	if (argc != 2) {
		std::fprintf(stderr, "usage: ol_host_contract_tests <scenario>\n");
		return 2;
	}
	const std::map<std::string, std::function<void()>> scenarios {
		{"lh07_order_cycle", Lh07OrderCycle},       {"lh07_order_rules", Lh07OrderRules},     {"lh12_fault_policy", Lh12FaultPolicy},
		{"lh12_load_fault", Lh12LoadFault},         {"lh14_workers", Lh14Workers},            {"lh14_worker_stuck", Lh14WorkerStuck},
		{"lh14_worker_fault", Lh14WorkerFault},
		{"lh16_vfs", Lh16Vfs},                      {"cf02_typed_config", Cf02TypedConfig},   {"cf03_loader_settings", Cf03LoaderSettings},
		{"svc1_lifecycle", Svc1Lifecycle},          {"svc13_thread", Svc13Thread},            {"svc2_resource", Svc2Resource},
		{"svc9_21_tables", Svc9And21Tables},        {"seam_unsupported_ids", SeamUnsupportedIds},
		{"svc_enablement_gate", SvcEnablementGate}, {"svc_family_teardown", SvcFamilyTeardown},
		{"seam_owner_resolver", SeamOwnerResolver}, {"seam_unload_order", SeamUnloadOrder},   {"seam_abi_probe", SeamAbiProbe},
		{"scopes_from_launch", ScopesFromLaunch},
		{"launch_mod_flag", LaunchModFlag},
	};
	const auto scenario = scenarios.find(argv[1]);
	if (scenario == scenarios.end()) {
		std::fprintf(stderr, "unknown scenario '%s'\n", argv[1]);
		return 2;
	}
	try {
		scenario->second();
	} catch (const std::exception& error) {
		std::fprintf(stderr, "uncaught exception: %s\n", error.what());
		return 1;
	}
	std::printf("scenario %s passed\n", argv[1]);
	return 0;
}
