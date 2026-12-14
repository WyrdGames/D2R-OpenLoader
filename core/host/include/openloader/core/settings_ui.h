#pragma once

#include <openloader/backup/backup_manager.h>
#include <openloader/core/mod_info.h>
#include <openloader/core/native_ui_helpers.h>
#include <openloader/core/settings.h>
#include <openloader/core/toml_patch.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::core {

class Core;
struct GameSymbols;

namespace settings_ui {

struct PluginSettingsDraftState;

struct UiVec2 {
	float x = 0.0f;
	float y = 0.0f;
};

struct UiVec4 {
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
	float w = 0.0f;
};

struct NativeWidgetRect {
	int32_t x      = 0;
	int32_t y      = 0;
	int32_t width  = 0;
	int32_t height = 0;
};

struct ScreenRect {
	float x      = 0.0f;
	float y      = 0.0f;
	float width  = 0.0f;
	float height = 0.0f;

	[[nodiscard]] constexpr float Right() const noexcept  { return x + width; }
	[[nodiscard]] constexpr float Bottom() const noexcept { return y + height; }
	[[nodiscard]] constexpr bool  Valid() const noexcept  { return width > 0.0f && height > 0.0f; }
};

inline constexpr float kD2rUiReferenceHeight = 2160.0f;

[[nodiscard]] inline ScreenRect ConvertD2rWidgetRectToScreen(const NativeWidgetRect& rect, UiVec2 display) noexcept {
	if (display.x <= 0.0f || display.y <= 0.0f || rect.width <= 0 || rect.height <= 0) {
		return {};
	}
	const float scale = display.y / kD2rUiReferenceHeight;
	return {
		display.x * 0.5f + static_cast<float>(rect.x) * scale,
		static_cast<float>(rect.y) * scale,
		static_cast<float>(rect.width) * scale,
		static_cast<float>(rect.height) * scale,
	};
}

[[nodiscard]] inline ScreenRect ClampScreenRectToDisplay(ScreenRect rect, UiVec2 display, float margin = 4.0f) noexcept {
	if (!rect.Valid() || display.x <= 0.0f || display.y <= 0.0f) {
		return {};
	}
	const float minX = std::clamp(margin, 0.0f, display.x * 0.5f);
	const float minY = std::clamp(margin, 0.0f, display.y * 0.5f);
	const float maxX = (std::max)(minX, display.x - minX);
	const float maxY = (std::max)(minY, display.y - minY);
	const float x0   = std::clamp(rect.x, minX, maxX);
	const float y0   = std::clamp(rect.y, minY, maxY);
	const float x1   = std::clamp(rect.Right(), x0, maxX);
	const float y1   = std::clamp(rect.Bottom(), y0, maxY);
	return {x0, y0, x1 - x0, y1 - y0};
}

using UiColor32 = uint32_t;

[[nodiscard]] constexpr UiColor32 MakeColor32(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) noexcept {
	return (static_cast<UiColor32>(a) << 24) | (static_cast<UiColor32>(b) << 16) | (static_cast<UiColor32>(g) << 8)
	       | static_cast<UiColor32>(r);
}

[[nodiscard]] constexpr UiVec4 Color32ToVec4(UiColor32 c) noexcept {
	constexpr float kInv255 = 1.0f / 255.0f;
	return {
		static_cast<float>(c & 0xFFu) * kInv255,
		static_cast<float>((c >> 8) & 0xFFu) * kInv255,
		static_cast<float>((c >> 16) & 0xFFu) * kInv255,
		static_cast<float>((c >> 24) & 0xFFu) * kInv255,
	};
}

constexpr int kImGuiCondAlways = 1;

constexpr int kImGuiWindowFlagsNoTitleBar             = 1 << 0;
constexpr int kImGuiWindowFlagsNoResize               = 1 << 1;
constexpr int kImGuiWindowFlagsNoMove                 = 1 << 2;
constexpr int kImGuiWindowFlagsNoScrollbar            = 1 << 3;
constexpr int kImGuiWindowFlagsNoScrollWithMouse      = 1 << 4;
constexpr int kImGuiWindowFlagsNoCollapse             = 1 << 5;
constexpr int kImGuiWindowFlagsNoBackground           = 1 << 7;
constexpr int kImGuiWindowFlagsNoSavedSettings        = 1 << 8;
constexpr int kImGuiWindowFlagsNoInputs               = 1 << 9;
constexpr int kImGuiWindowFlagsNoFocusOnAppearing     = 1 << 12;
constexpr int kImGuiWindowFlagsNoBringToFrontOnFocus  = 1 << 13;
constexpr int kImGuiWindowFlagsNoNavInputs            = 1 << 18;
constexpr int kImGuiWindowFlagsNoNavFocus             = 1 << 19;
constexpr int kImGuiWindowFlagsNoNav                  = kImGuiWindowFlagsNoNavInputs | kImGuiWindowFlagsNoNavFocus;

constexpr int kImGuiTreeNodeFlagsDefaultOpen          = 1 << 5;

constexpr UiColor32 kColScrim              = MakeColor32(6, 5, 5, 196);
constexpr UiColor32 kColBgModal            = MakeColor32(18, 16, 15, 246);
constexpr UiColor32 kColBgSurface          = MakeColor32(26, 23, 21, 255);
constexpr UiColor32 kColBgControl          = MakeColor32(38, 33, 30, 255);
constexpr UiColor32 kColBgControlHover     = MakeColor32(54, 46, 40, 255);
constexpr UiColor32 kColBgControlActive    = MakeColor32(72, 58, 44, 255);
constexpr UiColor32 kColBorderSubtle       = MakeColor32(76, 66, 54, 200);
constexpr UiColor32 kColBorderAccent       = MakeColor32(186, 152, 92, 235);
constexpr UiColor32 kColAccentGold         = MakeColor32(214, 178, 108, 255);
constexpr UiColor32 kColAccentGoldDim      = MakeColor32(146, 120, 74, 255);
constexpr UiColor32 kColAccentPrimary      = MakeColor32(142, 34, 30, 255);
constexpr UiColor32 kColAccentPrimaryHover = MakeColor32(174, 44, 38, 255);
constexpr UiColor32 kColTextPrimary        = MakeColor32(236, 228, 214, 255);
constexpr UiColor32 kColTextMuted          = MakeColor32(168, 158, 142, 255);
constexpr UiColor32 kColTextDisabled       = MakeColor32(110, 102, 92, 255);
constexpr UiColor32 kColStatusWarn         = MakeColor32(228, 172, 66, 255);
constexpr UiColor32 kColStatusDanger       = MakeColor32(216, 78, 72, 255);
constexpr UiColor32 kColStatusOk           = MakeColor32(104, 186, 118, 255);

// Function pointers follow the MSVC x64 ImGui 1.77 ABI (non-POD UiVec2 returns use hidden sret).
struct SettingsUiImGui {
	void**    context                   = nullptr;
	uintptr_t displaySizeOffset         = 0;
	uintptr_t wantCaptureMouseOffset    = 0;
	uintptr_t wantCaptureKeyboardOffset = 0;

