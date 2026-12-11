#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <openloader/core/settings_ui.h>

#include <algorithm>
#include <array>
#include <string>
#include <string_view>

namespace openloader::core::settings_ui {

namespace {

constexpr std::array<LoaderLogLevel, 5> kLogLevels = {
	LoaderLogLevel::Error,
	LoaderLogLevel::Warn,
	LoaderLogLevel::Info,
	LoaderLogLevel::Debug,
	LoaderLogLevel::Trace,
};

constexpr std::array<const char*, 12> kFunctionHotkeys = {
	"F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12",
};

[[nodiscard]] std::string WideToUtf8(std::wstring_view text) noexcept {
	if (text.empty()) {
		return {};
	}
	try {
		const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
		if (size <= 0) {
			return {};
		}
		std::string result(static_cast<size_t>(size), '\0');
		WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), size, nullptr, nullptr);
		return result;
	} catch (...) {
		return {};
	}
}

void ShowTooltip(const SettingsUiImGui& ui, const char* description, bool restartRequired) noexcept {
	if (ui.beginTooltip == nullptr || ui.endTooltip == nullptr) {
		return;
	}
	ui.beginTooltip();
	if (description != nullptr) {
		ui.TextUnformatted(description);
	}
	if (restartRequired) {
		ui.TextColoredUnformatted(Color32ToVec4(kColStatusDanger), "Requires restarting the game to take effect.");
	}
	ui.endTooltip();
}

