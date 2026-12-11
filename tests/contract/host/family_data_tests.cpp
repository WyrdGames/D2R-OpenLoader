// Data family contract tests: the real host against fake seam interfaces. One scenario per run.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <compose.h>

#include <openloader/core/host_session.h>
#include <openloader/gamedata/gamedata.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <thread>

#include "seam_fakes.h"
#include "test_support.h"

namespace fs = std::filesystem;
using namespace openloader;
using openloader::test::FindRecord;
using openloader::test::HasRecord;

namespace {

constexpr const char* RotwPath = "data/global/excel/d2rloader/fx.tables/items.txt";
constexpr const char* BasePath = "data/global/excel/base/d2rloader/fx.tables/items.txt";

// One attach session with the table fixture; "archive" is a packed mod seen only through the host VFS.
struct Session {
	fs::path                           root;
	std::string                        pluginDirText, configText, keyText = "fakegame", manifestText = "manifest";
	std::map<std::string, std::string> archive;
	fake::Registry                     registry;
	fake::HostServices                 host;
	fake::ThreadQueues                 queues;
	fake::LifecycleHub                 hub;
	fake::HookService                  hooks;
	fake::CompatAdapter                adapter;
	internal::AttachSnapshot           snapshot;
	compose::ComposeContext            context {registry, snapshot};
	internal::PluginHost*              plugins = nullptr;
	bool                               started = false;

	Session(const std::string& name, bool withVfs) {
		root = fs::path(FAMILY_DATA_WORK_DIR) / name;
		std::error_code error;
		fs::remove_all(root, error);
		fs::create_directories(root / L"plugins");
		std::ofstream(root / L"OpenLoader.toml");
		openloader::test::CopyFile(FAMILY_DATA_FIXTURE_DLL, root / L"plugins" / L"tables.dll");
		pluginDirText             = core::Narrow((root / L"plugins").wstring());
		configText                = core::Narrow((root / L"OpenLoader.toml").wstring());
		snapshot.interfaceVersion = 1;
		snapshot.imageKey         = keyText;
		snapshot.manifestPath     = manifestText;
		snapshot.configPath       = configText;
		snapshot.pluginDir        = pluginDirText;
		host.vfsSupplied          = withVfs;
		host.vfs = [this](const std::string& path, void* buffer, size_t capacity, size_t* out) -> int32_t {
			const auto file = archive.find(path);
			if (file == archive.end()) {
				return OL_ERR_NOT_FOUND;
			}
			*out = file->second.size();
			if (capacity < file->second.size()) {
				return OL_ERR_BUFFER_TOO_SMALL;
			}
			std::memcpy(buffer, file->second.data(), file->second.size());
			return OL_OK;
		};
	}
	~Session() { Stop(); }

	void WriteLoose(const char* path, const std::string& text) const {
		const fs::path target = root / path;
		fs::create_directories(target.parent_path());
		std::ofstream(target, std::ios::binary) << text;
	}

