// PRIVATE. ol_private_host.dll: profiles, host services, log sink, game-thread queue, session control.
// Nothing runs in DllMain; every step is driven from the launcher's control thread.

#include "cheats_setitems_guard.hpp"
#include "console_debug_mode.hpp"
#include "game_symbols.hpp"
#include "host_internal.hpp"
#include "loader_config.hpp"
#include "pinned_integrity.hpp"
#include "render_audio_aspect.hpp"
#include "task_container.hpp"
#include "vfs_read.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cctype>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string_view>

namespace olp::host {
namespace {

constexpr uint32_t kClean91923Flags = OLP_PROFILE_REQUIRE_DC3_MARKER | OLP_PROFILE_COMPAT_HANDOFF |
                                      OLP_PROFILE_IMAGE_GUARD | OLP_PROFILE_CORE_CALLBACKS |
                                      OLP_PROFILE_STARTUP_OVERRIDES | OLP_PROFILE_GAME_ALLOCATOR |
                                      OLP_PROFILE_CLEAN91923_PATCHES;
constexpr uint32_t kSmokeFlags = OLP_PROFILE_REQUIRE_FAKEGAME_MARKER | OLP_PROFILE_COMPAT_HANDOFF | OLP_PROFILE_IMAGE_GUARD |
                               OLP_PROFILE_BIND_STAND_INS;

// d2r-91923-clean drives frames from core.* callbacks; fakegame-smoke hooks inline sites.
constexpr olp_profile_desc kProfiles[] = {
    {"d2r-91923-clean", "d2r-91923-clean", nullptr, "OpenLoaderCompatCore.dll", nullptr, 0, kClean91923Flags, nullptr,
     nullptr, nullptr, nullptr, "3.2.91923", "91923", 91923u},
    {"fakegame-smoke", "fakegame-phase0-x64", "D2RCore.dll", "OpenLoaderCompatCore.dll", "fakegame_entry", 2,
     kSmokeFlags, "site_frame", "site_ui", "site_create", "site_destroy", nullptr, nullptr, 0u},
};

constexpr bool sameText(const char* a, const char* b) {
    while (*a && *a == *b) ++a, ++b;
    return *a == *b;
}

bool sha256EqualInsensitive(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    }
    return true;
}

// Stand-ins exist for the fakegame smoke alone: the flag is a property of this table, so no run-time input can set it.
constexpr bool standInsOnlyForFakegame() {
    for (const olp_profile_desc& p : kProfiles)
        if ((p.flags & OLP_PROFILE_BIND_STAND_INS) &&
            !(sameText(p.name, "fakegame-smoke") && sameText(p.imageKey, OLP_STAND_IN_IMAGE_KEY)))
            return false;
    return true;
}
static_assert(standInsOnlyForFakegame(), "only the fakegame-smoke profile may bind compat stand-ins");
static_assert(!(kClean91923Flags & OLP_PROFILE_BIND_STAND_INS),
              "the d2r-91923-clean profile must never bind compat stand-ins");

// The compat core keeps these pointers for the life of the process.
std::wstring g_cmdLineW;
std::string g_cmdLineA;
std::wstring g_modulePathW;
std::string g_modulePathA;
bool g_opened = false;
LoaderConfig g_loaderConfig;
std::atomic<olp_exit_teardown_fn> g_exitUserCallback{nullptr};
std::atomic<void*> g_exitUserContext{nullptr};

int hostExitTeardownWrapper(int exitCode, void*) {
    session().inExitProcessTeardown.store(true, std::memory_order_release);
    const olp_exit_teardown_fn cb = g_exitUserCallback.exchange(nullptr, std::memory_order_acq_rel);
    void* const ctx = g_exitUserContext.exchange(nullptr, std::memory_order_acq_rel);
    return cb ? cb(exitCode, ctx) : exitCode;
}

void copyError(char* err, size_t cap, const std::string& text) {
    if (err && cap) std::snprintf(err, cap, "%s", text.c_str());
}

const char* levelName(int32_t level) {
    switch (level) {
    case OL_LOG_TRACE: return "TRACE";
    case OL_LOG_DEBUG: return "DEBUG";
    case OL_LOG_INFO: return "INFO";
    case OL_LOG_WARN: return "WARN";
    default: return "ERROR";
    }
}

std::wstring widen(const std::string& utf8) {
    if (utf8.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), n);
    return out;
}

