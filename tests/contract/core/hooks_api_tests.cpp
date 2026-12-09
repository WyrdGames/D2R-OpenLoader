// Contract tests for the W1-L2 hooks API and research API layers.
// Compiles on Linux with g++ C++20 (no Windows dependencies).
#include <openloader/hooks.h>
#include <openloader/research.h>
#include <openloader_internal/hook_service.h>

#include "../../../core/runtime/hooks_api.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace openloader;
using namespace openloader::internal;
using std::chrono::milliseconds;

int g_failures = 0;

#define CHECK(cond)                                                                        \
    do {                                                                                   \
        if (!(cond)) {                                                                     \
            std::fprintf(stderr, "%s(%d): check failed: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                                                  \
        }                                                                                  \
    } while (0)

// ---- Mock HookService -------------------------------------------------------

struct MockHookService final : HookService {
    struct InstalledHook {
        std::string site;
        HookPlacement placement;
        int32_t priority;
        bool exclusive;
        OwnerToken owner;
        HookLinkId id;
        uint64_t inFlight = 0;
    };

    std::vector<InstalledHook> hooks;
    HookLinkId nextId = 1;
    bool attachOpen = true;
    HookStatus installResult = HookStatus::Ok;

    HookStatus install(const HookRequest& request, HookLinkId& outId) noexcept override {
        outId = 0;
        if (installResult != HookStatus::Ok) return installResult;
        InstalledHook h;
        h.site = std::string(request.site);
        h.placement = request.placement;
        h.priority = request.priority;
        h.exclusive = request.exclusive;
        h.owner = request.owner;
        h.id = nextId++;
        hooks.push_back(h);
        outId = h.id;
        if (request.next) *reinterpret_cast<void**>(request.next) = nullptr;
        return HookStatus::Ok;
    }

    HookStatus remove(HookLinkId id, milliseconds) noexcept override {
        auto it = std::find_if(hooks.begin(), hooks.end(),
                               [id](const InstalledHook& h) { return h.id == id; });
        if (it == hooks.end()) return HookStatus::NotFound;
        hooks.erase(it);
        return HookStatus::Ok;
    }

    HookStatus removeOwner(OwnerToken owner, milliseconds) noexcept override {
        hooks.erase(std::remove_if(hooks.begin(), hooks.end(),
                                   [owner](const InstalledHook& h) { return h.owner == owner; }),
                    hooks.end());
        return HookStatus::Ok;
    }

    size_t queryChain(std::string_view site, HookLinkInfo* out, size_t capacity) const noexcept override {
        size_t count = 0;
        for (const auto& h : hooks) {
            if (h.site == site) {
                if (count < capacity && out) {
                    out[count] = {};
                    out[count].id = h.id;
                    out[count].owner = h.owner;
                    out[count].placement = h.placement;
                    out[count].priority = h.priority;
                    out[count].exclusive = h.exclusive;
                    out[count].inFlight = h.inFlight;
                    std::snprintf(out[count].ownerName.data(), out[count].ownerName.size(),
                                  "owner-%llu", static_cast<unsigned long long>(h.owner));
                }
                ++count;
            }
        }
        return count;
    }

    bool attachPhaseOpen() const noexcept override { return attachOpen; }
};

// ---- Mock ManifestStore -----------------------------------------------------

struct MockManifestStore final : ManifestStore {
    std::map<std::string, SiteInfo> sites;
    ManifestState manifestState = ManifestState::Verified;

    ManifestState load(const AttachSnapshot&) noexcept override { return manifestState; }
    ManifestState state() const noexcept override { return manifestState; }

    ImageIdentity identity() const noexcept override {
        ImageIdentity id;
        id.key = "fakegame-test";
        id.manifest = manifestState;
        return id;
    }

    bool findSite(std::string_view name, SiteInfo& out) const noexcept override {
        auto it = sites.find(std::string(name));
        if (it == sites.end()) return false;
        out = it->second;
        return true;
    }

    size_t siteCount() const noexcept override { return sites.size(); }

    void add(const char* name, const char* section, uintptr_t address, uint32_t rva,
             uint32_t length, SiteKind kind = SiteKind::Function) {
        SiteInfo info;
        info.name = name;
        info.section = section;
        info.kind = kind;
        info.rva = rva;
        info.length = length;
        info.address = address;
        sites[name] = info;
    }
};

// ---- Mock MemoryBackend -----------------------------------------------------

struct MockMemoryBackend final : runtime::MemoryBackend {
    uint64_t nextPatch = 1;
    std::vector<std::pair<uintptr_t, size_t>> reads;
    std::vector<std::pair<uintptr_t, size_t>> writes;
    ol_result readResult = OL_OK;
    ol_result writeResult = OL_OK;

    ol_result readMemory(uintptr_t address, void*, size_t length) noexcept override {
        reads.emplace_back(address, length);
        return readResult;
    }

    ol_result writeMemory(uint64_t, uintptr_t address, const void*, size_t length,
                          uint64_t* outPatch) noexcept override {
        writes.emplace_back(address, length);
        *outPatch = nextPatch++;
        return writeResult;
    }

    ol_result revertWrite(uint64_t, uint64_t) noexcept override { return OL_OK; }

    ol_result installRawHook(uint64_t, const ol_raw_hook_desc*, uint64_t* outLink) noexcept override {
        *outLink = nextPatch++;
        return OL_OK;
    }
};

// ---- Test environment -------------------------------------------------------

struct Env {
    MockHookService hookSvc;
    MockManifestStore manifest;
    std::atomic<bool> attachPhase{true};
    MockMemoryBackend memBackend;
    std::unique_ptr<runtime::HooksApiProvider> provider;

    static constexpr uintptr_t kBase = 0x140000000ull;
    static constexpr size_t kSize = 0x10000;

    Env() {
        manifest.add("add", "core", kBase + 0x1000, 0x1000, 9);
        manifest.add("call", "core", kBase + 0x1100, 0x1100, 14);
        manifest.add("slot", "data", kBase + 0x8000, 0x8000, 8, SiteKind::PointerSlot);

        provider = std::make_unique<runtime::HooksApiProvider>(
            hookSvc, manifest, attachPhase, kBase, kSize);

        provider->addSite({"add", "core", "", SiteKind::Function, 0x1000, 9, kBase + 0x1000});
        provider->addSite({"call", "core", "", SiteKind::Function, 0x1100, 14, kBase + 0x1100});
        provider->addSite({"slot", "data", "", SiteKind::PointerSlot, 0x8000, 8, kBase + 0x8000});

        provider->addModule({"", OL_MODULE_HOSTED_IMAGE | OL_MODULE_HAS_SITES, kSize, 3});

        provider->setMemoryBackend(&memBackend);
    }

    const ol_hooks_api& hooks() const { return provider->hooksTable(); }
    const ol_research_api& research() const { return provider->researchTable(); }

    ol_plugin self() const { return {42}; }
};

// ---- Hooks API tests --------------------------------------------------------

void testInstallBasic() {
    Env e;
    ol_hook_desc desc{};
    desc.structSize = OL_HOOK_DESC_V1_SIZE;
    desc.placement = OL_HOOK_BEFORE;
    desc.priority = 0;
    desc.flags = 0;
    desc.module = nullptr;
    desc.site = "add";
    void* nextSlot = nullptr;
    desc.detour = reinterpret_cast<ol_proc_fn>(0xDEAD);
    desc.nextSlot = &nextSlot;
    ol_hook link{};
    CHECK(e.hooks().install(e.self(), &desc, &link) == OL_OK);
    CHECK(link.value != 0);
    CHECK(e.hookSvc.hooks.size() == 1);
    CHECK(e.hookSvc.hooks[0].site == "add");
    CHECK(e.hookSvc.hooks[0].owner == 42);
}

void testInstallDnwDenied() {
    Env e;
    e.provider->addDnwEntry({"add", "", "core", OL_DNW_CORE_OWNED});
    ol_hook_desc desc{};
    desc.structSize = OL_HOOK_DESC_V1_SIZE;
    desc.placement = OL_HOOK_BEFORE;
    desc.site = "add";
    void* nextSlot = nullptr;
    desc.detour = reinterpret_cast<ol_proc_fn>(0xDEAD);
    desc.nextSlot = &nextSlot;
    ol_hook link{};
    CHECK(e.hooks().install(e.self(), &desc, &link) == OL_ERR_DENIED);
    CHECK(link.value == 0);
}

void testInstallAttachTimeFlag() {
    Env e;
    e.attachPhase = false;
    ol_hook_desc desc{};
    desc.structSize = OL_HOOK_DESC_V1_SIZE;
    desc.placement = OL_HOOK_BEFORE;
    desc.flags = OL_HOOK_FLAG_ATTACH_TIME;
    desc.site = "add";
    void* nextSlot = nullptr;
    desc.detour = reinterpret_cast<ol_proc_fn>(0xDEAD);
    desc.nextSlot = &nextSlot;
    ol_hook link{};
    CHECK(e.hooks().install(e.self(), &desc, &link) == OL_ERR_WRONG_PHASE);

    e.attachPhase = true;
    CHECK(e.hooks().install(e.self(), &desc, &link) == OL_OK);
}

void testInstallUnknownSite() {
    Env e;
    ol_hook_desc desc{};
    desc.structSize = OL_HOOK_DESC_V1_SIZE;
    desc.placement = OL_HOOK_BEFORE;
    desc.site = "nonexistent";
    void* nextSlot = nullptr;
    desc.detour = reinterpret_cast<ol_proc_fn>(0xDEAD);
    desc.nextSlot = &nextSlot;
    ol_hook link{};
    e.hookSvc.installResult = HookStatus::UnknownSite;
    CHECK(e.hooks().install(e.self(), &desc, &link) == OL_ERR_NOT_FOUND);
}

void testInstallInvalidDesc() {
    Env e;
    ol_hook link{};
    CHECK(e.hooks().install(e.self(), nullptr, &link) == OL_ERR_INVALID_ARG);

    ol_hook_desc desc{};
    desc.structSize = 4;
    CHECK(e.hooks().install(e.self(), &desc, &link) == OL_ERR_BAD_STRUCT_SIZE);

    desc.structSize = OL_HOOK_DESC_V1_SIZE;
    desc.site = nullptr;
    CHECK(e.hooks().install(e.self(), &desc, &link) == OL_ERR_INVALID_ARG);

    desc.site = "add";
    desc.detour = nullptr;
    CHECK(e.hooks().install(e.self(), &desc, &link) == OL_ERR_INVALID_ARG);

    desc.detour = reinterpret_cast<ol_proc_fn>(0xDEAD);
    desc.placement = OL_HOOK_BEFORE;
    desc.nextSlot = nullptr;
    CHECK(e.hooks().install(e.self(), &desc, &link) == OL_ERR_INVALID_ARG);

    desc.placement = 99;
    void* nextSlot = nullptr;
    desc.nextSlot = &nextSlot;
    CHECK(e.hooks().install(e.self(), &desc, &link) == OL_ERR_INVALID_ARG);
}

void testInstallUnknownModule() {
    Env e;
    ol_hook_desc desc{};
    desc.structSize = OL_HOOK_DESC_V1_SIZE;
    desc.placement = OL_HOOK_BEFORE;
    desc.site = "add";
    desc.module = "some_other_dll";
    void* nextSlot = nullptr;
    desc.detour = reinterpret_cast<ol_proc_fn>(0xDEAD);
    desc.nextSlot = &nextSlot;
    ol_hook link{};
    CHECK(e.hooks().install(e.self(), &desc, &link) == OL_ERR_NOT_FOUND);
}

void testRemoveBasic() {
    Env e;
    ol_hook_desc desc{};
    desc.structSize = OL_HOOK_DESC_V1_SIZE;
    desc.placement = OL_HOOK_BEFORE;
    desc.site = "add";
    void* nextSlot = nullptr;
    desc.detour = reinterpret_cast<ol_proc_fn>(0xDEAD);
    desc.nextSlot = &nextSlot;
    ol_hook link{};
    CHECK(e.hooks().install(e.self(), &desc, &link) == OL_OK);
    CHECK(e.hooks().remove(e.self(), link, 500) == OL_OK);
    CHECK(e.hookSvc.hooks.empty());
}

void testRemoveStale() {
    Env e;
    ol_hook link{999};
    CHECK(e.hooks().remove(e.self(), link, 500) == OL_ERR_STALE_HANDLE);
}

void testGetSiteBasic() {
    Env e;
    ol_hook_site_info info{};
    info.structSize = sizeof(info);
    CHECK(e.hooks().getSite(e.self(), nullptr, "add", &info) == OL_OK);
    CHECK(std::string(info.name) == "add");
    CHECK(std::string(info.section) == "core");
    CHECK(info.kind == OL_SITE_FUNCTION);
    CHECK((info.flags & OL_SITE_VERIFIED) != 0);
    CHECK(info.structSize == sizeof(ol_hook_site_info));
}

void testGetSiteFlags() {
    Env e;
    e.provider->addReplacedSite({"add", "", "core", "guard hook", OL_LINK_CORE_OWNED});
    e.provider->addDnwEntry({"call", "", "host", OL_DNW_HOST_OWNED});

    ol_hook_site_info info{};
    info.structSize = sizeof(info);
    CHECK(e.hooks().getSite(e.self(), nullptr, "add", &info) == OL_OK);
    CHECK((info.flags & OL_SITE_LOADER_REPLACED) != 0);
    CHECK((info.flags & OL_SITE_DO_NOT_WRITE) == 0);

    CHECK(e.hooks().getSite(e.self(), nullptr, "call", &info) == OL_OK);
    CHECK((info.flags & OL_SITE_DO_NOT_WRITE) != 0);
    CHECK((info.flags & OL_SITE_LOADER_REPLACED) == 0);
}

void testGetSiteNotFound() {
    Env e;
    ol_hook_site_info info{};
    info.structSize = sizeof(info);
    CHECK(e.hooks().getSite(e.self(), nullptr, "missing", &info) == OL_ERR_NOT_FOUND);
}

void testEnumSitesBasic() {
    Env e;
    ol_hook_site_info sites[8]{};
    sites[0].structSize = sizeof(sites[0]);
    uint32_t count = 0;
    CHECK(e.hooks().enumSites(e.self(), nullptr, sites, 8, &count) == OL_OK);
    CHECK(count == 3);
    std::vector<std::string> names;
    for (uint32_t i = 0; i < count; ++i) names.emplace_back(sites[i].name);
    CHECK(std::find(names.begin(), names.end(), "add") != names.end());
    CHECK(std::find(names.begin(), names.end(), "call") != names.end());
    CHECK(std::find(names.begin(), names.end(), "slot") != names.end());
}

void testEnumSitesCapacity() {
    Env e;
    ol_hook_site_info sites[2]{};
    sites[0].structSize = sizeof(sites[0]);
    uint32_t count = 0;
    CHECK(e.hooks().enumSites(e.self(), nullptr, sites, 2, &count) == OL_ERR_BUFFER_TOO_SMALL);
    CHECK(count == 3);
    CHECK(sites[0].structSize == sizeof(ol_hook_site_info));
}

void testQueryChainBasic() {
    Env e;
    ol_hook_desc desc{};
    desc.structSize = OL_HOOK_DESC_V1_SIZE;
    desc.placement = OL_HOOK_BEFORE;
    desc.site = "add";
    void* nextSlot = nullptr;
    desc.detour = reinterpret_cast<ol_proc_fn>(0xDEAD);
    desc.nextSlot = &nextSlot;
    ol_hook link1{}, link2{};
    CHECK(e.hooks().install(e.self(), &desc, &link1) == OL_OK);
    desc.priority = 10;
    CHECK(e.hooks().install(e.self(), &desc, &link2) == OL_OK);

    ol_hook_link_info chain[8]{};
    chain[0].structSize = sizeof(chain[0]);
    uint32_t count = 0;
    CHECK(e.hooks().queryChain(e.self(), nullptr, "add", chain, 8, &count) == OL_OK);
    CHECK(count == 2);
    CHECK(chain[0].structSize == sizeof(ol_hook_link_info));
}

void testQueryChainEmpty() {
    Env e;
    ol_hook_link_info chain[2]{};
    chain[0].structSize = sizeof(chain[0]);
    uint32_t count = 99;
    CHECK(e.hooks().queryChain(e.self(), nullptr, "add", chain, 2, &count) == OL_OK);
    CHECK(count == 0);
}

void testGetInFlightBasic() {
    Env e;
    e.hookSvc.hooks.push_back({"add", HookPlacement::Before, 0, false, 42, 7, 3});
    uint32_t count = 0;
    ol_hook link{7};
    CHECK(e.hooks().getInFlight(e.self(), link, &count) == OL_OK);
    CHECK(count == 3);
}

void testGetInFlightStale() {
    Env e;
    uint32_t count = 0;
    ol_hook link{999};
    CHECK(e.hooks().getInFlight(e.self(), link, &count) == OL_ERR_STALE_HANDLE);
}

void testWaitIdleImmediate() {
    Env e;
    e.hookSvc.hooks.push_back({"add", HookPlacement::Before, 0, false, 42, 7, 0});
    ol_hook link{7};
    CHECK(e.hooks().waitIdle(e.self(), link, 100) == OL_OK);
}

void testEnumModulesBasic() {
    Env e;
    ol_module_info modules[4]{};
    modules[0].structSize = sizeof(modules[0]);
    uint32_t count = 0;
    CHECK(e.hooks().enumModules(e.self(), modules, 4, &count) == OL_OK);
    CHECK(count == 1);
    CHECK((modules[0].flags & OL_MODULE_HOSTED_IMAGE) != 0);
    CHECK((modules[0].flags & OL_MODULE_HAS_SITES) != 0);
    CHECK(modules[0].siteCount == 3);
    CHECK(modules[0].size == Env::kSize);
    CHECK(modules[0].structSize == sizeof(ol_module_info));
}

void testGetModuleHosted() {
    Env e;
    ol_module_info info{};
    info.structSize = sizeof(info);
    CHECK(e.hooks().getModule(e.self(), nullptr, &info) == OL_OK);
    CHECK((info.flags & OL_MODULE_HOSTED_IMAGE) != 0);
    CHECK(e.hooks().getModule(e.self(), "", &info) == OL_OK);
    CHECK((info.flags & OL_MODULE_HOSTED_IMAGE) != 0);
}

void testGetModuleNotFound() {
    Env e;
    ol_module_info info{};
    info.structSize = sizeof(info);
    CHECK(e.hooks().getModule(e.self(), "nonexistent", &info) == OL_ERR_NOT_FOUND);
}

void testEnumReplacedBasic() {
    Env e;
    e.provider->addReplacedSite({"add", "", "core", "guard hook for compatibility", OL_LINK_CORE_OWNED});

    ol_replaced_site sites[4]{};
    sites[0].structSize = sizeof(sites[0]);
    uint32_t count = 0;
    CHECK(e.hooks().enumReplaced(e.self(), sites, 4, &count) == OL_OK);
    CHECK(count == 1);
    CHECK(std::string(sites[0].site) == "add");
    CHECK(std::string(sites[0].owner) == "core");
    CHECK(std::string(sites[0].reason) == "guard hook for compatibility");
    CHECK(sites[0].flags == OL_LINK_CORE_OWNED);
    CHECK(sites[0].structSize == sizeof(ol_replaced_site));
}

void testEnumDoNotWriteBasic() {
    Env e;
    e.provider->addDnwEntry({"call", "", "host", OL_DNW_HOST_OWNED});
    e.provider->addDnwEntry({"slot", "", "core", OL_DNW_INTEGRITY});

    ol_dnw_entry entries[8]{};
    entries[0].structSize = sizeof(entries[0]);
    uint32_t count = 0;
    CHECK(e.hooks().enumDoNotWrite(e.self(), entries, 8, &count) == OL_OK);
    CHECK(count == 2);
    CHECK(std::string(entries[0].name) == "call");
    CHECK(entries[0].reason == OL_DNW_HOST_OWNED);
    CHECK(std::string(entries[1].name) == "slot");
    CHECK(entries[1].reason == OL_DNW_INTEGRITY);
}

void testCheckSiteOk() {
    Env e;
    CHECK(e.hooks().checkSite(e.self(), nullptr, "add") == OL_OK);
}

void testCheckSiteDenied() {
    Env e;
    e.provider->addDnwEntry({"add", "", "core", OL_DNW_UNSAFE});
    CHECK(e.hooks().checkSite(e.self(), nullptr, "add") == OL_ERR_DENIED);
    CHECK(e.hooks().checkSite(e.self(), nullptr, "call") == OL_OK);
}

// ---- Research API tests -----------------------------------------------------

void testGetModuleRange() {
    Env e;
    uintptr_t base = 0;
    size_t size = 0;
    CHECK(e.research().getModuleRange(e.self(), nullptr, &base, &size) == OL_OK);
    CHECK(base == Env::kBase);
    CHECK(size == Env::kSize);
}

void testResolveSite() {
    Env e;
    uintptr_t address = 0;
    uint32_t length = 0;
    CHECK(e.research().resolveSite(e.self(), nullptr, "add", &address, &length) == OL_OK);
    CHECK(address == Env::kBase + 0x1000);
    CHECK(length == 9);
}

void testResolveSiteNotFound() {
    Env e;
    uintptr_t address = 0;
    uint32_t length = 0;
    CHECK(e.research().resolveSite(e.self(), nullptr, "missing", &address, &length) == OL_ERR_NOT_FOUND);
}

void testCheckWritableOk() {
    Env e;
    CHECK(e.research().checkWritable(e.self(), Env::kBase + 0x1000, 9) == OL_OK);
}

void testCheckWritableDenied() {
    Env e;
    e.provider->addDnwEntry({"add", "", "core", OL_DNW_CORE_OWNED});
    CHECK(e.research().checkWritable(e.self(), Env::kBase + 0x1000, 9) == OL_ERR_DENIED);
}

void testCheckWritableOutOfBounds() {
    Env e;
    CHECK(e.research().checkWritable(e.self(), Env::kBase + Env::kSize, 1) == OL_ERR_INVALID_ARG);
    CHECK(e.research().checkWritable(e.self(), 0x1000, 1) == OL_ERR_INVALID_ARG);
}

void testReadMemory() {
    Env e;
    uint8_t buf[16]{};
    CHECK(e.research().readMemory(e.self(), Env::kBase + 0x1000, buf, 16) == OL_OK);
    CHECK(e.memBackend.reads.size() == 1);
    CHECK(e.memBackend.reads[0].first == Env::kBase + 0x1000);
}

void testWriteMemory() {
    Env e;
    uint8_t data[4] = {0x90, 0x90, 0x90, 0x90};
    ol_research_patch patch{};
    CHECK(e.research().writeMemory(e.self(), Env::kBase + 0x1000, data, 4, &patch) == OL_OK);
    CHECK(patch.value != 0);
    CHECK(e.memBackend.writes.size() == 1);
}

void testWriteMemoryDnw() {
    Env e;
    e.provider->addDnwEntry({"add", "", "core", OL_DNW_CORE_OWNED});
    uint8_t data[4] = {0x90, 0x90, 0x90, 0x90};
    ol_research_patch patch{};
    CHECK(e.research().writeMemory(e.self(), Env::kBase + 0x1000, data, 4, &patch) == OL_ERR_DENIED);
    CHECK(patch.value == 0);
}

void testRevertWrite() {
    Env e;
    ol_research_patch patch{1};
    CHECK(e.research().revertWrite(e.self(), patch) == OL_OK);
}

void testInstallRawHook() {
    Env e;
    ol_raw_hook_desc desc{};
    desc.structSize = OL_RAW_HOOK_DESC_V1_SIZE;
    desc.placement = OL_HOOK_BEFORE;
    desc.module = nullptr;
    desc.offset = 0x1000;
    desc.detour = reinterpret_cast<ol_proc_fn>(0xDEAD);
    void* nextSlot = nullptr;
    desc.nextSlot = &nextSlot;
    ol_hook link{};
    CHECK(e.research().installRawHook(e.self(), &desc, &link) == OL_OK);
    CHECK(link.value != 0);
}

void testInstallRawHookDnw() {
    Env e;
    e.provider->addDnwEntry({"add", "", "core", OL_DNW_CORE_OWNED});
    ol_raw_hook_desc desc{};
    desc.structSize = OL_RAW_HOOK_DESC_V1_SIZE;
    desc.placement = OL_HOOK_BEFORE;
    desc.module = nullptr;
    desc.offset = 0x1000;
    desc.detour = reinterpret_cast<ol_proc_fn>(0xDEAD);
    void* nextSlot = nullptr;
    desc.nextSlot = &nextSlot;
    ol_hook link{};
    CHECK(e.research().installRawHook(e.self(), &desc, &link) == OL_ERR_DENIED);
}

void testInstallRawHookOutOfBounds() {
    Env e;
    ol_raw_hook_desc desc{};
    desc.structSize = OL_RAW_HOOK_DESC_V1_SIZE;
    desc.placement = OL_HOOK_BEFORE;
    desc.module = nullptr;
    desc.offset = 0xFFFFF;
    desc.detour = reinterpret_cast<ol_proc_fn>(0xDEAD);
    void* nextSlot = nullptr;
    desc.nextSlot = &nextSlot;
    ol_hook link{};
    CHECK(e.research().installRawHook(e.self(), &desc, &link) == OL_ERR_INVALID_ARG);
}

// ---- Review regressions ------------------------------------------------------

ol_hook_desc beforeDesc(const char* site, void** nextSlot) {
    ol_hook_desc desc{};
    desc.structSize = OL_HOOK_DESC_V1_SIZE;
    desc.placement = OL_HOOK_BEFORE;
    desc.site = site;
    desc.detour = reinterpret_cast<ol_proc_fn>(0xDEAD);
    desc.nextSlot = nextSlot;
    return desc;
}

// More links than any fixed scratch buffer: queryChain, getInFlight and
// getSite must stay in bounds (ASan) and report every link.
void testLongChain() {
    Env e;
    constexpr uint32_t kLinks = 200;
    for (uint32_t i = 0; i < kLinks; ++i) {
        e.hookSvc.hooks.push_back({"add", HookPlacement::Before, static_cast<int32_t>(i), i == kLinks - 1,
                                   42, 1000 + i, i});
    }
    std::vector<ol_hook_link_info> chain(kLinks + 8);
    chain[0].structSize = sizeof(ol_hook_link_info);
    uint32_t count = 0;
    CHECK(e.hooks().queryChain(e.self(), nullptr, "add", chain.data(), static_cast<uint32_t>(chain.size()),
                               &count) == OL_OK);
    CHECK(count == kLinks);
    CHECK(chain[kLinks - 1].link.value == 1000 + kLinks - 1);
    CHECK(chain[kLinks - 1].inFlight == kLinks - 1);

    // Capacity below the total: BUFFER_TOO_SMALL, nothing written past capacity.
    std::vector<ol_hook_link_info> small(70);
    small[0].structSize = sizeof(ol_hook_link_info);
    small[69].priority = 12345;
    CHECK(e.hooks().queryChain(e.self(), nullptr, "add", small.data(), 69, &count) == OL_ERR_BUFFER_TOO_SMALL);
    CHECK(count == kLinks);
    CHECK(small[68].link.value == 1000 + 68);
    CHECK(small[69].priority == 12345);

    // A link past index 64 is still found.
    uint32_t inFlight = 0;
    CHECK(e.hooks().getInFlight(e.self(), ol_hook{1000 + 150}, &inFlight) == OL_OK);
    CHECK(inFlight == 150);

    ol_hook_site_info info{};
    info.structSize = sizeof(info);
    CHECK(e.hooks().getSite(e.self(), nullptr, "add", &info) == OL_OK);
    CHECK(info.linkCount == kLinks);
    CHECK((info.flags & OL_SITE_EXCLUSIVE_HELD) != 0);
}

// A plugin acts only on its own links; core links (owner 0) are off limits.
void testLinkOwnership() {
    Env e;
    void* nextSlot = nullptr;
    ol_hook_desc desc = beforeDesc("add", &nextSlot);
    ol_hook mine{};
    CHECK(e.hooks().install(e.self(), &desc, &mine) == OL_OK);
    e.hookSvc.hooks.push_back({"call", HookPlacement::Before, 0, false, kCoreOwner, 500, 0});

    const ol_plugin other{77};
    uint32_t inFlight = 0;
    CHECK(e.hooks().remove(other, mine, 100) == OL_ERR_DENIED);
    CHECK(e.hooks().getInFlight(other, mine, &inFlight) == OL_ERR_DENIED);
    CHECK(e.hooks().waitIdle(other, mine, 10) == OL_ERR_DENIED);
    CHECK(e.hookSvc.hooks.size() == 2);

    const ol_hook core{500};
    CHECK(e.hooks().remove(e.self(), core, 100) == OL_ERR_DENIED);
    CHECK(e.hooks().getInFlight(e.self(), core, &inFlight) == OL_ERR_DENIED);
    CHECK(e.hookSvc.hooks.size() == 2);

    // A null token never acts as the core.
    const ol_plugin nullSelf{0};
    CHECK(e.hooks().remove(nullSelf, core, 100) == OL_ERR_INVALID_ARG);
    CHECK(e.hooks().install(nullSelf, &desc, &mine) == OL_ERR_INVALID_ARG);
    CHECK(mine.value == 0);
    CHECK(e.hookSvc.hooks.size() == 2);

    ol_hook own{e.hookSvc.hooks[0].id};
    CHECK(e.hooks().remove(e.self(), own, 100) == OL_OK);
    CHECK(e.hookSvc.hooks.size() == 1);
}

// A caller compiled against an older, smaller struct: stride and copy follow
// its structSize; nothing past it is written.
void testSmallStructSize() {
    Env e;
    struct SmallSite {
        uint32_t structSize;
        uint32_t kind;
        uint32_t flags;
        uint32_t linkCount;
    };
    constexpr uint32_t kSmall = sizeof(SmallSite);
    // Exactly-sized heap buffer so ASan catches any write past 3 small elements.
    auto raw = std::make_unique<unsigned char[]>(kSmall * 3);
    std::memset(raw.get(), 0xCC, kSmall * 3);
    std::memcpy(raw.get(), &kSmall, sizeof(kSmall));
    auto* out = reinterpret_cast<ol_hook_site_info*>(raw.get());
    uint32_t count = 0;
    CHECK(e.hooks().enumSites(e.self(), nullptr, out, 3, &count) == OL_OK);
    CHECK(count == 3);
    for (uint32_t i = 0; i < 3; ++i) {
        SmallSite s{};
        std::memcpy(&s, raw.get() + kSmall * i, kSmall);
        CHECK(s.structSize == kSmall);
        CHECK((s.flags & OL_SITE_VERIFIED) != 0);
    }

    auto one = std::make_unique<unsigned char[]>(kSmall);
    std::memcpy(one.get(), &kSmall, sizeof(kSmall));
    CHECK(e.hooks().getSite(e.self(), nullptr, "add", reinterpret_cast<ol_hook_site_info*>(one.get())) == OL_OK);
    SmallSite s{};
    std::memcpy(&s, one.get(), kSmall);
    CHECK(s.structSize == kSmall);
    CHECK(s.kind == OL_SITE_FUNCTION);

    // 8-byte module info prefix: structSize and flags only.
    constexpr uint32_t kTiny = 8;
    auto mod = std::make_unique<unsigned char[]>(kTiny);
    std::memcpy(mod.get(), &kTiny, sizeof(kTiny));
    CHECK(e.hooks().getModule(e.self(), nullptr, reinterpret_cast<ol_module_info*>(mod.get())) == OL_OK);
    CHECK(e.hooks().enumModules(e.self(), reinterpret_cast<ol_module_info*>(mod.get()), 1, &count) == OL_OK);
    uint32_t written = 0, flags = 0;
    std::memcpy(&written, mod.get(), 4);
    std::memcpy(&flags, mod.get() + 4, 4);
    CHECK(written == kTiny);
    CHECK((flags & OL_MODULE_HOSTED_IMAGE) != 0);

    // A larger caller struct: zero-filled tail, structSize = what the core wrote.
    struct Bigger {
        ol_dnw_entry entry;
        uint32_t tail;
    };
    e.provider->addDnwEntry({"call", "", "host", OL_DNW_HOST_OWNED});
    Bigger big[2];
    std::memset(big, 0xCC, sizeof(big));
    big[0].entry.structSize = sizeof(Bigger);
    CHECK(e.hooks().enumDoNotWrite(e.self(), &big[0].entry, 2, &count) == OL_OK);
    CHECK(count == 1);
    CHECK(big[0].entry.structSize == sizeof(ol_dnw_entry));
    CHECK(big[0].tail == 0);
    CHECK(big[1].tail == 0xCCCCCCCCu);
}

void testOutStructValidation() {
    Env e;
    uint32_t count = 0;
    // NULL out with capacity > 0.
    CHECK(e.hooks().enumSites(e.self(), nullptr, nullptr, 4, &count) == OL_ERR_INVALID_ARG);
    CHECK(e.hooks().queryChain(e.self(), nullptr, "add", nullptr, 4, &count) == OL_ERR_INVALID_ARG);
    CHECK(e.hooks().enumModules(e.self(), nullptr, 4, &count) == OL_ERR_INVALID_ARG);
    CHECK(e.hooks().enumReplaced(e.self(), nullptr, 4, &count) == OL_ERR_INVALID_ARG);
    CHECK(e.hooks().enumDoNotWrite(e.self(), nullptr, 4, &count) == OL_ERR_INVALID_ARG);
    // NULL out with capacity 0 is the count query.
    CHECK(e.hooks().enumSites(e.self(), nullptr, nullptr, 0, &count) == OL_ERR_BUFFER_TOO_SMALL);
    CHECK(count == 3);
    // structSize 0.
    ol_hook_site_info info{};
    CHECK(e.hooks().getSite(e.self(), nullptr, "add", &info) == OL_ERR_BAD_STRUCT_SIZE);
    ol_module_info mod{};
    CHECK(e.hooks().getModule(e.self(), nullptr, &mod) == OL_ERR_BAD_STRUCT_SIZE);
    ol_hook_site_info sites[3]{};
    CHECK(e.hooks().enumSites(e.self(), nullptr, sites, 3, &count) == OL_ERR_BAD_STRUCT_SIZE);
}

void testMemoryBounds() {
    Env e;
    // address + length wraps around: never in bounds.
    CHECK(e.research().checkWritable(e.self(), Env::kBase, SIZE_MAX) == OL_ERR_INVALID_ARG);
    CHECK(e.research().checkWritable(e.self(), Env::kBase + 0x10, SIZE_MAX - 0x8) == OL_ERR_INVALID_ARG);
    CHECK(e.research().checkWritable(e.self(), UINTPTR_MAX, 2) == OL_ERR_INVALID_ARG);
    CHECK(e.research().checkWritable(e.self(), Env::kBase, Env::kSize) == OL_OK);
    CHECK(e.research().checkWritable(e.self(), Env::kBase, Env::kSize + 1) == OL_ERR_INVALID_ARG);
    CHECK(e.research().checkWritable(e.self(), Env::kBase + Env::kSize - 1, 1) == OL_OK);

    uint8_t buf[16]{};
    CHECK(e.research().readMemory(e.self(), 0x1000, buf, 16) == OL_ERR_INVALID_ARG);
    CHECK(e.research().readMemory(e.self(), Env::kBase + Env::kSize - 8, buf, 16) == OL_ERR_INVALID_ARG);
    CHECK(e.research().readMemory(e.self(), Env::kBase, buf, SIZE_MAX) == OL_ERR_INVALID_ARG);
    CHECK(e.memBackend.reads.empty());

    ol_research_patch patch{};
    CHECK(e.research().writeMemory(e.self(), 0x1000, buf, 4, &patch) == OL_ERR_INVALID_ARG);
    CHECK(e.research().writeMemory(e.self(), Env::kBase + Env::kSize - 2, buf, 4, &patch) == OL_ERR_INVALID_ARG);
    CHECK(e.research().writeMemory(e.self(), Env::kBase, buf, SIZE_MAX, &patch) == OL_ERR_INVALID_ARG);
    CHECK(e.memBackend.writes.empty());

    // DNW overlap near the top of the address space does not wrap.
    e.provider->addSite({"top", "core", "", SiteKind::Function, 0, 16, UINTPTR_MAX - 15});
    e.provider->addDnwEntry({"top", "", "core", OL_DNW_CORE_OWNED});
    e.provider->addDnwEntry({"add", "", "core", OL_DNW_CORE_OWNED});
    CHECK(e.provider->isDnwAddress(UINTPTR_MAX - 4, 4));
    CHECK(!e.provider->isDnwAddress(0, 0x100));
    CHECK(e.provider->isDnwAddress(Env::kBase + 0x1008, SIZE_MAX - (Env::kBase + 0x1008)));
    CHECK(!e.provider->isDnwAddress(Env::kBase + 0x1009, 4));
    CHECK(e.provider->isDnwAddress(Env::kBase + 0xF00, 0x101));
    CHECK(!e.provider->isDnwAddress(Env::kBase + 0xF00, 0x100));
}

// The inline patch span, not just its first byte, must clear do-not-write ranges.
void testRawHookSpan() {
    Env e;
    e.provider->addDnwEntry({"add", "", "core", OL_DNW_CORE_OWNED});
    ol_raw_hook_desc desc{};
    desc.structSize = OL_RAW_HOOK_DESC_V1_SIZE;
    desc.placement = OL_HOOK_BEFORE;
    desc.offset = 0x1000 - 8; // patch would spill into "add" at 0x1000
    desc.detour = reinterpret_cast<ol_proc_fn>(0xDEAD);
    void* nextSlot = nullptr;
    desc.nextSlot = &nextSlot;
    ol_hook link{};
    CHECK(e.research().installRawHook(e.self(), &desc, &link) == OL_ERR_DENIED);
    desc.offset = 0x1000 - 16; // span ends right at the entry
    CHECK(e.research().installRawHook(e.self(), &desc, &link) == OL_OK);

    // Placement and nextSlot are validated.
    desc.offset = 0x2000;
    desc.placement = 7;
    CHECK(e.research().installRawHook(e.self(), &desc, &link) == OL_ERR_INVALID_ARG);
    desc.placement = OL_HOOK_AFTER;
    desc.nextSlot = nullptr;
    CHECK(e.research().installRawHook(e.self(), &desc, &link) == OL_ERR_INVALID_ARG);
    desc.placement = OL_HOOK_REPLACE;
    CHECK(e.research().installRawHook(e.self(), &desc, &link) == OL_OK);

    // Offsets at or past the module end, including ones that would wrap base + offset.
    desc.offset = Env::kSize;
    CHECK(e.research().installRawHook(e.self(), &desc, &link) == OL_ERR_INVALID_ARG);
    desc.offset = UINT64_MAX - 0x10;
    CHECK(e.research().installRawHook(e.self(), &desc, &link) == OL_ERR_INVALID_ARG);
    // The last bytes of the module: span clipped, still installable.
    desc.offset = Env::kSize - 1;
    CHECK(e.research().installRawHook(e.self(), &desc, &link) == OL_OK);
}

// ---- Table layout checks ----------------------------------------------------

void testTableLayout() {
    Env e;
    CHECK(e.hooks().structSize == OL_HOOKS_API_V1_SIZE);
    CHECK(e.hooks().version == OL_HOOKS_VERSION);
    CHECK(e.hooks().install != nullptr);
    CHECK(e.hooks().remove != nullptr);
    CHECK(e.hooks().getSite != nullptr);
    CHECK(e.hooks().enumSites != nullptr);
    CHECK(e.hooks().queryChain != nullptr);
    CHECK(e.hooks().getInFlight != nullptr);
    CHECK(e.hooks().waitIdle != nullptr);
    CHECK(e.hooks().enumModules != nullptr);
    CHECK(e.hooks().getModule != nullptr);
    CHECK(e.hooks().enumReplaced != nullptr);
    CHECK(e.hooks().enumDoNotWrite != nullptr);
    CHECK(e.hooks().checkSite != nullptr);

    CHECK(e.research().structSize == OL_RESEARCH_API_V1_SIZE);
    CHECK(e.research().version == OL_RESEARCH_VERSION);
    CHECK(e.research().getModuleRange != nullptr);
    CHECK(e.research().resolveSite != nullptr);
    CHECK(e.research().checkWritable != nullptr);
    CHECK(e.research().readMemory != nullptr);
    CHECK(e.research().writeMemory != nullptr);
    CHECK(e.research().revertWrite != nullptr);
    CHECK(e.research().installRawHook != nullptr);
}

} // anonymous namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <test_name>\n", argv[0]);
        return 2;
    }
    const std::string name = argv[1];
    const std::map<std::string, void (*)()> tests = {
        {"install_basic", testInstallBasic},
        {"install_dnw_denied", testInstallDnwDenied},
        {"install_attach_time_flag", testInstallAttachTimeFlag},
        {"install_unknown_site", testInstallUnknownSite},
        {"install_invalid_desc", testInstallInvalidDesc},
        {"install_unknown_module", testInstallUnknownModule},
        {"remove_basic", testRemoveBasic},
        {"remove_stale", testRemoveStale},
        {"get_site_basic", testGetSiteBasic},
        {"get_site_flags", testGetSiteFlags},
        {"get_site_not_found", testGetSiteNotFound},
        {"enum_sites_basic", testEnumSitesBasic},
        {"enum_sites_capacity", testEnumSitesCapacity},
        {"query_chain_basic", testQueryChainBasic},
        {"query_chain_empty", testQueryChainEmpty},
        {"get_in_flight_basic", testGetInFlightBasic},
        {"get_in_flight_stale", testGetInFlightStale},
        {"wait_idle_immediate", testWaitIdleImmediate},
        {"enum_modules_basic", testEnumModulesBasic},
        {"get_module_hosted", testGetModuleHosted},
        {"get_module_not_found", testGetModuleNotFound},
        {"enum_replaced_basic", testEnumReplacedBasic},
        {"enum_do_not_write_basic", testEnumDoNotWriteBasic},
        {"check_site_ok", testCheckSiteOk},
        {"check_site_denied", testCheckSiteDenied},
        {"get_module_range", testGetModuleRange},
        {"resolve_site", testResolveSite},
        {"resolve_site_not_found", testResolveSiteNotFound},
        {"check_writable_ok", testCheckWritableOk},
        {"check_writable_denied", testCheckWritableDenied},
        {"check_writable_oob", testCheckWritableOutOfBounds},
        {"read_memory", testReadMemory},
        {"write_memory", testWriteMemory},
        {"write_memory_dnw", testWriteMemoryDnw},
        {"revert_write", testRevertWrite},
        {"install_raw_hook", testInstallRawHook},
        {"install_raw_hook_dnw", testInstallRawHookDnw},
        {"install_raw_hook_oob", testInstallRawHookOutOfBounds},
        {"table_layout", testTableLayout},
        {"long_chain", testLongChain},
        {"link_ownership", testLinkOwnership},
        {"small_struct_size", testSmallStructSize},
        {"out_struct_validation", testOutStructValidation},
        {"memory_bounds", testMemoryBounds},
        {"raw_hook_span", testRawHookSpan},
    };
    if (name == "all") {
        int failedTests = 0;
        for (const auto& [tname, fn] : tests) {
            g_failures = 0;
            fn();
            if (g_failures != 0) ++failedTests;
            std::printf("%s: %s\n", tname.c_str(), g_failures == 0 ? "ok" : "FAILED");
        }
        std::printf("%zu tests, %d failed\n", tests.size(), failedTests);
        return failedTests == 0 ? 0 : 1;
    }
    if (tests.count(name) == 0) {
        std::fprintf(stderr, "unknown test: %s\n", name.c_str());
        return 2;
    }
    tests.at(name)();
    std::printf("%s: %s\n", name.c_str(), g_failures == 0 ? "ok" : "FAILED");
    return g_failures == 0 ? 0 : 1;
}
