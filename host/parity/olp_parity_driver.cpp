// PRIVATE. olp_parity_driver.dll: the loader-parity worker driver that runs OUR core the way ol_private_launch
// does with --stop-before-entry (host open, image guard, compat load, bindImage, core attach, compat handoff).

#include "../launch/launch_util.hpp"
#include "core_loader.h"
#include "ol_mapper/image_guard.h"
#include "ol_mapper/pe_validate.h"
#include "ol_parity/protocol.h"
#include "olp/host_api.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace ol::mapper;

constexpr char kDc3MarkerText[] = "DC-3 block verified";
constexpr char kFakegameMarker[] = "OpenLoader fakegame marker v1";

struct DriverState {
    std::map<std::string, std::string> config;
    std::string driverDir;
    std::string imagePath;
    std::string manifestPath;
    std::string bindings;
    std::string patchTable;
    std::string patchTableSha256;
    std::string gameArgs;
    std::string logPath;
    std::string configPath;
    std::string pluginDir;
    std::string imageHash;
    const olp_host_api* api = nullptr;
    const olp_profile_desc* desc = nullptr;
    HMODULE compat = nullptr;
    olp_compat_bindings_state_fn bindingsState = nullptr;
    CoreModule core{};
    bool attached = false;
};

DriverState g;

int32_t fail(char* err, size_t cap, const char* fmt, ...) {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (err && cap) std::snprintf(err, cap, "%s", line);
    if (g.api) g.api->log(OL_LOG_ERROR, "olp-parity", line);
    return OLPAR_RETURNED_ZERO;
}

void info(const char* fmt, ...) {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (g.api) g.api->log(OL_LOG_INFO, "olp-parity", line);
}

std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string toUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::string moduleDir() {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&moduleDir), &self);
    std::wstring buf(MAX_PATH, L'\0');
    DWORD n = 0;
    while ((n = GetModuleFileNameW(self, buf.data(), static_cast<DWORD>(buf.size()))) == buf.size())
        buf.resize(buf.size() * 2);
    buf.resize(n);
    return toUtf8(fs::path(buf).parent_path().native());
}

// driverConfig is "k=v;k=v"; unknown keys are refused so a typo cannot silently drop a setting.
bool parseConfig(const char* text, std::string& bad) {
    static const char* const kKeys[] = {"profile", "manifest", "bindings", "host", "log", "game_args",
                                        "dc3_marker", "config", "plugin_dir", "patch_table", "patch_table_sha256"};
    g.config.clear();
    const std::string s = text ? text : "";
    size_t pos = 0;
    while (pos < s.size()) {
        size_t end = s.find(';', pos);
        if (end == std::string::npos) end = s.size();
        const std::string item = s.substr(pos, end - pos);
        pos = end + 1;
        if (item.empty()) continue;
        const size_t eq = item.find('=');
        const std::string key = item.substr(0, eq);
        bool known = false;
        for (const char* k : kKeys) known = known || key == k;
        if (eq == std::string::npos || !known) {
            bad = item;
            return false;
        }
        g.config[key] = item.substr(eq + 1);
    }
    return true;
}

std::string cfg(const char* key, const std::string& fallback = {}) {
    const auto it = g.config.find(key);
    return it == g.config.end() ? fallback : it->second;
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
    std::ifstream f(fs::path(widen(path)));
    std::string first;
    return f && std::getline(f, first) && first.rfind(kDc3MarkerText, 0) == 0;
}

