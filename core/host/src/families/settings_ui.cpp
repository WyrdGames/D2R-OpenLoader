#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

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
#include <cstdint>
#include <cstring>
#include <exception>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace openloader::core {

namespace {

using FindPanelFn     = void* (*)(void* root, const char* name);
using RefreshModFn    = void (*)() noexcept;
using ActiveSaveDirFn = const char* (*)();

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

constexpr int kImGuiColText                 = 0;
constexpr int kImGuiColWindowBg             = 2;
constexpr int kImGuiColBorder               = 5;
constexpr int kImGuiColButton               = 21;
constexpr int kImGuiColButtonHovered        = 22;
constexpr int kImGuiColButtonActive         = 23;
constexpr int kImGuiStyleVarWindowRounding  = 2;
constexpr int kImGuiStyleVarWindowBorderSize = 3;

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

std::atomic<const SettingsUiFamily*> g_activeSettingsUi {nullptr};

class SettingsUiFamily final : public ServiceFamily, public internal::GameEventSink, public internal::LifecycleSink {
public:
	SettingsUiFamily(Core& core, CoreEventHub& events, const GameSymbols& symbols, const HostSettings& initialSettings,
	                 const internal::AttachSnapshot& attach, internal::LifecycleHub& lifecycleHub, LogSink& log,
	                 settings_ui::SettingsUiImGui ui)
		: core_(core),
		  events_(events),
		  symbols_(symbols),
		  initialSettings_(initialSettings),
		  lifecycleHub_(&lifecycleHub),
		  log_(log),
		  ui_(ui),
		  rootUiVar_(static_cast<void**>(symbols.Var("game.var.root_ui"))),
		  findPanel_(symbols.Fn<FindPanelFn>("game.fn.ui_find_panel")),
		  widgetVisibleOffset_(symbols.Field("game.field.widget.visible")),
		  widgetActiveOffset_(symbols.Field("game.field.widget.active")),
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
		const SettingsUiFamily* expected = this;
		g_activeSettingsUi.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
	}

	[[nodiscard]] bool ShowMultiplayerButton() const noexcept {
		return showMultiplayerButton_.load(std::memory_order_acquire);
	}

	[[nodiscard]] bool IsOpen() const noexcept { return modalOpen_.load(std::memory_order_acquire); }

	[[nodiscard]] bool IsCharacterSelectVisible() const noexcept {
		if (InActiveGame()) {
			return false;
		}
		if (rootUiVar_ == nullptr || *rootUiVar_ == nullptr || findPanel_ == nullptr || !widgetVisibleOffset_
		    || !widgetActiveOffset_) {
			return false;
		}
		void* root = *rootUiVar_;
		if (IsPanelVisibleAndActive(root, "CharacterDifficultyModal")
		    || IsPanelVisibleAndActive(root, "ConfirmationModal")) {
			return false;
		}
		return IsPanelVisibleAndActive(root, "CharacterSelectPanel") || IsPanelVisibleAndActive(root, "MainMenuPanel")
		       || IsPanelVisibleAndActive(root, "MainMenuButtonRibbon");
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
		if (!IsCharacterSelectVisible()) {
			modalOpen_.store(false, std::memory_order_relaxed);
			pendingReload_.store(false, std::memory_order_relaxed);
			return;
		}

		const bool wasOpen = modalOpen_.load(std::memory_order_acquire);
		if (!multiplayer_ui::IsMultiplayerUiOpen()
		    && settings_ui::RenderCharSelectGearButton(ui_, symbols_, wasOpen)) {
			if (wasOpen) {
				modalOpen_.store(false, std::memory_order_release);
			} else {
				ReloadDraftsFromDisk();
				pendingReload_.store(false, std::memory_order_release);
				modalOpen_.store(true, std::memory_order_release);
			}
		}

		if (!modalOpen_.load(std::memory_order_acquire)) {
			return;
		}
		if (pendingReload_.exchange(false, std::memory_order_acq_rel)) {
			ReloadDraftsFromDisk();
		}

		RenderModal();
	}