	bool (*begin)(const char* name, bool* open, int flags)                                  = nullptr;
	void (*end)()                                                                           = nullptr;
	void (*setNextWindowPos)(const UiVec2* pos, int cond, const UiVec2* pivot)              = nullptr;
	void (*setNextWindowSize)(const UiVec2* size, int cond)                                 = nullptr;
	bool (*beginChild)(const char* strId, const UiVec2* size, bool border, int flags)       = nullptr;
	void (*endChild)()                                                                      = nullptr;
	void (*dummy)(const UiVec2* size)                                                       = nullptr;
	void (*setCursorPos)(const UiVec2* localPos)                                            = nullptr;
	UiVec2* (*getCursorScreenPos)(UiVec2* out)                                              = nullptr;
	UiVec2* (*getContentRegionAvail)(UiVec2* out)                                           = nullptr;
	void (*sameLine)(float offsetFromStartX, float spacing)                                 = nullptr;
	void (*separator)()                                                                     = nullptr;
	void (*pushItemWidth)(float itemWidth)                                                  = nullptr;
	void (*popItemWidth)()                                                                  = nullptr;
	void (*pushIdInt)(int intId)                                                            = nullptr;
	void (*popId)()                                                                         = nullptr;

	void (*pushStyleColorU32)(int idx, UiColor32 col)                                       = nullptr;
	void (*pushStyleColorVec4)(int idx, const UiVec4* col)                                  = nullptr;
	void (*popStyleColor)(int count)                                                        = nullptr;
	void (*pushStyleVarFloat)(int idx, float val)                                           = nullptr;
	void (*pushStyleVarVec2)(int idx, const UiVec2* val)                                    = nullptr;
	void (*popStyleVar)(int count)                                                          = nullptr;

	bool (*button)(const char* label)                                                       = nullptr;
	bool (*checkbox)(const char* label, bool* value)                                        = nullptr;
	bool (*sliderInt)(const char* label, int* value, int minValue, int maxValue, const char* format) = nullptr;
	bool (*selectable)(const char* label, bool selected, int flags, const UiVec2* size)     = nullptr;
	bool (*invisibleButton)(const char* strId, const UiVec2* size)                          = nullptr;
	bool (*inputText)(const char* label, char* buf, size_t bufSize, int flags, void* cb, void* userData) = nullptr;
	void (*setClipboardText)(const char* text)                                              = nullptr;
	bool (*collapsingHeader)(const char* label, int flags)                                  = nullptr;
	bool (*isItemHovered)(int flags)                                                        = nullptr;
	void (*beginTooltip)()                                                                  = nullptr;
	void (*endTooltip)()                                                                    = nullptr;

	void (*text)(const char* fmt, ...)                                                      = nullptr;
	void (*textWrapped)(const char* fmt, ...)                                               = nullptr;
	void (*textColored)(const UiVec4* col, const char* fmt, ...)                            = nullptr;
	UiVec2* (*calcTextSize)(UiVec2* out, const char* begin, const char* end, bool hideAfterHashes, float wrapWidth) = nullptr;

	void* (*getWindowDrawList)()                                                            = nullptr;
	void (*addLine)(void* list, const UiVec2* a, const UiVec2* b, UiColor32 color, float thickness) = nullptr;
	void (*addRect)(void* list, const UiVec2* min, const UiVec2* max, UiColor32 color, float rounding, int roundingCornersFlags,
	                float thickness)                                                        = nullptr;
	void (*addRectFilled)(void* list, const UiVec2* min, const UiVec2* max, UiColor32 color, float rounding,
	                      int roundingCornersFlags)                                         = nullptr;
	void (*addText)(void* list, const void* font, float size, const UiVec2* pos, UiColor32 color, const char* begin,
	                const char* end, float wrapWidth, const void* clipRect)                 = nullptr;
	void (*addCircle)(void* list, const UiVec2* center, float radius, UiColor32 color, int numSegments, float thickness) = nullptr;
	void (*addCircleFilled)(void* list, const UiVec2* center, float radius, UiColor32 color, int numSegments) = nullptr;

	[[nodiscard]] bool Resolve(const GameSymbols& symbols) noexcept;

	[[nodiscard]] bool IsContextValid() const noexcept {
		return context != nullptr && *context != nullptr;
	}

