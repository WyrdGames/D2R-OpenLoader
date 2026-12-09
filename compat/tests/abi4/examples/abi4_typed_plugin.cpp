// ABI 4 example: the typed QueryService of the SDK for the seven MVP services,
// then a wrong version and a null output pointer.
#include "example_plugin_common.h"

namespace {

constexpr D2RL::PluginInfo Info{
    .infoSize = D2RL::PluginInfoSize,
    .abiVersion = 4,
    .id = "compat.abi4.typed",
    .name = "ABI 4 typed",
    .version = "1.0.0",
    .author = "OpenLoader tests",
    .description = "Typed queries of the MVP services",
    .flags = D2RL::PluginFlags::Shared,
};

template <class Service, class Check>
void typed(const D2RL::PluginContext* context, uint32_t bit, Check hasFields) {
    namespace t = ol_compat_test;
    t::g_report.typedTried |= uint32_t{1} << bit;
    const Service* service = nullptr;
    if (context->QueryService(&service) == D2RL::ServiceQueryResult::Success && hasFields(service)) {
        t::g_report.typedOk |= uint32_t{1} << bit;
    }
}

} // namespace

D2RL_PLUGIN_EXPORT const D2RL::PluginInfo* __cdecl D2RLoaderGetPluginInfo() noexcept {
    return &Info;
}

D2RL_PLUGIN_EXPORT bool __cdecl D2RLoaderLoadPlugin(const D2RL::PluginContext* context) noexcept {
    namespace t = ol_compat_test;
    t::onLoad(context);
    typed<D2RL::LifecycleService>(context, 0, [](auto* s) { return D2RL::HasLifecycleServiceField(s, D2RL::LifecycleServiceRequiredSize); });
    typed<D2RL::ResourceService>(context, 1, [](auto* s) { return D2RL::HasResourceServiceField(s, D2RL::ResourceServiceRequiredSize); });
    typed<D2RL::SharedEventService>(context, 2, [](auto* s) { return D2RL::HasSharedEventServiceField(s, D2RL::SharedEventServiceRequiredSize); });
    typed<D2RL::DiagnosticsService>(context, 3, [](auto* s) { return D2RL::HasDiagnosticsServiceField(s, D2RL::DiagnosticsServiceRequiredSize); });
    typed<D2RL::ThreadService>(context, 4, [](auto* s) { return D2RL::HasThreadServiceField(s, D2RL::ThreadServiceRequiredSize); });
    typed<D2RL::MutationService>(context, 5, [](auto* s) { return D2RL::HasMutationServiceField(s, D2RL::MutationServiceRequiredSize); });
    typed<D2RL::PluginCommunicationService>(context, 6, [](auto* s) {
        return D2RL::HasPluginCommunicationServiceField(s, D2RL::PluginCommunicationServiceRequiredSize);
    });

    const void* table = nullptr;
    t::g_report.wrongVersionResult = static_cast<uint32_t>(
        t::rawQuery(context, static_cast<uint32_t>(D2RL::ServiceId::Thread), 99, &table));
    t::g_report.nullServiceResult = static_cast<uint32_t>(
        t::rawQuery(context, static_cast<uint32_t>(D2RL::ServiceId::Thread), 1, nullptr));
    return true;
}
