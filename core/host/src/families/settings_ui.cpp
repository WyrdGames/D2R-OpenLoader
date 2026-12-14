#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "panel_widget_game.h"

#include <openloader/core/core.h>
#include <openloader/core/core_event_hub.h>
#include <openloader/core/game_symbols.h>
#include <openloader/core/host_session.h>
#include <openloader/core/log.h>
#include <openloader/core/multiplayer_ui.h>
#include <openloader/core/native_ui_helpers.h>
#include <openloader/core/plugin_settings_store.h>
#include <openloader/core/service_family.h>
#include <openloader/core/settings_ui.h>
#include <openloader/core/settings_ui_layout.h>
#include <openloader/core/startup_settings.h>
#include <openloader/runtime/runtime_services.h>
#include <openloader_internal/plugin_host.h>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace openloader::core {

namespace {

using RefreshModFn    = void (*)() noexcept;
using ActiveSaveDirFn = const char* (*)();
using AreSavesIdleFn  = bool (*)() noexcept;

struct SettingsTabDescriptor {
	settings_ui::SettingsTab tab;
	const char*              label;
	const char*              contentContainer;
	const char*              firstFocusWidget;
	const char*              fallbackFocusWidget;
};

constexpr SettingsTabDescriptor kSettingsTabs[] = {
	{settings_ui::SettingsTab::GameCreation, "GAME CREATION", nullptr, nullptr, nullptr},
	{settings_ui::SettingsTab::General, "GENERAL", "GeneralTabContent", "GenOpenModsBtn", "GenAllowGlobalExt"},
	{settings_ui::SettingsTab::Gameplay, "GAMEPLAY", "GameplayTabContent", "GpGroundSockets", nullptr},
	{settings_ui::SettingsTab::Extensions, "EXTENSIONS", "ExtensionsTabContent", "ExtOpenModPluginsBtn",
	 "ExtOpenGlobalPluginsBtn"},
	{settings_ui::SettingsTab::Backup, "BACKUP", "BackupTabContent", "BkAutoEnabled", nullptr},
	{settings_ui::SettingsTab::About, "ABOUT", "AboutTabContent", "AbGitHubBtn", nullptr},
};

std::wstring ReadEnvWide(const wchar_t* name) {
	const DWORD len = GetEnvironmentVariableW(name, nullptr, 0);
	if (len == 0) {
		return {};
	}
	std::wstring value(len - 1, L'\0');
	const DWORD  written = GetEnvironmentVariableW(name, value.data(), len);
	if (written == 0 || written >= len) {
		return {};
	}
	value.resize(written);
	return value;
}

void SetWidgetVisibleAndEnabled(const NativeUiWidgetBindings& b, void* widget, bool show) noexcept {
	if (widget == nullptr) {
		return;
	}
	SetWidgetVisible(b, widget, show);
	SetWidgetEnabled(b, widget, show);
}

[[nodiscard]] bool ParseSignedInt(std::string_view text, int& out) noexcept {
	if (text.empty()) {
		return false;
	}
	int        value = 0;
	const auto res   = std::from_chars(text.data(), text.data() + text.size(), value);
	if (res.ec != std::errc {} || res.ptr != text.data() + text.size()) {
		return false;
	}
	out = value;
	return true;
}

enum class InlineEditKeyKind : uint8_t { Char, Backspace, Commit, Cancel };

struct InlineEditKey {
	InlineEditKeyKind kind = InlineEditKeyKind::Char;
	char              ch   = 0;
};

constexpr size_t kMaxQueuedInlineEditKeys = 64;

// US-layout text for a key press, or 0 for a key that types nothing.
[[nodiscard]] char InlineEditCharFor(uint32_t vk, bool shift, bool capsLock) noexcept {
	if (vk >= 'A' && vk <= 'Z') {
		return shift != capsLock ? static_cast<char>(vk) : static_cast<char>(vk - 'A' + 'a');
	}
	if (vk >= '0' && vk <= '9') {
		constexpr char kShiftedDigits[] = ")!@#$%^&*(";
		return shift ? kShiftedDigits[vk - '0'] : static_cast<char>(vk);
	}
	if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) {
		return static_cast<char>('0' + (vk - VK_NUMPAD0));
	}
	switch (vk) {
	case VK_SPACE:      return ' ';
	case VK_OEM_MINUS:  return shift ? '_' : '-';
	case VK_OEM_PLUS:   return shift ? '+' : '=';
	case VK_OEM_PERIOD: return shift ? '>' : '.';
	case VK_OEM_COMMA:  return shift ? '<' : ',';
	case VK_OEM_1:      return shift ? ':' : ';';
	case VK_OEM_2:      return shift ? '?' : '/';
	case VK_OEM_3:      return shift ? '~' : '`';
	case VK_OEM_4:      return shift ? '{' : '[';
	case VK_OEM_5:      return shift ? '|' : '\\';
	case VK_OEM_6:      return shift ? '}' : ']';
	case VK_OEM_7:      return shift ? '"' : '\'';
	case VK_SUBTRACT:   return '-';
	case VK_ADD:        return '+';
	case VK_MULTIPLY:   return '*';
	case VK_DIVIDE:     return '/';
	case VK_DECIMAL:    return '.';
	default:            return 0;
	}
}

[[nodiscard]] std::optional<InlineEditKey> InlineEditCommandKey(uint32_t vk) noexcept {
	switch (vk) {
	case VK_ESCAPE: return InlineEditKey {InlineEditKeyKind::Cancel};
	case VK_RETURN: return InlineEditKey {InlineEditKeyKind::Commit};
	case VK_BACK:   return InlineEditKey {InlineEditKeyKind::Backspace};
	default:        return std::nullopt;
	}
}

[[nodiscard]] bool IsPrintableInlineEditChar(uint32_t ch) noexcept {
	return ch >= 0x20u && ch <= 0x7Eu;
}

[[nodiscard]] bool IsInlineEditModifierKey(uint32_t vk) noexcept {
	switch (vk) {
	case VK_SHIFT:
	case VK_LSHIFT:
	case VK_RSHIFT:
	case VK_CONTROL:
	case VK_LCONTROL:
	case VK_RCONTROL:
	case VK_MENU:
	case VK_LMENU:
	case VK_RMENU:
	case VK_CAPITAL:
	case VK_NUMLOCK:
		return true;
	default:
		return false;
	}
}

// Text for a key press under the active keyboard layout, or 0 for a key that types nothing.
[[nodiscard]] char LayoutInlineEditCharFor(uint32_t vk, LPARAM lParam) noexcept {
	BYTE keyState[256] {};
	if (!GetKeyboardState(keyState)) {
		return 0;
	}
	UINT scanCode = static_cast<UINT>((lParam >> 16) & 0xFF);
	if (scanCode == 0) {
		scanCode = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
	}
	constexpr UINT kKeepKeyboardState = 0x4;
	wchar_t        text[4] {};
	const int      produced = ToUnicode(vk, scanCode, keyState, text, static_cast<int>(std::size(text)),
	                                    kKeepKeyboardState);
	if (produced == 1) {
		return IsPrintableInlineEditChar(text[0]) ? static_cast<char>(text[0]) : 0;
	}
	const bool chorded = ((keyState[VK_CONTROL] | keyState[VK_MENU]) & 0x80u) != 0;
	if (produced != 0 || chorded) {
		return 0;
	}
	return InlineEditCharFor(vk, (keyState[VK_SHIFT] & 0x80u) != 0, (keyState[VK_CAPITAL] & 0x01u) != 0);
}

class SettingsUiFamily;

std::atomic<SettingsUiFamily*> g_activeSettingsUi {nullptr};
std::atomic<SettingsUiFamily*> g_settingsKeyboardHookOwner {nullptr};
std::atomic<uint32_t>          g_settingsKeyboardHookInFlight {0};

struct SettingsKeyboardHookCall {
	SettingsKeyboardHookCall() noexcept { g_settingsKeyboardHookInFlight.fetch_add(1u, std::memory_order_acq_rel); }
	~SettingsKeyboardHookCall() { g_settingsKeyboardHookInFlight.fetch_sub(1u, std::memory_order_release); }
	SettingsKeyboardHookCall(const SettingsKeyboardHookCall&)            = delete;
	SettingsKeyboardHookCall& operator=(const SettingsKeyboardHookCall&) = delete;
};

