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
#include <cstring>
#include <exception>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

namespace openloader::core {

namespace {

using RefreshModFn    = void (*)() noexcept;
using ActiveSaveDirFn = const char* (*)();

struct UiMessageFieldBinding {
	size_t targetOffset  = 0;
	size_t commandOffset = 0;
	size_t textOffset    = 0;
	size_t hasTextOffset = 0;
	size_t nameSize      = 0;
	bool   bound         = false;
};

struct SettingsTabDescriptor {
	settings_ui::SettingsTab tab;
	const char*              widgetBase;
	const char*              label;
	const char*              dirtyLabel;
	const char*              contentContainer;
	bool                     canBeDirty;
};

constexpr SettingsTabDescriptor kSettingsTabs[] = {
	{settings_ui::SettingsTab::GameCreation, "Tab0", "GAME CREATION", nullptr, nullptr, false},
	{settings_ui::SettingsTab::General, "Tab1", "GENERAL", "GENERAL *", "GeneralTabContent", true},
	{settings_ui::SettingsTab::Gameplay, "Tab2", "GAMEPLAY", "GAMEPLAY *", "GameplayTabContent", true},
	{settings_ui::SettingsTab::Extensions, "Tab3", "EXTENSIONS", nullptr, "ExtensionsTabContent", false},
	{settings_ui::SettingsTab::Backup, "Tab4", "BACKUP", "BACKUP *", "BackupTabContent", true},
	{settings_ui::SettingsTab::About, "Tab5", "ABOUT", nullptr, "AboutTabContent", false},
};

UiMessageFieldBinding ResolveMessageFields(const GameSymbols& symbols) noexcept {
	UiMessageFieldBinding b {};
	const auto            target  = symbols.Field("game.field.ui_message.target");
	const auto            command = symbols.Field("game.field.ui_message.command");
	const auto            text    = symbols.Field("game.field.ui_message.text");
	const auto            hasText = symbols.Field("game.field.ui_message.has_text");
	const auto            size    = symbols.Const("game.const.ui_message_name_size");
	if (target && command && text && hasText && size && *size >= 32) {
		b.targetOffset  = static_cast<size_t>(*target);
		b.commandOffset = static_cast<size_t>(*command);
		b.textOffset    = static_cast<size_t>(*text);
		b.hasTextOffset = static_cast<size_t>(*hasText);
		b.nameSize      = static_cast<size_t>(*size);
		b.bound         = true;
	}
	return b;
}

bool ReadUiMessageUnchecked(const UiMessageFieldBinding& fields, const void* nativeMessage, UiMessage& out) {
	if (!fields.bound || nativeMessage == nullptr) {
		return false;
	}
	const auto* base = static_cast<const uint8_t*>(nativeMessage);
	auto        readName = [&](size_t offset, std::string& dst) -> bool {
		const auto*  name = reinterpret_cast<const char*>(base + offset);
		const size_t len  = strnlen(name, fields.nameSize);
		if (len == fields.nameSize) {
			return false;
		}
		dst.assign(name, len);
		return true;
	};
	if (!readName(fields.targetOffset, out.target) || !readName(fields.commandOffset, out.command)) {
		return false;
	}
	out.text.reset();
	if (detail::ReadNativeWidgetField<uint8_t>(nativeMessage, fields.hasTextOffset) == 1u) {
		if (const auto* text = detail::ReadNativeWidgetField<const char*>(nativeMessage, fields.textOffset);
		    text != nullptr) {
			out.text = text;
		}
	}
	return true;
}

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

class SettingsUiFamily;

std::atomic<SettingsUiFamily*> g_activeSettingsUi {nullptr};

class SettingsUiFamily final : public ServiceFamily, public internal::GameEventSink, public internal::LifecycleSink {
public:
	SettingsUiFamily(Core& core, CoreEventHub& events, const GameSymbols& symbols, const HostSettings& initialSettings,
	                 const internal::AttachSnapshot& attach, internal::LifecycleHub& lifecycleHub, LogSink& log)
		: core_(core),
		  events_(events),
		  initialSettings_(initialSettings),
		  lifecycleHub_(&lifecycleHub),
		  log_(log),
		  nativeWidgets_(ResolveNativeUiWidgetBindings(symbols)),
		  messageFields_(ResolveMessageFields(symbols)),
		  messageSender_(UiMessageSender::TryBind(symbols)),
		  refreshModSettings_(symbols.Fn<RefreshModFn>("core.fn.refresh_mod_settings")),
		  activeSaveDirFn_(symbols.Fn<ActiveSaveDirFn>("core.fn.active_save_directory")) {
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

	[[nodiscard]] bool IsCharacterSelectVisible() noexcept {
		if (InActiveGame() || nativeWidgetFaulted_.load(std::memory_order_acquire)) {
			return false;
		}
		if (IsPanelVisibleAndActive("CharacterDifficultyModal") || IsPanelVisibleAndActive("ConfirmationModal")) {
			return false;
		}
		return IsPanelVisibleAndActive("CharacterSelectPanel") || IsPanelVisibleAndActive("MainMenuPanel")
		       || IsPanelVisibleAndActive("MainMenuButtonRibbon") || IsPanelVisibleAndActive("OnlineGameSettingsPanel");
	}

	bool Start() {
		try {
			RegisterHostVirtualResource(kSettingsPanelVirtualPath, BuildOpenLoaderSettingsPanelJson());
			virtualResourceRegistered_ = true;
		} catch (...) {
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
		return true;
	}

	void Stop() noexcept {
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

	void onGameCreate(uint32_t) noexcept override {}

	void onGameDestroy(uint32_t) noexcept override {
		if (!backupEnabled_.load(std::memory_order_acquire)) {
			return;
		}
		try {
			const std::filesystem::path saveDir = ResolveActiveSaveDirectory();
			if (saveDir.empty()) {
				return;
			}
			backup::BackupConfig cfg;
			cfg.enabled              = true;
			cfg.maxBackups           = backupMaxBackups_.load(std::memory_order_relaxed);
			cfg.includeSharedStashes = backupIncludeSharedStashes_.load(std::memory_order_relaxed);
			backup::BackupStatus status;
			{
				std::lock_guard<std::mutex> lock(backupMutex_);
				const backup::BackupManager manager(saveDir, [this]() { return InActiveGame(); });
				status = manager.CreateAutoBackupAll(cfg);
			}
			pendingBackupRefresh_.store(true, std::memory_order_release);
			if (!status.Ok()) {
				log_.Write(LogLevel::Warn, "Auto-backup on game exit failed: " + status.message);
			}
		} catch (const std::exception& ex) {
			log_.Write(LogLevel::Warn, std::string("Auto-backup on game exit threw: ") + ex.what());
		} catch (...) {
			log_.Write(LogLevel::Warn, "Auto-backup on game exit threw an unknown exception.");
		}
	}

	void onShutdown() noexcept override { CleanupUiResources(); }

	void onUiFrame(uint64_t) noexcept override {
		if (nativeWidgetFaulted_.load(std::memory_order_acquire)) {
			return;
		}
		const bool charSelectVisible     = IsCharacterSelectVisible();
		const bool panelVisibleAndActive = charSelectVisible && IsPanelVisibleAndActive("OnlineGameSettingsPanel");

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

		const settings_ui::SettingsPanelFrameActions actions =
			panelState_.Update(charSelectVisible, panelVisibleAndActive);
		SyncPanelStateAtomics();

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
			openPanelSent_     = false;
			olPanelWasVisible_ = false;
			return;
		}

		const bool olVisible = IsPanelVisible(kSettingsPanelName);
		if (!olVisible) {
			if (!openPanelSent_) {
				if (SendUiMessage("PanelManager", "OpenPanel", kSettingsPanelName)) {
					openPanelSent_ = true;
				}
			}
			return;
		}

		if (!olPanelWasVisible_) {
			olPanelWasVisible_ = true;
			uiDirty_.store(true, std::memory_order_release);
		}

		const bool showNativeGameCreation = panelState_.activeTab == settings_ui::SettingsTab::GameCreation;
		SyncNativeSettingsChildren(showNativeGameCreation);

		if (panelState_.activeTab == settings_ui::SettingsTab::Backup
		    && pendingBackupRefresh_.exchange(false, std::memory_order_acq_rel)) {
			{
				std::lock_guard<std::mutex> lock(backupMutex_);
				backupBrowser_.needsRefresh = true;
			}
			uiDirty_.store(true, std::memory_order_release);
		}

		if (uiDirty_.exchange(false, std::memory_order_acq_rel)) {
			SyncOpenLoaderSettingsPanel();
		}
	}

	bool onUiMessage(void* nativeMessage) noexcept override {
		if (nativeWidgetFaulted_.load(std::memory_order_acquire) || !messageFields_.bound || nativeMessage == nullptr) {
			return false;
		}
		UiMessage msg;
		bool      parsed = false;
		if (!RunSeh([&]() { parsed = ReadUiMessageUnchecked(messageFields_, nativeMessage, msg); })) {
			return false;
		}
		if (!parsed) {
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
		if (panelState_.activeTab != prevTab) {
			try {
				const size_t idx   = static_cast<size_t>(panelState_.activeTab);
				const char*  label = idx < std::size(kSettingsTabs) ? kSettingsTabs[idx].label : "unknown";
				log_.Write(LogLevel::Info, std::string("Settings UI switched to tab ") + label + ".");
			} catch (...) {
			}
		}
		uiDirty_.store(true, std::memory_order_release);
		return true;
	}

	bool onKeyEvent(uint32_t virtualKey, bool down) noexcept override {
		if (!IsCharacterSelectVisible()) {
			return false;
		}
		if (multiplayer_ui::IsMultiplayerUiOpen()) {
			return false;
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

private:
	void LatchNativeWidgetFault() noexcept {
		if (!nativeWidgetFaulted_.exchange(true, std::memory_order_acq_rel)) {
			log_.Write(LogLevel::Warn,
			           "Settings UI native widget access faulted; disabling native widget integration for the rest of this session.");
		}
	}

	template <class Fn>
	bool RunSeh(Fn&& fn) noexcept {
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

	[[nodiscard]] bool IsPanelVisible(const char* name) noexcept {
		bool visible = false;
		if (!RunSeh([&]() {
			    void* panel = FindPanel(nativeWidgets_, name);
			    visible     = IsWidgetVisible(nativeWidgets_, panel);
		    })) {
			return false;
		}
		return visible;
	}

	[[nodiscard]] bool IsPanelVisibleAndActive(const char* name) noexcept {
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
		CloseOpenLoaderPanelIfVisible();
		if (nativeChildrenHidden_ || panelState_.nativeTabsHidden || panelState_.nativeOptionsHidden) {
			RestoreNativeSettingsChildren();
		}
		if (virtualResourceRegistered_) {
			try {
				UnregisterHostVirtualResource(kSettingsPanelVirtualPath);
			} catch (...) {
			}
			virtualResourceRegistered_ = false;
		}
		openPanelSent_     = false;
		olPanelWasVisible_ = false;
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
		} catch (...) {
		}
	}

	void ApplyChanges() noexcept {
		try {
			std::string error;
			if (!state_.Validate(error)) {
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
		const settings_ui::SettingsTab activeTab = panelState_.activeTab;
		settings_ui::BackupBrowserState backupSnapshot;
		bool                            hasBackupSnapshot = false;
		if (activeTab == settings_ui::SettingsTab::Backup) {
			try {
				std::lock_guard<std::mutex> lock(backupMutex_);
				backupSnapshot    = backupBrowser_;
				hasBackupSnapshot = true;
			} catch (...) {
				return;
			}
		}
		const bool ok = RunSeh([&]() {
			void* panel = FindPanel(nativeWidgets_, kSettingsPanelName);
			if (panel == nullptr) {
				return;
			}

			if (void* tabsContainer = FindChild(nativeWidgets_, panel, "OlTabsContainer"); tabsContainer != nullptr) {
				for (const SettingsTabDescriptor& desc : kSettingsTabs) {
					const bool dirty =
						desc.canBeDirty && desc.dirtyLabel != nullptr && state_.HasTabChanges(desc.tab);
					const char* label = dirty ? desc.dirtyLabel : desc.label;
					SetTabPairState(nativeWidgets_, tabsContainer, desc.widgetBase, activeTab == desc.tab, label);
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

			const bool showFooter = activeTab == settings_ui::SettingsTab::General
			                        || activeTab == settings_ui::SettingsTab::Gameplay
			                        || activeTab == settings_ui::SettingsTab::Backup;
			if (void* footer = FindChild(nativeWidgets_, panel, "OlFooterBar"); footer != nullptr) {
				SetWidgetVisibleAndEnabled(nativeWidgets_, footer, showFooter);
				if (showFooter) {
					if (void* acceptBtn = FindChild(nativeWidgets_, footer, "OlAcceptButton"); acceptBtn != nullptr) {
						SetButtonEnabled(nativeWidgets_, acceptBtn, state_.IsAnyDirty());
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
				settings_ui::SyncExtensionsTabWidgets(nativeWidgets_, activeContainer, ctx);
				break;
			case settings_ui::SettingsTab::Backup:
				if (hasBackupSnapshot) {
					settings_ui::SyncBackupTabWidgets(nativeWidgets_, activeContainer, state_, backupSnapshot,
					                                  ResolveActiveSaveDirectory(), InActiveGame(),
					                                  [this]() { return InActiveGame(); });
				}
				break;
			case settings_ui::SettingsTab::About:
				settings_ui::SyncAboutTabWidgets(nativeWidgets_, activeContainer, ctx);
				break;
			}
		});
		if (ok && hasBackupSnapshot) {
			try {
				std::lock_guard<std::mutex> lock(backupMutex_);
				backupBrowser_ = std::move(backupSnapshot);
			} catch (...) {
			}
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
				if (state_.IsAnyDirty()) {
					ApplyChanges();
				}
				return;
			}
			if (actionKey == "Default") {
				state_.ResetTabToDefaults(panelState_.activeTab);
				state_.statusBanner.clear();
				state_.statusIsError = false;
				return;
			}
			if (actionKey == "Discard") {
				state_.DiscardAll();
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
			if (settings_ui::HandleExtensionsAction(ctx, actionKey)) {
				return;
			}
			if (settings_ui::HandleAboutAction(ctx, actionKey)) {
				return;
			}
			std::lock_guard<std::mutex> lock(backupMutex_);
			(void)settings_ui::HandleBackupAction(state_, backupBrowser_, ResolveActiveSaveDirectory(), InActiveGame(),
			                                      [this]() { return InActiveGame(); }, actionKey);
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

	NativeUiWidgetBindings nativeWidgets_;
	UiMessageFieldBinding  messageFields_;
	UiMessageSender        messageSender_;
	std::atomic<bool>      nativeWidgetFaulted_ {false};
	bool                   loggedUnboundMessageSender_ = false;
	bool                   openPanelSent_              = false;
	bool                   olPanelWasVisible_          = false;
	bool                   nativeChildrenHidden_       = false;
	std::atomic<bool>      uiDirty_ {true};
	RefreshModFn           refreshModSettings_ = nullptr;
	ActiveSaveDirFn        activeSaveDirFn_    = nullptr;

	std::filesystem::path openLoaderTomlPath_;
	std::filesystem::path gameRoot_;
	std::filesystem::path loaderRoot_;
	std::wstring          activeMod_;
	std::filesystem::path modConfigTomlPath_;
	ModInfoMetadata       modInfo_;

	settings_ui::SettingsDraftState        state_;
	settings_ui::BackupBrowserState        backupBrowser_;
	settings_ui::SettingsPanelStateMachine panelState_;
	std::atomic<bool>                      panelOpenAtomic_ {false};
	std::atomic<settings_ui::SettingsTab>  activeTabAtomic_ {settings_ui::SettingsTab::GameCreation};
	std::atomic<bool>                      pendingHotkeyToggle_ {false};
	std::atomic<bool>                      pendingCloseRequest_ {false};
	std::atomic<bool>                      pendingBackupRefresh_ {false};
	std::atomic<uint32_t>                  hotkeyVk_ {VK_F10};
	std::atomic<bool>                      showMultiplayerButton_ {true};
	std::atomic<bool>                      backupEnabled_ {false};
	std::atomic<uint32_t>                  backupMaxBackups_ {backup::kDefaultMaxBackups};
	std::atomic<bool>                      backupIncludeSharedStashes_ {true};
	std::mutex                             backupMutex_;
};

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
	                                                 context.host.attach(), context.lifecycleHub, context.log);
	if (!family->Start()) {
		context.log.Write(LogLevel::Error, "Settings UI could not subscribe to game events.");
		return nullptr;
	}
	return family;
}

}
