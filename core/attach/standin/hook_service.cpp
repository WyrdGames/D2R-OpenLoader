#include "runtime_standin.hpp"

#include <hook_engine.h>

#include <algorithm>

namespace openloader::attach::standin {

using namespace internal;
namespace engine = openloader::patching::hooks;

HookStatus HookServiceStandin::install(const HookRequest& request, HookLinkId& outId) noexcept {
    outId = 0;
    try {
        if (request.detour == nullptr || request.next == nullptr || request.site.empty()) {
            return HookStatus::InvalidArgument;
        }
        if (registry_.capability(Capability::Hooks) != Availability::Available) {
            return HookStatus::ManifestRefused;
        }
        if (request.placement == HookPlacement::After || request.priority != 0) {
            return HookStatus::UnsupportedSite;
        }
        SiteInfo site;
        if (!manifest_.findSite(request.site, site)) {
            return HookStatus::UnknownSite;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<LinkRule> rules;
        for (const Link& link : links_) {
            if (link.site == request.site) {
                rules.push_back({link.placement, false});
            }
        }
        if (const HookStatus admitted = admitLink(rules, {request.placement, request.exclusive}); admitted != HookStatus::Ok) {
            return admitted;
        }
        auto* target = reinterpret_cast<void*>(site.address);
        uint64_t engineLink = 0;
        if (engine::CreateChained(target, request.detour, request.next, &engineLink) != engine::Status::Ok) {
            return HookStatus::UnsupportedSite;
        }
        Link link;
        link.id = nextId_++;
        link.engineLink = engineLink;
        link.target = target;
        link.site = std::string(request.site);
        link.owner = request.owner;
        link.ownerName = std::string(request.ownerName);
        link.placement = request.placement;
        links_.push_back(std::move(link));
        outId = links_.back().id;
        return HookStatus::Ok;
    } catch (...) {
        return HookStatus::OutOfMemory;
    }
}

HookStatus HookServiceStandin::remove(HookLinkId id, std::chrono::milliseconds) noexcept {
    try {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = std::find_if(links_.begin(), links_.end(), [id](const Link& link) { return link.id == id; });
        if (found == links_.end()) {
            return HookStatus::NotFound;
        }
        if (engine::Remove(found->target, found->engineLink) != engine::Status::Ok) {
            return HookStatus::Busy;
        }
        links_.erase(found);
        return HookStatus::Ok;
    } catch (...) {
        return HookStatus::OutOfMemory;
    }
}

HookStatus HookServiceStandin::removeOwner(OwnerToken owner, std::chrono::milliseconds budget) noexcept {
    std::vector<HookLinkId> ids;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto it = links_.rbegin(); it != links_.rend(); ++it) {
            if (it->owner == owner) {
                ids.push_back(it->id);
            }
        }
    }
    HookStatus result = HookStatus::Ok;
    for (const HookLinkId id : ids) {
        if (const HookStatus status = remove(id, budget); status != HookStatus::Ok) {
            result = status;
        }
    }
    return result;
}

void HookServiceStandin::removeAll() noexcept {
    std::vector<HookLinkId> ids;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto it = links_.rbegin(); it != links_.rend(); ++it) {
            ids.push_back(it->id);
        }
    }
    for (const HookLinkId id : ids) {
        (void)remove(id, std::chrono::milliseconds(0));
    }
}

size_t HookServiceStandin::queryChain(std::string_view site, HookLinkInfo* out, size_t capacity) const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    size_t count = 0;
    for (auto it = links_.rbegin(); it != links_.rend(); ++it) {
        if (it->site != site) {
            continue;
        }
        if (out != nullptr && count < capacity) {
            HookLinkInfo& info = out[count];
            info = HookLinkInfo{};
            info.id = it->id;
            info.owner = it->owner;
            const size_t n = std::min(it->ownerName.size(), info.ownerName.size() - 1);
            std::copy_n(it->ownerName.begin(), n, info.ownerName.begin());
            info.placement = it->placement;
        }
        ++count;
    }
    return count;
}

} // namespace openloader::attach::standin
