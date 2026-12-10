/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "menu_controller.hpp"

#include "endpoint.hpp"
#include "menu_strings.hpp"

#include <cstdio>
#include <cstring>

namespace openloader::menu {
namespace {

constexpr uint64_t kTitleBlockers = OL_UI_MODE_IN_GAME | OL_UI_MODE_LOADING;
constexpr int32_t kMenuWidth = 320;
constexpr int32_t kButtonHeight = 48;
constexpr int32_t kButtonGap = 8;
constexpr size_t kTextMax = 1024;

std::string JsonString(std::string_view text) {
    std::string out = "\"";
    for (char c : text) {
        auto u = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (u < 0x20u) {
            char buf[8];
            std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(u));
            out += buf;
        } else {
            out += c;
        }
    }
    out += '"';
    return out;
}

std::string LastSegment(const char* path, size_t capacity) {
    std::string_view p(path, strnlen(path, capacity));
    size_t slash = p.rfind('/');
    return std::string(slash == std::string_view::npos ? p : p.substr(slash + 1));
}

std::string Code(ol_result r) { return std::to_string(static_cast<int>(r)); }

} // namespace

MenuController::MenuController(ol_plugin self, const ol_core_api* core) noexcept : self_(self), core_(core) {}

MenuController::~MenuController() = default;

ol_result MenuController::Load(uint32_t phase) {
    const void* table = nullptr;
    ol_result r = core_->queryService(self_, OL_SERVICE_UI, OL_UI_VERSION, &table);
    const auto* ui = static_cast<const ol_ui_api*>(table);
    if (OL_SUCCEEDED(r) && (ui == nullptr || ui->structSize < OL_UI_API_V1_SIZE)) r = OL_ERR_UNSUPPORTED_VERSION;
    if (OL_FAILED(r)) {
        Log(OL_LOG_INFO, "the title menu is off: the UI service is unavailable (" + Code(r) + ")");
        return OL_OK;
    }
    table = nullptr;
    r = core_->queryService(self_, OL_SERVICE_UI_EXT, OL_UI_EXT_VERSION, &table);
    const auto* uiExt = static_cast<const ol_ui_ext_api*>(table);
    if (OL_SUCCEEDED(r) && (uiExt == nullptr || uiExt->structSize < OL_UI_EXT_API_V1_SIZE)) r = OL_ERR_UNSUPPORTED_VERSION;
    if (OL_FAILED(r)) {
        Log(OL_LOG_INFO, "the title menu is off: the UI-ext service is unavailable (" + Code(r) + ")");
        return OL_OK;
    }
    ui_ = ui;
    uiExt_ = uiExt;

    uint64_t caps = 0;
    table = nullptr;
    if (OL_SUCCEEDED(core_->getCapabilities(self_, &caps)) && (caps & OL_CAP_DIRECT_JOIN) != 0 &&
        OL_SUCCEEDED(core_->queryService(self_, OL_SERVICE_NET, OL_NET_VERSION, &table)) && table != nullptr &&
        static_cast<const ol_net_api*>(table)->structSize >= OL_NET_API_V1_SIZE) {
        net_ = static_cast<const ol_net_api*>(table);
    } else {
        Log(OL_LOG_INFO, "Direct TCP/IP is off: this session has no Direct Join");
    }
    table = nullptr;
    if (OL_SUCCEEDED(core_->queryService(self_, OL_SERVICE_LOCALIZATION, OL_LOCALIZATION_VERSION, &table)) &&
        table != nullptr && static_cast<const ol_localization_api*>(table)->structSize >= OL_LOCALIZATION_API_V1_SIZE) {
        loc_ = static_cast<const ol_localization_api*>(table);
    }

    ReloadConfig();
    RegisterStrings();
    RegisterSettingsPage();
    core_->registerEvent(self_, kEventOfflinePlay, &offlineEvent_);
    core_->registerEvent(self_, kEventExit, &exitEvent_);

    bool subscribed = Subscribe(OL_EVENT_READY) && Subscribe(OL_EVENT_UI_MODE) && Subscribe(OL_EVENT_SETTINGS_APPLIED) &&
                      (net_ == nullptr || Subscribe(OL_EVENT_JOIN_STATE));
    if (!subscribed) {
        Log(OL_LOG_WARN, "load refused: event subscription failed");
        return OL_ERR_INTERNAL;
    }
    if (phase == OL_PHASE_RUNNING) {
        ol_result posted = core_->postTask(self_, OL_THREAD_UI, &MenuController::OnLateLoadTask, this);
        if (OL_FAILED(posted)) Log(OL_LOG_WARN, "late load: the title check waits for the next UI mode change (" + Code(posted) + ")");
    }
    return OL_OK;
}

