#pragma once

#include <openloader_compat/abi4/binding_table.h>
#include <openloader_internal/compat_adapter.h>

#include <cstdint>
#include <mutex>

namespace openloader::internal::compat {

[[nodiscard]] constexpr uint32_t abiBit(uint32_t abi) noexcept {
    return abi < 32 ? (uint32_t{1} << abi) : 0u;
}

// The CompatAdapter every ABI 4/5 plugin goes through: binds contexts and
// answers service queries with routeServiceQuery. Subclasses fix the ABIs.
class RoutedAdapter : public CompatAdapter {
public:
    explicit RoutedAdapter(uint32_t supportedAbiMask) noexcept : abiMask_(supportedAbiMask) {}

    [[nodiscard]] bool supportsAbi(uint32_t abi) const noexcept override;
    bool bindPlugin(const PluginBinding& binding) noexcept override;
    void unbindPlugin(const void* pluginContext) noexcept override;
    [[nodiscard]] bool findBinding(const void* pluginContext, PluginBinding& out) const noexcept override;
    void resetSession() noexcept override;

    // The MVP provider tables and the log line sink. Set in the link phase,
    // cleared in unlink, which runs after every plugin is unloaded.
    void setServiceTableSource(ServiceTableSource* source) noexcept;
    void setUnsupportedLog(UnsupportedLogFn fn, void* user) noexcept;

    // The query entry's body. *service is set on every path. A context that is
    // not bound (never bound, or already unbound) gets OwnerInactive.
    [[nodiscard]] QueryResult query(const void* pluginContext, uint32_t serviceId, uint32_t version,
                                    const void** service) noexcept override;

    [[nodiscard]] size_t boundCount() const noexcept { return bindings_.size(); }

private:
    struct Wiring {
        ServiceTableSource* source = nullptr;
        UnsupportedLogFn logFn = nullptr;
        void* logUser = nullptr;
    };

    [[nodiscard]] Wiring wiring() const noexcept;

    const uint32_t abiMask_;
    BindingTable bindings_;
    UnsupportedLogOnce once_;
    mutable std::mutex wiringMutex_;
    Wiring wiring_;
};

} // namespace openloader::internal::compat