	[[nodiscard]] UiVec2 GetDisplaySize() const noexcept {
		UiVec2 size {};
		if (!IsContextValid()) {
			return size;
		}
		const auto* base = static_cast<const std::byte*>(*context);
		std::memcpy(&size, base + displaySizeOffset, sizeof(size));
		return size;
	}

	[[nodiscard]] bool WantCaptureMouse() const noexcept {
		if (!IsContextValid() || wantCaptureMouseOffset == 0) {
			return false;
		}
		const auto* base = static_cast<const std::byte*>(*context);
		uint8_t     flag = 0;
		std::memcpy(&flag, base + wantCaptureMouseOffset, sizeof(flag));
		return flag != 0;
	}

	[[nodiscard]] bool WantCaptureKeyboard() const noexcept {
		if (!IsContextValid() || wantCaptureKeyboardOffset == 0) {
			return false;
		}
		const auto* base = static_cast<const std::byte*>(*context);
		uint8_t     flag = 0;
		std::memcpy(&flag, base + wantCaptureKeyboardOffset, sizeof(flag));
		return flag != 0;
	}

	void SetWantCaptureMouse(bool capture) const noexcept {
		if (!IsContextValid() || wantCaptureMouseOffset == 0) {
			return;
		}
		auto*         base = static_cast<std::byte*>(*context);
		const uint8_t flag = capture ? 1 : 0;
		std::memcpy(base + wantCaptureMouseOffset, &flag, sizeof(flag));
	}

	void SetWantCaptureKeyboard(bool capture) const noexcept {
		if (!IsContextValid() || wantCaptureKeyboardOffset == 0) {
			return;
		}
		auto*         base = static_cast<std::byte*>(*context);
		const uint8_t flag = capture ? 1 : 0;
		std::memcpy(base + wantCaptureKeyboardOffset, &flag, sizeof(flag));
	}

	[[nodiscard]] UiVec2 GetCursorScreenPos() const noexcept {
		UiVec2 out {};
		if (getCursorScreenPos != nullptr) {
			getCursorScreenPos(&out);
		}
		return out;
	}

	[[nodiscard]] UiVec2 GetContentRegionAvail() const noexcept {
		UiVec2 out {};
		if (getContentRegionAvail != nullptr) {
			getContentRegionAvail(&out);
		}
		return out;
	}

	[[nodiscard]] UiVec2 CalcTextSize(const char* str, const char* strEnd = nullptr, bool hideAfterHashes = false,
	                                  float wrapWidth = -1.0f) const noexcept {
		UiVec2 out {};
		if (calcTextSize != nullptr && str != nullptr) {
			calcTextSize(&out, str, strEnd, hideAfterHashes, wrapWidth);
		}
		return out;
	}

	void TextUnformatted(const char* str) const noexcept {
		if (text != nullptr && str != nullptr) {
			text("%s", str);
		}
	}

	void TextWrappedUnformatted(const char* str) const noexcept {
		if (textWrapped != nullptr && str != nullptr) {
			textWrapped("%s", str);
		}
	}

	void TextColoredUnformatted(const UiVec4& col, const char* str) const noexcept {
		if (str == nullptr) {
			return;
		}
		if (textColored != nullptr) {
			textColored(&col, "%s", str);
		} else {
			TextUnformatted(str);
		}
	}

	void SameLine(float offsetFromStartX = 0.0f, float spacing = -1.0f) const noexcept {
		if (sameLine != nullptr) {
			sameLine(offsetFromStartX, spacing);
		}
	}

	void Dummy(float width, float height) const noexcept {
		if (dummy != nullptr) {
			const UiVec2 sz {width, height};
			dummy(&sz);
		}
	}

	void SetCursorPos(float x, float y) const noexcept {
		if (setCursorPos != nullptr) {
			const UiVec2 pos {x, y};
			setCursorPos(&pos);
		}
	}

	[[nodiscard]] bool Selectable(const char* label, bool selected = false, int flags = 0, UiVec2 size = {}) const noexcept {
		return selectable != nullptr && label != nullptr && selectable(label, selected, flags, &size);
	}

	[[nodiscard]] bool InvisibleButton(const char* strId, UiVec2 size) const noexcept {
		return invisibleButton != nullptr && strId != nullptr && invisibleButton(strId, &size);
	}

	[[nodiscard]] bool IsItemHovered(int flags = 0) const noexcept {
		return isItemHovered != nullptr && isItemHovered(flags);
	}

	[[nodiscard]] bool CollapsingHeader(const char* label, int flags = 0) const noexcept {
		return collapsingHeader != nullptr && label != nullptr && collapsingHeader(label, flags);
	}
};

enum class SettingsTab : uint8_t {
	GameCreation = 0, // Native D2R OnlineGameOptionsPanel
	General      = 1,
	Gameplay     = 2,
	Extensions   = 3,
	Backup       = 4,
	About        = 5,
};

[[nodiscard]] constexpr bool IsOpenLoaderTab(SettingsTab tab) noexcept {
	return tab != SettingsTab::GameCreation;
}

enum class OptionsPanelAction : uint8_t {
	None = 0,
	ApplyChanges,
	ResetToDefaults,
};

[[nodiscard]] constexpr OptionsPanelAction RouteOptionsPanelMessage(
	bool olPanelVisible, SettingsTab activeTab, std::string_view target, std::string_view command) noexcept {
	if (!olPanelVisible || !IsOpenLoaderTab(activeTab) || target != "OptionsPanelMessage") {
		return OptionsPanelAction::None;
	}
	if (command == "AcceptChanges") {
		return OptionsPanelAction::ApplyChanges;
	}
	if (command == "ResetToDefaults") {
		return OptionsPanelAction::ResetToDefaults;
	}
	return OptionsPanelAction::None;
}

struct SettingsPanelFrameActions {
	bool reloadDrafts         = false;
	bool renderTabStrip       = false;
	bool renderContentPane    = false;
	bool hideNativeTabs       = false;
	bool restoreNativeTabs    = false;
	bool hideNativeOptions    = false;
	bool restoreNativeOptions = false;
};

struct SettingsPanelStateMachine {
	static constexpr uint32_t kPendingOpenTabTtlFrames = 30;

