#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "panel_widget_game.h"

#include <openloader/core/core.h>
#include <openloader/core/core_event_hub.h>
#include <openloader/core/game_symbols.h>
#include <openloader/core/log.h>
#include <openloader/core/multiplayer_ui.h>
#include <openloader/core/service_family.h>
#include <openloader/core/settings_ui.h>
#include <openloader/core/startup_settings.h>
#include <openloader/runtime/runtime_services.h>
#include <openloader_internal/plugin_host.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>

namespace openloader::core {

namespace {

constexpr size_t kMaxVtableOffset = 0x1000;

using FindPanelFn     = void* (*)(void* root, const char* name);
using FindChildFn     = void* (*)(void* widget, const char* name);
using SetFlagFn       = void (*)(void* widget, bool value);
using RefreshModFn    = void (*)() noexcept;
using ActiveSaveDirFn = const char* (*)();

constexpr int kImGuiColText              = 0;
constexpr int kImGuiColBorder            = 5;
constexpr int kImGuiColButton            = 21;
constexpr int kImGuiColButtonHovered     = 22;
constexpr int kImGuiColButtonActive      = 23;
constexpr int kImGuiStyleVarWindowPadding = 1;
constexpr int kImGuiStyleVarItemSpacing   = 13;

struct NativeWidgetBinding {
	void**      rootUi         = nullptr;
	FindPanelFn findPanel      = nullptr;
	FindChildFn findChild      = nullptr;
	bool        hasVisible     = false;
	size_t      visibleOffset  = 0;
	bool        hasActive      = false;
	size_t      activeOffset   = 0;
	bool        hasRect        = false;
	size_t      rectOffset     = 0;
	bool        hasParent      = false;
	size_t      parentOffset   = 0;
	size_t      setVisibleSlot = 0;
	size_t      setEnabledSlot = 0;
};

struct NativeSettingsPanelRects {
	bool                          hasBackground = false;
	settings_ui::NativeWidgetRect background {};
	bool                          hasTabs       = false;
	settings_ui::NativeWidgetRect tabs {};
};

enum class NativeSettingsTarget : uint8_t {
	OptionsTabs,
	OnlineGameOptionsPanel,
};

struct SettingsTabDescriptor {
	settings_ui::SettingsTab tab;
	const char*              label;
	const char*              dirtyLabel;
	bool                     canBeDirty;
};

constexpr SettingsTabDescriptor kSettingsTabs[] = {
	{settings_ui::SettingsTab::GameCreation, "GAME CREATION##ol_tab_game_creation", nullptr, false},
	{settings_ui::SettingsTab::General, "GENERAL##ol_tab_general", "GENERAL *##ol_tab_general", true},
	{settings_ui::SettingsTab::Gameplay, "GAMEPLAY##ol_tab_gameplay", "GAMEPLAY *##ol_tab_gameplay", true},
	{settings_ui::SettingsTab::Extensions, "EXTENSIONS##ol_tab_extensions", nullptr, false},
	{settings_ui::SettingsTab::Backup, "BACKUP##ol_tab_backup", "BACKUP *##ol_tab_backup", true},
	{settings_ui::SettingsTab::About, "ABOUT##ol_tab_about", nullptr, false},
};

template <class T>
T ReadField(const void* object, size_t offset) noexcept {
	T value {};
	std::memcpy(&value, static_cast<const uint8_t*>(object) + offset, sizeof(value));
	return value;
}

void CallVirtualSetter(void* widget, size_t slotOffset, bool value) noexcept {
	if (widget == nullptr || slotOffset == 0) {
		return;
	}
	const auto vtable = ReadField<const uint8_t*>(widget, 0);
	if (vtable == nullptr) {
		return;
	}
	const auto setter = reinterpret_cast<SetFlagFn>(ReadField<void*>(vtable, slotOffset));
	if (setter != nullptr) {
		setter(widget, value);
	}
}

NativeWidgetBinding BindNativeWidgets(const GameSymbols& symbols) noexcept {
	NativeWidgetBinding binding;
	binding.rootUi    = static_cast<void**>(symbols.Var("game.var.root_ui"));
	binding.findPanel = symbols.Fn<FindPanelFn>("game.fn.ui_find_panel");
	binding.findChild = symbols.Fn<FindChildFn>("game.fn.widget_find_child");
	if (const auto off = symbols.Field("game.field.widget.visible")) {
		binding.hasVisible    = true;
		binding.visibleOffset = static_cast<size_t>(*off);
	}
	if (const auto off = symbols.Field("game.field.widget.active")) {
		binding.hasActive    = true;
		binding.activeOffset = static_cast<size_t>(*off);
	}
	if (const auto off = symbols.Field("game.field.widget.rect")) {
		binding.hasRect    = true;
		binding.rectOffset = static_cast<size_t>(*off);
	}
	if (const auto off = symbols.Field("game.field.widget.parent")) {
		binding.hasParent    = true;
		binding.parentOffset = static_cast<size_t>(*off);
	}
	if (const auto slot = symbols.Const("game.const.widget_vtable_set_visible");
	    slot && *slot != 0 && *slot <= kMaxVtableOffset) {
		binding.setVisibleSlot = static_cast<size_t>(*slot);
	}
	if (const auto slot = symbols.Const("game.const.widget_vtable_set_enabled");
	    slot && *slot != 0 && *slot <= kMaxVtableOffset) {
		binding.setEnabledSlot = static_cast<size_t>(*slot);
	}
	return binding;
}

bool IsPanelVisibleAndActiveUnchecked(const NativeWidgetBinding& binding, const char* name) noexcept {
	if (binding.rootUi == nullptr || binding.findPanel == nullptr || !binding.hasVisible || !binding.hasActive) {
		return false;
	}
	void* root = *binding.rootUi;
	if (root == nullptr) {
		return false;
	}
	const void* panel = binding.findPanel(root, name);
	if (panel == nullptr) {
		return false;
	}
	const uint8_t visible = ReadField<uint8_t>(panel, binding.visibleOffset);
	const uint8_t active  = ReadField<uint8_t>(panel, binding.activeOffset);
	return visible != 0 && active != 0;
}

// Structured-exception guard stays in a plain function with no C++ destructors.
bool TryIsPanelVisibleAndActive(const NativeWidgetBinding& binding, const char* name, bool& outVisibleActive) noexcept {
#ifdef _MSC_VER
	__try {
		outVisibleActive = IsPanelVisibleAndActiveUnchecked(binding, name);
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		outVisibleActive = false;
		return false;
	}
#else
	outVisibleActive = IsPanelVisibleAndActiveUnchecked(binding, name);
	return true;
#endif
}

bool AccumulateWidgetRectUnchecked(const NativeWidgetBinding& binding, void* root, void* widget,
                                   settings_ui::NativeWidgetRect& outRect) noexcept {
	if (widget == nullptr || !binding.hasRect) {
		return false;
	}
	settings_ui::NativeWidgetRect acc = ReadField<settings_ui::NativeWidgetRect>(widget, binding.rectOffset);
	if (acc.width <= 0 || acc.height <= 0) {
		return false;
	}
	if (binding.hasParent) {
		void* parent = ReadField<void*>(widget, binding.parentOffset);
		for (int depth = 0; parent != nullptr && parent != root && depth < 32; ++depth) {
			const auto pr = ReadField<settings_ui::NativeWidgetRect>(parent, binding.rectOffset);
			acc.x += pr.x;
			acc.y += pr.y;
			void* nextParent = ReadField<void*>(parent, binding.parentOffset);
			if (nextParent == parent) {
				break;
			}
			parent = nextParent;
		}
	}
	outRect = acc;
	return true;
}

void ReadSettingsPanelRectsUnchecked(const NativeWidgetBinding& binding, NativeSettingsPanelRects& out) noexcept {
	out = {};
	if (binding.rootUi == nullptr || binding.findPanel == nullptr || binding.findChild == nullptr || !binding.hasRect) {
		return;
	}
	void* root = *binding.rootUi;
	if (root == nullptr) {
		return;
	}
	void* settingsPanel = binding.findPanel(root, "OnlineGameSettingsPanel");
	if (settingsPanel == nullptr) {
		return;
	}
	if (void* settingsBg = binding.findChild(settingsPanel, "SettingsBackground"); settingsBg != nullptr) {
		out.hasBackground = AccumulateWidgetRectUnchecked(binding, root, settingsBg, out.background);
	}
	if (void* optionsTabs = binding.findChild(settingsPanel, "OptionsTabs"); optionsTabs != nullptr) {
		out.hasTabs = AccumulateWidgetRectUnchecked(binding, root, optionsTabs, out.tabs);
	}
}

bool TryReadSettingsPanelRects(const NativeWidgetBinding& binding, NativeSettingsPanelRects& out) noexcept {
#ifdef _MSC_VER
	__try {
		ReadSettingsPanelRectsUnchecked(binding, out);
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		out = {};
		return false;
	}
#else
	ReadSettingsPanelRectsUnchecked(binding, out);
	return true;
#endif
}

void SetWidgetVisibleAndEnabledUnchecked(const NativeWidgetBinding& binding, void* widget, bool show) noexcept {
	if (widget == nullptr) {
		return;
	}
	if (binding.setVisibleSlot != 0) {
		if (show || !binding.hasVisible || ReadField<uint8_t>(widget, binding.visibleOffset) != 0) {
			CallVirtualSetter(widget, binding.setVisibleSlot, show);
		}
	}
	if (binding.setEnabledSlot != 0) {
		if (show || !binding.hasActive || ReadField<uint8_t>(widget, binding.activeOffset) != 0) {
			CallVirtualSetter(widget, binding.setEnabledSlot, show);
		}
	}
}

void SetNativeSettingsChildUnchecked(const NativeWidgetBinding& binding, NativeSettingsTarget target, bool show) noexcept {
	if (binding.rootUi == nullptr || binding.findPanel == nullptr || binding.findChild == nullptr) {
		return;
	}
	void* root = *binding.rootUi;
	if (root == nullptr) {
		return;
	}
	void* settingsPanel = binding.findPanel(root, "OnlineGameSettingsPanel");
	if (settingsPanel == nullptr) {
		return;
	}
	void* widget = nullptr;
	if (target == NativeSettingsTarget::OptionsTabs) {
		widget = binding.findChild(settingsPanel, "OptionsTabs");
	} else {
		widget = binding.findChild(settingsPanel, "OnlineGameOptionsPanel");
		if (widget == nullptr) {
			if (void* settingsBg = binding.findChild(settingsPanel, "SettingsBackground"); settingsBg != nullptr) {
				widget = binding.findChild(settingsBg, "OnlineGameOptionsPanel");
			}
		}
	}
	SetWidgetVisibleAndEnabledUnchecked(binding, widget, show);
}

bool TrySetNativeSettingsChild(const NativeWidgetBinding& binding, NativeSettingsTarget target, bool show) noexcept {
#ifdef _MSC_VER
	__try {
		SetNativeSettingsChildUnchecked(binding, target, show);
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
#else
	SetNativeSettingsChildUnchecked(binding, target, show);
	return true;
#endif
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

void PushColorIfAvailable(const settings_ui::SettingsUiImGui& ui, int& count, int idx,
                          settings_ui::UiColor32 col) noexcept {
	if (ui.popStyleColor == nullptr) {
		return;
	}
	if (ui.pushStyleColorU32 != nullptr) {
		ui.pushStyleColorU32(idx, col);
		++count;
	} else if (ui.pushStyleColorVec4 != nullptr) {
		const settings_ui::UiVec4 vec = settings_ui::Color32ToVec4(col);
		ui.pushStyleColorVec4(idx, &vec);
		++count;
	}
}

void PopColorsIfAny(const settings_ui::SettingsUiImGui& ui, int count) noexcept {
	if (count > 0 && ui.popStyleColor != nullptr) {
		ui.popStyleColor(count);
	}
}

class SettingsUiFamily;

std::atomic<SettingsUiFamily*> g_activeSettingsUi {nullptr};

class SettingsUiFamily final : public ServiceFamily, public internal::GameEventSink, public internal::LifecycleSink {
public:
	SettingsUiFamily(Core& core, CoreEventHub& events, const GameSymbols& symbols, const HostSettings& initialSettings,
	                 const internal::AttachSnapshot& attach, internal::LifecycleHub& lifecycleHub, LogSink& log,
	                 settings_ui::SettingsUiImGui ui)
		: core_(core),
		  events_(events),
		  initialSettings_(initialSettings),
		  lifecycleHub_(&lifecycleHub),
		  log_(log),
		  ui_(ui),
		  nativeWidgets_(BindNativeWidgets(symbols)),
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
		if (IsPanelVisibleAndActive("CharacterDifficultyModal")
		    || IsPanelVisibleAndActive("ConfirmationModal")) {
			return false;
		}
		return IsPanelVisibleAndActive("CharacterSelectPanel") || IsPanelVisibleAndActive("MainMenuPanel")
		       || IsPanelVisibleAndActive("MainMenuButtonRibbon") || IsPanelVisibleAndActive("OnlineGameSettingsPanel");
	}

	bool Start() {
		if (!events_.Subscribe(*this)) {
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
		if (panelState_.nativeOptionsHidden) {
			SetNativeSettingsChild(NativeSettingsTarget::OnlineGameOptionsPanel, true);
			panelState_.nativeOptionsHidden = false;
		}
		if (panelState_.nativeTabsHidden) {
			SetNativeSettingsChild(NativeSettingsTarget::OptionsTabs, true);
			panelState_.nativeTabsHidden = false;
		}
		panelOpenAtomic_.store(false, std::memory_order_release);
		activeTabAtomic_.store(settings_ui::SettingsTab::GameCreation, std::memory_order_release);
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

	void onShutdown() noexcept override {}

	void onOverlayFrame() noexcept override {
		if (!ui_.IsContextValid()) {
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
		}
		if (actions.hideNativeTabs) {
			SetNativeSettingsChild(NativeSettingsTarget::OptionsTabs, false);
		} else if (actions.restoreNativeTabs) {
			SetNativeSettingsChild(NativeSettingsTarget::OptionsTabs, true);
		}
		if (actions.hideNativeOptions) {
			SetNativeSettingsChild(NativeSettingsTarget::OnlineGameOptionsPanel, false);
		} else if (actions.restoreNativeOptions) {
			SetNativeSettingsChild(NativeSettingsTarget::OnlineGameOptionsPanel, true);
		}

		if (!actions.renderTabStrip && !actions.renderContentPane) {
			return;
		}
		RenderUnifiedSettingsPanel(actions);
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

	void SyncPanelStateAtomics() noexcept {
		panelOpenAtomic_.store(panelState_.panelWasOpen, std::memory_order_release);
		activeTabAtomic_.store(panelState_.activeTab, std::memory_order_release);
	}

	bool SendUiMessage(const char* target, const char* command, const char* text) noexcept {
		if (!messageSender_.IsBound()) {
			if (!loggedUnboundMessageSender_) {
				loggedUnboundMessageSender_ = true;
				log_.Write(LogLevel::Warn,
				           "Settings UI cannot toggle OnlineGameSettingsPanel: UI message sender symbols are not bound.");
			}
			return false;
		}
		return messageSender_.Send(target, command, text);
	}

	[[nodiscard]] bool IsPanelVisibleAndActive(const char* name) noexcept {
		if (nativeWidgetFaulted_.load(std::memory_order_acquire)) {
			return false;
		}
		bool visibleActive = false;
		if (!TryIsPanelVisibleAndActive(nativeWidgets_, name, visibleActive)) {
			LatchNativeWidgetFault();
			return false;
		}
		return visibleActive;
	}

	void SetNativeSettingsChild(NativeSettingsTarget target, bool show) noexcept {
		if (nativeWidgetFaulted_.load(std::memory_order_acquire)) {
			return;
		}
		if (!TrySetNativeSettingsChild(nativeWidgets_, target, show)) {
			LatchNativeWidgetFault();
		}
	}

	[[nodiscard]] bool ReadSettingsPanelRects(NativeSettingsPanelRects& out) noexcept {
		out = {};
		if (nativeWidgetFaulted_.load(std::memory_order_acquire)) {
			return false;
		}
		if (!TryReadSettingsPanelRects(nativeWidgets_, out)) {
			LatchNativeWidgetFault();
			return false;
		}
		return true;
	}

	[[nodiscard]] bool InActiveGame() const noexcept {
		const runtime::RuntimeServices* rt = runtime::ActiveRuntimeServices();
		return rt != nullptr && rt->lifecycle.InActiveGame();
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
			state_.statusIsError        = false;
			backupBrowser_.needsRefresh = true;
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

	void RenderTabButton(const char* label, settings_ui::SettingsTab tab, bool first) noexcept {
		if (!first) {
			ui_.SameLine(0.0f, 6.0f);
		}
		const bool active       = panelState_.activeTab == tab;
		int        pushedColors = 0;
		if (active) {
			PushColorIfAvailable(ui_, pushedColors, kImGuiColButton, settings_ui::kColBgControlActive);
			PushColorIfAvailable(ui_, pushedColors, kImGuiColButtonHovered, settings_ui::kColBgControlActive);
			PushColorIfAvailable(ui_, pushedColors, kImGuiColButtonActive, settings_ui::kColBgControlActive);
			PushColorIfAvailable(ui_, pushedColors, kImGuiColBorder, settings_ui::kColAccentGold);
			PushColorIfAvailable(ui_, pushedColors, kImGuiColText, settings_ui::kColAccentGold);
		} else {
			PushColorIfAvailable(ui_, pushedColors, kImGuiColButton, settings_ui::kColBgSurface);
			PushColorIfAvailable(ui_, pushedColors, kImGuiColText, settings_ui::kColTextMuted);
		}
		if (ui_.button(label)) {
			panelState_.SelectTab(tab);
			SyncPanelStateAtomics();
		}
		PopColorsIfAny(ui_, pushedColors);
	}

	void RenderTabStrip(settings_ui::ScreenRect stripRect) noexcept {
		if (!stripRect.Valid()) {
			return;
		}
		int pushedVars = 0;
		if (ui_.popStyleVar != nullptr && ui_.pushStyleVarVec2 != nullptr) {
			const settings_ui::UiVec2 pad {8.0f, 4.0f};
			const settings_ui::UiVec2 spacing {6.0f, 0.0f};
			ui_.pushStyleVarVec2(kImGuiStyleVarWindowPadding, &pad);
			ui_.pushStyleVarVec2(kImGuiStyleVarItemSpacing, &spacing);
			pushedVars = 2;
		}

		const settings_ui::UiVec2 pos {stripRect.x, stripRect.y};
		const settings_ui::UiVec2 size {stripRect.width, stripRect.height};
		const settings_ui::UiVec2 pivot {0.0f, 0.0f};
		ui_.setNextWindowPos(&pos, settings_ui::kImGuiCondAlways, &pivot);
		ui_.setNextWindowSize(&size, settings_ui::kImGuiCondAlways);

		constexpr int kTabStripFlags = settings_ui::kImGuiWindowFlagsNoTitleBar | settings_ui::kImGuiWindowFlagsNoResize
		                               | settings_ui::kImGuiWindowFlagsNoMove | settings_ui::kImGuiWindowFlagsNoScrollbar
		                               | settings_ui::kImGuiWindowFlagsNoScrollWithMouse
		                               | settings_ui::kImGuiWindowFlagsNoCollapse
		                               | settings_ui::kImGuiWindowFlagsNoSavedSettings
		                               | settings_ui::kImGuiWindowFlagsNoFocusOnAppearing;

		if (ui_.begin("##ol_settings_tabs", nullptr, kTabStripFlags)) {
			bool first = true;
			for (const SettingsTabDescriptor& desc : kSettingsTabs) {
				const bool  dirty = desc.canBeDirty && desc.dirtyLabel != nullptr && state_.HasTabChanges(desc.tab);
				const char* label = dirty ? desc.dirtyLabel : desc.label;
				RenderTabButton(label, desc.tab, first);
				first = false;
			}
		}
		ui_.end();

		if (pushedVars > 0 && ui_.popStyleVar != nullptr) {
			ui_.popStyleVar(pushedVars);
		}
	}

	void RenderContentPane(settings_ui::ScreenRect contentRect) noexcept {
		if (!contentRect.Valid()) {
			return;
		}
		const settings_ui::UiVec2 pos {contentRect.x, contentRect.y};
		const settings_ui::UiVec2 size {contentRect.width, contentRect.height};
		const settings_ui::UiVec2 pivot {0.0f, 0.0f};
		ui_.setNextWindowPos(&pos, settings_ui::kImGuiCondAlways, &pivot);
		ui_.setNextWindowSize(&size, settings_ui::kImGuiCondAlways);

		constexpr int kContentFlags = settings_ui::kImGuiWindowFlagsNoTitleBar | settings_ui::kImGuiWindowFlagsNoResize
		                              | settings_ui::kImGuiWindowFlagsNoMove | settings_ui::kImGuiWindowFlagsNoScrollbar
		                              | settings_ui::kImGuiWindowFlagsNoScrollWithMouse
		                              | settings_ui::kImGuiWindowFlagsNoCollapse
		                              | settings_ui::kImGuiWindowFlagsNoSavedSettings;

		if (ui_.begin("##ol_settings_content", nullptr, kContentFlags)) {
			const settings_ui::SettingsTab activeTab  = panelState_.activeTab;
			const bool                     showFooter = activeTab == settings_ui::SettingsTab::General
			                        || activeTab == settings_ui::SettingsTab::Gameplay
			                        || activeTab == settings_ui::SettingsTab::Backup;
			float footerReserve = 4.0f;
			if (state_.restartRequiredBanner) {
				footerReserve += 26.0f;
			}
			if (!state_.statusBanner.empty()) {
				footerReserve += 26.0f;
			}
			if (showFooter) {
				footerReserve += 42.0f;
			}

			const settings_ui::UiVec2 avail      = ui_.GetContentRegionAvail();
			const float               bodyHeight = avail.y > 0.0f
			                                           ? (std::max)(80.0f, avail.y - footerReserve)
			                                           : (std::max)(80.0f, contentRect.height - 40.0f - footerReserve);
			const settings_ui::UiVec2 childSize {0.0f, bodyHeight};
			if (ui_.beginChild("##ol_settings_body", &childSize, false, 0)) {
				const settings_ui::SettingsUiRuntimeContext ctx {
					core_,      initialSettings_, openLoaderTomlPath_, gameRoot_,          loaderRoot_,
					activeMod_, modConfigTomlPath_, modInfo_,          refreshModSettings_,
				};
				switch (activeTab) {
				case settings_ui::SettingsTab::GameCreation:
					break;
				case settings_ui::SettingsTab::General:
					settings_ui::RenderGeneralTab(ui_, state_, ctx);
					break;
				case settings_ui::SettingsTab::Gameplay:
					settings_ui::RenderGameplayTab(ui_, state_, ctx);
					break;
				case settings_ui::SettingsTab::Extensions:
					settings_ui::RenderExtensionsTab(ui_, ctx);
					break;
				case settings_ui::SettingsTab::Backup:
					try {
						std::lock_guard<std::mutex> lock(backupMutex_);
						if (pendingBackupRefresh_.exchange(false, std::memory_order_acq_rel)) {
							backupBrowser_.needsRefresh = true;
						}
						settings_ui::RenderBackupTab(ui_, state_, backupBrowser_, ResolveActiveSaveDirectory(),
						                             InActiveGame(), [this]() { return InActiveGame(); });
					} catch (...) {
					}
					break;
				case settings_ui::SettingsTab::About:
					settings_ui::RenderAboutTab(ui_, ctx);
					break;
				}
			}
			ui_.endChild();

			if (state_.restartRequiredBanner) {
				if (ui_.textColored != nullptr) {
					ui_.TextColoredUnformatted(settings_ui::Color32ToVec4(settings_ui::kColStatusWarn),
					                           "Some changes require restarting D2R to take effect.");
				} else {
					ui_.TextUnformatted("Some changes require restarting D2R to take effect.");
				}
			}
			if (!state_.statusBanner.empty()) {
				const settings_ui::UiColor32 col = state_.statusIsError ? settings_ui::kColStatusDanger
				                                                        : settings_ui::kColStatusOk;
				if (ui_.textColored != nullptr) {
					ui_.TextColoredUnformatted(settings_ui::Color32ToVec4(col), state_.statusBanner.c_str());
				} else {
					ui_.TextUnformatted(state_.statusBanner.c_str());
				}
			}

			if (showFooter) {
				ui_.separator();
				if (ui_.textColored != nullptr) {
					ui_.TextColoredUnformatted(settings_ui::Color32ToVec4(settings_ui::kColTextMuted),
					                           "* Requires restarting D2R.");
				} else {
					ui_.TextUnformatted("* Requires restarting D2R.");
				}

				const float buttonsStartX = (std::max)(220.0f, contentRect.width - 244.0f);
				ui_.SameLine(buttonsStartX, 0.0f);

				const bool dirty       = state_.IsAnyDirty();
				int        applyColors = 0;
				if (dirty) {
					PushColorIfAvailable(ui_, applyColors, kImGuiColButton, settings_ui::kColAccentGoldDim);
					PushColorIfAvailable(ui_, applyColors, kImGuiColButtonHovered, settings_ui::kColAccentGold);
					PushColorIfAvailable(ui_, applyColors, kImGuiColButtonActive, settings_ui::kColBorderAccent);
					PushColorIfAvailable(ui_, applyColors, kImGuiColBorder, settings_ui::kColAccentGold);
					PushColorIfAvailable(ui_, applyColors, kImGuiColText, settings_ui::kColBgModal);
				} else {
					PushColorIfAvailable(ui_, applyColors, kImGuiColButton, settings_ui::kColBgSurface);
					PushColorIfAvailable(ui_, applyColors, kImGuiColButtonHovered, settings_ui::kColBgSurface);
					PushColorIfAvailable(ui_, applyColors, kImGuiColButtonActive, settings_ui::kColBgSurface);
					PushColorIfAvailable(ui_, applyColors, kImGuiColText, settings_ui::kColTextDisabled);
				}
				if (ui_.button("Apply##ol_apply") && dirty) {
					ApplyChanges();
				}
				PopColorsIfAny(ui_, applyColors);

				ui_.SameLine(0.0f, 8.0f);
				if (ui_.button("Default##ol_default")) {
					state_.ResetTabToDefaults(activeTab);
					state_.statusBanner.clear();
					state_.statusIsError = false;
				}
				ui_.SameLine(0.0f, 8.0f);
				if (ui_.button("Discard##ol_discard")) {
					state_.DiscardAll();
				}
			}
		}
		ui_.end();
	}

	void RenderUnifiedSettingsPanel(const settings_ui::SettingsPanelFrameActions& actions) noexcept {
		const settings_ui::UiVec2 display = ui_.GetDisplaySize();
		if (display.x <= 1.0f || display.y <= 1.0f) {
			return;
		}
		NativeSettingsPanelRects nativeRects;
		if (!ReadSettingsPanelRects(nativeRects)) {
			return;
		}

		const settings_ui::ScreenRect bgRect =
			nativeRects.hasBackground
				? settings_ui::ClampScreenRectToDisplay(
					  settings_ui::ConvertD2rWidgetRectToScreen(nativeRects.background, display), display)
				: settings_ui::ScreenRect {};
		const settings_ui::ScreenRect tabsRect =
			nativeRects.hasTabs
				? settings_ui::ClampScreenRectToDisplay(
					  settings_ui::ConvertD2rWidgetRectToScreen(nativeRects.tabs, display), display)
				: settings_ui::ScreenRect {};
		if (!bgRect.Valid() && !tabsRect.Valid()) {
			return;
		}

		const float                   scale = display.y / 1080.0f;
		const settings_ui::ThemeScope theme = settings_ui::PushOpenLoaderTheme(ui_);

		if (actions.renderTabStrip) {
			settings_ui::ScreenRect stripRect {};
			const float             minHeight = (std::max)(28.0f, 34.0f * scale);
			if (tabsRect.Valid() && bgRect.Valid()) {
				const float x0 = (std::min)(tabsRect.x, bgRect.x);
				const float x1 = (std::max)(tabsRect.Right(), bgRect.Right());
				const float h  = (std::max)(tabsRect.height, minHeight);
				stripRect      = settings_ui::ClampScreenRectToDisplay({x0, tabsRect.y, x1 - x0, h}, display);
			} else if (tabsRect.Valid()) {
				const float h = (std::max)(tabsRect.height, minHeight);
				stripRect     = settings_ui::ClampScreenRectToDisplay({tabsRect.x, tabsRect.y, tabsRect.width, h}, display);
			} else if (bgRect.Valid()) {
				const float y = (std::max)(4.0f, bgRect.y - minHeight - 4.0f);
				stripRect     = settings_ui::ClampScreenRectToDisplay({bgRect.x, y, bgRect.width, minHeight}, display);
			}
			RenderTabStrip(stripRect);
		}

		if (actions.renderContentPane && settings_ui::IsOpenLoaderTab(panelState_.activeTab) && bgRect.Valid()) {
			const float                   inset = std::clamp(12.0f * scale, 6.0f, 16.0f);
			const settings_ui::ScreenRect contentRect {
				bgRect.x + inset,
				bgRect.y + inset,
				bgRect.width - 2.0f * inset,
				bgRect.height - 2.0f * inset,
			};
			RenderContentPane(contentRect);
		}

		settings_ui::PopOpenLoaderTheme(ui_, theme);
	}

	Core&                        core_;
	CoreEventHub&                events_;
	HostSettings                 initialSettings_;
	internal::LifecycleHub*      lifecycleHub_        = nullptr;
	bool                         eventsSubscribed_    = false;
	bool                         lifecycleSubscribed_ = false;
	LogSink&                     log_;
	settings_ui::SettingsUiImGui ui_;

	NativeWidgetBinding nativeWidgets_;
	UiMessageSender     messageSender_;
	std::atomic<bool>   nativeWidgetFaulted_ {false};
	bool                loggedUnboundMessageSender_ = false;
	RefreshModFn        refreshModSettings_         = nullptr;
	ActiveSaveDirFn     activeSaveDirFn_            = nullptr;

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
	settings_ui::SettingsUiImGui ui;
	if (!ui.Resolve(*context.symbols)) {
		context.log.Write(LogLevel::Warn, "Settings UI not enabled: required ImGui symbols are not bound.");
		return nullptr;
	}
	const HostSettings  defaults;
	const HostSettings& settings = context.settings != nullptr ? *context.settings : defaults;
	auto family = std::make_unique<SettingsUiFamily>(context.core, *context.events, *context.symbols, settings,
	                                                 context.host.attach(), context.lifecycleHub, context.log, ui);
	if (!family->Start()) {
		context.log.Write(LogLevel::Error, "Settings UI could not subscribe to game events.");
		return nullptr;
	}
	return family;
}

}
