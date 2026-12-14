#include <openloader/core/settings_ui_layout.h>

#include <array>
#include <cstddef>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::core {

namespace {

struct NavLinks {
	std::string_view up;
	std::string_view down;
	std::string_view left;
	std::string_view right;
};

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

[[nodiscard]] std::string BuildNavField(const NavLinks& nav) {
	std::vector<std::string> entries;
	entries.reserve(4);
	if (!nav.up.empty()) {
		entries.push_back("\"up\":{\"name\":" + JsonQuote(nav.up) + "}");
	}
	if (!nav.down.empty()) {
		entries.push_back("\"down\":{\"name\":" + JsonQuote(nav.down) + "}");
	}
	if (!nav.left.empty()) {
		entries.push_back("\"left\":{\"name\":" + JsonQuote(nav.left) + "}");
	}
	if (!nav.right.empty()) {
		entries.push_back("\"right\":{\"name\":" + JsonQuote(nav.right) + "}");
	}
	if (entries.empty()) {
		return {};
	}
	std::string out = ",\"navigation\":{";
	for (size_t i = 0; i < entries.size(); ++i) {
		if (i > 0) {
			out += ",";
		}
		out += entries[i];
	}
	out += "}";
	return out;
}

[[nodiscard]] std::string BuildTabsBar(bool controllerMode) {
	constexpr std::array<const char*, 6> kTabLabels = {
		"GAME CREATION",
		"GENERAL",
		"GAMEPLAY",
		"EXTENSIONS",
		"BACKUP",
		"ABOUT",
	};

	std::vector<std::string> quotedLabels;
	std::vector<std::string> quotedMessages;
	quotedLabels.reserve(kTabLabels.size());
	quotedMessages.reserve(kTabLabels.size());
	for (size_t i = 0; i < kTabLabels.size(); ++i) {
		quotedLabels.push_back(JsonQuote(kTabLabels[i]));
		quotedMessages.push_back(JsonQuote("PanelManager:OpenPanel:OLSettings:Tab" + std::to_string(i)));
	}

	// Controller mode narrows tabs to 268px so 6 centered tabs leave room for LT/RT prompts at x=20 and x=1710.
	const int tabWidth = controllerMode ? 268 : 284;

	std::string out;
	out += "{\"type\":\"TabBarWidget\",\"name\":\"OlTabsBar\",\"fields\":{";
	out += "\"rect\":\"$SettingsPanelTabsRect\",";
	out += "\"anchor\":{\"x\":0.5},";
	out += "\"tabCount\":6,";
	out += "\"tabSize\":{\"x\":" + std::to_string(tabWidth) + ",\"y\":121},";
	out += "\"tabPadding\":{\"x\":2,\"y\":0},";
	out += "\"unavailableTabsLeaveGaps\":false,";
	out += "\"tabSizingMethod\":\"fixedCenter\",";
	out += "\"filename\":\"Controller/Panel/Stash/V2/StashTabs\",";
	out += "\"inactiveFrames\":[1,1,1,1,1,1],";
	out += "\"activeFrames\":[0,0,0,0,0,0],";
	out += "\"activeTextColor\":\"$TabsActiveTextColor\",";
	out += "\"inactiveTextColor\":\"$TabsInactiveTextColor\",";
	out += "\"tabTextOffset\":{\"x\":0,\"y\":-4},";
	out += "\"textStyle\":{\"options\":{\"lineWrap\":true},\"pointSize\":\"$SmallFontSize\",";
	out += "\"alignment\":{\"h\":\"center\",\"v\":\"center\"},\"fontColor\":\"$FontColorWhite\",";
	out += "\"spacing\":{\"leading\":0.9,\"kerning\":0.85}},";
	out += "\"textStrings\":" + JoinArray(quotedLabels) + ",";
	out += "\"tabMessages\":" + JoinArray(quotedMessages) + ",";
	out += "\"enableControllerTabSwitching\":true,";
	if (controllerMode) {
		out += "\"tabLeftIndicatorPosition\":{\"x\":20,\"y\":-4},";
		out += "\"tabRightIndicatorPosition\":{\"x\":1710,\"y\":-4},";
	}
	out += "\"truncateText\":true,";
	out += "\"showFullTextWhenTabActive\":false";
	out += "}}";
	return out;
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

[[nodiscard]] std::string BuildCheckboxButton(std::string_view baseName, std::string_view msgKey, const NavLinks& nav) {
	const std::string base(baseName);
	const std::string msg = std::string("PanelManager:OpenPanel:OLSettings:Toggle_") + std::string(msgKey);

	std::string out;
	out += "{\"type\":\"ButtonWidget\",\"name\":" + JsonQuote(base) + ",\"fields\":{";
	out += "\"rect\":\"$OptionsToggleRect\",";
	out += "\"filename\":\"Lobby\\\\CreateGame\\\\CreateGame_AdvancedCheckbox\",";
	out += "\"sound\":\"cursor_menu_select_hd\",";
	out += "\"focusIndicatorFilename\":\"$OptionsToggleFocusIndicatorFilename\",";
	out += "\"focusIndicatorPadding\":\"$OptionsToggleFocusIndicatorPadding\",";
	out += "\"focusIndicatorOffset\":{\"x\":0,\"y\":-4},";
	out += "\"normalFrame\":0,";
	out += "\"pressedFrame\":1,";
	out += "\"disabledFrame\":2,";
	out += "\"hoveredFrame\":3,";
	out += "\"onClickMessage\":" + JsonQuote(msg);
	out += BuildNavField(nav);
	out += "},\"children\":[";
	out += "{\"type\":\"ImageWidget\",\"name\":" + JsonQuote(base + "Checked") + ",\"fields\":{";
	out += "\"rect\":{\"x\":0,\"y\":0},";
	out += "\"filename\":\"Lobby\\\\CreateGame\\\\CreateGame_AdvancedCheckbox\",";
	out += "\"frame\":4,\"visible\":false}}";
	out += "]}";
	return out;
}

[[nodiscard]] std::string BuildCheckboxRow(std::string_view baseName, std::string_view label, std::string_view msgKey,
                                           const NavLinks& nav, std::string_view noteName = {}) {
	const std::string        base(baseName);
	std::vector<std::string> controlChildren;
	controlChildren.reserve(noteName.empty() ? 1 : 2);
	controlChildren.push_back(BuildCheckboxButton(base, msgKey, nav));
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

// leftNav.right and rightNav.left are filled in with the row's other arrow.
[[nodiscard]] std::string BuildCarouselRowNav(std::string_view baseName, std::string_view label,
                                              std::string_view msgKey, NavLinks leftNav, NavLinks rightNav,
                                              std::string_view rowName = {}) {
	const std::string base(baseName);
	const std::string row       = rowName.empty() ? ("Row " + base) : std::string(rowName);
	const std::string leftName  = base + "Left";
	const std::string rightName = base + "Right";
	const std::string leftMsg   = std::string("PanelManager:OpenPanel:OLSettings:Step_") + std::string(msgKey) + "_Dec";
	const std::string rightMsg  = std::string("PanelManager:OpenPanel:OLSettings:Step_") + std::string(msgKey) + "_Inc";
	leftNav.right               = rightName;
	rightNav.left               = leftName;

	std::string out;
	out += "{\"type\":\"TableRowWidget\",\"name\":" + JsonQuote(row) + ",\"children\":[";
	out += "{\"type\":\"TextBoxWidget\",\"name\":" + JsonQuote(base + "Label") + ",";
	out += "\"fields\":{\"text\":" + JsonQuote(label) + ",\"style\":\"$StyleSettingsText\"}},";
	out += "{\"type\":\"Widget\",\"name\":" + JsonQuote(base + "Container") + ",";
	out += "\"fields\":{\"rect\":\"$OptionsCarouselRect\"},\"children\":[";
	out += "{\"type\":\"ButtonWidget\",\"name\":" + JsonQuote(leftName) + ",\"fields\":{";
	out += "\"rect\":{\"x\":0,\"y\":14},\"filename\":\"PauseMenu\\\\LeftArrow\",";
	out += "\"focusIndicatorFilename\":\"Controller/HoverImages/SmallArrowL_Hover\",";
	out += "\"hoveredFrame\":3,\"disabledFrame\":2,\"sound\":\"select\",";
	out += "\"onClickMessage\":" + JsonQuote(leftMsg) + BuildNavField(leftNav) + "}},";
	out += "{\"type\":\"TextBoxWidget\",\"name\":" + JsonQuote(base + "Value") + ",\"fields\":{";
	out += "\"rect\":{\"x\":72,\"y\":0,\"width\":452,\"height\":72},";
	out += "\"style\":\"$StyleSettingsCarousel\",\"text\":\"\"}},";
	out += "{\"type\":\"ButtonWidget\",\"name\":" + JsonQuote(rightName) + ",\"fields\":{";
	out += "\"rect\":{\"x\":536,\"y\":14},\"filename\":\"PauseMenu\\\\RightArrow\",";
	out += "\"focusIndicatorFilename\":\"Controller/HoverImages/SmallArrowR_Hover\",";
	out += "\"hoveredFrame\":3,\"disabledFrame\":2,\"sound\":\"select\",";
	out += "\"onClickMessage\":" + JsonQuote(rightMsg) + BuildNavField(rightNav) + "}}";
	out += "]}]}";
	return out;
}

[[nodiscard]] std::string BuildCarouselRow(std::string_view baseName, std::string_view label, std::string_view msgKey,
                                           std::string_view upTarget, std::string_view downLeftTarget,
                                           std::string_view downRightTarget = {}) {
	const std::string_view rightDown = downRightTarget.empty() ? downLeftTarget : downRightTarget;
	return BuildCarouselRowNav(baseName, label, msgKey, {upTarget, downLeftTarget, {}, {}},
	                           {upTarget, rightDown, {}, {}});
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

constexpr int kDefaultTableRowHeight = 100;
constexpr int kCompactTextRowHeight  = 60;
constexpr int kSmallButtonHeight     = 93;

[[nodiscard]] std::string BuildButton(std::string_view btnName, std::string_view btnText, std::string_view actionKey,
                                      const NavLinks& nav, std::string_view filename,
                                      std::string_view focusIndicatorFilename,
                                      std::string_view pointSize = "$MediumFontSize",
                                      std::string_view textColor = "$LightButtonTextColor",
                                      std::optional<int> rectY = std::nullopt) {
	const std::string msg = std::string("PanelManager:OpenPanel:OLSettings:Action_") + std::string(actionKey);

	std::string out;
	out += "{\"type\":\"ButtonWidget\",\"name\":" + JsonQuote(btnName) + ",\"fields\":{";
	if (rectY.has_value()) {
		out += "\"rect\":{\"x\":0,\"y\":" + std::to_string(*rectY) + "},";
	}
	out += "\"filename\":" + JsonQuote(filename) + ",";
	out += "\"focusIndicatorFilename\":" + JsonQuote(focusIndicatorFilename) + ",";
	out += "\"onClickMessage\":" + JsonQuote(msg) + ",";
	out += "\"textString\":" + JsonQuote(btnText) + ",";
	out += "\"hoveredFrame\":3,\"disabledFrame\":2,\"sound\":\"select\",";
	out += "\"text/style\":\"$StyleFEButtonText\",";
	out += "\"pointSize\":" + JsonQuote(pointSize) + ",";
	out += "\"textColor\":" + JsonQuote(textColor);
	out += BuildNavField(nav);
	out += "}}";
	return out;
}

[[nodiscard]] std::string BuildMedButton(std::string_view btnName, std::string_view btnText, std::string_view actionKey,
                                         const NavLinks& nav, std::string_view pointSize = "$MediumFontSize",
                                         std::string_view textColor = "$LightButtonTextColor") {
	return BuildButton(btnName, btnText, actionKey, nav, "FrontEnd\\HD\\Final\\FrontEnd_ButtonMed",
	                   "Controller/HoverImages/FrontEndButtonMed", pointSize, textColor);
}

[[nodiscard]] std::string BuildSmallButton(std::string_view btnName, std::string_view btnText,
                                           std::string_view actionKey, const NavLinks& nav,
                                           std::optional<int> rectY = std::nullopt,
                                           std::string_view pointSize = "$MediumFontSize",
                                           std::string_view textColor = "$LightButtonTextColor") {
	return BuildButton(btnName, btnText, actionKey, nav, "FrontEnd\\HD\\Final\\FrontEnd_ButtonSmall",
	                   "Controller/HoverImages/FrontEndButtonSmall_Hover", pointSize, textColor, rectY);
}

[[nodiscard]] std::string BuildActionButtonRow(std::string_view btnName, std::string_view label,
                                               std::string_view btnText, std::string_view actionKey,
                                               const NavLinks& nav, std::string_view rowName = {}) {
	const std::string name(btnName);
	const std::string row = rowName.empty() ? ("Row " + name) : std::string(rowName);

	std::string out;
	out += "{\"type\":\"TableRowWidget\",\"name\":" + JsonQuote(row) + ",\"children\":[";
	out += "{\"type\":\"TextBoxWidget\",\"name\":" + JsonQuote(name + "Label") + ",";
	out += "\"fields\":{\"text\":" + JsonQuote(label) + ",\"style\":\"$StyleSettingsText\"}},";
	out += BuildSmallButton(btnName, btnText, actionKey, nav);
	out += "]}";
	return out;
}

[[nodiscard]] std::string BuildDualButtonRow(std::string_view leftBtnName, std::string_view leftText,
                                             std::string_view leftAction, const NavLinks& leftNav,
                                             std::string_view rightBtnName, std::string_view rightText,
                                             std::string_view rightAction, const NavLinks& rightNav) {
	const std::string leftName(leftBtnName);
	const int         leftRectY = (kDefaultTableRowHeight - kSmallButtonHeight) / 2;

	std::string out;
	out += "{\"type\":\"TableRowWidget\",\"name\":" + JsonQuote("Row " + leftName) + ",\"children\":[";
	out += "{\"type\":\"Widget\",\"name\":" + JsonQuote(leftName + "Cell") + ",";
	out += "\"fields\":{\"rect\":{\"x\":0,\"y\":0,\"width\":1000,\"height\":" + std::to_string(kDefaultTableRowHeight) +
	       "}},\"children\":[";
	out += BuildSmallButton(leftBtnName, leftText, leftAction, leftNav, leftRectY);
	out += "]},";
	out += BuildSmallButton(rightBtnName, rightText, rightAction, rightNav);
	out += "]}";
	return out;
}

[[nodiscard]] std::string BuildFullWidthTextRow(std::string_view rowName, std::string_view textName,
                                                std::string_view text, int rowHeight = 0) {
	const int textHeight = rowHeight > 0 ? rowHeight : 80;

	std::string out;
	out += "{\"type\":\"TableRowWidget\",\"name\":" + JsonQuote(rowName) + ",";
	if (rowHeight > 0) {
		out += "\"fields\":{\"rect\":{\"height\":" + std::to_string(rowHeight) + "}},";
	}
	out += "\"children\":[";
	out += "{\"type\":\"TextBoxWidget\",\"name\":" + JsonQuote(textName) + ",\"fields\":{";
	out += "\"rect\":{\"x\":0,\"y\":0,\"width\":1680,\"height\":" + std::to_string(textHeight) + "},";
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
	// ScrollViewWidget and ScrollControllerWidget resolve peer names from the enclosing Panel, so each tab needs unique names.
	const std::string prefix(name);
	const std::string scrollBarBgName      = prefix + "ScrollBarBackground";
	const std::string scrollControllerName = prefix + "ScrollController";
	const std::string scrollViewName       = prefix + "ScrollView";
	const std::string tableName            = prefix + "OptionsTable";

	std::string out;
	out += "{\"type\":\"Widget\",\"name\":" + JsonQuote(name) + ",";
	out += "\"fields\":{\"rect\":\"$OptionsPanelRect\",\"anchor\":{\"x\":0.5}},";
	out += "\"children\":[";
	out += "{\"type\":\"ImageWidget\",\"name\":" + JsonQuote(scrollBarBgName) + ",";
	out += "\"fields\":{\"rect\":\"$OptionsScrollBarBackgroundRect\",\"anchor\":{\"x\":1.0},";
	out += "\"filename\":\"PauseMenu\\\\VerticalScroll\"},";
	out += "\"children\":[{\"type\":\"ScrollControllerWidget\",\"name\":" + JsonQuote(scrollControllerName) + ",";
	out += "\"fields\":{\"rect\":\"$OptionsScrollBarRect\",\"anchor\":{\"x\":1.0},";
	out += "\"upArrowFilepath\":\"FrontEnd\\\\HD\\\\Final\\\\FrontEnd_ScrollUpBtn\",";
	out += "\"downArrowFilepath\":\"FrontEnd\\\\HD\\\\Final\\\\FrontEnd_ScrollDownBtn\",";
	out += "\"barFilepath\":\"PauseMenu\\\\VerticalIndicator\",";
	out += "\"viewName\":" + JsonQuote(scrollViewName) + ",";
	out += "\"wheelScrollSound\":\"cursor_scroll_hd\",";
	out += "\"buttonScrollSound\":\"cursor_scroll_hd\"}}]},";
	out += "{\"type\":\"ScrollViewWidget\",\"name\":" + JsonQuote(scrollViewName) + ",";
	out += "\"fields\":{\"fitToParent\":true,\"scrollControllerName\":" + JsonQuote(scrollControllerName) + "},";
	out += "\"children\":[{\"type\":\"TableWidget\",\"name\":" + JsonQuote(tableName) + ",";
	out += "\"fields\":{\"columns\":[\"$OptionsTableColumn1\",\"$OptionsTableColumn2\"],";
	out += "\"rowHeight\":\"$OptionsTableRowHeight\"},";
	out += "\"children\":" + JoinArray(rows) + "}]}";
	out += "]}";
	return out;
}

[[nodiscard]] std::string BuildGeneralTab(bool controllerMode) {
	const std::string_view footerTarget = controllerMode ? std::string_view {} : std::string_view("OlDefaultButton");

	std::vector<std::string> rows;
	rows.push_back(BuildSectionHeaderRow("STARTUP"));
	rows.push_back(BuildTextInfoRow("GenActiveModValue", "Active Mod"));
	rows.push_back(BuildActionButtonRow("GenOpenModsBtn", "Mods Folder", "OPEN MODS FOLDER", "OpenModsFolder",
	                                    {{}, "GenAllowGlobalExt", {}, {}}));

	rows.push_back(BuildSectionHeaderRow("EXTENSIONS & SAFETY"));
	rows.push_back(BuildCheckboxRow("GenAllowGlobalExt", "Allow Global Extensions *", "AllowGlobalExt",
	                                {"GenOpenModsBtn", "GenAllowModExt", {}, {}}, "GenAllowGlobalExtNote"));
	rows.push_back(BuildCheckboxRow("GenAllowModExt", "Allow Mod Extensions *", "AllowModExt",
	                                {"GenAllowGlobalExt", "GenCrashDumps", {}, {}}));
	rows.push_back(BuildCheckboxRow("GenCrashDumps", "Generate Crash Dumps *", "CrashDumps",
	                                {"GenAllowModExt", "GenFaultPolicyLeft", {}, {}}));
	rows.push_back(BuildCarouselRow("GenFaultPolicy", "Plugin Fault Policy *", "FaultPolicy", "GenCrashDumps",
	                                "GenNoDialogs"));

	rows.push_back(BuildSectionHeaderRow("DIAGNOSTICS & INTERFACE"));
	rows.push_back(BuildCheckboxRow("GenNoDialogs", "Suppress Assertion Dialogs *", "NoDialogs",
	                                {"GenFaultPolicyLeft", "GenLogLevelLeft", {}, {}}));
	rows.push_back(BuildCarouselRow("GenLogLevel", "Log Level *", "LogLevel", "GenNoDialogs", "GenDiagProbes"));
	rows.push_back(BuildCheckboxRow("GenDiagProbes", "Runtime Diagnostics Probes *", "DiagProbes",
	                                {"GenLogLevelLeft", "GenHotkeyLeft", {}, {}}));
	rows.push_back(BuildCarouselRow("GenHotkey", "Settings Menu Hotkey", "Hotkey", "GenDiagProbes", "GenShowMpBtn"));
	rows.push_back(BuildCheckboxRow("GenShowMpBtn", "Show Multiplayer Button", "ShowMpBtn",
	                                {"GenHotkeyLeft", footerTarget, {}, {}}));
	rows.push_back(BuildFullWidthTextRow("GenRestartNoteRow", "GenRestartNote", "* Requires restarting D2R."));
	return BuildTabContentContainer("GeneralTabContent", rows);
}

[[nodiscard]] std::string BuildGameplayTab(bool controllerMode) {
	const std::string_view footerTarget = controllerMode ? std::string_view {} : std::string_view("OlDefaultButton");

	std::vector<std::string> rows;
	rows.push_back(BuildFullWidthTextRow("GpNoModBannerRow", "GpNoModBanner",
	                                     "Launch with an active mod to edit mod gameplay settings."));

	rows.push_back(BuildSectionHeaderRow("ITEMS"));
	rows.push_back(BuildCheckboxRow("GpGroundSockets", "Show Ground Sockets", "GroundSockets",
	                                {{}, "GpFloorItemLimitLeft", {}, {}}));
	rows.push_back(BuildCarouselRow("GpFloorItemLimit", "Floor Item Display Limit", "FloorItemLimit",
	                                "GpGroundSockets", "GpItemLevels"));
	rows.push_back(BuildCheckboxRow("GpItemLevels", "Display Item Levels", "ItemLevels",
	                                {"GpFloorItemLimitLeft", "GpStatRanges", {}, {}}));
	rows.push_back(BuildCheckboxRow("GpStatRanges", "Item Stat Ranges", "StatRanges",
	                                {"GpItemLevels", "GpMaxSockets", {}, {}}));
	rows.push_back(BuildCheckboxRow("GpMaxSockets", "Maximum Sockets", "MaxSockets",
	                                {"GpStatRanges", "GpSharedTabsLeft", {}, {}}));

	rows.push_back(BuildSectionHeaderRow("STASH"));
	rows.push_back(BuildCarouselRow("GpSharedTabs", "Additional Shared Tabs *", "SharedTabs", "GpMaxSockets",
	                                "GpMaterialsLimitLeft"));
	rows.push_back(BuildFullWidthTextRow("GpSharedTabsWarnRow", "GpSharedTabsWarn",
	                                     "Values above 500 may increase save load times."));
	rows.push_back(BuildCarouselRow("GpMaterialsLimit", "Materials Limit", "MaterialsLimit", "GpSharedTabsLeft",
	                                "GpSaveFormatLeft"));

	rows.push_back(BuildSectionHeaderRow("SAVES & RULES"));
	rows.push_back(BuildCarouselRow("GpSaveFormat", "Save Format Mode *", "SaveFormat", "GpMaterialsLimitLeft",
	                                "GpAuraEnchantedLeft"));
	rows.push_back(BuildCarouselRow("GpAuraEnchanted", "Aura Enchanted Rules", "AuraEnchanted", "GpSaveFormatLeft",
	                                "GpBindDemonLeft"));
	rows.push_back(BuildCarouselRow("GpBindDemon", "Bind Demon Curse Rules", "BindDemon", "GpAuraEnchantedLeft",
	                                footerTarget));
	rows.push_back(BuildFullWidthTextRow("GpRestartNoteRow", "GpRestartNote", "* Requires restarting D2R."));
	return BuildTabContentContainer("GameplayTabContent", rows);
}

// One vertical focus stop: the row's left-column widget and, for two-widget rows, its right one.
struct NavStop {
	std::string left;
	std::string right;
};

struct NavColumn {
	NavLinks left;
	NavLinks right;
};

// Up/down follow the stop list; a right widget goes to the neighbour's right widget when it has one.
[[nodiscard]] NavColumn StopNav(const std::vector<NavStop>& stops, size_t at) {
	const NavStop* prev = at > 0 ? &stops[at - 1] : nullptr;
	const NavStop* next = at + 1 < stops.size() ? &stops[at + 1] : nullptr;
	const NavStop& self = stops[at];
	const auto     side = [](const NavStop* s, bool right) -> std::string_view {
		if (s == nullptr) {
			return {};
		}
		return right && !s->right.empty() ? std::string_view(s->right) : std::string_view(s->left);
	};
	NavColumn out;
	out.left  = {side(prev, false), side(next, false), {}, self.right};
	out.right = {side(prev, true), side(next, true), self.left, {}};
	return out;
}

[[nodiscard]] std::string PluginSlotName(std::string_view prefix, size_t slot, std::string_view suffix = {}) {
	return std::string(prefix) + std::to_string(slot) + std::string(suffix);
}

[[nodiscard]] std::string BuildExtensionsTab(bool controllerMode) {
	// The sync never hides or deactivates a linked widget, except unused setting slots, which sit last in the chain.
	std::vector<NavStop> stops;
	stops.reserve(5 + kMaxExtensionPluginSettingSlots + 1);
	stops.push_back({"ExtOpenModPluginsBtn", "ExtOpenGlobalPluginsBtn"});
	stops.push_back({"ExtOpenModPatchesBtn", "ExtOpenGlobalPatchesBtn"});
	stops.push_back({"ExtPlgPageLeft", "ExtPlgPageRight"});
	stops.push_back({"ExtPlgSectionLeft", "ExtPlgSectionRight"});
	stops.push_back({"ExtPlgShowAdvanced", {}});
	constexpr size_t kFirstSlotStop = 5;
	for (size_t i = 0; i < kMaxExtensionPluginSettingSlots; ++i) {
		stops.push_back({PluginSlotName("ExtPlgSlot", i, "Left"), PluginSlotName("ExtPlgSlot", i, "Right")});
	}
	if (!controllerMode) {
		stops.push_back({"OlDefaultButton", {}});
	}

	std::vector<std::string> rows;
	rows.push_back(BuildSectionHeaderRow("EXTENSIONS"));
	const NavColumn plugins = StopNav(stops, 0);
	rows.push_back(BuildDualButtonRow("ExtOpenModPluginsBtn", "MOD PLUGINS", "OpenModPlugins", plugins.left,
	                                  "ExtOpenGlobalPluginsBtn", "GLOBAL PLUGINS", "OpenGlobalPlugins",
	                                  plugins.right));
	const NavColumn patches = StopNav(stops, 1);
	rows.push_back(BuildDualButtonRow("ExtOpenModPatchesBtn", "MOD PATCHES", "OpenModPatches", patches.left,
	                                  "ExtOpenGlobalPatchesBtn", "GLOBAL PATCHES", "OpenGlobalPatches",
	                                  patches.right));

	rows.push_back(BuildSectionHeaderRow("PLUGIN SETTINGS"));
	const NavColumn page = StopNav(stops, 2);
	rows.push_back(BuildCarouselRowNav("ExtPlgPage", "Settings Page", "PluginPage", page.left, page.right));
	const NavColumn section = StopNav(stops, 3);
	rows.push_back(BuildCarouselRowNav("ExtPlgSection", "Settings Group", "PluginSection", section.left, section.right));
	rows.push_back(
		BuildCheckboxRow("ExtPlgShowAdvanced", "Show Advanced Settings", "PluginShowAdvanced", StopNav(stops, 4).left));
	rows.push_back(BuildFullWidthTextRow("ExtPlgHelpRow", "ExtPlgHelp", "", kCompactTextRowHeight));
	rows.push_back(BuildFullWidthTextRow("ExtPlgRestartNoteRow", "ExtPlgRestartNote", "* Requires restarting D2R."));
	for (size_t i = 0; i < kMaxExtensionPluginSettingSlots; ++i) {
		const NavColumn slot = StopNav(stops, kFirstSlotStop + i);
		rows.push_back(BuildCarouselRowNav(PluginSlotName("ExtPlgSlot", i), "", "PluginSetting_" + std::to_string(i),
		                                   slot.left, slot.right, PluginSlotName("ExtPlgSlotRow", i)));
	}

	rows.push_back(BuildSectionHeaderRow("PLUGINS"));
	rows.push_back(BuildFullWidthTextRow("ExtPluginsEmptyRow", "ExtPluginsEmpty", "No plugins loaded."));
	for (size_t i = 0; i < kMaxExtensionPluginSlots; ++i) {
		rows.push_back(BuildExtensionSlotRow("ExtPluginRow", "ExtPluginName", "ExtPluginMeta", i));
	}

	rows.push_back(BuildSectionHeaderRow("MEMORY PATCHES"));
	rows.push_back(BuildFullWidthTextRow("ExtPatchesEmptyRow", "ExtPatchesEmpty", "No patches found."));
	for (size_t i = 0; i < kMaxExtensionPatchSlots; ++i) {
		rows.push_back(BuildExtensionSlotRow("ExtPatchRow", "ExtPatchName", "ExtPatchScope", i));
	}
	return BuildTabContentContainer("ExtensionsTabContent", rows);
}

[[nodiscard]] std::string BuildBackupTab(bool controllerMode) {
	const std::string_view footerTarget = controllerMode ? std::string_view {} : std::string_view("OlDefaultButton");

	std::vector<std::string> rows;
	rows.push_back(BuildSectionHeaderRow("AUTOMATIC BACKUPS"));
	rows.push_back(BuildCheckboxRow("BkAutoEnabled", "Automatic Backups", "BackupEnabled",
	                                {{}, "BkMaxBackupsLeft", {}, {}}));
	rows.push_back(BuildCarouselRow("BkMaxBackups", "Max Backups Per Target", "MaxBackups", "BkAutoEnabled",
	                                "BkIncludeStash"));
	rows.push_back(BuildCheckboxRow("BkIncludeStash", "Include Shared Stashes", "IncludeStash",
	                                {"BkMaxBackupsLeft", "BkProfileLeft", {}, {}}));

	rows.push_back(BuildSectionHeaderRow("SAVE BACKUPS & RESTORE"));
	rows.push_back(BuildCarouselRow("BkProfile", "Save Profile", "BackupProfile", "BkIncludeStash", "BkKindLeft"));
	rows.push_back(BuildCarouselRow("BkKind", "Target Type", "BackupKind", "BkProfileLeft", "BkTargetLeft"));
	rows.push_back(BuildCarouselRow("BkTarget", "Target", "BackupTarget", "BkKindLeft", "BkSnapLeft"));
	rows.push_back(BuildCarouselRow("BkSnap", "Snapshot", "BackupSnap", "BkTargetLeft", "BkOpenFolderBtn",
	                                "BkRefreshBtn"));
	rows.push_back(BuildFullWidthTextRow("BkSnapMetaRow", "BkSnapMeta", "", kCompactTextRowHeight));
	rows.push_back(BuildDualButtonRow("BkOpenFolderBtn", "OPEN FOLDER", "OpenBackupFolder",
	                                  {"BkSnapLeft", "BkCreateBtn", {}, "BkRefreshBtn"}, "BkRefreshBtn", "REFRESH",
	                                  "RefreshBackups", {"BkSnapRight", "BkRestoreBtn", "BkOpenFolderBtn", {}}));
	rows.push_back(BuildDualButtonRow("BkCreateBtn", "CREATE BACKUP", "CreateBackup",
	                                  {"BkOpenFolderBtn", "BkDeleteBtn", {}, "BkRestoreBtn"}, "BkRestoreBtn", "RESTORE",
	                                  "RestoreBackup", {"BkRefreshBtn", "BkDeleteBtn", "BkCreateBtn", {}}));
	rows.push_back(BuildDualButtonRow("BkDeleteBtn", "DELETE", "DeleteBackup",
	                                  {"BkCreateBtn", footerTarget, {}, "BkConfirmCancelBtn"}, "BkConfirmCancelBtn",
	                                  "CANCEL", "CancelBackupConfirm",
	                                  {"BkRestoreBtn", footerTarget, "BkDeleteBtn", {}}));
	rows.push_back(BuildFullWidthTextRow("BkStatusRow", "BkStatusText", ""));
	return BuildTabContentContainer("BackupTabContent", rows);
}

[[nodiscard]] std::string BuildAboutTab() {
	std::vector<std::string> rows;
	rows.push_back(BuildSectionHeaderRow("OVERVIEW"));
	rows.push_back(BuildFullWidthTextRow(
		"AbOverviewRow", "AbOverviewText",
		"OpenLoader is an open-source, clean-room plugin loader and compatibility runtime for Diablo II: Resurrected."));
	rows.push_back(BuildDualButtonRow("AbGitHubBtn", "GITHUB", "OpenGitHub",
	                                  {{}, "AbModWebsiteBtn", {}, "AbIssueBtn"}, "AbIssueBtn", "REPORT ISSUE",
	                                  "OpenIssue", {{}, "AbNoticesBtn", "AbGitHubBtn", {}}));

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
	                                    {"AbGitHubBtn", "AbLicenseBtn", {}, {}}, "AbModWebsiteRow"));

	rows.push_back(BuildSectionHeaderRow("LICENSES & NOTICES"));
	rows.push_back(BuildFullWidthTextRow(
		"AbLicenseSummaryRow", "AbLicenseSummary",
		"OpenLoader is licensed under LGPL-3.0-or-later. Includes toml++ (MIT), Lua 5.4.7 (MIT), and Monocypher 4.0.2 (CC0 / BSD-2-Clause)."));
	rows.push_back(BuildDualButtonRow("AbLicenseBtn", "LICENSE", "OpenLicense",
	                                  {"AbModWebsiteBtn", {}, {}, "AbNoticesBtn"}, "AbNoticesBtn", "NOTICES",
	                                  "OpenNotices", {"AbIssueBtn", {}, "AbLicenseBtn", {}}));
	rows.push_back(BuildFullWidthTextRow(
		"AbDisclaimerRow", "AbDisclaimer",
		"OpenLoader is an independent, community-developed project and is not affiliated with or endorsed by Blizzard Entertainment."));
	return BuildTabContentContainer("AboutTabContent", rows);
}

[[nodiscard]] std::string BuildStatusBanner(bool controllerMode) {
	// Controller Legend occupies y=1788..1891; keep the banner cleanly above it and below OptionsPanelRect (y=1684).
	const int y = controllerMode ? 1700 : 1705;

	std::string out;
	out += "{\"type\":\"TextBoxWidget\",\"name\":\"OlStatusBanner\",\"fields\":{";
	out += "\"anchor\":{\"x\":0.5},";
	out += "\"rect\":{\"x\":-865,\"y\":" + std::to_string(y) + ",\"width\":1730,\"height\":60},";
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
	buttons.push_back(BuildMedButton("OlAcceptButton", "APPLY", "Apply", {"GenShowMpBtn", {}, {}, "OlDefaultButton"},
	                                 "$MediumLargeFontSize", "$LightButtonTextColor"));
	buttons.push_back(BuildMedButton("OlDefaultButton", "DEFAULT", "Default",
	                                 {"GenShowMpBtn", {}, "OlAcceptButton", "OlCancelButton"}, "$MediumLargeFontSize",
	                                 "$FontColorLightGold"));
	buttons.push_back(BuildMedButton("OlCancelButton", "DISCARD", "Discard",
	                                 {"GenShowMpBtn", {}, "OlDefaultButton", {}}, "$MediumLargeFontSize",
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

std::string BuildOpenLoaderSettingsPanelJson(bool controllerMode) {
	std::vector<std::string> anchorChildren;
	anchorChildren.reserve(controllerMode ? 7 : 8);
	anchorChildren.push_back(BuildTabsBar(controllerMode));
	anchorChildren.push_back(BuildGeneralTab(controllerMode));
	anchorChildren.push_back(BuildGameplayTab(controllerMode));
	anchorChildren.push_back(BuildExtensionsTab(controllerMode));
	anchorChildren.push_back(BuildBackupTab(controllerMode));
	anchorChildren.push_back(BuildAboutTab());
	anchorChildren.push_back(BuildStatusBanner(controllerMode));
	if (!controllerMode) {
		anchorChildren.push_back(BuildFooterBar());
	}

	std::string out;
	out += "{\"type\":\"Panel\",\"name\":" + JsonQuote(kSettingsPanelName) + ",";
	out += "\"fields\":{\"priority\":9004,\"fitToParent\":true,\"defaultWidget\":\"GenOpenModsBtn\"},";
	out += "\"children\":[{\"type\":\"Widget\",\"name\":\"Anchor\",";
	out += "\"fields\":{\"fitToParent\":true},";
	out += "\"children\":" + JoinArray(anchorChildren) + "}]}";
	return out;
}

}