std::string toAnsi(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_ACP, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_ACP, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

void OL_CALL hostLogSink(int32_t level, const char* subsystem, const char* message, void*) {
    session().log.write(level, subsystem, message);
}

int32_t OL_CALL hostPostToGameThread(ol_task_fn task, void* taskContext, void*) {
    if (!task) return OL_ERR_INVALID_ARG;
    return session().queue.post(task, taskContext);
}

void syncActiveModEnv() {
    if (GetEnvironmentVariableW(L"OPENLOADER_ACTIVE_MOD", nullptr, 0) > 1) return;
    const DWORD needed = GetEnvironmentVariableW(L"D2RCORE_ACTIVE_MOD", nullptr, 0);
    if (needed <= 1) return;
    std::wstring value(static_cast<size_t>(needed), L'\0');
    const DWORD written = GetEnvironmentVariableW(L"D2RCORE_ACTIVE_MOD", value.data(), needed);
    if (written == 0 || written >= needed) return;
    value.resize(static_cast<size_t>(written));
    SetEnvironmentVariableW(L"OPENLOADER_ACTIVE_MOD", value.c_str());
}

// The game sizes its entity pool once during startup, so this runs before any image code.
void resizeEntityPool(const std::filesystem::path& gameDir) {
    std::vector<std::string> warnings;
    const uint32_t poolMb = resolveEntityPoolMb(g_loaderConfig, gameDir, warnings);
    for (const std::string& w : warnings) logf(OL_LOG_WARN, "OLP-CONFIG %s", w.c_str());
    if (poolMb <= kEntityPoolDefaultMb) return;

    static constexpr const char* kSiteNames[] = {"host.patch.entity_pool_imm0", "host.patch.entity_pool_imm1",
                                                 "host.patch.entity_pool_imm2", "host.patch.entity_pool_imm3"};
    EntityPoolPatchSites sites;
    static_assert(std::size(kSiteNames) == std::size(sites.imm));
    for (size_t i = 0; i < std::size(kSiteNames); ++i) {
        uint64_t address = 0;
        if (lookupGameSymbol(kSiteNames[i], OL_CR_BIND_FN, address)) sites.imm[i] = static_cast<uintptr_t>(address);
    }
    const EntityPoolResizeResult result = applyEntityPoolResize(sites, poolMb);
    if (!result.applied) {
        logf(OL_LOG_WARN, "OLP-ENTITY-POOL skipped requested_mb=%u reason=%s", poolMb, result.diagnostic.c_str());
        return;
    }
    logf(OL_LOG_INFO, "OLP-ENTITY-POOL resized_mb=%u sites=4/4", result.effectiveMb);
    if (result.protectRestoreFailed) logf(OL_LOG_WARN, "OLP-ENTITY-POOL %s", result.diagnostic.c_str());
}

// ---- API ----------------------------------------------------------------------

const olp_profile_desc* apiProfiles(size_t* count) {
    return profileTable(count);
}

int32_t apiOpen(const olp_host_open_args* a, char* err, size_t cap) {
    if (!a || a->structSize < offsetof(olp_host_open_args, configPath) || !a->profileName || !a->manifestPath ||
        !a->imagePath) {
        copyError(err, cap, "open: invalid arguments");
        return OL_ERR_INVALID_ARG;
    }
    if (a->netPolicy != OLP_NET_LOOPBACK && a->netPolicy != OLP_NET_LAN) {
        copyError(err, cap, "open: invalid netPolicy");
        return OL_ERR_INVALID_ARG;
    }
    if (g_opened) {
        copyError(err, cap, "open: host session already opened");
        return OL_ERR_ALREADY_ATTACHED;
    }
    syncActiveModEnv();
    Session& s = session();
    s.profile = findProfile(a->profileName);
    if (!s.profile) {
        copyError(err, cap, std::string("open: unknown profile ") + a->profileName);
        return OL_ERR_NOT_FOUND;
    }
    std::string e;
    if (a->logPath && *a->logPath && !s.log.open(a->logPath, e)) {
        copyError(err, cap, e);
        return OL_ERR_UNAVAILABLE;
    }
    g_opened = true;
    s.clean91923Table.clear();
    s.clean91923 = {};
    s.clean91923Stats = {};
    s.inExitProcessTeardown.store(false, std::memory_order_release);

    const bool hasConfigPath = a->structSize >= offsetof(olp_host_open_args, configPath) + sizeof(a->configPath);
    const bool hasNetPolicyExplicit =
        a->structSize >= offsetof(olp_host_open_args, netPolicyExplicit) + sizeof(a->netPolicyExplicit);
    const bool hasPatchTablePath =
        a->structSize >= offsetof(olp_host_open_args, patchTablePath) + sizeof(a->patchTablePath);
    const bool hasPatchTableSha =
        a->structSize >= offsetof(olp_host_open_args, patchTableSha256) + sizeof(a->patchTableSha256);
    const bool explicitPolicy = hasNetPolicyExplicit && a->netPolicyExplicit != 0;
    s.netPolicy = static_cast<olp_net_policy>(a->netPolicy);
    g_loaderConfig = LoaderConfig{};
    if (hasConfigPath && a->configPath && *a->configPath) {
        std::ifstream cfg(utf8Path(a->configPath), std::ios::binary);
        if (cfg) {
            std::ostringstream ss;
            ss << cfg.rdbuf();
            g_loaderConfig = parseLoaderConfig(ss.str());
            for (const std::string& w : g_loaderConfig.warnings)
                logf(OL_LOG_WARN, "OLP-CONFIG %s (%s)", w.c_str(), a->configPath);
            s.crashDumps = g_loaderConfig.crashDumps;
            if (!explicitPolicy && g_loaderConfig.allowLan) s.netPolicy = OLP_NET_LAN;
        }
    }
    setCoreDebugModeConfig(g_loaderConfig.debugMode);
    setCoreDebugModePolicyDisabled(false);
    olp::guard::setNetPolicy(s.netPolicy);

    // A pinned image key parses only bytes whose SHA-256 matched the build-time pin, read once.
    const olp::integrity::PinSet* pins = olp::integrity::findBuiltinPins(s.profile->imageKey);
    const bool pinned = pins != nullptr;
    auto refuseIntegrity = [&](const olp::integrity::Result& r) {
        logf(OL_LOG_ERROR, "[OLP-INTEGRITY] REFUSED: %s", r.diagnostic.c_str());
        copyError(err, cap, "[OLP-INTEGRITY] " + r.diagnostic);
        return OL_ERR_INVALID_ARG;
    };
    if (pinned) {
        std::vector<olp::integrity::VerifiedFile> files;
        const olp::integrity::Result r = olp::integrity::readVerifiedManifestDir(*pins, utf8Path(a->manifestPath), files);
        if (!r.ok()) return refuseIntegrity(r);
        if (!loadManifestIndex(files, s.manifest, e)) {
            copyError(err, cap, "manifest: " + e);
            return OL_ERR_INVALID_ARG;
        }
    } else if (!loadManifestIndex(a->manifestPath, s.manifest, e)) {
        copyError(err, cap, "manifest: " + e);
        return OL_ERR_INVALID_ARG;
    }
    if (s.manifest.imageKey != s.profile->imageKey) {
        copyError(err, cap, "manifest key '" + s.manifest.imageKey + "' is not the profile key '" +
                                s.profile->imageKey + "'");
        return OL_ERR_INVALID_ARG;
    }
    if (pinned && !(a->bindingsPath && *a->bindingsPath))
        return refuseIntegrity({olp::integrity::Failure::BindingsBytes,
                                std::string("profile ") + s.profile->name + " needs its pinned binding table"});
    if (a->bindingsPath && *a->bindingsPath) {
        char terr[512] = {};
        // Read once: the compat DLL applies exactly these bytes and never reopens the file.
        std::string& bytes = s.tableBytes;
        if (pinned) {
            const olp::integrity::Result r = olp::integrity::readVerifiedBindings(*pins, utf8Path(a->bindingsPath), bytes);
            if (!r.ok()) return refuseIntegrity(r);
        } else if (!olp::integrity::readFileBytes(utf8Path(a->bindingsPath), bytes)) {
            copyError(err, cap, std::string("binding table: cannot read ") + a->bindingsPath);
            return OL_ERR_INVALID_ARG;
        }
        s.table = olp_bindings_parse(bytes.data(), bytes.size(), terr, sizeof terr);
        if (!s.table) {
            copyError(err, cap, std::string("binding table: ") + terr);
            return OL_ERR_INVALID_ARG;
        }
        const olp_image_info_t* info = olp_bindings_image(s.table);
        if (!info || !info->key || s.profile->imageKey != std::string(info->key)) {
            copyError(err, cap, "binding table image key is not the profile key");
            return OL_ERR_INVALID_ARG;
        }
        // A manifest entry named like an image-relative binding is its anchor: same rva, hash checked after mapping.
        for (size_t i = 0; i < olp_bindings_count(s.table); ++i) {
            olp_binding_info_t b{};
            if (!olp_bindings_at(s.table, i, &b) || b.source != OLP_SOURCE_RVA) continue;
            const auto it = s.manifest.entries.find(b.name);
            if (it != s.manifest.entries.end() && it->second.rva != b.number) {
                copyError(err, cap, std::string("binding ") + b.name + ": rva differs from its manifest anchor");
                return OL_ERR_INVALID_ARG;
            }
        }
        s.bindingsStubbed = static_cast<uint32_t>(olp_bindings_stub_count(s.table));
    }

    std::string_view bindingPatchSha{};
    if (s.table) {
        if (const olp_image_info_t* imgInfo = olp_bindings_image(s.table);
            imgInfo && imgInfo->olpatch_sha256 && *imgInfo->olpatch_sha256) {
            bindingPatchSha = imgInfo->olpatch_sha256;
        }
    }
    std::string_view callerPatchSha{};
    if (hasPatchTableSha && a->patchTableSha256 && *a->patchTableSha256) {
        callerPatchSha = a->patchTableSha256;
    }
    if (!bindingPatchSha.empty() && !callerPatchSha.empty() && !sha256EqualInsensitive(bindingPatchSha, callerPatchSha)) {
        copyError(err, cap, "patch table: caller SHA-256 pin disagrees with binding table olpatch_sha256");
        return OL_ERR_INVALID_ARG;
    }
    const std::string_view expectedSha = !bindingPatchSha.empty() ? bindingPatchSha : callerPatchSha;
    if (pinned && (s.profile->flags & OLP_PROFILE_CLEAN91923_PATCHES) && bindingPatchSha.empty()) {
        return refuseIntegrity({olp::integrity::Failure::BindingsBytes,
                                std::string("profile ") + s.profile->name +
                                    " requires [image].olpatch_sha256 in its pinned binding table"});
    }

    if (hasPatchTablePath && a->patchTablePath && *a->patchTablePath) {
        std::string ptErr;
        if (!olp::clean91923::loadPatchTableFromFile(utf8Path(a->patchTablePath), s.clean91923Table, ptErr, expectedSha)) {
            copyError(err, cap, "patch table: " + ptErr);
            return OL_ERR_INVALID_ARG;
        }
        const auto view = s.clean91923Table.view();
        logf(OL_LOG_INFO, "OLP-CLEAN91923 patch_table=%s sha256=%s slots=%zu patches=%zu", a->patchTablePath,
             s.clean91923Table.fileSha256Hex().c_str(), view.thunkSlotCount, view.bytePatchCount);
    }

    const char* names[kSiteCount] = {s.profile->frameSite, s.profile->uiSite, s.profile->createSite,
                                     s.profile->destroySite};
    for (uint32_t k = 0; k < kSiteCount; ++k) {
        if (!names[k]) continue;
        const auto it = s.manifest.entries.find(names[k]);
        if (it == s.manifest.entries.end() || it->second.kind != "function") {
            copyError(err, cap, std::string("driver site ") + names[k] + " is not a manifest function");
            return OL_ERR_NOT_FOUND;
        }
        s.sites[k].manifestName = names[k];
    }

    g_cmdLineW = L"\"" + widen(a->imagePath) + L"\"";
    if (a->gameArgs && *a->gameArgs) g_cmdLineW += L" " + widen(a->gameArgs);
    g_cmdLineA = toAnsi(g_cmdLineW);

    logf(OL_LOG_INFO, "OLP-DEBUG-MODE config=%d", g_loaderConfig.debugMode ? 1 : 0);

    logf(OL_LOG_INFO, "OLP-OPEN profile=%s image=%s manifest_entries=%zu table_entries=%zu stubs=%u game_args=\"%s\"",
         s.profile->name, s.profile->imageKey, s.manifest.entries.size(), s.table ? olp_bindings_count(s.table) : 0,
         s.bindingsStubbed,
         a->gameArgs ? a->gameArgs : "");
    return OL_OK;
}

int32_t apiBindImage(void* basePtr, size_t size, void* compatModule, char* err, size_t cap) {
    Session& s = session();
    if (!g_opened || !basePtr || !size || s.base) {
        copyError(err, cap, "bindImage: not opened, bad image or already bound");
        return OL_ERR_INVALID_ARG;
    }
    s.base = static_cast<uint8_t*>(basePtr);
    s.size = size;
    s.compatModule = compatModule;
    std::string e;

    const bool useClean91923Patches = (s.profile->flags & OLP_PROFILE_CLEAN91923_PATCHES) != 0;
    olp::clean91923::PatchTable clean91923TableView{};
    if (useClean91923Patches) {
        if (!s.clean91923Table.loaded()) {
            copyError(err, cap,
                      "clean91923: no patch table (.olpatch) loaded; supply --patch-table <path> or place "
                      "clean91923.olpatch alongside the game EXE, manifests, or launcher");
            return OL_ERR_INVALID_ARG;
        }
        clean91923TableView = s.clean91923Table.view();
    }

    if (s.table) {
        const olp_image_info_t* info = olp_bindings_image(s.table);
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(s.base);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(s.base + dos->e_lfanew);
        if (useClean91923Patches) {
            if (nt->FileHeader.TimeDateStamp != info->time_date_stamp ||
                info->size_of_image != clean91923TableView.expectedSizeOfImage ||
                nt->OptionalHeader.SizeOfImage != clean91923TableView.expectedExtendedSizeOfImage ||
                size != nt->OptionalHeader.SizeOfImage) {
                copyError(err, cap, "binding table [image] stamp or SizeOfImage differs from the mapped extended image");
                return OL_ERR_INVALID_ARG;
            }
        } else if (nt->FileHeader.TimeDateStamp != info->time_date_stamp ||
                   nt->OptionalHeader.SizeOfImage != info->size_of_image || info->size_of_image != size) {
            copyError(err, cap, "binding table [image] stamp or SizeOfImage differs from the mapped image");
            return OL_ERR_INVALID_ARG;
        }
    }
    if (useClean91923Patches) {
        if (!olp::clean91923::applyPatches(s.base, s.size, s.compatModule, clean91923TableView, s.clean91923,
                                           s.clean91923Stats, e)) {
            copyError(err, cap, "clean91923 applyPatches: " + e);
            return OL_ERR_INTERNAL;
        }
        logf(OL_LOG_INFO,
             "OLP-CLEAN91923 text=%u rdata=%u data=%u k32=%u cave_relocs=%u relocs=%u thunks=%u exports=%u",
             s.clean91923Stats.textPatchesApplied,
             s.clean91923Stats.rdataPtrSlotsWritten,
             s.clean91923Stats.dataBytePatchesApplied + s.clean91923Stats.dataPtrSlotsWritten,
             s.clean91923Stats.kernel32IatOverrides,
             s.clean91923Stats.caveRelocsApplied,
             s.clean91923Stats.textRelocsApplied,
             s.clean91923Stats.thunksEmitted,
             s.clean91923Stats.compatExportsResolved);
    }
    if (s.table) {
        for (size_t i = 0; i < olp_bindings_count(s.table); ++i) {
            olp_binding_info_t b{};
            if (!olp_bindings_at(s.table, i, &b) || b.source != OLP_SOURCE_RVA) continue;
            const auto it = s.manifest.entries.find(b.name);
            if (it == s.manifest.entries.end()) {
                ++s.unanchored;
                continue;
            }
            if (!verifyManifestEntry(it->second, s.base, size, e)) {
                copyError(err, cap, std::string("binding ") + b.name + ": " + e);
                return OL_ERR_INVALID_ARG;
            }
            ++s.anchorsVerified;
        }
        bindGameSymbols(s.table, reinterpret_cast<uintptr_t>(s.base));
        if (const char* missing = bindVfs())
            logf(OL_LOG_WARN, "OLP-VFS %s is not in the binding table; vfsRead is off", missing);
    }
    if (s.profile && s.profile->imageKey && std::strcmp(s.profile->imageKey, "d2r-91923-clean") == 0) {
        std::string guardDiag;
        const bool ok = installCheatsSetItemsGuard(s.base, s.size, nullptr, guardDiag);
        logf(ok ? OL_LOG_INFO : OL_LOG_WARN, "OLP-GUARD cheats_setitems_guard installed=%d %s", ok ? 1 : 0,
             guardDiag.c_str());
    }
    std::vector<olp_binding> extras = {
        {kCmdLineW, OLP_BIND_VAR, 0, reinterpret_cast<intptr_t>(g_cmdLineW.c_str())},
        {kCmdLineA, OLP_BIND_VAR, 0, reinterpret_cast<intptr_t>(g_cmdLineA.c_str())},
    };
    // The game makes its module's folder its install root (cwd, .build.info, mods/), so it must be the game dir.
    wchar_t gameDir[MAX_PATH * 2];
    const DWORD gameDirLen = GetEnvironmentVariableW(L"OPENLOADER_GAME_DIR", gameDir, static_cast<DWORD>(std::size(gameDir)));
    if (gameDirLen && gameDirLen < std::size(gameDir)) {
        g_modulePathW.assign(gameDir, gameDirLen);
        if (g_modulePathW.back() != L'\\') g_modulePathW += L'\\';
        g_modulePathW += L"D2R.exe";
        g_modulePathA = toAnsi(g_modulePathW);
        extras.push_back({kModulePathW, OLP_BIND_VAR, 0, reinterpret_cast<intptr_t>(g_modulePathW.c_str())});
        extras.push_back({kModulePathA, OLP_BIND_VAR, 0, reinterpret_cast<intptr_t>(g_modulePathA.c_str())});
        logf(OL_LOG_INFO, "OLP-MODULE-PATH %s", g_modulePathA.c_str());
    } else {
        logf(OL_LOG_WARN, "OLP-MODULE-PATH unset: no OPENLOADER_GAME_DIR, so the game takes the launcher folder as its install root");
    }
    resizeEntityPool(gameDirLen && gameDirLen < std::size(gameDir) ? std::filesystem::path(gameDir)
                                                                   : std::filesystem::path());
    size_t coreCount = 0;
    if (s.profile->flags & OLP_PROFILE_CORE_CALLBACKS) {
        const olp_binding* core = coreCallbacks(&coreCount);
        extras.insert(extras.end(), core, core + coreCount);
        size_t settingsCount = 0;
        const olp_binding* settings = settingsBindings(&settingsCount);
        extras.insert(extras.end(), settings, settings + settingsCount);
        coreCount += settingsCount;
        if (!bindTaskContainer(s.table, s.base, size, e)) {
            copyError(err, cap, e);
            return OL_ERR_INVALID_ARG;
        }
        size_t taskCount = 0;
        const olp_binding* tasks = taskContainerBindings(&taskCount);
        extras.insert(extras.end(), tasks, tasks + taskCount);
        coreCount += taskCount;
        size_t gridCount = 0;
        const olp_binding* grid = itemGridBindings(&gridCount);
        extras.insert(extras.end(), grid, grid + gridCount);
        coreCount += gridCount;
        size_t invPageCount = 0;
        const olp_binding* invPage = inventoryPageBindings(&invPageCount);
        extras.insert(extras.end(), invPage, invPage + invPageCount);
        coreCount += invPageCount;
        if (!checkCoreFns(extras.data(), extras.size(), e)) {
            copyError(err, cap, e);
            return OL_ERR_INVALID_ARG;
        }
    }
    if (!(s.profile->flags & OLP_PROFILE_CORE_CALLBACKS)) {
        extras.push_back({"core.fault.in_gameplay", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&faultInGameplay)});
        extras.push_back({"core.fault.end_process", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&faultEndProcess)});
    }
    if (s.profile->flags & OLP_PROFILE_GAME_ALLOCATOR) {
        if (!bindGameAllocator(s.table, s.base, size, e)) {
            copyError(err, cap, e);
            return OL_ERR_INVALID_ARG;
        }
        size_t allocCount = 0;
        const olp_binding* alloc = gameAllocatorBindings(&allocCount);
        extras.insert(extras.end(), alloc, alloc + allocCount);
        logf(OL_LOG_INFO, "OLP-ALLOC adapter mem_alloc/mem_free/string_init/string_free on game.fn.default_allocator");
    }

    SyncDisplayItemLevelsFn syncDisplayItemLevels = nullptr;
    if (s.profile->compatDll) {
        const HMODULE compat = static_cast<HMODULE>(compatModule);
        const auto abi = compat ? reinterpret_cast<olp_compat_abi_version_fn>(
                                      GetProcAddress(compat, "olp_compat_abi_version"))
                                : nullptr;
        const auto setBindings =
            compat ? reinterpret_cast<olp_set_bindings_fn>(GetProcAddress(compat, "olp_set_bindings")) : nullptr;
        if (!abi || !setBindings || abi() != OLP_COMPAT_ABI_VERSION) {
            copyError(err, cap, std::string("compat module ") + s.profile->compatDll + " is missing or has another ABI");
            return OL_ERR_UNAVAILABLE;
        }
        if (const FARPROC readBaseStat = GetProcAddress(compat, "ReadWideUnitBaseStat")) {
            extras.push_back({"game.fn.unit_get_base_stat", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(readBaseStat)});
        }
        olp_bind_request req{};
        req.structSize = sizeof req;
        req.imageKey = s.profile->imageKey;
        req.tableBytes = s.table ? s.tableBytes.data() : nullptr;
        req.tableByteLength = s.table ? s.tableBytes.size() : 0;
        req.imageBase = reinterpret_cast<uintptr_t>(s.base);
        req.extras = extras.data();
        req.extraCount = extras.size();
        req.flags = (s.profile->flags & OLP_PROFILE_BIND_STAND_INS) ? OLP_BIND_REQUEST_STAND_INS : 0u;
        s.compat.structSize = sizeof s.compat;
        char cerr[640] = {};
        if (setBindings(&req, &s.compat, cerr, sizeof cerr) != OLP_COMPAT_OK) {
            copyError(err, cap, cerr);
            return OL_ERR_INTERNAL;
        }
        if (const char* missing = bindCompatSymbols(compat)) {
            copyError(err, cap, std::string("compat module lacks export ") + missing);
            return OL_ERR_UNAVAILABLE;
        }
        syncDisplayItemLevels =
            reinterpret_cast<SyncDisplayItemLevelsFn>(GetProcAddress(compat, "olp_sync_display_item_levels"));
        if (!syncDisplayItemLevels)
            logf(OL_LOG_WARN, "OLP-COMPAT olp_sync_display_item_levels is missing; display_item_levels sync is off");
        if (req.flags & OLP_BIND_REQUEST_STAND_INS) {
            const auto standIn = reinterpret_cast<olp_compat_stand_in_name_fn>(
                GetProcAddress(compat, "olp_compat_stand_in_name"));
            if (!standIn) {
                copyError(err, cap, "compat module cannot list its stand-ins");
                return OL_ERR_UNAVAILABLE;
            }
            uint32_t count = 0;
            for (; standIn(count); ++count) logf(OL_LOG_WARN, "OLP-STANDIN %s", standIn(count));
            logf(OL_LOG_WARN, "OLP-STANDINS count=%u profile=%s", count, s.profile->name);
        }
        s.bindingsLoaded = s.compat.tableBindings + s.compat.extraBindings;
        logf(OL_LOG_INFO, "OLP-OVERRIDES core_callbacks=%zu stage_overrides=%u/%u widget_override=%u key_overrides=%u",
             coreCount, s.compat.stageOverrides, OLP_COMPAT_STAGE_OVERRIDES, s.compat.widgetOverrides,
             s.compat.keyOverrides);
        if ((s.profile->flags & OLP_PROFILE_STARTUP_OVERRIDES) &&
            (s.compat.stageOverrides != OLP_COMPAT_STAGE_OVERRIDES || s.compat.widgetOverrides != 1)) {
            copyError(err, cap, "profile needs the startup-stage and UpdateWidget overrides; the binding table lacks "
                                "host.stage.* or host.widget.update_vslot");
            return OL_ERR_INVALID_ARG;
        }
        logf(s.compat.forwarderMismatches ? OL_LOG_WARN : OL_LOG_INFO,
             "OLP-COMPAT exports=%u/%u thunk_slots=%u/%u forwarders=%u forwarder_mismatches=%u table=%u stubs=%u extras=%u",
             s.compat.exportsRegistered, s.compat.exportsExpected, s.compat.slotsFilled, s.compat.thunkSlots,
             s.compat.forwarders, s.compat.forwarderMismatches, s.compat.tableBindings, s.compat.tableStubs,
             s.compat.extraBindings);
    } else if (s.table) {
        copyError(err, cap, "a binding table needs a profile with a compat DLL");
        return OL_ERR_INVALID_ARG;
    }

    for (DriverSite& d : s.sites) {
        if (!d.manifestName) continue;
        const ManifestEntry& m = s.manifest.entries.at(d.manifestName);
        if (static_cast<uint64_t>(m.rva) + sizeof d.snapshot > size) {
            copyError(err, cap, std::string("driver site ") + d.manifestName + " lies outside the image");
            return OL_ERR_INVALID_ARG;
        }
        d.target = s.base + m.rva;
        std::memcpy(d.snapshot, d.target, sizeof d.snapshot);
    }
    prepareUiMessagePostHook(s.table, s.base, size);
    prepareTownLevelHook(s.table, s.base, size);
    prepareAspectHooks(s.table, s.base, size);

    if (s.profile->flags & OLP_PROFILE_IMAGE_GUARD) {
        ImageGuardSlots slots;
        if (!installImageGuard(s.base, size, s.netPolicy, slots, e)) {
            copyError(err, cap, e);
            return OL_ERR_INTERNAL;
        }
        s.guardSites = slots.socket + slots.processLaunch;
        logf(OL_LOG_INFO, "OLP-GUARD dc4 import_slots=%u policy=%s crash_reporter=%s proc_slots=%u", slots.socket,
             s.netPolicy == OLP_NET_LAN ? "lan" : "loopback", slots.processLaunch ? "iat-blocked" : "not-present",
             slots.processLaunch);
    }
    if (syncDisplayItemLevels) setSyncDisplayItemLevels(syncDisplayItemLevels);
    logf(OL_LOG_INFO, "OLP-BIND bindings=%u stubbed=%u anchors_verified=%u unanchored=%u", s.bindingsLoaded,
         s.bindingsStubbed, s.anchorsVerified, s.unanchored);
    return OL_OK;
}

