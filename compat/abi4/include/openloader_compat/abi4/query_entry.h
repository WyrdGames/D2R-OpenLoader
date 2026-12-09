#pragma once

// The SDK's QueryService entry (D2RL::PluginApi::queryService). The plugin
// host stores &queryServiceEntry in the PluginApi it hands every ABI 4/5
// plugin; the entry resolves the calling context to its binding and routes the
// query through the active adapter (routeServiceQuery).
//
// The ABI 5 context is the ABI 4 context with the same layout, so one entry
// serves both.

#include <D2RLPlugin/context.h>
#include <D2RLPlugin/services.h>

#include <openloader_compat/abi4/query_target.h>

namespace openloader::internal::compat {

// With no target: *service = nullptr and Unavailable.
D2RL::ServiceQueryResult __cdecl queryServiceEntry(const D2RL::PluginContext* context, D2RL::ServiceId serviceId,
                                                   uint32_t serviceVersion, const void** service) noexcept;

} // namespace openloader::internal::compat
