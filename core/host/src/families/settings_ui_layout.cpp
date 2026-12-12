#include <openloader/core/settings_ui_layout.h>

#include <array>
#include <cstddef>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::core {

namespace {

[[nodiscard]] std::string JsonQuote(std::string_view value) {
	std::string out;
	out.reserve(value.size() + 2);
	out.push_back('"');
	for (unsigned char ch : value) {
		switch (ch) {
			case '"':
				out += "\\\"";
				break;
			case '\\':
				out += "\\\\";
				break;
			case '\b':
				out += "\\b";
				break;
			case '\f':
				out += "\\f";
				break;
			case '\n':
				out += "\\n";
				break;
			case '\r':
				out += "\\r";
				break;
			case '\t':
				out += "\\t";
				break;
			default:
				if (ch < 0x20) {
					char buf[8];
					std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(ch));
					out += buf;
				} else {
					out.push_back(static_cast<char>(ch));
				}
				break;
		}
	}
	out.push_back('"');
	return out;
}

[[nodiscard]] std::string JoinArray(const std::vector<std::string>& items) {
	std::string out = "[";
	for (size_t i = 0; i < items.size(); ++i) {
		if (i > 0) {
			out += ",";
		}
		out += items[i];
	}
	out += "]";
	return out;
}

[[nodiscard]] std::string BuildTabButton(std::string_view name, std::string_view label, int tabIndex, int x,
                                         bool active) {
	const int         frame     = active ? 0 : 1;
	const char*       textColor = active ? "$TabsActiveTextColor" : "$TabsInactiveTextColor";
	const std::string msg       = "PanelManager:OpenPanel:OLSettings:Tab" + std::to_string(tabIndex);

	std::string out;
	out += "{\"type\":\"ButtonWidget\",\"name\":";
	out += JsonQuote(name);
	out += ",\"fields\":{";
	out += "\"rect\":{\"x\":" + std::to_string(x) + ",\"y\":0,\"width\":286,\"height\":121},";
	out += "\"filename\":\"Controller/Panel/Stash/V2/StashTabs\",";
	out += "\"normalFrame\":" + std::to_string(frame) + ",";
	out += "\"hoveredFrame\":" + std::to_string(frame) + ",";
	out += "\"pressedFrame\":0,";
	out += "\"textString\":" + JsonQuote(label) + ",";
	out += "\"textColor\":" + JsonQuote(textColor) + ",";
	out += "\"sound\":\"cursor_menu_select_hd\",";
	out += "\"onClickMessage\":" + JsonQuote(msg) + ",";
	out += "\"text/style\":{\"options\":{\"lineWrap\":true},\"pointSize\":\"$SmallFontSize\",";
	out += "\"alignment\":{\"h\":\"center\",\"v\":\"center\"},\"spacing\":{\"leading\":0.9,\"kerning\":0.90}}";
	out += "}}";
	return out;
}

[[nodiscard]] std::string BuildTabsContainer() {
	struct TabSpec {
		const char* label;
		int         x;
	};
	constexpr std::array<TabSpec, 6> kTabs = {{
		{"GAME CREATION", 2},
		{"GENERAL", 290},
		{"GAMEPLAY", 578},
		{"EXTENSIONS", 866},
		{"BACKUP", 1154},
		{"ABOUT", 1442},
	}};

	std::vector<std::string> children;
	children.reserve(kTabs.size() * 2);
	for (size_t i = 0; i < kTabs.size(); ++i) {
		const std::string prefix = "Tab" + std::to_string(i);
		children.push_back(BuildTabButton(prefix + "Active", kTabs[i].label, static_cast<int>(i), kTabs[i].x, true));
		children.push_back(
			BuildTabButton(prefix + "Inactive", kTabs[i].label, static_cast<int>(i), kTabs[i].x, false));
	}

	return std::string("{\"type\":\"Widget\",\"name\":\"OlTabsContainer\",")
	       + "\"fields\":{\"rect\":\"$SettingsPanelTabsRect\",\"anchor\":{\"x\":0.5}},"
	       + "\"children\":" + JoinArray(children) + "}";
}