	bool                       panelWasOpen        = false;
	SettingsTab                activeTab           = SettingsTab::GameCreation;
	std::optional<SettingsTab> pendingOpenTab;
	uint32_t                   pendingOpenTtl      = 0;
	bool                       nativeTabsHidden    = false;
	bool                       nativeOptionsHidden = false;

	void RequestOpenTab(SettingsTab tab) noexcept {
		pendingOpenTab = tab;
		pendingOpenTtl = kPendingOpenTabTtlFrames;
	}

	void SelectTab(SettingsTab tab) noexcept {
		activeTab = tab;
	}

	[[nodiscard]] SettingsPanelFrameActions Update(bool charSelectVisible, bool panelVisibleAndActive) noexcept {
		SettingsPanelFrameActions actions {};
		if (!charSelectVisible || !panelVisibleAndActive) {
			if (panelWasOpen) {
				panelWasOpen = false;
				activeTab    = SettingsTab::GameCreation;
			}
			if (nativeOptionsHidden) {
				actions.restoreNativeOptions = true;
				nativeOptionsHidden          = false;
			}
			if (nativeTabsHidden) {
				actions.restoreNativeTabs = true;
				nativeTabsHidden          = false;
			}
			if (!charSelectVisible) {
				pendingOpenTab.reset();
				pendingOpenTtl = 0;
			} else if (pendingOpenTab.has_value()) {
				if (pendingOpenTtl > 0) {
					--pendingOpenTtl;
				}
				if (pendingOpenTtl == 0) {
					pendingOpenTab.reset();
				}
			}
			return actions;
		}

		if (!panelWasOpen) {
			panelWasOpen         = true;
			actions.reloadDrafts = true;
			if (pendingOpenTab.has_value()) {
				activeTab = *pendingOpenTab;
				pendingOpenTab.reset();
				pendingOpenTtl = 0;
			} else {
				activeTab = SettingsTab::GameCreation;
			}
		}

		actions.renderTabStrip = true;
		actions.hideNativeTabs = true;
		nativeTabsHidden       = true;

		if (activeTab == SettingsTab::GameCreation) {
			actions.renderContentPane = false;
			if (nativeOptionsHidden) {
				actions.restoreNativeOptions = true;
				nativeOptionsHidden          = false;
			}
		} else {
			actions.renderContentPane = true;
			actions.hideNativeOptions = true;
			nativeOptionsHidden       = true;
		}
		return actions;
	}
};

[[nodiscard]] inline constexpr const char* LogLevelToToml(LoaderLogLevel level) noexcept {
	switch (level) {
	case LoaderLogLevel::Error: return "error";
	case LoaderLogLevel::Warn:  return "warn";
	case LoaderLogLevel::Info:  return "info";
	case LoaderLogLevel::Debug: return "debug";
	case LoaderLogLevel::Trace: return "trace";
	}
	return "info";
}

[[nodiscard]] inline constexpr const char* FaultPolicyToToml(FaultPolicy policy) noexcept {
	return policy == FaultPolicy::Report ? "report" : "disable";
}

[[nodiscard]] inline bool EqualsIgnoreAsciiCase(std::string_view a, std::string_view b) noexcept {
	if (a.size() != b.size()) {
		return false;
	}
	for (size_t i = 0; i < a.size(); ++i) {
		const unsigned char ca = static_cast<unsigned char>(a[i]);
		const unsigned char cb = static_cast<unsigned char>(b[i]);
		const unsigned char la = (ca >= 'A' && ca <= 'Z') ? static_cast<unsigned char>(ca + ('a' - 'A')) : ca;
		const unsigned char lb = (cb >= 'A' && cb <= 'Z') ? static_cast<unsigned char>(cb + ('a' - 'A')) : cb;
		if (la != lb) {
			return false;
		}
	}
	return true;
}

[[nodiscard]] inline bool IsValidHotkeyName(std::string_view keyName) noexcept {
	if (keyName.empty()) {
		return false;
	}
	if (keyName.size() == 1) {
		const unsigned char c = static_cast<unsigned char>(keyName[0]);
		return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
	}
	if ((keyName[0] == 'F' || keyName[0] == 'f') && (keyName.size() == 2 || keyName.size() == 3)) {
		int num = 0;
		for (size_t i = 1; i < keyName.size(); ++i) {
			if (keyName[i] < '0' || keyName[i] > '9') {
				return false;
			}
			num = num * 10 + (keyName[i] - '0');
		}
		return num >= 1 && num <= 12;
	}
	constexpr std::string_view kNamedKeys[] = {
		"Insert", "Delete", "Home", "End", "PageUp", "PageDown", "Pause", "ScrollLock", "Backtick", "Grave", "Oem3",
	};
	for (std::string_view candidate : kNamedKeys) {
		if (EqualsIgnoreAsciiCase(keyName, candidate)) {
			return true;
		}
	}
	return false;
}

struct LoaderSettingsDraft {
	LoaderLogLevel logLevel                   = LoaderLogLevel::Info;
	bool           noDialogs                  = false;
	bool           crashDumps                 = true;
	bool           allowGlobalExtensions      = true;
	bool           allowModExtensions         = true;
	FaultPolicy    defaultFaultPolicy         = FaultPolicy::Disable;
	bool           diagnosticsProbes          = false;
	std::string    settingsHotkey             = "F10";
	bool           showMultiplayerButton      = true;
	bool           backupEnabled              = false;
	uint32_t       backupMaxBackups           = backup::kDefaultMaxBackups;
	bool           backupIncludeSharedStashes = true;

