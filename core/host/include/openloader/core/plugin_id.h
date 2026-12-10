#pragma once

#include <cstddef>
#include <string_view>

namespace openloader::core {

inline constexpr size_t MaxPluginIdLength = 127;

// Plugin ids are 1 to 127 characters of [0-9a-z] separated by single '.', '_'
// or '-'. A separator cannot start or end the id or follow another separator.
// Shared by ValidatePluginInfo and ValidatePluginLoadOrder.
[[nodiscard]] bool IsValidPluginId(std::string_view id) noexcept;

// The Open API manifest id rule: 1 to OL_PLUGIN_ID_MAX (63) bytes of [A-Za-z0-9_.-].
[[nodiscard]] bool IsValidOpenPluginId(std::string_view id) noexcept;

// "d2rloader" and ids starting with "d2rloader." belong to the loader.
[[nodiscard]] bool IsReservedPluginId(std::string_view id) noexcept;

}
