#include <openloader/core/console.h>
#include <openloader/core/core.h>
#include <openloader/core/discovery.h>
#include <openloader/core/host_session.h>
#include <openloader/core/load_order.h>
#include <openloader/core/manifest.h>
#include <openloader/core/mod_info.h>
#include <openloader/core/multiplayer_ui.h>
#include <openloader/core/multiplayer_ui_layout.h>
#include <openloader/core/owners.h>
#include <openloader/core/plugin_id.h>
#include <openloader/core/plugin_order.h>
#include <openloader/core/services.h>
#include <openloader/core/session_policy.h>
#include <openloader/core/settings_ui.h>
#include <openloader/core/settings_ui_layout.h>
#include <openloader/core/startup_settings.h>
#include <openloader_internal/mod_name.h>
#include <openloader/api/ol_dispatch.h>

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include "test_support.h"

using namespace openloader::core;
using D2RL::LoadScope;
using D2RL::PluginFlags;
using D2RL::ServiceId;
using D2RL::ServiceQueryResult;

namespace {

void TestPluginIds() {
	CHECK(IsValidPluginId("a"));
	CHECK(IsValidPluginId("my-plugin.v2_x"));
	CHECK(IsValidPluginId(std::string(127, 'a')));
	CHECK(!IsValidPluginId(std::string(128, 'a')));
	CHECK(!IsValidPluginId(""));
	CHECK(!IsValidPluginId("Upper"));
	CHECK(!IsValidPluginId(".lead"));
	CHECK(!IsValidPluginId("trail-"));
	CHECK(!IsValidPluginId("double..sep"));
	CHECK(!IsValidPluginId("mixed-_sep"));
	CHECK(!IsValidPluginId("space here"));
	CHECK(IsReservedPluginId("d2rloader"));
	CHECK(IsReservedPluginId("d2rloader.core"));
	CHECK(!IsReservedPluginId("d2rloader-x"));
	CHECK(!IsReservedPluginId("d2rloaderx"));
	CHECK(!IsReservedPluginId("my.d2rloader"));
}

void TestLoadOrderValidation() {
	CHECK_EQ(ValidateLoadOrder({}), std::string());
	CHECK_EQ(ValidateLoadOrder({"a", "*", "b"}), std::string());
	CHECK_EQ(ValidateLoadOrder({"*", "*"}), std::string("contains '*' more than once"));
	CHECK_EQ(ValidateLoadOrder({"a", "Bad"}), std::string("contains invalid plugin id 'Bad'"));
	CHECK_EQ(ValidateLoadOrder({"a", "b", "a"}), std::string("contains duplicate plugin id 'a'"));
	CHECK(!HasExplicitPluginIds({}));
	CHECK(!HasExplicitPluginIds({"*"}));
	CHECK(HasExplicitPluginIds({"*", "a"}));
}

void TestLoadOrderToml() {
	auto absent = ParseLoadOrderToml("[d2rloader]\nallow_mod_extensions = true\n");
	CHECK(absent.status == LoadOrderParseStatus::Absent);

	auto table = ParseLoadOrderToml(
		"# settings\n[d2rloader]\nallow_global_extensions = false\n\n[d2rloader.plugins]\n"
		"load_order = [\n  \"first.one\", # comment\n  'second',\n  \"*\",\n  \"last\",\n]\n[other]\nx = { a = [1, 2], b = \"]\" }\n");
	CHECK(table.status == LoadOrderParseStatus::Valid);
	CHECK_EQ(table.entries, (std::vector<std::string> {"first.one", "second", "*", "last"}));

	auto dotted = ParseLoadOrderToml("[d2rloader]\nplugins.load_order = [\"a\", \"b\"]\n");
	CHECK(dotted.status == LoadOrderParseStatus::Valid);
	CHECK_EQ(dotted.entries.size(), size_t {2});

	auto root = ParseLoadOrderToml("d2rloader.plugins.load_order = []\n");
	CHECK(root.status == LoadOrderParseStatus::Valid);
	CHECK(root.entries.empty());

	auto notArray = ParseLoadOrderToml("[d2rloader.plugins]\nload_order = \"a\"\n");
	CHECK(notArray.status == LoadOrderParseStatus::Invalid);
	CHECK_EQ(notArray.error, std::string("d2rloader.plugins.load_order must be an array of plugin id strings"));

	auto numbers = ParseLoadOrderToml("[d2rloader.plugins]\nload_order = [1, 2]\n");
	CHECK(numbers.status == LoadOrderParseStatus::Invalid);

	auto duplicate = ParseLoadOrderToml("[d2rloader.plugins]\nload_order = [\"a\", \"a\"]\n");
	CHECK(duplicate.status == LoadOrderParseStatus::Invalid);
	CHECK_EQ(duplicate.error, std::string("d2rloader.plugins.load_order contains duplicate plugin id 'a'"));

	auto inlineTables = ParseLoadOrderToml("d2rloader = { plugins = { load_order = [\"a\"] } }\n");
	CHECK(inlineTables.status == LoadOrderParseStatus::Valid);
	CHECK_EQ(inlineTables.entries, (std::vector<std::string> {"a"}));

	auto inlineValue = ParseLoadOrderToml("[d2rloader.plugins]\nload_order = { a = \"b\" }\n");
	CHECK(inlineValue.status == LoadOrderParseStatus::Absent);

	auto arrayTable = ParseLoadOrderToml("[[d2rloader.plugins]]\nload_order = 1\n");
	CHECK(arrayTable.status == LoadOrderParseStatus::Absent);

	auto twice = ParseLoadOrderToml("[d2rloader.plugins]\nload_order = []\nload_order = []\n");
	CHECK(twice.status == LoadOrderParseStatus::Invalid);

	auto upper = ParseLoadOrderToml("[\"D2RLoader\".Plugins]\nLOAD_ORDER = 1\n");
	CHECK(upper.status == LoadOrderParseStatus::Invalid);
	CHECK_EQ(upper.error, std::string("d2rloader.plugins.load_order must be an array of plugin id strings"));

	// Case variants are separate TOML keys; the one sorting last wins.
	auto variants = ParseLoadOrderToml("[d2rloader.plugins]\nload_order = [\"a\"]\nLOAD_ORDER = 1\n");
	CHECK(variants.status == LoadOrderParseStatus::Valid);
	CHECK_EQ(variants.entries, (std::vector<std::string> {"a"}));

	auto date = ParseLoadOrderToml("[d2rloader.plugins]\nload_order = 1979-05-27\n");
	CHECK(date.status == LoadOrderParseStatus::Absent);
	auto time = ParseLoadOrderToml("d2rloader.plugins.load_order = 07:32:00\n");
	CHECK(time.status == LoadOrderParseStatus::Absent);

	auto quotes = ParseLoadOrderToml("[d2rloader.plugins]\nload_order = ['''ab'''', \"\"\"\"c\"\"\"\"]\n");
	CHECK(quotes.status == LoadOrderParseStatus::Invalid);
	CHECK_EQ(quotes.error, std::string("d2rloader.plugins.load_order contains invalid plugin id 'ab''"));

	// A syntax error anywhere rejects the file with the toml++ message.
	auto syntax = ParseLoadOrderToml("x = 01\n[d2rloader.plugins]\nload_order = [\"a\"]\n");
	CHECK(syntax.status == LoadOrderParseStatus::Invalid);
	CHECK(syntax.entries.empty());
	CHECK_EQ(syntax.error, std::string("Error while parsing decimal integer: leading zeroes are prohibited\n\t(error occurred at line 1, column 7)"));

	auto reopened = ParseLoadOrderToml("[d2rloader.plugins.x]\n[[d2rloader.plugins.y]]\n[d2rloader.plugins]\nload_order = [\"a\"]\n");
	CHECK(reopened.status == LoadOrderParseStatus::Valid);
}

std::vector<std::string> Ids(const std::vector<OrderCandidate>& candidates, const std::vector<size_t>& order) {
	std::vector<std::string> ids;
	for (const size_t index : order) {
		ids.push_back(candidates[index].id + (candidates[index].scope == LoadScope::Mod ? "@mod" : "@global"));
	}
	return ids;
}

void TestModLoaderToml() {
	const auto absent = ParseModLoaderToml("[d2rloader]\nallow_mod_extensions = true\n");
	CHECK(absent.loadOrder.status == LoadOrderParseStatus::Absent);
	CHECK(!absent.suppressGlobalExtensions && absent.suppressError.empty());

	const auto both = ParseModLoaderToml(
		"[d2rloader.advanced]\nsuppress_global_extensions = true\n[d2rloader.plugins]\nload_order = [\"a\", \"*\", \"z\"]\n");
	CHECK(both.loadOrder.status == LoadOrderParseStatus::Valid);
	CHECK((both.loadOrder.entries == std::vector<std::string> {"a", "*", "z"}));
	CHECK(both.suppressGlobalExtensions && both.suppressError.empty());

	const auto dotted = ParseModLoaderToml("d2rloader.advanced.suppress_global_extensions = true\n");
	CHECK(dotted.suppressGlobalExtensions);
	const auto upper = ParseModLoaderToml("[D2RLoader.Advanced]\nSuppress_Global_Extensions = true\n");
	CHECK(upper.suppressGlobalExtensions);
	const auto off = ParseModLoaderToml("[d2rloader.advanced]\nsuppress_global_extensions = false\n");
	CHECK(!off.suppressGlobalExtensions && off.suppressError.empty());

	const auto notBoolean = ParseModLoaderToml("[d2rloader.advanced]\nsuppress_global_extensions = \"yes\"\n");
	CHECK(!notBoolean.suppressGlobalExtensions);
	CHECK_EQ(notBoolean.suppressError, std::string("d2rloader.advanced.suppress_global_extensions must be true or false"));

	// A key of the other table does not count.
	const auto elsewhere = ParseModLoaderToml("[d2rloader.plugins]\nsuppress_global_extensions = true\n");
	CHECK(!elsewhere.suppressGlobalExtensions);

	// A syntax error reports through loadOrder and suppresses nothing.
	const auto broken = ParseModLoaderToml("[d2rloader.advanced]\nsuppress_global_extensions = true\nx = 01\n");
	CHECK(broken.loadOrder.status == LoadOrderParseStatus::Invalid);
	CHECK(!broken.suppressGlobalExtensions);

	// The load_order-only entry point keeps answering from the same parse.
	CHECK(ParseLoadOrderToml("[d2rloader.plugins]\nload_order = [\"a\"]\n").status == LoadOrderParseStatus::Valid);
}

std::filesystem::path FreshFolder(const wchar_t* name) {
	const std::filesystem::path dir = std::filesystem::temp_directory_path() / name;
	std::error_code             error;
	std::filesystem::remove_all(dir, error);
	std::filesystem::create_directories(dir);
	return dir;
}

void WriteText(const std::filesystem::path& file, const std::string& text) {
	std::filesystem::create_directories(file.parent_path());
	std::ofstream(file, std::ios::binary) << text;
}

void TestLaunchScope() {
	const auto lookup = [](std::initializer_list<std::pair<const char*, const char*>> values) {
		return EnvLookup([values](const char* name) -> std::string {
			for (const auto& [key, value] : values) {
				if (std::string(key) == name) {
					return value;
				}
			}
			return {};
		});
	};

	const auto none = ResolveLaunchScope(lookup({}));
	CHECK(none.gameDirectory.empty() && none.activeMod.empty() && none.warnings.empty());

	const auto open = ResolveLaunchScope(
		lookup({{"OPENLOADER_GAME_DIR", "C:\\Open"}, {"OPENLOADER_ACTIVE_MOD", "examplemod"}}));
	CHECK(open.gameDirectory == std::filesystem::path(L"C:\\Open"));
	CHECK_EQ(open.activeMod, std::string("examplemod"));

	for (const char* bad : {"..", ".", "...", ".. ", "examplemod.", "a/b", "a\\b", "C:x"}) {
		const auto launch = ResolveLaunchScope(lookup({{"OPENLOADER_GAME_DIR", "C:\\Open"}, {"OPENLOADER_ACTIVE_MOD", bad}}));
		CHECK(launch.activeMod.empty());
		CHECK_EQ(launch.warnings.size(), size_t {1});
	}
	CHECK(openloader::internal::IsValidModName("examplemod") && !openloader::internal::IsValidModName(""));

	SetEnvironmentVariableW(L"OPENLOADER_GAME_DIR", L"C:\\FromProcess");
	CHECK(ResolveLaunchScope(ProcessEnvironment()).gameDirectory == std::filesystem::path(L"C:\\FromProcess"));
	SetEnvironmentVariableW(L"OPENLOADER_GAME_DIR", nullptr);
}

void TestStartupSettings() {
	const auto  game = FreshFolder(L"ol-startup-settings");
	const auto  toml = game / L"mods" / L"examplemod" / L"d2rloader" / L"config" / L"d2rloader.toml";
	HostSettings host;
	host.loadOrder    = {"host-first", "*"};
	host.dependencies = {{"plugin.a", {"plugin.b"}}, {"plugin.b", {"plugin.c"}}};

	LaunchScope launch;
	launch.gameDirectory = game;
	launch.activeMod     = "examplemod";
	std::filesystem::create_directories(game / L"mods" / L"examplemod");

	// No file: the host's order stands and global stays on.
	auto result = ReadStartupSettings(launch, host, 0x1000);
	CHECK(result.warnings.empty());
	CHECK(result.loader.gameDirectory == game && result.loader.activeMod == "examplemod" && result.loader.exeBase == 0x1000);
	CHECK((result.loader.loadOrder == host.loadOrder));
	CHECK(result.loader.dependencies == host.dependencies);
	CHECK(!result.loader.modDisablesGlobal);
	CHECK(GetScopeGate(result.loader, LoadScope::Global) == ScopeGate::Enabled);

	// The mod's own order replaces the host's; suppress switches global off.
	WriteText(toml, "[d2rloader.advanced]\nsuppress_global_extensions = true\n[d2rloader.plugins]\nload_order = [\"mod-first\", \"*\"]\n");
	result = ReadStartupSettings(launch, host, 0);
	CHECK(result.warnings.empty());
	CHECK((result.loader.loadOrder == std::vector<std::string> {"mod-first", "*"}));
	CHECK(result.loader.dependencies == host.dependencies);
	CHECK(result.loader.modDisablesGlobal);
	CHECK(GetScopeGate(result.loader, LoadScope::Global) == ScopeGate::DisabledByMod);
	CHECK(GetScopeGate(result.loader, LoadScope::Mod) == ScopeGate::Enabled);

	// An empty array is still the mod's choice.
	WriteText(toml, "[d2rloader.plugins]\nload_order = []\n");
	result = ReadStartupSettings(launch, host, 0);
	CHECK(result.loader.loadOrder.empty() && !result.loader.modDisablesGlobal);
	CHECK(result.loader.dependencies == host.dependencies);

	// Invalid values warn and leave the host's order.
	WriteText(toml, "[d2rloader.advanced]\nsuppress_global_extensions = 1\n[d2rloader.plugins]\nload_order = [\"Bad\"]\n");
	result = ReadStartupSettings(launch, host, 0);
	CHECK_EQ(result.warnings.size(), size_t {2});
	CHECK((result.loader.loadOrder == host.loadOrder) && !result.loader.modDisablesGlobal);
	CHECK(result.loader.dependencies == host.dependencies);

	// No active mod: the file is not read.
	launch.activeMod.clear();
	result = ReadStartupSettings(launch, host, 0);
	CHECK(result.warnings.empty() && (result.loader.loadOrder == host.loadOrder));
	CHECK(result.loader.dependencies == host.dependencies);
	CHECK(GetScopeGate(result.loader, LoadScope::Mod) == ScopeGate::NoActiveMod);

	// Host extension toggles flow into LoaderSettings while preserving mod suppression.
	launch.activeMod = "examplemod";
	WriteText(toml, "[d2rloader.advanced]\nsuppress_global_extensions = true\n");
	host.allowModExtensions    = false;
	host.allowGlobalExtensions = false;
	result                     = ReadStartupSettings(launch, host, 0);
	CHECK(!result.loader.allowModExtensions);
	CHECK(!result.loader.allowGlobalExtensions);
	CHECK(result.loader.modDisablesGlobal);
	CHECK(GetScopeGate(result.loader, LoadScope::Mod) == ScopeGate::DisabledBySettings);
	CHECK(GetScopeGate(result.loader, LoadScope::Global) == ScopeGate::DisabledBySettings);

	host.allowGlobalExtensions = true;
	result                     = ReadStartupSettings(launch, host, 0);
	CHECK(result.loader.allowGlobalExtensions && result.loader.modDisablesGlobal);
	CHECK(GetScopeGate(result.loader, LoadScope::Global) == ScopeGate::DisabledByMod);

	std::error_code error;
	std::filesystem::remove_all(game, error);
}

void TestStartupSettingsGlobalToml() {
	const auto game       = FreshFolder(L"ol-startup-global");
	const auto globalToml = game / L"d2rloader" / L"config" / L"d2rloader.toml";
	const auto modToml    = game / L"mods" / L"test-mod" / L"d2rloader" / L"config" / L"d2rloader.toml";
	const auto parseHost  = [&](const char* text) { return ParseHostSettings(ConfigDocument::Parse(text), game); };

	LaunchScope vanilla;
	vanilla.gameDirectory = game;
	LaunchScope modded    = vanilla;
	modded.activeMod      = "test-mod";
	std::filesystem::create_directories(game / L"mods" / L"test-mod");

	for (const LaunchScope& launch : {vanilla, modded}) {
		const auto result = ReadStartupSettings(launch, parseHost(""), 0);
		CHECK(result.warnings.empty());
		CHECK(result.loader.allowModExtensions);
		CHECK_EQ(result.loader.entityPoolMb, 70u);
	}

	WriteText(globalToml, "[d2rloader.advanced]\nallow_mod_extensions = false\nentity_pool_mb = 128\n");
	for (const LaunchScope& launch : {vanilla, modded}) {
		const auto result = ReadStartupSettings(launch, parseHost(""), 0);
		CHECK(result.warnings.empty());
		CHECK(!result.loader.allowModExtensions);
		CHECK_EQ(result.loader.entityPoolMb, 128u);
	}
	CHECK(GetScopeGate(ReadStartupSettings(modded, parseHost(""), 0).loader, LoadScope::Mod) == ScopeGate::DisabledBySettings);

	// Explicit OpenLoader.toml keys win, even when they equal the defaults.
	WriteText(globalToml, "[d2rloader.advanced]\nallow_mod_extensions = false\nentity_pool_mb = 512\n");
	const auto explicitDefaults = parseHost("[core]\nentity_pool_mb = 70\n[plugins]\nallow_mod_extensions = true\n");
	for (const LaunchScope& launch : {vanilla, modded}) {
		const auto result = ReadStartupSettings(launch, explicitDefaults, 0);
		CHECK(result.loader.allowModExtensions);
		CHECK_EQ(result.loader.entityPoolMb, 70u);
	}

	// Each key falls back on its own.
	auto result = ReadStartupSettings(modded, parseHost("[core]\nentity_pool_mb = 256\n"), 0);
	CHECK(!result.loader.allowModExtensions);
	CHECK_EQ(result.loader.entityPoolMb, 256u);

	// A clamped value is still explicit; a wrong type is not.
	result = ReadStartupSettings(modded, parseHost("[core]\nentity_pool_mb = 16\n"), 0);
	CHECK_EQ(result.loader.entityPoolMb, 70u);
	result = ReadStartupSettings(modded, parseHost("[core]\nentity_pool_mb = \"big\"\n[plugins]\nallow_mod_extensions = 1\n"), 0);
	CHECK(!result.loader.allowModExtensions);
	CHECK_EQ(result.loader.entityPoolMb, 512u);

	WriteText(globalToml, "[d2rloader.advanced]\nallow_mod_extensions = true\nentity_pool_mb = 256\n");
	result = ReadStartupSettings(modded, parseHost("[core]\nentity_pool_mb = 512\n[plugins]\nallow_mod_extensions = false\n"), 0);
	CHECK(!result.loader.allowModExtensions);
	CHECK_EQ(result.loader.entityPoolMb, 512u);

	// Security: a mod's own d2rloader.toml grants itself nothing.
	WriteText(modToml, "[d2rloader.advanced]\nallow_mod_extensions = true\nentity_pool_mb = 512\n");
	WriteText(globalToml, "[d2rloader.advanced]\nallow_mod_extensions = false\nentity_pool_mb = 128\n");
	result = ReadStartupSettings(modded, parseHost(""), 0);
	CHECK(!result.loader.allowModExtensions);
	CHECK_EQ(result.loader.entityPoolMb, 128u);
	CHECK(GetScopeGate(result.loader, LoadScope::Mod) == ScopeGate::DisabledBySettings);

	result = ReadStartupSettings(modded, parseHost("[core]\nentity_pool_mb = 70\n[plugins]\nallow_mod_extensions = false\n"), 0);
	CHECK(!result.loader.allowModExtensions);
	CHECK_EQ(result.loader.entityPoolMb, 70u);

	std::filesystem::remove(globalToml);
	result = ReadStartupSettings(modded, parseHost(""), 0);
	CHECK(result.loader.allowModExtensions);
	CHECK_EQ(result.loader.entityPoolMb, 70u);

	result = ReadStartupSettings(modded, parseHost("[plugins]\nallow_mod_extensions = false\n"), 0);
	CHECK(!result.loader.allowModExtensions);
	CHECK_EQ(result.loader.entityPoolMb, 70u);

	// Nor does it restrict what the host allows.
	WriteText(modToml, "[d2rloader.advanced]\nallow_mod_extensions = false\nentity_pool_mb = 512\n");
	result = ReadStartupSettings(modded, parseHost(""), 0);
	CHECK(result.loader.allowModExtensions);
	CHECK_EQ(result.loader.entityPoolMb, 70u);
	std::filesystem::remove(modToml);

	// Global warnings name the file.
	for (const auto& [value, clamped] : {std::pair {"4096", 2040u}, std::pair {"16", 70u}}) {
		WriteText(globalToml, std::string("[d2rloader.advanced]\nentity_pool_mb = ") + value + "\n");
		result = ReadStartupSettings(vanilla, parseHost(""), 0);
		CHECK_EQ(result.loader.entityPoolMb, clamped);
		CHECK_EQ(result.warnings.size(), size_t {1});
		CHECK(result.warnings[0].rfind("d2rloader.toml: ", 0) == 0);
		CHECK(result.warnings[0].find("entity_pool_mb") != std::string::npos);
	}

	WriteText(globalToml, "[d2rloader.advanced]\nallow_mod_extensions = false\nx = 01\n");
	result = ReadStartupSettings(vanilla, parseHost(""), 0);
	CHECK(result.loader.allowModExtensions);
	CHECK_EQ(result.loader.entityPoolMb, 70u);
	CHECK_EQ(result.warnings.size(), size_t {1});

	std::error_code error;
	std::filesystem::remove_all(game, error);
}

void TestStartupSettingsBuildMetadata() {
	const auto  game = FreshFolder(L"ol-startup-metadata");
	LaunchScope launch;
	launch.gameDirectory = game;

	AttachBuildMetadata metadata;
	metadata.buildVersion        = "9.9.10001";
	metadata.buildName           = "10001";
	metadata.runtimeFlags        = 0x12u;
	metadata.launchPlatform      = 3u;
	metadata.modDataVersionBuild = 10001u;

	for (const char* mod : {"", "test-mod"}) {
		launch.activeMod = mod;

		const auto with = ReadStartupSettings(launch, HostSettings {}, 0, metadata);
		CHECK_EQ(with.loader.buildVersion, std::string("9.9.10001"));
		CHECK_EQ(with.loader.buildName, std::string("10001"));
		CHECK_EQ(with.loader.runtimeFlags, 0x12u);
		CHECK_EQ(with.loader.launchPlatform, 3u);
		CHECK_EQ(with.loader.modDataVersionBuild, 10001u);

		const auto without = ReadStartupSettings(launch, HostSettings {}, 0);
		CHECK(without.loader.buildVersion.empty() && without.loader.buildName.empty());
		CHECK_EQ(without.loader.runtimeFlags, 0u);
		CHECK_EQ(without.loader.launchPlatform, 0u);
		CHECK_EQ(without.loader.modDataVersionBuild, 0u);
	}

	std::error_code error;
	std::filesystem::remove_all(game, error);
}

std::map<std::wstring, std::string> SnapshotFiles(const std::filesystem::path& root) {
	std::map<std::wstring, std::string> files;
	for (const auto& entry : std::filesystem::recursive_directory_iterator(root)) {
		if (entry.is_regular_file()) {
			std::ifstream input(entry.path(), std::ios::binary);
			files[entry.path().wstring()] = std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
		}
	}
	return files;
}

bool Mentions(const std::vector<std::string>& lines, std::string_view text) {
	for (const std::string& line : lines) {
		if (line.find(text) != std::string::npos) {
			return true;
		}
	}
	return false;
}

void TestStartupSettingsLeavesExistingLoaderUntouched() {
	const auto game       = FreshFolder(L"ol-startup-coexist");
	const auto globalToml = game / L"d2rloader" / L"config" / L"d2rloader.toml";
	WriteText(game / L"D2RLoader.exe", std::string("MZ\x90\x00\x03\r\n\x1a", 8));
	WriteText(globalToml, "\xEF\xBB\xBF# keep me\r\n[d2rloader.advanced]\r\nallow_mod_extensions = false\r\nentity_pool_mb = 128\r\n");
	std::filesystem::create_directories(game / L"mods" / L"test-mod");
	const auto before = SnapshotFiles(game);

	LaunchScope launch;
	launch.gameDirectory = game;
	launch.activeMod     = "test-mod";
	const auto host      = LoadHostSettings(game / L"OpenLoader.toml", game);
	const auto result    = ReadStartupSettings(launch, host, 0);
	for (const auto scope : {LoadScope::Mod, LoadScope::Global}) {
		CHECK(EnumeratePluginDlls(ResolveScope(result.loader, scope).pluginDirectory).ok);
	}

	CHECK(!result.loader.allowModExtensions);
	CHECK_EQ(result.loader.entityPoolMb, 128u);
	CHECK(result.warnings.empty());
	CHECK_EQ(result.notes.size(), size_t {1});
	CHECK(Mentions(result.notes, Narrow(globalToml.wstring())));
	CHECK(Mentions(result.notes, "read-only and left untouched"));
	CHECK(Mentions(result.notes, "inherited allow_mod_extensions = false, entity_pool_mb = 128"));
	CHECK(SnapshotFiles(game) == before);

	// A key OpenLoader.toml sets is not reported as inherited.
	const auto partial = ReadStartupSettings(launch, ParseHostSettings(ConfigDocument::Parse("[core]\nentity_pool_mb = 256\n"), game), 0);
	CHECK(Mentions(partial.notes, "inherited allow_mod_extensions = false (keys set in OpenLoader.toml take precedence)"));

	std::error_code error;
	std::filesystem::remove_all(game, error);
}

void TestStartupSettingsMalformedGlobalToml() {
	const auto game       = FreshFolder(L"ol-startup-malformed");
	const auto globalToml = game / L"d2rloader" / L"config" / L"d2rloader.toml";
	WriteText(globalToml, "[d2rloader.advanced\nallow_mod_extensions = false\n");

	LaunchScope launch;
	launch.gameDirectory = game;
	const auto result    = ReadStartupSettings(launch, HostSettings {}, 0);
	CHECK(result.loader.allowModExtensions);
	CHECK_EQ(result.warnings.size(), size_t {1});
	CHECK(Mentions(result.warnings, Narrow(globalToml.wstring())));
	CHECK(result.notes.empty());

	std::error_code error;
	std::filesystem::remove_all(game, error);
}

void TestStartupSettingsMissingModFolder() {
	const auto game = FreshFolder(L"ol-startup-missing-mod");

	LaunchScope launch;
	launch.gameDirectory = game;
	launch.activeMod     = "absent-mod";
	auto result          = ReadStartupSettings(launch, HostSettings {}, 0);
	CHECK_EQ(result.warnings.size(), size_t {1});
	CHECK(Mentions(result.warnings, "mod folder not found: " + Narrow((game / L"mods" / L"absent-mod").wstring())));

	std::filesystem::create_directories(game / L"mods" / L"absent-mod");
	result = ReadStartupSettings(launch, HostSettings {}, 0);
	CHECK(result.warnings.empty());

	std::error_code error;
	std::filesystem::remove_all(game, error);
}

void TestStartupSettingsUnicodePaths() {
	const auto root = FreshFolder(L"ol-startup-unicode");
	const auto game = root / L"Diablo II Resurrected (テスト) café";
	const auto mod  = game / L"mods" / L"Módulo テスト";
	const auto data = root / L"données (データ)";
	WriteText(game / L"d2rloader" / L"config" / L"d2rloader.toml", "[d2rloader.advanced]\nentity_pool_mb = 128\n");
	WriteText(mod / L"d2rloader" / L"config" / L"d2rloader.toml", "[d2rloader.plugins]\nload_order = [\"unicode-first\", \"*\"]\n");
	WriteText(game / L"OpenLoader.toml",
	          "[plugins]\nallow_mod_extensions = true\n[paths]\ndata_dir = '" + Narrow(data.wstring()) + "'\n");

	SetEnvironmentVariableW(L"OPENLOADER_GAME_DIR", game.c_str());
	SetEnvironmentVariableW(L"OPENLOADER_ACTIVE_MOD", L"Módulo テスト");
	const LaunchScope launch = ResolveLaunchScope(ProcessEnvironment());
	SetEnvironmentVariableW(L"OPENLOADER_GAME_DIR", nullptr);
	SetEnvironmentVariableW(L"OPENLOADER_ACTIVE_MOD", nullptr);
	CHECK(launch.gameDirectory == game);
	CHECK_EQ(launch.activeMod, Narrow(L"Módulo テスト"));

	const auto host = LoadHostSettings(game / L"OpenLoader.toml", game);
	CHECK(host.warnings.empty() && host.fromFile);
	CHECK(host.dataDirectory == data);

	const auto result = ReadStartupSettings(launch, host, 0);
	CHECK(result.warnings.empty());
	CHECK(result.loader.allowModExtensions);
	CHECK_EQ(result.loader.entityPoolMb, 128u);
	CHECK((result.loader.loadOrder == std::vector<std::string> {"unicode-first", "*"}));
	CHECK(Mentions(result.notes, Narrow(game.wstring())));
	CHECK(ResolveScope(result.loader, LoadScope::Mod).root == mod);

	std::error_code error;
	std::filesystem::remove_all(root, error);
}

void TestGlobalLoaderToml() {
	const auto valid = ParseGlobalLoaderToml("[d2rloader.advanced]\nallow_mod_extensions = false\nentity_pool_mb = 256\n");
	CHECK(valid.warnings.empty());
	CHECK(valid.allowModExtensions.has_value() && !*valid.allowModExtensions);
	CHECK(valid.entityPoolMb.has_value() && *valid.entityPoolMb == 256u);

	const auto allowed = ParseGlobalLoaderToml("d2rloader.advanced.allow_mod_extensions = true\n");
	CHECK(allowed.allowModExtensions.has_value() && *allowed.allowModExtensions);
	CHECK(!allowed.entityPoolMb.has_value());

	for (const auto& [value, expected, warnings] :
	     {std::tuple {"70", 70u, 0}, std::tuple {"2040", 2040u, 0}, std::tuple {"69", 70u, 1}, std::tuple {"-5", 70u, 1},
	      std::tuple {"2041", 2040u, 1}, std::tuple {"4294967366", 2040u, 1}}) {
		const auto parsed = ParseGlobalLoaderToml(std::string("[d2rloader.advanced]\nentity_pool_mb = ") + value + "\n");
		CHECK(parsed.entityPoolMb.has_value());
		CHECK_EQ(*parsed.entityPoolMb, expected);
		CHECK_EQ(parsed.warnings.size(), static_cast<size_t>(warnings));
	}

	const auto wrongTypes = ParseGlobalLoaderToml("[d2rloader.advanced]\nallow_mod_extensions = \"no\"\nentity_pool_mb = \"big\"\n");
	CHECK(!wrongTypes.allowModExtensions.has_value() && !wrongTypes.entityPoolMb.has_value());
	CHECK_EQ(wrongTypes.warnings.size(), size_t {2});

	const auto broken = ParseGlobalLoaderToml("[d2rloader.advanced]\nallow_mod_extensions = false\nx = 01\n");
	CHECK(!broken.allowModExtensions.has_value() && !broken.entityPoolMb.has_value());
	CHECK_EQ(broken.warnings.size(), size_t {1});

	for (const char* text : {"", "[d2rloader.advanced]\n", "[d2rloader.plugins]\nallow_mod_extensions = false\nentity_pool_mb = 256\n",
	                         "[plugins]\nallow_mod_extensions = false\n[core]\nentity_pool_mb = 256\n"}) {
		const auto empty = ParseGlobalLoaderToml(text);
		CHECK(!empty.allowModExtensions.has_value() && !empty.entityPoolMb.has_value());
		CHECK(empty.warnings.empty());
	}
}

void TestHostSettingsExplicitKeys() {
	CHECK_EQ(kEntityPoolMinMb, 70u);
	CHECK_EQ(kEntityPoolMaxMb, 2040u);
	CHECK_EQ(kEntityPoolDefaultMb, 70u);

	const auto parse = [](const std::string& text) { return ParseHostSettings(ConfigDocument::Parse(text), L"C:\\Base"); };

	const auto omitted = parse("");
	CHECK(omitted.debugMode);
	CHECK(omitted.allowModExtensions && !omitted.allowModExtensionsExplicit);
	CHECK_EQ(omitted.entityPoolMb, 70u);
	CHECK(!omitted.entityPoolMbExplicit);

	const auto debugOff = parse("[core]\ndebug_mode = false\n");
	CHECK(!debugOff.debugMode);
	CHECK(debugOff.warnings.empty());
	const auto debugOn = parse("[core]\ndebug_mode = true\n");
	CHECK(debugOn.debugMode);
	CHECK(debugOn.warnings.empty());
	const auto debugBad = parse("[core]\ndebug_mode = \"yes\"\n");
	CHECK(debugBad.debugMode);
	CHECK_EQ(debugBad.warnings.size(), size_t {1});

	const auto off = parse("[plugins]\nallow_mod_extensions = false\n");
	CHECK(!off.allowModExtensions && off.allowModExtensionsExplicit);
	const auto on = parse("[plugins]\nallow_mod_extensions = true\n");
	CHECK(on.allowModExtensions && on.allowModExtensionsExplicit);
	const auto notBoolean = parse("[plugins]\nallow_mod_extensions = \"no\"\n");
	CHECK(notBoolean.allowModExtensions && !notBoolean.allowModExtensionsExplicit);
	CHECK_EQ(notBoolean.warnings.size(), size_t {1});

	for (const auto& [value, expected, warnings] :
	     {std::tuple {"70", 70u, 0}, std::tuple {"512", 512u, 0}, std::tuple {"2040", 2040u, 0}, std::tuple {"16", 70u, 1},
	      std::tuple {"-5", 70u, 1}, std::tuple {"4096", 2040u, 1}}) {
		const auto parsed = parse(std::string("[core]\nentity_pool_mb = ") + value + "\n");
		CHECK(parsed.entityPoolMbExplicit);
		CHECK_EQ(parsed.entityPoolMb, expected);
		CHECK_EQ(parsed.warnings.size(), static_cast<size_t>(warnings));
	}

	const auto notInteger = parse("[core]\nentity_pool_mb = \"big\"\n");
	CHECK_EQ(notInteger.entityPoolMb, 70u);
	CHECK(!notInteger.entityPoolMbExplicit);
	CHECK_EQ(notInteger.warnings.size(), size_t {1});
}

void TestHostSettingsDevTools() {
	const auto parse = [](const std::string& text) { return ParseHostSettings(ConfigDocument::Parse(text), L"C:\\Base"); };

	const auto omitted = parse("");
	CHECK(omitted.allowDevTools);
	CHECK(omitted.testHarness);
	CHECK(!omitted.allowDevToolsExplicit);
	CHECK(!omitted.testHarnessExplicit);
	CHECK(omitted.EffectiveLocalAllowDevTools());
	CHECK(omitted.warnings.empty());

	const auto harnessOff = parse("[core]\ntest_harness = false\n");
	CHECK(harnessOff.allowDevTools);
	CHECK(!harnessOff.allowDevToolsExplicit);
	CHECK(!harnessOff.testHarness);
	CHECK(harnessOff.testHarnessExplicit);
	CHECK(!harnessOff.EffectiveLocalAllowDevTools());
	CHECK(harnessOff.warnings.empty());

	const auto devOff = parse("[core]\nallow_dev_tools = false\n");
	CHECK(!devOff.allowDevTools);
	CHECK(devOff.allowDevToolsExplicit);
	CHECK(devOff.testHarness);
	CHECK(!devOff.testHarnessExplicit);
	CHECK(!devOff.EffectiveLocalAllowDevTools());
	CHECK(devOff.warnings.empty());

	const auto explicitTrue = parse("[core]\nallow_dev_tools = true\ntest_harness = true\n");
	CHECK(explicitTrue.allowDevTools && explicitTrue.allowDevToolsExplicit);
	CHECK(explicitTrue.testHarness && explicitTrue.testHarnessExplicit);
	CHECK(explicitTrue.EffectiveLocalAllowDevTools());
	CHECK(explicitTrue.warnings.empty());

	const auto badTypes = parse("[core]\nallow_dev_tools = \"no\"\ntest_harness = 0\n");
	CHECK(badTypes.allowDevTools && !badTypes.allowDevToolsExplicit);
	CHECK(badTypes.testHarness && !badTypes.testHarnessExplicit);
	CHECK(badTypes.EffectiveLocalAllowDevTools());
	CHECK_EQ(badTypes.warnings.size(), size_t {2});
}

void TestResolveSessionPolicy() {
	const ol_session_policy def = ResolveSessionPolicy(nullptr, nullptr, true);
	CHECK_EQ(def.structSize, OL_SESSION_POLICY_V1_SIZE);
	CHECK_EQ(def.sessionMode, static_cast<uint32_t>(OL_SESSION_MODE_SINGLE_PLAYER));
	CHECK_EQ(def.allowDevTools, uint8_t {1});
	CHECK_EQ(def.serverManaged, uint8_t {0});
	CHECK_EQ(def.reserved[0], uint8_t {0});
	CHECK_EQ(def.reserved[1], uint8_t {0});
	CHECK_EQ(def.policyFlags, OL_POLICY_ALLOW_ALL_DEV);
	CHECK(PolicyAllowsConsoleExec(def));
	CHECK(PolicyAllowsDebugMode(def));
	CHECK(PolicyAllowsDevPlugins(def));

	const ol_session_policy localOff = ResolveSessionPolicy(nullptr, nullptr, false);
	CHECK_EQ(localOff.sessionMode, static_cast<uint32_t>(OL_SESSION_MODE_SINGLE_PLAYER));
	CHECK_EQ(localOff.serverManaged, uint8_t {0});
	CHECK_EQ(localOff.allowDevTools, uint8_t {0});
	CHECK_EQ(localOff.policyFlags, 0u);
	CHECK(!PolicyAllowsConsoleExec(localOff));
	CHECK(!PolicyAllowsDebugMode(localOff));
	CHECK(!PolicyAllowsDevPlugins(localOff));

	ol_session_policy serverAttachOff {};
	serverAttachOff.structSize    = OL_SESSION_POLICY_V1_SIZE;
	serverAttachOff.sessionMode   = OL_SESSION_MODE_SERVER_MANAGED;
	serverAttachOff.allowDevTools = 0u;
	serverAttachOff.serverManaged = 1u;
	serverAttachOff.policyFlags   = OL_POLICY_ALLOW_ALL_DEV;
	const ol_session_policy resolvedServerOff = ResolveSessionPolicy(&serverAttachOff, nullptr, true);
	CHECK_EQ(resolvedServerOff.sessionMode, static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED));
	CHECK_EQ(resolvedServerOff.serverManaged, uint8_t {1});
	CHECK_EQ(resolvedServerOff.allowDevTools, uint8_t {0});
	CHECK_EQ(resolvedServerOff.policyFlags, 0u);