	[[nodiscard]] bool operator==(const LoaderSettingsDraft&) const = default;

	[[nodiscard]] static LoaderSettingsDraft Defaults() { return {}; }

	[[nodiscard]] static LoaderSettingsDraft FromHostSettings(const HostSettings& settings) {
		LoaderSettingsDraft draft;
		draft.logLevel                   = settings.logLevel;
		draft.noDialogs                  = settings.noDialogs;
		draft.crashDumps                 = settings.crashDumps;
		draft.allowGlobalExtensions      = settings.allowGlobalExtensions;
		draft.allowModExtensions         = settings.allowModExtensions;
		draft.defaultFaultPolicy         = settings.defaultFaultPolicy;
		draft.diagnosticsProbes          = settings.diagnosticsProbes;
		draft.settingsHotkey             = settings.settingsHotkey;
		draft.showMultiplayerButton      = settings.showMultiplayerButton;
		draft.backupEnabled              = settings.backupEnabled;
		draft.backupMaxBackups           = settings.backupMaxBackups;
		draft.backupIncludeSharedStashes = settings.backupIncludeSharedStashes;
		return draft;
	}
};

struct ModGameplayDraft {
	static constexpr int kFloorItemDisplayLimitMin = 32;
	static constexpr int kFloorItemDisplayLimitMax = 128;
	static constexpr int kAddSharedTabsMin         = 0;
	static constexpr int kAddSharedTabsMax         = 995;
	static constexpr int kAddSharedTabsWarnAbove   = 500;
	static constexpr int kSetMaterialsLimitMin     = 0;
	static constexpr int kSetMaterialsLimitMax     = 255;

	bool        showGroundSockets       = false;
	int         floorItemDisplayLimit   = 32;
	bool        displayItemLevels       = false;
	bool        itemStatRanges          = true;
	bool        maximumSockets          = true;
	int         addSharedTabs           = 0;
	int         setMaterialsLimit       = 99;
	std::string saveFormatMode          = "retail";
	std::string auraEnchantedSelection  = "3.2";
	std::string bindDemonCurseSelection = "3.2";

	[[nodiscard]] bool operator==(const ModGameplayDraft&) const = default;

	[[nodiscard]] static ModGameplayDraft Defaults() { return {}; }

	[[nodiscard]] static ModGameplayDraft FromConfigDocument(const ConfigDocument& document) {
		ModGameplayDraft draft;
		if (!document.ok()) {
			return draft;
		}
		if (const auto v = document.GetBool("d2rcore.items.show_ground_sockets"); v.ok()) {
			draft.showGroundSockets = v.value;
		}
		if (const auto v = document.GetInt("d2rcore.items.floor_item_display_limit", kFloorItemDisplayLimitMin,
		                                   kFloorItemDisplayLimitMax);
		    v.ok()) {
			draft.floorItemDisplayLimit = static_cast<int>(v.value);
		}
		if (const auto v = document.GetBool("d2rcore.items.display_item_levels"); v.ok()) {
			draft.displayItemLevels = v.value;
		}
		if (const auto v = document.GetBool("d2rcore.items.item_stat_ranges"); v.ok()) {
			draft.itemStatRanges = v.value;
		}
		if (const auto v = document.GetBool("d2rcore.items.maximum_sockets"); v.ok()) {
			draft.maximumSockets = v.value;
		}
		if (const auto v = document.GetInt("d2rcore.stash.add_shared_tabs", kAddSharedTabsMin, kAddSharedTabsMax); v.ok()) {
			draft.addSharedTabs = static_cast<int>(v.value);
		}
		if (const auto v = document.GetInt("d2rcore.stash.set_materials_limit", kSetMaterialsLimitMin, kSetMaterialsLimitMax);
		    v.ok()) {
			draft.setMaterialsLimit = static_cast<int>(v.value);
		}
		if (const auto v = document.GetString("d2rcore.save_format.mode");
		    v.ok() && (v.value == "retail" || v.value == "extended")) {
			draft.saveFormatMode = v.value;
		}
		if (const auto v = document.GetString("d2rcore.game_rules.aura_enchanted_selection");
		    v.ok() && (v.value == "3.1" || v.value == "3.2")) {
			draft.auraEnchantedSelection = v.value;
		}
		if (const auto v = document.GetString("d2rcore.game_rules.bind_demon_curse_selection");
		    v.ok() && (v.value == "3.1" || v.value == "3.2")) {
			draft.bindDemonCurseSelection = v.value;
		}
		return draft;
	}
};

struct SettingsDraftState {
	LoaderSettingsDraft loaderCommitted;
	LoaderSettingsDraft loaderDraft;
	ModGameplayDraft    modCommitted;
	ModGameplayDraft    modDraft;
	bool                hasActiveMod                   = false;
	bool                globalExtensionsSuppressedByMod = false;
	bool                restartRequiredBanner          = false;
	std::string         statusBanner;
	bool                statusIsError                  = false;

