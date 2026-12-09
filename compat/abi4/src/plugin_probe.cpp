#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <openloader_compat/abi4/plugin_probe.h>

#include <cstring>

namespace openloader::internal::compat {

namespace {

constexpr DWORD kResourceOnlyMapping = LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE;
constexpr WORD kRcData = 10;

// The first two PluginInfo fields, frozen in every ABI.
struct InfoHead {
    uint32_t infoSize;
    uint32_t abiVersion;
};

// Own function: __try cannot share a frame with objects that need unwinding.
const void* callGetInfo(const void*(__cdecl* getInfo)() noexcept) noexcept {
    __try {
        return getInfo();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

bool readInfoHead(const void* info, InfoHead& head) noexcept {
    __try {
        std::memcpy(&head, info, sizeof(head));
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

PluginProbe fail(ProbeStatus status, uint32_t manifestAbi) noexcept {
    PluginProbe probe;
    probe.status = status;
    probe.manifestAbi = manifestAbi;
    return probe;
}

} // namespace

std::optional<uint32_t> parseManifestAbi(const void* data, size_t size) noexcept {
    if (data == nullptr || size < sizeof(uint32_t)) return std::nullopt;
    uint32_t value = 0;
    std::memcpy(&value, data, sizeof(value));
    return value;
}

const char* probeStatusName(ProbeStatus status) noexcept {
    switch (status) {
        case ProbeStatus::Ok: return "ok";
        case ProbeStatus::NoManifest: return "no-manifest";
        case ProbeStatus::AbiTooOld: return "abi-too-old";
        case ProbeStatus::AbiTooNew: return "abi-too-new";
        case ProbeStatus::LoadFailed: return "load-failed";
        case ProbeStatus::MissingEntryPoints: return "missing-entry-points";
        case ProbeStatus::InfoUnavailable: return "info-unavailable";
        case ProbeStatus::InfoAbiMismatch: return "info-abi-mismatch";
    }
    return "unknown";
}

std::optional<uint32_t> readManifestAbi(const wchar_t* path) noexcept {
    if (path == nullptr) return std::nullopt;
    const HMODULE image = LoadLibraryExW(path, nullptr, kResourceOnlyMapping);
    if (image == nullptr) return std::nullopt;
    std::optional<uint32_t> abi;
    if (const HRSRC resource = FindResourceW(image, MAKEINTRESOURCEW(kManifestResourceId), MAKEINTRESOURCEW(kRcData))) {
        const HGLOBAL loaded = LoadResource(image, resource);
        const void* data = loaded != nullptr ? LockResource(loaded) : nullptr;
        abi = parseManifestAbi(data, SizeofResource(image, resource));
    }
    FreeLibrary(image);
    return abi;
}

PluginProbe probePlugin(const wchar_t* path, AbiRange range) noexcept {
    const std::optional<uint32_t> manifestAbi = readManifestAbi(path);
    if (!manifestAbi) return fail(ProbeStatus::NoManifest, 0);
    if (*manifestAbi < range.min) return fail(ProbeStatus::AbiTooOld, *manifestAbi);
    if (*manifestAbi > range.max) return fail(ProbeStatus::AbiTooNew, *manifestAbi);

    const HMODULE module = LoadLibraryW(path);
    if (module == nullptr) return fail(ProbeStatus::LoadFailed, *manifestAbi);

    PluginProbe probe;
    probe.manifestAbi = *manifestAbi;
    probe.module = module;
    probe.entry.getInfo = reinterpret_cast<decltype(probe.entry.getInfo)>(
        reinterpret_cast<void*>(GetProcAddress(module, "D2RLoaderGetPluginInfo")));
    probe.entry.load = reinterpret_cast<decltype(probe.entry.load)>(
        reinterpret_cast<void*>(GetProcAddress(module, "D2RLoaderLoadPlugin")));
    probe.entry.unload = reinterpret_cast<decltype(probe.entry.unload)>(
        reinterpret_cast<void*>(GetProcAddress(module, "D2RLoaderUnloadPlugin")));
    if (probe.entry.getInfo == nullptr || probe.entry.load == nullptr) {
        probe.status = ProbeStatus::MissingEntryPoints;
        releaseProbe(probe);
        return probe;
    }

    probe.info = callGetInfo(probe.entry.getInfo);
    if (probe.info == nullptr) {
        probe.status = ProbeStatus::InfoUnavailable;
        releaseProbe(probe);
        return probe;
    }
    InfoHead head{};
    if (!readInfoHead(probe.info, head)) {
        probe.status = ProbeStatus::InfoUnavailable;
        releaseProbe(probe);
        return probe;
    }
    probe.infoAbi = head.abiVersion;
    if (head.infoSize < sizeof(InfoHead) || head.abiVersion != probe.manifestAbi) {
        probe.status = ProbeStatus::InfoAbiMismatch;
        releaseProbe(probe);
        return probe;
    }
    probe.status = ProbeStatus::Ok;
    return probe;
}

void releaseProbe(PluginProbe& probe) noexcept {
    if (probe.module != nullptr) FreeLibrary(static_cast<HMODULE>(probe.module));
    probe.module = nullptr;
    probe.entry = {};
    probe.info = nullptr;
}

} // namespace openloader::internal::compat