void apiServices(ol_host_services* out) {
    if (!out) return;
    *out = {};
    out->structSize = sizeof(ol_host_services);
    out->userData = &session();
    out->logSink = &hostLogSink;
    out->postToGameThread = &hostPostToGameThread;
    out->vfsRead = vfsReadService();
    // Without a binding table there is nothing to resolve; the core then enables no game-backed service.
    out->resolveGameSymbol = session().table ? &resolveGameSymbol : nullptr;
    out->renderAudio = renderAudioAspectBackend();
    out->uiExt = uiExtBackend();
}

int32_t apiOnAttached(const ol_core_callbacks* cb, char* err, size_t cap) {
    Session& s = session();
    if (!cb || cb->structSize < OL_CORE_CALLBACKS_V1_SIZE || !s.base) {
        copyError(err, cap, "onAttached: bad callbacks or image not bound");
        return OL_ERR_INVALID_ARG;
    }
    s.callbacks = {};
    std::memcpy(&s.callbacks, cb, cb->structSize < sizeof s.callbacks ? cb->structSize : sizeof s.callbacks);
    if (!s.log.readyVerified()) {
        copyError(err, cap, s.log.readySeen() ? "core reported OL-READY without manifest=verified"
                                              : "core did not report OL-READY");
        return OL_ERR_UNAVAILABLE;
    }
    std::string e;
    if ((s.profile->flags & OLP_PROFILE_CLEAN91923_PATCHES) && !s.clean91923.applied) {
        copyError(err, cap, "OLP-CLEAN91923 patches were not applied before attach");
        return OL_ERR_INTERNAL;
    }
    if (!installDrivers(s.sites, e)) {
        copyError(err, cap, e);
        return OL_ERR_INTERNAL;
    }
    installUiMessagePostHook();
    setCustomTownLevelCallback(OL_STRUCT_HAS_FIELD(&s.callbacks, ol_core_callbacks, isCustomTownLevel)
                                   ? s.callbacks.isCustomTownLevel
                                   : nullptr);
    installTownLevelHook();
    if (renderAudioAspectBackend() && !installAspectHooks())
        logf(OL_LOG_ERROR, "OLP-ASPECT hook installation failed; setAspect refused");
    const std::string imageKey = (s.profile && s.profile->imageKey) ? s.profile->imageKey : "";
    const bool consoleDebugModeOk =
        installConsoleDebugModeHook(s.base, s.size, static_cast<HMODULE>(s.compatModule), imageKey);
    logf((!consoleDebugModeOk && isSupportedConsoleDebugModeImage(imageKey)) ? OL_LOG_WARN : OL_LOG_INFO,
         "OLP-CONSOLE debug_mode hook installed=%d image=%s", consoleDebugModeOk ? 1 : 0, imageKey.c_str());
    for (const DriverSite& d : s.sites) s.driversInstalled += d.installed ? 1u : 0u;
    setDriversActive(true);
    logf(OL_LOG_INFO, "OLP-ATTACHED drivers=%u", s.driversInstalled);
    return OL_OK;
}

