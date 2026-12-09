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
    CHECK(e.hooks().getSite(e.self(), nullptr, "missing", &info) == OL_ERR_NOT_FOUND);
}

void testEnumSitesBasic() {
    Env e;
    ol_hook_site_info sites[8]{};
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
    uint32_t count = 0;
    CHECK(e.hooks().queryChain(e.self(), nullptr, "add", chain, 8, &count) == OL_OK);
    CHECK(count == 2);
    CHECK(chain[0].structSize == sizeof(ol_hook_link_info));
}

void testQueryChainEmpty() {
    Env e;
    ol_hook_link_info chain[2]{};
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
    CHECK(e.hooks().getModule(e.self(), nullptr, &info) == OL_OK);
    CHECK((info.flags & OL_MODULE_HOSTED_IMAGE) != 0);
    CHECK(e.hooks().getModule(e.self(), "", &info) == OL_OK);
    CHECK((info.flags & OL_MODULE_HOSTED_IMAGE) != 0);
}

void testGetModuleNotFound() {
    Env e;
    ol_module_info info{};
    CHECK(e.hooks().getModule(e.self(), "nonexistent", &info) == OL_ERR_NOT_FOUND);
}

void testEnumReplacedBasic() {
    Env e;
    e.provider->addReplacedSite({"add", "", "core", "guard hook for compatibility", OL_LINK_CORE_OWNED});

    ol_replaced_site sites[4]{};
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
    };
    if (name == "all") {
        for (const auto& [tname, fn] : tests) {
            g_failures = 0;
            fn();
            std::printf("%s: %s\n", tname.c_str(), g_failures == 0 ? "ok" : "FAILED");
        }
        return 0;
    }
    if (tests.count(name) == 0) {
        std::fprintf(stderr, "unknown test: %s\n", name.c_str());
        return 2;
    }
    tests.at(name)();
    std::printf("%s: %s\n", name.c_str(), g_failures == 0 ? "ok" : "FAILED");
    return g_failures == 0 ? 0 : 1;
}