[[nodiscard]] std::string BuildSectionHeaderRow(std::string_view title) {
	const std::string rowName  = std::string("Row Header ") + std::string(title);
	const std::string textName = std::string("Header ") + std::string(title);

	std::string out;
	out += "{\"type\":\"TableRowWidget\",\"name\":" + JsonQuote(rowName) + ",\"children\":[";
	out += "{\"type\":\"TextBoxWidget\",\"name\":" + JsonQuote(textName) + ",";
	out += "\"fields\":{\"text\":" + JsonQuote(title) + ",\"style\":\"$StyleSettingsTitle\"},";
	out += "\"children\":[{\"type\":\"ImageWidget\",\"name\":\"Divider\",";
	out += "\"fields\":{\"rect\":\"$OptionsDividerRect\",\"filename\":\"PauseMenu\\\\Divider\"}}]}";
	out += "]}";
	return out;
}

[[nodiscard]] std::string BuildCheckboxButton(std::string_view name, std::string_view msgKey, bool checked) {
	const int         normalFrame  = checked ? 4 : 0;
	const int         pressedFrame = checked ? 5 : 1;
	const int         hoveredFrame = checked ? 6 : 3;
	const std::string msg          = std::string("PanelManager:OpenPanel:OLSettings:Toggle_") + std::string(msgKey);

	std::string out;
	out += "{\"type\":\"ButtonWidget\",\"name\":" + JsonQuote(name) + ",\"fields\":{";
	out += "\"rect\":\"$OptionsToggleRect\",";
	out += "\"filename\":\"Lobby\\\\CreateGame\\\\CreateGame_AdvancedCheckbox\",";
	out += "\"sound\":\"cursor_menu_select_hd\",";
	out += "\"normalFrame\":" + std::to_string(normalFrame) + ",";
	out += "\"pressedFrame\":" + std::to_string(pressedFrame) + ",";
	out += "\"disabledFrame\":2,";
	out += "\"hoveredFrame\":" + std::to_string(hoveredFrame) + ",";
	out += "\"onClickMessage\":" + JsonQuote(msg);
	out += "}}";
	return out;
}

[[nodiscard]] std::string BuildCheckboxRow(std::string_view baseName, std::string_view label, std::string_view msgKey,
                                           std::string_view noteName = {}) {
	const std::string base(baseName);
	std::vector<std::string> controlChildren;
	controlChildren.reserve(noteName.empty() ? 2 : 3);
	controlChildren.push_back(BuildCheckboxButton(base + "Unchecked", msgKey, false));
	controlChildren.push_back(BuildCheckboxButton(base + "Checked", msgKey, true));
	if (!noteName.empty()) {
		controlChildren.push_back(
			std::string("{\"type\":\"TextBoxWidget\",\"name\":") + JsonQuote(noteName)
			+ ",\"fields\":{\"rect\":{\"x\":-263,\"y\":-1,\"width\":596,\"height\":72},"
			  "\"style\":\"$StyleSettingsCarousel\",\"text\":\"\"}}");
	}

	std::string out;
	out += "{\"type\":\"TableRowWidget\",\"name\":" + JsonQuote("Row " + base) + ",\"children\":[";
	out += "{\"type\":\"TextBoxWidget\",\"name\":" + JsonQuote(base + "Label") + ",";
	out += "\"fields\":{\"text\":" + JsonQuote(label) + ",\"style\":\"$StyleSettingsText\"}},";
	out += "{\"type\":\"Widget\",\"name\":" + JsonQuote(base + "Container") + ",";
	out += "\"fields\":{\"rect\":\"$OptionsToggleRect\"},";
	out += "\"children\":" + JoinArray(controlChildren) + "}";
	out += "]}";
	return out;
}