LRESULT CALLBACK SettingsGetMsgProc(int code, WPARAM wParam, LPARAM lParam) noexcept;

class SettingsUiFamily final : public ServiceFamily, public internal::GameEventSink, public internal::LifecycleSink {
public:
	SettingsUiFamily(Core& core, CoreEventHub& events, const GameSymbols& symbols, const HostSettings& initialSettings,
	                 const internal::AttachSnapshot& attach, internal::LifecycleHub& lifecycleHub, LogSink& log,
	                 settings_ui::PluginSettingsStore* pluginSettings)
		: core_(core),
		  events_(events),
		  initialSettings_(initialSettings),
		  lifecycleHub_(&lifecycleHub),
		  log_(log),
		  nativeWidgets_(ResolveNativeUiWidgetBindings(symbols)),
		  messageFields_(BindNativeUiMessageFields(symbols)),
		  messageSender_(UiMessageSender::TryBind(symbols)),
		  refreshModSettings_(symbols.Fn<RefreshModFn>("core.fn.refresh_mod_settings")),
		  activeSaveDirFn_(symbols.Fn<ActiveSaveDirFn>("core.fn.active_save_directory")),
		  areSavesIdleFn_(symbols.Fn<AreSavesIdleFn>("compat.fn.are_saves_idle")),
		  pluginSettingsStore_(pluginSettings) {
		const LaunchScope launch = ResolveLaunchScope(ProcessEnvironment());
		gameRoot_                = launch.gameDirectory;
		if (!attach.configPath.empty()) {
			openLoaderTomlPath_ = std::filesystem::path(Widen(attach.configPath));
			loaderRoot_         = openLoaderTomlPath_.parent_path();
		} else if (!attach.pluginDir.empty()) {
			loaderRoot_         = std::filesystem::path(Widen(attach.pluginDir)).parent_path();
			openLoaderTomlPath_ = loaderRoot_ / L"OpenLoader.toml";
		} else if (!gameRoot_.empty()) {
			loaderRoot_         = gameRoot_;
			openLoaderTomlPath_ = gameRoot_ / L"OpenLoader.toml";
		}
		if (gameRoot_.empty()) {
			gameRoot_ = loaderRoot_;
		}

		activeMod_ = Widen(launch.activeMod);
		if (!gameRoot_.empty() && !activeMod_.empty()) {
			modConfigTomlPath_ = gameRoot_ / L"mods" / std::filesystem::path(activeMod_) / L"d2rloader" / L"config"
			                     / L"d2rloader.toml";
			modInfo_ = LoadModInfo(gameRoot_, activeMod_);
		}

		state_.hasActiveMod = !activeMod_.empty() && !modConfigTomlPath_.empty();
		showMultiplayerButton_.store(initialSettings_.showMultiplayerButton, std::memory_order_relaxed);
		ReloadDraftsFromDisk();
		g_activeSettingsUi.store(this, std::memory_order_release);
	}

	~SettingsUiFamily() override {
		Stop();
		SettingsUiFamily* expected = this;
		g_activeSettingsUi.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
	}

	[[nodiscard]] bool ShowMultiplayerButton() const noexcept {
		return showMultiplayerButton_.load(std::memory_order_acquire);
	}

	[[nodiscard]] bool IsOpen() const noexcept { return panelOpenAtomic_.load(std::memory_order_acquire); }

	[[nodiscard]] bool IsCharacterSelectVisible() const noexcept {
		if (!IsReturnedToFrontend()) {
			return false;
		}
		return !IsPanelVisibleAndActive("CharacterDifficultyModal") && !IsPanelVisibleAndActive("ConfirmationModal");
	}

	bool Start() {
		try {
			RegisterHostVirtualResource(kSettingsPanelVirtualPath, BuildOpenLoaderSettingsPanelJson(false));
			RegisterHostVirtualResource(kSettingsPanelControllerVirtualPath, BuildOpenLoaderSettingsPanelJson(true));
			virtualResourceRegistered_ = true;
		} catch (...) {
			try {
				UnregisterHostVirtualResource(kSettingsPanelVirtualPath);
				UnregisterHostVirtualResource(kSettingsPanelControllerVirtualPath);
			} catch (...) {
			}
			log_.Write(LogLevel::Error, "Settings UI failed to register virtual layout resource.");
			return false;
		}
		if (!events_.Subscribe(*this)) {
			Stop();
			return false;
		}
		eventsSubscribed_ = true;
		if (lifecycleHub_ != nullptr && !lifecycleSubscribed_) {
			if (!lifecycleHub_->addSink(*this)) {
				Stop();
				return false;
			}
			lifecycleSubscribed_ = true;
		}
		if (pluginSettingsStore_ != nullptr) {
			// Through the global, so a call racing destruction finds no family rather than a freed one.
			pluginSettingsStore_->SetCanOpenPanel([]() { return settings_ui::IsCharacterSelectVisible(); });
		}
		return true;
	}

	void Stop() noexcept {
		if (pluginSettingsStore_ != nullptr) {
			pluginSettingsStore_->SetCanOpenPanel({});
		}
		if (lifecycleHub_ != nullptr && lifecycleSubscribed_) {
			lifecycleHub_->removeSink(*this);
			lifecycleSubscribed_ = false;
		}
		if (eventsSubscribed_) {
			events_.Unsubscribe(*this);
			eventsSubscribed_ = false;
		}
		CleanupUiResources();
	}

	void onGameCreate(uint32_t) noexcept override {
		pendingAutoBackup_.store(false, std::memory_order_release);
	}

	void onGameDestroy(uint32_t) noexcept override {
		// Defer until frontend return + idle saves so D2R finishes flushing .d2s/.d2i first.
		if (backupEnabled_.load(std::memory_order_acquire)) {
			pendingAutoBackup_.store(true, std::memory_order_release);
		}
	}

	void onShutdown() noexcept override {
		if (pendingAutoBackup_.exchange(false, std::memory_order_acq_rel)
		    && backupEnabled_.load(std::memory_order_acquire)) {
			ExecuteAutoBackup();
		}
		CleanupUiResources();
	}

	void onUiFrame(uint64_t) noexcept override {
		MaybeRunPendingAutoBackup();
		if (nativeWidgetFaulted_.load(std::memory_order_acquire)) {
			return;
		}
		const bool charSelectVisible     = IsCharacterSelectVisible();
		const bool panelVisibleAndActive = charSelectVisible && IsPanelVisibleAndActive("OnlineGameSettingsPanel");
		SyncPluginSettings(charSelectVisible, panelVisibleAndActive);

		if (!multiplayer_ui::IsMultiplayerUiOpen()
		    && pendingHotkeyToggle_.exchange(false, std::memory_order_acq_rel) && charSelectVisible) {
			if (panelVisibleAndActive) {
				(void)SendUiMessage("PanelManager", "ClosePanel", "OnlineGameSettingsPanel");
			} else if (SendUiMessage("PanelManager", "OpenPanel", "OnlineGameSettingsPanel")) {
				panelState_.RequestOpenTab(settings_ui::SettingsTab::General);
			}
		}
		if (pendingCloseRequest_.exchange(false, std::memory_order_acq_rel) && panelVisibleAndActive) {
			(void)SendUiMessage("PanelManager", "ClosePanel", "OnlineGameSettingsPanel");
		}

		const bool                                   panelWasOpen = panelState_.panelWasOpen;
		const settings_ui::SettingsPanelFrameActions actions =
			panelState_.Update(charSelectVisible, panelVisibleAndActive);
		SyncPanelStateAtomics();
		if (panelWasOpen && !panelState_.panelWasOpen) {
			pluginDrafts_.DiscardAll();
			MirrorInlineEditState();
		}

		if (actions.reloadDrafts) {
			ReloadDraftsFromDisk();
			uiDirty_.store(true, std::memory_order_release);
		}

		if (!charSelectVisible || !panelVisibleAndActive) {
			if (olPanelWasVisible_ || openPanelSent_ || IsPanelVisible(kSettingsPanelName)) {
				CloseOpenLoaderPanelIfVisible();
			}
			if (actions.restoreNativeOptions || actions.restoreNativeTabs || nativeChildrenHidden_) {
				RestoreNativeSettingsChildren();
			}
			ResetPanelSyncState();
			return;
		}

		void* olPanel = FindVisiblePanel(kSettingsPanelName);
		if (olPanel == nullptr) {
			if (olPanelWasVisible_) {
				ResetPanelSyncState();
			}
			if (!openPanelSent_) {
				if (SendUiMessage("PanelManager", "OpenPanel", kSettingsPanelName)) {
					openPanelSent_ = true;
				}
			}
			return;
		}

		const bool controllerActive = QueryControllerInputActive();
		if (controllerActive != lastControllerInputActive_) {
			lastControllerInputActive_ = controllerActive;
			if (controllerActive) {
				focusDirty_ = true;
			}
		}

		if (!olPanelWasVisible_ || olPanel != lastSyncedOlPanel_) {
			olPanelWasVisible_ = true;
			lastSyncedTabBarIndex_.reset();
			uiDirty_.store(true, std::memory_order_release);
			focusDirty_ = true;
		}

		const bool showNativeGameCreation = panelState_.activeTab == settings_ui::SettingsTab::GameCreation;
		SyncNativeSettingsChildren(showNativeGameCreation);

		if (uiDirty_.exchange(false, std::memory_order_acq_rel)) {
			SyncOpenLoaderSettingsPanel();
		}

		if (focusDirty_ || !lastFocusedTab_.has_value() || *lastFocusedTab_ != panelState_.activeTab) {
			SyncOpenLoaderFocus();
		}
	}

