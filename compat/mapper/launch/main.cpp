/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifdef _WIN32

#include "core_loader.h"
#include "ol_mapper/cli.h"
#include "ol_mapper/exit_hook.h"
#include "ol_mapper/game_data.h"
#include "ol_mapper/handoff.h"
#include "ol_mapper/image_guard.h"
#include "ol_mapper/launch_env.h"
#include "ol_mapper/log.h"
#include "ol_mapper/mapper.h"
#include "ol_mapper/pe_validate.h"
#include "ol_mapper/process_identity.h"

#include <openloader/host/attach.h>

#include <cstdlib>
#include <filesystem>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace ol::mapper {

static void logSinkCb(int32_t level, const char* subsystem,
                      const char* message, void* /*userData*/) {
    const char* lname = "?";
    switch (level) {
    case 0: lname = "TRACE"; break;
    case 1: lname = "DEBUG"; break;
    case 2: lname = "INFO";  break;
    case 3: lname = "WARN";  break;
    case 4: lname = "ERROR"; break;
    }
    std::fprintf(stderr, "[%s] [%s] %s\n", lname, subsystem, message);
}

// argv arrives in the ANSI code page; openImageFile takes UTF-8.
static bool ansiToUtf8(const std::string& ansi, std::string& utf8) {
    const int wideLen = MultiByteToWideChar(CP_ACP, MB_ERR_INVALID_CHARS, ansi.c_str(), -1, nullptr, 0);
    if (wideLen <= 0) return false;
    std::wstring wide(static_cast<size_t>(wideLen), L'\0');
    if (MultiByteToWideChar(CP_ACP, MB_ERR_INVALID_CHARS, ansi.c_str(), -1, wide.data(), wideLen) != wideLen)
        return false;
    const int utf8Len = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (utf8Len <= 0) return false;
    utf8.assign(static_cast<size_t>(utf8Len), '\0');
    if (WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, utf8.data(), utf8Len, nullptr, nullptr) != utf8Len)
        return false;
    utf8.pop_back();
    return true;
}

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