	void Attach() {
		CHECK(registry.publishAs<internal::HostServices>(host));
		CHECK(registry.publishAs<internal::ThreadQueues>(queues));
		CHECK(registry.publishAs<internal::LifecycleHub>(hub));
		CHECK(registry.publishAs<internal::HookService>(hooks));
		CHECK(registry.publishAs<internal::compat::CompatAdapter>(adapter));
		CHECK_EQ(compose::composeHost(context), static_cast<int32_t>(OL_OK));
		started        = true;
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

	[[nodiscard]] gamedata::GameData Game() const {
		auto* session  = static_cast<core::HostSession*>(plugins);
		auto* services = gamedata::GameDataServices::For(session->CoreRef());
		CHECK(services != nullptr);
		return services->Game();
	}
};

size_t RecordCount(const std::string& line) {
	const auto records = openloader::test::Records();
	return static_cast<size_t>(std::count(records.begin(), records.end(), line));
}

void Unbacked() {
	Session s("unbacked", false);
	s.WriteLoose(RotwPath, "code\tlevel\tcost\nabc\t1\t2\n");
	s.Attach();
	CHECK(HasRecord("query:3:4"));
	CHECK(s.host.Logged("Custom tables are unavailable: the host supplies no virtual file system."));
	CHECK(s.Game().runtime != nullptr);
	CHECK(s.Game().customTables == nullptr);
	s.hub.gameCreate(1);
	CHECK(HasRecord("joined"));
	CHECK_EQ(FindRecord("tables-loaded:"), -1);
}

void PackedTables() {
	Session s("packed", true);
	s.archive[RotwPath] = "code\tlevel\tcost\r\nabc\t3\t70000\r\nxy\t\t5\r\n";
	s.archive[BasePath] = "cost\tcode\tnote\tlevel\n9\tbas\tignored\t8\n";
	s.Attach();
	CHECK(HasRecord("query:3:0"));
	CHECK(HasRecord("register:0"));
	CHECK_EQ(FindRecord("tables-loaded:"), -1);
	s.hub.gameCreate(1);
	CHECK(HasRecord("info:2:0:4:2"));
	CHECK(HasRecord("copy:2:0"));
	CHECK(HasRecord("row:2:abc:3:70000"));
	CHECK(HasRecord("row:2:xy:0:5"));
	CHECK(HasRecord("info:1:0:4:1"));
	CHECK(HasRecord("row:1:bas:8:9"));
	// Plugins hear of the loaded tables before they hear of the game.
	CHECK(FindRecord("tables-loaded:1") >= 0);
	CHECK(FindRecord("tables-loaded:1") < FindRecord("joined"));
	s.hub.gameDestroy(1);
	s.hub.gameCreate(2);
	CHECK_EQ(RecordCount("joined"), size_t {2});
	CHECK_EQ(RecordCount("tables-loaded:1"), size_t {1});
	CHECK_EQ(FindRecord("tables-loaded:2"), -1);
	s.Stop();
	CHECK(s.hub.sinks.empty());
}

// The host's "not found" is final: a loose file in the data directory is not a substitute.
void MissingTxt() {
	Session s("missing", true);
	s.WriteLoose(RotwPath, "code\tlevel\tcost\nabc\t1\t2\n");
	s.Attach();
	s.hub.gameCreate(1);
	CHECK(HasRecord("info:2:0:5:0"));
	CHECK(HasRecord("copy:2:3"));
	CHECK(s.host.Logged("the matching source TXT is unavailable"));
}

void Runtime() {
	Session s("runtime", false);
	s.Attach();
	gamedata::GameRuntime* runtime = s.Game().runtime;
	CHECK(runtime != nullptr);
	CHECK(!runtime->OnGameThread() && !runtime->OnUiThread());
	s.queues.enterCallback(internal::ThreadRole::Game);
	CHECK(runtime->OnGameThread() && !runtime->OnUiThread());
	std::thread([&] {
		s.queues.enterCallback(internal::ThreadRole::Ui);
		CHECK(runtime->OnUiThread() && !runtime->OnGameThread());
	}).join();
	CHECK(!runtime->OnUiThread());
	CHECK(runtime->ScheduledGame() == nullptr);
	CHECK_EQ(runtime->SessionToken(), uint64_t {0});
	s.hub.gameCreate(7);
	const uint64_t first = runtime->SessionToken();
	CHECK(first != 0);
	s.hub.gameDestroy(7);
	CHECK_EQ(runtime->SessionToken(), uint64_t {0});
	s.hub.gameCreate(7); // the host may reuse its session id; the token must not repeat
	CHECK(runtime->SessionToken() != 0 && runtime->SessionToken() != first);
}

}

int main(int argc, char** argv) {
	openloader::test::DisableErrorDialogs();
	const std::map<std::string, void (*)()> scenarios {
		{"unbacked", Unbacked}, {"packed_tables", PackedTables}, {"missing_txt", MissingTxt}, {"game_runtime", Runtime}};
	const auto scenario = argc > 1 ? scenarios.find(argv[1]) : scenarios.end();
	if (scenario == scenarios.end()) {
		std::fprintf(stderr, "usage: ol_family_data_contract_tests <scenario>\n");
		return 2;
	}
	scenario->second();
	std::printf("scenario %s passed\n", argv[1]);
	return 0;
}
