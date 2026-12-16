/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifdef _WIN32

#include "core_loader.h"
#include "ol_mapper/cli.h"
#include "ol_mapper/cmdline_hook.h"
#include "ol_mapper/exit_hook.h"
#include "ol_mapper/game_data.h"
#include "ol_mapper/handoff.h"
#include "ol_mapper/image_guard.h"
#include "ol_mapper/launch_env.h"
#include "ol_mapper/log.h"
#include "ol_mapper/mapper.h"
#include "ol_mapper/pe_validate.h"
#include "ol_mapper/preflight.h"
#include "ol_mapper/process_identity.h"
#include "ol_mapper/utf8_path.h"

#include <openloader/host/attach.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace ol::mapper {

namespace fs = std::filesystem;

namespace {

constexpr const char* kFatalTitle = "OpenLoader cannot start";

// The --log file; stays open for the whole process because the game runs inside it.
FILE* g_logFile = nullptr;

void logSinkCb(int32_t level, const char* subsystem, const char* message, void* /*userData*/) {
    const char* lname = "?";
    switch (level) {
    case 0: lname = "TRACE"; break;
    case 1: lname = "DEBUG"; break;
    case 2: lname = "INFO";  break;
    case 3: lname = "WARN";  break;
    case 4: lname = "ERROR"; break;
    }
    std::fprintf(stderr, "[%s] [%s] %s\n", lname, subsystem, message);
    if (g_logFile) {
        std::fprintf(g_logFile, "[%s] [%s] %s\n", lname, subsystem, message);
        std::fflush(g_logFile);
    }
}

bool dialogsDisabledByEnvironment() {
    wchar_t value[4]{};
    const DWORD n = GetEnvironmentVariableW(L"OPENLOADER_NO_DIALOGS", value, 4);
    return n == 1 && value[0] == L'1';
}

void reportFatalError(bool noDialogs, const std::string& title, const std::string& message) {
    std::fprintf(stderr, "ERROR: %s\n%s\n", title.c_str(), message.c_str());
    std::fflush(stderr);
    if (g_logFile) {
        std::fprintf(g_logFile, "ERROR: %s\n%s\n", title.c_str(), message.c_str());
        std::fflush(g_logFile);
    }
    if (noDialogs || dialogsDisabledByEnvironment()) return;
    const std::wstring wideMessage = utf8ToWide(message).value_or(L"OpenLoader cannot start; see the console or --log.");
    const std::wstring wideTitle = utf8ToWide(title).value_or(L"OpenLoader");
    MessageBoxW(nullptr, wideMessage.c_str(), wideTitle.c_str(), MB_OK | MB_ICONERROR);
}

FILE* openLogFile(const std::string& utf8Path) {
    const fs::path p = pathFromUtf8(utf8Path);
    std::error_code ec;
    if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
    FILE* f = _wfopen(p.c_str(), L"w");
    if (!f) {
        const std::string why = ec ? " (cannot create its folder: " + ec.message() + ")" : std::string();
        std::fprintf(stderr, "WARNING: cannot open --log file %s for writing%s; logging to stderr only\n",
                     utf8Path.c_str(), why.c_str());
    }
    return f;
}

std::optional<std::string> launcherDirectory() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0) return std::nullopt;
        if (n < buf.size()) {
            buf.resize(n);
            break;
        }
        if (buf.size() >= 32768) return std::nullopt;
        buf.resize(buf.size() * 2);
    }
    return wideToUtf8(fs::path(buf).parent_path().native());
}

std::string failureText(const char* headline, const std::string& detail) {
    return std::string(headline) + "\nReason: " + detail;
}

struct LogFileGuard {
    Logger& logger;

    explicit LogFileGuard(Logger& l) : logger(l) {}
    LogFileGuard(const LogFileGuard&) = delete;
    LogFileGuard& operator=(const LogFileGuard&) = delete;
    ~LogFileGuard() { close(); }

    void open(const std::string& utf8Path) {
        close();
        if (utf8Path.empty()) return;
        g_logFile = openLogFile(utf8Path);
        if (g_logFile) logger.setOutput(g_logFile);
    }