int launcherMain(int argc, const char* const* argv) {
    auto& log = globalLogger();

    CliArgs args = parseCli(argc, argv);
    if (!args.valid) {
        std::fprintf(stderr, "error: %s\n", args.errorMsg.c_str());
        return kExitUsage;
    }

    if (args.noDialogs)
        SetEnvironmentVariableA("OPENLOADER_NO_DIALOGS", "1");

    if (!args.logPath.empty()) {
        FILE* lf = std::fopen(args.logPath.c_str(), "w");
        if (lf) log.setOutput(lf);
    }

    HandoffProfile* profile = nullptr;
    if (!args.profileName.empty()) {
        profile = findProfile(args.profileName.c_str());
        if (!profile) {
            log.log(LogLevel::Error, "profile not found: %s", args.profileName.c_str());
            return kExitProfile;
        }
    } else {
        if (profileCount() > 1) {
            log.log(LogLevel::Error, "multiple profiles registered; use --profile to select one");
            return kExitProfile;
        }
        profile = defaultProfile();
    }

    // Game-data preflight: the install's .build.info and Data/ must describe one build, and that build must
    // not be one the owner's data policy refuses for this image. Runs before the image is read.
    GameDataReport gameData;
    if (!args.gameDir.empty()) {
        int rc = runGameDataPreflight(args.gameDir, args.dataPolicyPath, args.strictDataBuild, log, &gameData);
        if (rc != kExitOk) return rc;
    }

    std::string imagePathUtf8;
    if (!ansiToUtf8(args.imagePath, imagePathUtf8)) {
        log.log(LogLevel::Error, "cannot convert the image path to UTF-8: %s", args.imagePath.c_str());
        return kExitUsage;
    }
    // Held open from here: the bytes validated below are the ones mapImageFile maps.
    auto fileRes = openImageFile(imagePathUtf8);
    if (!fileRes.ok) {
        log.log(LogLevel::Error, "cannot open image: %s: %s", args.imagePath.c_str(), fileRes.diagnostic.c_str());
        return fileRes.exitCode;
    }
    const std::vector<uint8_t>& fileData = fileRes.file.bytes;

    ParsedImage img;
    auto vr = validatePe64(fileData.data(), fileData.size(), img);
    if (!vr.ok) {
        log.log(LogLevel::Error, "PE validation failed: %s", vr.diagnostic.c_str());
        return kExitValidation;
    }

    std::string manifestPath = args.manifestPath;
    if (manifestPath.empty()) {
        namespace fs = std::filesystem;
        auto imageDir = fs::path(args.imagePath).parent_path();
        manifestPath = (imageDir / "manifest").string();
    }

    std::string parseErr;
    auto manifest = parseManifest(manifestPath, parseErr);
    if (!parseErr.empty()) {
        log.log(LogLevel::Error, "manifest parse error: %s", parseErr.c_str());
        return kExitManifestParse;
    }

    std::string profileKey = profile ? profile->imageKey : "";
    auto igr = validateImageGuard(fileData.data(), fileData.size(), img, manifest, profileKey);
    if (!igr.ok) {
        log.log(LogLevel::Error, "%s", igr.diagnostic.c_str());
        return igr.exitCode;
    }

    log.log(LogLevel::Info, "image validated: %s (SHA-256: %s)",
            args.imagePath.c_str(), igr.computedHash.c_str());

    if (args.dryRun) {
        log.log(LogLevel::Info, "dry-run: validation passed");
        return kExitOk;
    }

    // The game resolves .build.info and Data/ against its working directory, so this precedes anything of the image.
    std::string gameRoot;
    if (!applyLaunchEnvironment(args, gameRoot)) {
        log.log(LogLevel::Error, "cannot apply the launch environment (game dir: %s)", gameRoot.c_str());
        return kExitGameData;
    }
    if (!gameRoot.empty()) log.log(LogLevel::Info, "game dir: %s", gameRoot.c_str());

    auto mr = mapImageFile(fileRes.file, img, profile);
    if (!mr.ok) {
        log.log(LogLevel::Error, "mapping failed: %s", mr.diagnostic.c_str());
        if (mr.image.base) freeMappedImage(mr.image, img);
        return mr.exitCode;
    }

    log.log(LogLevel::Info, "image mapped at %p", mr.image.base);

    // Before loadCore: plugins load during attach and must already see the image as GetModuleHandleW(NULL).
    auto idRes = alignProcessIdentity(mr.image);
    if (!idRes.ok) {
        log.log(LogLevel::Error, "process identity: %s", idRes.diagnostic.c_str());
        freeMappedImage(mr.image, img);
        return idRes.exitCode;
    }

    namespace fs = std::filesystem;
    std::string launcherDir = fs::path(argv[0]).parent_path().string();

    auto cr = loadCore(launcherDir);
    if (!cr.ok) {
        log.log(LogLevel::Error, "%s", cr.diagnostic.c_str());
        freeMappedImage(mr.image, img);
        return cr.exitCode;
    }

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
    info.imageKey        = profileKey.c_str();
    info.manifestPath    = manifestPath.c_str();
    info.configPath      = args.configPath.empty() ? nullptr : args.configPath.c_str();
    info.pluginDir       = args.pluginDir.empty() ? nullptr : args.pluginDir.c_str();
    info.imageHash       = igr.computedHash.c_str();
    info.gameVersion     = gameData.version.empty() ? nullptr : gameData.version.c_str();
    info.gameBuild       = gameBuild.empty() ? nullptr : gameBuild.c_str();
    info.dataBuildNumber = gameData.dataBuild;

    if (profile && profile->populateAttachInfo) {
        if (profile->populateAttachInfo(&info, profile->context) != 0) {
            log.log(LogLevel::Error, "profile populateAttachInfo failed");
            unloadCore(cr.module);
            freeMappedImage(mr.image, img);
            return kExitCoreAttach;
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
        log.log(LogLevel::Error, "ol_host_attach returned %d", attachResult);
        unloadCore(cr.module);
        freeMappedImage(mr.image, img);
        return kExitCoreAttach;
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
    shutdownCtx.finish(/*unmapImage=*/true);

    return result;
}

} // namespace ol::mapper

int main(int argc, char* argv[]) {
    return ol::mapper::launcherMain(argc, const_cast<const char* const*>(argv));
}

#else
int main() { return 1; }
#endif // _WIN32
