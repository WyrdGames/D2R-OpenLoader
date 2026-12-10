/* SPDX-License-Identifier: LGPL-3.0-or-later */
// The offline title menu: a layout patch on the host's title layout, a Direct TCP/IP dialog panel and their actions.
#pragma once

#include <openloader/api.h>
#include <openloader/client/ui_ext.h>
#include <openloader/net.h>
#include <openloader/presentation.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::menu {

enum class MenuAction : uint32_t { OfflinePlay = 1, DirectJoin = 2, Settings = 3, Exit = 4 };

// The plugin's own config table in OpenLoader.toml; every key is optional.
struct MenuConfig {
    bool enabled = true;
    std::string titleLayout = "MainMenu";
    std::string titleAnchor = "Root";
    std::string offlinePanel = "CharacterSelect";
    std::string dialogLayout = "openloader-menu/direct_join.json";
    std::string exitCommand;
    std::string lastEndpoint;
    bool rememberEndpoint = true;
    uint32_t wireProfile = OL_WIRE_PROFILE_VANILLA;
};

inline constexpr const char* kPluginId = "openloader-menu";
inline constexpr const char* kMenuContainer = "OpenLoaderMenu";
inline constexpr const char* kDialogPanel = "openloader-menu.direct_join";
inline constexpr const char* kButtonOfflinePlay = "OfflinePlay";
inline constexpr const char* kButtonDirectJoin = "DirectJoin";
inline constexpr const char* kButtonSettings = "Settings";
inline constexpr const char* kButtonExit = "Exit";
inline constexpr const char* kDialogAddress = "Address";
inline constexpr const char* kDialogJoin = "Join";
inline constexpr const char* kDialogCancel = "Cancel";
inline constexpr const char* kDialogStatus = "Status";
inline constexpr const char* kEventOfflinePlay = "openloader-menu.offline_play";
inline constexpr const char* kEventExit = "openloader-menu.exit";

class MenuController {
public:
    MenuController(ol_plugin self, const ol_core_api* core) noexcept;
    ~MenuController();
    MenuController(const MenuController&) = delete;
    MenuController& operator=(const MenuController&) = delete;

    // Queries the services and registers strings, the settings page and the event subscriptions.
    // Missing UI services leave the menu off with one log line and OL_OK; a failed subscription refuses the load.
    ol_result Load(uint32_t phase);
    void Unload() noexcept;

    [[nodiscard]] bool Enabled() const noexcept { return ui_ != nullptr && uiExt_ != nullptr; }
    [[nodiscard]] bool DirectJoinAvailable() const noexcept { return net_ != nullptr; }
    [[nodiscard]] bool Installed() const noexcept { return installed_; }
    [[nodiscard]] const MenuConfig& Config() const noexcept { return config_; }

    // Installs the menu on entering the title state (frontend, not in game or loading) and removes it on leaving.
    void EvaluateTitle(uint64_t uiModes);
    ol_result Activate(MenuAction action);
    // Reads the dialog's address field, validates it and asks the host's net backend to join.
    ol_result SubmitDirectJoin();
    ol_result CancelDirectJoin();

private:
    static void OL_CALL OnEvent(const ol_event* event, void* userData) noexcept;
    static void OL_CALL OnLateLoadTask(void* context) noexcept;
    static void OL_CALL OnTitleWidget(const ol_uix_widget_event* event, void* userData) noexcept;
    static void OL_CALL OnDialogWidget(const ol_uix_widget_event* event, void* userData) noexcept;

    void HandleEvent(const ol_event& event);
    void HandleTitleClick(std::string_view name);
    void HandleDialogClick(std::string_view name);
    void HandleJoinState(uint32_t state);
    void RefreshFromUiModes();
    void ReloadConfig();

    bool Install();
    void Uninstall() noexcept;
    bool CreateDialog();
    void HideDialog();
    void SetStatus(const char* key);

    void RegisterStrings();
    void RegisterSettingsPage();
    bool Subscribe(uint32_t eventId);
    [[nodiscard]] bool OnUiThread() const noexcept;
    [[nodiscard]] std::string Text(const char* key) const;
    bool ReadConfigString(const char* key, std::string& out) const;
    bool ReadConfigBool(const char* key, bool& out) const;
    void Log(int32_t level, const std::string& line) const;

    ol_plugin self_;
    const ol_core_api* core_;
    const ol_ui_api* ui_ = nullptr;
    const ol_ui_ext_api* uiExt_ = nullptr;
    const ol_net_api* net_ = nullptr;
    const ol_localization_api* loc_ = nullptr;

    MenuConfig config_;
    std::vector<ol_subscription> subscriptions_;
    ol_string_batch strings_ {};
    ol_settings_page settingsPage_ {};
    uint32_t offlineEvent_ = 0;
    uint32_t exitEvent_ = 0;

    bool installed_ = false;
    bool installFailureLogged_ = false;
    bool dialogFailureLogged_ = false;
    ol_layout_patch patch_ {};
    ol_widget_listener titleListener_ {};
    ol_widget_listener dialogListener_ {};
    ol_panel dialog_ {};
    ol_widget address_ {};
    ol_widget status_ {};
};

} // namespace openloader::menu