void apiBeginShutdown() {
    Session& s = session();
    const bool exitTeardown = s.inExitProcessTeardown.load(std::memory_order_acquire);
    removeDrivers(s.sites);
    removeUiMessagePostHook();
    setCustomTownLevelCallback(nullptr);
    removeTownLevelHook();
    removeAspectHooks();
    removeConsoleDebugModeHook(exitTeardown);
    if (s.callbacks.onShutdown) s.callbacks.onShutdown();
    s.callbacks = {};
    s.queue.closeAndDiscard();
    logf(OL_LOG_INFO, "OLP-SHUTDOWN frames=%llu ui=%llu create=%llu destroy=%llu tasks_posted=%llu run=%llu discarded=%llu",
         static_cast<unsigned long long>(s.frames.load()), static_cast<unsigned long long>(s.uiFrames.load()),
         static_cast<unsigned long long>(s.creates.load()), static_cast<unsigned long long>(s.destroys.load()),
         static_cast<unsigned long long>(s.queue.posted()), static_cast<unsigned long long>(s.queue.ran()),
         static_cast<unsigned long long>(s.queue.discarded()));
}

int32_t apiClose(char* err, size_t cap) {
    Session& s = session();
    setShutdownStageCallback(nullptr, nullptr);
    g_exitUserCallback.store(nullptr, std::memory_order_release);
    g_exitUserContext.store(nullptr, std::memory_order_release);
    removeExitProcessHook();
    const bool exitTeardown = s.inExitProcessTeardown.load(std::memory_order_acquire);
    removeConsoleDebugModeHook(exitTeardown);
    uninstallCheatsSetItemsGuard(exitTeardown);
    for (const DriverSite& d : s.sites) {
        if (!d.target) continue;
        ++s.sitesChecked;
        if (std::memcmp(d.snapshot, d.target, sizeof d.snapshot) == 0) ++s.sitesRestored;
        else logf(OL_LOG_ERROR, "site %s differs from its pre-attach bytes after detach", d.manifestName);
    }
    verifyUiMessagePostSite(s.sitesChecked, s.sitesRestored);
    setCustomTownLevelCallback(nullptr);
    verifyTownLevelSite(s.sitesChecked, s.sitesRestored);
    verifyAspectSites(s.sitesChecked, s.sitesRestored);
    verifyExitProcessSite(s.sitesChecked, s.sitesRestored);
    removeImageGuard();
    bool clean91923RestoreFailed = false;
    std::string clean91923Err;
    // Skip restore during ExitProcess while dying game threads may still execute in the image.
    if (s.clean91923.applied && !exitTeardown) {
        if (s.clean91923Table.loaded()) {
            const auto table = s.clean91923Table.view();
            if (olp::clean91923::unapplyPatches(table, s.clean91923, clean91923Err)) {
                logf(OL_LOG_INFO, "OLP-CLEAN91923 restored=1");
            } else {
                clean91923RestoreFailed = true;
                logf(OL_LOG_ERROR, "OLP-CLEAN91923 restored=0 err=%s", clean91923Err.c_str());
            }
        } else {
            clean91923RestoreFailed = true;
            clean91923Err = "patch table unloaded before restore";
            logf(OL_LOG_ERROR, "OLP-CLEAN91923 restored=0 err=%s", clean91923Err.c_str());
        }
    }
    s.clean91923 = {};
    s.clean91923Stats = {};
    s.clean91923Table.clear();
    s.compatModule = nullptr;
    s.inExitProcessTeardown.store(false, std::memory_order_release);
    combatUninstall();
    settingsUninstall();
    resetUiExtBackend();
    unbindVfs();
    unbindGameSymbols();
    if (s.table) olp_bindings_free(s.table);
    s.table = nullptr;
    s.tableBytes = {};
    logf(OL_LOG_INFO, "OLP-CLOSE sites_restored=%u/%u", s.sitesRestored, s.sitesChecked);
    s.log.close();
    if (s.sitesRestored != s.sitesChecked) {
        copyError(err, cap, "driver sites were not restored after detach");
        return OL_ERR_INTERNAL;
    }
    if (clean91923RestoreFailed) {
        copyError(err, cap, "clean91923 patches were not restored: " + clean91923Err);
        return OL_ERR_INTERNAL;
    }
    return OL_OK;
}

