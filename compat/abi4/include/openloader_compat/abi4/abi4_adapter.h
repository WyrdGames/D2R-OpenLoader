#pragma once

#include <openloader_compat/abi4/plugin_probe.h>
#include <openloader_compat/abi4/routed_adapter.h>

namespace openloader::internal::compat::abi4 {

inline constexpr AbiRange kAbiRange{4, 4};

// CompatAdapter for ABI 4 plugins only.
class Abi4Adapter final : public RoutedAdapter {
public:
    Abi4Adapter() noexcept : RoutedAdapter(abiBit(4)) {}
};

// probePlugin for ABI 4.
[[nodiscard]] PluginProbe probePlugin(const wchar_t* path) noexcept;

} // namespace openloader::internal::compat::abi4
