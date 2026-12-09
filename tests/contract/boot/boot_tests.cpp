// Contract tests of core/boot: settings, the stable log lines [SP-06], the ready signal [SP-01] and no_dialogs [SP-04].

#include "support/helpers.hpp"

#include <openloader_boot/fs_utf8.hpp>
#include <openloader_boot/log_lines.hpp>
#include <openloader_boot/settings.hpp>

#include <chrono>
#include <future>
#include <thread>

using namespace contract;
using namespace openloader;
using boot::ConfigStatus;
using boot::Settings;

namespace {

using SiteFn = uint64_t(__cdecl*)(uint64_t, uint64_t, uint64_t, uint64_t);

void reset() {
    resetDoubles();
    SetEnvironmentVariableA("OPENLOADER_NO_DIALOGS", nullptr);
}

std::string quoted(const std::string& path) { return "'" + path + "'"; }

// The host log lines (message text only), in order.
std::vector<std::string> messages() {
    std::vector<std::string> out;
    for (const std::string& e : events().all()) {
        if (e.rfind("log:", 0) == 0) out.push_back(e.substr(4));
    }
    return out;
}

int countLines(const std::string& prefix) { return events().count("log:" + prefix); }

// ---- settings ----

void settingsDefaults() {
    Settings s;
    const auto report = boot::parseSettings("", s);
    CHECK(report.status == ConfigStatus::Loaded);
    CHECK(report.problems.empty());
    CHECK_EQ(s.minLogLevel, OL_LOG_INFO);
    CHECK(s.enableHooks);
    CHECK(!s.noDialogs);
    CHECK(s.attachHooks.empty() && s.dialogSites.empty() && s.readyFile.empty());
    CHECK(!s.probes);
    CHECK_EQ(s.dialogResult, 0ull);
}

void settingsKeys() {
    Settings s;
    const auto report = boot::parseSettings(
        "[core]\nlog_level = \"debug\"\nenable_hooks = false\nno_dialogs = true\n"
        "[boot]\nattach_hooks = [\"a\", \"b\"]\ndialog_sites = [\"d\"]\ndialog_result = 5\nready_file = \"ready.txt\"\n"
        "[diagnostics]\nprobes = true\n[unknown]\nkey = 1\n",
        s);
    CHECK(report.status == ConfigStatus::Loaded);
    CHECK(report.problems.empty());
    CHECK_EQ(s.minLogLevel, OL_LOG_DEBUG);
    CHECK(!s.enableHooks);
    CHECK(s.noDialogs);
    CHECK(s.noDialogsSource == boot::NoDialogsSource::Config);
    CHECK_EQ(s.attachHooks.size(), 2u);
    CHECK_EQ(s.dialogSites.size(), 1u);
    CHECK_EQ(s.dialogResult, 5ull);
    CHECK_EQ(s.readyFile, std::string("ready.txt"));
    CHECK(s.probes);
}

void settingsInvalidValuesKeepDefaults() {
    Settings s;
    const auto report = boot::parseSettings("[core]\nlog_level = 7\nno_dialogs = \"yes\"\nenable_hooks = \"no\"\n[boot]\nattach_hooks = \"x\"\n", s);
    CHECK(report.status == ConfigStatus::Loaded);
    CHECK_EQ(report.problems.size(), 4u);
    for (const char* key : {"log_level", "no_dialogs", "enable_hooks", "attach_hooks"}) {
        bool found = false;
        for (const std::string& problem : report.problems) found = found || problem.find(key) != std::string::npos;
        CHECK(found);
    }
    CHECK_EQ(s.minLogLevel, OL_LOG_INFO);
    CHECK(!s.noDialogs && s.enableHooks && s.attachHooks.empty());

    Settings broken;
    CHECK(boot::parseSettings("[core\nlog_level =", broken).status == ConfigStatus::Error);
    CHECK(!broken.noDialogs);

    Settings tooMany;
    std::string many = "[boot]\nattach_hooks = [";
    for (int i = 0; i < 9; ++i) many += (i ? ",\"s" : "\"s") + std::to_string(i) + "\"";
    many += "]\n";
    const auto report2 = boot::parseSettings(many, tooMany);
    CHECK(!report2.problems.empty());
    CHECK(tooMany.attachHooks.size() <= Settings::kMaxHookSites);
}

void settingsEnvironmentOnlyTurnsOn() {
    Settings on;
    boot::applyEnvironment(on, "1");
    CHECK(on.noDialogs && on.noDialogsSource == boot::NoDialogsSource::Environment);

    Settings off;
    (void)boot::parseSettings("[core]\nno_dialogs = true\n", off);
    boot::applyEnvironment(off, "0");
    CHECK(off.noDialogs && off.noDialogsSource == boot::NoDialogsSource::Config); // the environment never turns it off

    Settings unset;
    boot::applyEnvironment(unset, "");
    CHECK(!unset.noDialogs);
}

void loadSettingsMissingFile() {
    Settings s;
    CHECK(boot::loadSettings("definitely/not/here.toml", s).status == ConfigStatus::Missing);
    CHECK(boot::loadSettings("", s).status == ConfigStatus::None);
    char dir[MAX_PATH]{};
    GetTempPathA(MAX_PATH, dir);
    const std::string path = std::string(dir) + "ol-contract-utf8-\xC3\xA9.toml"; // UTF-8 "é": written and read through the wide API
    CHECK(boot::writeFileUtf8(path, "[core]\nlog_level = \"warn\"\n"));
    CHECK(boot::loadSettings(path, s).status == ConfigStatus::Loaded);
    CHECK_EQ(s.minLogLevel, OL_LOG_WARN);
}

// ---- log lines [SP-06] ----

void lineGrammar() {
    using boot::lines::Line;
    CHECK_EQ(Line("OL-X").str(), std::string("OL-X"));
    CHECK_EQ(Line("OL-X").word("ok").kv("a", "b").str(), std::string("OL-X ok a=b"));
    CHECK_EQ(Line("OL-X").kv("n", uint64_t{18446744073709551615ull}).str(), std::string("OL-X n=18446744073709551615"));
    CHECK_EQ(Line("OL-X").kv("n", int64_t{-5}).kv("m", int32_t{-1}).kv("u", uint32_t{7}).str(), std::string("OL-X n=-5 m=-1 u=7"));
    CHECK_EQ(Line("OL-X").flag("f", true).flag("g", false).str(), std::string("OL-X f=yes g=no"));
    CHECK_EQ(Line("OL-X").kv("p", "C:\\a b\\c").str(), std::string("OL-X p=\"C:\\\\a b\\\\c\""));
    CHECK_EQ(Line("OL-X").kv("q", "say \"hi\"\n").str(), std::string("OL-X q=\"say \\\"hi\\\"\\n\""));
    CHECK_EQ(Line("OL-X").kv("e", "").str(), std::string("OL-X e=\"\""));
    CHECK_EQ(Line("OL-X").kv("v", "a/b_c-1.2:3+4").str(), std::string("OL-X v=a/b_c-1.2:3+4")); // bare charset
    CHECK_EQ(boot::lines::decimal(0), std::string("0"));
}

void goldenAttachSequence() {
    FakeHost host;
    host.configPath = tempFile("golden.toml", "[core]\nlog_level = \"info\"\n[boot]\nattach_hooks = [\"site_a\"]\n");
    CHECK_EQ(host.attach(), OL_OK);
    const std::string core = OPENLOADER_CORE_VERSION;
    const std::vector<std::string> expected = {
        "OL-BOOT stage=1 core=" + core + " iface=1 image=fakegame-test-x64 info_size=" + std::to_string(sizeof(ol_host_attach_info)) +
            " services_size=" + std::to_string(sizeof(ol_host_services)) + " log=yes post=yes vfs=yes",
        "OL-CONFIG status=loaded path=" + boot::lines::quoteValue(host.configPath) + " log_level=info",
        "OL-MANIFEST state=verified sites=4",
        "OL-ATTACH-HOOK site=site_a kind=counter link=1",
        "OL-READY core=" + core + " iface=1 image=fakegame-test-x64 manifest=verified hooks=1 plugins=0 no_dialogs=no dialog_hooks=0",
    };
    const std::vector<std::string> actual = messages();
    CHECK_EQ(actual.size(), expected.size());
    for (size_t i = 0; i < expected.size(); ++i) {
        CHECK_EQ(actual[i], expected[i]);
    }
    events().clear();
    CHECK_EQ(ol_host_detach(), OL_OK);
    const std::vector<std::string> tail = messages();
    CHECK_EQ(tail.size(), 2u);
    CHECK_EQ(tail[0], std::string("OL-SHUTDOWN"));
    CHECK_EQ(tail[1], std::string("OL-DETACHED hooks_removed=1"));
}

void logLevelFilter() {
    FakeHost host;
    host.configPath = tempFile("warn.toml", "[core]\nlog_level = \"warn\"\n");
    CHECK_EQ(host.attach(), OL_OK);
    CHECK_EQ(countLines("OL-READY"), 0); // info lines are filtered
    capturedServices()->log(OL_LOG_INFO, "t", "info-line");
    capturedServices()->log(OL_LOG_WARN, "t", "warn-line");
    capturedServices()->log(OL_LOG_ERROR, "t", "error-line");
    CHECK_EQ(events().count("log:info-line"), 0);
    CHECK_EQ(events().count("log:warn-line"), 1);
    CHECK_EQ(events().count("log:error-line"), 1);
}

void configProblemsAreLogged() {
    FakeHost host;
    host.configPath = tempFile("bad.toml", "[core]\nlog_level = 7\n");
    CHECK_EQ(host.attach(), OL_OK);
    CHECK_EQ(countLines("OL-CONFIG status=loaded"), 1);
    CHECK_EQ(countLines("OL-CONFIG-PROBLEM"), 1);
    CHECK_EQ(countLines("OL-READY"), 1);
}

void missingConfigIsNotFatal() {
    FakeHost host;
    host.configPath = "no-such-dir/OpenLoader.toml";
    CHECK_EQ(host.attach(), OL_OK);
    CHECK_EQ(countLines("OL-CONFIG status=missing"), 1);
    CHECK_EQ(countLines("OL-READY"), 1);
}

// ---- ready signal [SP-01] ----

void readyOncePerSession() {
    FakeHost host;
    CHECK_EQ(host.attach(), OL_OK);
    host.callbacks.onFrame(0);
    host.callbacks.onGameCreate(1);
    CHECK_EQ(countLines("OL-READY"), 1);
    CHECK(ordered("plugins.loadAll", "log:OL-READY"));
    CHECK_EQ(ol_host_detach(), OL_OK);
    events().clear();
    CHECK_EQ(host.attach(), OL_OK); // a new session signals again
    CHECK_EQ(countLines("OL-READY"), 1);
}

void readyAfterRefusedManifest() {
    FakeHost host;
    cfg().manifestState = internal::ManifestState::Refused;
    CHECK_EQ(host.attach(), OL_OK);
    CHECK_EQ(countLines("OL-READY"), 1);
    CHECK(events().find("log:OL-READY core=") >= 0);
    CHECK(events().first("log:OL-READY").find("manifest=refused hooks=0") != std::string::npos);
    CHECK_EQ(countLines("OL-MANIFEST state=refused"), 1);
}

void readyFileWrittenAndRemoved() {
    const std::string path = tempFile("ready.flag", "stale");
    DeleteFileA(path.c_str());
    FakeHost host;
    host.configPath = tempFile("ready.toml", "[boot]\nready_file = " + quoted(path) + "\n");
    CHECK_EQ(host.attach(), OL_OK);
    CHECK(GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES);
    CHECK_EQ(countLines("OL-READY-FILE status=written"), 1);
    CHECK(ordered("log:OL-READY core=", "log:OL-READY-FILE"));
    CHECK_EQ(ol_host_detach(), OL_OK);
    CHECK(GetFileAttributesA(path.c_str()) == INVALID_FILE_ATTRIBUTES);
}

void readyFileFailureIsNotFatal() {
    FakeHost host;
    host.configPath = tempFile("ready2.toml", "[boot]\nready_file = 'no-such-dir/x/ready.flag'\n");
    CHECK_EQ(host.attach(), OL_OK);
    CHECK_EQ(countLines("OL-READY-FILE status=failed"), 1);
    CHECK_EQ(countLines("OL-READY core="), 1);
}

void readyNeverBlocksWithoutServices() {
    FakeHost host;
    host.refresh();
    host.services.logSink = nullptr;
    host.services.postToGameThread = nullptr;
    host.services.vfsRead = nullptr;
    CHECK_EQ(ol_host_attach(&host.info, &host.services, &host.callbacks), OL_OK);
    CHECK_EQ(host.logCalls.load(), 0);
}

// ---- no_dialogs [SP-04] ----

uint64_t g_nextCalls = 0;
uint64_t __cdecl recordNext(uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
    ++g_nextCalls;
    return a + b + c + d;
}

const HookCall& onlyHook() {
    CHECK_EQ(hookCalls().size(), 1u);
    return hookCalls()[0];
}

void noDialogsReplacesAndReturnsConfiguredResult() {
    FakeHost host;
    host.configPath = tempFile("nd.toml", "[core]\nno_dialogs = true\n[boot]\ndialog_sites = [\"site_b\"]\ndialog_result = 7\n");
    g_nextCalls = 0;
    CHECK_EQ(host.attach(), OL_OK);
    const HookCall& hook = onlyHook();
    CHECK(hook.placement == internal::HookPlacement::Replace);
    CHECK_EQ(hook.site, std::string("site_b"));
    CHECK_EQ(countLines("OL-NO-DIALOGS state=on source=config sites=1"), 1);
    CHECK(events().first("log:OL-READY core=").find("no_dialogs=yes") != std::string::npos);
    CHECK(events().first("log:OL-READY core=").find("dialog_hooks=1") != std::string::npos);
    *hook.next = reinterpret_cast<void*>(&recordNext);
    // The detour stands in for a modal dialog call: it returns at once, never calls the original.
    auto future = std::async(std::launch::async, [&] { return reinterpret_cast<SiteFn>(hook.detour)(1, 2, 3, 4); });
    CHECK(future.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
    CHECK_EQ(future.get(), 7ull);
    CHECK_EQ(g_nextCalls, 0ull);
    CHECK_EQ(countLines("OL-DIALOG-SUPPRESSED site=site_b count=1"), 1);
    (void)reinterpret_cast<SiteFn>(hook.detour)(0, 0, 0, 0);
    CHECK_EQ(countLines("OL-DIALOG-SUPPRESSED site=site_b count=2"), 1);
}

void noDialogsOffInstallsNothing() {
    FakeHost host;
    host.configPath = tempFile("nd-off.toml", "[boot]\ndialog_sites = [\"site_b\"]\n");
    CHECK_EQ(host.attach(), OL_OK);
    CHECK_EQ(hookCalls().size(), 0u);
    CHECK_EQ(countLines("OL-NO-DIALOGS"), 0);
    CHECK(events().first("log:OL-READY core=").find("no_dialogs=no dialog_hooks=0") != std::string::npos);
}

void noDialogsFromEnvironment() {
    SetEnvironmentVariableA("OPENLOADER_NO_DIALOGS", "1");
    FakeHost host;
    host.configPath = tempFile("nd-env.toml", "[boot]\ndialog_sites = [\"site_a\"]\n");
    CHECK_EQ(host.attach(), OL_OK);
    CHECK_EQ(hookCalls().size(), 1u);
    CHECK_EQ(countLines("OL-NO-DIALOGS state=on source=env sites=1"), 1);
}

void noDialogsNeverBlocksAttach() {
    // An unknown dialog site or a refused manifest must not fail or stall the attach.
    FakeHost host;
    host.configPath = tempFile("nd-unknown.toml", "[core]\nno_dialogs = true\n[boot]\ndialog_sites = [\"nope\"]\n");
    cfg().installStatus = internal::HookStatus::UnknownSite;
    auto future = std::async(std::launch::async, [&] { return host.attach(); });
    CHECK(future.wait_for(std::chrono::seconds(10)) == std::future_status::ready);
    CHECK_EQ(future.get(), OL_OK);
    CHECK_EQ(countLines("OL-ATTACH-HOOK-FAILED site=nope kind=dialog"), 1);
    CHECK_EQ(countLines("OL-READY core="), 1);
}

// ---- diagnostic hooks, probes and hooks disabled ----

void counterHookForwardsAndCounts() {
    FakeHost host;
    host.configPath = tempFile("counter.toml", "[boot]\nattach_hooks = [\"site_a\"]\n");
    g_nextCalls = 0;
    CHECK_EQ(host.attach(), OL_OK);
    const HookCall& hook = onlyHook();
    CHECK(hook.placement == internal::HookPlacement::Before);
    *hook.next = reinterpret_cast<void*>(&recordNext);
    CHECK_EQ(reinterpret_cast<SiteFn>(hook.detour)(1, 2, 3, 4), 10ull);
    CHECK_EQ(reinterpret_cast<SiteFn>(hook.detour)(5, 6, 7, 8), 26ull);
    CHECK_EQ(g_nextCalls, 2ull);
    CHECK_EQ(readStats().hookHitCount, 2ull);
    CHECK_EQ(readStats().hooksInstalled, 1u);
}

void probesRunOnce() {
    FakeHost host;
    host.configPath = tempFile("probes.toml", "[diagnostics]\nprobes = true\n");
    CHECK_EQ(host.attach(), OL_OK);
    host.callbacks.onFrame(0);
    host.callbacks.onFrame(1);
    CHECK_EQ(host.posted.size(), 1u);
    host.runPosted();
    host.callbacks.onGameCreate(1);
    host.callbacks.onGameCreate(2);
    const ol_host_stats stats = readStats();
    CHECK_EQ(stats.postedTasks, 1u);
    CHECK_EQ(stats.vfsProbes, 1u);
}

void probesOffByDefault() {
    FakeHost host;
    CHECK_EQ(host.attach(), OL_OK);
    host.callbacks.onFrame(0);
    host.callbacks.onGameCreate(1);
    CHECK_EQ(host.posted.size(), 0u);
    CHECK_EQ(readStats().vfsProbes, 0u);
}

void hooksDisabledInstallsNothing() {
    FakeHost host;
    host.configPath = tempFile("nohooks.toml", "[core]\nenable_hooks = false\n[boot]\nattach_hooks = [\"site_a\"]\n");
    CHECK_EQ(host.attach(), OL_OK);
    CHECK_EQ(hookCalls().size(), 0u);
    CHECK_EQ(countLines("OL-HOOKS-DISABLED source=config"), 1);
    CHECK_EQ(countLines("OL-READY core="), 1);
}

} // namespace

int main(int argc, char** argv) {
    const std::vector<Case> cases = {
        {"settings_defaults", settingsDefaults},
        {"settings_keys", settingsKeys},
        {"settings_invalid_values_keep_defaults", settingsInvalidValuesKeepDefaults},
        {"settings_environment_only_turns_on", settingsEnvironmentOnlyTurnsOn},
        {"load_settings_missing_file", loadSettingsMissingFile},
        {"line_grammar", lineGrammar},
        {"golden_attach_sequence", goldenAttachSequence},
        {"log_level_filter", logLevelFilter},
        {"config_problems_are_logged", configProblemsAreLogged},
        {"missing_config_is_not_fatal", missingConfigIsNotFatal},
        {"ready_once_per_session", readyOncePerSession},
        {"ready_after_refused_manifest", readyAfterRefusedManifest},
        {"ready_file_written_and_removed", readyFileWrittenAndRemoved},
        {"ready_file_failure_is_not_fatal", readyFileFailureIsNotFatal},
        {"ready_never_blocks_without_services", readyNeverBlocksWithoutServices},
        {"no_dialogs_replaces_and_returns_configured_result", noDialogsReplacesAndReturnsConfiguredResult},
        {"no_dialogs_off_installs_nothing", noDialogsOffInstallsNothing},
        {"no_dialogs_from_environment", noDialogsFromEnvironment},
        {"no_dialogs_never_blocks_attach", noDialogsNeverBlocksAttach},
        {"counter_hook_forwards_and_counts", counterHookForwardsAndCounts},
        {"probes_run_once", probesRunOnce},
        {"probes_off_by_default", probesOffByDefault},
        {"hooks_disabled_installs_nothing", hooksDisabledInstallsNothing},
    };
    return runAll(cases, argc, argv, reset);
}