void MenuController::Unload() noexcept {
    // Off the UI thread the UI-thread removals would fail; the core removes what the plugin still owns after unload.
    if (OnUiThread()) {
        Uninstall();
        if (uiExt_ != nullptr && !OL_HANDLE_IS_NULL(settingsPage_)) uiExt_->removeSettingsPage(self_, settingsPage_);
    }
    installed_ = false;
    patch_ = {};
    titleListener_ = {};
    dialogListener_ = {};
    dialog_ = {};
    address_ = {};
    status_ = {};
    settingsPage_ = {};
    for (auto it = subscriptions_.rbegin(); it != subscriptions_.rend(); ++it) core_->unsubscribe(self_, *it);
    subscriptions_.clear();
    if (loc_ != nullptr && !OL_HANDLE_IS_NULL(strings_)) loc_->unregisterStrings(self_, strings_);
    strings_ = {};
    ui_ = nullptr;
    uiExt_ = nullptr;
    net_ = nullptr;
    loc_ = nullptr;
}

// ---- title state ---------------------------------------------------------------

void MenuController::EvaluateTitle(uint64_t uiModes) {
    if (!Enabled()) return;
    uint32_t phase = 0;
    bool running = OL_SUCCEEDED(core_->getPhase(self_, &phase)) && phase == OL_PHASE_RUNNING;
    bool title = running && config_.enabled && (uiModes & OL_UI_MODE_FRONTEND) != 0 && (uiModes & kTitleBlockers) == 0;
    if (title && !installed_) Install();
    else if (!title && installed_) Uninstall();
}

void MenuController::RefreshFromUiModes() {
    if (!Enabled()) return;
    uint64_t modes = 0;
    if (OL_SUCCEEDED(ui_->getUiModes(self_, &modes))) EvaluateTitle(modes);
}