[[nodiscard]] std::string BuildCarouselRow(std::string_view baseName, std::string_view label, std::string_view msgKey) {
	const std::string base(baseName);
	const std::string leftMsg  = std::string("PanelManager:OpenPanel:OLSettings:Step_") + std::string(msgKey) + "_Dec";
	const std::string rightMsg = std::string("PanelManager:OpenPanel:OLSettings:Step_") + std::string(msgKey) + "_Inc";

	std::string out;
	out += "{\"type\":\"TableRowWidget\",\"name\":" + JsonQuote("Row " + base) + ",\"children\":[";
	out += "{\"type\":\"TextBoxWidget\",\"name\":" + JsonQuote(base + "Label") + ",";
	out += "\"fields\":{\"text\":" + JsonQuote(label) + ",\"style\":\"$StyleSettingsText\"}},";
	out += "{\"type\":\"Widget\",\"name\":" + JsonQuote(base + "Container") + ",";
	out += "\"fields\":{\"rect\":\"$OptionsCarouselRect\"},\"children\":[";
	out += "{\"type\":\"ButtonWidget\",\"name\":" + JsonQuote(base + "Left") + ",\"fields\":{";
	out += "\"rect\":{\"x\":0,\"y\":14},\"filename\":\"PauseMenu\\\\LeftArrow\",";
	out += "\"hoveredFrame\":3,\"disabledFrame\":2,\"sound\":\"select\",";
	out += "\"onClickMessage\":" + JsonQuote(leftMsg) + "}},";
	out += "{\"type\":\"TextBoxWidget\",\"name\":" + JsonQuote(base + "Value") + ",\"fields\":{";
	out += "\"rect\":{\"x\":72,\"y\":0,\"width\":452,\"height\":72},";
	out += "\"style\":\"$StyleSettingsCarousel\",\"text\":\"\"}},";
	out += "{\"type\":\"ButtonWidget\",\"name\":" + JsonQuote(base + "Right") + ",\"fields\":{";
	out += "\"rect\":{\"x\":536,\"y\":14},\"filename\":\"PauseMenu\\\\RightArrow\",";
	out += "\"hoveredFrame\":3,\"disabledFrame\":2,\"sound\":\"select\",";
	out += "\"onClickMessage\":" + JsonQuote(rightMsg) + "}}";
	out += "]}]}";
	return out;
}

[[nodiscard]] std::string BuildTextInfoRow(std::string_view valueName, std::string_view label) {
	const std::string name(valueName);

	std::string out;
	out += "{\"type\":\"TableRowWidget\",\"name\":" + JsonQuote("Row " + name) + ",\"children\":[";
	out += "{\"type\":\"TextBoxWidget\",\"name\":" + JsonQuote(name + "Label") + ",";
	out += "\"fields\":{\"text\":" + JsonQuote(label) + ",\"style\":\"$StyleSettingsText\"}},";
	out += "{\"type\":\"TextBoxWidget\",\"name\":" + JsonQuote(name) + ",";
	out += "\"fields\":{\"rect\":{\"width\":650,\"height\":72},\"style\":\"$StyleSettingsCarousel\",\"text\":\"\"}}";
	out += "]}";
	return out;
}

[[nodiscard]] std::string BuildMedButton(std::string_view btnName, std::string_view btnText, std::string_view actionKey,
                                         std::string_view pointSize = "$MediumFontSize",
                                         std::string_view textColor = "$LightButtonTextColor") {
	const std::string msg = std::string("PanelManager:OpenPanel:OLSettings:Action_") + std::string(actionKey);

	std::string out;
	out += "{\"type\":\"ButtonWidget\",\"name\":" + JsonQuote(btnName) + ",\"fields\":{";
	out += "\"filename\":\"FrontEnd\\\\HD\\\\Final\\\\FrontEnd_ButtonMed\",";
	out += "\"onClickMessage\":" + JsonQuote(msg) + ",";
	out += "\"textString\":" + JsonQuote(btnText) + ",";
	out += "\"hoveredFrame\":3,\"disabledFrame\":2,\"sound\":\"select\",";
	out += "\"text/style\":\"$StyleFEButtonText\",";
	out += "\"pointSize\":" + JsonQuote(pointSize) + ",";
	out += "\"textColor\":" + JsonQuote(textColor);
	out += "}}";
	return out;
}

