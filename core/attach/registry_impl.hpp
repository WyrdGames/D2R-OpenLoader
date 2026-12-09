#pragma once

#include <openloader_internal/registry.h>

#include <map>
#include <mutex>

namespace openloader::attach {

// The per-session component registry (registry.h). Thread-safe.
class SessionRegistry final : public internal::Registry {
public:
    bool publish(internal::ComponentId id, uint32_t version, void* iface) noexcept override;
    [[nodiscard]] void* find(internal::ComponentId id, uint32_t minVersion) const noexcept override;
    void withdraw(internal::ComponentId id) noexcept override;
    void setCapability(internal::Capability capability, internal::Availability availability, const char* detail) noexcept override;
    [[nodiscard]] internal::Availability capability(internal::Capability capability) const noexcept override;
    [[nodiscard]] const char* capabilityDetail(internal::Capability capability) const noexcept override;

private:
    struct Published {
        uint32_t version = 0;
        void* iface = nullptr;
    };
    struct CapabilityState {
        internal::Availability availability = internal::Availability::NotSupplied;
        const char* detail = "";
    };

    mutable std::mutex mutex_;
    std::map<uint32_t, Published> components_;
    std::map<uint16_t, CapabilityState> capabilities_;
};

} // namespace openloader::attach
