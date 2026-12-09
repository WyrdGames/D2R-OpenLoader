#include <openloader_compat/abi4/abi4_adapter.h>

namespace openloader::internal::compat::abi4 {

PluginProbe probePlugin(const wchar_t* path) noexcept {
    return compat::probePlugin(path, kAbiRange);
}

} // namespace openloader::internal::compat::abi4
