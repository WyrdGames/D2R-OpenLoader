// PRIVATE. Wine check of the host's config keys, the entity pool patch, and [core] crash_dumps at core.fault.end_process.

#include "host_internal.hpp"
#include "loader_config.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <string>
#include <vector>

extern "C" const olp_host_api* olp_host_get_api(uint32_t version);

namespace {

namespace fs = std::filesystem;

constexpr DWORD kCrashExitCode = 0xD2F0;

int g_failures = 0;

void check(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

void testParsing() {
    struct Case {
        const char* what;
        const char* text;
        bool allowLan, crashDumps, debugMode;
        size_t warnings;
    };
    static constexpr Case kCases[] = {
        {"empty file keeps the defaults", "", false, true, true, 0},
        {"other tables keep the defaults", "[ui]\nshow = true\n", false, true, true, 0},
        {"allow_lan = true", "[multiplayer]\nallow_lan = true\n", true, true, true, 0},
        {"allow_lan = false", "[multiplayer]\nallow_lan = false\n", false, true, true, 0},
        {"non-bool allow_lan warns", "[multiplayer]\nallow_lan = \"yes\"\n", false, true, true, 1},
        {"crash_dumps = false", "[core]\ncrash_dumps = false\n", false, false, true, 0},
        {"crash_dumps = true", "[core]\ncrash_dumps = true\n", false, true, true, 0},
        {"debug_mode = false", "[core]\ndebug_mode = false\n", false, true, false, 0},
        {"debug_mode = true", "[core]\ndebug_mode = true\n", false, true, true, 0},
        {"dotted debug_mode = false", "core.debug_mode = false\n", false, true, false, 0},
        {"debug_mode = 0 warns and keeps default", "[core]\ndebug_mode = 0\n", false, true, true, 1},
        {"debug_mode = \"false\" warns and keeps default", "[core]\ndebug_mode = \"false\"\n", false, true, true, 1},
        {"spacing, CRLF and comments", "  [core]  \r\n\tcrash_dumps=false # off\r\n", false, false, true, 0},
        {"UTF-8 BOM", "\xEF\xBB\xBF[core]\ncrash_dumps = false\n", false, false, true, 0},
        {"dotted key", "core.crash_dumps = false\n", false, false, true, 0},
        {"crash_dumps = 0 warns and keeps dumps", "[core]\ncrash_dumps = 0\n", false, true, true, 1},
        {"crash_dumps = \"false\" warns and keeps dumps", "[core]\ncrash_dumps = \"false\"\n", false, true, true, 1},
        {"FALSE is not TOML", "[core]\ncrash_dumps = FALSE\n", false, true, true, 1},
        {"keys are case sensitive", "[Core]\nCrash_Dumps = false\n", false, true, true, 0},
        {"invalid TOML warns and keeps the defaults", "[multiplayer\nbroken", false, true, true, 1},
    };
    for (const Case& c : kCases) {
        const olp::host::LoaderConfig got = olp::host::parseLoaderConfig(c.text);
        check(got.allowLan == c.allowLan && got.crashDumps == c.crashDumps && got.debugMode == c.debugMode &&
                  got.warnings.size() == c.warnings,
              c.what);
    }
}

bool mentionsRange(const std::vector<std::string>& warnings) {
    return warnings.size() == 1 && warnings[0].find("[70, 2040]") != std::string::npos;
}

void testEntityPoolParsing() {
    struct Case {
        const char* what;
        const char* value;
        uint32_t mb;  // 0 = not set by the file
        size_t warnings;
    };
    static constexpr Case kCases[] = {
        {"absent", nullptr, 0, 0},       {"minimum", "70", 70, 0},
        {"128", "128", 128, 0},          {"maximum", "2040", 2040, 0},
        {"below range", "69", 70, 1},    {"negative", "-1", 70, 1},
        {"above range", "2041", 2040, 1}, {"int64 range", "9223372036854775807", 2040, 1},
        {"string", "\"128\"", 0, 1},     {"bool", "true", 0, 1},
        {"float", "128.0", 0, 1},
    };
    for (const Case& c : kCases) {
        const std::string line = c.value ? "entity_pool_mb = " + std::string(c.value) + "\n" : std::string();
        const std::string what = std::string("entity_pool_mb ") + c.what;
        const bool outOfRange = c.mb != 0 && c.warnings != 0;

        const olp::host::LoaderConfig own = olp::host::parseLoaderConfig("[core]\n" + line);
        check(own.entityPoolMb == (c.mb ? c.mb : 70u) && own.entityPoolMbExplicit == (c.mb != 0) &&
                  own.warnings.size() == c.warnings && (!outOfRange || mentionsRange(own.warnings)),
              "OpenLoader.toml " + what);

        const olp::host::GlobalEntityPoolConfig global =
            olp::host::parseGlobalD2rLoaderEntityPool("[d2rloader.advanced]\n" + line);
        check(global.entityPoolMb.value_or(0) == c.mb && global.warnings.size() == c.warnings &&
                  (!outOfRange || mentionsRange(global.warnings)),
              "d2rloader.toml " + what);
    }

    const olp::host::GlobalEntityPoolConfig broken = olp::host::parseGlobalD2rLoaderEntityPool("[d2rloader\nbroken");
    check(!broken.entityPoolMb && broken.warnings.size() == 1, "d2rloader.toml parse error warns");
    const olp::host::GlobalEntityPoolConfig unrelated = olp::host::parseGlobalD2rLoaderEntityPool(
        "entity_pool_mb = 512\n[core]\nentity_pool_mb = 512\n[d2rloader]\nentity_pool_mb = 512\n"
        "[advanced]\nentity_pool_mb = 512\n[d2rloader.advanced]\nother = \"x\"\n");
    check(!unrelated.entityPoolMb && unrelated.warnings.empty(), "d2rloader.toml unrelated keys are ignored");
}

fs::path tempDir(const wchar_t* tag) {
    const fs::path dir = fs::temp_directory_path() / (L"olp_loader_config_test_" + std::wstring(tag) + L"_" +
                                                      std::to_wstring(GetCurrentProcessId()) + L"_" +
                                                      std::to_wstring(GetTickCount64()));
    fs::create_directories(dir);
    return dir;
}

void writeConfig(const fs::path& base, const std::string& text) {
    fs::create_directories(base / L"d2rloader" / L"config");
    std::ofstream(base / L"d2rloader" / L"config" / L"d2rloader.toml", std::ios::binary) << text;
}

void testEntityPoolResolve() {
    const std::string global512 = "[d2rloader.advanced]\nentity_pool_mb = 512\n";
    const auto resolve = [](const char* openLoader, const fs::path& game, size_t warnings, uint32_t mb,
                            const char* what) {
        std::vector<std::string> got;
        const uint32_t resolved =
            olp::host::resolveEntityPoolMb(olp::host::parseLoaderConfig(openLoader), game, got);
        check(resolved == mb && got.size() == warnings, what);
    };

    const fs::path game = tempDir(L"resolve");
    resolve("", game, 0, 70, "resolve: neither file sets it");
    resolve("", fs::path(), 0, 70, "resolve: no game directory");
    writeConfig(game / L"mods" / L"some_mod", global512);
    resolve("", game, 0, 70, "resolve: a mod's d2rloader.toml is never read");

    writeConfig(game, global512);
    resolve("", game, 0, 512, "resolve: global d2rloader.toml when OpenLoader.toml omits it");
    resolve("[core]\nentity_pool_mb = \"big\"\n", game, 0, 512, "resolve: a non-integer OpenLoader.toml value");
    resolve("[core]\nentity_pool_mb = 128\n", game, 0, 128, "resolve: OpenLoader.toml wins");
    resolve("[core]\nentity_pool_mb = 70\n", game, 0, 70, "resolve: an explicit 70 wins over a global 512");

    writeConfig(game, "[d2rloader.advanced]\nentity_pool_mb = 4096\n");
    resolve("", game, 1, 2040, "resolve: the global value is clamped with a warning");
    writeConfig(game, global512 + "#" + std::string(1u << 20u, 'x'));
    resolve("", game, 1, 70, "resolve: a global file over 1 MiB warns and is ignored");

    std::error_code ec;
    fs::remove_all(game, ec);
}

struct SitePage {
    static constexpr size_t kSize = 64;
    static constexpr size_t kImm[4] = {5, 17, 32, 45};
    uint8_t* bytes = nullptr;

    SitePage() {
        bytes = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        if (!bytes) return;
        std::memset(bytes, 0xCC, kSize);
        put(0, {0xBA});
        put(1, {0xBA});
        put(2, {0x48, 0xC7, 0x43, 0x18});
        put(3, {0xBA});
    }
    ~SitePage() {
        if (bytes) VirtualFree(bytes, 0, MEM_RELEASE);
    }
    SitePage(const SitePage&) = delete;
    SitePage& operator=(const SitePage&) = delete;

    void put(size_t site, std::initializer_list<uint8_t> lead) {
        std::memcpy(bytes + kImm[site] - lead.size(), lead.begin(), lead.size());
        setImm(site, 0x04600000u);
    }
    void setImm(size_t site, uint32_t value) { std::memcpy(bytes + kImm[site], &value, sizeof value); }
    olp::host::EntityPoolPatchSites sites() const {
        olp::host::EntityPoolPatchSites s;
        for (size_t i = 0; i < 4; ++i) s.imm[i] = reinterpret_cast<uintptr_t>(bytes + kImm[i]);
        return s;
    }
    DWORD protection() const {
        MEMORY_BASIC_INFORMATION info{};
        return VirtualQuery(bytes, &info, sizeof info) ? info.Protect : 0;
    }
};

// Runs the resize on an execute-read page, like .text, and compares every byte with what is expected.
void testEntityPoolCase(const std::string& what, uint32_t poolMb, void (*damage)(SitePage&, olp::host::EntityPoolPatchSites&),
                        bool applied, bool noOp, uint32_t effectiveMb, const char* diagnostic) {
    SitePage page;
    if (!page.bytes) return check(false, what + ": allocate the site page");
    olp::host::EntityPoolPatchSites sites = page.sites();
    if (damage) damage(page, sites);

    uint8_t expected[SitePage::kSize];
    std::memcpy(expected, page.bytes, sizeof expected);
    if (applied) {
        const uint32_t bytes = effectiveMb << 20u;
        for (const size_t at : SitePage::kImm) std::memcpy(expected + at, &bytes, sizeof bytes);
    }
    DWORD old = 0;
    if (!VirtualProtect(page.bytes, 0x1000, PAGE_EXECUTE_READ, &old)) return check(false, what + ": protect the page");

    const olp::host::EntityPoolResizeResult got = olp::host::applyEntityPoolResize(sites, poolMb);
    check(got.applied == applied && got.noOp == noOp && got.effectiveMb == (applied ? effectiveMb : 70u),
          what + ": result");
    check(got.diagnostic.find(diagnostic) != std::string::npos, what + ": diagnostic (" + got.diagnostic + ")");
    check(std::memcmp(page.bytes, expected, sizeof expected) == 0, what + ": page bytes");
    check(page.protection() == PAGE_EXECUTE_READ, what + ": page protection restored");
}

void testEntityPoolResize() {
    testEntityPoolCase("resize 70", 70, nullptr, false, true, 70, "no-op");
    testEntityPoolCase("resize below stock", 0, nullptr, false, true, 70, "no-op");
    testEntityPoolCase("resize 256", 256, nullptr, true, false, 256, "patched 4/4 sites");
    testEntityPoolCase("resize 2040", 2040, nullptr, true, false, 2040, "patched 4/4 sites");
    testEntityPoolCase("resize above the maximum", 4096, nullptr, true, false, 2040, "patched 4/4 sites");
    testEntityPoolCase("resize with a wrong opcode at site 2", 256,
                       [](SitePage& p, olp::host::EntityPoolPatchSites&) { p.bytes[SitePage::kImm[2] - 4] = 0x49; },
                       false, false, 70, "imm[2]");
    testEntityPoolCase("resize with a wrong imm32 at site 3", 256,
                       [](SitePage& p, olp::host::EntityPoolPatchSites&) { p.setImm(3, 0x04700000u); }, false, false,
                       70, "imm[3]");
    testEntityPoolCase("resize with a null site", 256,
                       [](SitePage&, olp::host::EntityPoolPatchSites& s) { s.imm[1] = 0; }, false, false, 70, "imm[1]");
}

std::wstring selfExePath() {
    std::wstring buf(MAX_PATH, L'\0');
    DWORD n = 0;
    while ((n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()))) == buf.size()) {
        buf.resize(buf.size() * 2);
    }
    buf.resize(n);
    return buf;
}

