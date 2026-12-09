#include "runtime.hpp"

#include "../boot/boot.hpp"
#include "hook.hpp"
#include "manifest.hpp"
#include "sha256.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace openloader::runtime {

namespace {

struct BuildIdentity {
    bool validPe64 = false;
    uint32_t timeDateStamp = 0;
    uint32_t sizeOfImage = 0;
    uint32_t entryPointRva = 0;
    uint16_t numberOfSections = 0;
};

struct RuntimeState {
    bool attached = false;
    bool manifestVerified = false;
    uint32_t sitesChecked = 0;
    uint32_t sitesMatched = 0;
    std::vector<CounterHook> hooks;
    volatile uint64_t hookHitCount = 0;
    std::atomic<uint64_t> frameCount{0};
    std::atomic<uint64_t> uiFrameCount{0};
    std::atomic<uint64_t> gameCreateCount{0};
    std::atomic<uint64_t> gameDestroyCount{0};
    std::atomic<uint64_t> shutdownCount{0};
    std::atomic<uint32_t> postedTasks{0};
    std::atomic<uint32_t> vfsProbes{0};
};

RuntimeState g_runtime{};

void OL_CALL postedTaskCallback(void* taskContext) {
    auto* counter = static_cast<std::atomic<uint32_t>*>(taskContext);
    if (counter != nullptr) {
        counter->fetch_add(1u, std::memory_order_relaxed);
    }
}

BuildIdentity probeBuildIdentity(const uint8_t* base, size_t size) {
    BuildIdentity id{};
    if (base == nullptr || size < sizeof(IMAGE_DOS_HEADER)) {
        return id;
    }
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0) {
        return id;
    }
    const size_t ntOff = static_cast<size_t>(dos->e_lfanew);
    if (ntOff > size || size - ntOff < sizeof(IMAGE_NT_HEADERS64)) {
        return id;
    }
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + ntOff);
    if (nt->Signature != IMAGE_NT_SIGNATURE ||
        nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        return id;
    }
    id.validPe64 = true;
    id.timeDateStamp = nt->FileHeader.TimeDateStamp;
    id.sizeOfImage = nt->OptionalHeader.SizeOfImage;
    id.entryPointRva = nt->OptionalHeader.AddressOfEntryPoint;
    id.numberOfSections = nt->FileHeader.NumberOfSections;
    return id;
}

void OL_CALL handleFrame(uint64_t frameIndex) {
    if (!g_runtime.attached) {
        return;
    }
    g_runtime.frameCount.fetch_add(1u, std::memory_order_relaxed);
    if (frameIndex == 0) {
        boot::tryPostToGameThread(&postedTaskCallback, &g_runtime.postedTasks);
    }
}

void OL_CALL handleUiFrame(uint64_t) {
    if (!g_runtime.attached) {
        return;
    }
    g_runtime.uiFrameCount.fetch_add(1u, std::memory_order_relaxed);
}

void OL_CALL handleGameCreate(uint32_t sessionId) {
    if (!g_runtime.attached) {
        return;
    }
    g_runtime.gameCreateCount.fetch_add(1u, std::memory_order_relaxed);
    char buf[64]{};
    size_t bytesRead = 0;
    if (boot::tryVfsRead("virtual/probe.txt", buf, sizeof(buf), &bytesRead)) {
        g_runtime.vfsProbes.fetch_add(1u, std::memory_order_relaxed);
    }
    boot::log(OL_LOG_INFO, "runtime", "onGameCreate(session=%u)", sessionId);
}

void OL_CALL handleGameDestroy(uint32_t sessionId) {
    if (!g_runtime.attached) {
        return;
    }
    g_runtime.gameDestroyCount.fetch_add(1u, std::memory_order_relaxed);
    boot::log(OL_LOG_INFO, "runtime", "onGameDestroy(session=%u)", sessionId);
}

void OL_CALL handleShutdown() {
    if (!g_runtime.attached) {
        return;
    }
    g_runtime.shutdownCount.fetch_add(1u, std::memory_order_relaxed);
    boot::log(OL_LOG_INFO, "runtime", "onShutdown()");
}

void rollbackAllHooks() {
    for (auto it = g_runtime.hooks.rbegin(); it != g_runtime.hooks.rend(); ++it) {
        std::string err;
        if (!removeCounterHook(*it, err)) {
            boot::log(OL_LOG_ERROR, "runtime", "failed to remove hook %s: %s", it->siteName.c_str(), err.c_str());
        }
    }
    g_runtime.hooks.clear();
}

}

