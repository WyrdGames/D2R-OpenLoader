// PRIVATE. ol_private_launch.exe: the public ol_mapper_core flow plus the private host DLL, its image
// profiles (D2RCore.dll -> OpenLoaderCompatCore.dll redirect), game-argument passthrough and fail-closed
// checks (DC-3 marker, fakegame marker, binding anchors, OL-READY, sites restored).

#include "../clean91923/clean91923_bss_pe.hpp"
#include "core_loader.h"
#include "launch_util.hpp"
#include "ol_mapper/cli.h"
#include "ol_mapper/game_data.h"
#include "ol_mapper/handoff.h"
#include "ol_mapper/image_guard.h"
#include "ol_mapper/log.h"
#include "ol_mapper/mapper.h"
#include "ol_mapper/pe_validate.h"
#include "ol_mapper/process_identity.h"
#include "olp/host_api.h"
#include "pinned_integrity.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#pragma comment(lib, "user32.lib")

namespace {

namespace fs = std::filesystem;
using namespace ol::mapper;
using olp::launch::actionable;
using olp::launch::isFile;
using olp::launch::quoteArg;
using olp::launch::toUtf8;
using olp::launch::utf8Path;
using olp::launch::widen;

constexpr int kExitHostLoad = 40;
constexpr int kExitHostOpen = 41;
constexpr int kExitDc3Marker = 42;
constexpr int kExitNotFakegame = 43;
constexpr int kExitCompatLoad = 44;
constexpr int kExitBind = 45;
constexpr int kExitNotReady = 46;
constexpr int kExitClose = 47;
constexpr int kExitHandoff = 48;
constexpr int kExitEntryExport = 49;
static_assert(OLP_EXIT_GAME_ALLOCATOR == kExitEntryExport + 1, "host exit code joins the launcher's list");
constexpr int kExitIntegrityManifest = OLP_EXIT_GAME_ALLOCATOR + 1;
constexpr int kExitIntegrityBindings = OLP_EXIT_GAME_ALLOCATOR + 2;

constexpr char kFakegameMarker[] = "OpenLoader fakegame marker v1";
constexpr char kDc3MarkerText[] = "DC-3 block verified";

constexpr char kReextract[] =
    "reinstall OpenLoader and the Custom Pack into <D2R>\\OpenLoader\\, keeping its folder layout";
constexpr char kReportLog[] = "send OpenLoader\\logs\\ol-launch.log and the exit code to the OpenLoader maintainer";

using olp::launch::PrivateArgs;
using olp::launch::splitArgs;
static_assert(olp::launch::kNetPolicyLoopback == OLP_NET_LOOPBACK, "net policy loopback must match host_api.h");
static_assert(olp::launch::kNetPolicyLan == OLP_NET_LAN, "net policy lan must match host_api.h");

const olp_host_api* g_api = nullptr;
const char* g_profileName = nullptr; // set once the host session is open
std::atomic_flag g_resultPrinted = ATOMIC_FLAG_INIT;
bool g_identityMatched = false;
std::optional<bool> g_imageTypeMemImage; // empty until the image is mapped

// ---- launcher log: buffered until the host session owns the log file ------------

struct PendingLine {
    int32_t level;
    std::string text;
};

std::vector<PendingLine> g_pendingLog;  // not yet printed anywhere
std::vector<std::string> g_launchLines; // every launcher line, for a log file the host never wrote
bool g_hostLogRoute = false;
std::string g_logPath;
std::string g_fatalMessage;
int g_fatalExit = 0;
bool g_noDialogsFlag = false;

const char* levelName(int32_t level) {
    switch (level) {
    case OL_LOG_TRACE: return "TRACE";
    case OL_LOG_DEBUG: return "DEBUG";
    case OL_LOG_INFO: return "INFO";
    case OL_LOG_WARN: return "WARN";
    default: return "ERROR";
    }
}

std::string formatLine(int32_t level, const std::string& text) {
    return std::string("[") + levelName(level) + "] [olp-launch] " + text;
}

void sayLine(int32_t level, const std::string& text) {
    g_launchLines.push_back(formatLine(level, text));
    if (g_hostLogRoute) g_api->log(level, "olp-launch", text.c_str());
    else g_pendingLog.push_back({level, text});
}

void say(int32_t level, const char* fmt, ...) {
    char line[2048];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    sayLine(level, line);
}

// From here on lines go through the host sink (stderr, plus the log file once the host opened it).
void routeLogToHost() {
    g_hostLogRoute = true;
    for (const PendingLine& l : g_pendingLog) g_api->log(l.level, "olp-launch", l.text.c_str());
    g_pendingLog.clear();
}

// Lines the host never saw reach stderr; a log file the host left empty receives every launcher line.
void finishLaunchLog() {
    for (const PendingLine& l : g_pendingLog) std::fprintf(stderr, "%s\n", formatLine(l.level, l.text).c_str());
    std::fflush(stderr);
    g_pendingLog.clear();
    if (g_logPath.empty() || g_launchLines.empty() || g_fatalMessage.empty()) return;
    std::error_code ec;
    const auto size = fs::file_size(utf8Path(g_logPath), ec);
    if (!ec && size > 0) return;
    std::string err;
    if (!olp::launch::writeLines(g_logPath, g_launchLines, err)) std::fprintf(stderr, "[ERROR] [olp-launch] %s\n", err.c_str());
}

// Logs every line of an actionable message at ERROR and keeps the first one for the startup error dialog.
int fail(int exitCode, const std::string& message) {
    size_t pos = 0;
    for (;;) {
        const size_t nl = message.find('\n', pos);
        sayLine(OL_LOG_ERROR, message.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos));
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    if (g_fatalMessage.empty()) {
        g_fatalMessage = message;
        g_fatalExit = exitCode;
    }
    return exitCode;
}

bool dialogsSuppressed() {
    return g_noDialogsFlag || olp::launch::envFlagOn(olp::launch::envUtf8(L"OPENLOADER_NO_DIALOGS"));
}

void showStartupErrorDialog() {
    if (g_fatalMessage.empty() || dialogsSuppressed()) return;
    std::string text = "OpenLoader could not start (exit code " + std::to_string(g_fatalExit) + ").\n\n" + g_fatalMessage;
    if (!g_logPath.empty()) text += "\n\nLog: " + g_logPath;
    MessageBoxW(nullptr, widen(text).c_str(), L"OpenLoader — Startup Error", MB_OK | MB_ICONERROR);
}

std::string exeDir() {
    std::wstring buf(MAX_PATH, L'\0');
    DWORD n = 0;
    while ((n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()))) == buf.size())
        buf.resize(buf.size() * 2);
    buf.resize(n);
    return toUtf8(fs::path(buf).parent_path());
}

bool fakegameMarker(const std::vector<uint8_t>& file, const ParsedImage& img) {
    for (uint16_t i = 0; i < img.numSections; ++i) {
        const SectionHeader& s = img.sections[i];
        if (std::strncmp(s.Name, ".olfake", 8) != 0) continue;
        return s.PointerToRawData + sizeof kFakegameMarker <= file.size() &&
               s.SizeOfRawData >= sizeof kFakegameMarker &&
               std::memcmp(file.data() + s.PointerToRawData, kFakegameMarker, sizeof kFakegameMarker) == 0;
    }
    return false;
}

