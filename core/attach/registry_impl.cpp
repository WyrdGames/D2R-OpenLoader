#include "registry_impl.hpp"

namespace openloader::attach {

using internal::Availability;
using internal::Capability;
using internal::ComponentId;

bool SessionRegistry::publish(ComponentId id, uint32_t version, void* iface) noexcept {
    if (iface == nullptr) {
        return false;
    }
    try {
        std::lock_guard<std::mutex> lock(mutex_);
        return components_.try_emplace(static_cast<uint32_t>(id), Published{version, iface}).second;
    } catch (...) {
        return false;
    }
}

void* SessionRegistry::find(ComponentId id, uint32_t minVersion) const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = components_.find(static_cast<uint32_t>(id));
    return found != components_.end() && found->second.version >= minVersion ? found->second.iface : nullptr;
}

void SessionRegistry::withdraw(ComponentId id) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    components_.erase(static_cast<uint32_t>(id));
}

void SessionRegistry::setCapability(Capability capability, Availability availability, const char* detail) noexcept {
    try {
        std::lock_guard<std::mutex> lock(mutex_);
        capabilities_[static_cast<uint16_t>(capability)] = CapabilityState{availability, detail != nullptr ? detail : ""};
    } catch (...) {
    }
}

Availability SessionRegistry::capability(Capability capability) const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = capabilities_.find(static_cast<uint16_t>(capability));
    return found != capabilities_.end() ? found->second.availability : Availability::NotSupplied;
}

const char* SessionRegistry::capabilityDetail(Capability capability) const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = capabilities_.find(static_cast<uint16_t>(capability));
    return found != capabilities_.end() ? found->second.detail : "";
}

} // namespace openloader::attach
