#include <openloader/core/settings_ui.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <type_traits>

namespace openloader::core::settings_ui {

namespace {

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

[[nodiscard]] std::string FormatSnapshotCarouselLabel(std::string_view raw) {
	std::string out(raw);
	if (out.size() >= 19u && out[10] == 'T') {
		out[10] = ' ';
	}
	if (!out.empty() && out.back() == 'Z') {
		out.pop_back();
	}
	constexpr size_t kMaxCarouselChars = 21u;
	if (out.size() > kMaxCarouselChars) {
		out.resize(kMaxCarouselChars - 3u);
		out += "...";
	}
	return out;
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

[[nodiscard]] std::filesystem::path SelectedSaveDirectory(const BackupBrowserState&    browser,
                                                          const std::filesystem::path& activeSaveDir) {
	const bool hasProfile = !browser.profiles.empty() && browser.selectedProfileIndex < browser.profiles.size();
	return hasProfile ? browser.profiles[browser.selectedProfileIndex].saveDir : activeSaveDir;
}

void SetCarouselState(const NativeUiWidgetBindings& b, void* container, const char* baseName, std::string_view value,
                      bool arrowsEnabled) noexcept {
	char childName[64] {};
	std::snprintf(childName, sizeof(childName), "%sValue", baseName);
	if (void* val = FindChild(b, container, childName); val != nullptr) {
		SetTextBoxText(b, val, value);
	}
	std::snprintf(childName, sizeof(childName), "%sLeft", baseName);
	if (void* left = FindChild(b, container, childName); left != nullptr) {
		SetButtonEnabled(b, left, arrowsEnabled);
	}
	std::snprintf(childName, sizeof(childName), "%sRight", baseName);
	if (void* right = FindChild(b, container, childName); right != nullptr) {
		SetButtonEnabled(b, right, arrowsEnabled);
	}
}

}

void RefreshBackupBrowserState(BackupBrowserState& browser, const std::filesystem::path& activeSaveDir,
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
		browser.selectedSnapshotId = browser.snapshots.empty() ? std::string {} : browser.snapshots.front().id;
	}
	if (!hasSnapshotId(browser.pendingConfirmSnapshotId)) {
		ClearPendingConfirm(browser);
	}