bool dc3MarkerPresent(const std::string& path) {
    std::ifstream f(utf8Path(path));
    std::string first;
    return f && std::getline(f, first) && first.rfind(kDc3MarkerText, 0) == 0;
}

bool writeFileAtomically(const fs::path& targetPath, const std::vector<uint8_t>& bytes, std::string& err) {
    static std::atomic<uint64_t> tmpCounter{0};
    const DWORD pid = GetCurrentProcessId();
    const ULONGLONG tick = GetTickCount64();
    fs::path tmpPath;
    HANDLE h = INVALID_HANDLE_VALUE;
    DWORD createErr = ERROR_FILE_EXISTS;
    for (int attempt = 0; attempt < 32; ++attempt) {
        const uint64_t seq = tmpCounter.fetch_add(1, std::memory_order_relaxed) + 1;
        tmpPath = fs::path(targetPath.native() + L".tmp." + std::to_wstring(pid) + L"." +
                           std::to_wstring(tick) + L"." + std::to_wstring(seq));
        h = CreateFileW(tmpPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) break;
        createErr = GetLastError();
        if (createErr != ERROR_FILE_EXISTS) break;
    }
    if (h == INVALID_HANDLE_VALUE) {
        err = "CreateFileW(" + toUtf8(tmpPath) + ") failed: " + olp::launch::win32ErrorText(createErr);
        return false;
    }
    const uint8_t* ptr = bytes.data();
    size_t remaining = bytes.size();
    while (remaining > 0) {
        const DWORD chunk = remaining > 0x40000000u ? 0x40000000u : static_cast<DWORD>(remaining);
        DWORD written = 0;
        if (!WriteFile(h, ptr, chunk, &written, nullptr) || written == 0) {
            const DWORD gle = GetLastError();
            CloseHandle(h);
            DeleteFileW(tmpPath.c_str());
            err = "WriteFile(" + toUtf8(tmpPath) + ") failed: " + olp::launch::win32ErrorText(gle);
            return false;
        }
        ptr += written;
        remaining -= written;
    }
    if (!FlushFileBuffers(h)) {
        const DWORD gle = GetLastError();
        CloseHandle(h);
        DeleteFileW(tmpPath.c_str());
        err = "FlushFileBuffers(" + toUtf8(tmpPath) + ") failed: " + olp::launch::win32ErrorText(gle);
        return false;
    }
    CloseHandle(h);
    const DWORD targetAttrs = GetFileAttributesW(targetPath.c_str());
    if (targetAttrs != INVALID_FILE_ATTRIBUTES && (targetAttrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        DeleteFileW(tmpPath.c_str());
        err = "refused to replace reparse point at " + toUtf8(targetPath);
        return false;
    }
    if (!MoveFileExW(tmpPath.c_str(), targetPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD gle = GetLastError();
        DeleteFileW(tmpPath.c_str());
        err = "MoveFileExW(" + toUtf8(tmpPath) + " -> " + toUtf8(targetPath) + ") failed: " +
              olp::launch::win32ErrorText(gle);
        return false;
    }
    return true;
}

const char* gameDataRemedy(int rc) {
    switch (rc) {
    case kExitBuildMetadata:
        return ".build.info and Data\\ describe different builds: let Battle.net finish updating, or repair the "
               "game, then retry";
    case kExitDataBuildRefused:
        return "your D2R data build is marked incompatible in OpenLoader\\data-builds.toml, blocked by "
               "--strict-data-build (or untested = \"refuse\"), or OpenLoader\\data-builds.toml is unreadable or "
               "malformed: check OpenLoader\\data-builds.toml in <D2R>\\OpenLoader\\, drop --strict-data-build when "
               "testing an unlisted build, or launch via launch_custom_pack.bat from <D2R>\\OpenLoader\\ with an "
               "OpenLoader + Custom Pack release made for your D2R build";
    default:
        return "point --game-dir at a complete D2R install holding .build.info and the Data\\ folder "
               "(launch_custom_pack.bat and <D2R>\\OpenLoader\\ol_private_launch.exe use the folder above "
               "OpenLoader\\); repair the game in Battle.net if Data\\ is missing";
    }
}

struct BuildMetadata {
    std::string version;
    std::string build;
    uint32_t dataBuildNumber = 0;
    const char* source = "none";
};

// The install's detected data build wins; the profile's image build fills whatever it did not provide.
BuildMetadata resolveBuildMetadata(const GameDataReport& report, const olp_profile_desc& profile) {
    BuildMetadata m;
    if (report.ok) {
        m.version = report.version;
        m.build = report.dataBuild != 0 ? std::to_string(report.dataBuild) : report.configBuildName;
        m.dataBuildNumber = report.dataBuild;
        m.source = "game-data";
    } else if (profile.defaultGameVersion || profile.defaultGameBuild || profile.defaultDataBuildNumber) {
        m.source = "profile-fallback";
    }
    if (m.version.empty() && profile.defaultGameVersion) m.version = profile.defaultGameVersion;
    if (m.build.empty() && profile.defaultGameBuild) m.build = profile.defaultGameBuild;
    if (m.dataBuildNumber == 0) m.dataBuildNumber = profile.defaultDataBuildNumber;
    return m;
}

void* mappedExport(uint8_t* base, uint32_t sizeOfImage, const char* name) {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    const IMAGE_DATA_DIRECTORY& d = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!d.VirtualAddress || d.VirtualAddress + sizeof(IMAGE_EXPORT_DIRECTORY) > sizeOfImage) return nullptr;
    const auto* ex = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(base + d.VirtualAddress);
    const auto* names = reinterpret_cast<const uint32_t*>(base + ex->AddressOfNames);
    const auto* ords = reinterpret_cast<const uint16_t*>(base + ex->AddressOfNameOrdinals);
    const auto* funcs = reinterpret_cast<const uint32_t*>(base + ex->AddressOfFunctions);
    for (uint32_t i = 0; i < ex->NumberOfNames; ++i) {
        if (std::strcmp(reinterpret_cast<const char*>(base + names[i]), name) != 0) continue;
        if (ords[i] >= ex->NumberOfFunctions || funcs[ords[i]] >= sizeOfImage) return nullptr;
        return base + funcs[ords[i]];
    }
    return nullptr;
}


struct Teardown {
    CoreModule* core = nullptr;
    bool attached = false;
    bool hostBound = false;
    MappedImage* mapped = nullptr;
    const ParsedImage* img = nullptr;
    HandoffProfile* profile = nullptr;
    std::recursive_mutex mutex;
    bool detaching = false;
    bool finished = false;
    int detachErrorCode = 0;
    int finalExitCode = 0;

    void detach() {
        std::lock_guard lock(mutex);
        detachLocked();
    }

    int finish(int exitCode, bool exitingProcess = false) {
        std::lock_guard lock(mutex);
        if (finished) return finalExitCode;
        finished = true;
        detachLocked();
        if (exitCode == 0 && detachErrorCode != 0) exitCode = detachErrorCode;
        if (hostBound) {
            char err[512] = {};
            if (g_api->close(err, sizeof err) != OL_OK) {
                std::fprintf(stderr, "[olp-launch] close: %s\n", err);
                if (exitCode == 0) exitCode = kExitClose;
            }
            hostBound = false;
        }
        if (core) {
            unloadCore(*core);
            core = nullptr;
        }
        if (profile && profile->teardown) profile->teardown(profile->context);
        // On ExitProcess, background game threads may still execute in the mapped image until the OS terminates them.
        if (!exitingProcess && mapped && mapped->base) freeMappedImage(*mapped, *img);
        finalExitCode = exitCode;
        return exitCode;
    }

private:
    void detachLocked() {
        if (!attached || detaching) return;
        detaching = true;
        g_api->beginShutdown();
        const int32_t rc = core->detach();
        if (rc != OL_OK) {
            say(OL_LOG_ERROR, "ol_host_detach returned %d", rc);
            detachErrorCode = kExitClose;
        }
        attached = false;
        detaching = false;
    }
};

void printResult(const char* profile, int exitCode);

void shutdownStageCallback(void* context) {
    auto* td = static_cast<Teardown*>(context);
    if (td) td->detach();
}

int exitTeardownCallback(int exitCode, void* context) {
    auto* td = static_cast<Teardown*>(context);
    const int finalCode = td ? td->finish(exitCode, true) : exitCode;
    if (g_profileName && !g_resultPrinted.test_and_set(std::memory_order_acq_rel)) {
        printResult(g_profileName, finalCode);
    }
    return finalCode;
}

void printResult(const char* profile, int exitCode) {
    olp_host_stats st{};
    st.structSize = sizeof st;
    g_api->stats(&st);
    std::printf(
        "OLP-RESULT profile=%s exit=%d ready=%u bindings=%u stubbed=%u anchors=%u unanchored=%u compat_exports=%u/%u "
        "compat_slots=%u/%u compat_forwarders=%u compat_fwd_mismatch=%u drivers=%u frames=%llu ui=%llu "
        "create=%llu destroy=%llu tasks_posted=%llu tasks_run=%llu tasks_discarded=%llu guard_sites=%u "
        "sites_restored=%u/%u error_lines=%u identity=%d image_type=%s\n",
        profile, exitCode, st.ready, st.bindingsLoaded, st.bindingsStubbed, st.anchorsVerified, st.unanchored,
        st.compat.exportsRegistered, st.compat.exportsExpected, st.compat.slotsFilled, st.compat.thunkSlots,
        st.compat.forwarders, st.compat.forwarderMismatches, st.driversInstalled,
        static_cast<unsigned long long>(st.frames), static_cast<unsigned long long>(st.uiFrames),
        static_cast<unsigned long long>(st.gameCreates), static_cast<unsigned long long>(st.gameDestroys),
        static_cast<unsigned long long>(st.tasksPosted), static_cast<unsigned long long>(st.tasksRun),
        static_cast<unsigned long long>(st.tasksDiscarded), st.guardSites, st.sitesRestored, st.sitesChecked,
        st.errorLines, g_identityMatched ? 1 : 0,
        !g_imageTypeMemImage ? "none" : *g_imageTypeMemImage ? "mem_image" : "other");
    std::fflush(stdout);
}

// A missing --config is created from the shipped <config>.example, so an upgrade never overwrites the user's copy.
int prepareConfig(const std::string& configPath) {
    if (configPath.empty() || isFile(configPath)) return kExitOk;
    const std::string example = configPath + ".example";
    if (!isFile(example)) {
        return fail(kExitUsage, actionable("config file not found (passed with --config)", configPath,
                                           std::string("create it from OpenLoader.toml.example, or ") + kReextract +
                                               ", or drop --config to run with defaults"));
    }
    // CopyFileW, not std::filesystem::copy_file: MSVC's uses CopyFile2, which Wine does not implement.
    if (!CopyFileW(widen(example).c_str(), widen(configPath).c_str(), TRUE)) {
        const DWORD gle = GetLastError();
        return fail(kExitUsage,
                    actionable("cannot create the config from " + example + " (" + olp::launch::win32ErrorText(gle) + ")",
                               configPath, "copy OpenLoader.toml.example to OpenLoader.toml yourself, or make the "
                                           "OpenLoader folder writable"));
    }
    say(OL_LOG_INFO, "first run: created %s from %s", configPath.c_str(), example.c_str());
    return kExitOk;
}

int run(const std::vector<std::string>& argv) {
    for (const std::string& a : argv) {
        if (a == "--") break;
        if (a == "--no-dialogs") g_noDialogsFlag = true;
    }
    const char* const usageFix =
        "run OpenLoader\\launch_custom_pack.bat --help (or OpenLoader\\ol_private_launch.exe --help) for the "
        "supported options";
    PrivateArgs p;
    std::string err;
    if (!splitArgs(argv, p, err)) return fail(kExitUsage, actionable("invalid command line: " + err, {}, usageFix));
    const std::string dir = exeDir();
    const olp::launch::PreCliFlags preFlags = olp::launch::scanPreCliFlags(p.rest);
    std::string defaultImage;
    std::string defaultGameDir;
    bool imageDefaulted = false;
    std::vector<const char*> parseArgv;
    parseArgv.reserve(p.rest.size() + 4);
    parseArgv.push_back(p.rest[0]);
    if (!preFlags.hasHelp) {
        if (!preFlags.hasImage) {
            defaultImage = preFlags.hasProfile
                               ? olp::launch::defaultOverlayImageForProfile(dir, preFlags.profileValue)
                               : olp::launch::defaultOverlayImage(dir);
            if (!defaultImage.empty()) {
                imageDefaulted = true;
                parseArgv.push_back("--image");
                parseArgv.push_back(defaultImage.c_str());
            }
        }
        const std::string effectiveProfile =
            preFlags.hasProfile ? preFlags.profileValue
                                : (imageDefaulted ? std::string(olp::launch::defaultOverlayProfile(dir)) : std::string());
        if (!preFlags.hasGameDir && olp::launch::isOverlayProfile(effectiveProfile)) {
            defaultGameDir = olp::launch::defaultOverlayGameDir(dir);
            if (!defaultGameDir.empty()) {
                parseArgv.push_back("--game-dir");
                parseArgv.push_back(defaultGameDir.c_str());
            }
        }
    }
    parseArgv.insert(parseArgv.end(), p.rest.begin() + 1, p.rest.end());
    CliArgs args = parseCli(static_cast<int>(parseArgv.size()), parseArgv.data());
    if (args.helpRequested) {
        std::fputs(ol::mapper::cliUsage(), stdout);
        std::fputs("\nHost options:\n"
                   "  --host <dll>            path to ol_private_host.dll\n"
                   "  --bindings <file>       path to profile binding table (.toml)\n"
                   "  --patch-table <path>    path to external clean91923.olpatch patch table\n"
                   "                          (auto-discovered when omitted for d2r-91923-clean)\n"
                   "  --dc3-marker <file>     path to DC-3 firewall verification marker\n"
                   "  --net-policy <mode>     network guard policy: loopback (default) or lan\n"
                   "  --game-args <string>    extra game command-line arguments\n"
                   "  --stop-before-entry     stop after attach/handoff without calling game entry\n",
                   stdout);
        return 0;
    }
    if (!args.valid) return fail(kExitUsage, actionable("invalid command line: " + args.errorMsg, {}, usageFix));
    if (args.noDialogs) SetEnvironmentVariableW(L"OPENLOADER_NO_DIALOGS", L"1");

    // Normalize explicit paths first so relative CLI paths expose parent dirs to overlay auto-discovery.
    for (std::string* path : {&args.imagePath, &args.manifestPath, &args.gameDir})
        *path = olp::launch::absoluteUtf8(*path);

    olp::launch::OverlayArgs overlay{
        args.imagePath, args.profileName, args.manifestPath, p.bindings,
        args.configPath, args.gameDir, args.dataPolicyPath, p.patchTable,
    };
    olp::launch::applyOverlayDefaults(dir, imageDefaulted, overlay);
    args.imagePath = std::move(overlay.imagePath);
    args.profileName = std::move(overlay.profileName);
    args.manifestPath = std::move(overlay.manifestPath);
    p.bindings = std::move(overlay.bindingsPath);
    args.configPath = std::move(overlay.configPath);
    args.gameDir = std::move(overlay.gameDir);
    args.dataPolicyPath = std::move(overlay.dataPolicyPath);
    p.patchTable = std::move(overlay.patchTablePath);

    // Every path is made absolute now: the launcher enters --game-dir before the image runs.
    for (std::string* path : {&args.imagePath, &args.manifestPath, &args.configPath, &args.pluginDir, &args.logPath,
                              &args.gameDir, &args.dataPolicyPath, &p.hostDll, &p.bindings, &p.patchTable,
                              &p.dc3Marker})
        *path = olp::launch::absoluteUtf8(*path);

    if (!args.logPath.empty()) {
        if (!olp::launch::writeLines(args.logPath, {}, err)) {
            return fail(kExitHostOpen, actionable("cannot create the launch log: " + err, args.logPath,
                                                  "make the OpenLoader\\logs folder writable (not read-only, not "
                                                  "blocked by antivirus or Controlled Folder Access), or pass --log "
                                                  "with a writable path"));
        }
        g_logPath = args.logPath;
    }

    const olp::launch::ModArg gameMod = olp::launch::findModArg(p.gameTokens);
    if (!gameMod.error.empty()) return fail(kExitUsage, gameMod.error);
    for (const std::string* mod : std::initializer_list<const std::string*>{&args.modName, gameMod.name ? &*gameMod.name : nullptr}) {
        if (!mod || mod->empty()) continue;
        if (const std::string e = olp::launch::validateModName(*mod); !e.empty()) return fail(kExitUsage, e);
    }
    if (!args.modName.empty() && gameMod.name && *gameMod.name != args.modName) {
        return fail(kExitUsage, actionable("--mod " + args.modName + " conflicts with -mod " + *gameMod.name +
                                               " in the game arguments",
                                           {}, "pass the mod name once"));
    }
    const std::string activeMod = !args.modName.empty() ? args.modName : gameMod.name.value_or("");
    if (!activeMod.empty()) {
        if (!gameMod.name) p.gameArgs = "-mod " + quoteArg(activeMod) + (p.gameArgs.empty() ? "" : " " + p.gameArgs);
        olp::launch::setEnvUtf8(L"D2RCORE_ACTIVE_MOD", activeMod);
        olp::launch::setEnvUtf8(L"OPENLOADER_ACTIVE_MOD", activeMod);
    } else {
        SetEnvironmentVariableW(L"D2RCORE_ACTIVE_MOD", nullptr);
        SetEnvironmentVariableW(L"OPENLOADER_ACTIVE_MOD", nullptr);
    }

    if (!args.gameDir.empty()) {
        if (!olp::launch::isDir(args.gameDir))
            return fail(kExitGameData, actionable("game folder not found", args.gameDir, gameDataRemedy(kExitGameData)));
        if (!activeMod.empty()) {
            if (const std::string e = olp::launch::checkModDir(args.gameDir, activeMod); !e.empty())
                return fail(kExitUsage, e);
        }
    }
    if (const int rc = prepareConfig(args.configPath); rc != kExitOk) return rc;
    if (!isFile(args.imagePath)) {
        return fail(kExitUsage, actionable("game image not found", args.imagePath,
                                           std::string(kReextract) +
                                               " (the decoded image ships in OpenLoader\\image\\), or pass --image "
                                               "with the correct path"));
    }
    const std::string& manifestPath = args.manifestPath;
    {
        std::error_code ec;
        if (!fs::exists(utf8Path(manifestPath), ec)) {
            return fail(kExitHostOpen,
                        actionable("owner manifest not found", manifestPath,
                                   std::string(kReextract) +
                                       " (manifests ship in OpenLoader\\manifests\\<profile> or "
                                       "OpenLoader\\owner-manifests\\<profile>), or pass --manifest with the correct "
                                       "path"));
        }
    }
    if (!p.bindings.empty() && !isFile(p.bindings)) {
        return fail(kExitHostOpen, actionable("binding table not found", p.bindings,
                                              std::string(kReextract) +
                                                  " (binding tables ship in OpenLoader\\bindings\\), or pass "
                                                  "--bindings with the correct path"));
    }
    if (p.patchTableExplicit && !isFile(p.patchTable)) {
        return fail(kExitHostOpen,
                    actionable("patch table not found (passed with --patch-table)", p.patchTable,
                               "verify the path to clean91923.olpatch or omit --patch-table to auto-discover it"));
    }

    if (p.hostDll.empty()) p.hostDll = toUtf8(utf8Path(dir) / "ol_private_host.dll");
    if (p.dc3Marker.empty()) p.dc3Marker = toUtf8(utf8Path(dir) / "dc3-verified.marker");

    HMODULE host = LoadLibraryW(widen(p.hostDll).c_str());
    if (!host) {
        const DWORD gle = GetLastError();
        return fail(kExitHostLoad, actionable("cannot load the OpenLoader host DLL: " + olp::launch::win32ErrorText(gle),
                                              p.hostDll,
                                              std::string(kReextract) +
                                                  " so ol_private_host.dll is in OpenLoader\\ (or pass --host); if "
                                                  "the file is there, unblock the zip (Properties > Unblock) and "
                                                  "allow it in your antivirus"));
    }
    const auto getApi = reinterpret_cast<olp_host_get_api_fn>(GetProcAddress(host, "olp_host_get_api"));
    g_api = getApi ? getApi(OLP_HOST_API_VERSION) : nullptr;
    if (!g_api || g_api->structSize < sizeof(olp_host_api)) {
        g_api = nullptr;
        return fail(kExitHostLoad, actionable("the host DLL does not provide host API version " +
                                                  std::to_string(OLP_HOST_API_VERSION),
                                              p.hostDll,
                                              std::string("ol_private_host.dll and ol_private_launch.exe come from "
                                                          "different OpenLoader builds: ") +
                                                  kReextract));
    }

    size_t profileCountHost = 0;
    const olp_profile_desc* descs = g_api->profiles(&profileCountHost);
    static std::vector<std::unique_ptr<ImportRedirect[]>> redirectStore;
    static std::vector<std::unique_ptr<HandoffProfile>> profileStore;
    for (size_t i = 0; i < profileCountHost; ++i) {
        auto redirects = std::make_unique<ImportRedirect[]>(2);
        redirects[0] = {descs[i].redirectFrom, descs[i].compatDll};
        redirects[1] = {nullptr, nullptr};
        auto hp = std::make_unique<HandoffProfile>(
            HandoffProfile{descs[i].name, descs[i].imageKey, descs[i].redirectFrom ? redirects.get() : nullptr,
                           nullptr, nullptr, nullptr});
        registerProfile(hp.get());
        redirectStore.push_back(std::move(redirects));
        profileStore.push_back(std::move(hp));
    }
    if (args.profileName.empty()) {
        return fail(kExitProfile, actionable("--profile is required (" + std::to_string(profileCountHost) +
                                                 " profiles registered)",
                                             {}, usageFix));
    }
    HandoffProfile* profile = ol::mapper::findProfile(args.profileName.c_str());
    const olp_profile_desc* desc = nullptr;
    for (size_t i = 0; i < profileCountHost; ++i)
        if (std::strcmp(descs[i].name, args.profileName.c_str()) == 0) desc = &descs[i];
    if (!profile || !desc) {
        return fail(kExitProfile, actionable("profile not found: " + args.profileName, p.hostDll,
                                             "this host DLL does not support that profile: use the OpenLoader "
                                             "release made for your D2R build"));
    }

    // A pinned image key: exact owner-manifest set and bytes and binding table bytes, before anything reads them.
    const olp::integrity::PinSet* pins = olp::integrity::findBuiltinPins(desc->imageKey);
    const bool pinned = pins != nullptr;
    std::vector<olp::integrity::VerifiedFile> verifiedManifest;
    if (pinned) {
        // The host log is not open yet; the refusal goes to stderr and to --log, in the host's line format.
        const auto refuse = [&](int code, const std::string& what) {
            const std::string line = "[ERROR] [olp-launch] [OL-INTEGRITY] REFUSED: " + what + "; nothing mapped\n";
            std::fputs(line.c_str(), stderr);
            std::FILE* log = nullptr;
            if (!args.logPath.empty() && _wfopen_s(&log, widen(args.logPath).c_str(), L"wb") == 0 && log) {
                std::fputs(line.c_str(), log);
                std::fclose(log);
            }
            return code;
        };
        olp::integrity::Result r = olp::integrity::readVerifiedManifestDir(*pins, utf8Path(manifestPath), verifiedManifest);
        if (!r.ok()) return refuse(kExitIntegrityManifest, r.diagnostic);
        if (p.bindings.empty())
            return refuse(kExitIntegrityBindings, std::string("profile ") + desc->name + " needs --bindings with its pinned table");
        std::string bindingBytes;
        r = olp::integrity::readVerifiedBindings(*pins, utf8Path(p.bindings), bindingBytes);
        if (!r.ok()) return refuse(kExitIntegrityBindings, r.diagnostic);
    }
    olp_host_open_args oa{};
    oa.structSize = sizeof oa;
    oa.netPolicy = p.netPolicy;
    oa.profileName = desc->name;
    oa.manifestPath = manifestPath.c_str();
    oa.bindingsPath = p.bindings.c_str();
    oa.logPath = args.logPath.c_str();
    oa.imagePath = args.imagePath.c_str();
    oa.gameArgs = p.gameArgs.c_str();
    oa.configPath = args.configPath.empty() ? nullptr : args.configPath.c_str();
    oa.netPolicyExplicit = p.netPolicyExplicit ? 1u : 0u;
    oa.patchTablePath = p.patchTable.empty() ? nullptr : p.patchTable.c_str();
    oa.patchTableSha256 = nullptr;
    char herr[512] = {};
    const int32_t openRc = g_api->open(&oa, herr, sizeof herr);
    routeLogToHost();
    if (openRc != OL_OK) {
        return fail(kExitHostOpen, actionable(std::string("host open failed: ") + herr, manifestPath,
                                              std::string("the manifest, binding table, patch table and image must "
                                                          "come from the same OpenLoader release: ") +
                                                  kReextract));
    }
    g_profileName = desc->name;
    if (pinned)
        say(OL_LOG_INFO, "[OL-INTEGRITY] pinned %s: %zu owner manifest files and the binding table match the build",
            pins->imageKey, verifiedManifest.size());

    if (!args.gameDir.empty()) {
        const std::string d2rloaderToml = olp::launch::d2rloaderConfigPath(args.gameDir);
        if (isFile(d2rloaderToml)) {
            say(OL_LOG_INFO, "D2RLoader settings found at %s: inherited read-only; OpenLoader never modifies "
                             "D2RLoader files", d2rloaderToml.c_str());
        }
    }

    // Same game-data preflight as the public launcher, before the image is read; its lines go to the host log.
    GameDataReport gameData;
    if (!args.gameDir.empty()) {
        const std::wstring tempFallback = args.logPath.empty() ? std::wstring{} : utf8Path(args.logPath).parent_path().native();
        std::FILE* buf = olp::launch::openTempFile(tempFallback);
        Logger preflightLog(buf ? buf : stderr);
        const int rc = runGameDataPreflight(args.gameDir, args.dataPolicyPath, args.strictDataBuild, preflightLog,
                                            &gameData);
        if (buf) {
            std::rewind(buf);
            char line[2048];
            while (std::fgets(line, sizeof line, buf)) {
                line[std::strcspn(line, "\r\n")] = '\0';
                say(rc == kExitOk ? OL_LOG_INFO : OL_LOG_ERROR, "%s", line);
            }
            std::fclose(buf);
        }
        if (rc != kExitOk) {
            return fail(rc, actionable("game data check failed (see the OL-GAME-DATA lines above)", args.gameDir,
                                       gameDataRemedy(rc)));
        }
    }

    ImageFileResult fileRes = openImageFile(args.imagePath);
    if (!fileRes.ok) {
        return fail(fileRes.exitCode, actionable("cannot open the game image: " + fileRes.diagnostic, args.imagePath,
                                                 std::string("close other programs that hold the file, or ") +
                                                     kReextract));
    }

    ParsedImage img;
    const auto vr = validatePe64(fileRes.file.bytes.data(), fileRes.file.bytes.size(), img);
    if (!vr.ok) {
        return fail(kExitValidation, actionable("the game image is not a valid x64 executable: " + vr.diagnostic,
                                                args.imagePath, kReextract));
    }
    if ((desc->flags & OLP_PROFILE_REQUIRE_FAKEGAME_MARKER) && !fakegameMarker(fileRes.file.bytes, img)) {
        return fail(kExitNotFakegame, actionable(std::string("REFUSED: profile ") + desc->name +
                                                     " maps only the OpenLoader fakegame; nothing mapped",
                                                 args.imagePath, "use the profile made for this game image"));
    }
    std::string parseErr;
    const ManifestData manifest =
        pinned ? olp::integrity::manifestData(verifiedManifest, parseErr) : parseManifest(manifestPath, parseErr);
    if (!parseErr.empty()) {
        return fail(kExitManifestParse, actionable("manifest parse error: " + parseErr, manifestPath, kReextract));
    }
    if (pinned && manifest.sha256.size() != 64) {
        say(OL_LOG_ERROR, "[OL-INTEGRITY] REFUSED: the pinned manifest carries no [image] sha256; nothing mapped");
        return kExitIntegrityManifest;
    }
    const ImageGuardResult igr =
        validateImageGuard(fileRes.file.bytes.data(), fileRes.file.bytes.size(), img, manifest, profile->imageKey);
    if (!igr.ok) {
        return fail(igr.exitCode, actionable(igr.diagnostic, args.imagePath,
                                             std::string("the image does not match this OpenLoader release's "
                                                         "manifest: ") +
                                                 kReextract + "; never replace OpenLoader\\image\\ by hand"));
    }
    say(OL_LOG_INFO, "image guard passed: key=%s build stamp and size match", profile->imageKey);
    if ((desc->flags & OLP_PROFILE_CLEAN91923_PATCHES) && p.patchTable.empty()) {
        const auto candidates = olp::launch::patchTableCandidates(
            args.imagePath.empty() ? fs::path{} : utf8Path(args.imagePath),
            manifestPath.empty() ? fs::path{} : utf8Path(manifestPath),
            utf8Path(dir),
            args.gameDir.empty() ? fs::path{} : utf8Path(args.gameDir));
        std::string problem = std::string("required patch table ") +
                              std::string(olp::launch::kClean91923PatchTableName) +
                              " not found for profile " + desc->name;
        if (!candidates.empty()) {
            problem += "\n  searched:";
            for (const fs::path& cand : candidates) {
                problem += "\n    " + toUtf8(cand);
            }
        }
        return fail(kExitHostOpen,
                    actionable(problem, {},
                               "place clean91923.olpatch in one of the searched locations or pass "
                               "--patch-table <path>"));
    }
    if (args.dryRun) {
        say(OL_LOG_INFO, "dry-run: image guard, manifest and binding table checks passed");
        return kExitOk;
    }
    if ((desc->flags & OLP_PROFILE_REQUIRE_DC3_MARKER) && !dc3MarkerPresent(p.dc3Marker)) {
        return fail(kExitDc3Marker,
                    actionable("REFUSED: DC-3 marker missing or invalid; nothing mapped", p.dc3Marker,
                               "block outbound traffic for OpenLoader\\ol_private_launch.exe and BlizzardError.exe in "
                               "Windows Defender Firewall, then create that file with \"DC-3 block verified\" on line "
                               "1 (or pass --dc3-marker FILE)"));
    }

    ImageFileResult cacheFileRes;
    ParsedImage cacheImg;
    ImageFile* mapFile = &fileRes.file;
    const ParsedImage* mappedImg = &img;
    if (desc->flags & OLP_PROFILE_CLEAN91923_PATCHES) {
        std::vector<uint8_t> extendedBytes;
        std::string bssErr;
        if (!olp::clean91923::buildExtendedBssPe(fileRes.file.bytes, olp::clean91923::kClean91923SizeOfImage,
                                                 olp::clean91923::kOlovlSectionRva, olp::clean91923::kOlovlSectionSize,
                                                 extendedBytes, bssErr)) {
            return fail(kExitValidation,
                        actionable("cannot build clean91923 zero-BSS PE: " + bssErr, args.imagePath, kReextract));
        }
        const fs::path cacheDir = utf8Path(dir) / L"cache";
        const DWORD cacheDirAttrs = GetFileAttributesW(cacheDir.c_str());
        if (cacheDirAttrs != INVALID_FILE_ATTRIBUTES) {
            if ((cacheDirAttrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
                return fail(kExitImageMap,
                            actionable("REFUSED: clean91923 cache folder is a symlink or reparse point",
                                       toUtf8(cacheDir),
                                       "remove the symlink or junction at OpenLoader\\cache and retry"));
            }
            if ((cacheDirAttrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
                return fail(kExitImageMap,
                            actionable("REFUSED: clean91923 cache path exists and is not a directory",
                                       toUtf8(cacheDir),
                                       "remove the conflicting file at OpenLoader\\cache and retry"));
            }
        } else {
            const DWORD dirAttrErr = GetLastError();
            if (dirAttrErr != ERROR_FILE_NOT_FOUND && dirAttrErr != ERROR_PATH_NOT_FOUND) {
                return fail(kExitImageMap,
                            actionable("cannot inspect clean91923 cache folder: " +
                                           olp::launch::win32ErrorText(dirAttrErr),
                                       toUtf8(cacheDir),
                                       "make the OpenLoader folder accessible and writable"));
            }
            std::error_code dirEc;
            fs::create_directories(cacheDir, dirEc);
            if (dirEc) {
                return fail(kExitImageMap,
                            actionable("cannot create clean91923 cache folder: " + dirEc.message(), toUtf8(cacheDir),
                                       "make the OpenLoader folder writable (not read-only or blocked by antivirus)"));
            }
            const DWORD createdAttrs = GetFileAttributesW(cacheDir.c_str());
            if (createdAttrs == INVALID_FILE_ATTRIBUTES || (createdAttrs & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
                (createdAttrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
                return fail(kExitImageMap,
                            actionable("REFUSED: clean91923 cache folder is missing, not a directory, or a reparse point",
                                       toUtf8(cacheDir),
                                       "remove any symlink or junction at OpenLoader\\cache and retry"));
            }
        }
        const fs::path cachePath = cacheDir / L"d2r-91923-clean.exe";
        const std::string cachePathUtf8 = toUtf8(cachePath);
        const DWORD cacheFileAttrs = GetFileAttributesW(cachePath.c_str());
        if (cacheFileAttrs != INVALID_FILE_ATTRIBUTES) {
            if ((cacheFileAttrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
                return fail(kExitImageMap,
                            actionable("REFUSED: clean91923 cache file is a symlink or reparse point", cachePathUtf8,
                                       "remove the symlink at OpenLoader\\cache\\d2r-91923-clean.exe and retry"));
            }
            if ((cacheFileAttrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                return fail(kExitImageMap,
                            actionable("REFUSED: clean91923 cache file path is a directory", cachePathUtf8,
                                       "remove the directory at OpenLoader\\cache\\d2r-91923-clean.exe and retry"));
            }
        } else {
            const DWORD fileAttrErr = GetLastError();
            if (fileAttrErr != ERROR_FILE_NOT_FOUND && fileAttrErr != ERROR_PATH_NOT_FOUND) {
                return fail(kExitImageMap,
                            actionable("cannot inspect clean91923 cache file: " +
                                           olp::launch::win32ErrorText(fileAttrErr),
                                       cachePathUtf8,
                                       "ensure OpenLoader\\cache is accessible and writable"));
            }
        }
        bool cacheReady = false;
        if (isFile(cachePathUtf8)) {
            std::error_code szEc;
            const auto existingSize = fs::file_size(cachePath, szEc);
            if (!szEc && existingSize == extendedBytes.size()) {
                ImageFileResult probe = openImageFile(cachePathUtf8);
                if (probe.ok && probe.file.bytes == extendedBytes) {
                    cacheFileRes = std::move(probe);
                    cacheReady = true;
                }
            }
        }
        if (!cacheReady) {
            std::string writeErr;
            if (!writeFileAtomically(cachePath, extendedBytes, writeErr)) {
                return fail(kExitImageMap,
                            actionable("cannot materialize clean91923 BSS cache: " + writeErr, cachePathUtf8,
                                       "close any running D2R/OpenLoader instance and ensure OpenLoader\\cache is "
                                       "writable"));
            }
            cacheFileRes = openImageFile(cachePathUtf8);
            if (!cacheFileRes.ok) {
                return fail(cacheFileRes.exitCode,
                            actionable("cannot open clean91923 BSS cache: " + cacheFileRes.diagnostic, cachePathUtf8,
                                       kReportLog));
            }
            if (cacheFileRes.file.bytes != extendedBytes) {
                return fail(kExitImageVerify,
                            actionable("clean91923 BSS cache bytes changed after write", cachePathUtf8,
                                       "close any interfering process or antivirus scan and retry"));
            }
        }
        const auto cacheVr = validatePe64(cacheFileRes.file.bytes.data(), cacheFileRes.file.bytes.size(), cacheImg);
        if (!cacheVr.ok || cacheImg.opt.SizeOfImage != olp::clean91923::kExtended91923SizeOfImage) {
            return fail(kExitValidation,
                        actionable("clean91923 BSS cache failed PE validation: " +
                                       std::string(cacheVr.ok ? "unexpected SizeOfImage" : cacheVr.diagnostic),
                                   cachePathUtf8, kReportLog));
        }
        mapFile = &cacheFileRes.file;
        mappedImg = &cacheImg;
        say(OL_LOG_INFO, "OLP-CLEAN91923 bss_cache=%s size_of_image=0x%x", cachePathUtf8.c_str(),
            cacheImg.opt.SizeOfImage);
    }

    // Point CWD, DLL search path, and OPENLOADER_GAME_DIR at --game-dir so retail data and DLLs resolve reliably.
    if (!args.gameDir.empty()) {
        const fs::path root = utf8Path(args.gameDir);
        if (!SetCurrentDirectoryW(root.c_str())) {
            const DWORD gle = GetLastError();
            return fail(kExitGameData, actionable("cannot enter the game folder: " + olp::launch::win32ErrorText(gle),
                                                  args.gameDir, gameDataRemedy(kExitGameData)));
        }
        if (!SetDllDirectoryW(root.c_str())) {
            const DWORD gle = GetLastError();
            say(OL_LOG_WARN, "SetDllDirectoryW(%s) failed: %s", args.gameDir.c_str(),
                olp::launch::win32ErrorText(gle).c_str());
        }
        SetEnvironmentVariableW(L"OPENLOADER_GAME_DIR", root.c_str());
        say(OL_LOG_INFO, "game dir: %s", args.gameDir.c_str());
    }

    HMODULE compat = nullptr;
    if (desc->compatDll) {
        const fs::path compatPath = utf8Path(dir) / desc->compatDll;
        compat = LoadLibraryW(compatPath.c_str());
        if (!compat) {
            const DWORD gle = GetLastError();
            return fail(kExitCompatLoad,
                        actionable(std::string("cannot load ") + desc->compatDll + " from the launcher folder: " +
                                       olp::launch::win32ErrorText(gle),
                                   toUtf8(compatPath),
                                   std::string(kReextract) + " so " + desc->compatDll +
                                       " sits next to ol_private_launch.exe; allow it in your antivirus"));
        }
    }

    Teardown td;
    td.profile = profile;
    td.img = mappedImg;
    auto mr = mapImageFile(*mapFile, *mappedImg, profile);
    td.mapped = &mr.image;
    if (!mr.ok) {
        return td.finish(fail(mr.exitCode, actionable("mapping failed: " + mr.diagnostic, args.imagePath, kReportLog)));
    }
    say(OL_LOG_INFO, "image mapped (%s base)", reinterpret_cast<uint64_t>(mr.image.base) == mappedImg->opt.ImageBase
                                                    ? "preferred" : "relocated");

    // Plugins load during attach and must already see the game as the process image.
    const IdentityResult identity = alignProcessIdentity(mr.image);
    const IdentitySnapshot snap = snapshotProcessIdentity(mr.image.base);
    g_identityMatched = snap.match;
    g_imageTypeMemImage = snap.regionType == MEM_IMAGE;
    char regionType[16] = "MEM_IMAGE";
    if (snap.regionType != MEM_IMAGE) std::snprintf(regionType, sizeof regionType, "0x%x", snap.regionType);
    say(OL_LOG_INFO, "OLP-IMAGE-IDENTITY match=%d type=%s preferred=%d gmfn_len=%u", snap.match ? 1 : 0, regionType,
        reinterpret_cast<uintptr_t>(mr.image.base) == mappedImg->opt.ImageBase ? 1 : 0, snap.moduleFileNameNullLen);
    if (!identity.ok) {
        return td.finish(fail(identity.exitCode, actionable("process identity: " + identity.diagnostic, {}, kReportLog)));
    }

    td.hostBound = true;
    if (g_api->bindImage(mr.image.base, mr.image.sizeOfImage, compat, herr, sizeof herr) != OL_OK) {
        return td.finish(fail(kExitBind, actionable(std::string("bind: ") + herr, p.bindings, kReportLog)));
    }

    if (compat) {
        using CmdLineFn = const wchar_t* (*)();
        const auto cmd = reinterpret_cast<CmdLineFn>(GetProcAddress(compat, "GetCommandLineW"));
        if (!cmd) {
            return td.finish(fail(kExitBind, actionable("compat module has no GetCommandLineW export",
                                                        toUtf8(utf8Path(dir) / desc->compatDll), kReextract)));
        }
        say(OL_LOG_INFO, "OLP-CMDLINE %s", toUtf8(fs::path(cmd())).c_str());
    }

    auto cr = loadCore(dir);
    if (!cr.ok) {
        return td.finish(fail(cr.exitCode, actionable(cr.diagnostic, toUtf8(utf8Path(dir) / "OpenLoaderCore.dll"),
                                                      std::string(kReextract) +
                                                          " so OpenLoaderCore.dll sits next to ol_private_launch.exe")));
    }
    td.core = &cr.module;
    const uint32_t coreVer = cr.module.getVersion();
    ol_host_attach_info info{};
    info.structSize = sizeof info;
    info.interfaceVersion = OL_HOST_ATTACH_INTERFACE_VERSION < coreVer ? OL_HOST_ATTACH_INTERFACE_VERSION : coreVer;
    info.moduleBase = mr.image.base;
    info.moduleSize = mr.image.sizeOfImage;
    info.imageKey = profile->imageKey;
    // A pinned profile hands the core the verified bytes; with no path, a core that cannot take buffers refuses.
    std::vector<ol_host_manifest_buffer> manifestBuffers;
    for (const olp::integrity::VerifiedFile& f : verifiedManifest)
        manifestBuffers.push_back({f.name.c_str(), f.bytes.data(), f.bytes.size()});
    info.manifestPath = pinned ? nullptr : manifestPath.c_str();
    info.manifestBuffers = pinned ? manifestBuffers.data() : nullptr;
    info.manifestBufferCount = pinned ? static_cast<uint32_t>(manifestBuffers.size()) : 0u;
    info.reserved1 = 0;
    info.configPath = args.configPath.empty() ? nullptr : args.configPath.c_str();
    // With a game dir the host loads the mod and global scopes itself; --plugin-dir stays the single-folder mode without one.
    const bool scopedPlugins = !args.gameDir.empty();
    if (scopedPlugins && !args.pluginDir.empty()) say(OL_LOG_WARN, "--plugin-dir is ignored: plugins load from the game dir scopes");
    if (scopedPlugins) {
        say(OL_LOG_INFO, "plugin scopes: %s and %s (OpenLoader\\plugins is not scanned)",
            toUtf8(utf8Path(args.gameDir) / L"d2rloader" / L"plugins").c_str(),
            activeMod.empty() ? "no mod scope"
                              : toUtf8(utf8Path(olp::launch::modDir(args.gameDir, activeMod)) / L"d2rloader" / L"plugins").c_str());
    }
    info.pluginDir = args.pluginDir.empty() || scopedPlugins ? nullptr : args.pluginDir.c_str();
    info.imageHash = igr.computedHash.c_str();
    const BuildMetadata meta = resolveBuildMetadata(gameData, *desc);
    info.gameVersion = meta.version.c_str();
    info.gameBuild = meta.build.c_str();
    info.dataBuildNumber = meta.dataBuildNumber;
    info.launchPlatform = 0;
    info.runtimeFlags = 0;
    info.reserved0 = 0;
    say(OL_LOG_INFO, "OLP-CONTEXT-META version=%s build=%s data_build=%u source=%s",
        meta.version.empty() ? "none" : meta.version.c_str(), meta.build.empty() ? "none" : meta.build.c_str(),
        meta.dataBuildNumber, meta.source);
    ol_host_services services{};
    g_api->services(&services);
    ol_core_callbacks callbacks{};
    callbacks.structSize = sizeof callbacks;
    const int32_t attachRc = cr.module.attach(&info, &services, &callbacks);
    if (attachRc != OL_OK) {
        return td.finish(fail(kExitCoreAttach, actionable("ol_host_attach returned " + std::to_string(attachRc), {}, kReportLog)));
    }
    td.attached = true;
    if (g_api->onAttached(&callbacks, herr, sizeof herr) != OL_OK) {
        return td.finish(fail(kExitNotReady, actionable(std::string("attach not accepted: ") + herr, {}, kReportLog)));
    }

    if (desc->flags & OLP_PROFILE_COMPAT_HANDOFF) {
        using PrepareFn = int32_t (*)(void*, uint64_t, const wchar_t*, uint32_t);
        using InitFn = int32_t (*)();
        const auto prepare = reinterpret_cast<PrepareFn>(GetProcAddress(compat, "D2RCore_PrepareGame"));
        const auto init = reinterpret_cast<InitFn>(GetProcAddress(compat, "D2RCore_InitializeGame"));
        const std::wstring imageW = widen(args.imagePath);
        const uint32_t tlsRva = mappedImg->opt.NumberOfRvaAndSizes > kDirEntryTls
                                    ? mappedImg->opt.DataDirectories[kDirEntryTls].VirtualAddress : 0;
        const auto state = reinterpret_cast<olp_compat_bindings_state_fn>(GetProcAddress(compat, "olp_compat_bindings_state"));
        if (!prepare || !init || !state || prepare(mr.image.base, mr.image.sizeOfImage, imageW.c_str(), tlsRva) != 1) {
            return td.finish(fail(kExitHandoff, actionable("compat handoff failed: D2RCore_PrepareGame", {}, kReportLog)));
        }
        if (!p.bindings.empty() && state() != OLP_BINDINGS_CONFIRMED) {
            return td.finish(fail(kExitHandoff,
                                  actionable("compat handoff failed: game.fn.run_binders state " +
                                                 std::to_string(state()) + " is not CONFIRMED",
                                             p.bindings, kReportLog)));
        }
        if (init() != 1) {
            return td.finish(fail(kExitHandoff, actionable("compat handoff failed: D2RCore_InitializeGame", {}, kReportLog)));
        }
        say(OL_LOG_INFO, "compat handoff done (run_binders state %u)", state());
    }

    int exitCode = kExitOk;
    if (p.stopBeforeEntry) {
        say(OL_LOG_INFO, "stop-before-entry: every binding resolved, game entry not called");
    } else if (desc->entryExport) {
        using EntryExportFn = uint64_t(__cdecl*)(uint32_t);
        const auto entry = reinterpret_cast<EntryExportFn>(
            mappedExport(static_cast<uint8_t*>(mr.image.base), mr.image.sizeOfImage, desc->entryExport));
        if (!entry) {
            return td.finish(fail(kExitEntryExport, actionable(std::string("entry export ") + desc->entryExport +
                                                                   " not found in the image",
                                                               args.imagePath, kReextract)));
        }
        say(OL_LOG_INFO, "calling entry export %s(%u)", desc->entryExport, desc->entryArg);
        const uint64_t value = entry(desc->entryArg);
        say(OL_LOG_INFO, "entry export returned 0x%llx", static_cast<unsigned long long>(value));
    } else {
        g_api->setShutdownStageCallback(&shutdownStageCallback, &td);
        char xerr[512] = {};
        if (g_api->installExitTeardown(&exitTeardownCallback, &td, xerr, sizeof xerr) != OL_OK) {
            say(OL_LOG_WARN, "exit teardown hook not installed: %s", xerr);
        }
        say(OL_LOG_INFO, "transferring to the image entry point");
        using PeEntryFn = int(__stdcall*)();
        exitCode = reinterpret_cast<PeEntryFn>(static_cast<uint8_t*>(mr.image.base) + mappedImg->opt.AddressOfEntryPoint)();
    }

    return td.finish(exitCode);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    const int exitCode = run(olp::launch::utf8Argv(argc, argv));
    finishLaunchLog();
    if (g_profileName && !g_resultPrinted.test_and_set(std::memory_order_acq_rel)) {
        printResult(g_profileName, exitCode);
    }
    showStartupErrorDialog();
    return exitCode;
}