	bool onUiMessage(void* nativeMessage) noexcept override {
		if (nativeWidgetFaulted_.load(std::memory_order_acquire) || !messageFields_.bound || nativeMessage == nullptr) {
			return false;
		}
		UiMessage msg;
		bool      parsed = false;
		if (!RunSeh([&]() {
			    parsed = ReadNativeUiMessageFields(
					messageFields_, nativeMessage, msg.target, msg.command, msg.text,
					[](std::string_view target, std::string_view command) noexcept {
						return (target == "PanelManager" && command == "OpenPanel") || target == "OpenLoaderSettings"
						       || (target == "OptionsPanelMessage"
						           && (command == "AcceptChanges" || command == "ResetToDefaults"));
					});
		    })) {
			return false;
		}
		if (!parsed) {
			return false;
		}

		const settings_ui::OptionsPanelAction optionsAction = settings_ui::RouteOptionsPanelMessage(
			olPanelWasVisible_, panelState_.activeTab, msg.target, msg.command);
		if (optionsAction != settings_ui::OptionsPanelAction::None) {
			if (optionsAction == settings_ui::OptionsPanelAction::ApplyChanges) {
				if (HasPendingChanges()) {
					ApplyChanges();
				}
			} else if (optionsAction == settings_ui::OptionsPanelAction::ResetToDefaults) {
				ResetCurrentTabToDefaults();
			}
			MirrorInlineEditState();
			uiDirty_.store(true, std::memory_order_release);
			return true;
		}

		if (!messageFields_.hasTextBound) {
			return false;
		}
		constexpr std::string_view kOpenPanelPrefix = "OLSettings:";
		std::string_view           command;
		std::string_view           arg;
		if (msg.target == "PanelManager" && msg.command == "OpenPanel" && msg.text
		    && msg.text->starts_with(kOpenPanelPrefix)) {
			command = std::string_view(*msg.text).substr(kOpenPanelPrefix.size());
		} else if (msg.target == "OpenLoaderSettings") {
			command = msg.command;
			if (msg.text) {
				arg = *msg.text;
			}
		} else {
			return false;
		}
		const settings_ui::SettingsTab prevTab = panelState_.activeTab;
		HandleOpenLoaderSettingsMessage(command, arg);
		MirrorInlineEditState();
		const bool isTabCommand = (command == "Tab" || (command.starts_with("Tab") && command.size() > 3));
		if (panelState_.activeTab != prevTab) {
			focusDirty_ = true;
			try {
				const size_t idx   = static_cast<size_t>(panelState_.activeTab);
				const char*  label = idx < std::size(kSettingsTabs) ? kSettingsTabs[idx].label : "unknown";
				log_.Write(LogLevel::Info, std::string("Settings UI switched to tab ") + label + ".");
			} catch (...) {
			}
		}
		if (!isTabCommand || panelState_.activeTab != prevTab) {
			uiDirty_.store(true, std::memory_order_release);
		}
		return true;
	}

	bool onKeyEvent(uint32_t virtualKey, bool down) noexcept override {
		if (!IsCharacterSelectVisible()) {
			return false;
		}
		if (multiplayer_ui::IsMultiplayerUiOpen()) {
			return false;
		}
		// Ahead of the hotkey, which may be a letter: while typing every key belongs to the edit.
		if (InlineEditCapturesKeys()) {
			if (down) {
				QueueInlineEditKey(virtualKey);
			}
			return true;
		}
		if (down && virtualKey == hotkeyVk_.load(std::memory_order_relaxed)) {
			pendingHotkeyToggle_.store(true, std::memory_order_release);
			return true;
		}
		if (panelOpenAtomic_.load(std::memory_order_acquire)
		    && settings_ui::IsOpenLoaderTab(activeTabAtomic_.load(std::memory_order_acquire))) {
			if (down && virtualKey == VK_ESCAPE) {
				if (!messageSender_.IsBound()) {
					return false;
				}
				pendingCloseRequest_.store(true, std::memory_order_release);
				return true;
			}
			return true;
		}
		return false;
	}

	// Game window thread: Character Select keys reach the window's message queue, never onKeyEvent.
	bool HandleInlineEditWin32Message(MSG& msg) noexcept {
		if (!InlineEditCapturesKeys()) {
			return false;
		}
		const uint32_t vk       = static_cast<uint32_t>(msg.wParam);
		const bool     altChord = (msg.lParam & (LPARAM {1} << 29)) != 0;
		switch (msg.message) {
		case WM_SYSKEYDOWN:
			// Alt chords stay system commands, so Alt+F4 still closes the game mid-edit.
			if (altChord) {
				return false;
			}
			[[fallthrough]];
		case WM_KEYDOWN:
			if (IsInlineEditModifierKey(vk)) {
				return false;
			}
			if (std::optional<InlineEditKey> key = InlineEditCommandKey(vk)) {
				EnqueueInlineEditKey(*key);
			} else if (const char ch = LayoutInlineEditCharFor(vk, msg.lParam); ch != 0) {
				EnqueueInlineEditKey({InlineEditKeyKind::Char, ch});
			}
			break;
		case WM_SYSKEYUP:
			if (altChord) {
				return false;
			}
			[[fallthrough]];
		case WM_KEYUP:
			if (IsInlineEditModifierKey(vk)) {
				return false;
			}
			break;
		case WM_CHAR:
			if (IsPrintableInlineEditChar(vk)) {
				EnqueueInlineEditKey({InlineEditKeyKind::Char, static_cast<char>(vk)});
			}
			break;
		default:
			return false;
		}
		// Swallowed keys never reach D2R as hotkeys, and TranslateMessage makes no second WM_CHAR from them.
		msg.message = WM_NULL;
		return true;
	}

private:
	[[nodiscard]] bool InlineEditCapturesKeys() const noexcept {
		return panelOpenAtomic_.load(std::memory_order_acquire)
		       && activeTabAtomic_.load(std::memory_order_acquire) == settings_ui::SettingsTab::Extensions
		       && inlineEditActive_.load(std::memory_order_acquire);
	}

