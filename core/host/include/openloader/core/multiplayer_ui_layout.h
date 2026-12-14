#pragma once

#include <string>

namespace openloader::core {

inline constexpr const char* kMultiplayerPanelName                  = "OpenLoaderMultiplayerPanel";
inline constexpr const char* kMultiplayerPanelVirtualPath           = "data/global/ui/layouts/openloadermultiplayerpanelhd.json";
inline constexpr const char* kMultiplayerPanelControllerVirtualPath = "data/global/ui/layouts/controller/openloadermultiplayerpanelhd.json";

[[nodiscard]] std::string BuildOpenLoaderMultiplayerPanelJson(bool controllerMode = false);

}