std::string utf8(const fs::path& p) {
    const std::u8string s = p.u8string();
    return {s.begin(), s.end()};
}

// Opens the real host on <dir>, then faults in gameplay. Returns only when the setup failed.
int runChild(const fs::path& dir) {
    const olp_host_api* api = olp_host_get_api(OLP_HOST_API_VERSION);
    if (!api) return 90;
    const std::string log = utf8(dir / L"host.log");
    const std::string config = utf8(dir / L"OpenLoader.toml");
    std::string manifestPath = OLP_PINNED_MANIFEST_DIR;
    const char* bindingsPath = OLP_PINNED_BINDINGS;
    if (manifestPath.empty()) {
        const fs::path synManifest = dir / L"manifest";
        fs::create_directories(synManifest);
        std::ofstream(synManifest / L"boot.toml", std::ios::binary) << "[image]\nkey = \"d2r-91923-clean\"\n";
        manifestPath = utf8(synManifest);
        bindingsPath = nullptr;
    }
    olp_host_open_args oa{};
    oa.structSize = sizeof oa;
    oa.netPolicy = OLP_NET_LOOPBACK;
    oa.profileName = "d2r-91923-clean";
    oa.manifestPath = manifestPath.c_str();
    oa.bindingsPath = (bindingsPath && *bindingsPath) ? bindingsPath : nullptr;
    oa.logPath = log.c_str();
    oa.imagePath = "d2r-91923-clean.exe";
    oa.configPath = fs::exists(dir / L"OpenLoader.toml") ? config.c_str() : nullptr;
    char err[512] = {};
    if (api->open(&oa, err, sizeof err) != OL_OK) {
        std::fprintf(stderr, "FAIL: api->open: %s\n", err);
        return 91;
    }
    (void)olp::host::combatTable();
    olp::host::combatGameplay(true);
    olp::host::faultEndProcess("loader_config_test");
}