	[[nodiscard]] bool HasGeneralChanges() const noexcept {
		return loaderDraft.logLevel != loaderCommitted.logLevel
		       || loaderDraft.noDialogs != loaderCommitted.noDialogs
		       || loaderDraft.crashDumps != loaderCommitted.crashDumps
		       || loaderDraft.allowGlobalExtensions != loaderCommitted.allowGlobalExtensions
		       || loaderDraft.allowModExtensions != loaderCommitted.allowModExtensions
		       || loaderDraft.defaultFaultPolicy != loaderCommitted.defaultFaultPolicy
		       || loaderDraft.diagnosticsProbes != loaderCommitted.diagnosticsProbes
		       || loaderDraft.settingsHotkey != loaderCommitted.settingsHotkey
		       || loaderDraft.showMultiplayerButton != loaderCommitted.showMultiplayerButton;
	}

	[[nodiscard]] bool HasBackupChanges() const noexcept {
		return loaderDraft.backupEnabled != loaderCommitted.backupEnabled
		       || loaderDraft.backupMaxBackups != loaderCommitted.backupMaxBackups
		       || loaderDraft.backupIncludeSharedStashes != loaderCommitted.backupIncludeSharedStashes;
	}

	[[nodiscard]] bool HasLoaderChanges() const noexcept { return HasGeneralChanges() || HasBackupChanges(); }

	[[nodiscard]] bool IsGeneralDirty() const noexcept { return HasGeneralChanges(); }

	[[nodiscard]] bool IsBackupDirty() const noexcept { return HasBackupChanges(); }

	[[nodiscard]] bool IsGameplayDirty() const noexcept { return hasActiveMod && (modDraft != modCommitted); }

	[[nodiscard]] bool HasTabChanges(SettingsTab tab) const noexcept {
		switch (tab) {
		case SettingsTab::GameCreation:
		case SettingsTab::Extensions:
		case SettingsTab::About:        return false;
		case SettingsTab::General:      return HasGeneralChanges();
		case SettingsTab::Gameplay:     return IsGameplayDirty();
		case SettingsTab::Backup:       return HasBackupChanges();
		}
		return false;
	}

	[[nodiscard]] bool IsAnyDirty() const noexcept { return HasLoaderChanges() || IsGameplayDirty(); }

	void ResetTabToDefaults(SettingsTab tab) {
		switch (tab) {
		case SettingsTab::General: {
			const LoaderSettingsDraft defaults = LoaderSettingsDraft::Defaults();
			loaderDraft.logLevel              = defaults.logLevel;
			loaderDraft.noDialogs             = defaults.noDialogs;
			loaderDraft.crashDumps            = defaults.crashDumps;
			loaderDraft.allowGlobalExtensions = defaults.allowGlobalExtensions;
			loaderDraft.allowModExtensions    = defaults.allowModExtensions;
			loaderDraft.defaultFaultPolicy    = defaults.defaultFaultPolicy;
			loaderDraft.diagnosticsProbes     = defaults.diagnosticsProbes;
			loaderDraft.settingsHotkey        = defaults.settingsHotkey;
			loaderDraft.showMultiplayerButton = defaults.showMultiplayerButton;
			break;
		}
		case SettingsTab::Gameplay:
			if (hasActiveMod) {
				modDraft = ModGameplayDraft::Defaults();
			}
			break;
		case SettingsTab::Backup: {
			const LoaderSettingsDraft defaults     = LoaderSettingsDraft::Defaults();
			loaderDraft.backupEnabled              = defaults.backupEnabled;
			loaderDraft.backupMaxBackups           = defaults.backupMaxBackups;
			loaderDraft.backupIncludeSharedStashes = defaults.backupIncludeSharedStashes;
			break;
		}
		case SettingsTab::GameCreation:
		case SettingsTab::Extensions:
		case SettingsTab::About:
			break;
		}
	}

	void DiscardAll() {
		loaderDraft = loaderCommitted;
		modDraft    = modCommitted;
		statusBanner.clear();
		statusIsError = false;
	}

	[[nodiscard]] bool Validate(std::string& error) const {
		error.clear();
		if (!IsValidHotkeyName(loaderDraft.settingsHotkey)) {
			error = "Invalid settings hotkey '" + loaderDraft.settingsHotkey + "'.";
			return false;
		}
		if (loaderDraft.backupMaxBackups < backup::kMinMaxBackups
		    || loaderDraft.backupMaxBackups > backup::kMaxMaxBackups) {
			error = "Maximum backups per target must be between 1 and 100.";
			return false;
		}
		if (hasActiveMod) {
			if (modDraft.floorItemDisplayLimit < ModGameplayDraft::kFloorItemDisplayLimitMin
			    || modDraft.floorItemDisplayLimit > ModGameplayDraft::kFloorItemDisplayLimitMax) {
				error = "Floor item display limit must be between 32 and 128.";
				return false;
			}
			if (modDraft.addSharedTabs < ModGameplayDraft::kAddSharedTabsMin
			    || modDraft.addSharedTabs > ModGameplayDraft::kAddSharedTabsMax) {
				error = "Additional shared stash tabs must be between 0 and 995.";
				return false;
			}
			if (modDraft.setMaterialsLimit < ModGameplayDraft::kSetMaterialsLimitMin
			    || modDraft.setMaterialsLimit > ModGameplayDraft::kSetMaterialsLimitMax) {
				error = "Materials stack limit must be between 0 and 255.";
				return false;
			}
			if (modDraft.saveFormatMode != "retail" && modDraft.saveFormatMode != "extended") {
				error = "Save format mode must be \"retail\" or \"extended\".";
				return false;
			}
			if (modDraft.auraEnchantedSelection != "3.1" && modDraft.auraEnchantedSelection != "3.2") {
				error = "Aura Enchanted rules must be \"3.1\" or \"3.2\".";
				return false;
			}
			if (modDraft.bindDemonCurseSelection != "3.1" && modDraft.bindDemonCurseSelection != "3.2") {
				error = "Bind Demon curse rules must be \"3.1\" or \"3.2\".";
				return false;
			}
		}
		return true;
	}