    void close() {
        if (g_logFile) {
            logger.setOutput(stderr);
            std::fclose(g_logFile);
            g_logFile = nullptr;
        }
    }
};

struct MappedImageGuard {
    MappedImage& image;
    const ParsedImage& parsed;

    MappedImageGuard(MappedImage& imgRef, const ParsedImage& parsedRef) : image(imgRef), parsed(parsedRef) {}
    MappedImageGuard(const MappedImageGuard&) = delete;
    MappedImageGuard& operator=(const MappedImageGuard&) = delete;
    ~MappedImageGuard() {
        if (image.base) freeMappedImage(image, parsed);
    }
};

struct CommandLineHookGuard {
    CommandLineHook& hook;

    explicit CommandLineHookGuard(CommandLineHook& hookRef) : hook(hookRef) {}
    CommandLineHookGuard(const CommandLineHookGuard&) = delete;
    CommandLineHookGuard& operator=(const CommandLineHookGuard&) = delete;
    ~CommandLineHookGuard() { removeCommandLineHook(hook); }
};

} // namespace

struct ShutdownContext {
    ol_core_callbacks* callbacks{nullptr};
    CoreModule*        coreModule{nullptr};
    HandoffProfile*    profile{nullptr};
    MappedImage*       mapped{nullptr};
    const ParsedImage* img{nullptr};
    Logger*            log{nullptr};

    void finish(bool unmapImage) {
        if (callbacks) {
            if (callbacks->onShutdown)
                callbacks->onShutdown();
            callbacks = nullptr;
        }
        if (coreModule) {
            if (coreModule->detach)
                coreModule->detach();
            unloadCore(*coreModule);
            coreModule = nullptr;
        }
        if (profile) {
            if (profile->teardown)
                profile->teardown(profile->context);
            profile = nullptr;
        }
        if (mapped) {
            if (unmapImage && mapped->base && img)
                freeMappedImage(*mapped, *img);
            mapped = nullptr;
        }
    }
};

static int onBeforeMappedExit(uint32_t exitCode, void* ctx) {
    auto* sc = static_cast<ShutdownContext*>(ctx);
    if (sc->log)
        sc->log->log(LogLevel::Info, "intercepted ExitProcess(%u), running shutdown", exitCode);

    // Skip freeMappedImage: the mapped image's CRT is still on the call stack.
    sc->finish(/*unmapImage=*/false);
    return static_cast<int>(exitCode);
}