void apiStats(olp_host_stats* out) {
    if (!out) return;
    Session& s = session();
    olp_host_stats st{};
    st.structSize = sizeof st;
    st.ready = s.log.readyVerified() ? 1u : 0u;
    st.bindingsLoaded = s.bindingsLoaded;
    st.bindingsStubbed = s.bindingsStubbed;
    st.anchorsVerified = s.anchorsVerified;
    st.unanchored = s.unanchored;
    st.driversInstalled = s.driversInstalled;
    st.sitesRestored = s.sitesRestored;
    st.sitesChecked = s.sitesChecked;
    st.guardSites = s.guardSites;
    st.errorLines = s.log.errorLines();
    st.tasksPosted = s.queue.posted();
    st.tasksRun = s.queue.ran();
    st.tasksDiscarded = s.queue.discarded();
    st.frames = s.frames.load();
    st.uiFrames = s.uiFrames.load();
    st.gameCreates = s.creates.load();
    st.gameDestroys = s.destroys.load();
    st.compat = s.compat;
    *out = st;
}

void apiLog(int32_t level, const char* subsystem, const char* message) {
    session().log.write(level, subsystem ? subsystem : "olp-launch", message ? message : "");
}

int32_t apiInstallExitTeardown(olp_exit_teardown_fn callback, void* context, char* err, size_t cap) {
    if (!g_opened || !callback) {
        copyError(err, cap, "installExitTeardown: host not opened or null callback");
        return OL_ERR_INVALID_ARG;
    }
    g_exitUserCallback.store(callback, std::memory_order_release);
    g_exitUserContext.store(context, std::memory_order_release);
    std::string e;
    if (!installExitProcessHook(&hostExitTeardownWrapper, nullptr, e)) {
        g_exitUserCallback.store(nullptr, std::memory_order_release);
        g_exitUserContext.store(nullptr, std::memory_order_release);
        copyError(err, cap, e);
        return OL_ERR_INTERNAL;
    }
    return OL_OK;
}