	ol_session_policy serverAttachOn {};
	serverAttachOn.structSize    = OL_SESSION_POLICY_V1_SIZE;
	serverAttachOn.sessionMode   = OL_SESSION_MODE_SERVER_MANAGED;
	serverAttachOn.allowDevTools = 1u;
	serverAttachOn.serverManaged = 1u;
	serverAttachOn.policyFlags   = OL_POLICY_ALLOW_ALL_DEV;
	const ol_session_policy resolvedServerOn = ResolveSessionPolicy(&serverAttachOn, nullptr, true);
	CHECK_EQ(resolvedServerOn.sessionMode, static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED));
	CHECK_EQ(resolvedServerOn.serverManaged, uint8_t {1});
	CHECK_EQ(resolvedServerOn.allowDevTools, uint8_t {1});
	CHECK_EQ(resolvedServerOn.policyFlags, OL_POLICY_ALLOW_ALL_DEV);

	const ol_session_policy resolvedServerOnLocalOff = ResolveSessionPolicy(&serverAttachOn, nullptr, false);
	CHECK_EQ(resolvedServerOnLocalOff.sessionMode, static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED));
	CHECK_EQ(resolvedServerOnLocalOff.serverManaged, uint8_t {1});
	CHECK_EQ(resolvedServerOnLocalOff.allowDevTools, uint8_t {0});
	CHECK_EQ(resolvedServerOnLocalOff.policyFlags, 0u);

	ol_session_policy partialAttach = serverAttachOn;
	partialAttach.policyFlags       = OL_POLICY_ALLOW_DEBUG_MODE | 0x80000000u;
	const ol_session_policy resolvedPartial = ResolveSessionPolicy(&partialAttach, nullptr, true);
	CHECK_EQ(resolvedPartial.allowDevTools, uint8_t {1});
	CHECK_EQ(resolvedPartial.policyFlags, OL_POLICY_ALLOW_DEBUG_MODE);
	CHECK(PolicyAllowsDebugMode(resolvedPartial));
	CHECK(!PolicyAllowsConsoleExec(resolvedPartial));
	CHECK(!PolicyAllowsDevPlugins(resolvedPartial));

	ol_session_policy mismatchedAttach = serverAttachOn;
	mismatchedAttach.serverManaged     = 0u;
	const ol_session_policy resolvedMismatched = ResolveSessionPolicy(&mismatchedAttach, nullptr, true);
	CHECK_EQ(resolvedMismatched.sessionMode, static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED));
	CHECK_EQ(resolvedMismatched.serverManaged, uint8_t {1});
	CHECK_EQ(resolvedMismatched.allowDevTools, uint8_t {0});
	CHECK_EQ(resolvedMismatched.policyFlags, 0u);

	ol_session_policy invalidModeAttach = def;
	invalidModeAttach.sessionMode       = 99u;
	const ol_session_policy resolvedInvalidMode = ResolveSessionPolicy(&invalidModeAttach, nullptr, true);
	CHECK_EQ(resolvedInvalidMode.sessionMode, static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED));
	CHECK_EQ(resolvedInvalidMode.serverManaged, uint8_t {1});
	CHECK_EQ(resolvedInvalidMode.allowDevTools, uint8_t {0});
	CHECK_EQ(resolvedInvalidMode.policyFlags, 0u);

	const ServerPolicyOverride joinDeny {.joined = true, .serverAllowsDevTools = false};
	const ol_session_policy    spTightened = ResolveSessionPolicy(nullptr, &joinDeny, true);
	CHECK_EQ(spTightened.sessionMode, static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED));
	CHECK_EQ(spTightened.serverManaged, uint8_t {1});
	CHECK_EQ(spTightened.allowDevTools, uint8_t {0});
	CHECK_EQ(spTightened.policyFlags, 0u);

	const ServerPolicyOverride joinAllow {.joined = true, .serverAllowsDevTools = true};
	const ol_session_policy    spJoinedAllow = ResolveSessionPolicy(nullptr, &joinAllow, true);
	CHECK_EQ(spJoinedAllow.sessionMode, static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED));
	CHECK_EQ(spJoinedAllow.serverManaged, uint8_t {1});
	CHECK_EQ(spJoinedAllow.allowDevTools, uint8_t {1});
	CHECK_EQ(spJoinedAllow.policyFlags, OL_POLICY_ALLOW_ALL_DEV);

	const ol_session_policy attachDeniedJoinAllow = ResolveSessionPolicy(&serverAttachOff, &joinAllow, true);
	CHECK_EQ(attachDeniedJoinAllow.allowDevTools, uint8_t {0});
	CHECK_EQ(attachDeniedJoinAllow.policyFlags, 0u);

	const ol_session_policy localDeniedJoinAllow = ResolveSessionPolicy(nullptr, &joinAllow, false);
	CHECK_EQ(localDeniedJoinAllow.sessionMode, static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED));
	CHECK_EQ(localDeniedJoinAllow.serverManaged, uint8_t {1});
	CHECK_EQ(localDeniedJoinAllow.allowDevTools, uint8_t {0});
	CHECK_EQ(localDeniedJoinAllow.policyFlags, 0u);

	const ServerPolicyOverride notJoined {.joined = false, .serverAllowsDevTools = false};
	const ol_session_policy    spUnjoined = ResolveSessionPolicy(nullptr, &notJoined, true);
	CHECK_EQ(spUnjoined.sessionMode, static_cast<uint32_t>(OL_SESSION_MODE_SINGLE_PLAYER));
	CHECK_EQ(spUnjoined.serverManaged, uint8_t {0});
	CHECK_EQ(spUnjoined.allowDevTools, uint8_t {1});
	CHECK_EQ(spUnjoined.policyFlags, OL_POLICY_ALLOW_ALL_DEV);
}