	void InstallKeyboardHook() noexcept {
		UninstallKeyboardHook();
		HMODULE mod = nullptr;
		(void)GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
		                         reinterpret_cast<LPCWSTR>(&SettingsGetMsgProc), &mod);
		g_settingsKeyboardHookOwner.store(this, std::memory_order_release);
		keyboardHook_ = SetWindowsHookExW(WH_GETMESSAGE, &SettingsGetMsgProc, mod, GetCurrentThreadId());
		if (keyboardHook_ == nullptr) {
			SettingsUiFamily* expected = this;
			g_settingsKeyboardHookOwner.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
			if (!loggedKeyboardHookFailure_) {
				loggedKeyboardHookFailure_ = true;
				log_.Write(LogLevel::Warn,
				           "Settings UI failed to install Win32 keyboard hook; plugin setting text entry may not work "
				           "on Character Select.");
			}
		}
	}

	void UninstallKeyboardHook() noexcept {
		SettingsUiFamily* expected = this;
		g_settingsKeyboardHookOwner.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
		if (keyboardHook_ != nullptr) {
			(void)UnhookWindowsHookEx(keyboardHook_);
			keyboardHook_ = nullptr;
		}
		for (int i = 0; i < 64 && g_settingsKeyboardHookInFlight.load(std::memory_order_acquire) != 0u; ++i) {
			SwitchToThread();
		}
	}

	void LatchNativeWidgetFault() const noexcept {
		if (!nativeWidgetFaulted_.exchange(true, std::memory_order_acq_rel)) {
			log_.Write(LogLevel::Warn,
			           "Settings UI native widget access faulted; disabling native widget integration for the rest of this session.");
		}
	}

	template <class Fn>
	bool RunSeh(Fn&& fn) const noexcept {
		if (nativeWidgetFaulted_.load(std::memory_order_acquire)) {
			return false;
		}
		bool faulted = false;
		if (!TryRunSeh(faulted, std::forward<Fn>(fn))) {
			LatchNativeWidgetFault();
			return false;
		}
		return true;
	}

	void SyncPanelStateAtomics() noexcept {
		panelOpenAtomic_.store(panelState_.panelWasOpen, std::memory_order_release);
		activeTabAtomic_.store(panelState_.activeTab, std::memory_order_release);
	}

	bool SendUiMessage(const char* target, const char* command, const char* text) noexcept {
		if (!messageSender_.IsBound()) {
			if (!loggedUnboundMessageSender_) {
				loggedUnboundMessageSender_ = true;
				log_.Write(LogLevel::Warn,
				           "Settings UI cannot send native UI message: UI message sender symbols are not bound.");
			}
			return false;
		}
		return messageSender_.Send(target, command, text);
	}

	void ResetPanelSyncState() noexcept {
		openPanelSent_             = false;
		olPanelWasVisible_         = false;
		lastSyncedOlPanel_         = nullptr;
		lastSyncedTabBarIndex_.reset();
		lastFocusedTab_.reset();
		focusDirty_                = false;
		lastControllerInputActive_ = false;
		pendingFocusWidget_        = nullptr;
	}

	void ResetCurrentTabToDefaults() noexcept {
		try {
			state_.ResetTabToDefaults(panelState_.activeTab);
			if (panelState_.activeTab == settings_ui::SettingsTab::Extensions) {
				pluginDrafts_.ResetActivePageToDefaults();
			}
		} catch (...) {
		}
		state_.statusBanner.clear();
		state_.statusIsError = false;
	}

	[[nodiscard]] bool HasPendingChanges() const noexcept {
		return state_.IsAnyDirty() || pluginDrafts_.IsAnyDirty() || pluginDrafts_.editing;
	}

	// UI thread, which is the game window thread: the hook lives exactly as long as an inline edit.
	void MirrorInlineEditState() noexcept {
		inlineEditActive_.store(pluginDrafts_.editing, std::memory_order_release);
		if (pluginDrafts_.editing) {
			if (!keyboardHookInstallTried_) {
				keyboardHookInstallTried_ = true;
				InstallKeyboardHook();
			}
			return;
		}
		keyboardHookInstallTried_ = false;
		if (keyboardHook_ != nullptr) {
			UninstallKeyboardHook();
		}
		std::lock_guard<std::mutex> lock(inlineKeyMutex_);
		queuedInlineKeys_.clear();
	}

	// Input thread: the drafts are read and changed on the UI thread only.
	void QueueInlineEditKey(uint32_t virtualKey) noexcept {
		if (std::optional<InlineEditKey> key = InlineEditCommandKey(virtualKey)) {
			EnqueueInlineEditKey(*key);
			return;
		}
		const bool shift    = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
		const bool capsLock = (GetKeyState(VK_CAPITAL) & 0x0001) != 0;
		if (const char ch = InlineEditCharFor(virtualKey, shift, capsLock); ch != 0) {
			EnqueueInlineEditKey({InlineEditKeyKind::Char, ch});
		}
	}

	void EnqueueInlineEditKey(const InlineEditKey& key) noexcept {
		try {
			std::lock_guard<std::mutex> lock(inlineKeyMutex_);
			if (queuedInlineKeys_.size() < kMaxQueuedInlineEditKeys) {
				queuedInlineKeys_.push_back(key);
			}
		} catch (...) {
		}
	}

	void ApplyQueuedInlineEditKeys() {
		std::vector<InlineEditKey> keys;
		{
			std::lock_guard<std::mutex> lock(inlineKeyMutex_);
			keys.swap(queuedInlineKeys_);
		}
		for (const InlineEditKey& key : keys) {
			if (!pluginDrafts_.editing) {
				break;
			}
			switch (key.kind) {
			case InlineEditKeyKind::Char:      (void)pluginDrafts_.AppendInlineEditChar(key.ch); break;
			case InlineEditKeyKind::Backspace: pluginDrafts_.BackspaceInlineEdit(); break;
			case InlineEditKeyKind::Commit:    (void)pluginDrafts_.CommitInlineEdit(); break;
			case InlineEditKeyKind::Cancel:    pluginDrafts_.CancelInlineEdit(); break;
			}
		}
		if (!keys.empty()) {
			uiDirty_.store(true, std::memory_order_release);
		}
	}

	// A plugin's openSettingsPage lands on the Extensions tab, opening the settings panel when it is closed.
	void OpenPluginSettingsTab(bool charSelectVisible, bool panelVisibleAndActive) noexcept {
		if (panelVisibleAndActive && panelState_.panelWasOpen) {
			panelState_.SelectTab(settings_ui::SettingsTab::Extensions);
			SyncPanelStateAtomics();
		} else if (panelVisibleAndActive
		           || (charSelectVisible && !multiplayer_ui::IsMultiplayerUiOpen()
		               && SendUiMessage("PanelManager", "OpenPanel", "OnlineGameSettingsPanel"))) {
			panelState_.RequestOpenTab(settings_ui::SettingsTab::Extensions);
		}
		focusDirty_ = true;
		uiDirty_.store(true, std::memory_order_release);
	}

	void SyncPluginSettings(bool charSelectVisible, bool panelVisibleAndActive) noexcept {
		try {
			if (pluginSettingsStore_ != nullptr) {
				const std::optional<uint64_t> openPage = pluginSettingsStore_->ConsumePendingOpenPage();
				if (pluginSettingsStore_->Generation() != pluginDrafts_.syncedGeneration
				    && pluginDrafts_.SyncFromStore(*pluginSettingsStore_)) {
					if (pluginDrafts_.pages.empty() && state_.statusIsError) {
						state_.statusBanner.clear();
						state_.statusIsError = false;
					}
					if (panelState_.activeTab == settings_ui::SettingsTab::Extensions) {
						focusDirty_ = true;
					}
					uiDirty_.store(true, std::memory_order_release);
				}
				if (openPage.has_value() && pluginDrafts_.SelectPageById(*openPage)) {
					OpenPluginSettingsTab(charSelectVisible, panelVisibleAndActive);
				}
			}
			ApplyQueuedInlineEditKeys();
		} catch (...) {
		}
		MirrorInlineEditState();
	}

	[[nodiscard]] void* FindVisiblePanel(const char* name) noexcept {
		void* visiblePanel = nullptr;
		if (!RunSeh([&]() {
			    void* panel = FindPanel(nativeWidgets_, name);
			    if (panel != nullptr && IsWidgetVisible(nativeWidgets_, panel)) {
				    visiblePanel = panel;
			    }
		    })) {
			return nullptr;
		}
		return visiblePanel;
	}

	[[nodiscard]] bool QueryControllerInputActive() noexcept {
		bool active = false;
		(void)RunSeh([&]() { active = IsControllerInputActive(nativeWidgets_); });
		return active;
	}

	[[nodiscard]] bool IsPanelVisible(const char* name) noexcept {
		return FindVisiblePanel(name) != nullptr;
	}

	[[nodiscard]] bool CanDetectFrontend() const noexcept {
		return !nativeWidgetFaulted_.load(std::memory_order_acquire) && nativeWidgets_.rootUi != nullptr
		       && nativeWidgets_.findPanel != nullptr && nativeWidgets_.hasVisible && nativeWidgets_.hasActive;
	}

	[[nodiscard]] bool IsReturnedToFrontend() const noexcept {
		if (InActiveGame() || !CanDetectFrontend()) {
			return false;
		}
		return IsPanelVisibleAndActive("CharacterSelectPanel") || IsPanelVisibleAndActive("MainMenuPanel")
		       || IsPanelVisibleAndActive("MainMenuButtonRibbon") || IsPanelVisibleAndActive("OnlineGameSettingsPanel");
	}

	[[nodiscard]] bool IsPanelVisibleAndActive(const char* name) const noexcept {
		bool visibleActive = false;
		if (!RunSeh([&]() {
			    if (!nativeWidgets_.hasVisible || !nativeWidgets_.hasActive) {
				    return;
			    }
			    void* panel = FindPanel(nativeWidgets_, name);
			    if (panel == nullptr) {
				    return;
			    }
			    const uint8_t visible = detail::ReadNativeWidgetField<uint8_t>(panel, nativeWidgets_.visibleOffset);
			    const uint8_t active  = detail::ReadNativeWidgetField<uint8_t>(panel, nativeWidgets_.activeOffset);
			    visibleActive         = visible != 0 && active != 0;
		    })) {
			return false;
		}
		return visibleActive;
	}

	void MaybeRunPendingAutoBackup() noexcept {
		if (!pendingAutoBackup_.load(std::memory_order_acquire)) {
			busySaveFrames_ = 0;
			return;
		}
		if (InActiveGame()) {
			busySaveFrames_ = 0;
			return;
		}
		if (CanDetectFrontend() && !IsReturnedToFrontend()) {
			busySaveFrames_ = 0;
			return;
		}
		if (areSavesIdleFn_ != nullptr && !areSavesIdleFn_()) {
			++busySaveFrames_;
			if (busySaveFrames_ == 300u) {
				log_.Write(LogLevel::Warn, "[backup] Auto-backup waiting for pending save writes to finish.");
			}
			return;
		}
		busySaveFrames_ = 0;
		if (pendingAutoBackup_.exchange(false, std::memory_order_acq_rel)) {
			ExecuteAutoBackup();
		}
	}

	void ExecuteAutoBackup() noexcept {
		if (!backupEnabled_.load(std::memory_order_acquire)) {
			return;
		}
		try {
			const std::filesystem::path saveDir = ResolveActiveSaveDirectory();
			if (saveDir.empty()) {
				log_.Write(LogLevel::Warn,
				           "[backup] Auto-backup skipped: active save directory could not be resolved.");
				return;
			}
			backup::BackupConfig cfg;
			cfg.enabled              = true;
			cfg.maxBackups           = backupMaxBackups_.load(std::memory_order_relaxed);
			cfg.includeSharedStashes = backupIncludeSharedStashes_.load(std::memory_order_relaxed);
			backup::AutoBackupReport report {};
			backup::BackupStatus     status;
			{
				std::lock_guard<std::mutex> lock(backupMutex_);
				const backup::BackupManager manager(saveDir, [this]() { return InActiveGame(); });
				status                      = manager.CreateAutoBackupAll(cfg, &report);
				backupBrowser_.needsRefresh = true;
			}
			uiDirty_.store(true, std::memory_order_release);
			const std::string dirUtf8 = Narrow(saveDir.wstring());
			if (status.Ok()) {
				log_.Write(LogLevel::Info,
				           "[backup] Auto-backup complete: characters=" + std::to_string(report.charactersBackedUp)
				               + " shared_stashes=" + std::to_string(report.sharedStashesBackedUp)
				               + " skipped_unchanged=" + std::to_string(report.skippedUnchanged)
				               + " pruned=" + std::to_string(report.snapshotsPruned)
				               + " total_bytes=" + std::to_string(report.totalBytes) + " dir=\"" + dirUtf8 + "\"");
			} else {
				log_.Write(LogLevel::Warn,
				           "[backup] Auto-backup finished with errors: characters="
				               + std::to_string(report.charactersBackedUp)
				               + " shared_stashes=" + std::to_string(report.sharedStashesBackedUp)
				               + " skipped_unchanged=" + std::to_string(report.skippedUnchanged)
				               + " failed=" + std::to_string(report.targetsFailed)
				               + " pruned=" + std::to_string(report.snapshotsPruned) + " first_error=\""
				               + status.message + "\" dir=\"" + dirUtf8 + "\"");
			}
		} catch (const std::exception& ex) {
			try {
				log_.Write(LogLevel::Warn, std::string("[backup] Auto-backup threw: ") + ex.what());
			} catch (...) {
				log_.Write(LogLevel::Warn, "[backup] Auto-backup threw an exception.");
			}
		} catch (...) {
			log_.Write(LogLevel::Warn, "[backup] Auto-backup threw an unknown exception.");
		}
	}

	void CloseOpenLoaderPanelIfVisible() noexcept {
		if (IsPanelVisible(kSettingsPanelName)) {
			(void)SendUiMessage("PanelManager", "ClosePanel", kSettingsPanelName);
		}
	}

	void SyncNativeSettingsChildren(bool showGameCreation) noexcept {
		(void)RunSeh([&]() {
			void* settingsPanel = FindPanel(nativeWidgets_, "OnlineGameSettingsPanel");
			if (settingsPanel == nullptr) {
				return;
			}
			SetWidgetVisibleAndEnabled(nativeWidgets_, FindChild(nativeWidgets_, settingsPanel, "OptionsTabs"), false);
			SetWidgetVisibleAndEnabled(nativeWidgets_, FindChild(nativeWidgets_, settingsPanel, "ActionButtonsTable"),
			                           showGameCreation);
			void* optionsPanel = FindPanel(nativeWidgets_, "OnlineGameOptionsPanel");
			if (optionsPanel == nullptr) {
				optionsPanel = FindChild(nativeWidgets_, settingsPanel, "OnlineGameOptionsPanel");
			}
			SetWidgetVisibleAndEnabled(nativeWidgets_, optionsPanel, showGameCreation);
			nativeChildrenHidden_ = true;
		});
	}

	void RestoreNativeSettingsChildren() noexcept {
		(void)RunSeh([&]() {
			void* settingsPanel = FindPanel(nativeWidgets_, "OnlineGameSettingsPanel");
			if (settingsPanel == nullptr) {
				return;
			}
			SetWidgetVisibleAndEnabled(nativeWidgets_, FindChild(nativeWidgets_, settingsPanel, "OptionsTabs"), true);
			SetWidgetVisibleAndEnabled(nativeWidgets_, FindChild(nativeWidgets_, settingsPanel, "ActionButtonsTable"),
			                           true);
			if (void* topOptions = FindPanel(nativeWidgets_, "OnlineGameOptionsPanel"); topOptions != nullptr) {
				if (IsWidgetVisible(nativeWidgets_, settingsPanel)) {
					SetWidgetVisibleAndEnabled(nativeWidgets_, topOptions, true);
				}
			} else {
				SetWidgetVisibleAndEnabled(nativeWidgets_,
				                           FindChild(nativeWidgets_, settingsPanel, "OnlineGameOptionsPanel"), true);
			}
		});
		nativeChildrenHidden_           = false;
		panelState_.nativeTabsHidden    = false;
		panelState_.nativeOptionsHidden = false;
	}

	void CleanupUiResources() noexcept {
		UninstallKeyboardHook();
		CloseOpenLoaderPanelIfVisible();
		if (nativeChildrenHidden_ || panelState_.nativeTabsHidden || panelState_.nativeOptionsHidden) {
			RestoreNativeSettingsChildren();
		}
		if (virtualResourceRegistered_) {
			try {
				UnregisterHostVirtualResource(kSettingsPanelVirtualPath);
				UnregisterHostVirtualResource(kSettingsPanelControllerVirtualPath);
			} catch (...) {
			}
			virtualResourceRegistered_ = false;
		}
		ResetPanelSyncState();
		panelOpenAtomic_.store(false, std::memory_order_release);
		activeTabAtomic_.store(settings_ui::SettingsTab::GameCreation, std::memory_order_release);
	}

	[[nodiscard]] bool InActiveGame() const noexcept {
		const runtime::RuntimeServices* rt = runtime::ActiveRuntimeServices();
		return rt != nullptr && rt->lifecycle.InActiveGame();
	}

	[[nodiscard]] settings_ui::SettingsUiRuntimeContext MakeRuntimeContext() noexcept {
		return {
			core_,      initialSettings_, openLoaderTomlPath_, gameRoot_,          loaderRoot_,
			activeMod_, modConfigTomlPath_, modInfo_,          refreshModSettings_,
		};
	}

	[[nodiscard]] std::filesystem::path ResolveActiveSaveDirectory() const {
		if (activeSaveDirFn_ != nullptr) {
			if (const char* path = activeSaveDirFn_(); path != nullptr && path[0] != '\0') {
				return std::filesystem::path(Widen(path));
			}
		}
		std::wstring profile = ReadEnvWide(L"USERPROFILE");
		if (profile.empty()) {
			profile = ReadEnvWide(L"HOME");
		}
		if (profile.empty()) {
			return {};
		}
		std::filesystem::path dir = std::filesystem::path(profile) / L"Saved Games" / L"Diablo II Resurrected";
		if (!activeMod_.empty()) {
			std::wstring saveFolder = !modInfo_.savepath.empty() ? Widen(modInfo_.savepath) : activeMod_;
			std::replace(saveFolder.begin(), saveFolder.end(), L'/', L'\\');
			while (!saveFolder.empty() && saveFolder.back() == L'\\') {
				saveFolder.pop_back();
			}
			while (!saveFolder.empty() && saveFolder.front() == L'\\') {
				saveFolder.erase(saveFolder.begin());
			}
			if (saveFolder.empty()) {
				saveFolder = activeMod_;
			}
			dir /= L"mods";
			dir /= saveFolder;
		}
		return dir;
	}

	void SyncLiveSettings() noexcept {
		hotkeyVk_.store(settings_ui::ParseHotkeyVirtualKey(state_.loaderCommitted.settingsHotkey),
		                std::memory_order_relaxed);
		showMultiplayerButton_.store(state_.loaderCommitted.showMultiplayerButton, std::memory_order_release);
		backupMaxBackups_.store(state_.loaderCommitted.backupMaxBackups, std::memory_order_relaxed);
		backupIncludeSharedStashes_.store(state_.loaderCommitted.backupIncludeSharedStashes, std::memory_order_relaxed);
		backupEnabled_.store(state_.loaderCommitted.backupEnabled, std::memory_order_release);
	}

	void ReloadDraftsFromDisk() noexcept {
		try {
			HostSettings currentHost = initialSettings_;
			if (!openLoaderTomlPath_.empty()) {
				const HostSettings fromDisk = LoadHostSettings(openLoaderTomlPath_, loaderRoot_);
				if (fromDisk.fromFile) {
					currentHost = fromDisk;
				}
			}
			state_.loaderCommitted = settings_ui::LoaderSettingsDraft::FromHostSettings(currentHost);
			state_.loaderDraft     = state_.loaderCommitted;

			if (state_.hasActiveMod) {
				const ConfigDocument doc = ConfigDocument::ReadFile(modConfigTomlPath_);
				state_.modCommitted      = settings_ui::ModGameplayDraft::FromConfigDocument(doc);
				state_.modDraft          = state_.modCommitted;
				const auto suppressed    = doc.GetBool("d2rloader.advanced.suppress_global_extensions");
				state_.globalExtensionsSuppressedByMod = suppressed.ok() && suppressed.value;
			} else {
				state_.modCommitted                    = settings_ui::ModGameplayDraft::Defaults();
				state_.modDraft                        = state_.modCommitted;
				state_.globalExtensionsSuppressedByMod = false;
			}

			state_.statusBanner.clear();
			state_.statusIsError = false;
			{
				std::lock_guard<std::mutex> lock(backupMutex_);
				backupBrowser_.needsRefresh = true;
			}
			SyncLiveSettings();
			if (pluginSettingsStore_ != nullptr) {
				pluginDrafts_.ReloadAllValues(*pluginSettingsStore_);
			}
		} catch (...) {
		}
		MirrorInlineEditState();
	}

	void ApplyChanges() noexcept {
		try {
			if (pluginDrafts_.editing) {
				(void)pluginDrafts_.CommitInlineEdit();
			}
			std::string error;
			// Both sides first: an invalid value anywhere writes nothing and tells no plugin.
			if (!state_.Validate(error) || !pluginDrafts_.Validate(error)) {
				state_.statusBanner  = std::move(error);
				state_.statusIsError = true;
				return;
			}

			bool       anyRestartRequired = false;
			const auto loaderEdits        = state_.BuildLoaderEdits();
			if (!loaderEdits.empty()) {
				if (openLoaderTomlPath_.empty()) {
					state_.statusBanner  = "OpenLoader.toml path is unavailable.";
					state_.statusIsError = true;
					return;
				}
				if (!WritePatchedTomlAtomic(openLoaderTomlPath_, loaderEdits, error)) {
					state_.statusBanner  = "Failed to save OpenLoader.toml: " + error;
					state_.statusIsError = true;
					return;
				}
				const bool loaderRestart =
					state_.loaderDraft.logLevel != state_.loaderCommitted.logLevel
					|| state_.loaderDraft.noDialogs != state_.loaderCommitted.noDialogs
					|| state_.loaderDraft.crashDumps != state_.loaderCommitted.crashDumps
					|| state_.loaderDraft.allowGlobalExtensions != state_.loaderCommitted.allowGlobalExtensions
					|| state_.loaderDraft.allowModExtensions != state_.loaderCommitted.allowModExtensions
					|| state_.loaderDraft.defaultFaultPolicy != state_.loaderCommitted.defaultFaultPolicy
					|| state_.loaderDraft.diagnosticsProbes != state_.loaderCommitted.diagnosticsProbes;
				if (loaderRestart) {
					state_.restartRequiredBanner = true;
					anyRestartRequired           = true;
				}
				state_.loaderCommitted = state_.loaderDraft;
				SyncLiveSettings();
			}

			const auto modEdits = state_.BuildModEdits();
			if (!modEdits.empty()) {
				if (modConfigTomlPath_.empty()) {
					state_.statusBanner  = "Mod d2rloader.toml path is unavailable.";
					state_.statusIsError = true;
					return;
				}
				if (!WritePatchedTomlAtomic(modConfigTomlPath_, modEdits, error)) {
					state_.statusBanner  = "Failed to save d2rloader.toml: " + error;
					state_.statusIsError = true;
					return;
				}
				if (refreshModSettings_ != nullptr) {
					refreshModSettings_();
				}
				const bool modRestart = state_.modDraft.addSharedTabs != state_.modCommitted.addSharedTabs
				                        || state_.modDraft.saveFormatMode != state_.modCommitted.saveFormatMode;
				if (modRestart) {
					state_.restartRequiredBanner = true;
					anyRestartRequired           = true;
				}
				state_.modCommitted = state_.modDraft;
			}

			if (pluginSettingsStore_ != nullptr && pluginDrafts_.IsAnyDirty()) {
				const size_t pagesBefore   = pluginDrafts_.pages.size();
				bool         pluginRestart = false;
				const bool   applied       = pluginDrafts_.ApplyDirty(*pluginSettingsStore_, pluginRestart, error);
				if (pluginDrafts_.pages.size() != pagesBefore) {
					focusDirty_ = true;
				}
				if (pluginRestart) {
					state_.restartRequiredBanner = true;
					anyRestartRequired           = true;
				}
				if (!applied) {
					state_.statusBanner  = std::move(error);
					state_.statusIsError = true;
					return;
				}
			}

			state_.statusBanner  = anyRestartRequired
			                           ? "Settings saved. Restart D2R for marked changes to take effect."
			                           : "Settings saved.";
			state_.statusIsError = false;
		} catch (...) {
			state_.statusBanner  = "Unexpected error while saving settings.";
			state_.statusIsError = true;
		}
	}

	void SyncOpenLoaderSettingsPanel() noexcept {
		const settings_ui::SettingsTab  activeTab = panelState_.activeTab;
		settings_ui::BackupBrowserState backupSnapshot;
		std::filesystem::path           activeSaveDir;
		bool                            inGame            = false;
		bool                            hasBackupSnapshot = false;
		if (activeTab == settings_ui::SettingsTab::Backup) {
			try {
				inGame        = InActiveGame();
				activeSaveDir = ResolveActiveSaveDirectory();
				std::lock_guard<std::mutex> lock(backupMutex_);
				if (backupBrowser_.needsRefresh) {
					try {
						settings_ui::RefreshBackupBrowserState(backupBrowser_, activeSaveDir,
						                                       [inGame]() { return inGame; });
					} catch (...) {
						backupBrowser_.needsRefresh = false;
					}
				}
				if (inGame && backupBrowser_.pendingConfirmAction == "restore") {
					backupBrowser_.pendingConfirmAction.clear();
					backupBrowser_.pendingConfirmSnapshotId.clear();
				}
				backupSnapshot    = backupBrowser_;
				hasBackupSnapshot = true;
			} catch (...) {
				hasBackupSnapshot = false;
			}
		}
		(void)RunSeh([&]() {
			void* panel = FindPanel(nativeWidgets_, kSettingsPanelName);
			if (panel == nullptr) {
				return;
			}
			const bool panelRecreated = panel != lastSyncedOlPanel_;
			lastSyncedOlPanel_        = panel;

			if (panelRecreated || !lastSyncedTabBarIndex_.has_value() || *lastSyncedTabBarIndex_ != activeTab) {
				if (void* tabsBar = FindChild(nativeWidgets_, panel, "OlTabsBar"); tabsBar != nullptr) {
					(void)SelectTabBarIndex(nativeWidgets_, tabsBar, static_cast<int32_t>(activeTab), false);
					lastSyncedTabBarIndex_ = activeTab;
				}
			}

			void* activeContainer = nullptr;
			for (const SettingsTabDescriptor& desc : kSettingsTabs) {
				if (desc.contentContainer == nullptr) {
					continue;
				}
				void* container = FindChild(nativeWidgets_, panel, desc.contentContainer);
				const bool show = activeTab == desc.tab;
				SetWidgetVisibleAndEnabled(nativeWidgets_, container, show);
				if (show) {
					activeContainer = container;
				}
			}

			const bool showFooter =
				activeTab == settings_ui::SettingsTab::General || activeTab == settings_ui::SettingsTab::Gameplay
				|| activeTab == settings_ui::SettingsTab::Backup
				|| (activeTab == settings_ui::SettingsTab::Extensions && !pluginDrafts_.pages.empty());
			if (void* footer = FindChild(nativeWidgets_, panel, "OlFooterBar"); footer != nullptr) {
				SetWidgetVisibleAndEnabled(nativeWidgets_, footer, showFooter);
				if (showFooter) {
					if (void* acceptBtn = FindChild(nativeWidgets_, footer, "OlAcceptButton"); acceptBtn != nullptr) {
						SetButtonEnabled(nativeWidgets_, acceptBtn, HasPendingChanges());
					}
				}
			}

			if (void* statusBanner = FindChild(nativeWidgets_, panel, "OlStatusBanner"); statusBanner != nullptr) {
				std::string banner;
				if (!state_.statusBanner.empty()) {
					banner = state_.statusBanner;
					if (state_.restartRequiredBanner && banner.find("Restart D2R") == std::string::npos) {
						banner += "  (Restart D2R for marked changes)";
					}
				} else if (state_.restartRequiredBanner) {
					banner = "Some changes require restarting D2R to take effect.";
				}
				const bool showBanner = !banner.empty() && settings_ui::IsOpenLoaderTab(activeTab);
				SetWidgetVisible(nativeWidgets_, statusBanner, showBanner);
				if (showBanner) {
					SetTextBoxText(nativeWidgets_, statusBanner, banner);
				}
			}

			if (activeContainer == nullptr) {
				return;
			}

			const settings_ui::SettingsUiRuntimeContext ctx = MakeRuntimeContext();
			switch (activeTab) {
			case settings_ui::SettingsTab::GameCreation:
				break;
			case settings_ui::SettingsTab::General:
				settings_ui::SyncGeneralTabWidgets(nativeWidgets_, activeContainer, state_, ctx);
				break;
			case settings_ui::SettingsTab::Gameplay:
				settings_ui::SyncGameplayTabWidgets(nativeWidgets_, activeContainer, state_);
				break;
			case settings_ui::SettingsTab::Extensions:
				settings_ui::SyncExtensionsTabWidgets(nativeWidgets_, activeContainer, ctx, pluginDrafts_);
				break;
			case settings_ui::SettingsTab::Backup:
				if (hasBackupSnapshot) {
					settings_ui::SyncBackupTabWidgets(nativeWidgets_, activeContainer, state_, backupSnapshot,
					                                  activeSaveDir, inGame);
				}
				break;
			case settings_ui::SettingsTab::About:
				settings_ui::SyncAboutTabWidgets(nativeWidgets_, activeContainer, ctx);
				break;
			}
		});
	}

	void SyncOpenLoaderFocus() noexcept {
		const settings_ui::SettingsTab activeTab = panelState_.activeTab;
		bool                           applied   = false;
		const bool                     ok        = RunSeh([&]() {
			if (activeTab == settings_ui::SettingsTab::GameCreation) {
				void* optionsPanel = FindPanel(nativeWidgets_, "OnlineGameOptionsPanel");
				if (optionsPanel == nullptr) {
					if (void* settingsPanel = FindPanel(nativeWidgets_, "OnlineGameSettingsPanel");
					    settingsPanel != nullptr) {
						optionsPanel = FindChild(nativeWidgets_, settingsPanel, "OnlineGameOptionsPanel");
					}
				}
				if (optionsPanel != nullptr && IsWidgetVisible(nativeWidgets_, optionsPanel)) {
					(void)FocusPanel(nativeWidgets_, optionsPanel);
					applied = true;
				} else if (nativeWidgets_.panelFocusFn == nullptr) {
					applied = true;
				}
				return;
			}

			void* olPanel = FindPanel(nativeWidgets_, kSettingsPanelName);
			if (olPanel == nullptr || !IsWidgetVisible(nativeWidgets_, olPanel)) {
				return;
			}
			(void)FocusPanel(nativeWidgets_, olPanel);

			const size_t idx = static_cast<size_t>(activeTab);
			if (idx < std::size(kSettingsTabs) && kSettingsTabs[idx].contentContainer != nullptr) {
				if (void* container = FindChild(nativeWidgets_, olPanel, kSettingsTabs[idx].contentContainer);
				    container != nullptr) {
					const char* pluginFirst =
						activeTab == settings_ui::SettingsTab::Extensions && !pluginDrafts_.pages.empty()
							? "ExtPlgPageLeft"
							: nullptr;
					void* target = nullptr;
					for (const char* name : {pendingFocusWidget_, pluginFirst, kSettingsTabs[idx].firstFocusWidget,
					                         kSettingsTabs[idx].fallbackFocusWidget}) {
						if (name == nullptr) {
							continue;
						}
						if (void* w = FindChild(nativeWidgets_, container, name);
						    w != nullptr && IsWidgetVisible(nativeWidgets_, w)) {
							target = w;
							break;
						}
					}
					if (target != nullptr) {
						(void)FocusWidget(nativeWidgets_, target);
					}
				}
			}
			applied = true;
		});
		if (ok && applied) {
			lastFocusedTab_     = activeTab;
			focusDirty_         = false;
			pendingFocusWidget_ = nullptr;
		}
	}

	void HandleOpenLoaderSettingsMessage(std::string_view command, std::string_view arg) noexcept {
		constexpr std::string_view kTabPrefix    = "Tab";
		constexpr std::string_view kTogglePrefix = "Toggle_";
		constexpr std::string_view kStepPrefix   = "Step_";
		constexpr std::string_view kActionPrefix = "Action_";
		constexpr std::string_view kStepDec      = "_Dec";
		constexpr std::string_view kStepInc      = "_Inc";

		if (command == kTabPrefix || (command.starts_with(kTabPrefix) && command.size() > kTabPrefix.size())) {
			const std::string_view tabArg = command == kTabPrefix ? arg : command.substr(kTabPrefix.size());
			int                    tabIdx = -1;
			if (ParseSignedInt(tabArg, tabIdx) && tabIdx >= 0 && tabIdx <= 5) {
				panelState_.SelectTab(static_cast<settings_ui::SettingsTab>(tabIdx));
				SyncPanelStateAtomics();
			}
			return;
		}
		if (command == "Toggle" || command.starts_with(kTogglePrefix)) {
			const std::string_view key = command == "Toggle" ? arg : command.substr(kTogglePrefix.size());
			if (key.empty()) {
				return;
			}
			if (settings_ui::HandleGeneralToggle(state_, key)) {
				return;
			}
			if (settings_ui::HandleGameplayToggle(state_, key)) {
				return;
			}
			if (settings_ui::HandleExtensionsToggle(pluginDrafts_, key)) {
				return;
			}
			(void)settings_ui::HandleBackupToggle(state_, key);
			return;
		}
		if (command == "Step" || command.starts_with(kStepPrefix)) {
			std::string_view key;
			int              delta = 0;
			if (command == "Step") {
				const size_t sep = arg.find(':');
				if (sep == std::string_view::npos) {
					return;
				}
				key = arg.substr(0, sep);
				if (!ParseSignedInt(arg.substr(sep + 1), delta) || delta == 0) {
					return;
				}
			} else {
				const std::string_view rest = command.substr(kStepPrefix.size());
				if (rest.ends_with(kStepDec)) {
					key   = rest.substr(0, rest.size() - kStepDec.size());
					delta = -1;
				} else if (rest.ends_with(kStepInc)) {
					key   = rest.substr(0, rest.size() - kStepInc.size());
					delta = 1;
				} else {
					return;
				}
			}
			if (key.empty()) {
				return;
			}
			if (settings_ui::HandleGeneralStep(state_, key, delta)) {
				return;
			}
			if (settings_ui::HandleGameplayStep(state_, key, delta)) {
				return;
			}
			if (settings_ui::HandleExtensionsStep(pluginDrafts_, key, delta)) {
				return;
			}
			std::lock_guard<std::mutex> lock(backupMutex_);
			(void)settings_ui::HandleBackupStep(state_, backupBrowser_, key, delta);
			return;
		}
		if (command == "Action" || command.starts_with(kActionPrefix)) {
			const std::string_view actionKey = command == "Action" ? arg : command.substr(kActionPrefix.size());
			if (actionKey.empty()) {
				return;
			}
			if (actionKey == "Apply") {
				if (HasPendingChanges()) {
					ApplyChanges();
				}
				return;
			}
			if (actionKey == "Default") {
				ResetCurrentTabToDefaults();
				return;
			}
			if (actionKey == "Discard") {
				state_.DiscardAll();
				pluginDrafts_.DiscardAll();
				return;
			}
			if (actionKey == "OpenModsFolder") {
				try {
					settings_ui::OpenShellPath(gameRoot_ / L"mods");
				} catch (...) {
				}
				return;
			}
			const settings_ui::SettingsUiRuntimeContext ctx = MakeRuntimeContext();
			if (settings_ui::HandleExtensionsAction(ctx, pluginDrafts_, actionKey)) {
				return;
			}
			if (settings_ui::HandleAboutAction(ctx, actionKey)) {
				return;
			}
			if (actionKey == "CancelBackupConfirm") {
				pendingFocusWidget_ = "BkDeleteBtn";
				focusDirty_         = true;
			}
			std::lock_guard<std::mutex> lock(backupMutex_);
			(void)settings_ui::HandleBackupAction(state_, backupBrowser_, ResolveActiveSaveDirectory(), InActiveGame(),
			                                      [this]() { return InActiveGame(); }, actionKey);
			return;
		}
		constexpr std::string_view kSetPluginDraft = "SetPluginDraft";
		if (command == kSetPluginDraft || command.starts_with("SetPluginDraft:")) {
			const std::string_view slotAndValue =
				command == kSetPluginDraft ? arg : command.substr(kSetPluginDraft.size() + 1);
			(void)settings_ui::HandleExtensionsSetPluginDraft(pluginDrafts_, slotAndValue);
			return;
		}
	}

	Core&                   core_;
	CoreEventHub&           events_;
	HostSettings            initialSettings_;
	internal::LifecycleHub* lifecycleHub_              = nullptr;
	bool                    eventsSubscribed_          = false;
	bool                    lifecycleSubscribed_       = false;
	bool                    virtualResourceRegistered_ = false;
	LogSink&                log_;

	NativeUiWidgetBindings      nativeWidgets_;
	NativeUiMessageFieldOffsets messageFields_;
	UiMessageSender             messageSender_;
	mutable std::atomic<bool>   nativeWidgetFaulted_ {false};
	bool                        loggedUnboundMessageSender_ = false;
	bool                                    openPanelSent_              = false;
	bool                                    olPanelWasVisible_          = false;
	bool                                    nativeChildrenHidden_       = false;
	void*                                   lastSyncedOlPanel_          = nullptr;
	std::optional<settings_ui::SettingsTab> lastSyncedTabBarIndex_;
	std::optional<settings_ui::SettingsTab> lastFocusedTab_;
	bool                                    focusDirty_                 = false;
	bool                                    lastControllerInputActive_  = false;
	const char*                             pendingFocusWidget_         = nullptr;
	std::atomic<bool>                       uiDirty_ {true};
	RefreshModFn                refreshModSettings_ = nullptr;
	ActiveSaveDirFn             activeSaveDirFn_    = nullptr;
	AreSavesIdleFn              areSavesIdleFn_     = nullptr;
	settings_ui::PluginSettingsStore* pluginSettingsStore_ = nullptr;

	std::filesystem::path openLoaderTomlPath_;
	std::filesystem::path gameRoot_;
	std::filesystem::path loaderRoot_;
	std::wstring          activeMod_;
	std::filesystem::path modConfigTomlPath_;
	ModInfoMetadata       modInfo_;

	settings_ui::SettingsDraftState        state_;
	settings_ui::PluginSettingsDraftState  pluginDrafts_;
	std::atomic<bool>                      inlineEditActive_ {false};
	std::mutex                             inlineKeyMutex_;
	std::vector<InlineEditKey>             queuedInlineKeys_;
	HHOOK                                  keyboardHook_              = nullptr;
	bool                                   keyboardHookInstallTried_  = false;
	bool                                   loggedKeyboardHookFailure_ = false;
	settings_ui::BackupBrowserState        backupBrowser_;
	settings_ui::SettingsPanelStateMachine panelState_;
	std::atomic<bool>                      panelOpenAtomic_ {false};
	std::atomic<settings_ui::SettingsTab>  activeTabAtomic_ {settings_ui::SettingsTab::GameCreation};
	std::atomic<bool>                      pendingHotkeyToggle_ {false};
	std::atomic<bool>                      pendingCloseRequest_ {false};
	std::atomic<bool>                      pendingAutoBackup_ {false};
	uint32_t                               busySaveFrames_ = 0;
	std::atomic<uint32_t>                  hotkeyVk_ {VK_F10};
	std::atomic<bool>                      showMultiplayerButton_ {true};
	std::atomic<bool>                      backupEnabled_ {false};
	std::atomic<uint32_t>                  backupMaxBackups_ {backup::kDefaultMaxBackups};
	std::atomic<bool>                      backupIncludeSharedStashes_ {true};
	std::mutex                             backupMutex_;
};

