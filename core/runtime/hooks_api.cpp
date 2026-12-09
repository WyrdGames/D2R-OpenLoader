#include "hooks_api.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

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

// Inline patch span an engine writes at a raw hook address: a 14-byte absolute
// jump rounded up. The whole span must stay clear of do-not-write ranges.
constexpr size_t kRawHookPatchSpan = 16;

// Overflow-safe: true when [address, address + length) lies in the hosted module.
bool inModule(const HooksApiProvider* p, uintptr_t address, size_t length) noexcept {
    const uintptr_t base = p->moduleBase();
    const size_t size = p->moduleSize();
    if (length > size || address < base) return false;
    return (address - base) <= size - length;
}

// Every link at a site, however long the chain. The chain may grow between the
// count and the copy, so the result is clamped to what the second call wrote.
std::vector<internal::HookLinkInfo> chainOf(HooksApiProvider* p, std::string_view site) {
    std::vector<internal::HookLinkInfo> links;
    for (int attempt = 0; attempt < 4; ++attempt) {
        const size_t total = p->hooks().queryChain(site, nullptr, 0);
        links.resize(total);
        const size_t written = p->hooks().queryChain(site, links.data(), links.size());
        if (written <= links.size()) {
            links.resize(written);
            return links;
        }
    }
    return links; // still racing: what fits in the last buffer
}

// Finds a link on any known site. Caller holds p->mutex().
bool findLinkUnlocked(HooksApiProvider* p, uint64_t id, internal::HookLinkInfo& out) {
    for (const auto& site : p->sites()) {
        for (const auto& info : chainOf(p, site.name)) {
            if (info.id == id) {
                out = info;
                return true;
            }
        }
    }
    return false;
}

// Output structs and arrays [api.h convention 1]: the caller's structSize
// (element 0 for arrays) is the stride. Returns false when it is too small to
// hold structSize itself.
template <typename T>
bool callerStride(const T* out, uint32_t& stride) noexcept {
    stride = out->structSize;
    return stride >= sizeof(uint32_t);
}

// Zero-fills one caller element, copies min(stride, sizeof(T)) bytes of `full`
// and stores that byte count in the element's structSize.
template <typename T>
void writeOut(T* base, uint32_t stride, uint32_t index, const T& full) noexcept {
    auto* dst = reinterpret_cast<unsigned char*>(base) + static_cast<size_t>(stride) * index;
    const uint32_t n = stride < sizeof(T) ? stride : static_cast<uint32_t>(sizeof(T));
    std::memset(dst, 0, stride);
    std::memcpy(dst, &full, n);
    std::memcpy(dst, &n, sizeof(uint32_t));
}

// Shared prologue of every enumerator: out may be NULL only when capacity is 0.
template <typename T>
ol_result enumPrologue(const T* out, uint32_t capacity, uint32_t& stride) noexcept {
    stride = 0;
    if (capacity == 0) return R(OL_OK);
    if (!out) return R(OL_ERR_INVALID_ARG);
    return callerStride(out, stride) ? R(OL_OK) : R(OL_ERR_BAD_STRUCT_SIZE);
}

uint32_t siteFlags(HooksApiProvider* p, const SiteRecord& site, size_t& linkCount) {
    uint32_t flags = OL_SITE_VERIFIED;
    for (const auto& r : p->replaced()) {
        if (r.site == site.name && r.module == site.module) flags |= OL_SITE_LOADER_REPLACED;
    }
    if (p->isDnwUnlocked(site.module.c_str(), site.name.c_str())) flags |= OL_SITE_DO_NOT_WRITE;

    const auto links = chainOf(p, site.name);
    for (const auto& link : links) {
        if (link.exclusive) flags |= OL_SITE_EXCLUSIVE_HELD;
        if (link.placement == internal::HookPlacement::Replace) flags |= OL_SITE_REPLACE_HELD;
    }
    linkCount = links.size();
    return flags;
}