void TestHostSettings() {
	const auto defaults = ParseHostSettings(ConfigDocument {}, L"C:\\Base");
	CHECK(defaults.logLevel == LoaderLogLevel::Info);
	CHECK(defaults.enableHooks);
	CHECK(!defaults.noDialogs);
	CHECK(defaults.crashDumps);
	CHECK(defaults.debugMode);
	CHECK(defaults.allowGlobalExtensions);
	CHECK(defaults.allowModExtensions);
	CHECK(!defaults.diagnosticsProbes);
	CHECK(defaults.hideCharSelectOnlineTabs);
	CHECK(defaults.showMultiplayerButton);
	CHECK_EQ(defaults.settingsHotkey, std::string("F10"));
	CHECK_EQ(defaults.multiplayerHostPort, uint16_t {4000});
	CHECK(defaults.multiplayerRecentIps.empty());
	CHECK(!defaults.multiplayerAllowLan);
	CHECK(!defaults.backupEnabled);
	CHECK_EQ(defaults.backupMaxBackups, 10u);
	CHECK(defaults.backupIncludeSharedStashes);
	CHECK(defaults.warnings.empty());

	const auto parsed = ParseHostSettings(
		ConfigDocument::Parse(
			"[core]\n"
			"log_level = \"trace\"\n"
			"enable_hooks = false\n"
			"no_dialogs = true\n"
			"crash_dumps = false\n"
			"debug_mode = false\n"
			"[plugins]\n"
			"allow_global_extensions = false\n"
			"allow_mod_extensions = false\n"
			"[diagnostics]\n"
			"probes = true\n"
			"[ui]\n"
			"settings_hotkey = \"F11\"\n"
			"hide_charselect_online_tabs = false\n"
			"show_multiplayer_button = false\n"
			"[multiplayer]\n"
			"host_port = 4001\n"
			"recent_ips = \"127.0.0.1:4000,192.168.1.42:4001\"\n"
			"allow_lan = true\n"
			"[backup]\n"
			"enabled = true\n"
			"max_backups = 25\n"
			"include_shared_stashes = false\n"),
		L"C:\\Base");
	CHECK(parsed.logLevel == LoaderLogLevel::Trace);
	CHECK(!parsed.enableHooks);
	CHECK(parsed.noDialogs);
	CHECK(!parsed.crashDumps);
	CHECK(!parsed.debugMode);
	CHECK(!parsed.allowGlobalExtensions);
	CHECK(!parsed.allowModExtensions);
	CHECK(parsed.diagnosticsProbes);
	CHECK(!parsed.hideCharSelectOnlineTabs);
	CHECK(!parsed.showMultiplayerButton);
	CHECK_EQ(parsed.settingsHotkey, std::string("F11"));
	CHECK_EQ(parsed.multiplayerHostPort, uint16_t {4001});
	CHECK_EQ(parsed.multiplayerRecentIps, std::string("127.0.0.1:4000,192.168.1.42:4001"));
	CHECK(parsed.multiplayerAllowLan);
	CHECK(parsed.backupEnabled);
	CHECK_EQ(parsed.backupMaxBackups, 25u);
	CHECK(!parsed.backupIncludeSharedStashes);
	CHECK(parsed.warnings.empty());

	const auto backupMin = ParseHostSettings(ConfigDocument::Parse("[backup]\nmax_backups = 1\n"), L"C:\\Base");
	CHECK_EQ(backupMin.backupMaxBackups, 1u);
	CHECK(backupMin.warnings.empty());
	const auto backupMax = ParseHostSettings(ConfigDocument::Parse("[backup]\nmax_backups = 100\n"), L"C:\\Base");
	CHECK_EQ(backupMax.backupMaxBackups, 100u);
	CHECK(backupMax.warnings.empty());

	const auto backupLow = ParseHostSettings(ConfigDocument::Parse("[backup]\nmax_backups = 0\n"), L"C:\\Base");
	CHECK_EQ(backupLow.backupMaxBackups, 10u);
	CHECK_EQ(backupLow.warnings.size(), size_t {1});
	const auto backupHigh = ParseHostSettings(ConfigDocument::Parse("[backup]\nmax_backups = 101\n"), L"C:\\Base");
	CHECK_EQ(backupHigh.backupMaxBackups, 10u);
	CHECK_EQ(backupHigh.warnings.size(), size_t {1});

	const auto mpPortMin = ParseHostSettings(ConfigDocument::Parse("[multiplayer]\nhost_port = 1024\n"), L"C:\\Base");
	CHECK_EQ(mpPortMin.multiplayerHostPort, uint16_t {1024});
	CHECK(mpPortMin.warnings.empty());
	const auto mpPortMax = ParseHostSettings(ConfigDocument::Parse("[multiplayer]\nhost_port = 65535\n"), L"C:\\Base");
	CHECK_EQ(mpPortMax.multiplayerHostPort, uint16_t {65535});
	CHECK(mpPortMax.warnings.empty());
	const auto mpPortLow = ParseHostSettings(ConfigDocument::Parse("[multiplayer]\nhost_port = 1023\n"), L"C:\\Base");
	CHECK_EQ(mpPortLow.multiplayerHostPort, uint16_t {4000});
	CHECK_EQ(mpPortLow.warnings.size(), size_t {1});
	const auto mpPortHigh = ParseHostSettings(ConfigDocument::Parse("[multiplayer]\nhost_port = 65536\n"), L"C:\\Base");
	CHECK_EQ(mpPortHigh.multiplayerHostPort, uint16_t {4000});
	CHECK_EQ(mpPortHigh.warnings.size(), size_t {1});

	const auto badTypes = ParseHostSettings(
		ConfigDocument::Parse(
			"[core]\n"
			"no_dialogs = \"yes\"\n"
			"crash_dumps = 0\n"
			"debug_mode = \"yes\"\n"
			"[plugins]\n"
			"allow_global_extensions = 1\n"
			"allow_mod_extensions = \"no\"\n"
			"[diagnostics]\n"
			"probes = 1\n"
			"[ui]\n"
			"settings_hotkey = 123\n"
			"hide_charselect_online_tabs = \"no\"\n"
			"show_multiplayer_button = \"no\"\n"
			"[multiplayer]\n"
			"host_port = \"4000\"\n"
			"recent_ips = 123\n"
			"allow_lan = \"yes\"\n"
			"[backup]\n"
			"enabled = \"yes\"\n"
			"max_backups = \"10\"\n"
			"include_shared_stashes = 1\n"),
		L"C:\\Base");
	CHECK(!badTypes.noDialogs);
	CHECK(badTypes.crashDumps);
	CHECK(badTypes.debugMode);
	CHECK(badTypes.allowGlobalExtensions);
	CHECK(badTypes.allowModExtensions);
	CHECK(!badTypes.diagnosticsProbes);
	CHECK(badTypes.hideCharSelectOnlineTabs);
	CHECK(badTypes.showMultiplayerButton);
	CHECK_EQ(badTypes.settingsHotkey, std::string("F10"));
	CHECK_EQ(badTypes.multiplayerHostPort, uint16_t {4000});
	CHECK(badTypes.multiplayerRecentIps.empty());
	CHECK(!badTypes.multiplayerAllowLan);
	CHECK(!badTypes.backupEnabled);
	CHECK_EQ(badTypes.backupMaxBackups, 10u);
	CHECK(badTypes.backupIncludeSharedStashes);
	CHECK_EQ(badTypes.warnings.size(), size_t {15});
}

void TestHostSettingsRender() {
	const auto directory = std::filesystem::temp_directory_path() / L"ol_render_settings_test";
	std::filesystem::create_directories(directory);
	const auto path = directory / L"OpenLoader.toml";
	const auto load = [&](const std::string& body) {
		std::ofstream(path, std::ios::binary | std::ios::trunc) << body;
		return LoadHostSettings(path, directory);
	};
	const auto loadAspect = [&](const std::string& value) { return load("[render]\naspect = " + value + "\n"); };

	for (const char* body : {"", "[render]\n", "[render]\naspect = \"stock\"\n", "[render]\naspect = \"\"\n", "[render]\naspect = \" StOcK \"\n"}) {
		const auto settings = load(body);
		CHECK(settings.fromFile);
		CHECK_EQ(settings.render.aspectNumerator, 0u);
		CHECK_EQ(settings.render.aspectDenominator, 0u);
		CHECK(!settings.render.aspectPillarboxUi);
		CHECK(settings.warnings.empty());
	}

	const std::tuple<const char*, uint32_t, uint32_t> accepted[] = {
		{"\"ultrawide\"", 8, 1}, {"\"ULTRAWIDE\"", 8, 1}, {"\"unclamped\"", 8, 1}, {"\"  Unclamped\\t\"", 8, 1},
		{"\"21:9\"", 21, 9},     {"\" 64:27 \"", 64, 27},  {"\"43:18\"", 43, 18},   {"\"32:9\"", 32, 9},
		{"\"16:9\"", 16, 9},     {"\"4:3\"", 4, 3},        {"\"1:4\"", 1, 4},       {"\"8:1\"", 8, 1},
		{"\"4294967295:4294967295\"", 4294967295u, 4294967295u},
	};
	for (const auto& [value, numerator, denominator] : accepted) {
		const auto settings = loadAspect(value);
		CHECK_EQ(settings.render.aspectNumerator, numerator);
		CHECK_EQ(settings.render.aspectDenominator, denominator);
		CHECK(settings.warnings.empty());
	}

	for (const char* value : {"\"0:9\"", "\"21:0\"", "\"0:0\"", "\"1:5\"", "\"9:1\"", "\"21/9\"", "\"abc\"", "\"-21:9\"", "\"21:-9\"",
	                          "\"+21:9\"", "\"21 : 9\"", "\"21:9x\"", "\"x21:9\"", "\"21:9:1\"", "\":9\"", "\"21:\"", "\"21\"",
	                          "\"2.35:1\"", "\"4294967296:4294967295\"", "21", "2.35", "true", "[\"21:9\"]"}) {
		const auto settings = loadAspect(value);
		CHECK_EQ(settings.render.aspectNumerator, 0u);
		CHECK_EQ(settings.render.aspectDenominator, 0u);
		CHECK_EQ(settings.warnings.size(), size_t {1});
		CHECK(settings.warnings.front().starts_with("render.aspect: "));
	}

	const auto pillarbox = load("[render]\naspect = \"21:9\"\naspect_pillarbox_ui = true\n");
	CHECK(pillarbox.render.aspectPillarboxUi);
	CHECK_EQ(pillarbox.render.aspectNumerator, 21u);
	CHECK(pillarbox.warnings.empty());
	for (const char* value : {"\"true\"", "1"}) {
		const auto settings = load(std::string("[render]\naspect_pillarbox_ui = ") + value + "\n");
		CHECK(!settings.render.aspectPillarboxUi);
		CHECK_EQ(settings.warnings.size(), size_t {1});
		CHECK(settings.warnings.front().starts_with("render.aspect_pillarbox_ui: "));
	}

	std::filesystem::remove_all(directory);
}

void TestSettingsDraftBackup() {
	using settings_ui::SettingsDraftState;
	using settings_ui::SettingsTab;

	SettingsDraftState state;
	CHECK(!state.HasBackupChanges());
	CHECK(!state.HasTabChanges(SettingsTab::Backup));
	CHECK(!state.HasGeneralChanges());

	state.loaderDraft.backupEnabled = true;
	CHECK(state.HasBackupChanges());
	CHECK(state.HasTabChanges(SettingsTab::Backup));
	CHECK(!state.HasGeneralChanges());
	CHECK(!state.HasTabChanges(SettingsTab::General));

	state.loaderDraft.backupMaxBackups           = 42;
	state.loaderDraft.backupIncludeSharedStashes = false;
	state.loaderDraft.logLevel                   = LoaderLogLevel::Debug;
	state.loaderDraft.settingsHotkey             = "F11";
	CHECK(state.HasBackupChanges());
	CHECK(state.HasGeneralChanges());

	// Resetting Backup tab leaves General fields intact.
	state.ResetTabToDefaults(SettingsTab::Backup);
	CHECK(!state.loaderDraft.backupEnabled);
	CHECK_EQ(state.loaderDraft.backupMaxBackups, openloader::backup::kDefaultMaxBackups);
	CHECK(state.loaderDraft.backupIncludeSharedStashes);
	CHECK(!state.HasBackupChanges());
	CHECK(state.loaderDraft.logLevel == LoaderLogLevel::Debug);
	CHECK_EQ(state.loaderDraft.settingsHotkey, std::string("F11"));

	// Resetting General tab leaves Backup fields intact.
	state.loaderDraft.backupEnabled              = true;
	state.loaderDraft.backupMaxBackups           = 30;
	state.loaderDraft.backupIncludeSharedStashes = false;
	state.ResetTabToDefaults(SettingsTab::General);
	CHECK(state.loaderDraft.logLevel == LoaderLogLevel::Info);
	CHECK_EQ(state.loaderDraft.settingsHotkey, std::string("F10"));
	CHECK(!state.HasGeneralChanges());
	CHECK(state.loaderDraft.backupEnabled);
	CHECK_EQ(state.loaderDraft.backupMaxBackups, 30u);
	CHECK(!state.loaderDraft.backupIncludeSharedStashes);

	std::string error;
	state.loaderDraft.backupMaxBackups = 0;
	CHECK(!state.Validate(error));
	state.loaderDraft.backupMaxBackups = 101;
	CHECK(!state.Validate(error));
	state.loaderDraft.backupMaxBackups = 1;
	CHECK(state.Validate(error));
	state.loaderDraft.backupMaxBackups = 100;
	CHECK(state.Validate(error));

	const auto edits = state.BuildLoaderEdits();
	CHECK_EQ(edits.size(), size_t {3});
	CHECK_EQ(edits[0].section, std::string("backup"));
	CHECK_EQ(edits[0].key, std::string("enabled"));
	CHECK(std::holds_alternative<bool>(edits[0].value) && std::get<bool>(edits[0].value));
	CHECK_EQ(edits[1].section, std::string("backup"));
	CHECK_EQ(edits[1].key, std::string("max_backups"));
	CHECK(std::holds_alternative<int64_t>(edits[1].value) && std::get<int64_t>(edits[1].value) == 100);
	CHECK_EQ(edits[2].section, std::string("backup"));
	CHECK_EQ(edits[2].key, std::string("include_shared_stashes"));
	CHECK(std::holds_alternative<bool>(edits[2].value) && !std::get<bool>(edits[2].value));

	// Backup-only edits apply live without requiring a restart.
	CHECK(!state.ChangedSettingsRequireRestart());

	state.hasActiveMod = true;
	state.modDraft.addSharedTabs = 5;
	CHECK(state.ChangedSettingsRequireRestart());
	state.modDraft.addSharedTabs = state.modCommitted.addSharedTabs;
	CHECK(!state.ChangedSettingsRequireRestart());
	state.modDraft.saveFormatMode = "extended";
	CHECK(state.ChangedSettingsRequireRestart());

	state.loaderDraft.logLevel = LoaderLogLevel::Debug;
	CHECK(state.HasTabChanges(SettingsTab::General));
	CHECK(state.HasTabChanges(SettingsTab::Gameplay));
	CHECK(state.HasTabChanges(SettingsTab::Backup));
	CHECK(!state.HasTabChanges(SettingsTab::GameCreation));

	const auto loaderBefore = state.loaderDraft;
	const auto modBefore    = state.modDraft;
	state.ResetTabToDefaults(SettingsTab::GameCreation);
	CHECK(state.loaderDraft == loaderBefore);
	CHECK(state.modDraft == modBefore);
	CHECK(state.HasTabChanges(SettingsTab::General));
	CHECK(state.HasTabChanges(SettingsTab::Gameplay));
	CHECK(state.HasTabChanges(SettingsTab::Backup));
	CHECK(!state.HasTabChanges(SettingsTab::GameCreation));
}