	[[nodiscard]] std::vector<TomlPatchEntry> BuildLoaderEdits() const {
		std::vector<TomlPatchEntry> edits;
		if (loaderDraft.logLevel != loaderCommitted.logLevel) {
			edits.push_back({"core", "log_level", std::string(LogLevelToToml(loaderDraft.logLevel))});
		}
		if (loaderDraft.noDialogs != loaderCommitted.noDialogs) {
			edits.push_back({"core", "no_dialogs", loaderDraft.noDialogs});
		}
		if (loaderDraft.crashDumps != loaderCommitted.crashDumps) {
			edits.push_back({"core", "crash_dumps", loaderDraft.crashDumps});
		}
		if (loaderDraft.allowGlobalExtensions != loaderCommitted.allowGlobalExtensions) {
			edits.push_back({"plugins", "allow_global_extensions", loaderDraft.allowGlobalExtensions});
		}
		if (loaderDraft.allowModExtensions != loaderCommitted.allowModExtensions) {
			edits.push_back({"plugins", "allow_mod_extensions", loaderDraft.allowModExtensions});
		}
		if (loaderDraft.defaultFaultPolicy != loaderCommitted.defaultFaultPolicy) {
			edits.push_back({"plugins", "default_fault_policy", std::string(FaultPolicyToToml(loaderDraft.defaultFaultPolicy))});
		}
		if (loaderDraft.diagnosticsProbes != loaderCommitted.diagnosticsProbes) {
			edits.push_back({"diagnostics", "probes", loaderDraft.diagnosticsProbes});
		}
		if (loaderDraft.settingsHotkey != loaderCommitted.settingsHotkey) {
			edits.push_back({"ui", "settings_hotkey", loaderDraft.settingsHotkey});
		}
		if (loaderDraft.showMultiplayerButton != loaderCommitted.showMultiplayerButton) {
			edits.push_back({"ui", "show_multiplayer_button", loaderDraft.showMultiplayerButton});
		}
		if (loaderDraft.backupEnabled != loaderCommitted.backupEnabled) {
			edits.push_back({"backup", "enabled", loaderDraft.backupEnabled});
		}
		if (loaderDraft.backupMaxBackups != loaderCommitted.backupMaxBackups) {
			edits.push_back({"backup", "max_backups", static_cast<int64_t>(loaderDraft.backupMaxBackups)});
		}
		if (loaderDraft.backupIncludeSharedStashes != loaderCommitted.backupIncludeSharedStashes) {
			edits.push_back({"backup", "include_shared_stashes", loaderDraft.backupIncludeSharedStashes});
		}
		return edits;
	}

	[[nodiscard]] std::vector<TomlPatchEntry> BuildModEdits() const {
		std::vector<TomlPatchEntry> edits;
		if (!hasActiveMod) {
			return edits;
		}
		if (modDraft.showGroundSockets != modCommitted.showGroundSockets) {
			edits.push_back({"d2rcore.items", "show_ground_sockets", modDraft.showGroundSockets});
		}
		if (modDraft.floorItemDisplayLimit != modCommitted.floorItemDisplayLimit) {
			edits.push_back({"d2rcore.items", "floor_item_display_limit", static_cast<int64_t>(modDraft.floorItemDisplayLimit)});
		}
		if (modDraft.displayItemLevels != modCommitted.displayItemLevels) {
			edits.push_back({"d2rcore.items", "display_item_levels", modDraft.displayItemLevels});
		}
		if (modDraft.itemStatRanges != modCommitted.itemStatRanges) {
			edits.push_back({"d2rcore.items", "item_stat_ranges", modDraft.itemStatRanges});
		}
		if (modDraft.maximumSockets != modCommitted.maximumSockets) {
			edits.push_back({"d2rcore.items", "maximum_sockets", modDraft.maximumSockets});
		}
		if (modDraft.addSharedTabs != modCommitted.addSharedTabs) {
			edits.push_back({"d2rcore.stash", "add_shared_tabs", static_cast<int64_t>(modDraft.addSharedTabs)});
		}
		if (modDraft.setMaterialsLimit != modCommitted.setMaterialsLimit) {
			edits.push_back({"d2rcore.stash", "set_materials_limit", static_cast<int64_t>(modDraft.setMaterialsLimit)});
		}
		if (modDraft.saveFormatMode != modCommitted.saveFormatMode) {
			edits.push_back({"d2rcore.save_format", "mode", modDraft.saveFormatMode});
		}
		if (modDraft.auraEnchantedSelection != modCommitted.auraEnchantedSelection) {
			edits.push_back({"d2rcore.game_rules", "aura_enchanted_selection", modDraft.auraEnchantedSelection});
		}
		if (modDraft.bindDemonCurseSelection != modCommitted.bindDemonCurseSelection) {
			edits.push_back({"d2rcore.game_rules", "bind_demon_curse_selection", modDraft.bindDemonCurseSelection});
		}
		return edits;
	}

	[[nodiscard]] bool ChangedSettingsRequireRestart() const noexcept {
		if (loaderDraft.logLevel != loaderCommitted.logLevel || loaderDraft.noDialogs != loaderCommitted.noDialogs
		    || loaderDraft.crashDumps != loaderCommitted.crashDumps
		    || loaderDraft.allowGlobalExtensions != loaderCommitted.allowGlobalExtensions
		    || loaderDraft.allowModExtensions != loaderCommitted.allowModExtensions
		    || loaderDraft.defaultFaultPolicy != loaderCommitted.defaultFaultPolicy
		    || loaderDraft.diagnosticsProbes != loaderCommitted.diagnosticsProbes) {
			return true;
		}
		if (hasActiveMod
		    && (modDraft.addSharedTabs != modCommitted.addSharedTabs
		        || modDraft.saveFormatMode != modCommitted.saveFormatMode)) {
			return true;
		}
		return false;
	}