bool MenuController::Install() {
    bool withDialog = net_ != nullptr && CreateDialog();

    const std::string container = config_.titleAnchor + "/" + kMenuContainer;
    struct Button {
        const char* name;
        const char* key;
    };
    std::vector<Button> buttons = {{kButtonOfflinePlay, kStrOfflinePlay}};
    if (withDialog) buttons.push_back({kButtonDirectJoin, kStrDirectJoin});
    buttons.push_back({kButtonSettings, kStrSettings});
    buttons.push_back({kButtonExit, kStrExit});

    std::vector<std::string> paths;
    std::vector<std::string> fragments;
    paths.push_back(container);
    fragments.push_back("{\"type\":\"Panel\",\"name\":" + JsonString(kMenuContainer) + "}");
    for (const Button& b : buttons) {
        paths.push_back(container + "/" + b.name);
        fragments.push_back("{\"type\":\"Button\",\"name\":" + JsonString(b.name) + ",\"text\":" + JsonString(Text(b.key)) + "}");
    }

    const auto count = static_cast<int32_t>(buttons.size());
    std::vector<ol_uix_patch_op> ops(paths.size());
    for (size_t i = 0; i < ops.size(); ++i) {
        ol_uix_patch_op& op = ops[i];
        op.structSize = sizeof(ol_uix_patch_op);
        op.kind = OL_PATCH_OP_ADD;
        op.path = paths[i].c_str();
        op.parent = i == 0 ? config_.titleAnchor.c_str() : container.c_str();
        op.value = fragments[i].c_str();
        if (i == 0) op.rect = {0, 0, kMenuWidth, count * kButtonHeight + (count - 1) * kButtonGap};
        else op.rect = {0, static_cast<int32_t>(i - 1) * (kButtonHeight + kButtonGap), kMenuWidth, kButtonHeight};
    }
    ol_uix_layout_patch_desc desc {};
    desc.structSize = sizeof(desc);
    desc.layout = config_.titleLayout.c_str();
    desc.opCount = static_cast<uint32_t>(ops.size());
    desc.ops = ops.data();
    ol_result r = uiExt_->registerLayoutPatch(self_, &desc, &patch_);
    if (OL_FAILED(r)) {
        if (!installFailureLogged_) {
            Log(OL_LOG_WARN, "the title menu was not added: patching layout '" + config_.titleLayout + "' failed (" + Code(r) + ")");
            installFailureLogged_ = true;
        }
        patch_ = {};
        Uninstall();
        return false;
    }

    const std::string pattern = container + "/*";
    ol_uix_widget_listener_desc listen {};
    listen.structSize = sizeof(listen);
    listen.eventMask = OL_WIDGET_EV_CLICK;
    listen.panel = config_.titleLayout.c_str();
    listen.pathPattern = pattern.c_str();
    listen.callback = &MenuController::OnTitleWidget;
    listen.userData = this;
    r = uiExt_->addWidgetListener(self_, &listen, &titleListener_);
    if (OL_FAILED(r)) {
        Log(OL_LOG_WARN, "the title menu was not added: its click listener failed (" + Code(r) + ")");
        titleListener_ = {};
        Uninstall();
        return false;
    }
    installed_ = true;
    return true;
}

void MenuController::Uninstall() noexcept {
    if (uiExt_ != nullptr) {
        if (!OL_HANDLE_IS_NULL(titleListener_)) uiExt_->removeWidgetListener(self_, titleListener_);
        if (!OL_HANDLE_IS_NULL(dialogListener_)) uiExt_->removeWidgetListener(self_, dialogListener_);
        if (!OL_HANDLE_IS_NULL(patch_)) uiExt_->removeLayoutPatch(self_, patch_);
    }
    if (ui_ != nullptr && !OL_HANDLE_IS_NULL(dialog_)) ui_->destroyPanel(self_, dialog_);
    titleListener_ = {};
    dialogListener_ = {};
    patch_ = {};
    dialog_ = {};
    address_ = {};
    status_ = {};
    installed_ = false;
}

bool MenuController::CreateDialog() {
    ol_panel_desc desc {};
    desc.structSize = sizeof(desc);
    desc.flags = OL_PANEL_FLAG_START_HIDDEN | OL_PANEL_FLAG_MODAL | OL_PANEL_FLAG_CLOSE_ON_ESC;
    desc.name = kDialogPanel;
    desc.layoutPath = config_.dialogLayout.c_str();
    ol_result r = ui_->createPanel(self_, &desc, &dialog_);
    if (OL_SUCCEEDED(r)) r = ui_->findWidget(self_, dialog_, kDialogAddress, &address_);
    if (OL_SUCCEEDED(r)) r = ui_->findWidget(self_, dialog_, kDialogStatus, &status_);
    if (OL_SUCCEEDED(r)) {
        ol_uix_widget_listener_desc listen {};
        listen.structSize = sizeof(listen);
        listen.eventMask = OL_WIDGET_EV_CLICK;
        listen.panel = kDialogPanel;
        listen.pathPattern = "*";
        listen.callback = &MenuController::OnDialogWidget;
        listen.userData = this;
        r = uiExt_->addWidgetListener(self_, &listen, &dialogListener_);
    }
    if (OL_SUCCEEDED(r)) return true;
    if (!dialogFailureLogged_) {
        Log(OL_LOG_WARN, "Direct TCP/IP is off: its dialog '" + config_.dialogLayout + "' could not be built (" + Code(r) + ")");
        dialogFailureLogged_ = true;
    }
    if (!OL_HANDLE_IS_NULL(dialog_)) ui_->destroyPanel(self_, dialog_);
    dialog_ = {};
    address_ = {};
    status_ = {};
    dialogListener_ = {};
    return false;
}

