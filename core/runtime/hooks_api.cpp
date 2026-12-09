#include "hooks_api.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>

namespace openloader::runtime {

namespace {

std::atomic<HooksApiProvider*> g_provider{nullptr};

HooksApiProvider* prov() noexcept { return g_provider.load(std::memory_order_acquire); }

bool moduleIsHosted(const char* module) noexcept {
    return module == nullptr || module[0] == '\0';
}

ol_result R(ol_result r) noexcept { return r; }
ol_result R(ol_api_status_t r) noexcept { return static_cast<ol_result>(r); }

ol_result mapHookStatus(internal::HookStatus status) noexcept {
    switch (status) {
        case internal::HookStatus::Ok: return R(OL_OK);
        case internal::HookStatus::InvalidArgument: return R(OL_ERR_INVALID_ARG);
        case internal::HookStatus::UnknownSite: return R(OL_ERR_NOT_FOUND);
        case internal::HookStatus::ManifestRefused: return R(OL_ERR_UNSUPPORTED);
        case internal::HookStatus::ExclusiveHeld: return R(OL_ERR_CONFLICT);
        case internal::HookStatus::SiteNotEmpty: return R(OL_ERR_CONFLICT);
        case internal::HookStatus::ReplaceHeld: return R(OL_ERR_CONFLICT);
        case internal::HookStatus::UnsupportedSite: return R(OL_ERR_UNSUPPORTED);
        case internal::HookStatus::OutOfMemory: return R(OL_ERR_INTERNAL);
        case internal::HookStatus::NotFound: return R(OL_ERR_STALE_HANDLE);
        case internal::HookStatus::Busy: return R(OL_ERR_BUSY);
        case internal::HookStatus::OwnerInactive: return R(OL_ERR_WRONG_PHASE);
    }
    return R(OL_ERR_INTERNAL);
}

void copyStr(char* dst, size_t cap, std::string_view src) noexcept {
    const size_t n = src.size() < cap - 1 ? src.size() : cap - 1;
    std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

uint32_t siteFlags(HooksApiProvider* p, const SiteRecord& site) noexcept {
    uint32_t flags = OL_SITE_VERIFIED;
    for (const auto& r : p->replaced()) {
        if (r.site == site.name && r.module == site.module) flags |= OL_SITE_LOADER_REPLACED;
    }
    if (p->isDnwUnlocked(site.module.c_str(), site.name.c_str())) flags |= OL_SITE_DO_NOT_WRITE;

    internal::HookLinkInfo links[16];
    const size_t count = p->hooks().queryChain(site.name, links, 16);
    for (size_t i = 0; i < count && i < 16; ++i) {
        if (links[i].exclusive) flags |= OL_SITE_EXCLUSIVE_HELD;
        if (links[i].placement == internal::HookPlacement::Replace) flags |= OL_SITE_REPLACE_HELD;
    }
    return flags;
}

void fillSiteInfo(ol_hook_site_info* out, const SiteRecord& site, uint32_t flags, uint32_t linkCount) noexcept {
    std::memset(out, 0, sizeof(*out));
    out->structSize = sizeof(ol_hook_site_info);
    out->kind = static_cast<uint32_t>(site.kind);
    out->flags = flags;
    out->linkCount = linkCount;
    copyStr(out->name, sizeof(out->name), site.name);
    copyStr(out->section, sizeof(out->section), site.section);
    copyStr(out->module, sizeof(out->module), site.module);
}

// ---- ol_hooks_api function implementations ---------------------------------

ol_result OL_CALL hooks_install(ol_plugin self, const ol_hook_desc* desc, ol_hook* outLink) OL_NOEXCEPT {
    auto* p = prov();
    if (!p || !desc || !outLink) return R(OL_ERR_INVALID_ARG);
    outLink->value = 0;
    if (desc->structSize < OL_HOOK_DESC_V1_SIZE) return R(OL_ERR_BAD_STRUCT_SIZE);
    if (!desc->site || !desc->detour) return R(OL_ERR_INVALID_ARG);
    if (desc->placement > OL_HOOK_REPLACE) return R(OL_ERR_INVALID_ARG);
    if (desc->placement != OL_HOOK_REPLACE && !desc->nextSlot) return R(OL_ERR_INVALID_ARG);
    if (!moduleIsHosted(desc->module)) return R(OL_ERR_NOT_FOUND);

    if ((desc->flags & OL_HOOK_FLAG_ATTACH_TIME) && !p->attachPhase().load(std::memory_order_acquire))
        return R(OL_ERR_WRONG_PHASE);

    if (p->isDnw(desc->module, desc->site)) return R(OL_ERR_DENIED);

    internal::HookRequest request;
    request.site = desc->site;
    request.placement = static_cast<internal::HookPlacement>(desc->placement);
    request.priority = desc->priority;
    request.exclusive = (desc->flags & OL_HOOK_FLAG_EXCLUSIVE) != 0;
    request.detour = reinterpret_cast<void*>(desc->detour);
    request.next = reinterpret_cast<void**>(desc->nextSlot);
    request.owner = self.value;
    request.ownerName = "";

    internal::HookLinkId linkId = 0;
    const internal::HookStatus status = p->hooks().install(request, linkId);
    outLink->value = linkId;
    return mapHookStatus(status);
}

ol_result OL_CALL hooks_remove(ol_plugin /*self*/, ol_hook link, uint32_t timeoutMs) OL_NOEXCEPT {
    auto* p = prov();
    if (!p) return R(OL_ERR_INTERNAL);
    if (link.value == 0) return R(OL_ERR_INVALID_ARG);
    return mapHookStatus(p->hooks().remove(link.value, std::chrono::milliseconds(timeoutMs)));
}

ol_result OL_CALL hooks_getSite(ol_plugin /*self*/, const char* module, const char* site,
                                ol_hook_site_info* out) OL_NOEXCEPT {
    auto* p = prov();
    if (!p || !site || !out) return R(OL_ERR_INVALID_ARG);
    if (!moduleIsHosted(module)) return R(OL_ERR_NOT_FOUND);

    std::lock_guard lock(p->mutex());
    for (const auto& s : p->sites()) {
        if (s.name == site) {
            const uint32_t f = siteFlags(p, s);
            const size_t count = p->hooks().queryChain(s.name, nullptr, 0);
            fillSiteInfo(out, s, f, static_cast<uint32_t>(count));
            return R(OL_OK);
        }
    }
    return R(OL_ERR_NOT_FOUND);
}

ol_result OL_CALL hooks_enumSites(ol_plugin /*self*/, const char* module, ol_hook_site_info* out,
                                   uint32_t capacity, uint32_t* outCount) OL_NOEXCEPT {
    auto* p = prov();
    if (!p || !outCount) return R(OL_ERR_INVALID_ARG);
    if (!moduleIsHosted(module)) { *outCount = 0; return R(OL_OK); }

    std::lock_guard lock(p->mutex());
    const auto& sites = p->sites();
    *outCount = static_cast<uint32_t>(sites.size());
    const uint32_t n = capacity < *outCount ? capacity : *outCount;
    for (uint32_t i = 0; i < n && out; ++i) {
        const uint32_t f = siteFlags(p, sites[i]);
        const size_t count = p->hooks().queryChain(sites[i].name, nullptr, 0);
        fillSiteInfo(&out[i], sites[i], f, static_cast<uint32_t>(count));
    }
    return *outCount > capacity ? R(OL_ERR_BUFFER_TOO_SMALL) : R(OL_OK);
}

ol_result OL_CALL hooks_queryChain(ol_plugin /*self*/, const char* module, const char* site,
                                    ol_hook_link_info* out, uint32_t capacity,
                                    uint32_t* outCount) OL_NOEXCEPT {
    auto* p = prov();
    if (!p || !site || !outCount) return R(OL_ERR_INVALID_ARG);
    if (!moduleIsHosted(module)) { *outCount = 0; return R(OL_OK); }

    internal::HookLinkInfo scratch[64];
    const size_t total = p->hooks().queryChain(site, scratch, 64);
    *outCount = static_cast<uint32_t>(total);
    const uint32_t n = capacity < *outCount ? capacity : *outCount;
    for (uint32_t i = 0; i < n && out; ++i) {
        std::memset(&out[i], 0, sizeof(out[i]));
        out[i].structSize = sizeof(ol_hook_link_info);
        out[i].placement = static_cast<uint32_t>(scratch[i].placement);
        out[i].link.value = scratch[i].id;
        out[i].owner.value = scratch[i].owner;
        out[i].priority = scratch[i].priority;
        out[i].flags = scratch[i].exclusive ? OL_LINK_EXCLUSIVE : 0u;
        if (scratch[i].owner == internal::kCoreOwner) {
            out[i].flags |= OL_LINK_CORE_OWNED;
            copyStr(out[i].ownerId, sizeof(out[i].ownerId), "core");
        } else {
            copyStr(out[i].ownerId, sizeof(out[i].ownerId),
                    std::string_view(scratch[i].ownerName.data()));
        }
        out[i].inFlight = static_cast<uint32_t>(scratch[i].inFlight);
    }
    return *outCount > capacity ? R(OL_ERR_BUFFER_TOO_SMALL) : R(OL_OK);
}

ol_result OL_CALL hooks_getInFlight(ol_plugin /*self*/, ol_hook link, uint32_t* outCount) OL_NOEXCEPT {
    auto* p = prov();
    if (!p || !outCount) return R(OL_ERR_INVALID_ARG);
    if (link.value == 0) return R(OL_ERR_INVALID_ARG);
    *outCount = 0;

    std::lock_guard lock(p->mutex());
    for (const auto& site : p->sites()) {
        internal::HookLinkInfo infos[64];
        const size_t n = p->hooks().queryChain(site.name, infos, 64);
        for (size_t i = 0; i < n; ++i) {
            if (infos[i].id == link.value) {
                *outCount = static_cast<uint32_t>(infos[i].inFlight);
                return R(OL_OK);
            }
        }
    }
    return R(OL_ERR_STALE_HANDLE);
}

ol_result OL_CALL hooks_waitIdle(ol_plugin self, ol_hook link, uint32_t timeoutMs) OL_NOEXCEPT {
    auto* p = prov();
    if (!p) return R(OL_ERR_INTERNAL);
    if (link.value == 0) return R(OL_ERR_INVALID_ARG);

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        uint32_t count = 0;
        const ol_result r = hooks_getInFlight(self, link, &count);
        if (r == R(OL_ERR_STALE_HANDLE)) return R(OL_ERR_STALE_HANDLE);
        if (OL_FAILED(r)) return r;
        if (count == 0) return R(OL_OK);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return R(OL_ERR_TIMEOUT);
}

ol_result OL_CALL hooks_enumModules(ol_plugin /*self*/, ol_module_info* out, uint32_t capacity,
                                     uint32_t* outCount) OL_NOEXCEPT {
    auto* p = prov();
    if (!p || !outCount) return R(OL_ERR_INVALID_ARG);

    std::lock_guard lock(p->mutex());
    const auto& modules = p->modules();
    *outCount = static_cast<uint32_t>(modules.size());
    const uint32_t n = capacity < *outCount ? capacity : *outCount;
    for (uint32_t i = 0; i < n && out; ++i) {
        std::memset(&out[i], 0, sizeof(out[i]));
        out[i].structSize = sizeof(ol_module_info);
        out[i].flags = modules[i].flags;
        out[i].size = modules[i].size;
        out[i].siteCount = modules[i].siteCount;
        copyStr(out[i].name, sizeof(out[i].name), modules[i].name);
    }
    return *outCount > capacity ? R(OL_ERR_BUFFER_TOO_SMALL) : R(OL_OK);
}

ol_result OL_CALL hooks_getModule(ol_plugin /*self*/, const char* module,
                                   ol_module_info* out) OL_NOEXCEPT {
    auto* p = prov();
    if (!p || !out) return R(OL_ERR_INVALID_ARG);

    std::lock_guard lock(p->mutex());
    const bool hosted = moduleIsHosted(module);
    for (const auto& m : p->modules()) {
        if ((hosted && (m.flags & OL_MODULE_HOSTED_IMAGE)) ||
            (!hosted && m.name == module)) {
            std::memset(out, 0, sizeof(*out));
            out->structSize = sizeof(ol_module_info);
            out->flags = m.flags;
            out->size = m.size;
            out->siteCount = m.siteCount;
            copyStr(out->name, sizeof(out->name), m.name);
            return R(OL_OK);
        }
    }
    return R(OL_ERR_NOT_FOUND);
}

ol_result OL_CALL hooks_enumReplaced(ol_plugin /*self*/, ol_replaced_site* out, uint32_t capacity,
                                      uint32_t* outCount) OL_NOEXCEPT {
    auto* p = prov();
    if (!p || !outCount) return R(OL_ERR_INVALID_ARG);

    std::lock_guard lock(p->mutex());
    const auto& replaced = p->replaced();
    *outCount = static_cast<uint32_t>(replaced.size());
    const uint32_t n = capacity < *outCount ? capacity : *outCount;
    for (uint32_t i = 0; i < n && out; ++i) {
        std::memset(&out[i], 0, sizeof(out[i]));
        out[i].structSize = sizeof(ol_replaced_site);
        out[i].flags = replaced[i].flags;
        copyStr(out[i].site, sizeof(out[i].site), replaced[i].site);
        copyStr(out[i].module, sizeof(out[i].module), replaced[i].module);
        copyStr(out[i].owner, sizeof(out[i].owner), replaced[i].owner);
        copyStr(out[i].reason, sizeof(out[i].reason), replaced[i].reason);
    }
    return *outCount > capacity ? R(OL_ERR_BUFFER_TOO_SMALL) : R(OL_OK);
}

ol_result OL_CALL hooks_enumDoNotWrite(ol_plugin /*self*/, ol_dnw_entry* out, uint32_t capacity,
                                        uint32_t* outCount) OL_NOEXCEPT {
    auto* p = prov();
    if (!p || !outCount) return R(OL_ERR_INVALID_ARG);

    std::lock_guard lock(p->mutex());
    const auto& dnw = p->dnwEntries();
    *outCount = static_cast<uint32_t>(dnw.size());
    const uint32_t n = capacity < *outCount ? capacity : *outCount;
    for (uint32_t i = 0; i < n && out; ++i) {
        std::memset(&out[i], 0, sizeof(out[i]));
        out[i].structSize = sizeof(ol_dnw_entry);
        out[i].reason = dnw[i].reason;
        copyStr(out[i].name, sizeof(out[i].name), dnw[i].name);
        copyStr(out[i].module, sizeof(out[i].module), dnw[i].module);
        copyStr(out[i].owner, sizeof(out[i].owner), dnw[i].owner);
    }
    return *outCount > capacity ? R(OL_ERR_BUFFER_TOO_SMALL) : R(OL_OK);
}

ol_result OL_CALL hooks_checkSite(ol_plugin /*self*/, const char* module, const char* site) OL_NOEXCEPT {
    auto* p = prov();
    if (!p || !site) return R(OL_ERR_INVALID_ARG);
    return p->isDnw(module, site) ? R(OL_ERR_DENIED) : R(OL_OK);
}

// ---- ol_research_api function implementations ------------------------------

ol_result OL_CALL research_getModuleRange(ol_plugin /*self*/, const char* module,
                                           uintptr_t* outBase, size_t* outSize) OL_NOEXCEPT {
    auto* p = prov();
    if (!p || !outBase || !outSize) return R(OL_ERR_INVALID_ARG);
    if (!moduleIsHosted(module)) return R(OL_ERR_NOT_FOUND);
    *outBase = p->moduleBase();
    *outSize = p->moduleSize();
    return R(OL_OK);
}

ol_result OL_CALL research_resolveSite(ol_plugin /*self*/, const char* module, const char* site,
                                        uintptr_t* outAddress, uint32_t* outLength) OL_NOEXCEPT {
    auto* p = prov();
    if (!p || !site || !outAddress || !outLength) return R(OL_ERR_INVALID_ARG);
    if (!moduleIsHosted(module)) return R(OL_ERR_NOT_FOUND);

    internal::SiteInfo info;
    if (!p->manifest().findSite(site, info)) return R(OL_ERR_NOT_FOUND);
    *outAddress = info.address;
    *outLength = info.length;
    return R(OL_OK);
}

ol_result OL_CALL research_checkWritable(ol_plugin /*self*/, uintptr_t address, size_t length) OL_NOEXCEPT {
    auto* p = prov();
    if (!p) return R(OL_ERR_INTERNAL);
    if (length == 0) return R(OL_ERR_INVALID_ARG);
    const uintptr_t base = p->moduleBase();
    const size_t size = p->moduleSize();
    if (address < base || address + length > base + size) return R(OL_ERR_INVALID_ARG);
    return p->isDnwAddress(address, length) ? R(OL_ERR_DENIED) : R(OL_OK);
}

ol_result OL_CALL research_readMemory(ol_plugin /*self*/, uintptr_t address, void* buffer,
                                       size_t length) OL_NOEXCEPT {
    auto* p = prov();
    if (!p || !buffer) return R(OL_ERR_INVALID_ARG);
    if (length == 0) return R(OL_OK);
    auto* backend = p->memBackend();
    if (!backend) return R(OL_ERR_UNSUPPORTED);
    return backend->readMemory(address, buffer, length);
}

ol_result OL_CALL research_writeMemory(ol_plugin self, uintptr_t address, const void* data,
                                        size_t length, ol_research_patch* outPatch) OL_NOEXCEPT {
    auto* p = prov();
    if (!p || !data || !outPatch) return R(OL_ERR_INVALID_ARG);
    outPatch->value = 0;
    if (length == 0) return R(OL_ERR_INVALID_ARG);
    if (p->isDnwAddress(address, length)) return R(OL_ERR_DENIED);
    auto* backend = p->memBackend();
    if (!backend) return R(OL_ERR_UNSUPPORTED);
    return backend->writeMemory(self.value, address, data, length, &outPatch->value);
}

ol_result OL_CALL research_revertWrite(ol_plugin self, ol_research_patch patch) OL_NOEXCEPT {
    auto* p = prov();
    if (!p) return R(OL_ERR_INTERNAL);
    if (patch.value == 0) return R(OL_ERR_INVALID_ARG);
    auto* backend = p->memBackend();
    if (!backend) return R(OL_ERR_UNSUPPORTED);
    return backend->revertWrite(self.value, patch.value);
}

ol_result OL_CALL research_installRawHook(ol_plugin self, const ol_raw_hook_desc* desc,
                                           ol_hook* outLink) OL_NOEXCEPT {
    auto* p = prov();
    if (!p || !desc || !outLink) return R(OL_ERR_INVALID_ARG);
    outLink->value = 0;
    if (desc->structSize < OL_RAW_HOOK_DESC_V1_SIZE) return R(OL_ERR_BAD_STRUCT_SIZE);
    if (!desc->detour) return R(OL_ERR_INVALID_ARG);
    if (!moduleIsHosted(desc->module)) return R(OL_ERR_NOT_FOUND);

    const uintptr_t base = p->moduleBase();
    const uintptr_t address = base + desc->offset;
    if (address < base || address >= base + p->moduleSize()) return R(OL_ERR_INVALID_ARG);
    if (p->isDnwAddress(address, 1)) return R(OL_ERR_DENIED);

    auto* backend = p->memBackend();
    if (!backend) return R(OL_ERR_UNSUPPORTED);
    return backend->installRawHook(self.value, desc, &outLink->value);
}

} // anonymous namespace

// ---- HooksApiProvider -------------------------------------------------------

HooksApiProvider::HooksApiProvider(internal::HookService& hooks, internal::ManifestStore& manifest,
                                   const std::atomic<bool>& attachPhase, uintptr_t moduleBase,
                                   size_t moduleSize) noexcept
    : hooks_(hooks), manifest_(manifest), attachPhase_(attachPhase),
      moduleBase_(moduleBase), moduleSize_(moduleSize) {
    buildTables();
    g_provider.store(this, std::memory_order_release);
}

HooksApiProvider::~HooksApiProvider() {
    g_provider.store(nullptr, std::memory_order_release);
}

void HooksApiProvider::addSite(const SiteRecord& site) {
    std::lock_guard lock(mutex_);
    sites_.push_back(site);
}

void HooksApiProvider::addModule(ModuleRecord module) {
    std::lock_guard lock(mutex_);
    modules_.push_back(std::move(module));
}

void HooksApiProvider::addReplacedSite(ReplacedSiteRecord record) {
    std::lock_guard lock(mutex_);
    replaced_.push_back(std::move(record));
}

void HooksApiProvider::addDnwEntry(DnwRecord record) {
    std::lock_guard lock(mutex_);
    dnw_.push_back(std::move(record));
}

bool HooksApiProvider::isDnwUnlocked(const char* module, const char* site) const noexcept {
    if (!site) return false;
    const std::string_view sv(site);
    for (const auto& d : dnw_) {
        if (d.name == sv) {
            if (moduleIsHosted(module) && d.module.empty()) return true;
            if (module && d.module == module) return true;
        }
    }
    return false;
}

bool HooksApiProvider::isDnw(const char* module, const char* site) const noexcept {
    std::lock_guard lock(mutex_);
    return isDnwUnlocked(module, site);
}

bool HooksApiProvider::isDnwAddress(uintptr_t address, size_t length) const noexcept {
    std::lock_guard lock(mutex_);
    for (const auto& site : sites_) {
        if (site.address < address + length && address < site.address + site.length) {
            if (isDnwUnlocked(site.module.c_str(), site.name.c_str())) return true;
        }
    }
    return false;
}

void HooksApiProvider::buildTables() noexcept {
    std::memset(&hooksTable_, 0, sizeof(hooksTable_));
    hooksTable_.structSize = OL_HOOKS_API_V1_SIZE;
    hooksTable_.version = OL_HOOKS_VERSION;
    hooksTable_.install = &hooks_install;
    hooksTable_.remove = &hooks_remove;
    hooksTable_.getSite = &hooks_getSite;
    hooksTable_.enumSites = &hooks_enumSites;
    hooksTable_.queryChain = &hooks_queryChain;
    hooksTable_.getInFlight = &hooks_getInFlight;
    hooksTable_.waitIdle = &hooks_waitIdle;
    hooksTable_.enumModules = &hooks_enumModules;
    hooksTable_.getModule = &hooks_getModule;
    hooksTable_.enumReplaced = &hooks_enumReplaced;
    hooksTable_.enumDoNotWrite = &hooks_enumDoNotWrite;
    hooksTable_.checkSite = &hooks_checkSite;

    std::memset(&researchTable_, 0, sizeof(researchTable_));
    researchTable_.structSize = OL_RESEARCH_API_V1_SIZE;
    researchTable_.version = OL_RESEARCH_VERSION;
    researchTable_.getModuleRange = &research_getModuleRange;
    researchTable_.resolveSite = &research_resolveSite;
    researchTable_.checkWritable = &research_checkWritable;
    researchTable_.readMemory = &research_readMemory;
    researchTable_.writeMemory = &research_writeMemory;
    researchTable_.revertWrite = &research_revertWrite;
    researchTable_.installRawHook = &research_installRawHook;
}

} // namespace openloader::runtime