int runLauncher(const std::vector<std::string>& argvUtf8) {
    auto& log = globalLogger();
    LogFileGuard logGuard(log);

    std::vector<const char*> argv;
    argv.reserve(argvUtf8.size());
    for (const auto& a : argvUtf8) argv.push_back(a.c_str());

    const CliLogPreScan preScan = preScanCliLogging(static_cast<int>(argv.size()), argv.data());
    const bool noDialogs = preScan.noDialogs;
    auto fatal = [noDialogs](int code, const std::string& message) {
        reportFatalError(noDialogs, kFatalTitle, message);
        return code;
    };
    auto fatalPreflight = [&fatal](const PreflightFailure& f) { return fatal(f.exitCode, formatPreflightError(f)); };

    CliArgs args = parseCli(static_cast<int>(argv.size()), argv.data());
    if (args.helpRequested) {
        std::fputs(cliUsage(), stdout);
        return kExitOk;
    }

    // Relative arguments mean the folder the user launched from, not --game-dir, which is entered later.
    std::error_code cwdEc;
    const fs::path originalCwd = fs::current_path(cwdEc);

    if (!args.valid) {
        if (!preScan.logPath.empty()) {
            std::string logPath = preScan.logPath;
            if (!cwdEc) {
                const fs::path p = pathFromUtf8(logPath);
                if (p.is_relative()) logPath = pathToUtf8((originalCwd / p).lexically_normal());
            }
            logGuard.open(logPath);
        }
        return fatal(kExitUsage, args.errorMsg + "\n\nRun ol_mapper_launch --help to list every option.");
    }

    if (noDialogs)
        SetEnvironmentVariableW(L"OPENLOADER_NO_DIALOGS", L"1");

    if (cwdEc)
        return fatal(kExitUsage, failureText("OpenLoader cannot read the current folder.", cwdEc.message()));
    resolveCliPaths(args, originalCwd);

    if (!args.logPath.empty())
        logGuard.open(args.logPath);

    // Resolved first: alignProcessIdentity makes GetModuleFileNameW(NULL) name the game image.
    const auto launcherDirResolved = launcherDirectory();
    if (!launcherDirResolved)
        return fatal(kExitCoreLoad, failureText("OpenLoader cannot find its own folder.",
                                                "GetModuleFileNameW failed (error " +
                                                    std::to_string(GetLastError()) + ")"));
    const std::string launcherDir = *launcherDirResolved;

    log.log(LogLevel::Info, "launcher folder: %s", launcherDir.c_str());

    HandoffProfile* profile = nullptr;
    if (!args.profileName.empty()) {
        profile = findProfile(args.profileName.c_str());
        if (!profile)
            return fatal(kExitProfile, "Handoff profile not found: " + args.profileName);
    } else {
        if (profileCount() > 1)
            return fatal(kExitProfile, "Several handoff profiles are built in; pass --profile <name> to pick one.");
        profile = defaultProfile();
    }

    if (!args.configPath.empty()) {
        if (auto f = validateExplicitConfigPath(args.configPath)) return fatalPreflight(*f);
        log.log(LogLevel::Info, "config: %s (--config)", args.configPath.c_str());
    } else if (auto found = discoverConfigPath(launcherDir, args.gameDir)) {
        args.configPath = *found;
        log.log(LogLevel::Info, "config: %s (found automatically)", args.configPath.c_str());
    } else {
        log.log(LogLevel::Info,
                "config: no OpenLoader.toml next to the launcher%s; built-in defaults are active "
                "(the OpenLoader release zip ships OpenLoader.toml.example to start from)",
                args.gameDir.empty() ? "" : " or in --game-dir");
    }

    // Without --game-dir the game runs in the folder it was launched from, and finds mods there.
    const std::string installDir = args.gameDir.empty() ? pathToUtf8(originalCwd) : args.gameDir;
    if (!args.modName.empty()) {
        if (auto f = validateModName(args.modName)) return fatalPreflight(*f);
        if (auto f = validateModDirectory(installDir, args.modName)) return fatalPreflight(*f);
        log.log(LogLevel::Info, "mod: %s", args.modName.c_str());
    }
    if (args.debugMode.has_value())
        log.log(LogLevel::Info, "debug mode: %s (CLI)", *args.debugMode ? "enabled" : "disabled");
    if (auto d2rl = detectD2RLoaderConfig(installDir))
        log.log(LogLevel::Info, "D2RLoader configuration found at %s; OpenLoader reads its settings and never "
                                "modifies D2RLoader files", d2rl->c_str());

    // Game-data preflight: the install's .build.info and Data/ must describe one build, and that build must
    // not be one the owner's data policy refuses for this image. Runs before the image is read.
    GameDataReport gameData;
    if (!args.gameDir.empty()) {
        int rc = runGameDataPreflight(args.gameDir, args.dataPolicyPath, args.strictDataBuild, log, &gameData);
        if (rc != kExitOk)
            return fatalPreflight({PreflightError::GameData, rc, args.gameDir, gameData.diagnostic});
    }

    // Held open from here: the bytes validated below are the ones mapImageFile maps.
    auto fileRes = openImageFile(args.imagePath);
    if (!fileRes.ok)
        return fatalPreflight({PreflightError::MissingImage, fileRes.exitCode, args.imagePath, fileRes.diagnostic});
    const std::vector<uint8_t>& fileData = fileRes.file.bytes;

    ParsedImage img;
    auto vr = validatePe64(fileData.data(), fileData.size(), img);
    if (!vr.ok)
        return fatalPreflight({PreflightError::MissingImage, kExitValidation, args.imagePath,
                               "not a usable 64-bit executable: " + vr.diagnostic});

    ManifestResolveOptions manifestOpts;
    manifestOpts.imagePathUtf8 = args.imagePath;
    manifestOpts.explicitManifestPathUtf8 = args.manifestPath;
    manifestOpts.launcherDirUtf8 = launcherDir;
    manifestOpts.userCacheBaseUtf8 = defaultUserManifestCacheDir();
    manifestOpts.profile = profile;

    const ResolvedManifest resolved =
        resolveAndValidateManifest(fileData.data(), fileData.size(), img, manifestOpts);
    if (!resolved.ok) {
        const PreflightError kind =
            resolved.isImageMismatch ? PreflightError::ImageMismatch : PreflightError::Manifest;
        return fatalPreflight({kind, resolved.exitCode, resolved.subject, resolved.diagnostic});
    }

    const std::string& manifestPath = resolved.manifestPath;
    const ManifestData& manifest = resolved.manifest;
    const ImageGuardResult& igr = resolved.guard;
    const std::string imageKey = hostImageKey(manifest, profile);

    if (resolved.generated) {
        log.log(LogLevel::Info, "auto-generated identity manifest: path=%s key=%s sha256=%s",
                manifestPath.c_str(), imageKey.c_str(), igr.computedHash.c_str());
    } else if (resolved.regenerated) {
        log.log(LogLevel::Info, "regenerated identity manifest: path=%s sha256=%s -> %s key=%s -> %s",
                manifestPath.c_str(), resolved.previousSha256.c_str(), igr.computedHash.c_str(),
                resolved.previousImageKey.c_str(), imageKey.c_str());
    }

    log.log(LogLevel::Info, "manifest validated: path=%s key=%s sha256=%s entries=%zu",
            manifestPath.c_str(), imageKey.c_str(), igr.computedHash.c_str(), manifest.entryCount);
    log.log(LogLevel::Info, "image validated: %s (SHA-256: %s, key: %s%s)", args.imagePath.c_str(),
            igr.computedHash.c_str(), imageKey.c_str(), profile ? "" : ", from the hash-pinned manifest");

    const std::string gameCmdLine = formatGameCommandLine(args.imagePath, args.modName, args.gameArgs);
    log.log(LogLevel::Info, "game command line: %s", gameCmdLine.c_str());

    if (args.dryRun) {
        log.log(LogLevel::Info, "dry-run: validation passed");
        return kExitOk;
    }

    // The game resolves .build.info and Data/ against its working directory, so this precedes anything of the image.
    std::string gameRoot;
    if (!applyLaunchEnvironment(args, gameRoot))
        return fatalPreflight({PreflightError::GameData, kExitGameData, args.gameDir,
                               "cannot enter the game folder or export OPENLOADER_GAME_DIR / OPENLOADER_ACTIVE_MOD"});
    if (!gameRoot.empty()) log.log(LogLevel::Info, "game dir: %s", gameRoot.c_str());

    auto mr = mapImageFile(fileRes.file, img, profile);
    MappedImageGuard mappedGuard(mr.image, img);
    if (!mr.ok)
        return fatal(mr.exitCode, failureText("OpenLoader could not map the game executable.", mr.diagnostic));

    log.log(LogLevel::Info, "image mapped at %p", mr.image.base);

    // Before loadCore: plugins load during attach and must already see the image as GetModuleHandleW(NULL).
    auto idRes = alignProcessIdentity(mr.image);
    if (!idRes.ok)
        return fatal(idRes.exitCode, failureText("OpenLoader could not hand the process over to the game.",
                                                 idRes.diagnostic));

    CommandLineHook cmdHook;
    CommandLineHookGuard cmdHookGuard(cmdHook);
    if (!installCommandLineHook(mr.image.base, mr.image.sizeOfImage, img, gameCmdLine, cmdHook)) {
        log.log(LogLevel::Error, "failed to install command-line hook");
        return fatal(kExitIdentity,
                     failureText("OpenLoader could not forward command-line arguments to the game.",
                                 "failed to install command-line hook"));
    }
    log.log(LogLevel::Info, "installed command-line hook (%zu slot(s), PEB %s)",
            cmdHook.patched.size(), cmdHook.pebPatched ? "patched" : "unchanged");

    auto cr = loadCore(launcherDir);
    if (!cr.ok)
        return fatalPreflight({PreflightError::CoreLoad, cr.exitCode,
                               pathToUtf8(pathFromUtf8(launcherDir) / "OpenLoaderCore.dll"), cr.diagnostic});

    uint32_t coreVer = cr.module.getVersion();
    uint32_t ifaceVer = (OL_HOST_ATTACH_INTERFACE_VERSION < coreVer)
                            ? OL_HOST_ATTACH_INTERFACE_VERSION : coreVer;

    const std::string gameBuild =
        gameData.dataBuild != 0 ? std::to_string(gameData.dataBuild) : gameData.configBuildName;

    ol_host_attach_info info{};
    info.structSize     = sizeof(ol_host_attach_info);
    info.interfaceVersion = ifaceVer;
    info.moduleBase      = mr.image.base;
    info.moduleSize      = mr.image.sizeOfImage;
    info.imageKey        = imageKey.c_str();
    info.manifestPath    = manifestPath.c_str();
    info.configPath      = args.configPath.empty() ? nullptr : args.configPath.c_str();
    info.pluginDir       = args.pluginDir.empty() ? nullptr : args.pluginDir.c_str();
    info.imageHash       = igr.computedHash.c_str();
    info.gameVersion     = gameData.version.empty() ? nullptr : gameData.version.c_str();
    info.gameBuild       = gameBuild.empty() ? nullptr : gameBuild.c_str();
    info.dataBuildNumber = gameData.dataBuild;

    if (profile && profile->populateAttachInfo) {
        if (profile->populateAttachInfo(&info, profile->context) != 0) {
            unloadCore(cr.module);
            return fatal(kExitCoreAttach, "OpenLoader could not start: the handoff profile's populateAttachInfo failed.");
        }
    }

    ol_host_services services{};
    services.structSize       = sizeof(ol_host_services);
    services.reserved         = 0;
    services.userData          = nullptr;
    services.logSink           = logSinkCb;
    services.postToGameThread  = nullptr;
    services.vfsRead           = nullptr;

    ol_core_callbacks callbacks{};
    callbacks.structSize = sizeof(ol_core_callbacks);

    int32_t attachResult = cr.module.attach(&info, &services, &callbacks);
    if (attachResult != OL_OK) {
        unloadCore(cr.module);
        return fatal(kExitCoreAttach, failureText("OpenLoaderCore.dll refused to attach.",
                                                  "ol_host_attach returned " + std::to_string(attachResult)));
    }

    ShutdownContext shutdownCtx{&callbacks, &cr.module, profile, &mr.image, &img, &log};
    ExitProcessHook exitHook;
    if (installExitProcessHook(mr.image.base, mr.image.sizeOfImage, img,
                               &onBeforeMappedExit, &shutdownCtx, exitHook)) {
        log.log(LogLevel::Info, "installed ExitProcess IAT hook (%zu slot(s))",
                exitHook.patched.size());
    }

    log.log(LogLevel::Info, "core attached, transferring to entry point");

    auto* entryPoint = reinterpret_cast<uint8_t*>(mr.image.base) + img.opt.AddressOfEntryPoint;
    using PeEntryFn = int (__stdcall *)();
    int result = reinterpret_cast<PeEntryFn>(entryPoint)();

    removeExitProcessHook(exitHook);
    // Defer unmapping to mappedGuard so cmdHookGuard restores IAT slots while the image is still mapped.
    shutdownCtx.finish(/*unmapImage=*/false);

    return result;
}

} // namespace ol::mapper

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    std::vector<std::string> args;
    args.reserve(static_cast<size_t>(argc));
    for (int i = 0; i < argc; ++i) {
        auto utf8 = ol::mapper::wideToUtf8(argv[i]);
        if (!utf8) {
            std::fprintf(stderr, "ERROR: argument %d is not valid Unicode\n", i);
            return ol::mapper::kExitUsage;
        }
        args.push_back(std::move(*utf8));
    }
    return ol::mapper::runLauncher(args);
}

#else
int main(int, char**) { return 1; }
#endif // _WIN32