void MenuController::HideDialog() {
    if (!OL_HANDLE_IS_NULL(dialog_)) ui_->setPanelVisible(self_, dialog_, 0);
}

void MenuController::SetStatus(const char* key) {
    if (!OL_HANDLE_IS_NULL(status_)) ui_->setWidgetText(self_, status_, Text(key).c_str());
}

// ---- actions ---------------------------------------------------------------------

ol_result MenuController::Activate(MenuAction action) {
    if (!installed_) return OL_ERR_UNAVAILABLE;
    switch (action) {
    case MenuAction::OfflinePlay: {
        HideDialog();
        if (offlineEvent_ != 0) core_->emitEvent(self_, offlineEvent_, nullptr, 0);
        ol_panel target {};
        ol_result r = ui_->findPanel(self_, config_.offlinePanel.c_str(), &target);
        if (OL_SUCCEEDED(r)) r = ui_->setPanelVisible(self_, target, 1);
        if (OL_FAILED(r)) Log(OL_LOG_WARN, "Offline Play: panel '" + config_.offlinePanel + "' could not be shown (" + Code(r) + ")");
        return r;
    }
    case MenuAction::DirectJoin: {
        if (OL_HANDLE_IS_NULL(dialog_)) return OL_ERR_UNAVAILABLE;
        ui_->setWidgetText(self_, address_, config_.rememberEndpoint ? config_.lastEndpoint.c_str() : "");
        SetStatus(kStrStatusIdle);
        return ui_->setPanelVisible(self_, dialog_, 1);
    }
    case MenuAction::Settings: {
        if (OL_HANDLE_IS_NULL(settingsPage_)) return OL_ERR_UNAVAILABLE;
        ol_result r = uiExt_->openSettingsPage(self_, settingsPage_);
        if (OL_FAILED(r)) Log(OL_LOG_WARN, "Settings: the settings page could not be opened (" + Code(r) + ")");
        return r;
    }
    case MenuAction::Exit: {
        if (exitEvent_ != 0) core_->emitEvent(self_, exitEvent_, nullptr, 0);
        if (config_.exitCommand.empty()) return OL_OK;
        char output[512];
        size_t length = 0;
        ol_result r = core_->runCommand(self_, config_.exitCommand.c_str(), output, sizeof(output), &length);
        if (OL_FAILED(r) && r != OL_ERR_BUFFER_TOO_SMALL) {
            Log(OL_LOG_WARN, "Exit: the exit command failed (" + Code(r) + ")");
            return r;
        }
        return OL_OK;
    }
    }
    return OL_ERR_INVALID_ARG;
}

ol_result MenuController::SubmitDirectJoin() {
    if (net_ == nullptr || OL_HANDLE_IS_NULL(address_)) return OL_ERR_UNAVAILABLE;
    char text[kTextMax];
    size_t length = 0;
    ol_result r = ui_->getWidgetText(self_, address_, text, sizeof(text), &length);
    if (r == OL_ERR_BUFFER_TOO_SMALL) {
        SetStatus(kStrErrTooLong);
        return OL_ERR_INVALID_ARG;
    }
    if (OL_FAILED(r)) return r;

    Endpoint endpoint;
    EndpointError error = ParseEndpoint(std::string_view(text, length), endpoint);
    if (error != EndpointError::None) {
        SetStatus(EndpointErrorKey(error));
        return OL_ERR_INVALID_ARG;
    }
    ol_direct_join_request request {};
    request.structSize = sizeof(request);
    request.port = endpoint.port;
    request.host = endpoint.host.c_str();
    request.wireProfile = config_.wireProfile;
    r = net_->requestDirectJoin(self_, &request);
    if (OL_SUCCEEDED(r)) {
        SetStatus(kStrStatusConnecting);
        if (config_.rememberEndpoint) {
            config_.lastEndpoint = FormatEndpoint(endpoint);
            core_->configSetString(self_, "last_endpoint", config_.lastEndpoint.c_str());
        }
        return r;
    }
    if (r == OL_ERR_BUSY) {
        SetStatus(kStrStatusBusy);
    } else if (r == OL_ERR_UNSUPPORTED) {
        SetStatus(kStrStatusUnsupported);
    } else {
        SetStatus(kStrStatusFailed);
        Log(OL_LOG_WARN, "Direct TCP/IP: the join request failed (" + Code(r) + ")");
    }
    return r;
}

