#pragma once

// Shared body of the example plugins. Include after the SDK headers of the
// ABI the plugin is built for; each plugin file supplies its PluginInfo.

#include <D2RLPlugin/api.h>

#include "example_report.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>

namespace ol_compat_test {

inline ExampleReport g_report{sizeof(ExampleReport)};
inline const D2RL::PluginContext* g_context = nullptr;

inline D2RL::ServiceQueryResult rawQuery(const D2RL::PluginContext* context, uint32_t serviceId, uint32_t version,
                                         const void** service) noexcept {
    const D2RL::QueryServiceFn query = D2RL::ApiQueryService(context->GetApi());
    if (query == nullptr) return D2RL::ServiceQueryResult::Unavailable;
    return query(context, static_cast<D2RL::ServiceId>(serviceId), version, service);
}

// Asks the entry directly, with *service preset to junk so a missing write shows.
inline void sweep(const D2RL::PluginContext* context, const uint32_t* ids, size_t count, uint32_t version, uint32_t pass) {
    for (size_t i = 0; i < count && g_report.queryCount < kMaxQueries; ++i) {
        const void* table = reinterpret_cast<const void*>(uintptr_t{1});
        const D2RL::ServiceQueryResult result = rawQuery(context, ids[i], version, &table);
        QueryRecord& record = g_report.queries[g_report.queryCount++];
        record = {ids[i], version, pass, static_cast<uint32_t>(result), table, 0, 0};
        if (table != nullptr && result == D2RL::ServiceQueryResult::Success) {
            uint32_t head[2]{};
            std::memcpy(head, table, sizeof(head));
            record.serviceSize = head[0];
            record.serviceVersion = head[1];
        }
    }
}

inline void onLoad(const D2RL::PluginContext* context) {
    g_context = context;
    ++g_report.loadCalls;
}

// Still bound while unloading: a query from here must route like any other.
inline void onUnload() {
    ++g_report.unloadCalls;
    const void* table = nullptr;
    g_report.unloadQueryResult = g_context != nullptr
        ? static_cast<uint32_t>(rawQuery(g_context, static_cast<uint32_t>(D2RL::ServiceId::Mutation), 1, &table))
        : kUnsetResult;
    g_context = nullptr;
}

} // namespace ol_compat_test

extern "C" __declspec(dllexport) const ol_compat_test::ExampleReport* __cdecl OlCompatExampleReport() noexcept {
    return &ol_compat_test::g_report;
}

D2RL_PLUGIN_EXPORT void __cdecl D2RLoaderUnloadPlugin() noexcept {
    ol_compat_test::onUnload();
}