void apiSetShutdownStageCallback(olp_stage_shutdown_fn callback, void* context) {
    setShutdownStageCallback(callback, context);
}

const olp_host_api kApi = {sizeof(olp_host_api), OLP_HOST_API_VERSION, &apiProfiles, &apiOpen, &apiBindImage,
                           &apiServices, &apiOnAttached, &apiBeginShutdown, &apiClose, &apiStats, &apiLog,
                           &apiInstallExitTeardown, &apiSetShutdownStageCallback};

}  // namespace

// ---- log sink -----------------------------------------------------------------

bool LogSink::open(const std::string& path, std::string& err) {
    std::lock_guard lock(mutex_);
    FILE* f = nullptr;
    if (_wfopen_s(&f, widen(path).c_str(), L"wb") != 0 || !f) {
        err = "cannot open log " + path;
        return false;
    }
    file_ = f;
    return true;
}

void LogSink::write(int32_t level, const char* subsystem, const char* message) noexcept {
    if (!message) return;
    if (std::strncmp(message, "OL-READY ", 9) == 0) {
        readySeen_.store(true);
        if (std::strstr(message, " manifest=verified")) readyVerified_.store(true);
    }
    if (level >= OL_LOG_ERROR || level < OL_LOG_TRACE) errorLines_.fetch_add(1);
    std::lock_guard lock(mutex_);
    std::fprintf(stderr, "[%s] [%s] %s\n", levelName(level), subsystem ? subsystem : "?", message);
    if (file_) {
        std::fprintf(static_cast<FILE*>(file_), "[%s] [%s] %s\n", levelName(level), subsystem ? subsystem : "?",
                     message);
        std::fflush(static_cast<FILE*>(file_));
    }
}