[[nodiscard]] std::string BuildActionButtonRow(std::string_view btnName, std::string_view label,
                                               std::string_view btnText, std::string_view actionKey,
                                               std::string_view rowName = {}) {
	const std::string name(btnName);
	const std::string row = rowName.empty() ? ("Row " + name) : std::string(rowName);

	std::string out;
	out += "{\"type\":\"TableRowWidget\",\"name\":" + JsonQuote(row) + ",\"children\":[";
	out += "{\"type\":\"TextBoxWidget\",\"name\":" + JsonQuote(name + "Label") + ",";
	out += "\"fields\":{\"text\":" + JsonQuote(label) + ",\"style\":\"$StyleSettingsText\"}},";
	out += BuildMedButton(btnName, btnText, actionKey);
	out += "]}";
	return out;
}

[[nodiscard]] std::string BuildDualButtonRow(std::string_view leftBtnName, std::string_view leftText,
                                             std::string_view leftAction, std::string_view rightBtnName,
                                             std::string_view rightText, std::string_view rightAction) {
	const std::string leftName(leftBtnName);

	std::string out;
	out += "{\"type\":\"TableRowWidget\",\"name\":" + JsonQuote("Row " + leftName) + ",\"children\":[";
	out += "{\"type\":\"Widget\",\"name\":" + JsonQuote(leftName + "Cell") + ",";
	out += "\"fields\":{\"rect\":{\"x\":0,\"y\":0,\"width\":1000,\"height\":100}},\"children\":[";
	out += BuildMedButton(leftBtnName, leftText, leftAction);
	out += "]},";
	out += BuildMedButton(rightBtnName, rightText, rightAction);
	out += "]}";
	return out;
}

[[nodiscard]] std::string BuildFullWidthTextRow(std::string_view rowName, std::string_view textName,
                                                std::string_view text) {
	std::string out;
	out += "{\"type\":\"TableRowWidget\",\"name\":" + JsonQuote(rowName) + ",\"children\":[";
	out += "{\"type\":\"TextBoxWidget\",\"name\":" + JsonQuote(textName) + ",\"fields\":{";
	out += "\"rect\":{\"x\":0,\"y\":0,\"width\":1680,\"height\":80},";
	out += "\"style\":\"$StyleSettingsText\",";
	out += "\"text\":" + JsonQuote(text);
	out += "}}]}";
	return out;
}

[[nodiscard]] std::string BuildExtensionSlotRow(std::string_view rowPrefix, std::string_view leftPrefix,
                                                std::string_view rightPrefix, size_t index) {
	const std::string idx       = std::to_string(index);
	const std::string rowName   = std::string(rowPrefix) + idx;
	const std::string leftName  = std::string(leftPrefix) + idx;
	const std::string rightName = std::string(rightPrefix) + idx;

	std::string out;
	out += "{\"type\":\"TableRowWidget\",\"name\":" + JsonQuote(rowName) + ",\"children\":[";
	out += "{\"type\":\"TextBoxWidget\",\"name\":" + JsonQuote(leftName) + ",";
	out += "\"fields\":{\"text\":\"\",\"style\":\"$StyleSettingsText\"}},";
	out += "{\"type\":\"TextBoxWidget\",\"name\":" + JsonQuote(rightName) + ",";
	out += "\"fields\":{\"rect\":{\"width\":650,\"height\":72},\"style\":\"$StyleSettingsCarousel\",\"text\":\"\"}}";
	out += "]}";
	return out;
}

