#include <openloader_compat/abi5/abi5_adapter.h>

namespace openloader::internal::compat::abi5 {

PluginProbe probePlugin(const wchar_t* path) noexcept {
    return compat::probePlugin(path, kAbiRange);
}

} // namespace openloader::internal::compat::abi5