int32_t drvLoad(olpar_ctx* ctx, const wchar_t* corePath, char* err, size_t cap) {
    if (!ctx || ctx->structSize < sizeof(olpar_ctx) || !corePath) return fail(err, cap, "bad load arguments");
    if (g.api) return fail(err, cap, "driver already loaded in this process");
    if ((ctx->flags & OLPAR_FLAG_CORE_ONLY) || !ctx->imagePath)
        return fail(err, cap, "the private driver hosts an image; --core-only is not supported");

    std::string bad;
    if (!parseConfig(ctx->driverConfig, bad)) return fail(err, cap, "bad driver-config item: %s", bad.c_str());
    g.driverDir = moduleDir();
    const fs::path dir = widen(g.driverDir);
    g.imagePath = toUtf8(ctx->imagePath);
    g.manifestPath = cfg("manifest", toUtf8((fs::path(ctx->imagePath).parent_path() / "manifest").native()));
    g.bindings = cfg("bindings");
    g.patchTable = cfg("patch_table");
    g.patchTableSha256 = cfg("patch_table_sha256");
    g.gameArgs = cfg("game_args");
    g.logPath = cfg("log");
    g.configPath = cfg("config");
    g.pluginDir = cfg("plugin_dir");
    const std::string profileName = cfg("profile", "d2r-91923-clean");
    const std::string hostDll = cfg("host", toUtf8((dir / "ol_private_host.dll").native()));
    const std::string dc3Marker = cfg("dc3_marker", toUtf8((dir / "dc3-verified.marker").native()));

    HMODULE host = LoadLibraryW(widen(hostDll).c_str());
    const auto getApi = host ? reinterpret_cast<olp_host_get_api_fn>(GetProcAddress(host, "olp_host_get_api")) : nullptr;
    const olp_host_api* api = getApi ? getApi(OLP_HOST_API_VERSION) : nullptr;
    if (!api || api->structSize < sizeof(olp_host_api)) return fail(err, cap, "cannot load host API from %s", hostDll.c_str());

    size_t count = 0;
    const olp_profile_desc* descs = api->profiles(&count);
    for (size_t i = 0; i < count; ++i)
        if (profileName == descs[i].name) g.desc = &descs[i];
    if (!g.desc) return fail(err, cap, "profile not found: %s", profileName.c_str());
    if (!(g.desc->flags & OLP_PROFILE_COMPAT_HANDOFF) || !g.desc->compatDll)
        return fail(err, cap, "profile %s has no compat handoff", g.desc->name);
    if (_wcsicmp(fs::path(corePath).filename().c_str(), widen(g.desc->compatDll).c_str()) != 0)
        return fail(err, cap, "--core must be %s for profile %s", g.desc->compatDll, g.desc->name);

    if (g.patchTable.empty() && (g.desc->flags & OLP_PROFILE_CLEAN91923_PATCHES)) {
        g.patchTable = olp::launch::discoverPatchTable(
            (ctx->imagePath && *ctx->imagePath) ? fs::path(ctx->imagePath) : fs::path{},
            g.manifestPath.empty() ? fs::path{} : olp::launch::utf8Path(g.manifestPath),
            dir,
            (ctx->gameDir && *ctx->gameDir) ? fs::path(ctx->gameDir) : fs::path{});
    }

    olp_host_open_args oa{};
    oa.structSize = sizeof oa;
    oa.profileName = g.desc->name;
    oa.manifestPath = g.manifestPath.c_str();
    oa.bindingsPath = g.bindings.c_str();
    oa.logPath = g.logPath.c_str();
    oa.imagePath = g.imagePath.c_str();
    oa.gameArgs = g.gameArgs.c_str();
    oa.patchTablePath = g.patchTable.empty() ? nullptr : g.patchTable.c_str();
    oa.patchTableSha256 = g.patchTableSha256.empty() ? nullptr : g.patchTableSha256.c_str();
    char herr[512] = {};
    if (api->open(&oa, herr, sizeof herr) != OL_OK) return fail(err, cap, "host open: %s", herr);
    g.api = api;

    std::ifstream file(fs::path(ctx->imagePath), std::ios::binary | std::ios::ate);
    if (!file) return fail(err, cap, "cannot open image: %s", g.imagePath.c_str());
    std::vector<uint8_t> data(static_cast<size_t>(file.tellg()));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
    ParsedImage img;
    const auto vr = validatePe64(data.data(), data.size(), img);
    if (!vr.ok) return fail(err, cap, "PE validation failed: %s", vr.diagnostic.c_str());
    if ((g.desc->flags & OLP_PROFILE_REQUIRE_FAKEGAME_MARKER) && !fakegameMarker(data, img))
        return fail(err, cap, "REFUSED: profile %s maps only the OpenLoader fakegame", g.desc->name);
    std::string parseErr;
    const ManifestData manifest = parseManifest(g.manifestPath, parseErr);
    if (!parseErr.empty()) return fail(err, cap, "manifest parse error: %s", parseErr.c_str());
    const ImageGuardResult igr = validateImageGuard(data.data(), data.size(), img, manifest, g.desc->imageKey);
    if (!igr.ok) return fail(err, cap, "%s", igr.diagnostic.c_str());
    g.imageHash = igr.computedHash;
    info("image guard passed: key=%s", g.desc->imageKey);
    if ((g.desc->flags & OLP_PROFILE_REQUIRE_DC3_MARKER) && !dc3MarkerPresent(dc3Marker))
        return fail(err, cap, "REFUSED: DC-3 marker missing or invalid (%s)", dc3Marker.c_str());

    if (ctx->gameDir) {
        std::error_code ec;
        const fs::path root = fs::absolute(fs::path(ctx->gameDir), ec);
        if (ec || !SetCurrentDirectoryW(root.c_str())) return fail(err, cap, "cannot enter game dir");
        SetEnvironmentVariableW(L"OPENLOADER_GAME_DIR", root.c_str());
        info("game dir: %s", toUtf8(root.native()).c_str());
    }

    g.compat = LoadLibraryW(corePath);
    if (!g.compat) return fail(err, cap, "cannot load %s (error %lu)", g.desc->compatDll, GetLastError());
    g.bindingsState = reinterpret_cast<olp_compat_bindings_state_fn>(GetProcAddress(g.compat, "olp_compat_bindings_state"));
    if (!g.bindingsState) return fail(err, cap, "compat module has no olp_compat_bindings_state export");
    ctx->coreModule = g.compat;
    return OLPAR_OK;
}