void TestD2rWidgetRectConversion() {
	using settings_ui::ClampScreenRectToDisplay;
	using settings_ui::ConvertD2rWidgetRectToScreen;
	using settings_ui::NativeWidgetRect;
	using settings_ui::ScreenRect;
	using settings_ui::UiVec2;

	const auto isNear = [](float a, float b) { return std::fabs(a - b) < 1e-3f; };
	const NativeWidgetRect widget {-600, 240, 1200, 1680};

	const auto checkResolution = [&](UiVec2 display, float expectedX, float expectedY, float expectedW, float expectedH) {
		const ScreenRect converted = ConvertD2rWidgetRectToScreen(widget, display);
		CHECK(converted.Valid());
		CHECK(isNear(converted.x, expectedX));
		CHECK(isNear(converted.y, expectedY));
		CHECK(isNear(converted.width, expectedW));
		CHECK(isNear(converted.height, expectedH));
		CHECK(isNear(converted.Right(), expectedX + expectedW));
		CHECK(isNear(converted.Bottom(), expectedY + expectedH));
	};

	checkResolution({1920.0f, 1080.0f}, 660.0f, 120.0f, 600.0f, 840.0f);
	checkResolution({2560.0f, 1440.0f}, 880.0f, 160.0f, 800.0f, 1120.0f);
	checkResolution({3840.0f, 2160.0f}, 1320.0f, 240.0f, 1200.0f, 1680.0f);
	checkResolution({3440.0f, 1440.0f}, 1320.0f, 160.0f, 800.0f, 1120.0f);

	CHECK(!ConvertD2rWidgetRectToScreen(widget, {0.0f, 1080.0f}).Valid());
	CHECK(!ConvertD2rWidgetRectToScreen(widget, {-1920.0f, 1080.0f}).Valid());
	CHECK(!ConvertD2rWidgetRectToScreen(widget, {1920.0f, 0.0f}).Valid());
	CHECK(!ConvertD2rWidgetRectToScreen(widget, {1920.0f, -1080.0f}).Valid());
	CHECK(!ConvertD2rWidgetRectToScreen({0, 0, 0, 100}, {1920.0f, 1080.0f}).Valid());
	CHECK(!ConvertD2rWidgetRectToScreen({0, 0, -10, 100}, {1920.0f, 1080.0f}).Valid());
	CHECK(!ConvertD2rWidgetRectToScreen({0, 0, 100, 0}, {1920.0f, 1080.0f}).Valid());
	CHECK(!ConvertD2rWidgetRectToScreen({0, 0, 100, -10}, {1920.0f, 1080.0f}).Valid());

	const ScreenRect clampedAll = ClampScreenRectToDisplay({-50.0f, -20.0f, 2100.0f, 1200.0f}, {1920.0f, 1080.0f});
	CHECK(clampedAll.Valid());
	CHECK(isNear(clampedAll.x, 4.0f));
	CHECK(isNear(clampedAll.y, 4.0f));
	CHECK(isNear(clampedAll.width, 1912.0f));
	CHECK(isNear(clampedAll.height, 1072.0f));

	const ScreenRect clampedEdge = ClampScreenRectToDisplay({1800.0f, 1000.0f, 300.0f, 200.0f}, {1920.0f, 1080.0f}, 16.0f);
	CHECK(clampedEdge.Valid());
	CHECK(isNear(clampedEdge.x, 1800.0f));
	CHECK(isNear(clampedEdge.y, 1000.0f));
	CHECK(isNear(clampedEdge.width, 104.0f));
	CHECK(isNear(clampedEdge.height, 64.0f));

	CHECK(!ClampScreenRectToDisplay({2500.0f, 1500.0f, 100.0f, 100.0f}, {1920.0f, 1080.0f}).Valid());
	CHECK(!ClampScreenRectToDisplay({10.0f, 10.0f, 0.0f, 50.0f}, {1920.0f, 1080.0f}).Valid());
	CHECK(!ClampScreenRectToDisplay({10.0f, 10.0f, 50.0f, -5.0f}, {1920.0f, 1080.0f}).Valid());
	CHECK(!ClampScreenRectToDisplay({10.0f, 10.0f, 50.0f, 50.0f}, {0.0f, 1080.0f}).Valid());
	CHECK(!ClampScreenRectToDisplay({10.0f, 10.0f, 50.0f, 50.0f}, {1920.0f, -1.0f}).Valid());
}

void TestSettingsPanelStateMachine() {
	using settings_ui::SettingsPanelStateMachine;
	using settings_ui::SettingsTab;

	SettingsPanelStateMachine sm;

	auto actions = sm.Update(true, true);
	CHECK(actions.reloadDrafts);
	CHECK(sm.activeTab == SettingsTab::GameCreation);
	CHECK(actions.renderTabStrip);
	CHECK(!actions.renderContentPane);
	CHECK(actions.hideNativeTabs);
	CHECK(!actions.restoreNativeTabs);
	CHECK(!actions.hideNativeOptions);
	CHECK(!actions.restoreNativeOptions);

	actions = sm.Update(true, true);
	CHECK(!actions.reloadDrafts);
	CHECK(actions.hideNativeTabs);
	CHECK(actions.renderTabStrip);
	CHECK(!actions.renderContentPane);
	CHECK(!actions.hideNativeOptions);
	CHECK(!actions.restoreNativeOptions);

	sm.SelectTab(SettingsTab::General);
	actions = sm.Update(true, true);
	CHECK(sm.activeTab == SettingsTab::General);
	CHECK(actions.renderTabStrip);
	CHECK(actions.renderContentPane);
	CHECK(actions.hideNativeOptions);
	CHECK(!actions.restoreNativeOptions);

	actions = sm.Update(true, true);
	CHECK(actions.renderContentPane);
	CHECK(actions.hideNativeOptions);
	CHECK(!actions.restoreNativeOptions);

	sm.SelectTab(SettingsTab::GameCreation);
	actions = sm.Update(true, true);
	CHECK(sm.activeTab == SettingsTab::GameCreation);
	CHECK(!actions.renderContentPane);
	CHECK(actions.restoreNativeOptions);
	CHECK(!actions.hideNativeOptions);
	CHECK(!actions.restoreNativeTabs);

	sm.SelectTab(SettingsTab::Backup);
	actions = sm.Update(true, true);
	CHECK(actions.renderContentPane);
	CHECK(actions.hideNativeOptions);

	actions = sm.Update(true, false);
	CHECK(actions.restoreNativeOptions);
	CHECK(actions.restoreNativeTabs);
	CHECK(sm.activeTab == SettingsTab::GameCreation);
	CHECK(!actions.renderTabStrip);
	CHECK(!actions.renderContentPane);
	CHECK(!actions.hideNativeTabs);
	CHECK(!actions.hideNativeOptions);

	sm.RequestOpenTab(SettingsTab::General);
	actions = sm.Update(true, true);
	CHECK(sm.activeTab == SettingsTab::General);
	CHECK(actions.renderContentPane);
	CHECK(actions.renderTabStrip);
	CHECK(actions.hideNativeTabs);
	CHECK(actions.hideNativeOptions);
	CHECK(actions.reloadDrafts);
	CHECK(!sm.pendingOpenTab.has_value());

	actions = sm.Update(true, false);
	CHECK(actions.restoreNativeOptions);
	CHECK(actions.restoreNativeTabs);

	sm.RequestOpenTab(SettingsTab::General);
	for (uint32_t i = 0; i < SettingsPanelStateMachine::kPendingOpenTabTtlFrames; ++i) {
		actions = sm.Update(true, false);
		CHECK(!actions.renderTabStrip);
		CHECK(!actions.renderContentPane);
	}
	CHECK(!sm.pendingOpenTab.has_value());
	actions = sm.Update(true, true);
	CHECK(actions.reloadDrafts);
	CHECK(sm.activeTab == SettingsTab::GameCreation);
	CHECK(actions.renderTabStrip);
	CHECK(!actions.renderContentPane);
	CHECK(!actions.hideNativeOptions);

	sm.SelectTab(SettingsTab::Extensions);
	actions = sm.Update(true, true);
	CHECK(actions.hideNativeOptions);
	sm.RequestOpenTab(SettingsTab::About);
	actions = sm.Update(false, true);
	CHECK(actions.restoreNativeOptions);
	CHECK(actions.restoreNativeTabs);
	CHECK(!sm.pendingOpenTab.has_value());
	CHECK_EQ(sm.pendingOpenTtl, 0u);
	CHECK(sm.activeTab == SettingsTab::GameCreation);
	CHECK(!actions.renderTabStrip);
	CHECK(!actions.renderContentPane);

	sm.RequestOpenTab(SettingsTab::Backup);
	actions = sm.Update(false, false);
	CHECK(!actions.restoreNativeOptions);
	CHECK(!actions.restoreNativeTabs);
	CHECK(!sm.pendingOpenTab.has_value());
	CHECK_EQ(sm.pendingOpenTtl, 0u);
	CHECK(sm.activeTab == SettingsTab::GameCreation);
}

void TestSettingsDraftMultiplayerButton() {
	using settings_ui::LoaderSettingsDraft;
	using settings_ui::SettingsDraftState;
	using settings_ui::SettingsTab;

	HostSettings host;
	host.showMultiplayerButton = false;
	const LoaderSettingsDraft fromHost = LoaderSettingsDraft::FromHostSettings(host);
	CHECK(!fromHost.showMultiplayerButton);

	SettingsDraftState state;
	CHECK(state.loaderCommitted.showMultiplayerButton);
	CHECK(state.loaderDraft.showMultiplayerButton);
	CHECK(!state.HasGeneralChanges());

	state.loaderDraft.showMultiplayerButton = false;
	CHECK(state.HasGeneralChanges());
	CHECK(state.HasTabChanges(SettingsTab::General));
	CHECK(!state.HasBackupChanges());
	CHECK(!state.ChangedSettingsRequireRestart());

	const auto edits = state.BuildLoaderEdits();
	CHECK_EQ(edits.size(), size_t {1});
	CHECK_EQ(edits[0].section, std::string("ui"));
	CHECK_EQ(edits[0].key, std::string("show_multiplayer_button"));
	CHECK(std::holds_alternative<bool>(edits[0].value) && !std::get<bool>(edits[0].value));

	state.ResetTabToDefaults(SettingsTab::General);
	CHECK(state.loaderDraft.showMultiplayerButton);
	CHECK(!state.HasGeneralChanges());
}

void TestMultiplayerUiHelpers() {
	using namespace multiplayer_ui;

	uint16_t port = 0;
	CHECK(ParsePort("1024", port) && port == 1024u);
	CHECK(ParsePort("4000", port) && port == 4000u);
	CHECK(ParsePort("65535", port) && port == 65535u);
	CHECK(ParsePort(" 4001 ", port) && port == 4001u);
	CHECK(!ParsePort("", port));
	CHECK(!ParsePort("0", port));
	CHECK(!ParsePort("80", port));
	CHECK(!ParsePort("1023", port));
	CHECK(!ParsePort("65536", port));
	CHECK(!ParsePort("04000", port));
	CHECK(!ParsePort("abc", port));

	ParsedEndpoint ep;
	CHECK(ParseTcpIpEndpoint("127.0.0.1", ep));
	CHECK_EQ(ep.ipv4, std::string("127.0.0.1"));
	CHECK_EQ(ep.port, uint16_t {4000});

	CHECK(ParseTcpIpEndpoint("192.168.1.5:4001", ep));
	CHECK_EQ(ep.ipv4, std::string("192.168.1.5"));
	CHECK_EQ(ep.port, uint16_t {4001});
	CHECK_EQ(FormatEndpoint(ep), std::string("192.168.1.5:4001"));

	CHECK(!ParseTcpIpEndpoint("", ep));
	CHECK(!ParseTcpIpEndpoint("127.0.0.1:", ep));
	CHECK(!ParseTcpIpEndpoint("127.0.0.1:0", ep));
	CHECK(!ParseTcpIpEndpoint("127.0.0.1:65536", ep));
	CHECK(!ParseTcpIpEndpoint("127.0.0.1:04000", ep));
	CHECK(!ParseTcpIpEndpoint("256.0.0.1", ep));
	CHECK(!ParseTcpIpEndpoint("127.00.0.1", ep));
	CHECK(!ParseTcpIpEndpoint("0.0.0.0", ep));
	CHECK(!ParseTcpIpEndpoint("255.255.255.255", ep));
	CHECK(!ParseTcpIpEndpoint("localhost:4000", ep));
	CHECK(!ParseTcpIpEndpoint("[::1]:4000", ep));

	CHECK(IsLoopbackOrPrivateIpv4("127.0.0.1"));
	CHECK(IsLoopbackOrPrivateIpv4("10.0.0.1"));
	CHECK(IsLoopbackOrPrivateIpv4("172.16.0.1"));
	CHECK(IsLoopbackOrPrivateIpv4("172.31.255.254"));
	CHECK(IsLoopbackOrPrivateIpv4("192.168.1.42"));
	CHECK(IsLoopbackOrPrivateIpv4("169.254.1.1"));
	CHECK(!IsLoopbackOrPrivateIpv4("172.15.255.255"));
	CHECK(!IsLoopbackOrPrivateIpv4("172.32.0.1"));
	CHECK(!IsLoopbackOrPrivateIpv4("1.1.1.1"));
	CHECK(!IsLoopbackOrPrivateIpv4("8.8.8.8"));
	CHECK(!IsLoopbackOrPrivateIpv4("0.0.0.0"));
	CHECK(!IsLoopbackOrPrivateIpv4("224.0.0.1"));
	CHECK(!IsLoopbackOrPrivateIpv4("255.255.255.255"));
	CHECK(!IsLoopbackOrPrivateIpv4("not-an-ip"));

	std::vector<std::string> recent = ParseRecentIps("127.0.0.1, 192.168.1.5:4001, bad, 127.0.0.1:4000");
	CHECK_EQ(recent.size(), size_t {2});
	CHECK_EQ(recent[0], std::string("127.0.0.1:4000"));
	CHECK_EQ(recent[1], std::string("192.168.1.5:4001"));
	CHECK_EQ(SerializeRecentIps(recent), std::string("127.0.0.1:4000,192.168.1.5:4001"));

	CHECK(AddRecentIp(recent, "192.168.1.5:4001"));
	CHECK_EQ(recent.size(), size_t {2});
	CHECK_EQ(recent[0], std::string("192.168.1.5:4001"));
	CHECK_EQ(recent[1], std::string("127.0.0.1:4000"));
	CHECK(!AddRecentIp(recent, "invalid"));

	for (int i = 1; i <= 10; ++i) {
		CHECK(AddRecentIp(recent, "10.0.0." + std::to_string(i)));
	}
	CHECK_EQ(recent.size(), kMaxRecentIps);
	CHECK_EQ(recent.front(), std::string("10.0.0.10:4000"));
	CHECK_EQ(recent.back(), std::string("10.0.0.3:4000"));

	CHECK(RemoveRecentIp(recent, "10.0.0.10"));
	CHECK_EQ(recent.size(), kMaxRecentIps - 1u);
	CHECK_EQ(recent.front(), std::string("10.0.0.9:4000"));
	CHECK(!RemoveRecentIp(recent, "10.0.0.99:4000"));
}

void TestModInfoJson() {
	const auto full = ParseModInfoJson(
		"\xEF\xBB\xBF{\n"
		"  \"name\": \"My \\\"Mod\\\"\",\n"
		"  \"savepath\": \"my_mod/\",\n"
		"  \"version\": \"1.2.3\",\n"
		"  \"description\": \"Line 1\\nLine 2 \\u00E9 \\uD83D\\uDE00\",\n"
		"  \"author\": \"Wyrd\\\\Games\",\n"
		"  \"website\": \"https://example.invalid/mod\",\n"
		"  \"extra\": {\"nested\": [1, true, null, -2.5e+1]}\n"
		"}\n");
	CHECK(full.found);
	CHECK_EQ(full.name, std::string("My \"Mod\""));
	CHECK_EQ(full.savepath, std::string("my_mod/"));
	CHECK_EQ(full.version, std::string("1.2.3"));
	CHECK_EQ(full.description, std::string("Line 1\nLine 2 \xC3\xA9 \xF0\x9F\x98\x80"));
	CHECK_EQ(full.author, std::string("Wyrd\\Games"));
	CHECK_EQ(full.website, std::string("https://example.invalid/mod"));

	const auto minimal = ParseModInfoJson("{\"Name\":\"CaseMod\",\"SavePath\":\"saves\"}");
	CHECK(minimal.found);
	CHECK_EQ(minimal.name, std::string("CaseMod"));
	CHECK_EQ(minimal.savepath, std::string("saves"));
	CHECK(minimal.version.empty() && minimal.author.empty());

	CHECK(!ParseModInfoJson("").found);
	CHECK(!ParseModInfoJson("[]").found);
	CHECK(!ParseModInfoJson("{\"name\": \"unterminated").found);
	CHECK(!ParseModInfoJson("{\"name\": \"ok\"} trailing").found);

	const auto game = FreshFolder(L"ol-mod-info");
	CHECK(!LoadModInfo(game, L"examplemod").found);
	CHECK(!LoadModInfo(game, L"..").found);
	WriteText(game / L"mods" / L"examplemod" / L"examplemod.mpq" / L"modinfo.json",
	          "{\"name\":\"Example\",\"savepath\":\"example/\",\"version\":\"0.1\"}");
	const auto loaded = LoadModInfo(game, L"examplemod");
	CHECK(loaded.found);
	CHECK_EQ(loaded.name, std::string("Example"));
	CHECK_EQ(loaded.savepath, std::string("example/"));
	CHECK_EQ(loaded.version, std::string("0.1"));

	std::error_code error;
	std::filesystem::remove_all(game, error);
}

std::atomic<int> g_crashDumpEndCalls {0};
std::atomic<int> g_crashDumpSpawnCalls {0};

void RecordEndProcess() {
	g_crashDumpEndCalls.fetch_add(1, std::memory_order_relaxed);
}

void* RecordSpawnHelper(const DumpTarget&, const std::filesystem::path&) {
	g_crashDumpSpawnCalls.fetch_add(1, std::memory_order_relaxed);
	return nullptr;
}

void TestCrashDumpGate() {
	g_crashDumpEndCalls   = 0;
	g_crashDumpSpawnCalls = 0;

	CoreOptions options;
	options.optionalServices     = false;
	options.enableCrashDumps     = false;
	options.isInGameplay         = [] { return true; };
	options.crashDump.endProcess = &RecordEndProcess;
	options.crashDump.spawn      = &RecordSpawnHelper;

	Core core(std::move(options));
	core.HandleRuntimeFault(nullptr, "unit test");
	CHECK_EQ(g_crashDumpSpawnCalls.load(), 0);
	CHECK_EQ(g_crashDumpEndCalls.load(), 1);
}

struct CoreAspectHost {
	int  calls     = 0;
	bool hasAspect = false;
	ol_aspect_override last {};
	void* aspectUserData = nullptr;
	void* bindUserData   = nullptr;
};
CoreAspectHost g_coreAspect;

int32_t OL_CALL CoreFakeSetAspect(const ol_aspect_override* aspect, void* userData) OL_NOEXCEPT {
	++g_coreAspect.calls;
	g_coreAspect.aspectUserData = userData;
	g_coreAspect.hasAspect = aspect != nullptr;
	g_coreAspect.last      = aspect != nullptr ? *aspect : ol_aspect_override {};
	return OL_OK;
}

int32_t OL_CALL CoreFakeBindCore(const ol_render_audio_core_hooks*, void*, void* userData) OL_NOEXCEPT {
	g_coreAspect.bindUserData = userData;
	return OL_OK;
}

// [RC-03] Core forwards the render/audio binding, the user aspect and the UI thread to its Open API services.
void TestCoreRenderAudio() {
	g_coreAspect = CoreAspectHost {};
	CoreOptions options;
	options.optionalServices = false;
	Core core(std::move(options));
	const auto query = [&core](uint32_t id, uint32_t version) {
		const void* table = nullptr;
		return core.OpenApi().Table().queryService(ol_plugin {1}, id, version, &table);
	};
	CHECK_EQ(query(OL_SERVICE_RENDER, OL_RENDER_VERSION), OL_ERR_UNSUPPORTED);
	CHECK((core.OpenApi().Capabilities() & (OL_CAP_RENDER | OL_CAP_AUDIO)) == 0);

	ol_aspect_override user {};
	user.structSize  = OL_ASPECT_OVERRIDE_V1_SIZE;
	user.numerator   = 8;
	user.denominator = 1;
	user.flags       = OL_ASPECT_PILLARBOX;
	CHECK_EQ(core.SetUserAspect(&user), OL_OK);
	CHECK_EQ(g_coreAspect.calls, 0);

	ol_render_audio_backend backend {};
	backend.structSize = OL_RENDER_AUDIO_BACKEND_V1_SIZE;
	backend.bindCore   = CoreFakeBindCore;
	backend.setAspect  = CoreFakeSetAspect;
	int hostContext    = 0;
	CHECK_EQ(core.BindRenderAudio(&backend, &hostContext), OL_OK);
	CHECK(g_coreAspect.bindUserData == &hostContext);
	CHECK(g_coreAspect.aspectUserData == &hostContext);
	CHECK(g_coreAspect.hasAspect);
	CHECK_EQ(g_coreAspect.last.numerator, 8u);
	CHECK_EQ(g_coreAspect.last.denominator, 1u);
	CHECK_EQ(g_coreAspect.last.flags, OL_ASPECT_PILLARBOX);
	CHECK_EQ(query(OL_SERVICE_RENDER, OL_RENDER_VERSION), OL_OK);
	CHECK_EQ(query(OL_SERVICE_AUDIO, OL_AUDIO_VERSION), OL_ERR_UNSUPPORTED);
	CHECK((core.OpenApi().Capabilities() & (OL_CAP_RENDER | OL_CAP_AUDIO)) == OL_CAP_RENDER);

	const void* table = nullptr;
	CHECK_EQ(core.OpenApi().Table().queryService(ol_plugin {1}, OL_SERVICE_RENDER, OL_RENDER_VERSION, &table), OL_OK);
	const auto* render = static_cast<const ol_render_api*>(table);
	core.SetRenderAudioUiThread(std::this_thread::get_id());
	ol_aspect_override pushed = user;
	pushed.numerator   = 21;
	pushed.denominator = 9;
	pushed.flags       = 0;
	ol_render_override record {};
	ol_result worker = OL_OK;
	std::thread([&] { worker = render->pushAspect(ol_plugin {2}, &pushed, &record); }).join();
	CHECK_EQ(worker, OL_ERR_WRONG_THREAD);
	CHECK_EQ(render->pushAspect(ol_plugin {2}, &pushed, &record), OL_OK);
	CHECK_EQ(g_coreAspect.last.numerator, 21u);
	CHECK(g_coreAspect.aspectUserData == &hostContext);
	CHECK_EQ(render->removeOverride(ol_plugin {2}, record), OL_OK);
	CHECK_EQ(g_coreAspect.last.numerator, 8u);

	core.UnbindRenderAudio();
	CHECK(!g_coreAspect.hasAspect);
	CHECK_EQ(query(OL_SERVICE_RENDER, OL_RENDER_VERSION), OL_ERR_UNSUPPORTED);
	CHECK((core.OpenApi().Capabilities() & OL_CAP_RENDER) == 0);
	CHECK_EQ(core.BindRenderAudio(nullptr, nullptr), OL_OK);
}