	bool onKeyEvent(uint32_t virtualKey, bool down) noexcept override {
		if (!IsCharacterSelectVisible()) {
			modalOpen_.store(false, std::memory_order_relaxed);
			pendingReload_.store(false, std::memory_order_relaxed);
			return false;
		}
		if (multiplayer_ui::IsMultiplayerUiOpen()) {
			return false;
		}
		const uint32_t hotkey = hotkeyVk_.load(std::memory_order_relaxed);
		if (down && virtualKey == hotkey) {
			const bool nextOpen = !modalOpen_.load(std::memory_order_acquire);
			if (nextOpen) {
				pendingReload_.store(true, std::memory_order_release);
			}
			modalOpen_.store(nextOpen, std::memory_order_release);
			return true;
		}
		if (modalOpen_.load(std::memory_order_acquire)) {
			if (down && virtualKey == VK_ESCAPE) {
				modalOpen_.store(false, std::memory_order_release);
				return true;
			}
			return true;
		}
		return false;
	}

private:
	[[nodiscard]] bool IsPanelVisibleAndActive(void* root, const char* name) const noexcept {
		const void* panel = findPanel_(root, name);
		if (panel == nullptr) {
			return false;
		}
		uint8_t visible = 0;
		uint8_t active  = 0;
		std::memcpy(&visible, static_cast<const uint8_t*>(panel) + *widgetVisibleOffset_, sizeof(visible));
		std::memcpy(&active, static_cast<const uint8_t*>(panel) + *widgetActiveOffset_, sizeof(active));
		return visible != 0 && active != 0;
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

			bool anyRestartRequired = false;
			const auto loaderEdits = state_.BuildLoaderEdits();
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
					state_.loaderDraft.logLevel != state_.loaderCommitted.logLevel ||
					state_.loaderDraft.noDialogs != state_.loaderCommitted.noDialogs ||
					state_.loaderDraft.crashDumps != state_.loaderCommitted.crashDumps ||
					state_.loaderDraft.allowGlobalExtensions != state_.loaderCommitted.allowGlobalExtensions ||
					state_.loaderDraft.allowModExtensions != state_.loaderCommitted.allowModExtensions ||
					state_.loaderDraft.defaultFaultPolicy != state_.loaderCommitted.defaultFaultPolicy ||
					state_.loaderDraft.diagnosticsProbes != state_.loaderCommitted.diagnosticsProbes;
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
				const bool modRestart = state_.modDraft.addSharedTabs != state_.modCommitted.addSharedTabs ||
				                        state_.modDraft.saveFormatMode != state_.modCommitted.saveFormatMode;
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

	void RenderScrim(settings_ui::UiVec2 display) const noexcept {
		int pushedColors = 0;
		int pushedVars   = 0;
		PushColorIfAvailable(ui_, pushedColors, kImGuiColWindowBg, settings_ui::kColScrim);
		if (ui_.popStyleVar != nullptr && ui_.pushStyleVarFloat != nullptr) {
			ui_.pushStyleVarFloat(kImGuiStyleVarWindowRounding, 0.0f);
			ui_.pushStyleVarFloat(kImGuiStyleVarWindowBorderSize, 0.0f);
			pushedVars = 2;
		}

		const settings_ui::UiVec2 origin {0.0f, 0.0f};
		ui_.setNextWindowPos(&origin, settings_ui::kImGuiCondAlways, &origin);
		ui_.setNextWindowSize(&display, settings_ui::kImGuiCondAlways);

		constexpr int kScrimFlags = settings_ui::kImGuiWindowFlagsNoTitleBar | settings_ui::kImGuiWindowFlagsNoResize
		                            | settings_ui::kImGuiWindowFlagsNoMove | settings_ui::kImGuiWindowFlagsNoScrollbar
		                            | settings_ui::kImGuiWindowFlagsNoScrollWithMouse
		                            | settings_ui::kImGuiWindowFlagsNoCollapse
		                            | settings_ui::kImGuiWindowFlagsNoSavedSettings
		                            | settings_ui::kImGuiWindowFlagsNoBringToFrontOnFocus;
		(void)ui_.begin("##ol_settings_scrim", nullptr, kScrimFlags);
		ui_.end();

		if (pushedVars > 0 && ui_.popStyleVar != nullptr) {
			ui_.popStyleVar(pushedVars);
		}
		PopColorsIfAny(ui_, pushedColors);
	}

	void RenderTabButton(const char* label, settings_ui::SettingsTab tab, bool first) noexcept {
		if (!first) {
			ui_.SameLine(0.0f, 8.0f);
		}
		const bool active       = activeTab_ == tab;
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
			activeTab_ = tab;
		}
		PopColorsIfAny(ui_, pushedColors);
	}