[[nodiscard]] std::string BuildTabContentContainer(std::string_view name, const std::vector<std::string>& rows) {
	std::string out;
	out += "{\"type\":\"Widget\",\"name\":" + JsonQuote(name) + ",";
	out += "\"fields\":{\"rect\":\"$OptionsPanelRect\",\"anchor\":{\"x\":0.5}},";
	out += "\"children\":[";
	out += "{\"type\":\"ImageWidget\",\"name\":\"ScrollBarBackground\",";
	out += "\"fields\":{\"rect\":\"$OptionsScrollBarBackgroundRect\",\"anchor\":{\"x\":1.0},";
	out += "\"filename\":\"PauseMenu\\\\VerticalScroll\"},";
	out += "\"children\":[{\"type\":\"ScrollControllerWidget\",\"name\":\"ScrollController\",";
	out += "\"fields\":{\"rect\":\"$OptionsScrollBarRect\",\"anchor\":{\"x\":1.0},";
	out += "\"upArrowFilepath\":\"FrontEnd\\\\HD\\\\Final\\\\FrontEnd_ScrollUpBtn\",";
	out += "\"downArrowFilepath\":\"FrontEnd\\\\HD\\\\Final\\\\FrontEnd_ScrollDownBtn\",";
	out += "\"barFilepath\":\"PauseMenu\\\\VerticalIndicator\",";
	out += "\"viewName\":\"ScrollView\",";
	out += "\"wheelScrollSound\":\"cursor_scroll_hd\",";
	out += "\"buttonScrollSound\":\"cursor_scroll_hd\"}}]},";
	out += "{\"type\":\"ScrollViewWidget\",\"name\":\"ScrollView\",";
	out += "\"fields\":{\"fitToParent\":true,\"scrollControllerName\":\"ScrollController\"},";
	out += "\"children\":[{\"type\":\"TableWidget\",\"name\":\"OptionsTable\",";
	out += "\"fields\":{\"columns\":[\"$OptionsTableColumn1\",\"$OptionsTableColumn2\"],";
	out += "\"rowHeight\":\"$OptionsTableRowHeight\"},";
	out += "\"children\":" + JoinArray(rows) + "}]}";
	out += "]}";
	return out;
}

[[nodiscard]] std::string BuildGeneralTab() {
	std::vector<std::string> rows;
	rows.push_back(BuildSectionHeaderRow("STARTUP"));
	rows.push_back(BuildTextInfoRow("GenActiveModValue", "Active Mod"));
	rows.push_back(BuildActionButtonRow("GenOpenModsBtn", "Mods Folder", "OPEN MODS FOLDER", "OpenModsFolder"));

	rows.push_back(BuildSectionHeaderRow("EXTENSIONS & SAFETY"));
	rows.push_back(BuildCheckboxRow("GenAllowGlobalExt", "Allow Global Extensions *", "AllowGlobalExt",
	                                "GenAllowGlobalExtNote"));
	rows.push_back(BuildCheckboxRow("GenAllowModExt", "Allow Mod Extensions *", "AllowModExt"));
	rows.push_back(BuildCheckboxRow("GenCrashDumps", "Generate Crash Dumps *", "CrashDumps"));
	rows.push_back(BuildCarouselRow("GenFaultPolicy", "Plugin Fault Policy *", "FaultPolicy"));

	rows.push_back(BuildSectionHeaderRow("DIAGNOSTICS & INTERFACE"));
	rows.push_back(BuildCheckboxRow("GenNoDialogs", "Suppress Assertion Dialogs *", "NoDialogs"));
	rows.push_back(BuildCarouselRow("GenLogLevel", "Log Level *", "LogLevel"));
	rows.push_back(BuildCheckboxRow("GenDiagProbes", "Runtime Diagnostics Probes *", "DiagProbes"));
	rows.push_back(BuildCarouselRow("GenHotkey", "Settings Menu Hotkey", "Hotkey"));
	rows.push_back(BuildCheckboxRow("GenShowMpBtn", "Show Multiplayer Button", "ShowMpBtn"));
	rows.push_back(BuildFullWidthTextRow("GenRestartNoteRow", "GenRestartNote", "* Requires restarting D2R."));
	return BuildTabContentContainer("GeneralTabContent", rows);
}