void attach(const ol_host_attach_info& info, ol_core_callbacks& outCallbacks) {
    g_runtime.attached = true;
    g_runtime.manifestVerified = false;
    g_runtime.sitesChecked = 0;
    g_runtime.sitesMatched = 0;
    g_runtime.hooks.clear();
    g_runtime.hookHitCount = 0;
    g_runtime.frameCount.store(0, std::memory_order_relaxed);
    g_runtime.uiFrameCount.store(0, std::memory_order_relaxed);
    g_runtime.gameCreateCount.store(0, std::memory_order_relaxed);
    g_runtime.gameDestroyCount.store(0, std::memory_order_relaxed);
    g_runtime.shutdownCount.store(0, std::memory_order_relaxed);
    g_runtime.postedTasks.store(0, std::memory_order_relaxed);
    g_runtime.vfsProbes.store(0, std::memory_order_relaxed);

    outCallbacks.onFrame = &handleFrame;
    outCallbacks.onUiFrame = &handleUiFrame;
    outCallbacks.onGameCreate = &handleGameCreate;
    outCallbacks.onGameDestroy = &handleGameDestroy;
    outCallbacks.onShutdown = &handleShutdown;

    if (!sha256SelfTest()) {
        boot::log(OL_LOG_ERROR, "runtime", "SHA-256 self-test failed; refusing to install hooks");
        return;
    }

    auto* base = static_cast<uint8_t*>(info.moduleBase);
    const BuildIdentity id = probeBuildIdentity(base, info.moduleSize);
    if (!id.validPe64) {
        boot::log(OL_LOG_ERROR, "runtime", "hosted module at %p (size=%zu) is not a valid PE64 image; zero hooks installed",
            info.moduleBase, info.moduleSize);
        return;
    }

    boot::log(OL_LOG_INFO, "runtime",
        "build identity: key=%s base=%p size=%zu peSizeOfImage=0x%X entryRva=0x%X sections=%u timestamp=0x%08X",
        info.imageKey, info.moduleBase, info.moduleSize, id.sizeOfImage, id.entryPointRva,
        static_cast<unsigned>(id.numberOfSections), id.timeDateStamp);

    ImageManifest manifest{};
    std::string err;
    if (!loadManifestFile(info.manifestPath, manifest, err)) {
        boot::log(OL_LOG_ERROR, "runtime", "MANIFEST LOAD FAILED (%s); installing ZERO hooks", err.c_str());
        return;
    }

    if (manifest.imageKey != info.imageKey) {
        boot::log(OL_LOG_ERROR, "runtime",
            "UNKNOWN IMAGE KEY: host supplied '%s' but manifest expects '%s'; installing ZERO hooks",
            info.imageKey, manifest.imageKey.c_str());
        return;
    }

    bool allSitesMatched = true;
    for (const auto& site : manifest.sites) {
        ++g_runtime.sitesChecked;
        const size_t rva = site.rva;
        const size_t len = site.length;
        if (rva > info.moduleSize || len > info.moduleSize - rva) {
            boot::log(OL_LOG_ERROR, "runtime",
                "SITE OUT OF BOUNDS: %s (rva=0x%X len=%u moduleSize=%zu); installing ZERO hooks",
                site.name.c_str(), site.rva, site.length, info.moduleSize);
            allSitesMatched = false;
            continue;
        }
        const std::string actualHash = sha256Hex(base + rva, len);
        if (actualHash != site.sha256) {
            boot::log(OL_LOG_ERROR, "runtime",
                "SITE HASH MISMATCH: %s (rva=0x%X len=%u) expected=%s actual=%s; installing ZERO hooks",
                site.name.c_str(), site.rva, site.length, site.sha256.c_str(), actualHash.c_str());
            allSitesMatched = false;
            continue;
        }
        ++g_runtime.sitesMatched;
        boot::log(OL_LOG_INFO, "runtime", "site verified: %s (rva=0x%X len=%u sha256=%s)",
            site.name.c_str(), site.rva, site.length, actualHash.c_str());
    }

    if (!allSitesMatched) {
        boot::log(OL_LOG_ERROR, "runtime",
            "MANIFEST VERIFICATION FAILED (%u/%u sites matched); ZERO hooks installed",
            g_runtime.sitesMatched, g_runtime.sitesChecked);
        return;
    }

    g_runtime.manifestVerified = true;
    if (!boot::config().enableHooks) {
        boot::log(OL_LOG_WARN, "runtime", "hooks disabled by config; zero hooks installed");
        return;
    }

    for (const auto& site : manifest.sites) {
        if (!site.hook) {
            continue;
        }
        CounterHook hook{};
        std::string hookErr;
        if (!installCounterHook(site.name, base + site.rva, site.length, &g_runtime.hookHitCount, hook, hookErr)) {
            boot::log(OL_LOG_ERROR, "runtime",
                "HOOK INSTALL FAILED for %s (%s); rolling back all hooks", site.name.c_str(), hookErr.c_str());
            rollbackAllHooks();
            return;
        }
        boot::log(OL_LOG_INFO, "runtime", "installed attach-time counter hook on %s (rva=0x%X stolen=%zu)",
            site.name.c_str(), site.rva, hook.stolenLength);
        g_runtime.hooks.push_back(std::move(hook));
    }
}

void detach() {
    if (!g_runtime.attached) {
        return;
    }
    const size_t hookCount = g_runtime.hooks.size();
    rollbackAllHooks();
    g_runtime.attached = false;
    boot::log(OL_LOG_INFO, "runtime",
        "detached cleanly (restored %zu hook(s), total hook hits=%llu)",
        hookCount, static_cast<unsigned long long>(g_runtime.hookHitCount));
}

void getStats(ol_host_stats& outStats) {
    outStats.attached = g_runtime.attached ? 1u : 0u;
    outStats.manifestVerified = g_runtime.manifestVerified ? 1u : 0u;
    outStats.sitesChecked = g_runtime.sitesChecked;
    outStats.sitesMatched = g_runtime.sitesMatched;
    outStats.hooksInstalled = static_cast<uint32_t>(g_runtime.hooks.size());
    outStats.hookHitCount = g_runtime.hookHitCount;
    outStats.frameCount = g_runtime.frameCount.load(std::memory_order_relaxed);
    outStats.uiFrameCount = g_runtime.uiFrameCount.load(std::memory_order_relaxed);
    outStats.gameCreateCount = g_runtime.gameCreateCount.load(std::memory_order_relaxed);
    outStats.gameDestroyCount = g_runtime.gameDestroyCount.load(std::memory_order_relaxed);
    outStats.shutdownCount = g_runtime.shutdownCount.load(std::memory_order_relaxed);
    outStats.postedTasks = g_runtime.postedTasks.load(std::memory_order_relaxed);
    outStats.vfsProbes = g_runtime.vfsProbes.load(std::memory_order_relaxed);
}

}