LRESULT CALLBACK SettingsGetMsgProc(int code, WPARAM wParam, LPARAM lParam) noexcept {
	if (code == HC_ACTION && wParam == PM_REMOVE && lParam != 0) {
		const SettingsKeyboardHookCall call;
		if (SettingsUiFamily* owner = g_settingsKeyboardHookOwner.load(std::memory_order_acquire); owner != nullptr) {
			(void)owner->HandleInlineEditWin32Message(*reinterpret_cast<MSG*>(lParam));
		}
	}
	return CallNextHookEx(nullptr, code, wParam, lParam);
}

}

namespace settings_ui {

bool ShowMultiplayerButton() noexcept {
	SettingsUiFamily* active = g_activeSettingsUi.load(std::memory_order_acquire);
	return active == nullptr || active->ShowMultiplayerButton();
}

bool IsSettingsUiOpen() noexcept {
	SettingsUiFamily* active = g_activeSettingsUi.load(std::memory_order_acquire);
	return active != nullptr && active->IsOpen();
}

bool IsCharacterSelectVisible() noexcept {
	SettingsUiFamily* active = g_activeSettingsUi.load(std::memory_order_acquire);
	return active != nullptr && active->IsCharacterSelectVisible();
}

}

std::unique_ptr<ServiceFamily> CreateSettingsUiFamily(ServiceFamilyContext& context) {
	if (context.symbols == nullptr || context.events == nullptr) {
		return nullptr;
	}
	const HostSettings  defaults;
	const HostSettings& settings = context.settings != nullptr ? *context.settings : defaults;
	auto family = std::make_unique<SettingsUiFamily>(context.core, *context.events, *context.symbols, settings,
	                                                 context.host.attach(), context.lifecycleHub, context.log,
	                                                 context.pluginSettings);
	if (!family->Start()) {
		context.log.Write(LogLevel::Error, "Settings UI could not subscribe to game events.");
		return nullptr;
	}
	return family;
}

}