[[nodiscard]] std::string BuildGameplayTab() {
	std::vector<std::string> rows;
	rows.push_back(BuildFullWidthTextRow("GpNoModBannerRow", "GpNoModBanner",
	                                     "Launch with an active mod to edit mod gameplay settings."));

	rows.push_back(BuildSectionHeaderRow("ITEMS"));
	rows.push_back(BuildCheckboxRow("GpGroundSockets", "Show Ground Sockets", "GroundSockets"));
	rows.push_back(BuildCarouselRow("GpFloorItemLimit", "Floor Item Display Limit", "FloorItemLimit"));
	rows.push_back(BuildCheckboxRow("GpItemLevels", "Display Item Levels", "ItemLevels"));
	rows.push_back(BuildCheckboxRow("GpStatRanges", "Item Stat Ranges", "StatRanges"));
	rows.push_back(BuildCheckboxRow("GpMaxSockets", "Maximum Sockets", "MaxSockets"));

	rows.push_back(BuildSectionHeaderRow("STASH"));
	rows.push_back(BuildCarouselRow("GpSharedTabs", "Additional Shared Tabs *", "SharedTabs"));
	rows.push_back(BuildFullWidthTextRow("GpSharedTabsWarnRow", "GpSharedTabsWarn",
	                                     "Values above 500 may increase save load times."));
	rows.push_back(BuildCarouselRow("GpMaterialsLimit", "Materials Limit", "MaterialsLimit"));

	rows.push_back(BuildSectionHeaderRow("SAVES & RULES"));
	rows.push_back(BuildCarouselRow("GpSaveFormat", "Save Format Mode *", "SaveFormat"));
	rows.push_back(BuildCarouselRow("GpAuraEnchanted", "Aura Enchanted Rules", "AuraEnchanted"));
	rows.push_back(BuildCarouselRow("GpBindDemon", "Bind Demon Curse Rules", "BindDemon"));
	rows.push_back(BuildFullWidthTextRow("GpRestartNoteRow", "GpRestartNote", "* Requires restarting D2R."));
	return BuildTabContentContainer("GameplayTabContent", rows);
}

[[nodiscard]] std::string BuildExtensionsTab() {
	std::vector<std::string> rows;
	rows.push_back(BuildSectionHeaderRow("PLUGINS"));
	rows.push_back(BuildDualButtonRow("ExtOpenModPluginsBtn", "MOD PLUGINS", "OpenModPlugins",
	                                  "ExtOpenGlobalPluginsBtn", "GLOBAL PLUGINS", "OpenGlobalPlugins"));
	rows.push_back(BuildFullWidthTextRow("ExtPluginsEmptyRow", "ExtPluginsEmpty", "No plugins loaded."));
	for (size_t i = 0; i < kMaxExtensionPluginSlots; ++i) {
		rows.push_back(BuildExtensionSlotRow("ExtPluginRow", "ExtPluginName", "ExtPluginMeta", i));
	}

	rows.push_back(BuildSectionHeaderRow("MEMORY PATCHES"));
	rows.push_back(BuildDualButtonRow("ExtOpenModPatchesBtn", "MOD PATCHES", "OpenModPatches",
	                                  "ExtOpenGlobalPatchesBtn", "GLOBAL PATCHES", "OpenGlobalPatches"));
	rows.push_back(BuildFullWidthTextRow("ExtPatchesEmptyRow", "ExtPatchesEmpty", "No patches found."));
	for (size_t i = 0; i < kMaxExtensionPatchSlots; ++i) {
		rows.push_back(BuildExtensionSlotRow("ExtPatchRow", "ExtPatchName", "ExtPatchScope", i));
	}
	return BuildTabContentContainer("ExtensionsTabContent", rows);
}

