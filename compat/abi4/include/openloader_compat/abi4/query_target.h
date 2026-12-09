#pragma once

#include <openloader_compat/abi4/routed_adapter.h>

namespace openloader::internal::compat {

// Makes `adapter` the target of queryServiceEntry (query_entry.h); nullptr
// clears it. Clear only after every plugin is unloaded. One target per process.
void setQueryEntryTarget(RoutedAdapter* adapter) noexcept;

} // namespace openloader::internal::compat