ol_result MenuController::CancelDirectJoin() {
    if (net_ == nullptr) return OL_ERR_UNAVAILABLE;
    ol_join_status join {};
    join.structSize = sizeof(join);
    ol_result r = OL_OK;
    if (OL_SUCCEEDED(net_->getJoinStatus(self_, &join)) && join.state >= OL_JOIN_CONNECTING && join.state <= OL_JOIN_ENTERING)
        r = net_->leave(self_);
    HideDialog();
    return r;
}

// ---- events and widgets --------------------------------------------------------

void MenuController::HandleEvent(const ol_event& event) {
    switch (event.eventId) {
    case OL_EVENT_READY: RefreshFromUiModes(); break;
    case OL_EVENT_UI_MODE:
        if (event.structSize >= sizeof(ol_event_ui_mode)) EvaluateTitle(reinterpret_cast<const ol_event_ui_mode&>(event).modes);
        break;
    case OL_EVENT_JOIN_STATE:
        if (event.structSize >= sizeof(ol_event_join_state)) HandleJoinState(reinterpret_cast<const ol_event_join_state&>(event).state);
        break;
    case OL_EVENT_SETTINGS_APPLIED:
        if (event.structSize >= sizeof(ol_event_settings) &&
            reinterpret_cast<const ol_event_settings&>(event).page.value == settingsPage_.value) {
            ReloadConfig();
            Uninstall();
            RefreshFromUiModes();
        }
        break;
    default: break;
    }
}

void MenuController::HandleTitleClick(std::string_view name) {
    if (name == kButtonOfflinePlay) Activate(MenuAction::OfflinePlay);
    else if (name == kButtonDirectJoin) Activate(MenuAction::DirectJoin);
    else if (name == kButtonSettings) Activate(MenuAction::Settings);
    else if (name == kButtonExit) Activate(MenuAction::Exit);
}

void MenuController::HandleDialogClick(std::string_view name) {
    if (name == kDialogJoin) SubmitDirectJoin();
    else if (name == kDialogCancel) CancelDirectJoin();
}

void MenuController::HandleJoinState(uint32_t state) {
    switch (state) {
    case OL_JOIN_CONNECTING: SetStatus(kStrStatusConnecting); break;
    case OL_JOIN_HANDSHAKE: SetStatus(kStrStatusHandshake); break;
    case OL_JOIN_ACCEPTED:
    case OL_JOIN_ENTERING: SetStatus(kStrStatusEntering); break;
    case OL_JOIN_IN_GAME: HideDialog(); break;
    case OL_JOIN_CLOSED: SetStatus(kStrStatusClosed); break;
    case OL_JOIN_REFUSED: SetStatus(kStrStatusRefused); break;
    case OL_JOIN_FAILED: SetStatus(kStrStatusFailed); break;
    default: break;
    }
}

void OL_CALL MenuController::OnEvent(const ol_event* event, void* userData) noexcept {
    if (event == nullptr || userData == nullptr) return;
    try {
        static_cast<MenuController*>(userData)->HandleEvent(*event);
    } catch (...) {
        static_cast<MenuController*>(userData)->core_->log(static_cast<MenuController*>(userData)->self_, OL_LOG_ERROR,
                                                           "event handler failed: out of memory");
    }
}