	void RenderModal() noexcept {
		const settings_ui::UiVec2 display = ui_.GetDisplaySize();
		if (display.x <= 1.0f || display.y <= 1.0f) {
			return;
		}

		const settings_ui::ThemeScope theme = settings_ui::PushOpenLoaderTheme(ui_);
		RenderScrim(display);

		const float maxW   = (std::max)(320.0f, display.x - 16.0f);
		const float maxH   = (std::max)(240.0f, display.y - 16.0f);
		const float modalW = (std::min)(maxW, std::clamp(display.x * 0.56f, 680.0f, 920.0f));
		const float modalH = (std::min)(maxH, std::clamp(display.y * 0.74f, 520.0f, 760.0f));

		const settings_ui::UiVec2 center {display.x * 0.5f, display.y * 0.5f};
		const settings_ui::UiVec2 pivot {0.5f, 0.5f};
		const settings_ui::UiVec2 modalSize {modalW, modalH};
		ui_.setNextWindowPos(&center, settings_ui::kImGuiCondAlways, &pivot);
		ui_.setNextWindowSize(&modalSize, settings_ui::kImGuiCondAlways);

		constexpr int kModalFlags = settings_ui::kImGuiWindowFlagsNoTitleBar | settings_ui::kImGuiWindowFlagsNoResize
		                            | settings_ui::kImGuiWindowFlagsNoMove | settings_ui::kImGuiWindowFlagsNoScrollbar
		                            | settings_ui::kImGuiWindowFlagsNoScrollWithMouse
		                            | settings_ui::kImGuiWindowFlagsNoCollapse
		                            | settings_ui::kImGuiWindowFlagsNoSavedSettings;

		if (ui_.begin("##ol_settings_modal", nullptr, kModalFlags)) {
			if (ui_.textColored != nullptr) {
				ui_.TextColoredUnformatted(settings_ui::Color32ToVec4(settings_ui::kColAccentGold),
				                           "OpenLoader Settings");
			} else {
				ui_.TextUnformatted("OpenLoader Settings");
			}
			ui_.SameLine((std::max)(120.0f, modalW - 50.0f), 0.0f);
			if (ui_.button("X##ol_settings_close")) {
				modalOpen_.store(false, std::memory_order_release);
			}
			ui_.separator();

			RenderTabButton(state_.IsGeneralDirty() ? "General *##ol_tab_general" : "General##ol_tab_general",
			                settings_ui::SettingsTab::General, true);
			RenderTabButton(state_.IsGameplayDirty() ? "Gameplay *##ol_tab_gameplay" : "Gameplay##ol_tab_gameplay",
			                settings_ui::SettingsTab::Gameplay, false);
			RenderTabButton("Extensions##ol_tab_extensions", settings_ui::SettingsTab::Extensions, false);
			RenderTabButton(state_.HasTabChanges(settings_ui::SettingsTab::Backup) ? "Backup *##ol_tab_backup"
			                                                                       : "Backup##ol_tab_backup",
			                settings_ui::SettingsTab::Backup, false);
			RenderTabButton("About##ol_tab_about", settings_ui::SettingsTab::About, false);
			ui_.separator();

			const bool showFooter = activeTab_ == settings_ui::SettingsTab::General
			                        || activeTab_ == settings_ui::SettingsTab::Gameplay
			                        || activeTab_ == settings_ui::SettingsTab::Backup;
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
			const float               bodyHeight = avail.y > 0.0f ? (std::max)(120.0f, avail.y - footerReserve)
			                                                      : (std::max)(120.0f, modalH - 120.0f - footerReserve);
			const settings_ui::UiVec2 childSize {0.0f, bodyHeight};
			if (ui_.beginChild("##ol_settings_body", &childSize, false, 0)) {
				const settings_ui::SettingsUiRuntimeContext ctx {
					core_,      initialSettings_, openLoaderTomlPath_, gameRoot_,          loaderRoot_,
					activeMod_, modConfigTomlPath_, modInfo_,          refreshModSettings_,
				};
				switch (activeTab_) {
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

				const float buttonsStartX = (std::max)(220.0f, modalW - 244.0f);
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
					state_.ResetTabToDefaults(activeTab_);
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

		settings_ui::PopOpenLoaderTheme(ui_, theme);
	}

	Core&                        core_;
	CoreEventHub&                events_;
	const GameSymbols&           symbols_;
	HostSettings                 initialSettings_;
	internal::LifecycleHub*      lifecycleHub_        = nullptr;
	bool                         eventsSubscribed_    = false;
	bool                         lifecycleSubscribed_ = false;
	LogSink&                     log_;
	settings_ui::SettingsUiImGui ui_;

	void**                   rootUiVar_ = nullptr;
	FindPanelFn              findPanel_ = nullptr;
	std::optional<uintptr_t> widgetVisibleOffset_;
	std::optional<uintptr_t> widgetActiveOffset_;
	RefreshModFn             refreshModSettings_ = nullptr;
	ActiveSaveDirFn          activeSaveDirFn_    = nullptr;

	std::filesystem::path openLoaderTomlPath_;
	std::filesystem::path gameRoot_;
	std::filesystem::path loaderRoot_;
	std::wstring          activeMod_;
	std::filesystem::path modConfigTomlPath_;
	ModInfoMetadata       modInfo_;

	settings_ui::SettingsDraftState state_;
	settings_ui::BackupBrowserState backupBrowser_;
	settings_ui::SettingsTab        activeTab_ = settings_ui::SettingsTab::General;
	std::atomic<bool>               modalOpen_ {false};
	std::atomic<bool>               pendingReload_ {false};
	std::atomic<bool>               pendingBackupRefresh_ {false};
	std::atomic<uint32_t>           hotkeyVk_ {VK_F10};
	std::atomic<bool>               showMultiplayerButton_ {true};
	std::atomic<bool>               backupEnabled_ {false};
	std::atomic<uint32_t>           backupMaxBackups_ {backup::kDefaultMaxBackups};
	std::atomic<bool>               backupIncludeSharedStashes_ {true};
	std::mutex                      backupMutex_;
};

}

namespace settings_ui {

bool ShowMultiplayerButton() noexcept {
	const SettingsUiFamily* active = g_activeSettingsUi.load(std::memory_order_acquire);
	return active == nullptr || active->ShowMultiplayerButton();
}

bool IsSettingsUiOpen() noexcept {
	const SettingsUiFamily* active = g_activeSettingsUi.load(std::memory_order_acquire);
	return active != nullptr && active->IsOpen();
}

bool IsCharacterSelectVisible() noexcept {
	const SettingsUiFamily* active = g_activeSettingsUi.load(std::memory_order_acquire);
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
	const HostSettings defaults;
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
