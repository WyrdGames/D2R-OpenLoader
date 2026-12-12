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

void ApplyStringCycle(std::string& value, const std::array<const char*, 2>& options, int delta) noexcept {
	if (delta == 0) {
		return;
	}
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

	DrawSectionHeader(ui, "ITEMS");
	{
		DrawRowLabel(ui, "Show ground sockets", "Show socket counts on item labels dropped on the ground.", false);
		DrawD2rCheckbox(ui, rowId++, controlX, state.modDraft.showGroundSockets);

		DrawRowLabel(ui, "Floor item display limit", "Maximum number of ground item labels rendered at once (32 to 128).", false);
		DrawD2rSliderStepper(ui, rowId++, controlX, controlWidth, state.modDraft.floorItemDisplayLimit,
		                     ModGameplayDraft::kFloorItemDisplayLimitMin, ModGameplayDraft::kFloorItemDisplayLimitMax);

		DrawRowLabel(ui, "Display item levels", "Show item level (iLvl) on item tooltips.", false);
		DrawD2rCheckbox(ui, rowId++, controlX, state.modDraft.displayItemLevels);

		DrawRowLabel(ui, "Item stat ranges", "Show minimum and maximum roll ranges on item tooltips.", false);
		DrawD2rCheckbox(ui, rowId++, controlX, state.modDraft.itemStatRanges);

		DrawRowLabel(ui, "Maximum sockets", "Show the maximum possible socket count on item tooltips.", false);
		DrawD2rCheckbox(ui, rowId++, controlX, state.modDraft.maximumSockets);
	}

	ui.Dummy(0.0f, 8.0f);
	DrawSectionHeader(ui, "STASH");
	{
		DrawRowLabel(ui, "Additional shared tabs",
		             "Number of extra shared stash tabs added beyond the vanilla tabs (0 to 995).", true,
		             "Requires restarting or starting a new game session to take effect.");
		DrawD2rSliderStepper(ui, rowId++, controlX, controlWidth, state.modDraft.addSharedTabs,
		                     ModGameplayDraft::kAddSharedTabsMin, ModGameplayDraft::kAddSharedTabsMax);

		if (state.modDraft.addSharedTabs > ModGameplayDraft::kAddSharedTabsWarnAbove) {
			ui.TextColoredUnformatted(Color32ToVec4(kColStatusWarn), "Values above 500 may increase save load times.");
		}

		DrawRowLabel(ui, "Materials limit", "Maximum stack size for stash materials (0 to 255).", false);
		DrawD2rSliderStepper(ui, rowId++, controlX, controlWidth, state.modDraft.setMaterialsLimit,
		                     ModGameplayDraft::kSetMaterialsLimitMin, ModGameplayDraft::kSetMaterialsLimitMax);
	}

	ui.Dummy(0.0f, 8.0f);
	DrawSectionHeader(ui, "SAVES & RULES");
	{
		DrawRowLabel(
			ui, "Save format mode",
			"Character save format ('retail' or 'extended'). Extended saves are not compatible with unmodded retail D2R.", true,
			"Requires restarting the game to take effect.");
		ApplyStringCycle(state.modDraft.saveFormatMode, kSaveFormatModes,
		                 DrawD2rCycler(ui, rowId++, controlX, controlWidth, state.modDraft.saveFormatMode.c_str()));

		DrawRowLabel(ui, "Aura Enchanted rules", "Rule set used for Aura Enchanted monster selection ('3.1' or '3.2').", false);
		ApplyStringCycle(state.modDraft.auraEnchantedSelection, kRuleVersions,
		                 DrawD2rCycler(ui, rowId++, controlX, controlWidth, state.modDraft.auraEnchantedSelection.c_str()));

		DrawRowLabel(ui, "Bind Demon curse rules", "Rule set used for Bind Demon curse selection ('3.1' or '3.2').", false);
		ApplyStringCycle(state.modDraft.bindDemonCurseSelection, kRuleVersions,
		                 DrawD2rCycler(ui, rowId++, controlX, controlWidth, state.modDraft.bindDemonCurseSelection.c_str()));
	}
}

}
