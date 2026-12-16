// PRIVATE. Checks host/launch/launch_util.hpp: argument quoting, UTF-8 paths, preflight messages and temp files.

#include "launch_util.hpp"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#ifdef _WIN32
#include <filesystem>
#include <fstream>
#include <iterator>
#include <shellapi.h>
#endif

namespace {

int g_failures = 0;

void checkEq(const std::string& got, const std::string& want, const char* what) {
    if (got != want) {
        ++g_failures;
        std::printf("FAIL %s: got [%s] want [%s]\n", what, got.c_str(), want.c_str());
    }
}


void checkTrue(bool ok, const char* what) {
    if (!ok) {
        ++g_failures;
        std::printf("FAIL %s\n", what);
    }
}

bool contains(const std::string& s, const char* part) {
    return s.find(part) != std::string::npos;
}

void testModNames() {
    using olp::launch::validateModName;
    for (const char* ok : {"samplemod", "My Mod", "caf\xc3\xa9", "mod-1.2_x", "a.b"}) checkEq(validateModName(ok), "", ok);
    const struct {
        const char* name;
        const char* reason;
    } bad[] = {
        {"", "empty"},      {"..", "traversal"},   {"../evil", "traversal"}, {"a..b", "traversal"},
        {".", "traversal"}, {"a/b", "slashes"},    {"a\\b", "slashes"},      {"C:evil", "':'"},
        {"a\tb", "control"}, {"trail.", "end in"}, {"trail ", "end in"},
    };
    for (const auto& b : bad) {
        const std::string e = validateModName(b.name);
        checkTrue(contains(e, "invalid -mod") && contains(e, b.reason) && contains(e, "fix: "), b.name);
    }
}

void testFindModArg() {
    using olp::launch::findModArg;
    auto r = findModArg({"-txt", "-mod", "samplemod", "-w"});
    checkTrue(r.error.empty() && r.name && *r.name == "samplemod", "findModArg -mod");
    r = findModArg({"--MOD", "x"});
    checkTrue(r.error.empty() && r.name && *r.name == "x", "findModArg --MOD case-insensitive");
    r = findModArg({"-txt"});
    checkTrue(r.error.empty() && !r.name, "findModArg absent");
    r = findModArg({"-mod"});
    checkTrue(contains(r.error, "has no mod name"), "findModArg missing value");
    r = findModArg({"-mod", "a", "-mod", "b"});
    checkTrue(contains(r.error, "conflicting mod names"), "findModArg conflict");
    r = findModArg({"-mod", "a", "-mod", "a"});
    checkTrue(r.error.empty() && r.name && *r.name == "a", "findModArg repeated same");
}

void testActionableAndFlags() {
    using olp::launch::actionable;
    checkEq(actionable("p", "C:\\x", "do y"), "p\n  path: C:\\x\n  fix: do y", "actionable full");
    checkEq(actionable("p", {}, {}), "p", "actionable bare");
    using olp::launch::envFlagOn;
    for (const char* on : {"1", "true", "TRUE", "yes", "On"}) checkTrue(envFlagOn(on), on);
    for (const char* off : {"", "0", "false", "no", "2"}) checkTrue(!envFlagOn(off), off);
}

void testPreCliFlags() {
    using olp::launch::PreCliFlags;
    using olp::launch::scanPreCliFlags;

    PreCliFlags f = scanPreCliFlags({"ol_private_launch.exe"});
    checkTrue(!f.hasHelp && !f.hasImage && !f.hasProfile && !f.hasGameDir && f.profileValue.empty(),
              "scanPreCliFlags bare");

    f = scanPreCliFlags({"ol_private_launch.exe", "--help"});
    checkTrue(f.hasHelp, "scanPreCliFlags --help");

    f = scanPreCliFlags({"ol_private_launch.exe", "-h"});
    checkTrue(f.hasHelp, "scanPreCliFlags -h");

    f = scanPreCliFlags({"ol_private_launch.exe", "--image", "foo.exe", "--profile", "a", "--profile", "d2r-91923-clean",
                         "--game-dir", "C:\\D2R"});
    checkTrue(!f.hasHelp && f.hasImage && f.hasProfile && f.hasGameDir, "scanPreCliFlags explicit flags");
    checkEq(f.profileValue, "d2r-91923-clean", "scanPreCliFlags last profile wins");

    f = scanPreCliFlags({"ol_private_launch.exe", "--image"});
    checkTrue(f.hasImage, "scanPreCliFlags trailing --image still marks present");

    f = scanPreCliFlags({"ol_private_launch.exe", "--log", "--image", "-mod", "--profile", "--manifest", "--game-dir",
                         "--config", "--help"});
    checkTrue(!f.hasHelp && !f.hasImage && !f.hasProfile && !f.hasGameDir,
              "scanPreCliFlags ignores flag-shaped values");
}

void testNormalizedDebugModeFlag() {
    using olp::launch::normalizedDebugModeFlag;
    auto checkFlag = [](const char* in, const char* want, const char* what) {
        const char* got = normalizedDebugModeFlag(in);
        if (!want) {
            checkTrue(got == nullptr, what);
        } else {
            checkTrue(got != nullptr && std::strcmp(got, want) == 0, what);
        }
    };
    checkFlag("-debug_mode", "-debug_mode", "normalizedDebugModeFlag -debug_mode");
    checkFlag("--debug-mode", "-debug_mode", "normalizedDebugModeFlag --debug-mode");
    checkFlag("-DEBUG_MODE", "-debug_mode", "normalizedDebugModeFlag -DEBUG_MODE");
    checkFlag("--Debug-Mode", "-debug_mode", "normalizedDebugModeFlag --Debug-Mode");
    checkFlag("-no_debug_mode", "-no_debug_mode", "normalizedDebugModeFlag -no_debug_mode");
    checkFlag("--no-debug-mode", "-no_debug_mode", "normalizedDebugModeFlag --no-debug-mode");
    checkFlag("-NO_DEBUG_MODE", "-no_debug_mode", "normalizedDebugModeFlag -NO_DEBUG_MODE");
    checkFlag("--No-Debug-Mode", "-no_debug_mode", "normalizedDebugModeFlag --No-Debug-Mode");
    checkFlag("", nullptr, "normalizedDebugModeFlag empty");
    checkFlag("--debug_mode", nullptr, "normalizedDebugModeFlag --debug_mode rejected");
    checkFlag("-no-debug-mode", nullptr, "normalizedDebugModeFlag -no-debug-mode rejected");
    checkFlag("debug_mode", nullptr, "normalizedDebugModeFlag bare rejected");
}

#ifdef _WIN32

void check(bool ok, const char* what) {
    if (!ok) {
        ++g_failures;
        std::printf("FAIL %s\n", what);
    }
}

void checkRoundTrip(const std::string& arg, const char* what) {
    const std::string cmd = "prog.exe " + olp::launch::quoteArg(arg);
    const std::wstring wcmd = olp::launch::widen(cmd);
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(wcmd.c_str(), &argc);
    check(argv != nullptr && argc == 2, what);
    if (argv && argc == 2) {
        checkEq(olp::launch::narrow(argv[1]), arg, what);
    }
    if (argv) LocalFree(argv);
}

void testTempFiles() {
    namespace fs = std::filesystem;

    std::FILE* f = olp::launch::openTempFile();
    check(f != nullptr, "openTempFile returns non-null");
    if (f) {
        std::fputs("line one\nline two\n", f);
        std::rewind(f);
        char buf[128] = {};
        check(std::fgets(buf, sizeof buf, f) != nullptr && std::strcmp(buf, "line one\n") == 0, "openTempFile read line 1");
        check(std::fgets(buf, sizeof buf, f) != nullptr && std::strcmp(buf, "line two\n") == 0, "openTempFile read line 2");
        check(std::fclose(f) == 0, "openTempFile fclose");
    }

    wchar_t baseTmp[MAX_PATH + 1] = {};
    const DWORD n = GetTempPathW(MAX_PATH + 1, baseTmp);
    check(n > 0 && n <= MAX_PATH, "GetTempPathW for test dir");
    if (n > 0 && n <= MAX_PATH) {
        const fs::path sub = fs::path(baseTmp) / (L"olp_launch_util_test_" + std::to_wstring(GetCurrentProcessId()));
        std::error_code ec;
        fs::remove_all(sub, ec);
        check(fs::create_directories(sub, ec), "create isolated temp dir");

        std::FILE* sf = olp::launch::openTempFileIn(sub.native());
        check(sf != nullptr, "openTempFileIn isolated dir");
        if (sf) {
            std::fputs("preflight ok\n", sf);
            std::rewind(sf);
            char buf[64] = {};
            check(std::fgets(buf, sizeof buf, sf) != nullptr && std::strcmp(buf, "preflight ok\n") == 0, "openTempFileIn read back");
            check(std::fclose(sf) == 0, "openTempFileIn fclose");
        }
        check(fs::is_empty(sub, ec) && !ec, "openTempFileIn deleted file on close");
        fs::remove_all(sub, ec);
    }

    check(olp::launch::openTempFileIn(L"") == nullptr, "openTempFileIn empty dir returns null");
    check(olp::launch::openTempFileIn(L"Z:\\nonexistent_olp_dir_9f8e7d\\sub") == nullptr, "openTempFileIn missing dir returns null");
}

void testUtf8Paths() {
    namespace fs = std::filesystem;
    using namespace olp::launch;
    const std::string uni = "Diablo II Resurrected (\xe3\x83\x86\xe3\x82\xb9\xe3\x83\x88) caf\xc3\xa9";
    checkEq(narrow(widen(uni)), uni, "UTF-8 <-> UTF-16 round trip");
    checkEq(toUtf8(utf8Path(uni)), uni, "utf8Path/toUtf8 round trip");
    check(widen(uni).find(L'\u30c6') != std::wstring::npos, "widen decodes katakana");

    wchar_t baseTmp[MAX_PATH + 1] = {};
    const DWORD n = GetTempPathW(MAX_PATH + 1, baseTmp);
    check(n > 0 && n <= MAX_PATH, "GetTempPathW for unicode dir");
    if (n == 0 || n > MAX_PATH) return;
    const fs::path root = fs::path(baseTmp) / (L"olp_lu_" + std::to_wstring(GetCurrentProcessId())) / utf8Path(uni);
    std::error_code ec;
    fs::remove_all(root.parent_path(), ec);
    check(fs::create_directories(root / L"mods" / utf8Path("caf\xc3\xa9"), ec), "create unicode game dir");
    const std::string game = toUtf8(root);

    check(isDir(game), "isDir unicode");
    check(checkModDir(game, "caf\xc3\xa9").empty(), "checkModDir finds unicode mod");
    const std::string missing = checkModDir(game, "NoSuchMod");
    check(contains(missing, "mod 'NoSuchMod' is not installed"), "checkModDir message");
    check(contains(missing, (game + "\\mods\\NoSuchMod").c_str()), "checkModDir names the expected folder");

    const std::string log = toUtf8(root / L"OpenLoader" / L"logs" / L"ol-launch.log");
    std::string err;
    check(writeLines(log, {}, err) && isFile(log), "writeLines creates parent dirs and an empty file");
    check(fs::file_size(utf8Path(log), ec) == 0, "writeLines with no lines leaves 0 bytes");
    check(writeLines(log, {"[ERROR] [olp-launch] caf\xc3\xa9", "second"}, err), "writeLines writes");
    {
        std::ifstream in(utf8Path(log), std::ios::binary);
        std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        checkEq(body, "[ERROR] [olp-launch] caf\xc3\xa9\nsecond\n", "writeLines content is UTF-8");
    }
    check(writeLines(log, {"x"}, err) && fs::file_size(utf8Path(log), ec) == 2, "writeLines truncates");

    checkEq(d2rloaderConfigPath(game), game + "\\d2rloader\\config\\d2rloader.toml", "d2rloaderConfigPath");

    const fs::path oldCwd = fs::current_path(ec);
    fs::current_path(root, ec);
    check(!ec, "enter unicode dir");
    checkEq(absoluteUtf8("logs\\a.log"), game + "\\logs\\a.log", "absoluteUtf8 resolves against the cwd");
    checkEq(absoluteUtf8("x\\..\\y"), game + "\\y", "absoluteUtf8 normalizes");
    checkEq(absoluteUtf8(""), "", "absoluteUtf8 empty");
    fs::current_path(oldCwd, ec);
    fs::remove_all(root.parent_path(), ec);
}

void testSplitAndEnv() {
    using namespace olp::launch;
    const std::vector<std::string> t = splitCommandLine("-mod \"My Mod\" -txt \"a & b\" caf\xc3\xa9");
    check(t.size() == 5, "splitCommandLine count");
    if (t.size() == 5) {
        checkEq(t[1], "My Mod", "splitCommandLine quoted");
        checkEq(t[3], "a & b", "splitCommandLine ampersand");
        checkEq(t[4], "caf\xc3\xa9", "splitCommandLine UTF-8");
    }
    check(splitCommandLine("").empty(), "splitCommandLine empty");

    wchar_t* wargv[] = {const_cast<wchar_t*>(L"prog.exe"), const_cast<wchar_t*>(L"-mod"),
                        const_cast<wchar_t*>(L"caf\u00e9 \u30c6")};
    const std::vector<std::string> u = utf8Argv(3, wargv);
    check(u.size() == 3 && u[2] == "caf\xc3\xa9 \xe3\x83\x86", "utf8Argv converts UTF-16 to UTF-8");

    setEnvUtf8(L"OLP_LU_TEST_VAR", "caf\xc3\xa9");
    checkEq(envUtf8(L"OLP_LU_TEST_VAR"), "caf\xc3\xa9", "setEnvUtf8/envUtf8 round trip");
    SetEnvironmentVariableW(L"OLP_LU_TEST_VAR", nullptr);
    checkEq(envUtf8(L"OLP_LU_TEST_VAR"), "", "envUtf8 unset");

    check(contains(win32ErrorText(ERROR_FILE_NOT_FOUND), "Windows error 2"), "win32ErrorText code");
}

void testOverlayDefaults() {
    namespace fs = std::filesystem;
    using namespace olp::launch;

    wchar_t baseTmp[MAX_PATH + 1] = {};
    const DWORD n = GetTempPathW(MAX_PATH + 1, baseTmp);
    check(n > 0 && n <= MAX_PATH, "GetTempPathW for overlay test");
    if (n == 0 || n > MAX_PATH) return;

    const fs::path root = fs::path(baseTmp) / (L"olp_overlay_" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(root, ec);

    auto touchFile = [&](const fs::path& p) {
        fs::create_directories(p.parent_path(), ec);
        std::ofstream out(p, std::ios::binary);
        out << "stub\n";
    };

    const fs::path d2r = root / L"D2R";
    const fs::path ol = d2r / L"OpenLoader";
    const std::string d2rStr = toUtf8(d2r);
    const std::string olStr = toUtf8(ol);

    touchFile(d2r / L".build.info");
    fs::create_directories(d2r / L"Data", ec);
    touchFile(ol / L"image" / L"d2r-91923-clean.exe");
    fs::create_directories(ol / L"manifests" / L"d2r-91923-clean", ec);
    fs::create_directories(ol / L"owner-manifests" / L"d2r-91923-clean", ec);
    touchFile(ol / L"bindings" / L"d2r-91923-clean.toml");
    touchFile(ol / L"OpenLoader.toml.example");
    touchFile(ol / L"data-builds.toml");

    const std::string wantImage = olStr + "\\image\\d2r-91923-clean.exe";
    const std::string wantModernManifest = olStr + "\\manifests\\d2r-91923-clean";
    const std::string wantLegacyManifest = olStr + "\\owner-manifests\\d2r-91923-clean";
    const std::string wantBindings = olStr + "\\bindings\\d2r-91923-clean.toml";
    const std::string wantConfig = olStr + "\\OpenLoader.toml";
    const std::string wantPolicy = olStr + "\\data-builds.toml";

    checkEq(defaultOverlayImage(olStr), wantImage, "defaultOverlayImage finds d2r-91923-clean.exe");
    checkEq(defaultOverlayImage(olStr + "\\"), wantImage, "defaultOverlayImage tolerates trailing slash");
    checkEq(defaultOverlayGameDir(olStr), d2rStr, "defaultOverlayGameDir finds parent D2R");
    checkEq(defaultOverlayGameDir(olStr + "\\"), d2rStr, "defaultOverlayGameDir tolerates trailing slash");

    {
        OverlayArgs a;
        applyOverlayDefaults(olStr, false, a);
        checkEq(a.imagePath, wantImage, "overlay default image");
        checkEq(a.profileName, "d2r-91923-clean", "overlay default profile");
        checkEq(a.manifestPath, wantModernManifest, "overlay prefers manifests/d2r-91923-clean");
        checkEq(a.bindingsPath, wantBindings, "overlay default bindings");
        checkEq(a.configPath, wantConfig, "overlay default config from .example");
        checkEq(a.gameDir, d2rStr, "overlay default gameDir");
        checkEq(a.dataPolicyPath, wantPolicy, "overlay default data-builds.toml");
    }

    {
        OverlayArgs a;
        a.imagePath = "C:\\custom\\img.exe";
        a.profileName = "d2r-91923-clean";
        a.manifestPath = "C:\\custom\\man";
        a.bindingsPath = "C:\\custom\\bind.toml";
        a.configPath = "C:\\custom\\cfg.toml";
        a.gameDir = "C:\\custom\\d2r";
        a.dataPolicyPath = "C:\\custom\\pol.toml";
        applyOverlayDefaults(olStr, false, a);
        checkEq(a.imagePath, "C:\\custom\\img.exe", "explicit image wins");
        checkEq(a.profileName, "d2r-91923-clean", "explicit profile wins");
        checkEq(a.manifestPath, "C:\\custom\\man", "explicit manifest wins");
        checkEq(a.bindingsPath, "C:\\custom\\bind.toml", "explicit bindings wins");
        checkEq(a.configPath, "C:\\custom\\cfg.toml", "explicit config wins");
        checkEq(a.gameDir, "C:\\custom\\d2r", "explicit gameDir wins");
        checkEq(a.dataPolicyPath, "C:\\custom\\pol.toml", "explicit dataPolicy wins");
    }

    {
        OverlayArgs a;
        a.imagePath = "C:\\smoke\\fakegame.exe";
        applyOverlayDefaults(olStr, false, a);
        checkEq(a.profileName, "", "explicit foreign image does not default profile");
        checkEq(a.manifestPath, "C:\\smoke\\manifest", "foreign image uses imageDir/manifest");
        checkEq(a.bindingsPath, "", "foreign image does not default bindings");
        checkEq(a.configPath, "", "foreign image does not default config");
        checkEq(a.gameDir, "", "foreign image does not default gameDir");
        checkEq(a.dataPolicyPath, "", "foreign image does not default dataPolicy");
    }

    {
        OverlayArgs a;
        a.imagePath = "C:\\smoke\\fakegame.exe";
        a.profileName = "fakegame-smoke";
        a.gameDir = "C:\\custom\\d2r";
        applyOverlayDefaults(olStr, false, a);
        checkEq(a.dataPolicyPath, wantPolicy, "explicit gameDir picks up exeDir/data-builds.toml");
        checkEq(a.bindingsPath, "", "non-default profile does not pick up d2r-91923-clean bindings");
        checkEq(a.configPath, "", "non-default profile does not pick up d2r-91923-clean config");
    }

    fs::remove_all(ol / L"manifests", ec);
    fs::remove(ol / L"OpenLoader.toml.example", ec);
    touchFile(ol / L"OpenLoader.toml");
    {
        OverlayArgs a;
        a.imagePath = wantImage;
        applyOverlayDefaults(olStr, true, a);
        checkEq(a.profileName, "d2r-91923-clean", "imageDefaulted=true sets profile");
        checkEq(a.manifestPath, wantLegacyManifest, "overlay falls back to owner-manifests/d2r-91923-clean");
        checkEq(a.configPath, wantConfig, "overlay detects existing OpenLoader.toml");
    }

    fs::remove_all(ol / L"owner-manifests", ec);
    fs::remove(ol / L"OpenLoader.toml", ec);
    {
        OverlayArgs a;
        a.imagePath = wantImage;
        applyOverlayDefaults(olStr, true, a);
        checkEq(a.manifestPath, olStr + "\\image\\manifest", "manifest falls back to imageDir/manifest");
        checkEq(a.configPath, "", "config stays empty when neither file nor .example exists");
    }

    fs::remove_all(d2r / L"Data", ec);
    checkEq(defaultOverlayGameDir(olStr), "", "parent missing Data is not a gameDir");
    {
        OverlayArgs a;
        applyOverlayDefaults(olStr, false, a);
        checkEq(a.gameDir, "", "missing Data leaves gameDir empty");
        checkEq(a.dataPolicyPath, "", "empty gameDir leaves dataPolicy empty");
    }

    fs::create_directories(d2r / L"Data", ec);
    fs::remove(d2r / L".build.info", ec);
    checkEq(defaultOverlayGameDir(olStr), "", "parent missing .build.info is not a gameDir");

    const fs::path plain = root / L"plain";
    fs::create_directories(plain, ec);
    const std::string plainStr = toUtf8(plain);
    checkEq(defaultOverlayImage(plainStr), "", "non-overlay dir has no default image");
    checkEq(defaultOverlayGameDir(plainStr), "", "non-overlay dir has no default gameDir");
    {
        OverlayArgs a;
        applyOverlayDefaults(plainStr, false, a);
        checkEq(a.imagePath, "", "non-overlay leaves image empty");
        checkEq(a.profileName, "", "non-overlay leaves profile empty");
        checkEq(a.manifestPath, "", "non-overlay leaves manifest empty");
        checkEq(a.bindingsPath, "", "non-overlay leaves bindings empty");
        checkEq(a.configPath, "", "non-overlay leaves config empty");
        checkEq(a.gameDir, "", "non-overlay leaves gameDir empty");
        checkEq(a.dataPolicyPath, "", "non-overlay leaves dataPolicy empty");
    }
    {
        OverlayArgs a;
        a.imagePath = "C:\\x\\img.exe";
        a.profileName = "d2r-91923-clean";
        applyOverlayDefaults(plainStr, false, a);
        checkEq(a.manifestPath, "C:\\x\\manifest", "non-overlay d2r-91923-clean falls back to imageDir/manifest");
        checkEq(a.bindingsPath, "", "non-overlay d2r-91923-clean does not fabricate bindings");
        checkEq(a.configPath, "", "non-overlay d2r-91923-clean does not fabricate config");
        checkEq(a.gameDir, "", "non-overlay d2r-91923-clean does not fabricate gameDir");
        checkEq(a.dataPolicyPath, "", "non-overlay d2r-91923-clean does not fabricate dataPolicy");
    }

    fs::remove_all(root, ec);
}

void testSplitArgsPatchTable() {
    using namespace olp::launch;

    {
        PrivateArgs p;
        std::string err;
        const std::vector<std::string> argv = {
            "ol_private_launch.exe", "--profile", "d2r-91923-clean", "--patch-table", "C:\\custom\\clean91923.olpatch",
            "--dry-run",
        };
        check(splitArgs(argv, p, err), "splitArgs --patch-table valid");
        checkEq(err, "", "splitArgs --patch-table no error");
        checkEq(p.patchTable, "C:\\custom\\clean91923.olpatch", "splitArgs --patch-table path");
        check(p.patchTableExplicit, "splitArgs --patch-table marks explicit");
        check(p.rest.size() == 4, "splitArgs --patch-table stripped from rest");
    }

    {
        PrivateArgs p;
        std::string err;
        const std::vector<std::string> argv = {
            "ol_private_launch.exe", "--patch-table", "C:\\first.olpatch", "--patch-table", "C:\\second.olpatch",
        };
        check(splitArgs(argv, p, err), "splitArgs repeated --patch-table valid");
        checkEq(p.patchTable, "C:\\second.olpatch", "splitArgs repeated --patch-table last wins");
        check(p.patchTableExplicit, "splitArgs repeated --patch-table explicit");
    }

    {
        PrivateArgs p;
        std::string err;
        const std::vector<std::string> argv = {"ol_private_launch.exe", "--patch-table"};
        check(!splitArgs(argv, p, err), "splitArgs trailing --patch-table fails");
        check(contains(err, "missing value for --patch-table"), "splitArgs trailing --patch-table error text");
    }

    {
        PrivateArgs p;
        std::string err;
        const std::vector<std::string> argv = {"ol_private_launch.exe", "--patch-table", ""};
        check(!splitArgs(argv, p, err), "splitArgs empty --patch-table fails");
        check(contains(err, "missing value for --patch-table"), "splitArgs empty --patch-table error text");
    }

    {
        PrivateArgs p;
        std::string err;
        const std::vector<std::string> argv = {"ol_private_launch.exe", "--patch-table", "--", "-txt"};
        check(!splitArgs(argv, p, err), "splitArgs --patch-table before -- fails");
        check(contains(err, "missing value for --patch-table"), "splitArgs --patch-table before -- error text");
    }

    {
        PrivateArgs p;
        std::string err;
        const std::vector<std::string> argv = {
            "ol_private_launch.exe", "--profile", "d2r-91923-clean", "--", "--patch-table", "ignored.olpatch",
        };
        check(splitArgs(argv, p, err), "splitArgs --patch-table after -- passes through");
        checkEq(p.patchTable, "", "splitArgs --patch-table after -- leaves patchTable empty");
        check(!p.patchTableExplicit, "splitArgs --patch-table after -- leaves explicit false");
        check(p.gameTokens.size() == 2 && p.gameTokens[0] == "--patch-table",
              "splitArgs --patch-table after -- reaches gameTokens");
    }
}

void testSplitArgsDebugMode() {
    using namespace olp::launch;

    {
        PrivateArgs p;
        std::string err;
        const std::vector<std::string> argv = {
            "ol_private_launch.exe", "--profile", "d2r-91923-clean", "-debug_mode", "--no-debug-mode",
            "--debug-mode", "-no_debug_mode", "--dry-run",
        };
        check(splitArgs(argv, p, err), "splitArgs debug_mode flags before -- valid");
        checkEq(err, "", "splitArgs debug_mode flags before -- no error");
        check(p.rest.size() == 4, "splitArgs debug_mode flags before -- stripped from rest");
        checkEq(p.gameArgs, "-debug_mode -no_debug_mode -debug_mode -no_debug_mode",
                "splitArgs debug_mode flags before -- normalized in gameArgs");
        check(p.gameTokens == std::vector<std::string>{"-debug_mode", "-no_debug_mode", "-debug_mode", "-no_debug_mode"},
              "splitArgs debug_mode flags before -- normalized in gameTokens");
    }

    {
        PrivateArgs p;
        std::string err;
        const std::vector<std::string> argv = {
            "ol_private_launch.exe", "--profile", "d2r-91923-clean", "--", "-txt", "--Debug-Mode", "--No-Debug-Mode",
            "-DEBUG_MODE", "-NO_DEBUG_MODE",
        };
        check(splitArgs(argv, p, err), "splitArgs debug_mode flags after -- valid");
        checkEq(err, "", "splitArgs debug_mode flags after -- no error");
        check(p.rest.size() == 3, "splitArgs debug_mode flags after -- rest unchanged");
        checkEq(p.gameArgs, "-txt -debug_mode -no_debug_mode -debug_mode -no_debug_mode",
                "splitArgs debug_mode flags after -- normalized in gameArgs");
        check(p.gameTokens ==
                  std::vector<std::string>{"-txt", "-debug_mode", "-no_debug_mode", "-debug_mode", "-no_debug_mode"},
              "splitArgs debug_mode flags after -- normalized in gameTokens");
    }

    {
        PrivateArgs p;
        std::string err;
        const std::vector<std::string> argv = {
            "ol_private_launch.exe", "--", "-mod", "--debug-mode", "--no-debug-mode", "--MOD", "--no-debug-mode",
            "--debug-mode",
        };
        check(splitArgs(argv, p, err), "splitArgs debug_mode after -mod/--mod after -- valid");
        checkEq(p.gameArgs, "-mod --debug-mode -no_debug_mode --MOD --no-debug-mode -debug_mode",
                "splitArgs preserves debug_mode-shaped mod names after --");
        check(p.gameTokens == std::vector<std::string>{"-mod", "--debug-mode", "-no_debug_mode", "--MOD",
                                                       "--no-debug-mode", "-debug_mode"},
              "splitArgs preserves debug_mode-shaped mod tokens after --");
    }

    {
        PrivateArgs p;
        std::string err;
        const std::vector<std::string> argv = {
            "ol_private_launch.exe", "--", "-mod", "-mod", "--debug-mode",
        };
        check(splitArgs(argv, p, err), "splitArgs -mod followed by literal -mod then --debug-mode valid");
        check(p.gameTokens == std::vector<std::string>{"-mod", "-mod", "-debug_mode"},
              "splitArgs normalizes debug_mode after literal -mod mod name");
    }

    {
        PrivateArgs p;
        std::string err;
        const std::vector<std::string> argv = {
            "ol_private_launch.exe", "--mod", "--debug-mode", "--no-debug-mode", "-mod", "--no-debug-mode",
            "--debug-mode",
        };
        check(splitArgs(argv, p, err), "splitArgs debug_mode after -mod/--mod before -- valid");
        check(p.rest.size() == 5 && std::strcmp(p.rest[1], "--mod") == 0 &&
                  std::strcmp(p.rest[2], "--debug-mode") == 0 && std::strcmp(p.rest[3], "-mod") == 0 &&
                  std::strcmp(p.rest[4], "--no-debug-mode") == 0,
              "splitArgs preserves debug_mode-shaped mod names before --");
        checkEq(p.gameArgs, "-no_debug_mode -debug_mode", "splitArgs forwards following debug_mode flags before --");
        check(p.gameTokens == std::vector<std::string>{"-no_debug_mode", "-debug_mode"},
              "splitArgs forwards following debug_mode tokens before --");
    }
}

void testPatchTableDiscovery() {
    namespace fs = std::filesystem;
    using namespace olp::launch;

    wchar_t baseTmp[MAX_PATH + 1] = {};
    const DWORD n = GetTempPathW(MAX_PATH + 1, baseTmp);
    check(n > 0 && n <= MAX_PATH, "GetTempPathW for patch table test");
    if (n == 0 || n > MAX_PATH) return;

    const fs::path root = fs::path(baseTmp) / (L"olp_patch_disc_" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(root, ec);

    auto touchFile = [&](const fs::path& p) {
        fs::create_directories(p.parent_path(), ec);
        std::ofstream out(p, std::ios::binary);
        out << "OLP1";
    };

    const fs::path exeDir = root / L"exe_dir";
    const fs::path exePath = exeDir / L"d2r-91923-clean.exe";
    const fs::path manifestRoot = root / L"manifests";
    const fs::path manifestDir = manifestRoot / L"d2r-91923-clean";
    const fs::path manifestFile = manifestDir / L"boot.toml";
    const fs::path launcherDir = root / L"launcher";
    const fs::path gameDir = root / L"game";
    const fs::path gameOlDir = gameDir / L"OpenLoader";

    touchFile(exePath);
    touchFile(manifestFile);
    fs::create_directories(launcherDir, ec);
    fs::create_directories(gameOlDir, ec);

    const fs::path pExe = exeDir / kClean91923PatchTableNameW;
    const fs::path pManDir = manifestDir / kClean91923PatchTableNameW;
    const fs::path pManParent = manifestRoot / kClean91923PatchTableNameW;
    const fs::path pLauncher = launcherDir / kClean91923PatchTableNameW;
    const fs::path pGameOl = gameOlDir / kClean91923PatchTableNameW;

    {
        const auto cands = patchTableCandidates(exePath, manifestDir, launcherDir, gameDir);
        check(cands.size() == 5, "patchTableCandidates returns 5 distinct candidates");
        if (cands.size() == 5) {
            checkEq(toUtf8(cands[0]), toUtf8(pExe), "candidate 0 is gameExeDir");
            checkEq(toUtf8(cands[1]), toUtf8(pManDir), "candidate 1 is manifestDir");
            checkEq(toUtf8(cands[2]), toUtf8(pManParent), "candidate 2 is manifestDir/..");
            checkEq(toUtf8(cands[3]), toUtf8(pLauncher), "candidate 3 is launcherDir");
            checkEq(toUtf8(cands[4]), toUtf8(pGameOl), "candidate 4 is gameDir/OpenLoader");
        }
        const auto deduped = patchTableCandidates(exePath, manifestDir, gameOlDir, gameDir);
        check(deduped.size() == 4, "patchTableCandidates deduplicates gameDir/OpenLoader == launcherDir");
    }

    // Missing everywhere -> empty.
    checkEq(discoverPatchTable(exePath, manifestDir, launcherDir, gameDir), "", "discoverPatchTable empty when missing");
    checkEq(discoverPatchTable(exePath, manifestFile, launcherDir, gameDir), "",
            "discoverPatchTable empty when missing (file manifest)");

    // Populate all 5 locations and peel back one by one to verify strict precedence.
    touchFile(pExe);
    touchFile(pManDir);
    touchFile(pManParent);
    touchFile(pLauncher);
    touchFile(pGameOl);

    // Explicit --patch-table overrides auto-discovery even when all fallback dirs have files.
    {
        OverlayArgs a;
        a.imagePath = toUtf8(exePath);
        a.profileName = "d2r-91923-clean";
        a.manifestPath = toUtf8(manifestDir);
        a.gameDir = toUtf8(gameDir);
        a.patchTablePath = "C:\\explicit\\override.olpatch";
        applyOverlayDefaults(toUtf8(launcherDir), false, a);
        checkEq(a.patchTablePath, "C:\\explicit\\override.olpatch", "explicit patchTable overrides auto-discovery");
    }

    // Non-overlay profile does NOT auto-discover clean91923.olpatch.
    {
        OverlayArgs a;
        a.imagePath = toUtf8(exePath);
        a.profileName = "fakegame-smoke";
        a.manifestPath = toUtf8(manifestDir);
        a.gameDir = toUtf8(gameDir);
        applyOverlayDefaults(toUtf8(launcherDir), false, a);
        checkEq(a.patchTablePath, "", "non-overlay profile skips patchTable auto-discovery");
    }

    // Precedence 1: <gameExeDir>/clean91923.olpatch wins over all fallbacks.
    checkEq(discoverPatchTable(exePath, manifestDir, launcherDir, gameDir), toUtf8(pExe),
            "gameExeDir wins over manifest/launcher/gameDir");
    {
        OverlayArgs a;
        a.imagePath = toUtf8(exePath);
        a.profileName = "d2r-91923-clean";
        a.manifestPath = toUtf8(manifestDir);
        a.gameDir = toUtf8(gameDir);
        applyOverlayDefaults(toUtf8(launcherDir), false, a);
        checkEq(a.patchTablePath, toUtf8(pExe), "applyOverlayDefaults picks gameExeDir first");
    }

    // Bare gameExePath (no parent dir) skips step 2 and falls through to manifestDir.
    checkEq(discoverPatchTable(fs::path(L"d2r-91923-clean.exe"), manifestDir, launcherDir, gameDir), toUtf8(pManDir),
            "bare gameExePath skips gameExeDir");

    // Directory named clean91923.olpatch is ignored (must be regular file).
    fs::remove(pExe, ec);
    fs::create_directories(pExe, ec);
    checkEq(discoverPatchTable(exePath, manifestDir, launcherDir, gameDir), toUtf8(pManDir),
            "directory named clean91923.olpatch is ignored");
    fs::remove_all(pExe, ec);

    // Precedence 2: <manifestDir>/clean91923.olpatch (dir and file manifestPath).
    checkEq(discoverPatchTable(exePath, manifestDir, launcherDir, gameDir), toUtf8(pManDir),
            "manifestDir wins when gameExeDir absent (dir manifest)");
    checkEq(discoverPatchTable(exePath, manifestFile, launcherDir, gameDir), toUtf8(pManDir),
            "manifestDir wins when gameExeDir absent (file manifest)");

    // Precedence 3: <manifestDir>/../clean91923.olpatch (dir and file manifestPath).
    fs::remove(pManDir, ec);
    checkEq(discoverPatchTable(exePath, manifestDir, launcherDir, gameDir), toUtf8(pManParent),
            "manifestDir/.. wins when manifestDir absent (dir manifest)");
    checkEq(discoverPatchTable(exePath, manifestFile, launcherDir, gameDir), toUtf8(pManParent),
            "manifestDir/.. wins when manifestDir absent (file manifest)");

    // Precedence 4: <launcherDir>/clean91923.olpatch.
    fs::remove(pManParent, ec);
    checkEq(discoverPatchTable(exePath, manifestDir, launcherDir, gameDir), toUtf8(pLauncher),
            "launcherDir wins when exe/manifest dirs absent");
    {
        OverlayArgs a;
        a.imagePath = toUtf8(exePath);
        a.profileName = "d2r-91923-clean";
        a.manifestPath = toUtf8(manifestDir);
        a.gameDir = toUtf8(gameDir);
        applyOverlayDefaults(toUtf8(launcherDir), false, a);
        checkEq(a.patchTablePath, toUtf8(pLauncher), "applyOverlayDefaults falls back to launcherDir");
    }

    // Precedence 5: <gameDir>/OpenLoader/clean91923.olpatch.
    fs::remove(pLauncher, ec);
    checkEq(discoverPatchTable(exePath, manifestDir, launcherDir, gameDir), toUtf8(pGameOl),
            "gameDir/OpenLoader works as final fallback");
    {
        OverlayArgs a;
        a.imagePath = toUtf8(exePath);
        a.profileName = "d2r-91923-clean";
        a.manifestPath = toUtf8(manifestDir);
        a.gameDir = toUtf8(gameDir);
        applyOverlayDefaults(toUtf8(launcherDir), false, a);
        checkEq(a.patchTablePath, toUtf8(pGameOl), "applyOverlayDefaults falls back to gameDir/OpenLoader");
    }

    // Removed everywhere -> empty again.
    fs::remove(pGameOl, ec);
    checkEq(discoverPatchTable(exePath, manifestDir, launcherDir, gameDir), "",
            "discoverPatchTable empty after removing all candidates");
    {
        OverlayArgs a;
        a.imagePath = toUtf8(exePath);
        a.profileName = "d2r-91923-clean";
        a.manifestPath = toUtf8(manifestDir);
        a.gameDir = toUtf8(gameDir);
        applyOverlayDefaults(toUtf8(launcherDir), false, a);
        checkEq(a.patchTablePath, "", "applyOverlayDefaults leaves patchTablePath empty when absent");
    }

    fs::remove_all(root, ec);
}

#endif

}  // namespace

int main() {
    using olp::launch::quoteArg;

    struct Case {
        const char* input;
        const char* expected;
        const char* name;
    };
    const std::vector<Case> cases = {
        {"foo", "foo", "plain arg"},
        {"-mod", "-mod", "plain flag"},
        {"C:\\DiabloII\\D2R.exe", "C:\\DiabloII\\D2R.exe", "plain path without spaces"},
        {"", "\"\"", "empty arg"},
        {"a b", "\"a b\"", "space"},
        {"a\tb", "\"a\tb\"", "tab"},
        {" leading", "\" leading\"", "leading space"},
        {"trailing ", "\"trailing \"", "trailing space"},
        {"\"", "\"\\\"\"", "single quote"},
        {"a\"b", "\"a\\\"b\"", "embedded quote with 0 backslashes"},
        {"a\\\"b", "\"a\\\\\\\"b\"", "embedded quote with 1 backslash"},
        {"a\\\\\"b", "\"a\\\\\\\\\\\"b\"", "embedded quote with 2 backslashes"},
        {"a\\\\\\\"b", "\"a\\\\\\\\\\\\\\\"b\"", "embedded quote with 3 backslashes"},
        {"a\\", "a\\", "1 trailing backslash without spaces or quotes"},
        {"a\\\\", "a\\\\", "2 trailing backslashes without spaces or quotes"},
        {"a\\\\\\", "a\\\\\\", "3 trailing backslashes without spaces or quotes"},
        {"a b\\", "\"a b\\\\\"", "1 trailing backslash with space"},
        {"a b\\\\", "\"a b\\\\\\\\\"", "2 trailing backslashes with space"},
        {"a b\\\\\\", "\"a b\\\\\\\\\\\\\"", "3 trailing backslashes with space"},
        {"\"a\"\\", "\"\\\"a\\\"\\\\\"", "1 trailing backslash with quotes"},
        {"\"a\"\\\\", "\"\\\"a\\\"\\\\\\\\\"", "2 trailing backslashes with quotes"},
        {"\"a\"\\\\\\", "\"\\\"a\\\"\\\\\\\\\\\\\"", "3 trailing backslashes with quotes"},
        {"C:\\Program Files\\Diablo II\\", "\"C:\\Program Files\\Diablo II\\\\\"", "path with spaces and trailing backslash"},
        {"C:\\dir\\\"foo\"\\", "\"C:\\dir\\\\\\\"foo\\\"\\\\\"", "path with embedded quotes and trailing backslash"},
    };

    for (const Case& c : cases) {
        checkEq(quoteArg(c.input), c.expected, c.name);
#ifdef _WIN32
        checkRoundTrip(c.input, c.name);
#endif
    }

    testModNames();
    testFindModArg();
    testActionableAndFlags();
    testPreCliFlags();
    testNormalizedDebugModeFlag();
#ifdef _WIN32
    testTempFiles();
    testUtf8Paths();
    testSplitAndEnv();
    testOverlayDefaults();
    testSplitArgsPatchTable();
    testSplitArgsDebugMode();
    testPatchTableDiscovery();
#endif

    std::printf("%s launch_util_test (%d failures)\n", g_failures ? "FAIL" : "PASS", g_failures);
    return g_failures ? 1 : 0;
}
