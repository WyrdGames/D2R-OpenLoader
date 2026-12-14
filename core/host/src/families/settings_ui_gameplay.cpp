#include <openloader/core/settings_ui.h>

#include <algorithm>
#include <array>
#include <cstdio>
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

constexpr int kFloorItemStep = 8;

void SetCarouselState(const NativeUiWidgetBindings& b, void* container, const char* baseName, std::string_view value,
                      bool enabled) noexcept {
	char childName[64] {};
	std::snprintf(childName, sizeof(childName), "%sValue", baseName);
	if (void* val = FindChild(b, container, childName); val != nullptr) {
		SetTextBoxText(b, val, value);
	}
	std::snprintf(childName, sizeof(childName), "%sLeft", baseName);
	if (void* left = FindChild(b, container, childName); left != nullptr) {
		SetButtonEnabled(b, left, enabled);
	}
	std::snprintf(childName, sizeof(childName), "%sRight", baseName);
	if (void* right = FindChild(b, container, childName); right != nullptr) {
		SetButtonEnabled(b, right, enabled);
	}
}

void CycleOption(std::string& value, const std::array<const char*, 2>& options, int dir) noexcept {
	int currentIdx = 0;
	for (int i = 0; i < static_cast<int>(options.size()); ++i) {
		if (value == options[static_cast<size_t>(i)]) {
			currentIdx = i;
			break;
		}
	}
	const int count   = static_cast<int>(options.size());
	const int nextIdx = (currentIdx + dir + count) % count;
	try {
		value = options[static_cast<size_t>(nextIdx)];
	} catch (...) {
	}
}

}

void SyncGameplayTabWidgets(const NativeUiWidgetBindings& b, void* tabContainer,
                            const SettingsDraftState& state) noexcept {
	if (tabContainer == nullptr) {
		return;
	}
	try {
		const bool hasMod = state.hasActiveMod;
		if (void* bannerRow = FindChild(b, tabContainer, "GpNoModBannerRow"); bannerRow != nullptr) {
			SetWidgetVisible(b, bannerRow, !hasMod);
		}
		if (!hasMod) {
			if (void* banner = FindChild(b, tabContainer, "GpNoModBanner"); banner != nullptr) {
				SetTextBoxText(b, banner, "Launch with an active mod to edit mod gameplay settings.");
			}
		}

		SetCheckboxPairState(b, tabContainer, "GpGroundSockets", state.modDraft.showGroundSockets, hasMod);
		SetCheckboxPairState(b, tabContainer, "GpItemLevels", state.modDraft.displayItemLevels, hasMod);
		SetCheckboxPairState(b, tabContainer, "GpStatRanges", state.modDraft.itemStatRanges, hasMod);
		SetCheckboxPairState(b, tabContainer, "GpMaxSockets", state.modDraft.maximumSockets, hasMod);

		SetCarouselState(b, tabContainer, "GpFloorItemLimit", std::to_string(state.modDraft.floorItemDisplayLimit),
		                 hasMod);
		SetCarouselState(b, tabContainer, "GpSharedTabs", std::to_string(state.modDraft.addSharedTabs), hasMod);
		SetCarouselState(b, tabContainer, "GpMaterialsLimit", std::to_string(state.modDraft.setMaterialsLimit), hasMod);
		SetCarouselState(b, tabContainer, "GpSaveFormat", state.modDraft.saveFormatMode, hasMod);
		SetCarouselState(b, tabContainer, "GpAuraEnchanted", state.modDraft.auraEnchantedSelection, hasMod);
		SetCarouselState(b, tabContainer, "GpBindDemon", state.modDraft.bindDemonCurseSelection, hasMod);

		const bool warnSharedTabs = hasMod && state.modDraft.addSharedTabs > ModGameplayDraft::kAddSharedTabsWarnAbove;
		if (void* warnRow = FindChild(b, tabContainer, "GpSharedTabsWarnRow"); warnRow != nullptr) {
			SetWidgetVisible(b, warnRow, warnSharedTabs);
		}
		if (warnSharedTabs) {
			if (void* warnText = FindChild(b, tabContainer, "GpSharedTabsWarn"); warnText != nullptr) {
				SetTextBoxText(b, warnText, "Values above 500 may increase save load times.");
			}
		}

		if (void* restartRow = FindChild(b, tabContainer, "GpRestartNoteRow"); restartRow != nullptr) {
			SetWidgetVisible(b, restartRow, hasMod);
		}
	} catch (...) {
	}
}

bool HandleGameplayToggle(SettingsDraftState& state, std::string_view key) noexcept {
	if (!state.hasActiveMod) {
		return key == "GroundSockets" || key == "ItemLevels" || key == "StatRanges" || key == "MaxSockets";
	}
	if (key == "GroundSockets") {
		state.modDraft.showGroundSockets = !state.modDraft.showGroundSockets;
		return true;
	}
	if (key == "ItemLevels") {
		state.modDraft.displayItemLevels = !state.modDraft.displayItemLevels;
		return true;
	}
	if (key == "StatRanges") {
		state.modDraft.itemStatRanges = !state.modDraft.itemStatRanges;
		return true;
	}
	if (key == "MaxSockets") {
		state.modDraft.maximumSockets = !state.modDraft.maximumSockets;
		return true;
	}
	return false;
}

bool HandleGameplayStep(SettingsDraftState& state, std::string_view key, int delta) noexcept {
	if (delta == 0) {
		return false;
	}
	const bool known = key == "FloorItemLimit" || key == "SharedTabs" || key == "MaterialsLimit" || key == "SaveFormat"
	                   || key == "AuraEnchanted" || key == "BindDemon";
	if (!known) {
		return false;
	}
	if (!state.hasActiveMod) {
		return true;
	}
	const int dir = delta < 0 ? -1 : 1;
	if (key == "FloorItemLimit") {
		state.modDraft.floorItemDisplayLimit =
			std::clamp(state.modDraft.floorItemDisplayLimit + (dir * kFloorItemStep),
			           ModGameplayDraft::kFloorItemDisplayLimitMin, ModGameplayDraft::kFloorItemDisplayLimitMax);
		return true;
	}
	if (key == "SharedTabs") {
		state.modDraft.addSharedTabs = std::clamp(state.modDraft.addSharedTabs + dir,
		                                          ModGameplayDraft::kAddSharedTabsMin, ModGameplayDraft::kAddSharedTabsMax);
		return true;
	}
	if (key == "MaterialsLimit") {
		state.modDraft.setMaterialsLimit =
			std::clamp(state.modDraft.setMaterialsLimit + dir, ModGameplayDraft::kSetMaterialsLimitMin,
			           ModGameplayDraft::kSetMaterialsLimitMax);
		return true;
	}
	if (key == "SaveFormat") {
		CycleOption(state.modDraft.saveFormatMode, kSaveFormatModes, dir);
		return true;
	}
	if (key == "AuraEnchanted") {
		CycleOption(state.modDraft.auraEnchantedSelection, kRuleVersions, dir);
		return true;
	}
	if (key == "BindDemon") {
		CycleOption(state.modDraft.bindDemonCurseSelection, kRuleVersions, dir);
		return true;
	}
	return false;
}

}
