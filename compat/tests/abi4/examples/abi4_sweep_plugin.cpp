// ABI 4 example: asks for every ServiceId 1..21 plus ids no ABI 4 plugin
// defines (0, 22..24, 25, 99), then repeats the unsupported ones.
#include "example_plugin_common.h"

namespace {

constexpr D2RL::PluginInfo Info{
    .infoSize = D2RL::PluginInfoSize,
    .abiVersion = 4,
    .id = "compat.abi4.sweep",
    .name = "ABI 4 sweep",
    .version = "1.0.0",
    .author = "OpenLoader tests",
    .description = "Queries every ServiceId",
    .flags = D2RL::PluginFlags::Shared,
};

} // namespace

D2RL_PLUGIN_EXPORT const D2RL::PluginInfo* __cdecl D2RLoaderGetPluginInfo() noexcept {
    return &Info;
}

D2RL_PLUGIN_EXPORT bool __cdecl D2RLoaderLoadPlugin(const D2RL::PluginContext* context) noexcept {
    namespace t = ol_compat_test;
    t::onLoad(context);
    constexpr uint32_t first[] = {0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14,
                                  15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 99};
    constexpr uint32_t unsupported[] = {3, 4, 5, 6, 7, 8, 11, 12, 14, 15, 16, 17, 18, 20};
    t::sweep(context, first, std::size(first), 1, 1);
    t::sweep(context, unsupported, std::size(unsupported), 1, 2);
    return true;
}