void LogSink::close() noexcept {
    std::lock_guard lock(mutex_);
    if (file_) std::fclose(static_cast<FILE*>(file_));
    file_ = nullptr;
}

void logf(int32_t level, const char* fmt, ...) noexcept {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    session().log.write(level, "olp-host", line);
}

std::filesystem::path utf8Path(const std::string& utf8) {
    return std::filesystem::path(widen(utf8));
}

// ---- task queue -----------------------------------------------------------------

int32_t TaskQueue::post(ol_task_fn task, void* context) noexcept {
    std::lock_guard lock(mutex_);
    if (!open_) return OL_ERR_UNAVAILABLE;
    try {
        pending_.push_back({task, context});
    } catch (...) {
        return OL_ERR_UNAVAILABLE;
    }
    posted_.fetch_add(1);
    return OL_OK;
}

void TaskQueue::drain() noexcept {
    std::vector<Task> batch;
    {
        std::lock_guard lock(mutex_);
        if (!open_) return;
        batch.swap(pending_);
    }
    for (const Task& t : batch) t.fn(t.context);
    ran_.fetch_add(batch.size());
}

void TaskQueue::closeAndDiscard() noexcept {
    std::lock_guard lock(mutex_);
    open_ = false;
    discarded_.fetch_add(pending_.size());
    pending_.clear();
}

// ---- profiles and session -------------------------------------------------------

Session& session() {
    static Session s;
    return s;
}

const olp_profile_desc* profileTable(size_t* count) {
    if (count) *count = sizeof kProfiles / sizeof kProfiles[0];
    return kProfiles;
}

const olp_profile_desc* findProfile(const char* name) {
    if (!name) return nullptr;
    for (const auto& p : kProfiles)
        if (std::strcmp(p.name, name) == 0) return &p;
    return nullptr;
}

}  // namespace olp::host

extern "C" __declspec(dllexport) const olp_host_api* olp_host_get_api(uint32_t version) {
    return version == OLP_HOST_API_VERSION ? &olp::host::kApi : nullptr;
}