void OL_CALL MenuController::OnLateLoadTask(void* context) noexcept {
    if (context == nullptr) return;
    try {
        static_cast<MenuController*>(context)->RefreshFromUiModes();
    } catch (...) {
        static_cast<MenuController*>(context)->core_->log(static_cast<MenuController*>(context)->self_, OL_LOG_ERROR,
                                                          "late load failed: out of memory");
    }
}

void OL_CALL MenuController::OnTitleWidget(const ol_uix_widget_event* event, void* userData) noexcept {
    if (event == nullptr || userData == nullptr || event->kind != OL_WIDGET_EV_CLICK) return;
    auto* self = static_cast<MenuController*>(userData);
    try {
        self->HandleTitleClick(LastSegment(event->path, sizeof(event->path)));
    } catch (...) {
        self->core_->log(self->self_, OL_LOG_ERROR, "menu click failed: out of memory");
    }
}

void OL_CALL MenuController::OnDialogWidget(const ol_uix_widget_event* event, void* userData) noexcept {
    if (event == nullptr || userData == nullptr || event->kind != OL_WIDGET_EV_CLICK) return;
    auto* self = static_cast<MenuController*>(userData);
    try {
        self->HandleDialogClick(LastSegment(event->path, sizeof(event->path)));
    } catch (...) {
        self->core_->log(self->self_, OL_LOG_ERROR, "dialog click failed: out of memory");
    }
}

// ---- registrations ----------------------------------------------------------------

bool MenuController::Subscribe(uint32_t eventId) {
    ol_subscription sub {};
    if (OL_FAILED(core_->subscribe(self_, eventId, OL_THREAD_UI, 0, &MenuController::OnEvent, this, &sub))) return false;
    subscriptions_.push_back(sub);
    return true;
}

void MenuController::RegisterStrings() {
    if (loc_ == nullptr) return;
    std::vector<ol_string_entry> entries;
    for (const MenuString& s : kMenuStrings) {
        ol_string_entry e {};
        e.structSize = sizeof(e);
        e.key = s.key;
        e.locale = "";
        e.text = s.english;
        entries.push_back(e);
    }
    ol_result r = loc_->registerStrings(self_, entries.data(), static_cast<uint32_t>(entries.size()), nullptr, &strings_);
    if (OL_FAILED(r)) {
        strings_ = {};
        Log(OL_LOG_INFO, "menu strings were not registered; English text is used (" + Code(r) + ")");
    }
}

void MenuController::RegisterSettingsPage() {
    static const char* const kProfiles[] = {"vanilla", "aligned_vitals"};
    static const char* const kProfileLabels[] = {"Vanilla", "Aligned vitals"};
    struct Spec {
        uint32_t kind;
        const char* key;
        const char* label;
        const char* help;
        uint32_t flags;
        const char* defaultValue;
    };
    static const Spec kSpecs[] = {
        {OL_SETTING_HEADER, nullptr, "Title menu", nullptr, 0, nullptr},
        {OL_SETTING_BOOL, "enabled", "Show the OpenLoader title menu", nullptr, 0, "true"},
        {OL_SETTING_CHOICE, "wire_profile", "Direct TCP/IP wire profile", "The profile offered in the d2rgs handshake", 0,
         "\"vanilla\""},
        {OL_SETTING_BOOL, "remember_endpoint", "Remember the last Direct TCP/IP address", nullptr, 0, "true"},
        {OL_SETTING_STRING, "title_layout", "Title layout", "The host's title layout the menu is added to",
         OL_SETTING_FLAG_ADVANCED, "\"MainMenu\""},
        {OL_SETTING_STRING, "title_anchor", "Title anchor", "The widget path the menu is added under",
         OL_SETTING_FLAG_ADVANCED, "\"Root\""},
        {OL_SETTING_STRING, "offline_panel", "Offline Play panel", "The host panel Offline Play shows",
         OL_SETTING_FLAG_ADVANCED, "\"CharacterSelect\""},
        {OL_SETTING_STRING, "dialog_layout", "Direct TCP/IP dialog layout", "VFS path of the dialog layout",
         OL_SETTING_FLAG_ADVANCED, "\"openloader-menu/direct_join.json\""},
        {OL_SETTING_STRING, "exit_command", "Exit command", "Console line Exit runs; empty = event only",
         OL_SETTING_FLAG_ADVANCED, "\"\""},
    };
    std::vector<ol_uix_setting_desc> settings;
    for (const Spec& spec : kSpecs) {
        ol_uix_setting_desc d {};
        d.structSize = sizeof(d);
        d.kind = spec.kind;
        d.key = spec.key;
        d.label = spec.label;
        d.help = spec.help;
        d.flags = spec.flags;
        d.defaultValue = spec.defaultValue;
        if (spec.kind == OL_SETTING_CHOICE) {
            d.choices = kProfiles;
            d.choiceLabels = kProfileLabels;
            d.choiceCount = 2;
        }
        settings.push_back(d);
    }
    const std::string title = Text(kStrSettingsTitle);
    ol_uix_settings_page_desc page {};
    page.structSize = sizeof(page);
    page.title = title.c_str();
    page.settingCount = static_cast<uint32_t>(settings.size());
    page.settings = settings.data();
    ol_result r = uiExt_->registerSettingsPage(self_, &page, &settingsPage_);
    if (OL_FAILED(r)) {
        settingsPage_ = {};
        Log(OL_LOG_INFO, "the menu settings page was not registered (" + Code(r) + ")");
    }
}