void TestSelection() {
	const std::vector<OrderCandidate> candidates {
		{"b", LoadScope::Mod},    {"a", LoadScope::Mod},    {"b", LoadScope::Mod},
		{"c", LoadScope::Global}, {"a", LoadScope::Global}, {"d", LoadScope::Global},
	};
	auto star = SelectAndOrderCandidates(candidates, {"d", "*", "a", "zz"});
	CHECK_EQ(Ids(candidates, star.ordered), (std::vector<std::string> {"d@global", "b@mod", "c@global", "a@mod"}));
	CHECK_EQ(star.unmatched, (std::vector<std::string> {"zz"}));
	CHECK_EQ(star.dropped.size(), size_t {2});
	CHECK(star.dropped[0].first == 2 && star.dropped[0].second == DropReason::SameScopeDuplicate);
	CHECK(star.dropped[1].first == 4 && star.dropped[1].second == DropReason::ModSelected);

	auto noStar = SelectAndOrderCandidates(candidates, {"c", "a"});
	CHECK_EQ(Ids(candidates, noStar.ordered), (std::vector<std::string> {"c@global", "a@mod", "b@mod", "d@global"}));
}

void TestScopedOrderPlugins() {
	using DroppedList = std::vector<std::pair<size_t, DropReason>>;
	const auto scopedIds = [](const std::vector<OrderInput>& plugins, const std::vector<size_t>& indices) {
		std::vector<std::string> ids;
		ids.reserve(indices.size());
		for (const size_t index : indices) {
			ids.push_back(plugins[index].id + (plugins[index].scope == LoadScope::Mod ? "@mod" : "@global"));
		}
		return ids;
	};

	const std::vector<OrderInput> modFirst {
		{"mod.dup", {}, LoadScope::Mod},
		{"shared.a", {}, LoadScope::Mod},
		{"mod.dup", {}, LoadScope::Mod},
		{"shared.a", {}, LoadScope::Global},
		{"global.dup", {}, LoadScope::Global},
		{"global.dup", {}, LoadScope::Global},
	};
	const auto        modFirstResult = OrderPlugins(modFirst, {});
	const DroppedList expectedModFirstDropped {
		{size_t {2}, DropReason::SameScopeDuplicate},
		{size_t {3}, DropReason::ModSelected},
		{size_t {5}, DropReason::SameScopeDuplicate},
	};
	CHECK_EQ(scopedIds(modFirst, modFirstResult.ordered), (std::vector<std::string> {"mod.dup@mod", "shared.a@mod", "global.dup@global"}));
	CHECK(modFirstResult.excluded.empty());
	CHECK_EQ(modFirstResult.dropped, expectedModFirstDropped);
	CHECK_EQ(modFirstResult.issues.size(), size_t {3});
	CHECK(modFirstResult.issues[0].kind == OrderIssueKind::DuplicateId);
	CHECK_EQ(modFirstResult.issues[0].id, std::string("mod.dup"));
	CHECK_EQ(modFirstResult.issues[0].text, std::string("OL-ORDER-DUPLICATE mod.dup"));
	CHECK(modFirstResult.issues[1].kind == OrderIssueKind::DuplicateId);
	CHECK_EQ(modFirstResult.issues[1].id, std::string("shared.a"));
	CHECK_EQ(modFirstResult.issues[1].text, std::string("OL-ORDER-DUPLICATE shared.a"));
	CHECK(modFirstResult.issues[2].kind == OrderIssueKind::DuplicateId);
	CHECK_EQ(modFirstResult.issues[2].id, std::string("global.dup"));
	CHECK_EQ(modFirstResult.issues[2].text, std::string("OL-ORDER-DUPLICATE global.dup"));

	const std::vector<OrderInput> globalFirst {
		{"shared.a", {}, LoadScope::Global},
		{"global.only", {}, LoadScope::Global},
		{"shared.a", {}, LoadScope::Mod},
		{"shared.a", {}, LoadScope::Mod},
	};
	const auto        globalFirstResult = OrderPlugins(globalFirst, {});
	const DroppedList expectedGlobalFirstDropped {
		{size_t {0}, DropReason::ModSelected},
		{size_t {3}, DropReason::SameScopeDuplicate},
	};
	CHECK_EQ(scopedIds(globalFirst, globalFirstResult.ordered), (std::vector<std::string> {"global.only@global", "shared.a@mod"}));
	CHECK(globalFirstResult.excluded.empty());
	CHECK_EQ(globalFirstResult.dropped, expectedGlobalFirstDropped);
	CHECK_EQ(globalFirstResult.issues.size(), size_t {2});
	CHECK(globalFirstResult.issues[0].kind == OrderIssueKind::DuplicateId);
	CHECK_EQ(globalFirstResult.issues[0].id, std::string("shared.a"));
	CHECK_EQ(globalFirstResult.issues[0].text, std::string("OL-ORDER-DUPLICATE shared.a"));
	CHECK(globalFirstResult.issues[1].kind == OrderIssueKind::DuplicateId);
	CHECK_EQ(globalFirstResult.issues[1].id, std::string("shared.a"));
	CHECK_EQ(globalFirstResult.issues[1].text, std::string("OL-ORDER-DUPLICATE shared.a"));

	const std::vector<OrderInput> shadowedModFirst {
		{"shared.plugin", {"dep.ok"}, LoadScope::Mod},
		{"dep.ok", {}, LoadScope::Global},
		{"shared.plugin", {"dep.missing"}, LoadScope::Global},
	};
	const auto shadowedModFirstResult = OrderPlugins(shadowedModFirst, {});
	CHECK_EQ(scopedIds(shadowedModFirst, shadowedModFirstResult.ordered), (std::vector<std::string> {"dep.ok@global", "shared.plugin@mod"}));
	CHECK(shadowedModFirstResult.excluded.empty());
	CHECK_EQ(shadowedModFirstResult.dropped, (DroppedList {{size_t {2}, DropReason::ModSelected}}));
	CHECK_EQ(shadowedModFirstResult.issues.size(), size_t {1});
	CHECK(shadowedModFirstResult.issues[0].kind == OrderIssueKind::DuplicateId);
	CHECK_EQ(shadowedModFirstResult.issues[0].id, std::string("shared.plugin"));
	CHECK_EQ(shadowedModFirstResult.issues[0].text, std::string("OL-ORDER-DUPLICATE shared.plugin"));

	const std::vector<OrderInput> shadowedGlobalFirst {
		{"shared.plugin", {"dep.missing"}, LoadScope::Global},
		{"shared.plugin", {"dep.ok"}, LoadScope::Mod},
		{"dep.ok", {}, LoadScope::Global},
	};
	const auto shadowedGlobalFirstResult = OrderPlugins(shadowedGlobalFirst, {});
	CHECK_EQ(scopedIds(shadowedGlobalFirst, shadowedGlobalFirstResult.ordered), (std::vector<std::string> {"dep.ok@global", "shared.plugin@mod"}));
	CHECK(shadowedGlobalFirstResult.excluded.empty());
	CHECK_EQ(shadowedGlobalFirstResult.dropped, (DroppedList {{size_t {0}, DropReason::ModSelected}}));
	CHECK_EQ(shadowedGlobalFirstResult.issues.size(), size_t {1});
	CHECK(shadowedGlobalFirstResult.issues[0].kind == OrderIssueKind::DuplicateId);
	CHECK_EQ(shadowedGlobalFirstResult.issues[0].id, std::string("shared.plugin"));
	CHECK_EQ(shadowedGlobalFirstResult.issues[0].text, std::string("OL-ORDER-DUPLICATE shared.plugin"));

	const std::vector<OrderInput> crossScope {
		{"mod.needs.global", {"global.base"}, LoadScope::Mod},
		{"mod.free", {}, LoadScope::Mod},
		{"global.needs.mod", {"mod.needs.global"}, LoadScope::Global},
		{"global.base", {}, LoadScope::Global},
		{"global.free", {}, LoadScope::Global},
	};
	const std::vector<OrderInput> globalNeedsMod {
		{"global.needs.mod", {"mod.base"}, LoadScope::Global},
		{"mod.base", {}, LoadScope::Mod},
	};
	const std::vector<std::vector<std::string>> implicitOrders {{}, {"*"}};
	for (const auto& order : implicitOrders) {
		const auto crossResult = OrderPlugins(crossScope, order);
		CHECK_EQ(scopedIds(crossScope, crossResult.ordered),
		         (std::vector<std::string> {"mod.free@mod", "global.base@global", "mod.needs.global@mod", "global.needs.mod@global",
		                                    "global.free@global"}));
		CHECK(crossResult.excluded.empty());
		CHECK(crossResult.dropped.empty());
		CHECK(crossResult.issues.empty());

		const auto reverseResult = OrderPlugins(globalNeedsMod, order);
		CHECK_EQ(scopedIds(globalNeedsMod, reverseResult.ordered), (std::vector<std::string> {"mod.base@mod", "global.needs.mod@global"}));
		CHECK(reverseResult.excluded.empty());
		CHECK(reverseResult.dropped.empty());
		CHECK(reverseResult.issues.empty());
	}

	const std::vector<OrderInput> explicitOrder {
		{"mod.first", {"global.late"}, LoadScope::Mod},
		{"mod.mid", {}, LoadScope::Mod},
		{"global.early", {}, LoadScope::Global},
		{"global.late", {}, LoadScope::Global},
		{"global.unlisted", {}, LoadScope::Global},
	};
	const auto explicitStar = OrderPlugins(explicitOrder, {"mod.first", "global.early", "*", "global.late", "mod.mid", "ghost.plugin"});
	CHECK_EQ(scopedIds(explicitOrder, explicitStar.ordered),
	         (std::vector<std::string> {"global.early@global", "global.unlisted@global", "global.late@global", "mod.first@mod", "mod.mid@mod"}));
	CHECK(explicitStar.excluded.empty());
	CHECK(explicitStar.dropped.empty());
	CHECK_EQ(explicitStar.issues.size(), size_t {1});
	CHECK(explicitStar.issues[0].kind == OrderIssueKind::UnmatchedOrderEntry);
	CHECK_EQ(explicitStar.issues[0].id, std::string("ghost.plugin"));
	CHECK(explicitStar.issues[0].other.empty());
	CHECK(explicitStar.issues[0].chain.empty());
	CHECK_EQ(explicitStar.issues[0].text, std::string("OL-ORDER-UNMATCHED ghost.plugin"));

	const auto explicitNoStar = OrderPlugins(explicitOrder, {"mod.first", "global.late"});
	CHECK_EQ(scopedIds(explicitOrder, explicitNoStar.ordered),
	         (std::vector<std::string> {"global.late@global", "mod.first@mod", "mod.mid@mod", "global.early@global", "global.unlisted@global"}));
	CHECK(explicitNoStar.excluded.empty());
	CHECK(explicitNoStar.dropped.empty());
	CHECK(explicitNoStar.issues.empty());

	const std::vector<OrderInput> failures {
		{"mod.cascade", {"global.needs.orphan"}, LoadScope::Mod},
		{"mod.orphan", {"absent.plugin"}, LoadScope::Mod},
		{"mod.cycle", {"global.cycle"}, LoadScope::Mod},
		{"mod.ok", {"global.ok"}, LoadScope::Mod},
		{"global.needs.orphan", {"mod.orphan"}, LoadScope::Global},
		{"global.cycle", {"mod.cycle"}, LoadScope::Global},
		{"global.needs.cycle", {"mod.cycle"}, LoadScope::Global},
		{"global.ok", {}, LoadScope::Global},
	};
	const auto failureResult = OrderPlugins(failures, {});
	CHECK_EQ(failureResult.ordered, (std::vector<size_t> {7, 3}));
	CHECK_EQ(scopedIds(failures, failureResult.ordered), (std::vector<std::string> {"global.ok@global", "mod.ok@mod"}));
	CHECK_EQ(failureResult.excluded, (std::vector<size_t> {0, 1, 2, 4, 5, 6}));
	CHECK_EQ(scopedIds(failures, failureResult.excluded),
	         (std::vector<std::string> {"mod.cascade@mod", "mod.orphan@mod", "mod.cycle@mod", "global.needs.orphan@global", "global.cycle@global",
	                                    "global.needs.cycle@global"}));
	CHECK(failureResult.dropped.empty());
	CHECK_EQ(failureResult.issues.size(), size_t {5});

	CHECK(failureResult.issues[0].kind == OrderIssueKind::MissingDependency);
	CHECK_EQ(failureResult.issues[0].id, std::string("mod.orphan"));
	CHECK_EQ(failureResult.issues[0].other, std::string("absent.plugin"));
	CHECK(failureResult.issues[0].chain.empty());
	CHECK_EQ(failureResult.issues[0].text, std::string("OL-ORDER-MISSING mod.orphan requires absent.plugin"));

	CHECK(failureResult.issues[1].kind == OrderIssueKind::DependencyCycle);
	CHECK_EQ(failureResult.issues[1].id, std::string("mod.cycle"));
	CHECK(failureResult.issues[1].other.empty());
	CHECK_EQ(failureResult.issues[1].chain, (std::vector<std::string> {"mod.cycle", "global.cycle", "mod.cycle"}));
	CHECK_EQ(failureResult.issues[1].text, std::string("OL-ORDER-CYCLE mod.cycle -> global.cycle -> mod.cycle"));

	CHECK(failureResult.issues[2].kind == OrderIssueKind::BlockedByDependency);
	CHECK_EQ(failureResult.issues[2].id, std::string("global.needs.orphan"));
	CHECK_EQ(failureResult.issues[2].other, std::string("mod.orphan"));
	CHECK(failureResult.issues[2].chain.empty());
	CHECK_EQ(failureResult.issues[2].text, std::string("OL-ORDER-BLOCKED global.needs.orphan requires mod.orphan"));

	CHECK(failureResult.issues[3].kind == OrderIssueKind::BlockedByDependency);
	CHECK_EQ(failureResult.issues[3].id, std::string("global.needs.cycle"));
	CHECK_EQ(failureResult.issues[3].other, std::string("mod.cycle"));
	CHECK(failureResult.issues[3].chain.empty());
	CHECK_EQ(failureResult.issues[3].text, std::string("OL-ORDER-BLOCKED global.needs.cycle requires mod.cycle"));

	CHECK(failureResult.issues[4].kind == OrderIssueKind::BlockedByDependency);
	CHECK_EQ(failureResult.issues[4].id, std::string("mod.cascade"));
	CHECK_EQ(failureResult.issues[4].other, std::string("global.needs.orphan"));
	CHECK(failureResult.issues[4].chain.empty());
	CHECK_EQ(failureResult.issues[4].text, std::string("OL-ORDER-BLOCKED mod.cascade requires global.needs.orphan"));
}

D2RL::PluginInfo MakeInfo() {
	D2RL::PluginInfo info {};
	info.infoSize   = D2RL::PluginInfoSize;
	info.abiVersion = 4;
	info.id         = "valid.id";
	info.name       = "Name";
	info.author     = "Author";
	info.flags      = PluginFlags::Client;
	return info;
}

void ExpectReject(const D2RL::PluginInfo* info, LoadScope scope, const char* title, const char* detail) {
	const InfoCheck check = ValidatePluginInfo(info, scope);
	if (check.ok || check.title != title || check.detail != detail) {
		std::fprintf(stderr, "got ok=%d '%s' / '%s'\n", check.ok ? 1 : 0, check.title.c_str(), check.detail.c_str());
	}
	CHECK(!check.ok);
	CHECK_EQ(check.title, std::string(title));
	CHECK_EQ(check.detail, std::string(detail));
}

void TestValidatePluginInfo() {
	const char* invalid = "Plugin information is missing or invalid";
	ExpectReject(nullptr, LoadScope::Mod, invalid, "The plugin did not provide its plugin information");

	auto info     = MakeInfo();
	info.infoSize = 0x30;
	ExpectReject(&info, LoadScope::Mod, invalid, "The plugin information is incomplete (48 bytes; expected at least 52)");

	info    = MakeInfo();
	info.id = "";
	ExpectReject(&info, LoadScope::Mod, invalid, "The plugin is missing its id");

	info    = MakeInfo();
	info.id = "Bad";
	ExpectReject(&info, LoadScope::Mod, "Plugin id is invalid", "Use only lowercase letters, numbers, '.', '_' or '-'");

	info            = MakeInfo();
	info.abiVersion = 1;
	ExpectReject(&info, LoadScope::Mod, "Plugin is too old", "Plugin ABI 1 is too old; OpenLoader requires ABI 2 or newer");

	info            = MakeInfo();
	info.abiVersion = 5;
	CHECK(ValidatePluginInfo(&info, LoadScope::Mod).ok);
	info.abiVersion = 6;
	ExpectReject(&info, LoadScope::Mod, "Plugin needs a newer OpenLoader version", "Plugin ABI 6; this OpenLoader supports up to ABI 5");

	info      = MakeInfo();
	info.name = nullptr;
	ExpectReject(&info, LoadScope::Mod, invalid, "The plugin is missing one of: id, name, or author");

	info        = MakeInfo();
	info.author = "";
	ExpectReject(&info, LoadScope::Mod, invalid, "The plugin is missing one of: id, name, or author");

	info    = MakeInfo();
	info.id = "d2rloader.core";
	ExpectReject(&info, LoadScope::Mod, "Plugin id is reserved by OpenLoader", "The id 'd2rloader.core' cannot be used by third-party plugins");

	info       = MakeInfo();
	info.flags = PluginFlags::ModScopedOnly | PluginFlags::Client;
	CHECK(ValidatePluginInfo(&info, LoadScope::Mod).ok);
	ExpectReject(&info, LoadScope::Global, "Plugin is mod-only", "Move it into the active mod's OpenLoader plugins folder");

	info       = MakeInfo();
	info.flags = PluginFlags::None;
	ExpectReject(&info, LoadScope::Mod, "Plugin execution role is invalid", "Set exactly one role: client, server, or shared");

	info       = MakeInfo();
	info.flags = static_cast<PluginFlags>(0x14);
	ExpectReject(&info, LoadScope::Mod, "Plugin flags are invalid", "The plugin uses flags this OpenLoader version does not recognize");

	info            = MakeInfo();
	info.abiVersion = 2;
	info.flags      = PluginFlags::NativeHooks;
	const auto abi2 = ValidatePluginInfo(&info, LoadScope::Global);
	CHECK(abi2.ok);
	CHECK(abi2.flags == (PluginFlags::NativeHooks | PluginFlags::Shared));

	info         = MakeInfo();
	info.version = nullptr;
	CHECK(ValidatePluginInfo(&info, LoadScope::Mod).ok);
}

struct RecordingHook final : OwnerLifecycleHook {
	std::vector<std::string> events;
	bool                     failPublish = false;
	bool PublishOwner(const OwnerKey& key) noexcept override {
		events.push_back("publish:" + std::to_string(key.generation));
		return !failPublish;
	}
	void QuiesceOwner(const OwnerKey& key) noexcept override { events.push_back("quiesce:" + std::to_string(key.generation)); }
	void FinalizeOwner(const OwnerKey& key) noexcept override { events.push_back("finalize:" + std::to_string(key.generation)); }
};

void TestOwnerRegistry() {
	OwnerRegistry       owners;
	RecordingHook       hook;
	D2RL::PluginContext first {};
	D2RL::PluginContext second {};
	owners.AddHook(&hook);

	const auto a = owners.Register(&first);
	CHECK(a && a->generation == 1);
	CHECK(!owners.Register(&first));
	const auto b = owners.Register(&second);
	CHECK(b && b->generation == 2);

	{
		auto active = owners.Acquire(&first, AcquirePolicy::Active);
		CHECK(active && active.Snapshot().state == OwnerState::Loading);
		CHECK_EQ(owners.UseCount(&first), 1u);
		CHECK(!owners.AcquirePublished(&first));
	}
	CHECK_EQ(owners.UseCount(&first), 0u);
	D2RL::PluginContext copy = first;
	CHECK(!owners.Acquire(&copy, AcquirePolicy::IncludeTeardown));

	CHECK(owners.Publish(*a));
	CHECK(owners.Find(&first)->state == OwnerState::Published);
	CHECK(!owners.Publish(*a));
	CHECK(owners.AcquirePublished(&first));

	CHECK(owners.QuiescePublished(*a));
	CHECK(owners.QuiescePublished(*a));
	CHECK(owners.Find(&first)->state == OwnerState::Quiesced);
	CHECK(!owners.Acquire(&first, AcquirePolicy::Active));
	CHECK(owners.Acquire(&first, AcquirePolicy::IncludeTeardown));
	CHECK(!owners.Finalize(*a)); // requires Draining

	CHECK(owners.Drain(*a));
	CHECK(owners.Find(&first)->state == OwnerState::Draining);
	CHECK(owners.Acquire(&first, AcquirePolicy::IncludeTeardown));
	CHECK(!owners.Acquire(&first, AcquirePolicy::Active));

	// Finalize waits for in-flight uses.
	auto        held = owners.Acquire(&first, AcquirePolicy::IncludeTeardown);
	std::thread releaser([&] {
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
		held.Release();
	});
	CHECK(owners.Finalize(*a));
	releaser.join();
	CHECK(!owners.Find(&first));
	CHECK(!owners.Acquire(&first, AcquirePolicy::IncludeTeardown));

	// A reused context gets a new generation.
	const auto again = owners.Register(&first);
	CHECK(again && again->generation == 3);
	CHECK(!owners.Drain(*a)); // stale key

	hook.failPublish = true;
	CHECK(!owners.Publish(*b));
	CHECK(owners.Find(&second)->state == OwnerState::Draining);
	CHECK(owners.Finalize(*b));
	CHECK(owners.Rollback(*again));
	CHECK_EQ(owners.Count(), size_t {0});

	const std::vector<std::string> expected {
		"publish:1", "quiesce:1", "quiesce:1", "finalize:1", "publish:2", "quiesce:2", "finalize:2", "quiesce:3", "finalize:3",
	};
	CHECK_EQ(hook.events, expected);
}