ol_hook_site_info makeSiteInfo(HooksApiProvider* p, const SiteRecord& site) {
    size_t linkCount = 0;
    const uint32_t flags = siteFlags(p, site, linkCount);
    ol_hook_site_info info{};
    info.structSize = sizeof(ol_hook_site_info);
    info.kind = static_cast<uint32_t>(site.kind);
    info.flags = flags;
    info.linkCount = static_cast<uint32_t>(linkCount);
    copyStr(info.name, sizeof(info.name), site.name);
    copyStr(info.section, sizeof(info.section), site.section);
    copyStr(info.module, sizeof(info.module), site.module);
    return info;
}

ol_module_info makeModuleInfo(const ModuleRecord& m) noexcept {
    ol_module_info info{};
    info.structSize = sizeof(ol_module_info);
    info.flags = m.flags;
    info.size = m.size;
    info.siteCount = m.siteCount;
    copyStr(info.name, sizeof(info.name), m.name);
    return info;
}

// ---- ol_hooks_api function implementations ---------------------------------

ol_result OL_CALL hooks_install(ol_plugin self, const ol_hook_desc* desc, ol_hook* outLink) OL_NOEXCEPT {
    auto* p = prov();
    if (!p || !desc || !outLink) return R(OL_ERR_INVALID_ARG);
    outLink->value = 0;
    // A null plugin token would alias kCoreOwner and grant core-link rights.
    if (self.value == internal::kCoreOwner) return R(OL_ERR_INVALID_ARG);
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

// Looks up a link the caller may act on. OL_ERR_STALE_HANDLE when no known
// site holds it, OL_ERR_DENIED when another plugin, the core or the host owns it.
ol_result ownedLink(HooksApiProvider* p, ol_plugin self, ol_hook link, internal::HookLinkInfo& out) {
    if (link.value == 0 || self.value == internal::kCoreOwner) return R(OL_ERR_INVALID_ARG);
    std::lock_guard lock(p->mutex());
    if (!findLinkUnlocked(p, link.value, out)) return R(OL_ERR_STALE_HANDLE);
    return out.owner == self.value ? R(OL_OK) : R(OL_ERR_DENIED);
}

ol_result OL_CALL hooks_remove(ol_plugin self, ol_hook link, uint32_t timeoutMs) OL_NOEXCEPT {
    auto* p = prov();
    if (!p) return R(OL_ERR_INTERNAL);
    try {
        internal::HookLinkInfo info;
        const ol_result r = ownedLink(p, self, link, info);
        if (OL_FAILED(r)) return r;
    } catch (...) {
        return R(OL_ERR_INTERNAL);
    }
    return mapHookStatus(p->hooks().remove(link.value, std::chrono::milliseconds(timeoutMs)));
}

ol_result OL_CALL hooks_getSite(ol_plugin /*self*/, const char* module, const char* site,
                                ol_hook_site_info* out) OL_NOEXCEPT {
    auto* p = prov();
    if (!p || !site || !out) return R(OL_ERR_INVALID_ARG);
    uint32_t stride = 0;
    if (!callerStride(out, stride)) return R(OL_ERR_BAD_STRUCT_SIZE);
    if (!moduleIsHosted(module)) return R(OL_ERR_NOT_FOUND);

    try {
        std::lock_guard lock(p->mutex());
        for (const auto& s : p->sites()) {
            if (s.name == site) {
                writeOut(out, stride, 0, makeSiteInfo(p, s));
                return R(OL_OK);
            }
        }
    } catch (...) {
        return R(OL_ERR_INTERNAL);
    }
    return R(OL_ERR_NOT_FOUND);
}

ol_result OL_CALL hooks_enumSites(ol_plugin /*self*/, const char* module, ol_hook_site_info* out,
                                   uint32_t capacity, uint32_t* outCount) OL_NOEXCEPT {
    auto* p = prov();
    if (!p || !outCount) return R(OL_ERR_INVALID_ARG);
    uint32_t stride = 0;
    if (const ol_result r = enumPrologue(out, capacity, stride); OL_FAILED(r)) return r;
    if (!moduleIsHosted(module)) { *outCount = 0; return R(OL_OK); }

    try {
        std::lock_guard lock(p->mutex());
        const auto& sites = p->sites();
        *outCount = static_cast<uint32_t>(sites.size());
        const uint32_t n = std::min(capacity, *outCount);
        for (uint32_t i = 0; i < n; ++i) writeOut(out, stride, i, makeSiteInfo(p, sites[i]));
    } catch (...) {
        return R(OL_ERR_INTERNAL);
    }
    return *outCount > capacity ? R(OL_ERR_BUFFER_TOO_SMALL) : R(OL_OK);
}

ol_result OL_CALL hooks_queryChain(ol_plugin /*self*/, const char* module, const char* site,
                                    ol_hook_link_info* out, uint32_t capacity,
                                    uint32_t* outCount) OL_NOEXCEPT {
    auto* p = prov();
    if (!p || !site || !outCount) return R(OL_ERR_INVALID_ARG);
    uint32_t stride = 0;
    if (const ol_result r = enumPrologue(out, capacity, stride); OL_FAILED(r)) return r;
    if (!moduleIsHosted(module)) { *outCount = 0; return R(OL_OK); }

    try {
        const auto links = chainOf(p, site);
        *outCount = static_cast<uint32_t>(links.size());
        const uint32_t n = std::min(capacity, *outCount);
        for (uint32_t i = 0; i < n; ++i) {
            const auto& l = links[i];
            ol_hook_link_info info{};
            info.structSize = sizeof(ol_hook_link_info);
            info.placement = static_cast<uint32_t>(l.placement);
            info.link.value = l.id;
            info.owner.value = l.owner;
            info.priority = l.priority;
            info.flags = l.exclusive ? OL_LINK_EXCLUSIVE : 0u;
            if (l.owner == internal::kCoreOwner) {
                info.flags |= OL_LINK_CORE_OWNED;
                copyStr(info.ownerId, sizeof(info.ownerId), "core");
            } else {
                const auto& name = l.ownerName;
                copyStr(info.ownerId, sizeof(info.ownerId),
                        std::string_view(name.data(), strnlen(name.data(), name.size())));
            }
            info.inFlight = static_cast<uint32_t>(l.inFlight);
            writeOut(out, stride, i, info);
        }
    } catch (...) {
        return R(OL_ERR_INTERNAL);
    }
    return *outCount > capacity ? R(OL_ERR_BUFFER_TOO_SMALL) : R(OL_OK);
}

ol_result OL_CALL hooks_getInFlight(ol_plugin self, ol_hook link, uint32_t* outCount) OL_NOEXCEPT {
    auto* p = prov();
    if (!p || !outCount) return R(OL_ERR_INVALID_ARG);
    *outCount = 0;
    try {
        internal::HookLinkInfo info;
        const ol_result r = ownedLink(p, self, link, info);
        if (OL_FAILED(r)) return r;
        *outCount = static_cast<uint32_t>(info.inFlight);
    } catch (...) {
        return R(OL_ERR_INTERNAL);
    }
    return R(OL_OK);
}

ol_result OL_CALL hooks_waitIdle(ol_plugin self, ol_hook link, uint32_t timeoutMs) OL_NOEXCEPT {
    auto* p = prov();
    if (!p) return R(OL_ERR_INTERNAL);
    if (link.value == 0 || self.value == internal::kCoreOwner) return R(OL_ERR_INVALID_ARG);

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    for (;;) {
        uint32_t count = 0;
        const ol_result r = hooks_getInFlight(self, link, &count);
        if (OL_FAILED(r)) return r;
        if (count == 0) return R(OL_OK);
        if (std::chrono::steady_clock::now() >= deadline) return R(OL_ERR_TIMEOUT);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

ol_result OL_CALL hooks_enumModules(ol_plugin /*self*/, ol_module_info* out, uint32_t capacity,
                                     uint32_t* outCount) OL_NOEXCEPT {
    auto* p = prov();
    if (!p || !outCount) return R(OL_ERR_INVALID_ARG);
    uint32_t stride = 0;
    if (const ol_result r = enumPrologue(out, capacity, stride); OL_FAILED(r)) return r;

    std::lock_guard lock(p->mutex());
    const auto& modules = p->modules();
    *outCount = static_cast<uint32_t>(modules.size());
    const uint32_t n = std::min(capacity, *outCount);
    for (uint32_t i = 0; i < n; ++i) writeOut(out, stride, i, makeModuleInfo(modules[i]));
    return *outCount > capacity ? R(OL_ERR_BUFFER_TOO_SMALL) : R(OL_OK);
}

ol_result OL_CALL hooks_getModule(ol_plugin /*self*/, const char* module,
                                   ol_module_info* out) OL_NOEXCEPT {
    auto* p = prov();
    if (!p || !out) return R(OL_ERR_INVALID_ARG);
    uint32_t stride = 0;
    if (!callerStride(out, stride)) return R(OL_ERR_BAD_STRUCT_SIZE);

    std::lock_guard lock(p->mutex());
    const bool hosted = moduleIsHosted(module);
    for (const auto& m : p->modules()) {
        if ((hosted && (m.flags & OL_MODULE_HOSTED_IMAGE)) ||
            (!hosted && m.name == module)) {
            writeOut(out, stride, 0, makeModuleInfo(m));
            return R(OL_OK);
        }
    }
    return R(OL_ERR_NOT_FOUND);
}

ol_result OL_CALL hooks_enumReplaced(ol_plugin /*self*/, ol_replaced_site* out, uint32_t capacity,
                                      uint32_t* outCount) OL_NOEXCEPT {
    auto* p = prov();
    if (!p || !outCount) return R(OL_ERR_INVALID_ARG);
    uint32_t stride = 0;
    if (const ol_result r = enumPrologue(out, capacity, stride); OL_FAILED(r)) return r;

    std::lock_guard lock(p->mutex());
    const auto& replaced = p->replaced();
    *outCount = static_cast<uint32_t>(replaced.size());
    const uint32_t n = std::min(capacity, *outCount);
    for (uint32_t i = 0; i < n; ++i) {
        ol_replaced_site info{};
        info.structSize = sizeof(ol_replaced_site);
        info.flags = replaced[i].flags;
        copyStr(info.site, sizeof(info.site), replaced[i].site);
        copyStr(info.module, sizeof(info.module), replaced[i].module);
        copyStr(info.owner, sizeof(info.owner), replaced[i].owner);
        copyStr(info.reason, sizeof(info.reason), replaced[i].reason);
        writeOut(out, stride, i, info);
    }
    return *outCount > capacity ? R(OL_ERR_BUFFER_TOO_SMALL) : R(OL_OK);
}

ol_result OL_CALL hooks_enumDoNotWrite(ol_plugin /*self*/, ol_dnw_entry* out, uint32_t capacity,
                                        uint32_t* outCount) OL_NOEXCEPT {
    auto* p = prov();
    if (!p || !outCount) return R(OL_ERR_INVALID_ARG);
    uint32_t stride = 0;
    if (const ol_result r = enumPrologue(out, capacity, stride); OL_FAILED(r)) return r;

    std::lock_guard lock(p->mutex());
    const auto& dnw = p->dnwEntries();
    *outCount = static_cast<uint32_t>(dnw.size());
    const uint32_t n = std::min(capacity, *outCount);
    for (uint32_t i = 0; i < n; ++i) {
        ol_dnw_entry info{};
        info.structSize = sizeof(ol_dnw_entry);
        info.reason = dnw[i].reason;
        copyStr(info.name, sizeof(info.name), dnw[i].name);
        copyStr(info.module, sizeof(info.module), dnw[i].module);
        copyStr(info.owner, sizeof(info.owner), dnw[i].owner);
        writeOut(out, stride, i, info);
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
    if (!inModule(p, address, length)) return R(OL_ERR_INVALID_ARG);
    return p->isDnwAddress(address, length) ? R(OL_ERR_DENIED) : R(OL_OK);
}

ol_result OL_CALL research_readMemory(ol_plugin /*self*/, uintptr_t address, void* buffer,
                                       size_t length) OL_NOEXCEPT {
    auto* p = prov();
    if (!p || !buffer) return R(OL_ERR_INVALID_ARG);
    if (length == 0) return R(OL_OK);
    if (!inModule(p, address, length)) return R(OL_ERR_INVALID_ARG);
    auto* backend = p->memBackend();
    if (!backend) return R(OL_ERR_UNSUPPORTED);
    return backend->readMemory(address, buffer, length);
}

ol_result OL_CALL research_writeMemory(ol_plugin self, uintptr_t address, const void* data,
                                        size_t length, ol_research_patch* outPatch) OL_NOEXCEPT {
    auto* p = prov();
    if (!p || !data || !outPatch) return R(OL_ERR_INVALID_ARG);
    outPatch->value = 0;
    if (self.value == internal::kCoreOwner) return R(OL_ERR_INVALID_ARG);
    if (length == 0) return R(OL_ERR_INVALID_ARG);
    if (!inModule(p, address, length)) return R(OL_ERR_INVALID_ARG);
    if (p->isDnwAddress(address, length)) return R(OL_ERR_DENIED);
    auto* backend = p->memBackend();
    if (!backend) return R(OL_ERR_UNSUPPORTED);
    return backend->writeMemory(self.value, address, data, length, &outPatch->value);
}

ol_result OL_CALL research_revertWrite(ol_plugin self, ol_research_patch patch) OL_NOEXCEPT {
    auto* p = prov();
    if (!p) return R(OL_ERR_INTERNAL);
    if (patch.value == 0 || self.value == internal::kCoreOwner) return R(OL_ERR_INVALID_ARG);
    auto* backend = p->memBackend();
    if (!backend) return R(OL_ERR_UNSUPPORTED);
    return backend->revertWrite(self.value, patch.value);
}

ol_result OL_CALL research_installRawHook(ol_plugin self, const ol_raw_hook_desc* desc,
                                           ol_hook* outLink) OL_NOEXCEPT {
    auto* p = prov();
    if (!p || !desc || !outLink) return R(OL_ERR_INVALID_ARG);
    outLink->value = 0;
    if (self.value == internal::kCoreOwner) return R(OL_ERR_INVALID_ARG);
    if (desc->structSize < OL_RAW_HOOK_DESC_V1_SIZE) return R(OL_ERR_BAD_STRUCT_SIZE);
    if (!desc->detour) return R(OL_ERR_INVALID_ARG);
    if (desc->placement > OL_HOOK_REPLACE) return R(OL_ERR_INVALID_ARG);
    if (desc->placement != OL_HOOK_REPLACE && !desc->nextSlot) return R(OL_ERR_INVALID_ARG);
    if (!moduleIsHosted(desc->module)) return R(OL_ERR_NOT_FOUND);

    const size_t size = p->moduleSize();
    if (desc->offset >= size) return R(OL_ERR_INVALID_ARG);
    const uintptr_t address = p->moduleBase() + static_cast<uintptr_t>(desc->offset);
    // The inline patch covers the whole span, clipped at the module end.
    const size_t remaining = size - static_cast<size_t>(desc->offset);
    const size_t span = std::min(kRawHookPatchSpan, remaining);
    if (p->isDnwAddress(address, span)) return R(OL_ERR_DENIED);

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
        if (site.length == 0 || length == 0) continue;
        // Overflow-safe overlap of [address, +length) and [site.address, +site.length).
        const bool overlaps = address <= site.address ? (site.address - address) < length
                                                      : (address - site.address) < site.length;
        if (overlaps) {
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
