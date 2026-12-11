#include <openloader/core/settings_ui.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <type_traits>

namespace openloader::core::settings_ui {

namespace {

constexpr int kImGuiColText          = 0;
constexpr int kImGuiColButton        = 21;
constexpr int kImGuiColButtonHovered = 22;
constexpr int kImGuiColButtonActive  = 23;

[[nodiscard]] int PushColor(const SettingsUiImGui& ui, int idx, UiColor32 col) noexcept {
	if (ui.popStyleColor == nullptr) {
		return 0;
	}
	if (ui.pushStyleColorU32 != nullptr) {
		ui.pushStyleColorU32(idx, col);
		return 1;
	}
	if (ui.pushStyleColorVec4 != nullptr) {
		const UiVec4 vec = Color32ToVec4(col);
		ui.pushStyleColorVec4(idx, &vec);
		return 1;
	}
	return 0;
}

void PopColors(const SettingsUiImGui& ui, int count) noexcept {
	if (count > 0 && ui.popStyleColor != nullptr) {
		ui.popStyleColor(count);
	}
}

struct ScopedId {
	const SettingsUiImGui& ui;
	bool                   pushed = false;

	ScopedId(const SettingsUiImGui& imgui, int id) noexcept : ui(imgui) {
		if (ui.pushIdInt != nullptr && ui.popId != nullptr) {
			ui.pushIdInt(id);
			pushed = true;
		}
	}

	~ScopedId() noexcept {
		if (pushed) {
			ui.popId();
		}
	}

	ScopedId(const ScopedId&)            = delete;
	ScopedId& operator=(const ScopedId&) = delete;
};

struct ScopedItemWidth {
	const SettingsUiImGui& ui;
	bool                   pushed = false;

	ScopedItemWidth(const SettingsUiImGui& imgui, float width) noexcept : ui(imgui) {
		if (ui.pushItemWidth != nullptr && ui.popItemWidth != nullptr) {
			ui.pushItemWidth(width);
			pushed = true;
		}
	}

	~ScopedItemWidth() noexcept {
		if (pushed) {
			ui.popItemWidth();
		}
	}

	ScopedItemWidth(const ScopedItemWidth&)            = delete;
	ScopedItemWidth& operator=(const ScopedItemWidth&) = delete;
};

struct ScopedChild {
	const SettingsUiImGui& ui;
	bool                   begun = false;
	bool                   open  = true;

	ScopedChild(const SettingsUiImGui& imgui, const char* id, const UiVec2& size, bool border = true,
	            int flags = 0) noexcept
		: ui(imgui) {
		if (ui.beginChild != nullptr && ui.endChild != nullptr) {
			open  = ui.beginChild(id, &size, border, flags);
			begun = true;
		}
	}

	~ScopedChild() noexcept {
		if (begun) {
			ui.endChild();
		}
	}

