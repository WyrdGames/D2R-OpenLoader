#include <openloader/core/console.h>
#include <openloader/core/core.h>
#include <openloader/core/crash_dump.h>
#include <openloader/core/discovery.h>
#include <openloader/core/load_order.h>
#include <openloader/core/manifest.h>
#include <openloader/core/owners.h>
#include <openloader/core/plugin_id.h>
#include <openloader/core/services.h>

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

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

	// A cycle appends the rest unchanged.
	order = OrderOwnersForUnload(reverse, {{keys[3], keys[2]}, {keys[2], keys[3]}});
	CHECK(order == (std::vector<OwnerKey> {keys[1], keys[0], keys[3], keys[2]}));

	// Consumers outside the list do not block.
	D2RL::PluginContext outside {};
	order = OrderOwnersForUnload(reverse, {{OwnerKey {&outside, 9}, keys[3]}});
	CHECK(order == reverse);
}

D2RL::ConsoleCommandResult __cdecl NoopCommand(D2R::Game::Client*, const D2RL::ConsoleCommandContext*, void*) noexcept {
	return D2RL::ConsoleCommandResult::Handled;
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

}

// Counters for the injected dump pieces.
int           g_writeCalls = 0;
int           g_endCalls   = 0;
unsigned long g_writerThread = 0;
std::atomic<bool> g_releaseWriter {false};
unsigned      g_driveType = kDriveTypeFixed;

bool CountingWriter(void*) {
	++g_writeCalls;
	return true;
}

bool FailingWriter(void*) {
	++g_writeCalls;
	return false;
}

bool ThreadRecordingWriter(void*) {
	g_writerThread = GetCurrentThreadId();
	return true;
}