[[nodiscard]] std::string BuildBackupTab() {
	std::vector<std::string> rows;
	rows.push_back(BuildSectionHeaderRow("AUTOMATIC BACKUPS"));
	rows.push_back(BuildCheckboxRow("BkAutoEnabled", "Automatic Backups", "BackupEnabled"));
	rows.push_back(BuildCarouselRow("BkMaxBackups", "Max Backups Per Target", "MaxBackups"));
	rows.push_back(BuildCheckboxRow("BkIncludeStash", "Include Shared Stashes", "IncludeStash"));

	rows.push_back(BuildSectionHeaderRow("SAVE BACKUPS & RESTORE"));
	rows.push_back(BuildFullWidthTextRow("BkInGameBannerRow", "BkInGameBanner",
	                                     "Exit to character select to restore backups."));
	rows.push_back(BuildCarouselRow("BkProfile", "Save Profile", "BackupProfile"));
	rows.push_back(BuildCarouselRow("BkKind", "Target Type", "BackupKind"));
	rows.push_back(BuildCarouselRow("BkTarget", "Target", "BackupTarget"));
	rows.push_back(BuildCarouselRow("BkSnap", "Snapshot", "BackupSnap"));
	rows.push_back(BuildFullWidthTextRow("BkSnapMetaRow", "BkSnapMeta", ""));
	rows.push_back(BuildDualButtonRow("BkOpenFolderBtn", "OPEN FOLDER", "OpenBackupFolder", "BkRefreshBtn", "REFRESH",
	                                  "RefreshBackups"));
	rows.push_back(BuildDualButtonRow("BkCreateBtn", "CREATE BACKUP", "CreateBackup", "BkRestoreBtn", "RESTORE",
	                                  "RestoreBackup"));
	rows.push_back(BuildDualButtonRow("BkDeleteBtn", "DELETE", "DeleteBackup", "BkConfirmCancelBtn", "CANCEL",
	                                  "CancelBackupConfirm"));
	rows.push_back(BuildFullWidthTextRow("BkStatusRow", "BkStatusText", ""));
	return BuildTabContentContainer("BackupTabContent", rows);
}

[[nodiscard]] std::string BuildAboutTab() {
	std::vector<std::string> rows;
	rows.push_back(BuildSectionHeaderRow("OVERVIEW"));
	rows.push_back(BuildFullWidthTextRow(
		"AbOverviewRow", "AbOverviewText",
		"OpenLoader is an open-source, clean-room plugin loader and compatibility runtime for Diablo II: Resurrected."));
	rows.push_back(
		BuildDualButtonRow("AbGitHubBtn", "GITHUB", "OpenGitHub", "AbIssueBtn", "REPORT ISSUE", "OpenIssue"));

	rows.push_back(BuildSectionHeaderRow("VERSION"));
	rows.push_back(BuildTextInfoRow("AbLoaderVersion", "Loader Version"));
	rows.push_back(BuildTextInfoRow("AbGitCommit", "Git Commit"));
	rows.push_back(BuildTextInfoRow("AbPlatform", "Platform"));
	rows.push_back(BuildTextInfoRow("AbGameRoot", "Game Root"));

	rows.push_back(BuildSectionHeaderRow("ACTIVE MOD"));
	rows.push_back(BuildTextInfoRow("AbModName", "Mod Name"));
	rows.push_back(BuildTextInfoRow("AbModMeta", "Version & Author"));
	rows.push_back(BuildTextInfoRow("AbModSavePath", "Save Path"));
	rows.push_back(BuildTextInfoRow("AbModDesc", "Description"));
	rows.push_back(BuildActionButtonRow("AbModWebsiteBtn", "Mod Website", "OPEN WEBSITE", "OpenModWebsite",
	                                    "AbModWebsiteRow"));

	rows.push_back(BuildSectionHeaderRow("LICENSES & NOTICES"));
	rows.push_back(BuildFullWidthTextRow(
		"AbLicenseSummaryRow", "AbLicenseSummary",
		"OpenLoader is licensed under LGPL-3.0-or-later. Includes toml++ (MIT), Lua 5.4.7 (MIT), and Monocypher 4.0.2 (CC0 / BSD-2-Clause)."));
	rows.push_back(
		BuildDualButtonRow("AbLicenseBtn", "LICENSE", "OpenLicense", "AbNoticesBtn", "NOTICES", "OpenNotices"));
	rows.push_back(BuildFullWidthTextRow(
		"AbDisclaimerRow", "AbDisclaimer",
		"OpenLoader is an independent, community-developed project and is not affiliated with or endorsed by Blizzard Entertainment."));
	return BuildTabContentContainer("AboutTabContent", rows);
}

