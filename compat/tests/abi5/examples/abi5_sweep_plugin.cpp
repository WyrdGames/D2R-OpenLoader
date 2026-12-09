// ABI 5 example: every ServiceId 1..24 plus ids nobody defines, then the typed
// ABI 5 services (chat command, combat, stat), which this core does not offer.
#include "example_plugin_common.h"

namespace {

constexpr D2RL::PluginInfo Info{
    .infoSize = D2RL::PluginInfoSize,
    .abiVersion = 5,
    .id = "compat.abi5.sweep",
    .name = "ABI 5 sweep",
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
    constexpr uint32_t first[] = {0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15, 16,
                                  17, 18, 19, 20, 21, 22, 23, 24, 25, 99};
    constexpr uint32_t abi5Only[] = {22, 23, 24};
    t::sweep(context, first, std::size(first), 1, 1);
    t::sweep(context, abi5Only, std::size(abi5Only), 1, 2);

    const D2RL::ChatCommandService* chat = nullptr;
    const D2RL::CombatService* combat = nullptr;
    const D2RL::StatService* stat = nullptr;
    t::g_report.typedTried = 0x7;
    t::g_report.typedOk = (context->QueryService(&chat) == D2RL::ServiceQueryResult::Success ? 1u : 0u) |
                          (context->QueryService(&combat) == D2RL::ServiceQueryResult::Success ? 2u : 0u) |
                          (context->QueryService(&stat) == D2RL::ServiceQueryResult::Success ? 4u : 0u);
    return true;
}