struct TestProvider final : ServiceProvider {
	ServiceId         id;
	uint32_t          version;
	const void*       table;
	mutable int       queried = 0;
	ServiceId         Id() const noexcept override { return id; }
	uint32_t          Version() const noexcept override { return version; }
	const void*       Table() const noexcept override { return table; }
	void              OnQueried(const OwnerSnapshot&) noexcept override { ++queried; }
	TestProvider(ServiceId i, uint32_t v, const void* t) : id(i), version(v), table(t) {}
};

void TestServiceRegistry() {
	OwnerRegistry   owners;
	ServiceRegistry services(owners);
	CHECK_EQ(ServiceCatalog().size(), size_t {21});
	CHECK_EQ(FindServiceDescriptor(ServiceId::Localization)->version, 2u);
	CHECK(FindServiceDescriptor(static_cast<ServiceId>(22)) == nullptr);

	static const int table = 7;
	TestProvider     mutation(ServiceId::Mutation, 1, &table);
	TestProvider     wrongVersion(ServiceId::Localization, 1, &table);
	CHECK(services.Register(mutation));
	CHECK(!services.Register(wrongVersion));

	D2RL::PluginContext context {};
	const void*         out = &table;
	CHECK(services.Query(nullptr, ServiceId::Mutation, 1, &out) == ServiceQueryResult::InvalidArgument);
	CHECK(out == &table); // untouched for a null context
	CHECK(services.Query(&context, ServiceId::Mutation, 1, nullptr) == ServiceQueryResult::InvalidArgument);
	CHECK(services.Query(&context, ServiceId::Mutation, 1, &out) == ServiceQueryResult::OwnerInactive);
	CHECK(out == nullptr);

	const auto key = owners.Register(&context);
	// The owner check precedes the id and version checks.
	CHECK(services.Query(&context, static_cast<ServiceId>(0), 1, &out) == ServiceQueryResult::UnknownService);
	CHECK(services.Query(&context, static_cast<ServiceId>(22), 1, &out) == ServiceQueryResult::UnknownService);
	CHECK(services.Query(&context, ServiceId::Mutation, 2, &out) == ServiceQueryResult::UnsupportedVersion);
	CHECK(services.Query(&context, ServiceId::Localization, 1, &out) == ServiceQueryResult::UnsupportedVersion);
	CHECK(services.Query(&context, ServiceId::Localization, 2, &out) == ServiceQueryResult::Unavailable);
	CHECK(out == nullptr);
	CHECK(services.Query(&context, ServiceId::Mutation, 1, &out) == ServiceQueryResult::Success);
	CHECK(out == &table);
	CHECK_EQ(mutation.queried, 1);
	CHECK_EQ(owners.UseCount(&context), 0u);

	// Publishing (state 1) is not observable here; draining (4) still answers,
	// finalizing (5) and erased owners do not.
	CHECK(owners.Publish(*key));
	CHECK(owners.QuiescePublished(*key));
	CHECK(services.Query(&context, ServiceId::Mutation, 1, &out) == ServiceQueryResult::Success);
	CHECK(owners.Drain(*key));
	CHECK(services.Query(&context, ServiceId::Mutation, 1, &out) == ServiceQueryResult::Success);
	CHECK(owners.Finalize(*key));
	CHECK(services.Query(&context, ServiceId::Mutation, 1, &out) == ServiceQueryResult::OwnerInactive);

	services.Reset(ServiceId::Mutation);
	const auto again = owners.Register(&context);
	CHECK(services.Query(&context, ServiceId::Mutation, 1, &out) == ServiceQueryResult::Unavailable);
	CHECK(owners.Rollback(*again));
}

struct MultiVersionProvider final : ServiceProvider {
	ServiceId   id;
	const void* tableV1;
	const void* tableV2;
	mutable int queried = 0;

	MultiVersionProvider(ServiceId i, const void* v1, const void* v2) : id(i), tableV1(v1), tableV2(v2) {}
	ServiceId   Id() const noexcept override { return id; }
	uint32_t    Version() const noexcept override { return 1; }
	const void* Table() const noexcept override { return tableV1; }
	bool        SupportsVersion(uint32_t version) const noexcept override { return version == 1 || version == 2; }
	const void* TableForVersion(uint32_t version) const noexcept override {
		if (version == 1) return tableV1;
		if (version == 2) return tableV2;
		return nullptr;
	}
	void OnQueried(const OwnerSnapshot&) noexcept override { ++queried; }
};

void TestServiceRegistryMultiVersion() {
	OwnerRegistry   owners;
	ServiceRegistry services(owners);

	static const int     v1Table = 11;
	static const int     v2Table = 22;
	MultiVersionProvider provider(ServiceId::Lifecycle, &v1Table, &v2Table);
	CHECK(services.Register(provider));

	D2RL::PluginContext context {};
	const auto          key = owners.Register(&context);
	CHECK(key.has_value());

	const void* out = nullptr;
	CHECK(services.Query(&context, ServiceId::Lifecycle, 1, &out) == ServiceQueryResult::Success);
	CHECK(out == &v1Table);
	CHECK(services.Query(&context, ServiceId::Lifecycle, 2, &out) == ServiceQueryResult::Success);
	CHECK(out == &v2Table);
	CHECK(services.Query(&context, ServiceId::Lifecycle, 3, &out) == ServiceQueryResult::UnsupportedVersion);
	CHECK(out == nullptr);
	CHECK(services.Query(&context, ServiceId::Lifecycle, 0, &out) == ServiceQueryResult::UnsupportedVersion);
	CHECK(out == nullptr);
	CHECK_EQ(provider.queried, 2);

	MultiVersionProvider missingV2(ServiceId::Lifecycle, &v1Table, nullptr);
	CHECK(services.Register(missingV2));
	CHECK(services.Query(&context, ServiceId::Lifecycle, 1, &out) == ServiceQueryResult::Success);
	CHECK(out == &v1Table);
	CHECK(services.Query(&context, ServiceId::Lifecycle, 2, &out) == ServiceQueryResult::Unavailable);
	CHECK(out == nullptr);
	CHECK(services.Query(&context, ServiceId::Lifecycle, 3, &out) == ServiceQueryResult::UnsupportedVersion);
	CHECK(owners.Rollback(*key));
}

void TestUnloadOrder() {
	D2RL::PluginContext contexts[4] {};
	std::vector<OwnerKey> keys;
	for (uint64_t i = 0; i < 4; ++i) {
		keys.push_back(OwnerKey {&contexts[i], i + 1});
	}
	// Reverse load order 3,2,1,0. Consumer 1 depends on provider 3 (loaded last).
	const std::vector<OwnerKey> reverse {keys[3], keys[2], keys[1], keys[0]};
	auto order = OrderOwnersForUnload(reverse, {{keys[1], keys[3]}});
	CHECK(order == (std::vector<OwnerKey> {keys[2], keys[1], keys[3], keys[0]}));

	// A cycle is broken at its first owner.
	order = OrderOwnersForUnload(reverse, {{keys[3], keys[2]}, {keys[2], keys[3]}});
	CHECK(order == (std::vector<OwnerKey> {keys[1], keys[0], keys[3], keys[2]}));

	// What a cycle consumes still waits for it, though it comes first in reverse load order.
	order = OrderOwnersForUnload(reverse, {{keys[1], keys[0]}, {keys[0], keys[1]}, {keys[0], keys[3]}});
	CHECK(order == (std::vector<OwnerKey> {keys[2], keys[1], keys[0], keys[3]}));

	// Consumers outside the list do not block.
	D2RL::PluginContext outside {};
	order = OrderOwnersForUnload(reverse, {{OwnerKey {&outside, 9}, keys[3]}});
	CHECK(order == reverse);
}

D2RL::ConsoleCommandResult __cdecl NoopCommand(D2R::Game::Client*, const D2RL::ConsoleCommandContext*, void*) noexcept {
	return D2RL::ConsoleCommandResult::Handled;
}

void TestLogConsoleBackend() {
	struct Lines final : LogSink {
		std::vector<std::pair<LogLevel, std::string>> lines;
		void Write(LogLevel level, std::string_view message) noexcept override { lines.emplace_back(level, std::string(message)); }
	} log;
	LogConsoleBackend console(log);

	D2RL::PluginContext context {};
	context.pluginId = "example.plugin";
	console.WriteMessage(&context, "hello", D2RL::ConsoleMessageKind::Output);
	console.WriteMessage(&context, "careful", D2RL::ConsoleMessageKind::Warning);
	console.WriteMessage(nullptr, "broken", D2RL::ConsoleMessageKind::Error);
	CHECK_EQ(log.lines.size(), size_t {3});
	CHECK(log.lines[0].first == LogLevel::Info && log.lines[0].second == "[console] [example.plugin] hello");
	CHECK(log.lines[1].first == LogLevel::Warn && log.lines[1].second == "[console] [example.plugin] careful");
	CHECK(log.lines[2].first == LogLevel::Error && log.lines[2].second == "[console] broken");

	ConsoleCommandRecord first;
	first.name    = "example.first";
	first.aliases = "ef,e1";
	first.token   = 1;
	CHECK(console.RegisterCommand(first));
	CHECK(console.Has("example.first") && console.Has("ef") && console.Has("e1"));
	ConsoleCommandRecord clash;
	clash.name  = "example.second";
	clash.aliases = "ef";
	clash.token = 2;
	CHECK(!console.RegisterCommand(clash));
	CHECK(!console.Has("example.second"));
	CHECK(!console.Execute("missing arg"));
	console.UnregisterCommand(1);
	CHECK(!console.Has("example.first") && !console.Has("ef"));
	CHECK(console.RegisterCommand(clash));
}

void TestConsoleRegistration() {
	ConsoleCommandRecord record;
	auto                 registration = D2RL::MakeConsoleCommand("name", NoopCommand, "desc");
	CHECK(CopyConsoleRegistration(&registration, record));
	CHECK_EQ(record.name, std::string("name"));
	CHECK_EQ(record.description, std::string("desc"));

	registration.registrationSize = D2RL::ConsoleCommandRegistrationRequiredSize;
	registration.usage            = "ignored";
	CHECK(CopyConsoleRegistration(&registration, record));
	CHECK(record.usage.empty());

	registration.registrationSize = D2RL::ConsoleCommandRegistrationRequiredSize - 1;
	CHECK(!CopyConsoleRegistration(&registration, record));
	registration = D2RL::MakeConsoleCommand("", NoopCommand);
	CHECK(!CopyConsoleRegistration(&registration, record));
	registration = D2RL::MakeConsoleCommand("x", nullptr);
	CHECK(!CopyConsoleRegistration(&registration, record));
	CHECK(!CopyConsoleRegistration(nullptr, record));
}

void TestScopes() {
	LoaderSettings settings;
	settings.gameDirectory = L"C:\\Game";
	settings.activeMod     = "mymod";
	const auto mod         = ResolveScope(settings, LoadScope::Mod);
	CHECK(mod.pluginDirectory == std::filesystem::path(L"C:\\Game\\mods\\mymod\\d2rloader\\plugins"));
	CHECK(mod.configDirectory == std::filesystem::path(L"C:\\Game\\mods\\mymod\\d2rloader\\config"));
	const auto global = ResolveScope(settings, LoadScope::Global);
	CHECK(global.pluginDirectory == std::filesystem::path(L"C:\\Game\\d2rloader\\plugins"));
	CHECK(GetScopeGate(settings, LoadScope::Mod) == ScopeGate::Enabled);
	settings.modDisablesGlobal = true;
	CHECK(GetScopeGate(settings, LoadScope::Global) == ScopeGate::DisabledByMod);
	settings.allowGlobalExtensions = false;
	CHECK(GetScopeGate(settings, LoadScope::Global) == ScopeGate::DisabledBySettings);
	settings.activeMod.clear();
	CHECK(GetScopeGate(settings, LoadScope::Mod) == ScopeGate::NoActiveMod);
	CHECK(EnumeratePluginDlls(L"C:\\definitely\\missing\\dir").ok);
}

// The walk joins "<dir>" + "\" + name as text, so a trailing
// separator is kept doubled, and sorts by ordinal wide-string order.
void TestEnumerationJoinAndOrder() {
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / L"ol-enum-test";
	std::error_code ec;
	fs::remove_all(dir, ec);
	fs::create_directories(dir);
	for (const wchar_t* name : {L"b.dll", L"C.dll", L"a.DLL", L"c.txt"}) {
		std::ofstream(dir / name).put('x');
	}
	fs::create_directory(dir / L"d.dll");
	const auto trailing = EnumeratePluginDlls(dir.native() + L"\\");
	CHECK(trailing.ok);
	CHECK_EQ(trailing.files.size(), size_t {3});
	if (trailing.files.size() == 3) {
		CHECK(trailing.files[0].native() == dir.native() + L"\\\\C.dll");
		CHECK(trailing.files[1].native() == dir.native() + L"\\\\a.DLL");
		CHECK(trailing.files[2].native() == dir.native() + L"\\\\b.dll");
	}
	const auto plain = EnumeratePluginDlls(dir);
	CHECK(plain.files.size() == 3 && plain.files[0].native() == dir.native() + L"\\C.dll");
	fs::remove_all(dir, ec);
}

void TestApiTable() {
	const D2RL::PluginApi& api = Core::Api();
	CHECK_EQ(api.apiSize, 0xe0u);
	CHECK(D2RL::HasApi(&api));
	CHECK(api.queryService != nullptr && api.logInfo != nullptr && api.installInlineHook != nullptr);
	for (const auto slot : api.reserved) CHECK(slot == 0);
	for (const auto slot : api.reserved2) CHECK(slot == 0);
	for (const auto slot : api.reserved3) CHECK(slot == 0);
	// Without an active core the query reports an inactive owner.
	D2RL::PluginContext context {};
	const void*         out = nullptr;
	CHECK(api.queryService(&context, ServiceId::Mutation, 1, &out) == ServiceQueryResult::OwnerInactive);
}

class StrictJsonValidator {
public:
	explicit StrictJsonValidator(std::string_view input) noexcept : text_(input) {}

	[[nodiscard]] bool Validate() noexcept {
		SkipWs();
		if (!ParseValue(0)) {
			return false;
		}
		SkipWs();
		return pos_ == text_.size();
	}

private:
	void SkipWs() noexcept {
		while (pos_ < text_.size()) {
			const char c = text_[pos_];
			if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
				++pos_;
			} else {
				break;
			}
		}
	}

	[[nodiscard]] bool Consume(std::string_view literal) noexcept {
		if (text_.substr(pos_, literal.size()) != literal) {
			return false;
		}
		pos_ += literal.size();
		return true;
	}

	[[nodiscard]] bool ParseValue(int depth) noexcept {
		if (depth > 64 || pos_ >= text_.size()) {
			return false;
		}
		const char c = text_[pos_];
		if (c == '{') {
			return ParseObject(depth + 1);
		}
		if (c == '[') {
			return ParseArray(depth + 1);
		}
		if (c == '"') {
			return ParseString();
		}
		if (c == 't') {
			return Consume("true");
		}
		if (c == 'f') {
			return Consume("false");
		}
		if (c == 'n') {
			return Consume("null");
		}
		if (c == '-' || (c >= '0' && c <= '9')) {
			return ParseNumber();
		}
		return false;
	}

	[[nodiscard]] bool ParseObject(int depth) noexcept {
		++pos_;
		SkipWs();
		if (pos_ < text_.size() && text_[pos_] == '}') {
			++pos_;
			return true;
		}
		while (true) {
			SkipWs();
			if (pos_ >= text_.size() || text_[pos_] != '"' || !ParseString()) {
				return false;
			}
			SkipWs();
			if (pos_ >= text_.size() || text_[pos_] != ':') {
				return false;
			}
			++pos_;
			SkipWs();
			if (!ParseValue(depth)) {
				return false;
			}
			SkipWs();
			if (pos_ >= text_.size()) {
				return false;
			}
			if (text_[pos_] == '}') {
				++pos_;
				return true;
			}
			if (text_[pos_] != ',') {
				return false;
			}
			++pos_;
		}
	}

	[[nodiscard]] bool ParseArray(int depth) noexcept {
		++pos_;
		SkipWs();
		if (pos_ < text_.size() && text_[pos_] == ']') {
			++pos_;
			return true;
		}
		while (true) {
			SkipWs();
			if (!ParseValue(depth)) {
				return false;
			}
			SkipWs();
			if (pos_ >= text_.size()) {
				return false;
			}
			if (text_[pos_] == ']') {
				++pos_;
				return true;
			}
			if (text_[pos_] != ',') {
				return false;
			}
			++pos_;
		}
	}

	[[nodiscard]] static bool IsHex(char c) noexcept {
		return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
	}

	[[nodiscard]] bool ParseString() noexcept {
		++pos_;
		while (pos_ < text_.size()) {
			const unsigned char c = static_cast<unsigned char>(text_[pos_++]);
			if (c == '"') {
				return true;
			}
			if (c < 0x20u) {
				return false;
			}
			if (c == '\\') {
				if (pos_ >= text_.size()) {
					return false;
				}
				const char esc = text_[pos_++];
				switch (esc) {
				case '"':
				case '\\':
				case '/':
				case 'b':
				case 'f':
				case 'n':
				case 'r':
				case 't':
					break;
				case 'u':
					if (pos_ + 4 > text_.size()) {
						return false;
					}
					for (size_t i = 0; i < 4; ++i) {
						if (!IsHex(text_[pos_++])) {
							return false;
						}
					}
					break;
				default:
					return false;
				}
			}
		}
		return false;
	}

	[[nodiscard]] bool ParseNumber() noexcept {
		if (pos_ < text_.size() && text_[pos_] == '-') {
			++pos_;
		}
		if (pos_ >= text_.size()) {
			return false;
		}
		if (text_[pos_] == '0') {
			++pos_;
		} else if (text_[pos_] >= '1' && text_[pos_] <= '9') {
			while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') {
				++pos_;
			}
		} else {
			return false;
		}
		if (pos_ < text_.size() && text_[pos_] == '.') {
			++pos_;
			if (pos_ >= text_.size() || text_[pos_] < '0' || text_[pos_] > '9') {
				return false;
			}
			while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') {
				++pos_;
			}
		}
		if (pos_ < text_.size() && (text_[pos_] == 'e' || text_[pos_] == 'E')) {
			++pos_;
			if (pos_ < text_.size() && (text_[pos_] == '+' || text_[pos_] == '-')) {
				++pos_;
			}
			if (pos_ >= text_.size() || text_[pos_] < '0' || text_[pos_] > '9') {
				return false;
			}
			while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') {
				++pos_;
			}
		}
		return true;
	}

	std::string_view text_;
	size_t           pos_ = 0;
};

[[nodiscard]] bool IsValidJson(std::string_view text) noexcept {
	return StrictJsonValidator(text).Validate();
}

struct JsonValue {
	using Object = std::map<std::string, JsonValue, std::less<>>;
	using Array  = std::vector<JsonValue>;

	std::variant<std::nullptr_t, bool, double, std::string, Array, Object> data = nullptr;

	[[nodiscard]] bool IsObject() const noexcept { return std::holds_alternative<Object>(data); }
	[[nodiscard]] bool IsArray() const noexcept  { return std::holds_alternative<Array>(data); }
	[[nodiscard]] bool IsString() const noexcept { return std::holds_alternative<std::string>(data); }
	[[nodiscard]] bool IsNumber() const noexcept { return std::holds_alternative<double>(data); }
	[[nodiscard]] bool IsBool() const noexcept   { return std::holds_alternative<bool>(data); }

	[[nodiscard]] const Object&      AsObject() const { return std::get<Object>(data); }
	[[nodiscard]] const Array&       AsArray() const  { return std::get<Array>(data); }
	[[nodiscard]] const std::string& AsString() const { return std::get<std::string>(data); }
	[[nodiscard]] double             AsNumber() const { return std::get<double>(data); }
	[[nodiscard]] bool               AsBool() const   { return std::get<bool>(data); }