// Blocks until released, then reports failure so the late file is removed.
bool HangingWriter(void*) {
	++g_writeCalls;
	while (!g_releaseWriter.load()) {
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	return false;
}

void CountEnd() {
	++g_endCalls;
}

unsigned ProbedDriveType(const wchar_t*) {
	return g_driveType;
}

void ResetDumpCounters() {
	g_writeCalls    = 0;
	g_endCalls      = 0;
	g_writerThread  = 0;
	g_releaseWriter = false;
	g_driveType     = kDriveTypeFixed;
}

CrashDumpOptions TestDumpOptions(const std::filesystem::path& directory, DumpWriter writer) {
	CrashDumpOptions options;
	options.directory  = directory;
	options.timeout    = std::chrono::milliseconds(2000);
	options.driveType  = &ProbedDriveType;
	options.writeDump  = writer;
	options.endProcess = &CountEnd;
	return options;
}

std::filesystem::path FreshDumpDirectory() {
	const auto dir = std::filesystem::temp_directory_path() / L"ol_crash_dump_test";
	std::error_code ignored;
	std::filesystem::remove_all(dir, ignored);
	return dir;
}

bool RunningUnderWine() {
	return GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;
}

// The real dump is written to disk, and nothing else; ending the process is left to the caller.
void TestLocalCrashDump() {
	if (RunningUnderWine()) {
		std::puts("skipped under wine: its dbghelp asserts while writing a minidump of this test image");
		return;
	}
	const auto dir = FreshDumpDirectory();
	CrashDumpOptions options;
	options.directory = dir / L"nested";
	options.timeout   = std::chrono::minutes(1);
	const auto file   = WriteLocalCrashDump(options);
	CHECK(!file.empty());
	CHECK(file.parent_path() == dir / L"nested");
	CHECK(file.extension() == L".dmp");
	CHECK(std::filesystem::exists(file));
	CHECK(std::filesystem::file_size(file) > 0);
	std::error_code ignored;
	std::filesystem::remove_all(dir, ignored);
}

// The folder is a fixed local per-user one; nothing a config or plugin directory can name.
void TestCrashDumpDirectory() {
	const auto folder = DefaultCrashDumpDirectory();
	CHECK(!folder.empty());
	CHECK(folder.filename() == L"crashdumps");
	CHECK(folder.parent_path().filename() == L"OpenLoader");
	CHECK(IsLocalDumpDirectory(folder));
}

// UNC, device, relative and non-fixed drives are refused: no dump is attempted and the process still ends.
void TestCrashDumpRefusesRemote() {
	for (const wchar_t* path : {L"\\\\server\\share\\dumps", L"//server/share/dumps", L"\\\\?\\UNC\\server\\share\\dumps",
	                            L"\\\\?\\C:\\dumps", L"\\\\.\\C:\\dumps", L"dumps", L"C:dumps", L"\\dumps"}) {
		CHECK(!IsLocalDumpDirectory(path));
		ResetDumpCounters();
		CHECK(WriteLocalCrashDump(TestDumpOptions(path, &CountingWriter)).empty());
		CHECK_EQ(g_writeCalls, 0);
	}
	for (const unsigned type : {0u, 1u, 2u, 4u, 5u, 6u}) {
		ResetDumpCounters();
		g_driveType = type;
		const auto dir = FreshDumpDirectory();
		CHECK(!IsLocalDumpDirectory(dir, &ProbedDriveType));
		EndProcessWithLocalCrashDump(TestDumpOptions(dir, &CountingWriter));
		CHECK_EQ(g_writeCalls, 0);
		CHECK_EQ(g_endCalls, 1);
		CHECK(!std::filesystem::exists(dir));
	}
	ResetDumpCounters();
	CHECK(IsLocalDumpDirectory(FreshDumpDirectory(), &ProbedDriveType));
}

// A folder that cannot be created, or a writer that fails, still ends the process and leaves no file.
void TestCrashDumpUnwritableStillExits() {
	const auto dir = FreshDumpDirectory();
	std::error_code ignored;
	std::filesystem::create_directories(dir, ignored);
	const auto blocker = dir / L"not_a_folder";
	{
		std::ofstream out(blocker, std::ios::binary);
		out << "x";
	}
	ResetDumpCounters();
	EndProcessWithLocalCrashDump(TestDumpOptions(blocker / L"under", &CountingWriter));
	CHECK_EQ(g_writeCalls, 0);
	CHECK_EQ(g_endCalls, 1);

	ResetDumpCounters();
	const auto failing = dir / L"failing";
	CHECK(WriteLocalCrashDump(TestDumpOptions(failing, &FailingWriter)).empty());
	CHECK_EQ(g_writeCalls, 1);
	CHECK(std::filesystem::is_empty(failing));
	ResetDumpCounters();
	EndProcessWithLocalCrashDump(TestDumpOptions(failing, &FailingWriter));
	CHECK_EQ(g_endCalls, 1);
	std::filesystem::remove_all(dir, ignored);
}

// The dump never runs on the faulting thread, and a normal dump ends the process once.
void TestCrashDumpRunsOnHelperThread() {
	const auto dir = FreshDumpDirectory();
	ResetDumpCounters();
	EndProcessWithLocalCrashDump(TestDumpOptions(dir, &ThreadRecordingWriter));
	CHECK(g_writerThread != 0);
	CHECK(g_writerThread != GetCurrentThreadId());
	CHECK_EQ(g_endCalls, 1);
	std::error_code ignored;
	std::filesystem::remove_all(dir, ignored);
}

// A dump that never finishes costs only the timeout: the process still ends.
void TestCrashDumpTimeoutStillExits() {
	const auto dir = FreshDumpDirectory();
	ResetDumpCounters();
	CrashDumpOptions options = TestDumpOptions(dir, &HangingWriter);
	options.timeout          = std::chrono::milliseconds(150);
	const auto started       = std::chrono::steady_clock::now();
	EndProcessWithLocalCrashDump(options);
	const auto elapsed = std::chrono::steady_clock::now() - started;
	CHECK_EQ(g_endCalls, 1);
	CHECK_EQ(g_writeCalls, 1);
	CHECK(elapsed >= std::chrono::milliseconds(140));
	CHECK(elapsed < std::chrono::milliseconds(1500));
	g_releaseWriter = true;
	std::this_thread::sleep_for(std::chrono::milliseconds(100));
	std::error_code ignored;
	std::filesystem::remove_all(dir, ignored);
}

// A path component that the probe reports as a link or junction; the rest is the real file system.
const wchar_t* g_linkName = nullptr;
// What the final-path probe reports for the opened dump file; empty makes it fail.
std::wstring g_finalPath;
bool         g_blockProbe = false; // the attribute probe or the directory creator blocks until released

unsigned long LinkingAttributes(const wchar_t* path) {
	if (g_blockProbe) {
		while (!g_releaseWriter.load()) {
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		return kAttributeInvalid;
	}
	const std::filesystem::path p(path);
	if (g_linkName != nullptr && p.filename() == g_linkName) {
		return kAttributeDirectory | kAttributeReparsePoint;
	}
	return GetFileAttributesW(path);
}

bool BlockingCreateDirectory(const wchar_t*) {
	while (!g_releaseWriter.load()) {
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	return false;
}

bool FakeFinalPath(void*, std::wstring& out) {
	if (g_finalPath.empty()) {
		return false;
	}
	out = g_finalPath;
	return true;
}

// Fixed except drive D, so a final path on D: reads as a non-local volume.
unsigned DriveDIsRemovable(const wchar_t* root) {
	return root[0] == L'D' ? 2u : kDriveTypeFixed;
}

bool AnyDumpFiles(const std::filesystem::path& dir) {
	std::error_code ec;
	if (!std::filesystem::exists(dir, ec)) {
		return false;
	}
	for (const auto& entry : std::filesystem::recursive_directory_iterator(dir, ec)) {
		if (entry.path().extension() == L".dmp") {
			return true;
		}
	}
	return false;
}

// A link or junction anywhere in the folder's path refuses the dump before any file is created.
void TestCrashDumpRefusesLinkedFolder() {
	for (const wchar_t* name : {L"link", L"crashdumps"}) {
		const auto dir = FreshDumpDirectory();
		ResetDumpCounters();
		g_linkName = name;
		CrashDumpOptions options = TestDumpOptions(dir / L"link" / L"crashdumps", &CountingWriter);
		options.attributes       = &LinkingAttributes;
		EndProcessWithLocalCrashDump(options);
		g_linkName = nullptr;
		CHECK_EQ(g_writeCalls, 0);
		CHECK_EQ(g_endCalls, 1);
		CHECK(!AnyDumpFiles(dir));
		std::error_code ignored;
		std::filesystem::remove_all(dir, ignored);
	}
	// Without a link the same folder works.
	const auto dir = FreshDumpDirectory();
	ResetDumpCounters();
	CrashDumpOptions options = TestDumpOptions(dir / L"link" / L"crashdumps", &CountingWriter);
	options.attributes       = &LinkingAttributes;
	options.finalPath        = &FakeFinalPath;
	g_finalPath              = L"\\\\?\\C:\\dumps\\x.dmp";
	CHECK(!WriteLocalCrashDump(options).empty());
	CHECK_EQ(g_writeCalls, 1);
	std::error_code ignored;
	std::filesystem::remove_all(dir, ignored);
}

// Where the opened file really is decides: a UNC, volume, non-fixed or unknown final path deletes the file unwritten.
void TestCrashDumpRefusesRedirectedFile() {
	CHECK(IsLocalFinalPath(L"\\\\?\\C:\\dumps\\x.dmp"));
	for (const wchar_t* path : {L"\\\\?\\UNC\\server\\share\\x.dmp", L"\\\\?\\Volume{12345678-1234-1234-1234-123456789abc}\\x.dmp",
	                            L"\\\\.\\C:\\x.dmp", L"C:\\x.dmp", L"\\\\server\\share\\x.dmp", L"\\\\?\\C:", L""}) {
		CHECK(!IsLocalFinalPath(path));
	}
	CHECK(!IsLocalFinalPath(L"\\\\?\\D:\\x.dmp", &DriveDIsRemovable));
	CHECK(IsLocalFinalPath(L"\\\\?\\E:\\x.dmp", &DriveDIsRemovable));

	struct Case {
		const wchar_t* finalPath;
		bool           refused;
	};
	for (const Case& c : {Case {L"\\\\?\\UNC\\server\\share\\dumps\\x.dmp", true}, Case {L"\\\\?\\D:\\dumps\\x.dmp", true},
	                      Case {L"\\\\?\\Volume{12345678-1234-1234-1234-123456789abc}\\x.dmp", true}, Case {L"", true},
	                      Case {L"\\\\?\\C:\\dumps\\x.dmp", false}}) {
		const auto dir = FreshDumpDirectory();
		ResetDumpCounters();
		CrashDumpOptions options = TestDumpOptions(dir, &CountingWriter);
		options.finalPath        = &FakeFinalPath;
		options.driveType        = &DriveDIsRemovable;
		g_finalPath              = c.finalPath;
		EndProcessWithLocalCrashDump(options);
		CHECK_EQ(g_endCalls, 1);
		CHECK_EQ(g_writeCalls, c.refused ? 0 : 1);
		// A refused file is closed and removed: nothing is left in the folder.
		CHECK_EQ(AnyDumpFiles(dir), !c.refused);
		std::error_code ignored;
		std::filesystem::remove_all(dir, ignored);
	}
	g_finalPath.clear();
}

// Folder work that blocks cannot keep the process alive: the wait covers it and the process still ends.
void TestCrashDumpBlockedFolderStillExits() {
	for (const bool blockCreate : {true, false}) {
		const auto dir = FreshDumpDirectory();
		ResetDumpCounters();
		CrashDumpOptions options = TestDumpOptions(dir / L"deeper", &CountingWriter);
		if (blockCreate) {
			options.createDirectory = &BlockingCreateDirectory;
		} else {
			options.attributes = &LinkingAttributes;
			g_blockProbe       = true;
		}
		options.timeout          = std::chrono::milliseconds(150);
		const auto started       = std::chrono::steady_clock::now();
		EndProcessWithLocalCrashDump(options);
		const auto elapsed = std::chrono::steady_clock::now() - started;
		CHECK_EQ(g_endCalls, 1);
		CHECK_EQ(g_writeCalls, 0);
		CHECK(elapsed >= std::chrono::milliseconds(140));
		CHECK(elapsed < std::chrono::milliseconds(1500));
		g_releaseWriter = true;
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
		g_blockProbe = false;
		// The late helper finds the caller gone and writes nothing.
		CHECK_EQ(g_writeCalls, 0);
		CHECK(!AnyDumpFiles(dir));
		std::error_code ignored;
		std::filesystem::remove_all(dir, ignored);
	}
}

int main() {
	TestPluginIds();
	TestLoadOrderValidation();
	TestLoadOrderToml();
	TestSelection();
	TestValidatePluginInfo();
	TestOwnerRegistry();
	TestServiceRegistry();
	TestUnloadOrder();
	TestConsoleRegistration();
	TestScopes();
	TestEnumerationJoinAndOrder();
	TestApiTable();
	TestLocalCrashDump();
	TestCrashDumpDirectory();
	TestCrashDumpRefusesRemote();
	TestCrashDumpUnwritableStillExits();
	TestCrashDumpRunsOnHelperThread();
	TestCrashDumpTimeoutStillExits();
	TestCrashDumpRefusesLinkedFolder();
	TestCrashDumpRefusesRedirectedFile();
	TestCrashDumpBlockedFolderStillExits();
	std::puts("ol_core unit tests passed");
	return 0;
}
