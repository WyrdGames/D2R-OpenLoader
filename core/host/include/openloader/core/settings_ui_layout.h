#pragma once

#include <cstddef>
#include <string>

namespace openloader::core {

inline constexpr const char* kSettingsPanelName                  = "OpenLoaderSettingsPanel";
inline constexpr const char* kSettingsPanelVirtualPath           = "data/global/ui/layouts/openloadersettingspanelhd.json";
inline constexpr const char* kSettingsPanelControllerVirtualPath =
	"data/global/ui/layouts/controller/openloadersettingspanelhd.json";
inline constexpr size_t      kMaxExtensionPluginSlots            = 8;
inline constexpr size_t      kMaxExtensionPatchSlots             = 8;
inline constexpr size_t      kMaxExtensionPluginSettingSlots     = 12; // settings_ui::kMaxPluginSettingSlots

[[nodiscard]] std::string BuildOpenLoaderSettingsPanelJson(bool controllerMode = false);

}