int32_t drvHost(olpar_ctx* ctx, char* err, size_t cap) {
    if (!g.api || !g.compat) return fail(err, cap, "load did not complete");
    if (!ctx->imageBase || !ctx->imageSize) return fail(err, cap, "no mapped image");
    char herr[512] = {};
    if (g.api->bindImage(ctx->imageBase, static_cast<size_t>(ctx->imageSize), g.compat, herr, sizeof herr) != OL_OK)
        return fail(err, cap, "bind: %s", herr);

    using CmdLineFn = const wchar_t* (*)();
    const auto cmd = reinterpret_cast<CmdLineFn>(GetProcAddress(g.compat, "GetCommandLineW"));
    if (!cmd) return fail(err, cap, "compat module has no GetCommandLineW export");
    info("OLP-CMDLINE %s", toUtf8(cmd()).c_str());

    auto cr = loadCore(g.driverDir);
    if (!cr.ok) return fail(err, cap, "%s", cr.diagnostic.c_str());
    g.core = cr.module;
    const uint32_t coreVer = g.core.getVersion();
    ol_host_attach_info ai{};
    ai.structSize = sizeof ai;
    ai.interfaceVersion = OL_HOST_ATTACH_INTERFACE_VERSION < coreVer ? OL_HOST_ATTACH_INTERFACE_VERSION : coreVer;
    ai.moduleBase = ctx->imageBase;
    ai.moduleSize = static_cast<size_t>(ctx->imageSize);
    ai.imageKey = g.desc->imageKey;
    ai.manifestPath = g.manifestPath.c_str();
    ai.configPath = g.configPath.empty() ? nullptr : g.configPath.c_str();
    ai.pluginDir = g.pluginDir.empty() ? nullptr : g.pluginDir.c_str();
    ai.imageHash = g.imageHash.c_str();
    static ol_host_services services{};
    g.api->services(&services);
    static ol_core_callbacks callbacks{};
    callbacks.structSize = sizeof callbacks;
    const int32_t rc = g.core.attach(&ai, &services, &callbacks);
    if (rc != OL_OK) return fail(err, cap, "ol_host_attach returned %d", rc);
    g.attached = true;
    if (g.api->onAttached(&callbacks, herr, sizeof herr) != OL_OK) return fail(err, cap, "attach not accepted: %s", herr);
    return OLPAR_OK;
}

// The ordinal must name the same export as the launcher's by-name handoff.
FARPROC handoffExport(uint32_t ordinal, const char* name) {
    const FARPROC byOrdinal = GetProcAddress(g.compat, MAKEINTRESOURCEA(ordinal));
    return byOrdinal && byOrdinal == GetProcAddress(g.compat, name) ? byOrdinal : nullptr;
}

int32_t drvPrepare(olpar_ctx* ctx, int64_t* ret, char* err, size_t cap) {
    if (!g.attached) return fail(err, cap, "host did not complete");
    using PrepareFn = int32_t (*)(void*, uint64_t, const wchar_t*, uint32_t);
    const auto prepare = reinterpret_cast<PrepareFn>(handoffExport(OLPAR_ORD_PREPARE, "D2RCore_PrepareGame"));
    if (!prepare) return fail(err, cap, "ordinal %u is not D2RCore_PrepareGame", OLPAR_ORD_PREPARE);
    const int32_t rc = prepare(ctx->imageBase, ctx->imageSize, ctx->gamePath, ctx->tlsDirRva);
    *ret = rc;
    const uint32_t state = g.bindingsState();
    info("D2RCore_PrepareGame returned %d (run_binders state %u)", rc, state);
    if (rc == 1 && !g.bindings.empty() && state != OLP_BINDINGS_CONFIRMED)
        return fail(err, cap, "game.fn.run_binders state %u is not CONFIRMED", state);
    return OLPAR_OK;
}

int32_t drvInitialize(olpar_ctx*, int64_t* ret, char* err, size_t cap) {
    if (!g.attached) return fail(err, cap, "host did not complete");
    using InitFn = int32_t (*)();
    const auto init = reinterpret_cast<InitFn>(handoffExport(OLPAR_ORD_INITIALIZE, "D2RCore_InitializeGame"));
    if (!init) return fail(err, cap, "ordinal %u is not D2RCore_InitializeGame", OLPAR_ORD_INITIALIZE);
    const int32_t rc = init();
    *ret = rc;
    info("D2RCore_InitializeGame returned %d (run_binders state %u)", rc, g.bindingsState());
    return OLPAR_OK;
}

const olpar_driver_api kDriver = {sizeof(olpar_driver_api), OLPAR_DRIVER_ABI, "olp-private", drvLoad, drvHost,
                                  drvPrepare, drvInitialize};

}  // namespace

extern "C" __declspec(dllexport) const olpar_driver_api* olpar_get_driver(uint32_t abi) {
    return abi == OLPAR_DRIVER_ABI ? &kDriver : nullptr;
}