	ScopedChild(const ScopedChild&)            = delete;
	ScopedChild& operator=(const ScopedChild&) = delete;
};

[[nodiscard]] bool ButtonPressed(const SettingsUiImGui& ui, const char* label) noexcept {
	return ui.button != nullptr && label != nullptr && ui.button(label);
}

void ShowTooltip(const SettingsUiImGui& ui, const char* description) noexcept {
	if (description == nullptr || ui.beginTooltip == nullptr || ui.endTooltip == nullptr) {
		return;
	}
	ui.beginTooltip();
	ui.TextUnformatted(description);
	ui.endTooltip();
}

void DrawRowLabel(const SettingsUiImGui& ui, const char* label, const char* tooltip) noexcept {
	ui.TextColoredUnformatted(Color32ToVec4(kColTextPrimary), label);
	if (tooltip != nullptr && ui.IsItemHovered()) {
		ShowTooltip(ui, tooltip);
	}
}

void DrawCheckboxRow(const SettingsUiImGui& ui, int rowId, float controlX, const char* label, const char* tooltip,
                     bool& value) noexcept {
	DrawRowLabel(ui, label, tooltip);
	ui.SameLine(controlX, 0.0f);
	const ScopedId idScope(ui, rowId);
	if (ui.checkbox != nullptr) {
		ui.checkbox("##chk", &value);
	}
}

void DrawSliderStepperRow(const SettingsUiImGui& ui, int rowId, float controlX, float controlWidth, const char* label,
                          const char* tooltip, int& value, int minValue, int maxValue) noexcept {
	value = std::clamp(value, minValue, maxValue);
	DrawRowLabel(ui, label, tooltip);
	ui.SameLine(controlX, 0.0f);
	const ScopedId idScope(ui, rowId);
	if (ButtonPressed(ui, "<")) {
		value = std::clamp(value - 1, minValue, maxValue);
	}
	ui.SameLine(0.0f, 4.0f);
	const float buttonWidth = ui.CalcTextSize("<").x + 18.0f;
	const float sliderWidth = std::max(100.0f, controlWidth - (buttonWidth * 2.0f) - 16.0f);
	{
		const ScopedItemWidth widthScope(ui, sliderWidth);
		if (ui.sliderInt != nullptr) {
			ui.sliderInt("##slider", &value, minValue, maxValue, "%d");
		}
	}
	ui.SameLine(0.0f, 4.0f);
	if (ButtonPressed(ui, ">")) {
		value = std::clamp(value + 1, minValue, maxValue);
	}
	value = std::clamp(value, minValue, maxValue);
}

[[nodiscard]] bool DrawSelectableRow(const SettingsUiImGui& ui, const char* label, bool selected) noexcept {
	if (label == nullptr) {
		return false;
	}
	if (ui.selectable != nullptr) {
		int pushed = 0;
		if (selected) {
			pushed += PushColor(ui, kImGuiColText, kColAccentGold);
		}
		const bool clicked = ui.Selectable(label, selected);
		PopColors(ui, pushed);
		return clicked;
	}
	int pushed = 0;
	if (selected) {
		pushed += PushColor(ui, kImGuiColButton, kColBgControlActive);
		pushed += PushColor(ui, kImGuiColButtonHovered, kColBgControlActive);
		pushed += PushColor(ui, kImGuiColText, kColAccentGold);
	}
	const bool clicked = ButtonPressed(ui, label);
	PopColors(ui, pushed);
	return clicked;
}

[[nodiscard]] bool DrawTabToggleButton(const SettingsUiImGui& ui, const char* label, bool active) noexcept {
	int pushed = 0;
	if (active) {
		pushed += PushColor(ui, kImGuiColButton, kColBgControlActive);
		pushed += PushColor(ui, kImGuiColButtonHovered, kColBgControlActive);
		pushed += PushColor(ui, kImGuiColButtonActive, kColBgControlActive);
		pushed += PushColor(ui, kImGuiColText, kColAccentGold);
	} else {
		pushed += PushColor(ui, kImGuiColButton, kColBgControl);
		pushed += PushColor(ui, kImGuiColButtonHovered, kColBgControlHover);
		pushed += PushColor(ui, kImGuiColText, kColTextMuted);
	}
	const bool clicked = ButtonPressed(ui, label);
	PopColors(ui, pushed);
	return clicked;
}

[[nodiscard]] bool DrawAccentButton(const SettingsUiImGui& ui, const char* label) noexcept {
	int pushed = 0;
	pushed += PushColor(ui, kImGuiColButton, kColAccentPrimary);
	pushed += PushColor(ui, kImGuiColButtonHovered, kColAccentPrimaryHover);
	pushed += PushColor(ui, kImGuiColButtonActive, kColAccentPrimary);
	pushed += PushColor(ui, kImGuiColText, kColTextPrimary);
	const bool clicked = ButtonPressed(ui, label);
	PopColors(ui, pushed);
	return clicked;
}

void DrawDisabledButton(const SettingsUiImGui& ui, const char* label, const char* tooltip) noexcept {
	int pushed = 0;
	pushed += PushColor(ui, kImGuiColButton, kColBgSurface);
	pushed += PushColor(ui, kImGuiColButtonHovered, kColBgSurface);
	pushed += PushColor(ui, kImGuiColButtonActive, kColBgSurface);
	pushed += PushColor(ui, kImGuiColText, kColTextDisabled);
	(void)ButtonPressed(ui, label);
	PopColors(ui, pushed);
	if (tooltip != nullptr && ui.IsItemHovered()) {
		ShowTooltip(ui, tooltip);
	}
}

[[nodiscard]] bool PathFilenameEqualsIgnoreCaseAscii(const std::filesystem::path& path,
                                                     std::string_view             expected) noexcept {
	const std::filesystem::path filename = path.filename();
	const auto&                 native   = filename.native();
	if (native.size() != expected.size()) {
		return false;
	}
	using UnsignedChar = std::make_unsigned_t<std::filesystem::path::value_type>;
	for (size_t i = 0; i < native.size(); ++i) {
		const auto u = static_cast<UnsignedChar>(native[i]);
		if (u > 127u) {
			return false;
		}
		const char c  = static_cast<char>(u);
		const char lc = (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
		const char le = (expected[i] >= 'A' && expected[i] <= 'Z') ? static_cast<char>(expected[i] + ('a' - 'A')) : expected[i];
		if (lc != le) {
			return false;
		}
	}
	return true;
}

[[nodiscard]] std::filesystem::path DeriveSavedGamesRoot(const std::filesystem::path& activeSaveDir) {
	if (activeSaveDir.empty()) {
		return {};
	}
	std::filesystem::path normalized = activeSaveDir.lexically_normal();
	if (!normalized.has_filename() && normalized.has_parent_path()) {
		normalized = normalized.parent_path();
	}
	const std::filesystem::path parent = normalized.parent_path();
	if (!parent.empty() && PathFilenameEqualsIgnoreCaseAscii(parent, "mods") && parent.has_parent_path()) {
		return parent.parent_path();
	}
	return normalized;
}

[[nodiscard]] const char* FormatTriggerBadge(backup::BackupTrigger trigger) noexcept {
	switch (trigger) {
	case backup::BackupTrigger::Auto:       return "[AUTO]";
	case backup::BackupTrigger::Manual:     return "[MANUAL]";
	case backup::BackupTrigger::PreRestore: return "[PRE-RESTORE]";
	}
	return "[MANUAL]";
}

[[nodiscard]] std::string FormatByteSize(uint64_t bytes) {
	char buf[48] {};
	if (bytes < 1024u) {
		std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
	} else if (bytes < (1024u * 1024u)) {
		std::snprintf(buf, sizeof(buf), "%.1f KB", static_cast<double>(bytes) / 1024.0);
	} else if (bytes < (1024u * 1024u * 1024u)) {
		std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
	} else {
		std::snprintf(buf, sizeof(buf), "%.2f GB", static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
	}
	return buf;
}

[[nodiscard]] std::string FormatSnapshotRow(const backup::BackupSnapshotInfo& snap) {
	const std::string& ts = snap.createdUtc.empty() ? snap.id : snap.createdUtc;
	const size_t       fc = snap.files.size();
	std::string        row;
	row.reserve(ts.size() + 48);
	row += ts;
	row += "  ";
	row += FormatTriggerBadge(snap.trigger);
	row += "  ";
	row += std::to_string(fc);
	row += (fc == 1 ? " file  (" : " files  (");
	row += FormatByteSize(snap.totalBytes);
	row += ")";
	return row;
}

[[nodiscard]] backup::BackupConfig BuildBackupConfig(const LoaderSettingsDraft& draft) noexcept {
	backup::BackupConfig config;
	config.enabled              = draft.backupEnabled;
	config.maxBackups           = std::clamp(draft.backupMaxBackups, backup::kMinMaxBackups, backup::kMaxMaxBackups);
	config.includeSharedStashes = draft.backupIncludeSharedStashes;
	return config;
}

void ClearPendingConfirm(BackupBrowserState& browser) noexcept {
	browser.pendingConfirmAction.clear();
	browser.pendingConfirmSnapshotId.clear();
}

void RefreshBackupBrowser(BackupBrowserState& browser, const std::filesystem::path& activeSaveDir,
                          const std::function<bool()>& inActiveGameFn) {
	const bool            wasEmpty = browser.profiles.empty();
	std::filesystem::path previousProfileDir;
	if (!wasEmpty && browser.selectedProfileIndex < browser.profiles.size()) {
		previousProfileDir = browser.profiles[browser.selectedProfileIndex].saveDir;
	}

	const std::filesystem::path savedGamesRoot = DeriveSavedGamesRoot(activeSaveDir);
	browser.profiles = backup::BackupManager::DiscoverProfiles(savedGamesRoot, activeSaveDir);

	if (browser.profiles.empty()) {
		browser.selectedProfileIndex = 0;
		browser.targets.clear();
		browser.selectedTarget.clear();
		browser.snapshots.clear();
		browser.selectedSnapshotId.clear();
		ClearPendingConfirm(browser);
		browser.needsRefresh = false;
		return;
	}

	if (wasEmpty) {
		browser.selectedProfileIndex = 0;
		for (size_t i = 0; i < browser.profiles.size(); ++i) {
			if (browser.profiles[i].isActive) {
				browser.selectedProfileIndex = i;
				break;
			}
		}
	} else {
		bool matched = false;
		if (!previousProfileDir.empty()) {
			for (size_t i = 0; i < browser.profiles.size(); ++i) {
				if (browser.profiles[i].saveDir == previousProfileDir) {
					browser.selectedProfileIndex = i;
					matched = true;
					break;
				}
			}
		}
		if (!matched && browser.selectedProfileIndex >= browser.profiles.size()) {
			browser.selectedProfileIndex = browser.profiles.size() - 1;
		}
	}

	const std::filesystem::path& selectedSaveDir = browser.profiles[browser.selectedProfileIndex].saveDir;
	const backup::BackupManager  manager(selectedSaveDir, inActiveGameFn);

	browser.targets = browser.targetKind == backup::BackupTargetKind::Character ? manager.ListCharacters()
	                                                                            : manager.ListSharedStashes();

	const bool targetStillPresent = !browser.selectedTarget.empty()
	                                && std::find(browser.targets.begin(), browser.targets.end(), browser.selectedTarget)
	                                       != browser.targets.end();
	if (!targetStillPresent) {
		browser.selectedTarget = browser.targets.empty() ? std::string {} : browser.targets.front();
	}

	if (!browser.selectedTarget.empty()) {
		browser.snapshots = manager.ListSnapshots(browser.targetKind, browser.selectedTarget);
	} else {
		browser.snapshots.clear();
	}

	auto hasSnapshotId = [&](std::string_view id) -> bool {
		if (id.empty()) {
			return false;
		}
		return std::any_of(browser.snapshots.begin(), browser.snapshots.end(),
		                   [&](const backup::BackupSnapshotInfo& s) { return s.id == id; });
	};

	if (!hasSnapshotId(browser.selectedSnapshotId)) {
		browser.selectedSnapshotId.clear();
	}
	if (!hasSnapshotId(browser.pendingConfirmSnapshotId)) {
		ClearPendingConfirm(browser);
	}

	browser.needsRefresh = false;
}

void DrawInActiveGameBanner(const SettingsUiImGui& ui) noexcept {
	constexpr const char* kBannerText = "Exit the active game to Character Select before restoring a backup.";
	if (ui.getWindowDrawList != nullptr && ui.addRectFilled != nullptr && ui.addRect != nullptr
	    && ui.getCursorScreenPos != nullptr && ui.getContentRegionAvail != nullptr) {
		if (void* drawList = ui.getWindowDrawList()) {
			const UiVec2 cursor = ui.GetCursorScreenPos();
			const UiVec2 avail  = ui.GetContentRegionAvail();
			const float  width  = avail.x > 40.0f ? avail.x : 400.0f;
			const float  textH  = ui.CalcTextSize(kBannerText).y;
			const float  height = (textH > 0.0f ? textH : 16.0f) + 12.0f;
			const UiVec2 boxMin {cursor.x, cursor.y};
			const UiVec2 boxMax {cursor.x + width, cursor.y + height};
			ui.addRectFilled(drawList, &boxMin, &boxMax, MakeColor32(96, 24, 22, 180), 3.0f, 15);
			ui.addRect(drawList, &boxMin, &boxMax, kColStatusDanger, 3.0f, 15, 1.0f);
		}
	}
	ui.Dummy(0.0f, 2.0f);
	ui.TextColoredUnformatted(Color32ToVec4(kColStatusDanger), kBannerText);
	ui.Dummy(0.0f, 6.0f);
}

}

void RenderBackupTab(const SettingsUiImGui& ui, SettingsDraftState& state, BackupBrowserState& browser,
                     const std::filesystem::path& activeSaveDir, bool inActiveGame,
                     std::function<bool()> inActiveGameFn) {
	if (browser.needsRefresh) {
		try {
			RefreshBackupBrowser(browser, activeSaveDir, inActiveGameFn);
		} catch (...) {
			browser.needsRefresh = false;
		}
	}

	if (inActiveGame && browser.pendingConfirmAction == "restore") {
		ClearPendingConfirm(browser);
	}

	const UiVec2 avail        = ui.GetContentRegionAvail();
	const float  controlX     = std::max(180.0f, avail.x * 0.48f);
	const float  controlWidth = std::max(160.0f, avail.x - controlX);

	int rowId = 4000;

	DrawSectionHeader(ui, "Automatic Backups");
	{
		DrawCheckboxRow(ui, rowId++, controlX, "Enable automatic backups",
		                "Automatically create save snapshots when exiting an active game.",
		                state.loaderDraft.backupEnabled);

		int maxBackups = static_cast<int>(state.loaderDraft.backupMaxBackups);
		DrawSliderStepperRow(ui, rowId++, controlX, controlWidth, "Max backups per target",
		                     "Maximum number of automatic snapshots retained per character or shared stash (1 to 100).",
		                     maxBackups, static_cast<int>(backup::kMinMaxBackups),
		                     static_cast<int>(backup::kMaxMaxBackups));
		state.loaderDraft.backupMaxBackups = static_cast<uint32_t>(
			std::clamp(maxBackups, static_cast<int>(backup::kMinMaxBackups), static_cast<int>(backup::kMaxMaxBackups)));

		DrawCheckboxRow(ui, rowId++, controlX, "Include shared stashes",
		                "Also snapshot shared stash files during automatic backups.",
		                state.loaderDraft.backupIncludeSharedStashes);
	}

	ui.Dummy(0.0f, 8.0f);
	DrawSectionHeader(ui, "Save Backups & Restore");

	if (inActiveGame) {
		DrawInActiveGameBanner(ui);
	}

	const bool                  hasProfile = !browser.profiles.empty() && browser.selectedProfileIndex < browser.profiles.size();
	const std::filesystem::path selectedSaveDir =
		hasProfile ? browser.profiles[browser.selectedProfileIndex].saveDir : activeSaveDir;

	// Profile selector row
	{
		ui.TextColoredUnformatted(Color32ToVec4(kColTextMuted), "Profile:");
		ui.SameLine(0.0f, 8.0f);

		const ScopedId idScope(ui, rowId++);
		if (hasProfile) {
			if (ButtonPressed(ui, "<") && browser.profiles.size() > 1) {
				browser.selectedProfileIndex =
					(browser.selectedProfileIndex + browser.profiles.size() - 1) % browser.profiles.size();
				browser.selectedTarget.clear();
				browser.selectedSnapshotId.clear();
				ClearPendingConfirm(browser);
				browser.needsRefresh = true;
			}
			ui.SameLine(0.0f, 6.0f);

			const backup::BackupProfile& profile = browser.profiles[browser.selectedProfileIndex];
			std::string                  label   = profile.label;
			if (profile.isActive) {
				label += " (Active)";
			}
			ui.TextColoredUnformatted(Color32ToVec4(kColAccentGold), label.c_str());
			ui.SameLine(0.0f, 6.0f);

			if (ButtonPressed(ui, ">") && browser.profiles.size() > 1) {
				browser.selectedProfileIndex = (browser.selectedProfileIndex + 1) % browser.profiles.size();
				browser.selectedTarget.clear();
				browser.selectedSnapshotId.clear();
				ClearPendingConfirm(browser);
				browser.needsRefresh = true;
			}
		} else {
			ui.TextColoredUnformatted(Color32ToVec4(kColTextMuted), "No save profiles found");
		}

		ui.SameLine(0.0f, 12.0f);
		if (ButtonPressed(ui, "Open Folder") && !selectedSaveDir.empty()) {
			try {
				const std::filesystem::path backupsDir = selectedSaveDir / backup::BackupManager::kBackupsDirName;
				std::error_code             ec;
				if (std::filesystem::exists(backupsDir, ec) && !ec) {
					OpenShellPath(backupsDir);
				} else {
					OpenShellPath(selectedSaveDir);
				}
			} catch (...) {
			}
		}

		ui.SameLine(0.0f, 6.0f);
		if (ButtonPressed(ui, "Refresh")) {
			browser.needsRefresh = true;
		}
	}

	ui.Dummy(0.0f, 4.0f);

	// Target kind sub-tabs
	{
		const ScopedId idScope(ui, rowId++);
		const bool     isCharTab = browser.targetKind == backup::BackupTargetKind::Character;
		if (DrawTabToggleButton(ui, "Characters", isCharTab) && !isCharTab) {
			browser.targetKind = backup::BackupTargetKind::Character;
			browser.selectedTarget.clear();
			browser.selectedSnapshotId.clear();
			ClearPendingConfirm(browser);
			browser.needsRefresh = true;
		}
		ui.SameLine(0.0f, 6.0f);
		if (DrawTabToggleButton(ui, "Shared Stashes", !isCharTab) && isCharTab) {
			browser.targetKind = backup::BackupTargetKind::SharedStash;
			browser.selectedTarget.clear();
			browser.selectedSnapshotId.clear();
			ClearPendingConfirm(browser);
			browser.needsRefresh = true;
		}
	}

	ui.Dummy(0.0f, 4.0f);

	// Split-pane browser
	const UiVec2 paneAvail  = ui.GetContentRegionAvail();
	const float  totalWidth = paneAvail.x > 200.0f ? paneAvail.x : 640.0f;
	const float  leftWidth  = std::max(140.0f, totalWidth * 0.35f);
	const float  paneHeight = paneAvail.y > 0.0f ? std::clamp(paneAvail.y - 78.0f, 160.0f, 340.0f) : 220.0f;

	{
		const UiVec2      leftSize {leftWidth, paneHeight};
		const ScopedChild leftPane(ui, "##backup_targets", leftSize, true, 0);
		if (leftPane.open) {
			if (browser.targets.empty()) {
				const char* emptyMsg = browser.targetKind == backup::BackupTargetKind::Character
				                           ? "No character saves found."
				                           : "No shared stashes found.";
				ui.TextColoredUnformatted(Color32ToVec4(kColTextMuted), emptyMsg);
			} else {
				for (size_t i = 0; i < browser.targets.size(); ++i) {
					const ScopedId itemId(ui, static_cast<int>(i));
					const bool     selected = browser.targets[i] == browser.selectedTarget;
					if (DrawSelectableRow(ui, browser.targets[i].c_str(), selected) && !selected) {
						browser.selectedTarget = browser.targets[i];
						browser.selectedSnapshotId.clear();
						ClearPendingConfirm(browser);
						browser.needsRefresh = true;
					}
				}
			}
		}
	}

	ui.SameLine(0.0f, 8.0f);

	{
		const UiVec2      rightSize {0.0f, paneHeight};
		const ScopedChild rightPane(ui, "##backup_snapshots", rightSize, true, 0);
		if (rightPane.open) {
			if (browser.selectedTarget.empty()) {
				ui.TextColoredUnformatted(Color32ToVec4(kColTextMuted), "No target selected");
			} else {
				ui.TextColoredUnformatted(Color32ToVec4(kColAccentGold), browser.selectedTarget.c_str());
				ui.SameLine(0.0f, 12.0f);
				const ScopedId createId(ui, rowId++);
				if (ButtonPressed(ui, "Create Backup") && !selectedSaveDir.empty()) {
					try {
						const backup::BackupManager manager(selectedSaveDir, inActiveGameFn);
						backup::BackupSnapshotInfo  created;
						const backup::BackupStatus  status =
							manager.CreateBackup(browser.targetKind, browser.selectedTarget, backup::BackupTrigger::Manual,
							                     BuildBackupConfig(state.loaderDraft), &created);
						if (status.Ok()) {
							browser.selectedSnapshotId = created.id;
							browser.statusBanner       = "Created backup " + created.id + " for " + browser.selectedTarget + ".";
							browser.statusIsError      = false;
						} else {
							browser.statusBanner  = status.message.empty() ? "Failed to create backup." : status.message;
							browser.statusIsError = true;
						}
					} catch (...) {
						browser.statusBanner  = "Unexpected error while creating backup.";
						browser.statusIsError = true;
					}
					ClearPendingConfirm(browser);
					browser.needsRefresh = true;
				}
			}

			if (ui.separator != nullptr) {
				ui.separator();
			}

			if (browser.snapshots.empty()) {
				ui.TextColoredUnformatted(Color32ToVec4(kColTextMuted), "No backups for this target yet.");
			} else {
				for (size_t i = 0; i < browser.snapshots.size(); ++i) {
					const backup::BackupSnapshotInfo& snap = browser.snapshots[i];
					const ScopedId                    itemId(ui, static_cast<int>(i));
					const std::string                 rowLabel = FormatSnapshotRow(snap);
					const bool                        selected = snap.id == browser.selectedSnapshotId;
					if (DrawSelectableRow(ui, rowLabel.c_str(), selected) && !selected) {
						browser.selectedSnapshotId = snap.id;
						ClearPendingConfirm(browser);
					}
				}
			}
		}
	}

	ui.Dummy(0.0f, 6.0f);

	// Snapshot action bar
	if (!browser.selectedSnapshotId.empty() && !browser.selectedTarget.empty() && !selectedSaveDir.empty()) {
		const ScopedId idScope(ui, rowId++);
		const bool     confirmingThis = !browser.pendingConfirmAction.empty()
		                                && browser.pendingConfirmSnapshotId == browser.selectedSnapshotId;
		if (confirmingThis && browser.pendingConfirmAction == "restore" && !inActiveGame) {
			ui.TextColoredUnformatted(Color32ToVec4(kColStatusWarn),
			                          "Confirm Restore (creates automatic pre-restore backup)");
			ui.SameLine(0.0f, 10.0f);
			if (DrawAccentButton(ui, "Confirm Restore")) {
				try {
					const backup::BackupManager manager(selectedSaveDir, inActiveGameFn);
					backup::BackupSnapshotInfo  preRestore;
					const backup::BackupStatus  status =
						manager.RestoreSnapshot(browser.targetKind, browser.selectedTarget, browser.selectedSnapshotId,
						                        BuildBackupConfig(state.loaderDraft), &preRestore);
					if (status.Ok()) {
						if (!preRestore.id.empty()) {
							browser.statusBanner = "Restored backup " + browser.selectedSnapshotId + " (pre-restore backup: "
							                       + preRestore.id + ").";
						} else {
							browser.statusBanner = "Restored backup " + browser.selectedSnapshotId + ".";
						}
						browser.statusIsError = false;
					} else {
						browser.statusBanner  = status.message.empty() ? "Failed to restore backup." : status.message;
						browser.statusIsError = true;
					}
				} catch (...) {
					browser.statusBanner  = "Unexpected error while restoring backup.";
					browser.statusIsError = true;
				}
				ClearPendingConfirm(browser);
				browser.needsRefresh = true;
			}
			ui.SameLine(0.0f, 6.0f);
			if (ButtonPressed(ui, "Cancel")) {
				ClearPendingConfirm(browser);
			}
		} else if (confirmingThis && browser.pendingConfirmAction == "delete") {
			ui.TextColoredUnformatted(Color32ToVec4(kColStatusDanger), "Delete selected backup permanently?");
			ui.SameLine(0.0f, 10.0f);
			if (DrawAccentButton(ui, "Confirm Delete")) {
				try {
					const backup::BackupManager manager(selectedSaveDir, inActiveGameFn);
					const backup::BackupStatus  status =
						manager.DeleteSnapshot(browser.targetKind, browser.selectedTarget, browser.selectedSnapshotId);
					if (status.Ok()) {
						browser.statusBanner  = "Deleted backup " + browser.selectedSnapshotId + ".";
						browser.statusIsError = false;
						browser.selectedSnapshotId.clear();
					} else {
						browser.statusBanner  = status.message.empty() ? "Failed to delete backup." : status.message;
						browser.statusIsError = true;
					}
				} catch (...) {
					browser.statusBanner  = "Unexpected error while deleting backup.";
					browser.statusIsError = true;
				}
				ClearPendingConfirm(browser);
				browser.needsRefresh = true;
			}
			ui.SameLine(0.0f, 6.0f);
			if (ButtonPressed(ui, "Cancel")) {
				ClearPendingConfirm(browser);
			}
		} else {
			if (inActiveGame) {
				DrawDisabledButton(ui, "Restore", "Exit the active game to Character Select before restoring a backup.");
			} else if (ButtonPressed(ui, "Restore")) {
				browser.pendingConfirmAction     = "restore";
				browser.pendingConfirmSnapshotId = browser.selectedSnapshotId;
			}
			ui.SameLine(0.0f, 8.0f);
			if (ButtonPressed(ui, "Delete")) {
				browser.pendingConfirmAction     = "delete";
				browser.pendingConfirmSnapshotId = browser.selectedSnapshotId;
			}
		}
	}

	if (!browser.statusBanner.empty()) {
		ui.Dummy(0.0f, 4.0f);
		ui.TextColoredUnformatted(Color32ToVec4(browser.statusIsError ? kColStatusDanger : kColStatusOk),
		                          browser.statusBanner.c_str());
	}
}

}
