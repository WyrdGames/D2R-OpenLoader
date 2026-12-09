// ABI 4 example: only asks for services the MVP does not provide, so every
// answer must be the unsupported one.
#include "example_plugin_common.h"

namespace {

constexpr D2RL::PluginInfo Info{
    .infoSize = D2RL::PluginInfoSize,
    .abiVersion = 4,
    .id = "compat.abi4.denied",
    .name = "ABI 4 denied",
    .version = "1.0.0",
    .author = "OpenLoader tests",
    .description = "Asks for unsupported services",
    .flags = D2RL::PluginFlags::Client,
};

} // namespace

D2RL_PLUGIN_EXPORT const D2RL::PluginInfo* __cdecl D2RLoaderGetPluginInfo() noexcept {
    return &Info;
}

D2RL_PLUGIN_EXPORT bool __cdecl D2RLoaderLoadPlugin(const D2RL::PluginContext* context) noexcept {
    namespace t = ol_compat_test;
    t::onLoad(context);
    constexpr uint32_t ids[] = {3, 4, 5, 6, 7, 8, 11, 12, 14, 15, 16, 17, 18, 20};
    t::sweep(context, ids, std::size(ids), 1, 1);
    t::sweep(context, ids, std::size(ids), 1, 2);
    return true;
}