void MenuController::ReloadConfig() {
    MenuConfig c;
    ReadConfigBool("enabled", c.enabled);
    ReadConfigString("title_layout", c.titleLayout);
    ReadConfigString("title_anchor", c.titleAnchor);
    ReadConfigString("offline_panel", c.offlinePanel);
    ReadConfigString("dialog_layout", c.dialogLayout);
    ReadConfigString("exit_command", c.exitCommand);
    ReadConfigString("last_endpoint", c.lastEndpoint);
    ReadConfigBool("remember_endpoint", c.rememberEndpoint);
    std::string profile;
    if (ReadConfigString("wire_profile", profile)) {
        if (profile == "aligned_vitals") c.wireProfile = OL_WIRE_PROFILE_ALIGNED_VITALS;
        else if (profile != "vanilla") Log(OL_LOG_WARN, "unknown wire_profile '" + profile + "'; vanilla is used");
    }
    config_ = std::move(c);
}

// ---- helpers ------------------------------------------------------------------------

bool MenuController::OnUiThread() const noexcept { return (core_->currentThread(self_) & OL_THREAD_UI) != 0; }

std::string MenuController::Text(const char* key) const {
    if (loc_ != nullptr) {
        char buffer[kTextMax];
        size_t length = 0;
        if (OL_SUCCEEDED(loc_->getStringByKey(self_, key, nullptr, buffer, sizeof(buffer), &length)))
            return std::string(buffer, length);
    }
    return EnglishText(key);
}

bool MenuController::ReadConfigString(const char* key, std::string& out) const {
    char buffer[kTextMax];
    size_t length = 0;
    ol_result r = core_->configGetString(self_, OL_CONFIG_PLUGIN, key, buffer, sizeof(buffer), &length);
    if (OL_FAILED(r)) {
        if (r != OL_ERR_NOT_FOUND) Log(OL_LOG_WARN, std::string("config '") + key + "' was ignored (" + Code(r) + ")");
        return false;
    }
    out.assign(buffer, length);
    return true;
}

bool MenuController::ReadConfigBool(const char* key, bool& out) const {
    int32_t value = 0;
    ol_result r = core_->configGetBool(self_, OL_CONFIG_PLUGIN, key, &value);
    if (OL_FAILED(r)) {
        if (r != OL_ERR_NOT_FOUND) Log(OL_LOG_WARN, std::string("config '") + key + "' was ignored (" + Code(r) + ")");
        return false;
    }
    out = value != 0;
    return true;
}

void MenuController::Log(int32_t level, const std::string& line) const { core_->log(self_, level, line.c_str()); }

} // namespace openloader::menu