void DrawRowLabel(const SettingsUiImGui& ui, const char* label, const char* tooltip, bool restartRequired, bool dimmed = false) noexcept {
	const UiVec4 labelCol = Color32ToVec4(dimmed ? kColTextDisabled : kColTextPrimary);
	ui.TextColoredUnformatted(labelCol, label);
	bool hovered = ui.IsItemHovered();
	if (restartRequired) {
		ui.SameLine(0.0f, 2.0f);
		ui.TextColoredUnformatted(Color32ToVec4(kColStatusDanger), "*");
		hovered = hovered || ui.IsItemHovered();
	}
	if (hovered && (tooltip != nullptr || restartRequired)) {
		ShowTooltip(ui, tooltip, restartRequired);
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

[[nodiscard]] int DrawCyclerButtons(const SettingsUiImGui& ui, int rowId, float controlX, float controlWidth,
                                    const char* currentText) noexcept {
	int delta = 0;
	ui.SameLine(controlX, 0.0f);
	if (ui.pushIdInt != nullptr) {
		ui.pushIdInt(rowId);
	}
	if (ButtonPressed(ui, "<")) {
		delta = -1;
	}
	ui.SameLine(0.0f, 8.0f);
	ui.TextColoredUnformatted(Color32ToVec4(kColAccentGold), currentText != nullptr ? currentText : "");
	const float nextOffset = std::min(controlWidth - 28.0f, std::max(110.0f, ui.CalcTextSize("disable").x + 48.0f));
	if (nextOffset > 80.0f) {
		ui.SameLine(controlX + nextOffset, 0.0f);
	} else {
		ui.SameLine(0.0f, 8.0f);
	}
	if (ButtonPressed(ui, ">")) {
		delta = 1;
	}
	if (ui.popId != nullptr) {
		ui.popId();
	}
	return delta;
}

}

void RenderGeneralTab(const SettingsUiImGui& ui, SettingsDraftState& state, const SettingsUiRuntimeContext& ctx) noexcept {
	const UiVec2 avail        = ui.GetContentRegionAvail();
	const float  controlX     = std::max(180.0f, avail.x * 0.48f);
	const float  controlWidth = std::max(160.0f, avail.x - controlX);

	int rowId = 1000;

	DrawSectionHeader(ui, "Startup");
	{
		DrawRowLabel(ui, "Active mod", "The active mod loaded for this game session.", false);
		ui.SameLine(controlX, 0.0f);
		const std::string activeModUtf8 = WideToUtf8(ctx.activeMod);
		if (activeModUtf8.empty()) {
			ui.TextColoredUnformatted(Color32ToVec4(kColTextMuted), "None (Vanilla)");
		} else {
			ui.TextColoredUnformatted(Color32ToVec4(kColAccentGold), activeModUtf8.c_str());
		}
		ui.SameLine(0.0f, 12.0f);
		if (ui.pushIdInt != nullptr) {
			ui.pushIdInt(rowId++);
		}
		if (ButtonPressed(ui, "Open Mods Folder")) {
			try {
				OpenShellPath(ctx.gameRoot / L"mods");
			} catch (...) {
			}
		}
		if (ui.popId != nullptr) {
			ui.popId();
		}
	}

	ui.Dummy(0.0f, 8.0f);
	DrawSectionHeader(ui, "Extensions & Safety");
	{
		if (state.globalExtensionsSuppressedByMod) {
			DrawRowLabel(ui, "Allow global extensions",
			             "Global extensions are suppressed by the active mod and cannot be enabled while this mod is active.", true,
			             true);
			ui.SameLine(controlX, 0.0f);
			ui.TextColoredUnformatted(Color32ToVec4(kColTextMuted), "Suppressed by active mod");
			if (ui.IsItemHovered()) {
				ShowTooltip(ui,
				            "The active mod disables global extensions in its configuration. This setting is locked for this session.",
				            true);
			}
			++rowId;
		} else {
			DrawCheckboxRow(ui, rowId++, controlX, "Allow global extensions",
			                "Load extensions installed in the global OpenLoader plugins directory.", true,
			                state.loaderDraft.allowGlobalExtensions);
		}

		DrawCheckboxRow(ui, rowId++, controlX, "Allow mod extensions",
		                "Load extensions bundled inside the active mod directory.", true, state.loaderDraft.allowModExtensions);

		DrawCheckboxRow(ui, rowId++, controlX, "Generate crash dumps",
		                "Write a minidump file when an unhandled crash occurs.", true, state.loaderDraft.crashDumps);

		DrawRowLabel(ui, "Plugin fault policy",
		             "Action taken when a plugin faults outside gameplay: 'disable' stops the plugin, 'report' logs and continues reporting.",
		             true);
		const int faultDelta =
			DrawCyclerButtons(ui, rowId++, controlX, controlWidth, FaultPolicyToToml(state.loaderDraft.defaultFaultPolicy));
		if (faultDelta != 0) {
			state.loaderDraft.defaultFaultPolicy =
				state.loaderDraft.defaultFaultPolicy == FaultPolicy::Disable ? FaultPolicy::Report : FaultPolicy::Disable;
		}
	}

	ui.Dummy(0.0f, 8.0f);
	DrawSectionHeader(ui, "Diagnostics & Interface");
	{
		DrawCheckboxRow(ui, rowId++, controlX, "Suppress assertion dialogs",
		                "Suppress modal error and assertion dialog boxes during startup and runtime.", true,
		                state.loaderDraft.noDialogs);

		DrawRowLabel(ui, "Log level", "Minimum severity written to the OpenLoader log file.", true);
		const int logDelta = DrawCyclerButtons(ui, rowId++, controlX, controlWidth, LogLevelToToml(state.loaderDraft.logLevel));
		if (logDelta != 0) {
			int currentIdx = 2;
			for (int i = 0; i < static_cast<int>(kLogLevels.size()); ++i) {
				if (kLogLevels[static_cast<size_t>(i)] == state.loaderDraft.logLevel) {
					currentIdx = i;
					break;
				}
			}
			const int count = static_cast<int>(kLogLevels.size());
			const int nextIdx = (currentIdx + logDelta + count) % count;
			state.loaderDraft.logLevel = kLogLevels[static_cast<size_t>(nextIdx)];
		}

		DrawCheckboxRow(ui, rowId++, controlX, "Runtime diagnostics probes",
		                "Enable additional runtime diagnostic probes for troubleshooting.", true,
		                state.loaderDraft.diagnosticsProbes);

		DrawRowLabel(ui, "Settings menu hotkey",
		             "Keyboard shortcut to toggle the OpenLoader settings overlay (applied immediately on Apply).", false);
		const int hotkeyDelta =
			DrawCyclerButtons(ui, rowId++, controlX, controlWidth, state.loaderDraft.settingsHotkey.c_str());
		if (hotkeyDelta != 0) {
			int currentIdx = -1;
			for (int i = 0; i < static_cast<int>(kFunctionHotkeys.size()); ++i) {
				if (EqualsIgnoreAsciiCase(state.loaderDraft.settingsHotkey, kFunctionHotkeys[static_cast<size_t>(i)])) {
					currentIdx = i;
					break;
				}
			}
			const int count = static_cast<int>(kFunctionHotkeys.size());
			int       nextIdx = 0;
			if (currentIdx < 0) {
				nextIdx = hotkeyDelta < 0 ? (count - 1) : 0;
			} else {
				nextIdx = (currentIdx + hotkeyDelta + count) % count;
			}
			try {
				state.loaderDraft.settingsHotkey = kFunctionHotkeys[static_cast<size_t>(nextIdx)];
			} catch (...) {
			}
		}

		DrawCheckboxRow(ui, rowId++, controlX, "Show CharSelect Multiplayer button",
		                "Show the Multiplayer button on the character select screen (applied immediately on Apply).",
		                false, state.loaderDraft.showMultiplayerButton);
	}
}

}
