#pragma once

#include <openloader_compat/abi4/plugin_probe.h>
#include <openloader_compat/abi4/routed_adapter.h>

namespace openloader::internal::compat::abi5 {

// ABI 5 hosts also run ABI 4 plugins.
inline constexpr AbiRange kAbiRange{4, 5};

// The CompatAdapter the core publishes: binds ABI 4 and ABI 5 plugins. ABI 5
// adds ServiceIds 22..24, which answer unsupported (compat_adapter.h).
class Abi5Adapter final : public RoutedAdapter {
public:
    Abi5Adapter() noexcept : RoutedAdapter(abiBit(4) | abiBit(5)) {}
};

// Manifest check and entry points of an ABI 4 or ABI 5 plugin.
[[nodiscard]] PluginProbe probePlugin(const wchar_t* path) noexcept;

} // namespace openloader::internal::compat::abi5
