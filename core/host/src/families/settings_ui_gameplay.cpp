#include <openloader/core/settings_ui.h>

#include <algorithm>
#include <array>
#include <string>
#include <string_view>

namespace openloader::core::settings_ui {

namespace {

constexpr std::array<const char*, 2> kSaveFormatModes = {
	"retail",
	"extended",
};

constexpr std::array<const char*, 2> kRuleVersions = {
	"3.1",
	"3.2",
};

void ShowTooltip(const SettingsUiImGui& ui, const char* description, const char* restartNote) noexcept {
	if (ui.beginTooltip == nullptr || ui.endTooltip == nullptr) {
		return;
	}
	ui.beginTooltip();
	if (description != nullptr) {
		ui.TextUnformatted(description);
	}
	if (restartNote != nullptr) {
		ui.TextColoredUnformatted(Color32ToVec4(kColStatusDanger), restartNote);
	}
	ui.endTooltip();
}

void DrawRowLabel(const SettingsUiImGui& ui, const char* label, const char* tooltip, bool restartRequired,
                  const char* restartNote = nullptr) noexcept {
	ui.TextColoredUnformatted(Color32ToVec4(kColTextPrimary), label);
	bool hovered = ui.IsItemHovered();
	if (restartRequired) {
		ui.SameLine(0.0f, 2.0f);
		ui.TextColoredUnformatted(Color32ToVec4(kColStatusDanger), "*");
		hovered = hovered || ui.IsItemHovered();
	}
	if (hovered && (tooltip != nullptr || restartRequired)) {
		const char* note = restartRequired ? (restartNote != nullptr ? restartNote : "Requires restarting the game to take effect.")
		                                   : nullptr;
		ShowTooltip(ui, tooltip, note);
	}
}

[[nodiscard]] bool ButtonPressed(const SettingsUiImGui& ui, const char* label) noexcept {
	return ui.button != nullptr && ui.button(label);
}

void DrawCheckboxRow(const SettingsUiImGui& ui, int rowId, float controlX, const char* label, const char* tooltip,
                     bool restartRequired, bool& value) noexcept {
	DrawRowLabel(ui, label, tooltip, restartRequired);
	ui.SameLine(controlX, 0.0f);
	if (ui.pushIdInt != nullptr) {
		ui.pushIdInt(rowId);
	}
	if (ui.checkbox != nullptr) {
		ui.checkbox("##chk", &value);
	}
	if (ui.popId != nullptr) {
		ui.popId();
	}
}

void DrawSliderStepperRow(const SettingsUiImGui& ui, int rowId, float controlX, float controlWidth, const char* label,
                          const char* tooltip, bool restartRequired, const char* restartNote, int& value, int minValue,
                          int maxValue) noexcept {
	value = std::clamp(value, minValue, maxValue);
	DrawRowLabel(ui, label, tooltip, restartRequired, restartNote);
	ui.SameLine(controlX, 0.0f);
	if (ui.pushIdInt != nullptr) {
		ui.pushIdInt(rowId);
	}
	if (ButtonPressed(ui, "<")) {
		value = std::clamp(value - 1, minValue, maxValue);
	}
	ui.SameLine(0.0f, 4.0f);
	const float buttonWidth = ui.CalcTextSize("<").x + 18.0f;
	const float sliderWidth = std::max(100.0f, controlWidth - (buttonWidth * 2.0f) - 16.0f);
	if (ui.pushItemWidth != nullptr) {
		ui.pushItemWidth(sliderWidth);
	}
	if (ui.sliderInt != nullptr) {
		ui.sliderInt("##slider", &value, minValue, maxValue, "%d");
	}
	if (ui.popItemWidth != nullptr) {
		ui.popItemWidth();
	}
	ui.SameLine(0.0f, 4.0f);
	if (ButtonPressed(ui, ">")) {
		value = std::clamp(value + 1, minValue, maxValue);
	}
	value = std::clamp(value, minValue, maxValue);
	if (ui.popId != nullptr) {
		ui.popId();
	}
}

void DrawStringCyclerRow(const SettingsUiImGui& ui, int rowId, float controlX, float controlWidth, const char* label,
                         const char* tooltip, bool restartRequired, const char* restartNote, std::string& value,
                         const std::array<const char*, 2>& options) noexcept {
	DrawRowLabel(ui, label, tooltip, restartRequired, restartNote);
	ui.SameLine(controlX, 0.0f);
	if (ui.pushIdInt != nullptr) {
		ui.pushIdInt(rowId);
	}
	int delta = 0;
	if (ButtonPressed(ui, "<")) {
		delta = -1;
	}
	ui.SameLine(0.0f, 8.0f);
	ui.TextColoredUnformatted(Color32ToVec4(kColAccentGold), value.c_str());
	const float nextOffset = std::min(controlWidth - 28.0f, std::max(110.0f, ui.CalcTextSize("extended").x + 48.0f));
	if (nextOffset > 80.0f) {
		ui.SameLine(controlX + nextOffset, 0.0f);
	} else {
		ui.SameLine(0.0f, 8.0f);
	}
	if (ButtonPressed(ui, ">")) {
		delta = 1;
	}
	if (delta != 0) {
		int currentIdx = 0;
		for (int i = 0; i < static_cast<int>(options.size()); ++i) {
			if (value == options[static_cast<size_t>(i)]) {
				currentIdx = i;
				break;
			}
		}
		const int count   = static_cast<int>(options.size());
		const int nextIdx = (currentIdx + delta + count) % count;
		try {
			value = options[static_cast<size_t>(nextIdx)];
		} catch (...) {
		}
	}
	if (ui.popId != nullptr) {
		ui.popId();
	}
}

}

void RenderGameplayTab(const SettingsUiImGui& ui, SettingsDraftState& state, const SettingsUiRuntimeContext&) noexcept {
	if (!state.hasActiveMod) {
		ui.Dummy(0.0f, 8.0f);
		ui.TextColoredUnformatted(Color32ToVec4(kColStatusWarn), "Launch with an active mod to edit mod gameplay settings.");
		return;
	}

	const UiVec2 avail        = ui.GetContentRegionAvail();
	const float  controlX     = std::max(180.0f, avail.x * 0.48f);
	const float  controlWidth = std::max(160.0f, avail.x - controlX);

	int rowId = 2000;

	DrawSectionHeader(ui, "Items");
	{
		DrawCheckboxRow(ui, rowId++, controlX, "Show ground sockets",
		                "Show socket counts on item labels dropped on the ground.", false, state.modDraft.showGroundSockets);

		DrawSliderStepperRow(ui, rowId++, controlX, controlWidth, "Floor item display limit",
		                     "Maximum number of ground item labels rendered at once (32 to 128).", false, nullptr,
		                     state.modDraft.floorItemDisplayLimit, ModGameplayDraft::kFloorItemDisplayLimitMin,
		                     ModGameplayDraft::kFloorItemDisplayLimitMax);

		DrawCheckboxRow(ui, rowId++, controlX, "Display item levels", "Show item level (iLvl) on item tooltips.", false,
		                state.modDraft.displayItemLevels);

		DrawCheckboxRow(ui, rowId++, controlX, "Item stat ranges", "Show minimum and maximum roll ranges on item tooltips.",
		                false, state.modDraft.itemStatRanges);

		DrawCheckboxRow(ui, rowId++, controlX, "Maximum sockets", "Show the maximum possible socket count on item tooltips.",
		                false, state.modDraft.maximumSockets);
	}

	ui.Dummy(0.0f, 8.0f);
	DrawSectionHeader(ui, "Stash");
	{
		DrawSliderStepperRow(ui, rowId++, controlX, controlWidth, "Additional shared tabs",
		                     "Number of extra shared stash tabs added beyond the vanilla tabs (0 to 995).", true,
		                     "Requires restarting or starting a new game session to take effect.",
		                     state.modDraft.addSharedTabs, ModGameplayDraft::kAddSharedTabsMin,
		                     ModGameplayDraft::kAddSharedTabsMax);

		if (state.modDraft.addSharedTabs > ModGameplayDraft::kAddSharedTabsWarnAbove) {
			ui.TextColoredUnformatted(Color32ToVec4(kColStatusWarn), "Values above 500 may increase save load times.");
		}

		DrawSliderStepperRow(ui, rowId++, controlX, controlWidth, "Materials limit",
		                     "Maximum stack size for stash materials (0 to 255).", false, nullptr,
		                     state.modDraft.setMaterialsLimit, ModGameplayDraft::kSetMaterialsLimitMin,
		                     ModGameplayDraft::kSetMaterialsLimitMax);
	}

	ui.Dummy(0.0f, 8.0f);
	DrawSectionHeader(ui, "Saves & Rules");
	{
		DrawStringCyclerRow(
			ui, rowId++, controlX, controlWidth, "Save format mode",
			"Character save format ('retail' or 'extended'). Extended saves are not compatible with unmodded retail D2R.", true,
			"Requires restarting the game to take effect.", state.modDraft.saveFormatMode, kSaveFormatModes);

		DrawStringCyclerRow(ui, rowId++, controlX, controlWidth, "Aura Enchanted rules",
		                    "Rule set used for Aura Enchanted monster selection ('3.1' or '3.2').", false, nullptr,
		                    state.modDraft.auraEnchantedSelection, kRuleVersions);

		DrawStringCyclerRow(ui, rowId++, controlX, controlWidth, "Bind Demon curse rules",
		                    "Rule set used for Bind Demon curse selection ('3.1' or '3.2').", false, nullptr,
		                    state.modDraft.bindDemonCurseSelection, kRuleVersions);
	}
}

}
