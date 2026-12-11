#include <openloader/core/game_symbols.h>
#include <openloader/core/settings_ui.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace openloader::core::settings_ui {

namespace {

using FindPanelFn = void* (*)(void* root, const char* name);
using FindChildFn = void* (*)(void* widget, const char* name);

struct NativeWidgetRect {
	int32_t x      = 0;
	int32_t y      = 0;
	int32_t width  = 0;
	int32_t height = 0;
};

constexpr int   kImGuiStyleVarWindowPadding    = 1;
constexpr int   kImGuiStyleVarWindowBorderSize = 3;
constexpr int   kImDrawCornerFlagsAll          = 0xF;
constexpr float kPi                            = 3.14159265358979323846f;

template <class T>
T ReadField(const void* object, uintptr_t offset) noexcept {
	T value {};
	std::memcpy(&value, static_cast<const uint8_t*>(object) + offset, sizeof(value));
	return value;
}

bool TryAnchorBelowQuickPlay(const GameSymbols& symbols, UiVec2 display, float buttonSize, UiVec2& outPos) noexcept {
	ScreenRect playRect {};
	if (!ResolveQuickPlayRect(symbols, display, playRect)) {
		return false;
	}
	float centerX = (playRect.left + playRect.right) * 0.5f;
	if (ShowMultiplayerButton()) {
		const float mpLeft  = playRect.right + 12.0f;
		const float mpWidth = (std::max)(playRect.Width(), 180.0f);
		const float mpRight = (std::min)(display.x - 8.0f, mpLeft + mpWidth);
		centerX             = (playRect.left + mpRight) * 0.5f;
	}
	outPos.x = centerX - buttonSize * 0.5f;
	outPos.y = playRect.bottom + 8.0f;
	return true;
}

void DrawCircleFallback(const SettingsUiImGui& ui, void* drawList, UiVec2 center, float radius, UiColor32 color,
                        float thickness) noexcept {
	if (ui.addLine == nullptr || radius <= 0.5f) {
		return;
	}
	constexpr int kSegments = 16;
	for (int i = 0; i < kSegments; ++i) {
		const float  a0 = (2.0f * kPi * static_cast<float>(i)) / static_cast<float>(kSegments);
		const float  a1 = (2.0f * kPi * static_cast<float>(i + 1)) / static_cast<float>(kSegments);
		const UiVec2 p0 {center.x + std::cos(a0) * radius, center.y + std::sin(a0) * radius};
		const UiVec2 p1 {center.x + std::cos(a1) * radius, center.y + std::sin(a1) * radius};
		ui.addLine(drawList, &p0, &p1, color, thickness);
	}
}

void DrawVectorGear(const SettingsUiImGui& ui, UiVec2 topLeft, float size, bool hovered, bool modalOpen) noexcept {
	if (ui.getWindowDrawList == nullptr || ui.addLine == nullptr || ui.addRect == nullptr || ui.addRectFilled == nullptr) {
		return;
	}
	void* drawList = ui.getWindowDrawList();
	if (drawList == nullptr) {
		return;
	}

	const UiVec2    rectMax {topLeft.x + size, topLeft.y + size};
	const UiColor32 bgCol     = modalOpen ? kColBgControlActive : (hovered ? kColBgControlHover : kColBgSurface);
	const UiColor32 borderCol = (hovered || modalOpen) ? kColAccentGold : kColBorderSubtle;
	const UiColor32 gearCol   = (hovered || modalOpen) ? kColAccentGold : kColTextPrimary;

	ui.addRectFilled(drawList, &topLeft, &rectMax, bgCol, 4.0f, kImDrawCornerFlagsAll);
	ui.addRect(drawList, &topLeft, &rectMax, borderCol, 4.0f, kImDrawCornerFlagsAll, 1.0f);

	const UiVec2 center {topLeft.x + size * 0.5f, topLeft.y + size * 0.5f};
	const float  outerR         = size * 0.27f;
	const float  toothInner     = size * 0.22f;
	const float  toothOuter     = size * 0.37f;
	const float  hubR           = size * 0.11f;
	const float  toothThickness = std::clamp(size * 0.085f, 2.4f, 4.0f);
	const float  ringThickness  = std::clamp(size * 0.065f, 1.8f, 3.0f);

	for (int i = 0; i < 8; ++i) {
		const float  angle = static_cast<float>(i) * (kPi * 0.25f);
		const float  c     = std::cos(angle);
		const float  s     = std::sin(angle);
		const UiVec2 p0 {center.x + c * toothInner, center.y + s * toothInner};
		const UiVec2 p1 {center.x + c * toothOuter, center.y + s * toothOuter};
		ui.addLine(drawList, &p0, &p1, gearCol, toothThickness);
	}

	if (ui.addCircle != nullptr) {
		ui.addCircle(drawList, &center, outerR, gearCol, 20, ringThickness);
	} else {
		DrawCircleFallback(ui, drawList, center, outerR, gearCol, ringThickness);
	}

	if (ui.addCircleFilled != nullptr) {
		ui.addCircleFilled(drawList, &center, hubR, bgCol, 16);
	}
	if (ui.addCircle != nullptr) {
		ui.addCircle(drawList, &center, hubR, gearCol, 16, ringThickness * 0.85f);
	} else {
		DrawCircleFallback(ui, drawList, center, hubR, gearCol, ringThickness * 0.85f);
	}
}

}