	browser.needsRefresh = false;
}

void SyncBackupTabWidgets(const NativeUiWidgetBindings& b, void* tabContainer, const SettingsDraftState& state,
                          BackupBrowserState& browser, const std::filesystem::path& activeSaveDir, bool inActiveGame,
                          const std::function<bool()>& inActiveGameFn) noexcept {
	if (tabContainer == nullptr) {
		return;
	}
	try {
		if (browser.needsRefresh) {
			try {
				RefreshBackupBrowserState(browser, activeSaveDir, inActiveGameFn);
			} catch (...) {
				browser.needsRefresh = false;
			}
		}

		if (inActiveGame && browser.pendingConfirmAction == "restore") {
			ClearPendingConfirm(browser);
		}

		SetCheckboxPairState(b, tabContainer, "BkAutoEnabled", state.loaderDraft.backupEnabled, true);
		SetCheckboxPairState(b, tabContainer, "BkIncludeStash", state.loaderDraft.backupIncludeSharedStashes, true);
		SetCarouselState(b, tabContainer, "BkMaxBackups", std::to_string(state.loaderDraft.backupMaxBackups), true);

		if (void* bannerRow = FindChild(b, tabContainer, "BkInGameBannerRow"); bannerRow != nullptr) {
			SetWidgetVisible(b, bannerRow, inActiveGame);
		}
		if (inActiveGame) {
			if (void* banner = FindChild(b, tabContainer, "BkInGameBanner"); banner != nullptr) {
				SetTextBoxText(b, banner, "Exit the active game to Character Select before restoring a backup.");
			}
		}

		const bool hasProfile = !browser.profiles.empty() && browser.selectedProfileIndex < browser.profiles.size();
		const std::filesystem::path selectedSaveDir = SelectedSaveDirectory(browser, activeSaveDir);

		if (hasProfile) {
			const backup::BackupProfile& profile = browser.profiles[browser.selectedProfileIndex];
			std::string                  label   = profile.label;
			if (profile.isActive) {
				label += " (Active)";
			}
			SetCarouselState(b, tabContainer, "BkProfile", label, browser.profiles.size() > 1);
		} else {
			SetCarouselState(b, tabContainer, "BkProfile", "No save profiles found", false);
		}

		const bool isCharKind = browser.targetKind == backup::BackupTargetKind::Character;
		SetCarouselState(b, tabContainer, "BkKind", isCharKind ? "Characters" : "Shared Stashes", true);

		if (!browser.selectedTarget.empty()) {
			SetCarouselState(b, tabContainer, "BkTarget", browser.selectedTarget, browser.targets.size() > 1);
		} else {
			SetCarouselState(b, tabContainer, "BkTarget", isCharKind ? "No character saves" : "No shared stashes",
			                 false);
		}

		const backup::BackupSnapshotInfo* selectedSnap = nullptr;
		size_t                            selectedSnapIdx = 0;
		for (size_t i = 0; i < browser.snapshots.size(); ++i) {
			if (browser.snapshots[i].id == browser.selectedSnapshotId) {
				selectedSnap    = &browser.snapshots[i];
				selectedSnapIdx = i;
				break;
			}
		}

		if (selectedSnap != nullptr) {
			const std::string& ts        = selectedSnap->createdUtc.empty() ? selectedSnap->id : selectedSnap->createdUtc;
			const std::string  snapLabel = FormatSnapshotCarouselLabel(ts);
			SetCarouselState(b, tabContainer, "BkSnap", snapLabel, browser.snapshots.size() > 1);

			const size_t fc   = selectedSnap->files.size();
			std::string  meta = "(" + std::to_string(selectedSnapIdx + 1) + "/" + std::to_string(browser.snapshots.size())
			                   + ")  " + FormatTriggerBadge(selectedSnap->trigger) + "  " + std::to_string(fc)
			                   + (fc == 1 ? " file (" : " files (") + FormatByteSize(selectedSnap->totalBytes) + ")";
			if (void* metaRow = FindChild(b, tabContainer, "BkSnapMetaRow"); metaRow != nullptr) {
				SetWidgetVisible(b, metaRow, true);
			}
			if (void* metaText = FindChild(b, tabContainer, "BkSnapMeta"); metaText != nullptr) {
				SetTextBoxText(b, metaText, meta);
			}
		} else {
			SetCarouselState(b, tabContainer, "BkSnap", "No backups", false);
			if (void* metaRow = FindChild(b, tabContainer, "BkSnapMetaRow"); metaRow != nullptr) {
				SetWidgetVisible(b, metaRow, false);
			}
		}

		if (void* btn = FindChild(b, tabContainer, "BkOpenFolderBtn"); btn != nullptr) {
			SetButtonEnabled(b, btn, !selectedSaveDir.empty());
		}
		if (void* btn = FindChild(b, tabContainer, "BkRefreshBtn"); btn != nullptr) {
			SetButtonEnabled(b, btn, true);
		}
		if (void* btn = FindChild(b, tabContainer, "BkCreateBtn"); btn != nullptr) {
			SetButtonEnabled(b, btn, !browser.selectedTarget.empty() && !selectedSaveDir.empty());
		}

		const bool hasSnap =
			selectedSnap != nullptr && !browser.selectedTarget.empty() && !selectedSaveDir.empty();
		const bool confirmingThis = hasSnap && !browser.pendingConfirmAction.empty()
		                            && browser.pendingConfirmSnapshotId == browser.selectedSnapshotId;
		const bool confirmRestore = confirmingThis && browser.pendingConfirmAction == "restore" && !inActiveGame;
		const bool confirmDelete  = confirmingThis && browser.pendingConfirmAction == "delete";

		if (void* btn = FindChild(b, tabContainer, "BkRestoreBtn"); btn != nullptr) {
			SetButtonText(b, btn, confirmRestore ? "CONFIRM RESTORE" : "RESTORE");
			SetButtonEnabled(b, btn, hasSnap && !inActiveGame);
		}
		if (void* btn = FindChild(b, tabContainer, "BkDeleteBtn"); btn != nullptr) {
			SetButtonText(b, btn, confirmDelete ? "CONFIRM DELETE" : "DELETE");
			SetButtonEnabled(b, btn, hasSnap);
		}
		if (void* btn = FindChild(b, tabContainer, "BkConfirmCancelBtn"); btn != nullptr) {
			const bool showCancel = confirmRestore || confirmDelete;
			SetWidgetVisible(b, btn, showCancel);
			SetButtonEnabled(b, btn, showCancel);
		}

		const bool hasStatus = !browser.statusBanner.empty();
		if (void* statusRow = FindChild(b, tabContainer, "BkStatusRow"); statusRow != nullptr) {
			SetWidgetVisible(b, statusRow, hasStatus);
		}
		if (hasStatus) {
			if (void* statusText = FindChild(b, tabContainer, "BkStatusText"); statusText != nullptr) {
				SetTextBoxText(b, statusText, browser.statusBanner);
			}
		}
	} catch (...) {
	}
}

bool HandleBackupToggle(SettingsDraftState& state, std::string_view key) noexcept {
	if (key == "BackupEnabled") {
		state.loaderDraft.backupEnabled = !state.loaderDraft.backupEnabled;
		return true;
	}
	if (key == "IncludeStash") {
		state.loaderDraft.backupIncludeSharedStashes = !state.loaderDraft.backupIncludeSharedStashes;
		return true;
	}
	return false;
}

bool HandleBackupStep(SettingsDraftState& state, BackupBrowserState& browser, std::string_view key,
                      int delta) noexcept {
	if (delta == 0) {
		return false;
	}
	const int dir = delta < 0 ? -1 : 1;
	if (key == "MaxBackups") {
		const int next = std::clamp(static_cast<int>(state.loaderDraft.backupMaxBackups) + dir,
		                            static_cast<int>(backup::kMinMaxBackups),
		                            static_cast<int>(backup::kMaxMaxBackups));
		state.loaderDraft.backupMaxBackups = static_cast<uint32_t>(next);
		return true;
	}
	if (key == "BackupProfile") {
		if (browser.profiles.size() > 1) {
			const size_t n = browser.profiles.size();
			browser.selectedProfileIndex = (browser.selectedProfileIndex + n + static_cast<size_t>(dir > 0 ? 1 : n - 1)) % n;
			browser.selectedTarget.clear();
			browser.selectedSnapshotId.clear();
			ClearPendingConfirm(browser);
			browser.needsRefresh = true;
		}
		return true;
	}
	if (key == "BackupKind") {
		browser.targetKind = browser.targetKind == backup::BackupTargetKind::Character
		                         ? backup::BackupTargetKind::SharedStash
		                         : backup::BackupTargetKind::Character;
		browser.selectedTarget.clear();
		browser.selectedSnapshotId.clear();
		ClearPendingConfirm(browser);
		browser.needsRefresh = true;
		return true;
	}
	if (key == "BackupTarget") {
		if (browser.targets.size() > 1) {
			size_t idx = 0;
			for (size_t i = 0; i < browser.targets.size(); ++i) {
				if (browser.targets[i] == browser.selectedTarget) {
					idx = i;
					break;
				}
			}
			const size_t n    = browser.targets.size();
			const size_t next = (idx + n + static_cast<size_t>(dir > 0 ? 1 : n - 1)) % n;
			try {
				browser.selectedTarget = browser.targets[next];
			} catch (...) {
			}
			browser.selectedSnapshotId.clear();
			ClearPendingConfirm(browser);
			browser.needsRefresh = true;
		}
		return true;
	}
	if (key == "BackupSnap") {
		if (!browser.snapshots.empty()) {
			size_t idx   = 0;
			bool   found = false;
			for (size_t i = 0; i < browser.snapshots.size(); ++i) {
				if (browser.snapshots[i].id == browser.selectedSnapshotId) {
					idx   = i;
					found = true;
					break;
				}
			}
			const size_t n    = browser.snapshots.size();
			const size_t next = found ? ((idx + n + static_cast<size_t>(dir > 0 ? 1 : n - 1)) % n)
			                          : (dir > 0 ? 0 : (n - 1));
			try {
				browser.selectedSnapshotId = browser.snapshots[next].id;
			} catch (...) {
			}
			ClearPendingConfirm(browser);
		}
		return true;
	}
	return false;
}

bool HandleBackupAction(SettingsDraftState& state, BackupBrowserState& browser,
                        const std::filesystem::path& activeSaveDir, bool inActiveGame,
                        const std::function<bool()>& inActiveGameFn, std::string_view action) noexcept {
	try {
		const std::filesystem::path selectedSaveDir = SelectedSaveDirectory(browser, activeSaveDir);
		if (action == "OpenBackupFolder") {
			if (!selectedSaveDir.empty()) {
				const std::filesystem::path backupsDir = selectedSaveDir / backup::BackupManager::kBackupsDirName;
				std::error_code             ec;
				if (std::filesystem::exists(backupsDir, ec) && !ec) {
					OpenShellPath(backupsDir);
				} else {
					OpenShellPath(selectedSaveDir);
				}
			}
			return true;
		}
		if (action == "RefreshBackups") {
			browser.needsRefresh = true;
			return true;
		}
		if (action == "CancelBackupConfirm") {
			ClearPendingConfirm(browser);
			return true;
		}
		if (action == "CreateBackup") {
			if (!browser.selectedTarget.empty() && !selectedSaveDir.empty()) {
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
			return true;
		}
		if (action == "RestoreBackup") {
			if (inActiveGame) {
				ClearPendingConfirm(browser);
				return true;
			}
			if (browser.selectedSnapshotId.empty() || browser.selectedTarget.empty() || selectedSaveDir.empty()) {
				return true;
			}
			const bool confirmed = browser.pendingConfirmAction == "restore"
			                       && browser.pendingConfirmSnapshotId == browser.selectedSnapshotId;
			if (!confirmed) {
				browser.pendingConfirmAction     = "restore";
				browser.pendingConfirmSnapshotId = browser.selectedSnapshotId;
				return true;
			}
			try {
				const backup::BackupManager manager(selectedSaveDir, inActiveGameFn);
				backup::BackupSnapshotInfo  preRestore;
				const backup::BackupStatus  status =
					manager.RestoreSnapshot(browser.targetKind, browser.selectedTarget, browser.selectedSnapshotId,
					                        BuildBackupConfig(state.loaderDraft), &preRestore);
				if (status.Ok()) {
					if (!preRestore.id.empty()) {
						browser.statusBanner = "Restored backup " + browser.selectedSnapshotId + " (pre-restore: "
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
			return true;
		}
		if (action == "DeleteBackup") {
			if (browser.selectedSnapshotId.empty() || browser.selectedTarget.empty() || selectedSaveDir.empty()) {
				return true;
			}
			const bool confirmed = browser.pendingConfirmAction == "delete"
			                       && browser.pendingConfirmSnapshotId == browser.selectedSnapshotId;
			if (!confirmed) {
				browser.pendingConfirmAction     = "delete";
				browser.pendingConfirmSnapshotId = browser.selectedSnapshotId;
				return true;
			}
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
			return true;
		}
	} catch (...) {
	}
	return false;
}

}