	[[nodiscard]] const JsonValue* Find(std::string_view key) const noexcept {
		if (!IsObject()) {
			return nullptr;
		}
		const auto& obj = AsObject();
		const auto  it  = obj.find(key);
		return it != obj.end() ? &it->second : nullptr;
	}
};

class SimpleJsonParser {
public:
	explicit SimpleJsonParser(std::string_view text) : text_(text) {}

	[[nodiscard]] std::optional<JsonValue> Parse() {
		SkipWs();
		auto val = ParseValue(0);
		if (!val) {
			return std::nullopt;
		}
		SkipWs();
		if (pos_ != text_.size()) {
			return std::nullopt;
		}
		return val;
	}

private:
	void SkipWs() noexcept {
		while (pos_ < text_.size()) {
			const char c = text_[pos_];
			if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
				++pos_;
			} else {
				break;
			}
		}
	}

	[[nodiscard]] bool Consume(std::string_view literal) noexcept {
		if (text_.substr(pos_, literal.size()) != literal) {
			return false;
		}
		pos_ += literal.size();
		return true;
	}

	[[nodiscard]] std::optional<JsonValue> ParseValue(int depth) {
		if (depth > 64 || pos_ >= text_.size()) {
			return std::nullopt;
		}
		const char c = text_[pos_];
		if (c == '{') {
			return ParseObject(depth + 1);
		}
		if (c == '[') {
			return ParseArray(depth + 1);
		}
		if (c == '"') {
			auto s = ParseString();
			if (!s) {
				return std::nullopt;
			}
			return JsonValue {std::move(*s)};
		}
		if (c == 't' && Consume("true")) {
			return JsonValue {true};
		}
		if (c == 'f' && Consume("false")) {
			return JsonValue {false};
		}
		if (c == 'n' && Consume("null")) {
			return JsonValue {nullptr};
		}
		if (c == '-' || (c >= '0' && c <= '9')) {
			return ParseNumber();
		}
		return std::nullopt;
	}

	[[nodiscard]] std::optional<JsonValue> ParseObject(int depth) {
		++pos_;
		SkipWs();
		JsonValue::Object obj;
		if (pos_ < text_.size() && text_[pos_] == '}') {
			++pos_;
			return JsonValue {std::move(obj)};
		}
		while (true) {
			SkipWs();
			if (pos_ >= text_.size() || text_[pos_] != '"') {
				return std::nullopt;
			}
			auto key = ParseString();
			if (!key) {
				return std::nullopt;
			}
			SkipWs();
			if (pos_ >= text_.size() || text_[pos_] != ':') {
				return std::nullopt;
			}
			++pos_;
			SkipWs();
			auto val = ParseValue(depth);
			if (!val) {
				return std::nullopt;
			}
			obj.insert_or_assign(std::move(*key), std::move(*val));
			SkipWs();
			if (pos_ >= text_.size()) {
				return std::nullopt;
			}
			if (text_[pos_] == '}') {
				++pos_;
				return JsonValue {std::move(obj)};
			}
			if (text_[pos_] != ',') {
				return std::nullopt;
			}
			++pos_;
		}
	}

	[[nodiscard]] std::optional<JsonValue> ParseArray(int depth) {
		++pos_;
		SkipWs();
		JsonValue::Array arr;
		if (pos_ < text_.size() && text_[pos_] == ']') {
			++pos_;
			return JsonValue {std::move(arr)};
		}
		while (true) {
			SkipWs();
			auto val = ParseValue(depth);
			if (!val) {
				return std::nullopt;
			}
			arr.push_back(std::move(*val));
			SkipWs();
			if (pos_ >= text_.size()) {
				return std::nullopt;
			}
			if (text_[pos_] == ']') {
				++pos_;
				return JsonValue {std::move(arr)};
			}
			if (text_[pos_] != ',') {
				return std::nullopt;
			}
			++pos_;
		}
	}

	[[nodiscard]] std::optional<std::string> ParseString() {
		++pos_;
		std::string out;
		while (pos_ < text_.size()) {
			const unsigned char c = static_cast<unsigned char>(text_[pos_++]);
			if (c == '"') {
				return out;
			}
			if (c < 0x20u) {
				return std::nullopt;
			}
			if (c == '\\') {
				if (pos_ >= text_.size()) {
					return std::nullopt;
				}
				const char esc = text_[pos_++];
				switch (esc) {
				case '"':  out.push_back('"'); break;
				case '\\': out.push_back('\\'); break;
				case '/':  out.push_back('/'); break;
				case 'b':  out.push_back('\b'); break;
				case 'f':  out.push_back('\f'); break;
				case 'n':  out.push_back('\n'); break;
				case 'r':  out.push_back('\r'); break;
				case 't':  out.push_back('\t'); break;
				case 'u':
					if (pos_ + 4 > text_.size()) {
						return std::nullopt;
					}
					pos_ += 4;
					out.push_back('?');
					break;
				default:
					return std::nullopt;
				}
			} else {
				out.push_back(static_cast<char>(c));
			}
		}
		return std::nullopt;
	}

	[[nodiscard]] std::optional<JsonValue> ParseNumber() {
		const size_t start = pos_;
		if (pos_ < text_.size() && text_[pos_] == '-') {
			++pos_;
		}
		if (pos_ >= text_.size()) {
			return std::nullopt;
		}
		if (text_[pos_] == '0') {
			++pos_;
		} else if (text_[pos_] >= '1' && text_[pos_] <= '9') {
			while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') {
				++pos_;
			}
		} else {
			return std::nullopt;
		}
		if (pos_ < text_.size() && text_[pos_] == '.') {
			++pos_;
			if (pos_ >= text_.size() || text_[pos_] < '0' || text_[pos_] > '9') {
				return std::nullopt;
			}
			while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') {
				++pos_;
			}
		}
		if (pos_ < text_.size() && (text_[pos_] == 'e' || text_[pos_] == 'E')) {
			++pos_;
			if (pos_ < text_.size() && (text_[pos_] == '+' || text_[pos_] == '-')) {
				++pos_;
			}
			if (pos_ >= text_.size() || text_[pos_] < '0' || text_[pos_] > '9') {
				return std::nullopt;
			}
			while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') {
				++pos_;
			}
		}
		const std::string token(text_.substr(start, pos_ - start));
		char*             endPtr = nullptr;
		const double      value  = std::strtod(token.c_str(), &endPtr);
		if (endPtr == nullptr || *endPtr != '\0') {
			return std::nullopt;
		}
		return JsonValue {value};
	}

	std::string_view text_;
	size_t           pos_ = 0;
};

struct LayoutWidgetInfo {
	std::string      type;
	const JsonValue* node = nullptr;
};

void CollectLayoutWidgets(const JsonValue& node, std::map<std::string, LayoutWidgetInfo, std::less<>>& byName,
                          std::vector<LayoutWidgetInfo>& allButtons) {
	const JsonValue* typeVal = node.Find("type");
	const JsonValue* nameVal = node.Find("name");
	if (typeVal != nullptr && typeVal->IsString() && nameVal != nullptr && nameVal->IsString()) {
		const LayoutWidgetInfo info {typeVal->AsString(), &node};
		if (info.type == "ScrollControllerWidget" || info.type == "ScrollViewWidget" || info.type == "TableWidget"
		    || info.type == "ButtonWidget") {
			CHECK(byName.find(nameVal->AsString()) == byName.end());
		}
		byName.insert_or_assign(nameVal->AsString(), info);
		if (info.type == "ButtonWidget") {
			allButtons.push_back(info);
		}
	}
	if (const JsonValue* children = node.Find("children"); children != nullptr && children->IsArray()) {
		for (const JsonValue& child : children->AsArray()) {
			CollectLayoutWidgets(child, byName, allButtons);
		}
	}
}

[[nodiscard]] const JsonValue* FindLayoutWidget(const JsonValue& node, std::string_view targetName) {
	if (const JsonValue* nameVal = node.Find("name");
	    nameVal != nullptr && nameVal->IsString() && nameVal->AsString() == targetName) {
		return &node;
	}
	if (const JsonValue* children = node.Find("children"); children != nullptr && children->IsArray()) {
		for (const JsonValue& child : children->AsArray()) {
			if (const JsonValue* found = FindLayoutWidget(child, targetName); found != nullptr) {
				return found;
			}
		}
	}
	return nullptr;
}

void CountLayoutNames(const JsonValue& node, std::map<std::string, int, std::less<>>& counts) {
	if (const JsonValue* nameVal = node.Find("name");
	    nameVal != nullptr && nameVal->IsString() && node.Find("type") != nullptr) {
		++counts[nameVal->AsString()];
	}
	if (const JsonValue* children = node.Find("children"); children != nullptr && children->IsArray()) {
		for (const JsonValue& child : children->AsArray()) {
			CountLayoutNames(child, counts);
		}
	}
}

void ValidatePluginSettingsWidgets(const JsonValue& tab, bool controllerMode) {
	std::map<std::string, int, std::less<>> counts;
	CountLayoutNames(tab, counts);
	std::map<std::string, LayoutWidgetInfo, std::less<>> byName;
	std::vector<LayoutWidgetInfo>                        buttons;
	CollectLayoutWidgets(tab, byName, buttons);

	const auto present = [&](const std::string& name) {
		const bool once = counts.contains(name) && counts.at(name) == 1;
		if (!once) {
			std::fprintf(stderr, "plugin settings widget missing or duplicated: %s\n", name.c_str());
		}
		CHECK(once);
	};
	std::set<std::string, std::less<>> expectedButtons;
	const auto button = [&](const std::string& name, const std::string& message) {
		present(name);
		CHECK_EQ(byName.at(name).type, std::string("ButtonWidget"));
		const JsonValue* click = byName.at(name).node->Find("fields")->Find("onClickMessage");
		CHECK(click != nullptr && click->IsString());
		CHECK_EQ(click->AsString(), "PanelManager:OpenPanel:OLSettings:" + message);
		expectedButtons.insert(name);
	};
	const auto checkbox = [&](const std::string& name, const std::string& message) {
		button(name, "Toggle_" + message);
		present(name + "Checked");
		if (counts.contains(name + "Unchecked")) {
			present(name + "Unchecked");
		}
	};
	const auto carousel = [&](const std::string& name, const std::string& message) {
		present("Row " + name);
		present(name + "Value");
		button(name + "Left", "Step_" + message + "_Dec");
		button(name + "Right", "Step_" + message + "_Inc");
	};

	for (const char* name : {"ExtPlgHelpRow", "ExtPlgHelp", "ExtPlgRestartNoteRow", "ExtPluginsEmptyRow",
	                         "ExtPatchesEmptyRow"}) {
		present(name);
	}
	CHECK(!counts.contains("ExtPlgEmptyRow"));
	button("ExtOpenModPluginsBtn", "Action_OpenModPlugins");
	button("ExtOpenGlobalPluginsBtn", "Action_OpenGlobalPlugins");
	button("ExtOpenModPatchesBtn", "Action_OpenModPatches");
	button("ExtOpenGlobalPatchesBtn", "Action_OpenGlobalPatches");
	carousel("ExtPlgPage", "PluginPage");
	carousel("ExtPlgSection", "PluginSection");
	present("Row ExtPlgShowAdvanced");
	checkbox("ExtPlgShowAdvanced", "PluginShowAdvanced");

	for (size_t i = 0; i < kMaxExtensionPluginSettingSlots; ++i) {
		const std::string slot = std::to_string(i);
		present("ExtPlgSlotRow" + slot);
		present("ExtPlgSlot" + slot + "Label");
		present("ExtPlgSlot" + slot + "Value");
		button("ExtPlgSlot" + slot + "Left", "Step_PluginSetting_" + slot + "_Dec");
		button("ExtPlgSlot" + slot + "Right", "Step_PluginSetting_" + slot + "_Inc");
		for (const char* gone : {"ExtPlgHeaderRow", "ExtPlgBoolRow", "ExtPlgStepRow", "ExtPlgEditRow", "ExtPlgEdit"}) {
			CHECK(!counts.contains(gone + slot));
		}
	}
	CHECK(!counts.contains("ExtPlgSlotRow" + std::to_string(kMaxExtensionPluginSettingSlots)));
	CHECK_EQ(expectedButtons.size(), size_t {4 + 4 + 1 + 2 * kMaxExtensionPluginSettingSlots});

	const auto navTarget = [&](const std::string& from, const char* dir) -> std::string {
		const JsonValue* nav = byName.at(from).node->Find("fields")->Find("navigation");
		const JsonValue* to  = nav != nullptr ? nav->Find(dir) : nullptr;
		return to != nullptr ? to->Find("name")->AsString() : std::string {};
	};
	const auto pair = [&](const std::string& left, const std::string& right) {
		CHECK_EQ(navTarget(left, "right"), right);
		CHECK_EQ(navTarget(right, "left"), left);
	};

	// One unbroken vertical chain over every plugin control, with each row's right widget alongside its left one.
	std::vector<std::pair<std::string, std::string>> chain {
		{"ExtOpenModPluginsBtn", "ExtOpenGlobalPluginsBtn"},
		{"ExtOpenModPatchesBtn", "ExtOpenGlobalPatchesBtn"},
		{"ExtPlgPageLeft", "ExtPlgPageRight"},
		{"ExtPlgSectionLeft", "ExtPlgSectionRight"},
		{"ExtPlgShowAdvanced", ""},
	};
	for (size_t i = 0; i < kMaxExtensionPluginSettingSlots; ++i) {
		const std::string slot = "ExtPlgSlot" + std::to_string(i);
		chain.emplace_back(slot + "Left", slot + "Right");
	}
	CHECK(navTarget(chain.front().first, "up").empty());
	std::set<std::string, std::less<>> chained;
	for (size_t i = 0; i < chain.size(); ++i) {
		const auto& [left, right] = chain[i];
		chained.insert(left);
		if (!right.empty()) {
			chained.insert(right);
			pair(left, right);
		}
		if (i + 1 < chain.size()) {
			const auto& next = chain[i + 1];
			CHECK_EQ(navTarget(left, "down"), next.first);
			CHECK_EQ(navTarget(next.first, "up"), left);
			if (!right.empty()) {
				CHECK_EQ(navTarget(right, "down"), next.second.empty() ? next.first : next.second);
			}
		}
	}
	CHECK(chained == expectedButtons);
	const std::string footer = controllerMode ? std::string {} : std::string("OlDefaultButton");
	CHECK_EQ(navTarget(chain.back().first, "down"), footer);
	CHECK_EQ(navTarget(chain.back().second, "down"), footer);
}

