#include <openloader/core/log.h>
#include <openloader/core/settings_ui.h>

#include <array>
#include <cstdio>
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

void SetChildText(const NativeUiWidgetBindings& b, void* container, const char* name, std::string_view text) noexcept {
	if (void* widget = FindChild(b, container, name); widget != nullptr) {
		SetTextBoxText(b, widget, text);
	}
}

void SetCarouselValue(const NativeUiWidgetBindings& b, void* container, const char* baseName,
                      std::string_view value) noexcept {
	char valueName[64] {};
	std::snprintf(valueName, sizeof(valueName), "%sValue", baseName);
	SetChildText(b, container, valueName, value);
}

}

void SyncGeneralTabWidgets(const NativeUiWidgetBindings& b, void* tabContainer, const SettingsDraftState& state,
                           const SettingsUiRuntimeContext& ctx) noexcept {
	if (tabContainer == nullptr) {
		return;
	}
	try {
		const std::string activeModUtf8 = Narrow(ctx.activeMod);
		SetChildText(b, tabContainer, "GenActiveModValue",
		             activeModUtf8.empty() ? std::string_view("None (Vanilla)") : std::string_view(activeModUtf8));

		if (state.globalExtensionsSuppressedByMod) {
			SetCheckboxPairState(b, tabContainer, "GenAllowGlobalExt", false, false);
			if (void* note = FindChild(b, tabContainer, "GenAllowGlobalExtNote"); note != nullptr) {
				SetTextBoxText(b, note, "Suppressed by active mod");
				SetWidgetVisible(b, note, true);
			}
		} else {
			SetCheckboxPairState(b, tabContainer, "GenAllowGlobalExt", state.loaderDraft.allowGlobalExtensions, true);
			if (void* note = FindChild(b, tabContainer, "GenAllowGlobalExtNote"); note != nullptr) {
				SetWidgetVisible(b, note, false);
			}
		}

		SetCheckboxPairState(b, tabContainer, "GenAllowModExt", state.loaderDraft.allowModExtensions, true);
		SetCheckboxPairState(b, tabContainer, "GenCrashDumps", state.loaderDraft.crashDumps, true);
		SetCheckboxPairState(b, tabContainer, "GenNoDialogs", state.loaderDraft.noDialogs, true);
		SetCheckboxPairState(b, tabContainer, "GenDiagProbes", state.loaderDraft.diagnosticsProbes, true);
		SetCheckboxPairState(b, tabContainer, "GenShowMpBtn", state.loaderDraft.showMultiplayerButton, true);

		SetCarouselValue(b, tabContainer, "GenFaultPolicy", FaultPolicyToToml(state.loaderDraft.defaultFaultPolicy));
		SetCarouselValue(b, tabContainer, "GenLogLevel", LogLevelToToml(state.loaderDraft.logLevel));
		SetCarouselValue(b, tabContainer, "GenHotkey", state.loaderDraft.settingsHotkey);
	} catch (...) {
	}
}

bool HandleGeneralToggle(SettingsDraftState& state, std::string_view key) noexcept {
	if (key == "AllowGlobalExt") {
		if (state.globalExtensionsSuppressedByMod) {
			return true;
		}
		state.loaderDraft.allowGlobalExtensions = !state.loaderDraft.allowGlobalExtensions;
		return true;
	}
	if (key == "AllowModExt") {
		state.loaderDraft.allowModExtensions = !state.loaderDraft.allowModExtensions;
		return true;
	}
	if (key == "CrashDumps") {
		state.loaderDraft.crashDumps = !state.loaderDraft.crashDumps;
		return true;
	}
	if (key == "NoDialogs") {
		state.loaderDraft.noDialogs = !state.loaderDraft.noDialogs;
		return true;
	}
	if (key == "DiagProbes") {
		state.loaderDraft.diagnosticsProbes = !state.loaderDraft.diagnosticsProbes;
		return true;
	}
	if (key == "ShowMpBtn") {
		state.loaderDraft.showMultiplayerButton = !state.loaderDraft.showMultiplayerButton;
		return true;
	}
	return false;
}

bool HandleGeneralStep(SettingsDraftState& state, std::string_view key, int delta) noexcept {
	if (delta == 0) {
		return false;
	}
	const int dir = delta < 0 ? -1 : 1;
	if (key == "FaultPolicy") {
		state.loaderDraft.defaultFaultPolicy =
			state.loaderDraft.defaultFaultPolicy == FaultPolicy::Disable ? FaultPolicy::Report : FaultPolicy::Disable;
		return true;
	}
	if (key == "LogLevel") {
		int currentIdx = 2;
		for (int i = 0; i < static_cast<int>(kLogLevels.size()); ++i) {
			if (kLogLevels[static_cast<size_t>(i)] == state.loaderDraft.logLevel) {
				currentIdx = i;
				break;
			}
		}
		const int count   = static_cast<int>(kLogLevels.size());
		const int nextIdx = (currentIdx + dir + count) % count;
		state.loaderDraft.logLevel = kLogLevels[static_cast<size_t>(nextIdx)];
		return true;
	}
	if (key == "Hotkey") {
		int currentIdx = -1;
		for (int i = 0; i < static_cast<int>(kFunctionHotkeys.size()); ++i) {
			if (EqualsIgnoreAsciiCase(state.loaderDraft.settingsHotkey, kFunctionHotkeys[static_cast<size_t>(i)])) {
				currentIdx = i;
				break;
			}
		}
		const int count   = static_cast<int>(kFunctionHotkeys.size());
		const int nextIdx = currentIdx < 0 ? (dir < 0 ? count - 1 : 0) : (currentIdx + dir + count) % count;
		try {
			state.loaderDraft.settingsHotkey = kFunctionHotkeys[static_cast<size_t>(nextIdx)];
		} catch (...) {
		}
		return true;
	}
	return false;
}

}