size_t countDumps(const fs::path& crash) {
    std::error_code ec;
    size_t n = 0;
    for (const fs::directory_entry& e : fs::directory_iterator(crash, ec)) {
        const std::wstring name = e.path().filename().native();
        if (name.starts_with(L"combat-") && name.ends_with(L".dmp") && e.file_size(ec) > 0) ++n;
    }
    return n;
}

// The crash folder is next to the module that holds the host, so every case runs its own copy of this exe.
void testFaultDump(const char* what, const char* config, bool expectDump) {
    const fs::path dir = fs::temp_directory_path() / (L"olp_loader_config_test_" + std::to_wstring(GetCurrentProcessId()) +
                                                      L"_" + std::to_wstring(GetTickCount64()));
    fs::create_directories(dir);
    const fs::path exe = dir / L"child.exe";
    if (!CopyFileW(selfExePath().c_str(), exe.c_str(), TRUE)) return check(false, std::string(what) + ": copy the test exe");
    if (config) std::ofstream(dir / L"OpenLoader.toml", std::ios::binary) << config;

    std::wstring cmd = L"\"" + exe.native() + L"\" --child \"" + dir.native() + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    DWORD code = 0;
    if (CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        if (WaitForSingleObject(pi.hProcess, 60000) != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 1);
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }

    std::ifstream in(dir / L"host.log", std::ios::binary);
    const std::string log{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    in.close();
    const std::string name = what;
    check(code == kCrashExitCode, name + ": end_process exits with 0xD2F0 (got " + std::to_string(code) + ")");
    check(countDumps(dir / L"crash") == (expectDump ? 1u : 0u),
          name + (expectDump ? ": one combat-*.dmp written" : ": no combat-*.dmp written"));
    check(expectDump || !fs::exists(dir / L"crash"), name + ": crash folder only exists with a dump");
    check(log.find(expectDump ? "local dump written" : "crash dumps are disabled") != std::string::npos,
          name + ": the fault line says what happened");
    std::error_code ec;
    fs::remove_all(dir, ec);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc == 3 && std::wcscmp(argv[1], L"--child") == 0) return runChild(argv[2]);
    testParsing();
    testEntityPoolParsing();
    testEntityPoolResolve();
    testEntityPoolResize();
    testFaultDump("no config file", nullptr, true);
    testFaultDump("config without the key", "[core]\nlog_level = \"info\"\n", true);
    testFaultDump("crash_dumps = true", "[core]\ncrash_dumps = true\n", true);
    testFaultDump("crash_dumps = false", "[core]\ncrash_dumps = false\n", false);
    std::printf("%s (%d failures)\n", g_failures ? "FAILED" : "PASSED", g_failures);
    return g_failures ? 1 : 0;
}