void ValidateSettingsPanelLayout(bool controllerMode) {
	const std::string json = BuildOpenLoaderSettingsPanelJson(controllerMode);
	CHECK(!json.empty());
	CHECK(IsValidJson(json));

	const auto parsed = SimpleJsonParser(json).Parse();
	CHECK(parsed.has_value());
	const JsonValue& root = *parsed;

	const JsonValue* rootType = root.Find("type");
	const JsonValue* rootName = root.Find("name");
	const JsonValue* fields   = root.Find("fields");
	CHECK(rootType != nullptr && rootType->IsString() && rootType->AsString() == "Panel");
	CHECK(rootName != nullptr && rootName->IsString() && rootName->AsString() == kSettingsPanelName);
	CHECK(fields != nullptr && fields->IsObject());

	const JsonValue* priority = fields->Find("priority");
	CHECK(priority != nullptr && priority->IsNumber() && static_cast<int>(priority->AsNumber()) == 9004);

	const JsonValue* defaultWidget = fields->Find("defaultWidget");
	CHECK(defaultWidget != nullptr && defaultWidget->IsString() && !defaultWidget->AsString().empty());

	std::map<std::string, LayoutWidgetInfo, std::less<>> widgetsByName;
	std::vector<LayoutWidgetInfo>                        buttons;
	CollectLayoutWidgets(root, widgetsByName, buttons);

	const auto defaultIt = widgetsByName.find(defaultWidget->AsString());
	CHECK(defaultIt != widgetsByName.end());
	CHECK_EQ(defaultIt->second.type, std::string("ButtonWidget"));

	CHECK(widgetsByName.find("OlTabsContainer") == widgetsByName.end());
	for (int i = 0; i < 6; ++i) {
		CHECK(widgetsByName.find("Tab" + std::to_string(i) + "Active") == widgetsByName.end());
		CHECK(widgetsByName.find("Tab" + std::to_string(i) + "Inactive") == widgetsByName.end());
	}

	const auto tabsIt = widgetsByName.find("OlTabsBar");
	CHECK(tabsIt != widgetsByName.end());
	CHECK_EQ(tabsIt->second.type, std::string("TabBarWidget"));
	const JsonValue* tabFields = tabsIt->second.node->Find("fields");
	CHECK(tabFields != nullptr && tabFields->IsObject());
	const JsonValue* tabCount = tabFields->Find("tabCount");
	CHECK(tabCount != nullptr && tabCount->IsNumber() && static_cast<int>(tabCount->AsNumber()) == 6);
	const JsonValue* ctrlSwitch = tabFields->Find("enableControllerTabSwitching");
	CHECK(ctrlSwitch != nullptr && ctrlSwitch->IsBool() && ctrlSwitch->AsBool());

	const JsonValue* textStrings = tabFields->Find("textStrings");
	CHECK(textStrings != nullptr && textStrings->IsArray() && textStrings->AsArray().size() == 6u);
	const char* expectedLabels[6] = {"GAME CREATION", "GENERAL", "GAMEPLAY", "EXTENSIONS", "BACKUP", "ABOUT"};
	for (size_t i = 0; i < 6u; ++i) {
		CHECK(textStrings->AsArray()[i].IsString());
		CHECK_EQ(textStrings->AsArray()[i].AsString(), std::string(expectedLabels[i]));
	}

	const JsonValue* tabMessages = tabFields->Find("tabMessages");
	CHECK(tabMessages != nullptr && tabMessages->IsArray() && tabMessages->AsArray().size() == 6u);
	for (size_t i = 0; i < 6u; ++i) {
		CHECK(tabMessages->AsArray()[i].IsString());
		CHECK_EQ(tabMessages->AsArray()[i].AsString(),
		         std::string("PanelManager:OpenPanel:OLSettings:Tab") + std::to_string(i));
	}

	const JsonValue* tabSize    = tabFields->Find("tabSize");
	const JsonValue* tabPadding = tabFields->Find("tabPadding");
	CHECK(tabSize != nullptr && tabSize->IsObject() && tabPadding != nullptr && tabPadding->IsObject());
	const int expectedTabWidth = controllerMode ? 268 : 284;
	CHECK_EQ(static_cast<int>(tabSize->Find("x")->AsNumber()), expectedTabWidth);
	const double totalTabsWidth =
		6.0 * tabSize->Find("x")->AsNumber() + 5.0 * tabPadding->Find("x")->AsNumber();
	CHECK(totalTabsWidth <= 1730.0);

	const JsonValue* textStyle = tabFields->Find("textStyle");
	CHECK(textStyle != nullptr && textStyle->IsObject());
	const JsonValue* spacing = textStyle->Find("spacing");
	CHECK(spacing != nullptr && spacing->IsObject());
	const JsonValue* kerning = spacing->Find("kerning");
	CHECK(kerning != nullptr && kerning->IsNumber() && std::fabs(kerning->AsNumber() - 0.85) < 1e-6);

	const JsonValue* showFullText = tabFields->Find("showFullTextWhenTabActive");
	CHECK(showFullText != nullptr && showFullText->IsBool() && !showFullText->AsBool());

	if (controllerMode) {
		const JsonValue* leftInd  = tabFields->Find("tabLeftIndicatorPosition");
		const JsonValue* rightInd = tabFields->Find("tabRightIndicatorPosition");
		CHECK(leftInd != nullptr && leftInd->IsObject());
		CHECK(rightInd != nullptr && rightInd->IsObject());
		CHECK_EQ(static_cast<int>(leftInd->Find("x")->AsNumber()), 20);
		CHECK_EQ(static_cast<int>(leftInd->Find("y")->AsNumber()), -4);
		CHECK_EQ(static_cast<int>(rightInd->Find("x")->AsNumber()), 1710);
		CHECK_EQ(static_cast<int>(rightInd->Find("y")->AsNumber()), -4);
		// Verify centered 6-tab span leaves horizontal clearance for LT/RT indicator prompts.
		const double leftTabEdge  = (1730.0 - totalTabsWidth) * 0.5;
		const double rightTabEdge = 1730.0 - leftTabEdge;
		CHECK(leftInd->Find("x")->AsNumber() < leftTabEdge);
		CHECK(rightInd->Find("x")->AsNumber() > rightTabEdge);
	}

	CHECK(widgetsByName.find("ScrollController") == widgetsByName.end());
	CHECK(widgetsByName.find("ScrollView") == widgetsByName.end());
	CHECK(widgetsByName.find("OptionsTable") == widgetsByName.end());

	for (const char* container : {"GeneralTabContent", "GameplayTabContent", "ExtensionsTabContent",
	                              "BackupTabContent", "AboutTabContent"}) {
		const auto containerIt = widgetsByName.find(container);
		CHECK(containerIt != widgetsByName.end());
		const std::string prefix(container);
		const std::string scrollBarBgName = prefix + "ScrollBarBackground";
		const std::string scrollCtrlName  = prefix + "ScrollController";
		const std::string scrollViewName  = prefix + "ScrollView";
		const std::string tableName       = prefix + "OptionsTable";

		const JsonValue* scrollBarBg = FindLayoutWidget(*containerIt->second.node, scrollBarBgName);
		const JsonValue* scrollCtrl  = FindLayoutWidget(*containerIt->second.node, scrollCtrlName);
		const JsonValue* scrollView  = FindLayoutWidget(*containerIt->second.node, scrollViewName);
		const JsonValue* table       = FindLayoutWidget(*containerIt->second.node, tableName);
		CHECK(scrollBarBg != nullptr && scrollBarBg->Find("type")->AsString() == "ImageWidget");
		CHECK(scrollCtrl != nullptr && scrollCtrl->Find("type")->AsString() == "ScrollControllerWidget");
		CHECK(scrollView != nullptr && scrollView->Find("type")->AsString() == "ScrollViewWidget");
		CHECK(table != nullptr && table->Find("type")->AsString() == "TableWidget");

		const JsonValue* viewName = scrollCtrl->Find("fields")->Find("viewName");
		CHECK(viewName != nullptr && viewName->IsString());
		CHECK_EQ(viewName->AsString(), scrollViewName);

		const JsonValue* scName = scrollView->Find("fields")->Find("scrollControllerName");
		CHECK(scName != nullptr && scName->IsString());
		CHECK_EQ(scName->AsString(), scrollCtrlName);
		const JsonValue* fitToParent = scrollView->Find("fields")->Find("fitToParent");
		CHECK(fitToParent != nullptr && fitToParent->IsBool() && fitToParent->AsBool());

		const JsonValue* rowHeight = table->Find("fields")->Find("rowHeight");
		CHECK(rowHeight != nullptr && rowHeight->IsString());
		CHECK_EQ(rowHeight->AsString(), std::string("$OptionsTableRowHeight"));
	}

	ValidatePluginSettingsWidgets(*widgetsByName.at("ExtensionsTabContent").node, controllerMode);
	std::set<std::string, std::less<>> buttonNames;
	for (const LayoutWidgetInfo& btn : buttons) {
		CHECK(buttonNames.insert(btn.node->Find("name")->AsString()).second);
	}

	CHECK(widgetsByName.find("BkInGameBannerRow") == widgetsByName.end());
	{
		const JsonValue* backupTable =
			FindLayoutWidget(*widgetsByName.at("BackupTabContent").node, "BackupTabContentOptionsTable");
		CHECK(backupTable != nullptr);
		const JsonValue* rows = backupTable->Find("children");
		CHECK(rows != nullptr && rows->IsArray());
		int y                 = 0;
		int actionRowsChecked = 0;
		for (const JsonValue& row : rows->AsArray()) {
			int rowH = 100;
			if (const JsonValue* rowFields = row.Find("fields"); rowFields != nullptr && rowFields->IsObject()) {
				if (const JsonValue* rect = rowFields->Find("rect"); rect != nullptr && rect->IsObject()) {
					if (const JsonValue* h = rect->Find("height"); h != nullptr && h->IsNumber() && h->AsNumber() > 0) {
						rowH = static_cast<int>(h->AsNumber());
					}
				}
			}
			const std::string& rowName = row.Find("name")->AsString();
			if (rowName == "BkSnapMetaRow") {
				CHECK_EQ(rowH, 60);
			}
			y += rowH;
			if (rowName == "Row BkOpenFolderBtn" || rowName == "Row BkCreateBtn" || rowName == "Row BkDeleteBtn") {
				CHECK(y <= 1284);
				++actionRowsChecked;
			}
		}
		CHECK_EQ(actionRowsChecked, 3);
	}

	for (const char* actionBtn : {"GenOpenModsBtn", "ExtOpenModPluginsBtn", "ExtOpenGlobalPluginsBtn",
	                              "ExtOpenModPatchesBtn", "ExtOpenGlobalPatchesBtn", "BkOpenFolderBtn", "BkRefreshBtn",
	                              "BkCreateBtn", "BkRestoreBtn", "BkDeleteBtn", "BkConfirmCancelBtn", "AbGitHubBtn",
	                              "AbIssueBtn", "AbModWebsiteBtn", "AbLicenseBtn", "AbNoticesBtn"}) {
		const auto it = widgetsByName.find(actionBtn);
		CHECK(it != widgetsByName.end());
		CHECK_EQ(it->second.type, std::string("ButtonWidget"));
		const JsonValue* btnFields = it->second.node->Find("fields");
		CHECK(btnFields != nullptr && btnFields->IsObject());
		const JsonValue* filename = btnFields->Find("filename");
		const JsonValue* focusImg = btnFields->Find("focusIndicatorFilename");
		CHECK(filename != nullptr && filename->IsString());
		CHECK_EQ(filename->AsString(), std::string("FrontEnd\\HD\\Final\\FrontEnd_ButtonSmall"));
		CHECK(focusImg != nullptr && focusImg->IsString());
		CHECK_EQ(focusImg->AsString(), std::string("Controller/HoverImages/FrontEndButtonSmall_Hover"));
	}

	for (const char* leftDualBtn : {"ExtOpenModPluginsBtn", "ExtOpenModPatchesBtn", "BkOpenFolderBtn", "BkCreateBtn",
	                                "BkDeleteBtn", "AbGitHubBtn", "AbLicenseBtn"}) {
		const JsonValue* cellFields = widgetsByName.at(std::string(leftDualBtn) + "Cell").node->Find("fields");
		CHECK_EQ(static_cast<int>(cellFields->Find("rect")->Find("height")->AsNumber()), 100);
		const JsonValue* btnRect = widgetsByName.at(leftDualBtn).node->Find("fields")->Find("rect");
		CHECK(btnRect != nullptr && btnRect->IsObject());
		CHECK_EQ(static_cast<int>(btnRect->Find("x")->AsNumber()), 0);
		CHECK_EQ(static_cast<int>(btnRect->Find("y")->AsNumber()), 3);
	}

	for (const char* focusWidget : {"GenOpenModsBtn", "GenAllowGlobalExt", "GpGroundSockets", "ExtOpenModPluginsBtn",
	                                "ExtOpenGlobalPluginsBtn", "BkAutoEnabled", "BkDeleteBtn", "AbGitHubBtn"}) {
		const auto it = widgetsByName.find(focusWidget);
		CHECK(it != widgetsByName.end());
		CHECK_EQ(it->second.type, std::string("ButtonWidget"));
	}

	const char* checkboxBases[] = {
		"GenAllowGlobalExt", "GenAllowModExt", "GenCrashDumps",  "GenNoDialogs",
		"GenDiagProbes",     "GenShowMpBtn",   "GpGroundSockets", "GpItemLevels",
		"GpStatRanges",      "GpMaxSockets",   "BkAutoEnabled",  "BkIncludeStash",
	};
	for (const char* base : checkboxBases) {
		const auto btnIt = widgetsByName.find(base);
		CHECK(btnIt != widgetsByName.end());
		CHECK_EQ(btnIt->second.type, std::string("ButtonWidget"));

		const std::string checkedName   = std::string(base) + "Checked";
		const std::string uncheckedName = std::string(base) + "Unchecked";
		const auto        checkedIt     = widgetsByName.find(checkedName);
		CHECK(checkedIt != widgetsByName.end());
		CHECK_EQ(checkedIt->second.type, std::string("ImageWidget"));

		if (const auto uncheckedIt = widgetsByName.find(uncheckedName); uncheckedIt != widgetsByName.end()) {
			CHECK_EQ(uncheckedIt->second.type, std::string("ImageWidget"));
		}

		const JsonValue* btnChildren = btnIt->second.node->Find("children");
		CHECK(btnChildren != nullptr && btnChildren->IsArray());
		bool foundCheckedOverlay = false;
		for (const JsonValue& child : btnChildren->AsArray()) {
			const JsonValue* cName = child.Find("name");
			const JsonValue* cType = child.Find("type");
			if (cName != nullptr && cName->IsString() && cName->AsString() == checkedName) {
				CHECK(cType != nullptr && cType->IsString() && cType->AsString() == "ImageWidget");
				foundCheckedOverlay = true;
			}
		}
		CHECK(foundCheckedOverlay);
	}

	CHECK(!buttons.empty());
	for (const LayoutWidgetInfo& btn : buttons) {
		const std::string& btnName = btn.node->Find("name")->AsString();
		CHECK(!btnName.ends_with("Checked"));
		CHECK(!btnName.ends_with("Unchecked"));

		const JsonValue* btnFields = btn.node->Find("fields");
		CHECK(btnFields != nullptr && btnFields->IsObject());
		const JsonValue* focusImg = btnFields->Find("focusIndicatorFilename");
		CHECK(focusImg != nullptr && focusImg->IsString() && !focusImg->AsString().empty());

		const JsonValue* nav = btnFields->Find("navigation");
		CHECK(nav != nullptr && nav->IsObject() && !nav->AsObject().empty());
		for (const char* dir : {"up", "down", "left", "right"}) {
			if (const JsonValue* dirObj = nav->Find(dir); dirObj != nullptr) {
				CHECK(dirObj->IsObject());
				const JsonValue* targetName = dirObj->Find("name");
				CHECK(targetName != nullptr && targetName->IsString() && !targetName->AsString().empty());
				const auto targetIt = widgetsByName.find(targetName->AsString());
				CHECK(targetIt != widgetsByName.end());
				CHECK_EQ(targetIt->second.type, std::string("ButtonWidget"));
			}
		}
	}

	const auto bannerIt = widgetsByName.find("OlStatusBanner");
	CHECK(bannerIt != widgetsByName.end());
	const JsonValue* bannerRect = bannerIt->second.node->Find("fields")->Find("rect");
	CHECK(bannerRect != nullptr && bannerRect->IsObject());
	if (controllerMode) {
		const double bannerBottom = bannerRect->Find("y")->AsNumber() + bannerRect->Find("height")->AsNumber();
		CHECK(bannerBottom < 1788.0);
		CHECK(widgetsByName.find("OlFooterBar") == widgetsByName.end());
		CHECK(widgetsByName.find("OlAcceptButton") == widgetsByName.end());
		CHECK(widgetsByName.find("OlDefaultButton") == widgetsByName.end());
		CHECK(widgetsByName.find("OlCancelButton") == widgetsByName.end());
	} else {
		CHECK(widgetsByName.find("OlFooterBar") != widgetsByName.end());
		for (const char* footerBtn : {"OlAcceptButton", "OlDefaultButton", "OlCancelButton"}) {
			const auto it = widgetsByName.find(footerBtn);
			CHECK(it != widgetsByName.end());
			const JsonValue* btnFields = it->second.node->Find("fields");
			CHECK(btnFields != nullptr && btnFields->IsObject());
			const JsonValue* filename = btnFields->Find("filename");
			const JsonValue* focusImg = btnFields->Find("focusIndicatorFilename");
			CHECK(filename != nullptr && filename->IsString());
			CHECK_EQ(filename->AsString(), std::string("FrontEnd\\HD\\Final\\FrontEnd_ButtonMed"));
			CHECK(focusImg != nullptr && focusImg->IsString());
			CHECK_EQ(focusImg->AsString(), std::string("Controller/HoverImages/FrontEndButtonMed"));
		}
	}
}

void TestSettingsOptionsPanelMessageRouting() {
	using settings_ui::OptionsPanelAction;
	using settings_ui::RouteOptionsPanelMessage;
	using settings_ui::SettingsTab;

	CHECK_EQ(std::string(kSettingsPanelControllerVirtualPath),
	         std::string("data/global/ui/layouts/controller/openloadersettingspanelhd.json"));

	const SettingsTab allTabs[] = {
		SettingsTab::GameCreation, SettingsTab::General, SettingsTab::Gameplay,
		SettingsTab::Extensions,   SettingsTab::Backup,  SettingsTab::About,
	};
	for (SettingsTab tab : allTabs) {
		CHECK_EQ(static_cast<int>(RouteOptionsPanelMessage(false, tab, "OptionsPanelMessage", "AcceptChanges")),
		         static_cast<int>(OptionsPanelAction::None));
		CHECK_EQ(static_cast<int>(RouteOptionsPanelMessage(false, tab, "OptionsPanelMessage", "ResetToDefaults")),
		         static_cast<int>(OptionsPanelAction::None));
	}

	CHECK_EQ(static_cast<int>(
	             RouteOptionsPanelMessage(true, SettingsTab::GameCreation, "OptionsPanelMessage", "AcceptChanges")),
	         static_cast<int>(OptionsPanelAction::None));
	CHECK_EQ(static_cast<int>(
	             RouteOptionsPanelMessage(true, SettingsTab::GameCreation, "OptionsPanelMessage", "ResetToDefaults")),
	         static_cast<int>(OptionsPanelAction::None));

	const SettingsTab openLoaderTabs[] = {
		SettingsTab::General, SettingsTab::Gameplay, SettingsTab::Extensions, SettingsTab::Backup, SettingsTab::About,
	};
	for (SettingsTab tab : openLoaderTabs) {
		CHECK_EQ(static_cast<int>(RouteOptionsPanelMessage(true, tab, "OptionsPanelMessage", "AcceptChanges")),
		         static_cast<int>(OptionsPanelAction::ApplyChanges));
		CHECK_EQ(static_cast<int>(RouteOptionsPanelMessage(true, tab, "OptionsPanelMessage", "ResetToDefaults")),
		         static_cast<int>(OptionsPanelAction::ResetToDefaults));
		CHECK_EQ(static_cast<int>(RouteOptionsPanelMessage(true, tab, "OptionsPanelMessage", "CancelChanges")),
		         static_cast<int>(OptionsPanelAction::None));
		CHECK_EQ(static_cast<int>(RouteOptionsPanelMessage(true, tab, "SettingsPanelMessage", "AcceptChanges")),
		         static_cast<int>(OptionsPanelAction::None));
	}
}

void TestNativeLayoutJson() {
	CHECK(!IsValidJson(""));
	CHECK(!IsValidJson("{"));
	CHECK(!IsValidJson("{\"a\":1,}"));
	CHECK(!IsValidJson("{\"a\":1} trailing"));

	CHECK_EQ(BuildOpenLoaderSettingsPanelJson(), BuildOpenLoaderSettingsPanelJson(false));
	ValidateSettingsPanelLayout(false);
	ValidateSettingsPanelLayout(true);

	const std::string multiplayerJson = BuildOpenLoaderMultiplayerPanelJson();
	CHECK(!multiplayerJson.empty());
	CHECK(IsValidJson(multiplayerJson));
	CHECK(multiplayerJson.find("\"OpenLoaderMultiplayerPanel\"") != std::string::npos);
	CHECK(multiplayerJson.find("FrontEndOptionsBG") != std::string::npos);
	CHECK(multiplayerJson.find("TCP_IP_PanelBG") == std::string::npos);
	CHECK(multiplayerJson.find("MpModeTabs") != std::string::npos);
	CHECK(multiplayerJson.find("PanelManager:OpenPanel:OLMultiplayer:TabHost") != std::string::npos);
	CHECK(multiplayerJson.find("PanelManager:OpenPanel:OLMultiplayer:TabJoin") != std::string::npos);
	CHECK(multiplayerJson.find("MpHostActionBtn") != std::string::npos);
	CHECK(multiplayerJson.find("MpJoinActionBtn") != std::string::npos);
}

void TestHostVirtualResources() {
	const char*       path    = "data/global/ui/layouts/unit_test_virtual_panelhd.json";
	const std::string payload = "{\"type\":\"Panel\",\"name\":\"UnitTestVirtualPanel\"}";
	UnregisterHostVirtualResource(path);

	size_t bytesRead = 123;
	CHECK_EQ(TryReadHostVirtualResource(path, nullptr, 0, &bytesRead), static_cast<int32_t>(OL_ERR_NOT_FOUND));
	CHECK_EQ(bytesRead, size_t {0});

	RegisterHostVirtualResource(path, payload);

	bytesRead = 0;
	CHECK_EQ(TryReadHostVirtualResource(path, nullptr, 0, &bytesRead), static_cast<int32_t>(-8));
	CHECK_EQ(bytesRead, payload.size());

	std::string smallBuf(payload.size() - 1, '\0');
	bytesRead = 0;
	CHECK_EQ(TryReadHostVirtualResource(path, smallBuf.data(), smallBuf.size(), &bytesRead), static_cast<int32_t>(-8));
	CHECK_EQ(bytesRead, payload.size());

	std::string fullBuf(payload.size(), '\0');
	bytesRead = 0;
	CHECK_EQ(TryReadHostVirtualResource("DATA\\Global\\UI\\Layouts\\Unit_Test_Virtual_PanelHD.JSON", fullBuf.data(),
	                                    fullBuf.size(), &bytesRead),
	         static_cast<int32_t>(OL_OK));
	CHECK_EQ(bytesRead, payload.size());
	CHECK_EQ(fullBuf, payload);

	UnregisterHostVirtualResource(path);
	bytesRead = 99;
	CHECK_EQ(TryReadHostVirtualResource(path, fullBuf.data(), fullBuf.size(), &bytesRead),
	         static_cast<int32_t>(OL_ERR_NOT_FOUND));
	CHECK_EQ(bytesRead, size_t {0});
}

void TestWorkerStructuredException() {
	WorkerRegistry    workers;
	std::atomic<int>  reports {0};
	std::atomic<bool> stopOwnerReturned {false};
	std::atomic<bool> reportFinished {false};
	uint64_t          owner = 0;
	std::string       name;
	unsigned long     code  = 0;
	bool              valid = false;
	size_t            stuck = 99;
	workers.onFault = [&](uint64_t faultOwner, const std::string& faultName, const openloader::api::FaultCapture& fault) {
		owner = faultOwner;
		name  = faultName;
		code  = fault.code;
		valid = fault.valid;
		// The host's fault handling stops the owner's workers from this very thread, then keeps running.
		stuck = workers.StopOwner(faultOwner);
		stopOwnerReturned.store(true, std::memory_order_release);
		std::this_thread::sleep_for(std::chrono::milliseconds(30));
		reportFinished.store(true, std::memory_order_release);
		++reports;
	};
	CHECK(workers.Start(7, "raises", [](const StopToken&) { RaiseException(0xE000123A, 0, 0, nullptr); }));
	for (int i = 0; i < 500 && !stopOwnerReturned.load(std::memory_order_acquire); ++i) {
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	CHECK(stopOwnerReturned.load(std::memory_order_acquire));
	// StopAll must join the retiring faulting worker so report() finishes before session teardown.
	CHECK_EQ(workers.StopAll(), size_t {0});
	CHECK(reportFinished.load(std::memory_order_acquire));
	CHECK_EQ(reports.load(), 1);
	CHECK_EQ(owner, uint64_t {7});
	CHECK_EQ(name, std::string("raises"));
	CHECK_EQ(code, 0xE000123Aul);
	CHECK(valid);
	CHECK_EQ(stuck, size_t {0});
	CHECK_EQ(workers.Count(), size_t {0});

	// A C++ exception is not a fault.
	WorkerRegistry   cppWorkers;
	std::atomic<int> cppReports {0};
	cppWorkers.onFault = [&](uint64_t, const std::string&, const openloader::api::FaultCapture&) { ++cppReports; };
	CHECK(cppWorkers.Start(8, "throws", [](const StopToken&) { throw std::runtime_error("boom"); }));
	CHECK_EQ(cppWorkers.StopAll(), size_t {0});
	CHECK_EQ(cppReports.load(), 0);
}

}

int main() {
	TestPluginIds();
	TestLoadOrderValidation();
	TestLoadOrderToml();
	TestModLoaderToml();
	TestGlobalLoaderToml();
	TestLaunchScope();
	TestStartupSettings();
	TestStartupSettingsGlobalToml();
	TestStartupSettingsBuildMetadata();
	TestStartupSettingsLeavesExistingLoaderUntouched();
	TestStartupSettingsMalformedGlobalToml();
	TestStartupSettingsMissingModFolder();
	TestStartupSettingsUnicodePaths();
	TestHostSettings();
	TestHostSettingsExplicitKeys();
	TestHostSettingsDevTools();
	TestResolveSessionPolicy();
	TestHostSettingsRender();
	TestSettingsDraftBackup();
	TestSettingsDraftMultiplayerButton();
	TestMultiplayerUiHelpers();
	TestD2rWidgetRectConversion();
	TestSettingsPanelStateMachine();
	TestModInfoJson();
	TestCrashDumpGate();
	TestCoreRenderAudio();
	TestSelection();
	TestScopedOrderPlugins();
	TestValidatePluginInfo();
	TestOwnerRegistry();
	TestServiceRegistry();
	TestServiceRegistryMultiVersion();
	TestUnloadOrder();
	TestConsoleRegistration();
	TestLogConsoleBackend();
	TestScopes();
	TestEnumerationJoinAndOrder();
	TestApiTable();
	TestNativeLayoutJson();
	TestSettingsOptionsPanelMessageRouting();
	TestHostVirtualResources();
	TestWorkerStructuredException();
	std::puts("ol_core unit tests passed");
	return 0;
}