bool ResolveQuickPlayRect(const GameSymbols& symbols, UiVec2 display, ScreenRect& outRect) noexcept {
	outRect = {};
	auto** rootUi = static_cast<void**>(symbols.Var("game.var.root_ui"));
	if (rootUi == nullptr || *rootUi == nullptr) {
		return false;
	}
	const auto findPanel    = symbols.Fn<FindPanelFn>("game.fn.ui_find_panel");
	const auto findChild    = symbols.Fn<FindChildFn>("game.fn.widget_find_child");
	const auto rectOffset   = symbols.Field("game.field.widget.rect");
	const auto parentOffset = symbols.Field("game.field.widget.parent");
	const auto visibleOff   = symbols.Field("game.field.widget.visible");
	const auto activeOff    = symbols.Field("game.field.widget.active");
	if (findPanel == nullptr || findChild == nullptr || !rectOffset || !parentOffset) {
		return false;
	}

	constexpr const char* kHostPanels[] = {"MainMenuPanel", "MainMenuButtonRibbon"};
	for (const char* panelName : kHostPanels) {
		void* panel = findPanel(*rootUi, panelName);
		if (panel == nullptr) {
			continue;
		}
		if (visibleOff && ReadField<uint8_t>(panel, *visibleOff) == 0) {
			continue;
		}
		if (activeOff && ReadField<uint8_t>(panel, *activeOff) == 0) {
			continue;
		}
		void* playButton = findChild(panel, "QuickPlayButton");
		if (playButton == nullptr) {
			continue;
		}
		if (visibleOff && ReadField<uint8_t>(playButton, *visibleOff) == 0) {
			continue;
		}
		const NativeWidgetRect rect = ReadField<NativeWidgetRect>(playButton, *rectOffset);
		if (rect.width <= 0 || rect.height <= 0) {
			continue;
		}
		float screenX = static_cast<float>(rect.x);
		float screenY = static_cast<float>(rect.y);
		void* parent  = ReadField<void*>(playButton, *parentOffset);
		for (int depth = 0; parent != nullptr && depth < 32; ++depth) {
			const NativeWidgetRect pr = ReadField<NativeWidgetRect>(parent, *rectOffset);
			screenX += static_cast<float>(pr.x);
			screenY += static_cast<float>(pr.y);
			void* nextParent = ReadField<void*>(parent, *parentOffset);
			if (nextParent == parent) {
				break;
			}
			parent = nextParent;
		}
		const float playCenterX = screenX + static_cast<float>(rect.width) * 0.5f;
		const float playBottom  = screenY + static_cast<float>(rect.height);
		if (playCenterX >= 0.0f && playCenterX <= display.x && playBottom >= 0.0f && playBottom <= display.y) {
			outRect.left   = screenX;
			outRect.top    = screenY;
			outRect.right  = screenX + static_cast<float>(rect.width);
			outRect.bottom = playBottom;
			return true;
		}
	}
	return false;
}

bool RenderCharSelectGearButton(const SettingsUiImGui& ui, const GameSymbols& symbols, bool modalOpen) noexcept {
	if (!ui.IsContextValid() || ui.begin == nullptr || ui.end == nullptr || ui.setNextWindowPos == nullptr
	    || ui.setNextWindowSize == nullptr || ui.invisibleButton == nullptr) {
		return false;
	}
	const UiVec2 display = ui.GetDisplaySize();
	if (display.x <= 1.0f || display.y <= 1.0f) {
		return false;
	}

	const float size = std::clamp(display.y / 1080.0f * 36.0f, 32.0f, 48.0f);
	UiVec2      pos {display.x * 0.42f, display.y * 0.905f};
	(void)TryAnchorBelowQuickPlay(symbols, display, size, pos);

	const float maxX = (std::max)(8.0f, display.x - size - 8.0f);
	const float maxY = (std::max)(8.0f, display.y - size - 8.0f);
	pos.x            = std::clamp(pos.x, 8.0f, maxX);
	pos.y            = std::clamp(pos.y, 8.0f, maxY);

	int pushedVars = 0;
	if (ui.popStyleVar != nullptr) {
		if (ui.pushStyleVarVec2 != nullptr) {
			const UiVec2 zeroPad {0.0f, 0.0f};
			ui.pushStyleVarVec2(kImGuiStyleVarWindowPadding, &zeroPad);
			++pushedVars;
		}
		if (ui.pushStyleVarFloat != nullptr) {
			ui.pushStyleVarFloat(kImGuiStyleVarWindowBorderSize, 0.0f);
			++pushedVars;
		}
	}

	const UiVec2 pivot {0.0f, 0.0f};
	const UiVec2 winSize {size, size};
	ui.setNextWindowPos(&pos, kImGuiCondAlways, &pivot);
	ui.setNextWindowSize(&winSize, kImGuiCondAlways);

	constexpr int kGearWindowFlags = kImGuiWindowFlagsNoTitleBar | kImGuiWindowFlagsNoResize | kImGuiWindowFlagsNoMove
	                                 | kImGuiWindowFlagsNoScrollbar | kImGuiWindowFlagsNoScrollWithMouse
	                                 | kImGuiWindowFlagsNoCollapse | kImGuiWindowFlagsNoBackground
	                                 | kImGuiWindowFlagsNoSavedSettings;

	bool clicked = false;
	if (ui.begin("##ol_settings_gear_win", nullptr, kGearWindowFlags)) {
		clicked            = ui.InvisibleButton("##ol_settings_gear", winSize);
		const bool hovered = ui.IsItemHovered(0);
		DrawVectorGear(ui, pos, size, hovered, modalOpen);
		if (hovered && ui.beginTooltip != nullptr && ui.endTooltip != nullptr) {
			ui.beginTooltip();
			ui.TextUnformatted("OpenLoader Settings (F10)");
			ui.endTooltip();
		}
	}
	ui.end();

	if (pushedVars > 0 && ui.popStyleVar != nullptr) {
		ui.popStyleVar(pushedVars);
	}
	return clicked;
}

}