[[nodiscard]] std::string BuildStatusBanner() {
	std::string out;
	out += "{\"type\":\"TextBoxWidget\",\"name\":\"OlStatusBanner\",\"fields\":{";
	out += "\"anchor\":{\"x\":0.5},";
	out += "\"rect\":{\"x\":-865,\"y\":1705,\"width\":1730,\"height\":60},";
	out += "\"text\":\"\",";
	out += "\"style\":{\"fontColor\":\"$FontColorLightGold\",\"pointSize\":\"$MediumFontSize\",";
	out += "\"spacing\":\"$ReducedSpacing\",\"alignment\":{\"h\":\"center\",\"v\":\"center\"},";
	out += "\"options\":{\"lineWrap\":true}}";
	out += "}}";
	return out;
}

[[nodiscard]] std::string BuildFooterBar() {
	std::vector<std::string> buttons;
	buttons.reserve(3);
	buttons.push_back(BuildMedButton("OlAcceptButton", "APPLY", "Apply", "$MediumLargeFontSize",
	                                 "$LightButtonTextColor"));
	buttons.push_back(BuildMedButton("OlDefaultButton", "DEFAULT", "Default", "$MediumLargeFontSize",
	                                 "$FontColorLightGold"));
	buttons.push_back(BuildMedButton("OlCancelButton", "DISCARD", "Discard", "$MediumLargeFontSize",
	                                 "$LightButtonTextColor"));

	std::string out;
	out += "{\"type\":\"TableWidget\",\"name\":\"OlFooterBar\",\"fields\":{";
	out += "\"anchor\":{\"x\":0.5,\"y\":0},";
	out += "\"rect\":{\"x\":-750,\"y\":1800},";
	out += "\"columns\":[";
	out += "{\"width\":500,\"alignment\":{\"h\":\"center\",\"v\":\"center\"}},";
	out += "{\"width\":500,\"alignment\":{\"h\":\"center\",\"v\":\"center\"}},";
	out += "{\"width\":500,\"alignment\":{\"h\":\"center\",\"v\":\"center\"}}";
	out += "],";
	out += "\"rowHeight\":120,\"cellPadding\":{\"left\":0,\"right\":0}},";
	out += "\"children\":[{\"type\":\"TableRowWidget\",\"name\":\"Row\",\"children\":" + JoinArray(buttons) + "}]";
	out += "}";
	return out;
}

}

std::string BuildOpenLoaderSettingsPanelJson() {
	std::vector<std::string> anchorChildren;
	anchorChildren.reserve(8);
	anchorChildren.push_back(BuildTabsContainer());
	anchorChildren.push_back(BuildGeneralTab());
	anchorChildren.push_back(BuildGameplayTab());
	anchorChildren.push_back(BuildExtensionsTab());
	anchorChildren.push_back(BuildBackupTab());
	anchorChildren.push_back(BuildAboutTab());
	anchorChildren.push_back(BuildStatusBanner());
	anchorChildren.push_back(BuildFooterBar());

	std::string out;
	out += "{\"type\":\"Panel\",\"name\":" + JsonQuote(kSettingsPanelName) + ",";
	out += "\"fields\":{\"priority\":9004,\"fitToParent\":true},";
	out += "\"children\":[{\"type\":\"Widget\",\"name\":\"Anchor\",";
	out += "\"fields\":{\"fitToParent\":true},";
	out += "\"children\":" + JoinArray(anchorChildren) + "}]}";
	return out;
}

}