	void CommitApplied() {
		if (ChangedSettingsRequireRestart()) {
			restartRequiredBanner = true;
		}
		loaderCommitted = loaderDraft;
		if (hasActiveMod) {
			modCommitted = modDraft;
		}
	}
};

struct BackupBrowserState {
	std::vector<backup::BackupProfile>      profiles;
	size_t                                  selectedProfileIndex = 0;
	backup::BackupTargetKind                targetKind           = backup::BackupTargetKind::Character;
	std::vector<std::string>                targets;
	std::string                             selectedTarget;
	std::vector<backup::BackupSnapshotInfo> snapshots;
	std::string                             selectedSnapshotId;
	std::string                             pendingConfirmAction;
	std::string                             pendingConfirmSnapshotId;
	std::string                             statusBanner;
	bool                                    statusIsError        = false;
	bool                                    needsRefresh         = true;
};

struct SettingsUiRuntimeContext {
	Core&                        core;
	const HostSettings&          initialSettings;
	const std::filesystem::path& openLoaderTomlPath;
	const std::filesystem::path& gameRoot;
	const std::filesystem::path& loaderRoot;
	const std::wstring&          activeMod;
	const std::filesystem::path& modConfigTomlPath;
	const ModInfoMetadata&       modInfo;
	void (*refreshModSettings)() noexcept = nullptr;
};

struct ThemeScope {
	int pushedColors = 0;
	int pushedVars   = 0;
};

[[nodiscard]] ThemeScope PushOpenLoaderTheme(const SettingsUiImGui& ui) noexcept;
void                     PopOpenLoaderTheme(const SettingsUiImGui& ui, const ThemeScope& scope) noexcept;
void                     DrawSectionHeader(const SettingsUiImGui& ui, const char* title) noexcept;

inline constexpr size_t kMaxExtensionSlots = 8;

void SyncGeneralTabWidgets(const NativeUiWidgetBindings& b, void* tabContainer, const SettingsDraftState& state,
                           const SettingsUiRuntimeContext& ctx) noexcept;
[[nodiscard]] bool HandleGeneralToggle(SettingsDraftState& state, std::string_view key) noexcept;
[[nodiscard]] bool HandleGeneralStep(SettingsDraftState& state, std::string_view key, int delta) noexcept;

void SyncGameplayTabWidgets(const NativeUiWidgetBindings& b, void* tabContainer,
                            const SettingsDraftState& state) noexcept;
[[nodiscard]] bool HandleGameplayToggle(SettingsDraftState& state, std::string_view key) noexcept;
[[nodiscard]] bool HandleGameplayStep(SettingsDraftState& state, std::string_view key, int delta) noexcept;

void SyncExtensionsTabWidgets(const NativeUiWidgetBindings& b, void* tabContainer, const SettingsUiRuntimeContext& ctx,
                              const PluginSettingsDraftState& pluginDrafts) noexcept;
[[nodiscard]] bool HandleExtensionsToggle(PluginSettingsDraftState& pluginDrafts, std::string_view key) noexcept;
[[nodiscard]] bool HandleExtensionsStep(PluginSettingsDraftState& pluginDrafts, std::string_view key,
                                        int delta) noexcept;
[[nodiscard]] bool HandleExtensionsAction(const SettingsUiRuntimeContext& ctx, PluginSettingsDraftState& pluginDrafts,
                                          std::string_view action) noexcept;
// slotAndValue is "<slot>:<TOML value text>" for an on-screen slot of the active page.
[[nodiscard]] bool HandleExtensionsSetPluginDraft(PluginSettingsDraftState& pluginDrafts,
                                                  std::string_view slotAndValue) noexcept;

void RefreshBackupBrowserState(BackupBrowserState& browser, const std::filesystem::path& activeSaveDir,
                               const std::function<bool()>& inActiveGameFn);
void SyncBackupTabWidgets(const NativeUiWidgetBindings& b, void* tabContainer, const SettingsDraftState& state,
                          const BackupBrowserState& browser, const std::filesystem::path& activeSaveDir,
                          bool inActiveGame) noexcept;
[[nodiscard]] bool HandleBackupToggle(SettingsDraftState& state, std::string_view key) noexcept;
[[nodiscard]] bool HandleBackupStep(SettingsDraftState& state, BackupBrowserState& browser, std::string_view key,
                                    int delta) noexcept;
[[nodiscard]] bool HandleBackupAction(SettingsDraftState& state, BackupBrowserState& browser,
                                      const std::filesystem::path& activeSaveDir, bool inActiveGame,
                                      const std::function<bool()>& inActiveGameFn, std::string_view action) noexcept;

void SyncAboutTabWidgets(const NativeUiWidgetBindings& b, void* tabContainer,
                         const SettingsUiRuntimeContext& ctx) noexcept;
[[nodiscard]] bool HandleAboutAction(const SettingsUiRuntimeContext& ctx, std::string_view action) noexcept;

void                   OpenShellPath(const std::filesystem::path& path) noexcept;
void                   OpenShellUrl(const char* url) noexcept;
[[nodiscard]] uint32_t ParseHotkeyVirtualKey(std::string_view keyName) noexcept;

[[nodiscard]] bool ShowMultiplayerButton() noexcept;
[[nodiscard]] bool IsSettingsUiOpen() noexcept;
[[nodiscard]] bool IsCharacterSelectVisible() noexcept;

}

}
