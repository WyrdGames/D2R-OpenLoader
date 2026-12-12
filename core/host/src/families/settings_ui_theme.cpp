#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>

#include <openloader/core/game_symbols.h>
#include <openloader/core/log.h>
#include <openloader/core/settings_ui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace openloader::core::settings_ui {

namespace {

constexpr int kImGuiColText                 = 0;
constexpr int kImGuiColTextDisabled         = 1;
constexpr int kImGuiColWindowBg             = 2;
constexpr int kImGuiColChildBg              = 3;
constexpr int kImGuiColPopupBg              = 4;
constexpr int kImGuiColBorder               = 5;
constexpr int kImGuiColBorderShadow         = 6;
constexpr int kImGuiColFrameBg              = 7;
constexpr int kImGuiColFrameBgHovered       = 8;
constexpr int kImGuiColFrameBgActive        = 9;
constexpr int kImGuiColScrollbarBg          = 14;
constexpr int kImGuiColScrollbarGrab        = 15;
constexpr int kImGuiColScrollbarGrabHovered = 16;
constexpr int kImGuiColScrollbarGrabActive  = 17;
constexpr int kImGuiColCheckMark            = 18;
constexpr int kImGuiColSliderGrab           = 19;
constexpr int kImGuiColSliderGrabActive     = 20;
constexpr int kImGuiColButton               = 21;
constexpr int kImGuiColButtonHovered        = 22;
constexpr int kImGuiColButtonActive         = 23;
constexpr int kImGuiColHeader               = 24;
constexpr int kImGuiColHeaderHovered        = 25;
constexpr int kImGuiColHeaderActive         = 26;
constexpr int kImGuiColSeparator            = 27;
constexpr int kImGuiColSeparatorHovered     = 28;
constexpr int kImGuiColSeparatorActive      = 29;

constexpr int kImGuiStyleVarWindowPadding    = 1;
constexpr int kImGuiStyleVarWindowRounding   = 2;
constexpr int kImGuiStyleVarWindowBorderSize = 3;
constexpr int kImGuiStyleVarChildRounding    = 6;
constexpr int kImGuiStyleVarPopupRounding    = 8;
constexpr int kImGuiStyleVarFramePadding     = 10;
constexpr int kImGuiStyleVarFrameRounding    = 11;
constexpr int kImGuiStyleVarFrameBorderSize  = 12;
constexpr int kImGuiStyleVarItemSpacing       = 13;
constexpr int kImGuiStyleVarScrollbarRounding = 17;
constexpr int kImGuiStyleVarGrabRounding      = 19;

struct LabelSpan {
	const char* begin = nullptr;
	const char* end   = nullptr;
};

[[nodiscard]] LabelSpan VisibleLabelSpan(const char* labelWithId) noexcept {
	if (labelWithId == nullptr) {
		return {"", ""};
	}
	const char* end = labelWithId;
	while (*end != '\0') {
		if (end[0] == '#' && end[1] == '#') {
			break;
		}
		++end;
	}
	return {labelWithId, end};
}

void DrawDiamondOutline(const SettingsUiImGui& ui, void* drawList, float cx, float cy, float radius, UiColor32 color,
                        float thickness) noexcept {
	if (drawList == nullptr || ui.addLine == nullptr || radius <= 0.0f) {
		return;
	}
	const UiVec2 top {cx, cy - radius};
	const UiVec2 right {cx + radius, cy};
	const UiVec2 bottom {cx, cy + radius};
	const UiVec2 left {cx - radius, cy};
	ui.addLine(drawList, &top, &right, color, thickness);
	ui.addLine(drawList, &right, &bottom, color, thickness);
	ui.addLine(drawList, &bottom, &left, color, thickness);
	ui.addLine(drawList, &left, &top, color, thickness);
}

void DrawCenteredText(const SettingsUiImGui& ui, void* drawList, UiVec2 minP, UiVec2 maxP, UiColor32 color,
                      LabelSpan span) noexcept {
	if (drawList == nullptr || ui.addText == nullptr || span.begin == nullptr || span.end <= span.begin) {
		return;
	}
	UiVec2 textSize = ui.CalcTextSize(span.begin, span.end, false, -1.0f);
	if (textSize.y <= 0.0f) {
		textSize.y = 13.0f;
	}
	const float  width  = maxP.x - minP.x;
	const float  height = maxP.y - minP.y;
	const UiVec2 pos {
		std::floor(minP.x + (width - textSize.x) * 0.5f),
		std::floor(minP.y + (height - textSize.y) * 0.5f),
	};
	ui.addText(drawList, nullptr, 0.0f, &pos, color, span.begin, span.end, 0.0f, nullptr);
}

void PushColor(const SettingsUiImGui& ui, ThemeScope& scope, int idx, UiColor32 col) noexcept {
	if (ui.popStyleColor == nullptr) {
		return;
	}
	if (ui.pushStyleColorU32 != nullptr) {
		ui.pushStyleColorU32(idx, col);
		++scope.pushedColors;
	} else if (ui.pushStyleColorVec4 != nullptr) {
		const UiVec4 vec = Color32ToVec4(col);
		ui.pushStyleColorVec4(idx, &vec);
		++scope.pushedColors;
	}
}

void PushVarFloat(const SettingsUiImGui& ui, ThemeScope& scope, int idx, float value) noexcept {
	if (ui.popStyleVar == nullptr || ui.pushStyleVarFloat == nullptr) {
		return;
	}
	ui.pushStyleVarFloat(idx, value);
	++scope.pushedVars;
}

void PushVarVec2(const SettingsUiImGui& ui, ThemeScope& scope, int idx, UiVec2 value) noexcept {
	if (ui.popStyleVar == nullptr || ui.pushStyleVarVec2 == nullptr) {
		return;
	}
	ui.pushStyleVarVec2(idx, &value);
	++scope.pushedVars;
}

}

bool SettingsUiImGui::Resolve(const GameSymbols& symbols) noexcept {
	*this = SettingsUiImGui {};

	context = static_cast<void**>(symbols.Var("game.var.imgui_context"));
	const auto displaySize = symbols.Field("game.field.imgui_context.display_size");
	if (displaySize) {
		displaySizeOffset = *displaySize;
	}
	if (const auto mouse = symbols.Field("game.field.imgui_context.want_capture_mouse")) {
		wantCaptureMouseOffset = *mouse;
	}
	if (const auto keyboard = symbols.Field("game.field.imgui_context.want_capture_keyboard")) {
		wantCaptureKeyboardOffset = *keyboard;
	}

	begin                 = symbols.Fn<decltype(begin)>("game.fn.imgui_begin");
	end                   = symbols.Fn<decltype(end)>("game.fn.imgui_end");
	setNextWindowPos      = symbols.Fn<decltype(setNextWindowPos)>("game.fn.imgui_set_next_window_pos");
	setNextWindowSize     = symbols.Fn<decltype(setNextWindowSize)>("game.fn.imgui_set_next_window_size");
	beginChild            = symbols.Fn<decltype(beginChild)>("game.fn.imgui_begin_child");
	endChild              = symbols.Fn<decltype(endChild)>("game.fn.imgui_end_child");
	dummy                 = symbols.Fn<decltype(dummy)>("game.fn.imgui_dummy");
	setCursorPos          = symbols.Fn<decltype(setCursorPos)>("game.fn.imgui_set_cursor_pos");
	getCursorScreenPos    = symbols.Fn<decltype(getCursorScreenPos)>("game.fn.imgui_get_cursor_screen_pos");
	getContentRegionAvail = symbols.Fn<decltype(getContentRegionAvail)>("game.fn.imgui_get_content_region_avail");
	sameLine              = symbols.Fn<decltype(sameLine)>("game.fn.imgui_same_line");
	separator             = symbols.Fn<decltype(separator)>("game.fn.imgui_separator");
	pushItemWidth         = symbols.Fn<decltype(pushItemWidth)>("game.fn.imgui_push_item_width");
	popItemWidth          = symbols.Fn<decltype(popItemWidth)>("game.fn.imgui_pop_item_width");
	pushIdInt             = symbols.Fn<decltype(pushIdInt)>("game.fn.imgui_push_id_int");
	popId                 = symbols.Fn<decltype(popId)>("game.fn.imgui_pop_id");

	pushStyleColorU32  = symbols.Fn<decltype(pushStyleColorU32)>("game.fn.imgui_push_style_color_u32");
	pushStyleColorVec4 = symbols.Fn<decltype(pushStyleColorVec4)>("game.fn.imgui_push_style_color_vec4");
	popStyleColor      = symbols.Fn<decltype(popStyleColor)>("game.fn.imgui_pop_style_color");
	pushStyleVarFloat  = symbols.Fn<decltype(pushStyleVarFloat)>("game.fn.imgui_push_style_var_float");
	pushStyleVarVec2   = symbols.Fn<decltype(pushStyleVarVec2)>("game.fn.imgui_push_style_var_vec2");
	popStyleVar        = symbols.Fn<decltype(popStyleVar)>("game.fn.imgui_pop_style_var");

	button           = symbols.Fn<decltype(button)>("game.fn.imgui_button");
	checkbox         = symbols.Fn<decltype(checkbox)>("game.fn.imgui_checkbox");
	sliderInt        = symbols.Fn<decltype(sliderInt)>("game.fn.imgui_slider_int");
	selectable       = symbols.Fn<decltype(selectable)>("game.fn.imgui_selectable");
	invisibleButton  = symbols.Fn<decltype(invisibleButton)>("game.fn.imgui_invisible_button");
	inputText        = symbols.Fn<decltype(inputText)>("game.fn.imgui_input_text");
	setClipboardText = symbols.Fn<decltype(setClipboardText)>("game.fn.imgui_set_clipboard_text");
	collapsingHeader = symbols.Fn<decltype(collapsingHeader)>("game.fn.imgui_collapsing_header");
	isItemHovered    = symbols.Fn<decltype(isItemHovered)>("game.fn.imgui_is_item_hovered");
	beginTooltip     = symbols.Fn<decltype(beginTooltip)>("game.fn.imgui_begin_tooltip");
	endTooltip       = symbols.Fn<decltype(endTooltip)>("game.fn.imgui_end_tooltip");

	text         = symbols.Fn<decltype(text)>("game.fn.imgui_text");
	textWrapped  = symbols.Fn<decltype(textWrapped)>("game.fn.imgui_text_wrapped");
	textColored  = symbols.Fn<decltype(textColored)>("game.fn.imgui_text_colored");
	calcTextSize = symbols.Fn<decltype(calcTextSize)>("game.fn.imgui_calc_text_size");

	getWindowDrawList = symbols.Fn<decltype(getWindowDrawList)>("game.fn.imgui_get_window_draw_list");
	addLine           = symbols.Fn<decltype(addLine)>("game.fn.imgui_draw_list_add_line");
	addRect           = symbols.Fn<decltype(addRect)>("game.fn.imgui_draw_list_add_rect");
	addRectFilled     = symbols.Fn<decltype(addRectFilled)>("game.fn.imgui_draw_list_add_rect_filled");
	addText           = symbols.Fn<decltype(addText)>("game.fn.imgui_draw_list_add_text");
	addCircle         = symbols.Fn<decltype(addCircle)>("game.fn.imgui_draw_list_add_circle");
	addCircleFilled   = symbols.Fn<decltype(addCircleFilled)>("game.fn.imgui_draw_list_add_circle_filled");

	return context != nullptr && displaySize.has_value() && begin != nullptr && end != nullptr
	       && setNextWindowPos != nullptr && setNextWindowSize != nullptr && getWindowDrawList != nullptr
	       && getCursorScreenPos != nullptr && setCursorPos != nullptr && addLine != nullptr && addRect != nullptr
	       && addRectFilled != nullptr && addText != nullptr && calcTextSize != nullptr && isItemHovered != nullptr
	       && text != nullptr && sameLine != nullptr && separator != nullptr && checkbox != nullptr
	       && sliderInt != nullptr && invisibleButton != nullptr && beginChild != nullptr && endChild != nullptr;
}

ThemeScope PushOpenLoaderTheme(const SettingsUiImGui& ui) noexcept {
	ThemeScope scope;

	PushColor(ui, scope, kImGuiColText, kColLightGoldText);
	PushColor(ui, scope, kImGuiColTextDisabled, kColTextDisabled);
	PushColor(ui, scope, kImGuiColWindowBg, kColBgModal);
	PushColor(ui, scope, kImGuiColChildBg, kColBgSurface);
	PushColor(ui, scope, kImGuiColPopupBg, kColBgSurface);
	PushColor(ui, scope, kImGuiColBorder, kColBronzeBorder);
	PushColor(ui, scope, kImGuiColBorderShadow, MakeColor32(0, 0, 0, 0));
	PushColor(ui, scope, kImGuiColFrameBg, kColBgSurface);
	PushColor(ui, scope, kImGuiColFrameBgHovered, kColSlateButton);
	PushColor(ui, scope, kImGuiColFrameBgActive, kColSlateButtonActive);
	PushColor(ui, scope, kImGuiColScrollbarBg, kColBgModal);
	PushColor(ui, scope, kImGuiColScrollbarGrab, kColBronzeInner);
	PushColor(ui, scope, kImGuiColScrollbarGrabHovered, kColBronzeBorder);
	PushColor(ui, scope, kImGuiColScrollbarGrabActive, kColGoldHighlight);
	PushColor(ui, scope, kImGuiColCheckMark, kColGoldHighlight);
	PushColor(ui, scope, kImGuiColSliderGrab, kColGoldHighlight);
	PushColor(ui, scope, kImGuiColSliderGrabActive, kColGoldBright);
	PushColor(ui, scope, kImGuiColButton, kColSlateButton);
	PushColor(ui, scope, kImGuiColButtonHovered, kColSlateButtonHover);
	PushColor(ui, scope, kImGuiColButtonActive, kColSlateButtonActive);
	PushColor(ui, scope, kImGuiColHeader, kColSlateButton);
	PushColor(ui, scope, kImGuiColHeaderHovered, kColSlateButtonHover);
	PushColor(ui, scope, kImGuiColHeaderActive, kColSlateButtonActive);
	PushColor(ui, scope, kImGuiColSeparator, kColDividerRule);
	PushColor(ui, scope, kImGuiColSeparatorHovered, kColGoldHighlight);
	PushColor(ui, scope, kImGuiColSeparatorActive, kColGoldBright);

	PushVarFloat(ui, scope, kImGuiStyleVarWindowRounding, 1.0f);
	PushVarFloat(ui, scope, kImGuiStyleVarChildRounding, 1.0f);
	PushVarFloat(ui, scope, kImGuiStyleVarPopupRounding, 1.0f);
	PushVarFloat(ui, scope, kImGuiStyleVarFrameRounding, 1.0f);
	PushVarFloat(ui, scope, kImGuiStyleVarScrollbarRounding, 1.0f);
	PushVarFloat(ui, scope, kImGuiStyleVarGrabRounding, 1.0f);
	PushVarFloat(ui, scope, kImGuiStyleVarWindowBorderSize, 1.0f);
	PushVarFloat(ui, scope, kImGuiStyleVarFrameBorderSize, 1.0f);
	PushVarVec2(ui, scope, kImGuiStyleVarWindowPadding, UiVec2 {18.0f, 14.0f});
	PushVarVec2(ui, scope, kImGuiStyleVarItemSpacing, UiVec2 {10.0f, 8.0f});
	PushVarVec2(ui, scope, kImGuiStyleVarFramePadding, UiVec2 {8.0f, 5.0f});

	return scope;
}

void PopOpenLoaderTheme(const SettingsUiImGui& ui, const ThemeScope& scope) noexcept {
	if (scope.pushedVars > 0 && ui.popStyleVar != nullptr) {
		ui.popStyleVar(scope.pushedVars);
	}
	if (scope.pushedColors > 0 && ui.popStyleColor != nullptr) {
		ui.popStyleColor(scope.pushedColors);
	}
}

void DrawSectionHeader(const SettingsUiImGui& ui, const char* title) noexcept {
	if (title == nullptr || *title == '\0') {
		return;
	}
	if (ui.textColored != nullptr) {
		ui.TextColoredUnformatted(Color32ToVec4(kColGoldHighlight), title);
	} else {
		ui.TextUnformatted(title);
	}
	if (ui.getWindowDrawList != nullptr && ui.addLine != nullptr && ui.getCursorScreenPos != nullptr
	    && ui.getContentRegionAvail != nullptr) {
		if (void* drawList = ui.getWindowDrawList()) {
			const UiVec2 cursor = ui.GetCursorScreenPos();
			const UiVec2 avail  = ui.GetContentRegionAvail();
			const float  width  = avail.x > 14.0f ? avail.x : 14.0f;
			constexpr float kCap = 3.0f;
			const float     y    = cursor.y + kCap;
			const UiVec2    start {cursor.x + kCap * 2.0f, y};
			const UiVec2    finish {cursor.x + width - kCap * 2.0f, y};
			ui.addLine(drawList, &start, &finish, kColDividerRule, 1.0f);
			DrawDiamondOutline(ui, drawList, cursor.x + kCap, y, kCap, kColGoldHighlight, 1.2f);
			DrawDiamondOutline(ui, drawList, cursor.x + width - kCap, y, kCap, kColGoldHighlight, 1.2f);
			ui.Dummy(0.0f, 8.0f);
			return;
		}
	}
	if (ui.separator != nullptr) {
		ui.separator();
	}
}

bool DrawD2rButton(const SettingsUiImGui& ui, const char* labelWithId, UiVec2 size, D2rButtonVariant variant) noexcept {
	if (labelWithId == nullptr) {
		return false;
	}
	const LabelSpan span = VisibleLabelSpan(labelWithId);
	UiVec2 textSize = (span.end > span.begin) ? ui.CalcTextSize(span.begin, span.end, false, -1.0f) : UiVec2 {0.0f, 13.0f};
	if (textSize.y <= 0.0f) {
		textSize.y = 13.0f;
	}
	const float width  = size.x > 0.0f ? size.x : (std::max)(44.0f, textSize.x + 28.0f);
	const float height = size.y > 0.0f ? size.y : (std::max)(26.0f, textSize.y + 12.0f);

	const UiVec2 pos      = ui.GetCursorScreenPos();
	const bool   clicked  = ui.InvisibleButton(labelWithId, {width, height});
	const bool   disabled = variant == D2rButtonVariant::Disabled;
	const bool   hovered  = !disabled && ui.IsItemHovered();

	if (void* drawList = ui.getWindowDrawList != nullptr ? ui.getWindowDrawList() : nullptr) {
		UiColor32 fillCol   = kColSlateButton;
		UiColor32 borderCol = kColBronzeBorder;
		UiColor32 textCol   = kColLightGoldText;
		switch (variant) {
		case D2rButtonVariant::Standard:
			fillCol   = hovered ? kColSlateButtonHover : kColSlateButton;
			borderCol = hovered ? kColGoldBright : kColBronzeBorder;
			textCol   = hovered ? kColGoldBright : kColLightGoldText;
			break;
		case D2rButtonVariant::Primary:
		case D2rButtonVariant::ToggleActive:
			fillCol   = hovered ? MakeColor32(68, 56, 36, 255) : MakeColor32(52, 42, 28, 255);
			borderCol = hovered ? kColGoldBright : kColGoldHighlight;
			textCol   = kColGoldBright;
			break;
		case D2rButtonVariant::Danger:
			fillCol   = hovered ? kColDangerHover : kColDangerBg;
			borderCol = hovered ? kColGoldBright : kColDangerBorder;
			textCol   = hovered ? kColGoldBright : kColLightGoldText;
			break;
		case D2rButtonVariant::Disabled:
			fillCol   = MakeColor32(22, 22, 22, 220);
			borderCol = kColBronzeInner;
			textCol   = kColTextDisabled;
			break;
		}

		const UiVec2 minP {pos.x, pos.y};
		const UiVec2 maxP {pos.x + width, pos.y + height};
		if (ui.addRectFilled != nullptr) {
			ui.addRectFilled(drawList, &minP, &maxP, fillCol, 0.0f, 0);
		}
		if (ui.addLine != nullptr && width > 4.0f && height > 4.0f) {
			const UiColor32 hiCol = MakeColor32(255, 240, 200, disabled ? 12 : 28);
			const UiColor32 loCol = MakeColor32(0, 0, 0, 120);
			const UiVec2    tl {pos.x + 1.0f, pos.y + 1.0f};
			const UiVec2    tr {pos.x + width - 2.0f, pos.y + 1.0f};
			const UiVec2    bl {pos.x + 1.0f, pos.y + height - 2.0f};
			const UiVec2    br {pos.x + width - 2.0f, pos.y + height - 2.0f};
			ui.addLine(drawList, &tl, &tr, hiCol, 1.0f);
			ui.addLine(drawList, &tl, &bl, hiCol, 1.0f);
			ui.addLine(drawList, &bl, &br, loCol, 1.0f);
			ui.addLine(drawList, &tr, &br, loCol, 1.0f);
		}
		if (ui.addRect != nullptr) {
			ui.addRect(drawList, &minP, &maxP, borderCol, 0.0f, 0, 1.0f);
		}
		DrawCenteredText(ui, drawList, minP, maxP, textCol, span);
	}

	return !disabled && clicked;
}

bool DrawD2rTab(const SettingsUiImGui& ui, const char* labelWithId, bool active, float width, float height) noexcept {
	if (labelWithId == nullptr || width <= 0.0f || height <= 0.0f) {
		return false;
	}
	const LabelSpan span    = VisibleLabelSpan(labelWithId);
	const UiVec2    pos     = ui.GetCursorScreenPos();
	const bool      clicked = ui.InvisibleButton(labelWithId, {width, height});
	const bool      hovered = ui.IsItemHovered();

	if (void* drawList = ui.getWindowDrawList != nullptr ? ui.getWindowDrawList() : nullptr) {
		const UiVec2 minP {pos.x, pos.y};
		const UiVec2 maxP {pos.x + width, pos.y + height};
		if (active) {
			if (ui.addRectFilled != nullptr) {
				ui.addRectFilled(drawList, &minP, &maxP, kColTabActiveBg, 0.0f, 0);
				const UiVec2 glowMin {pos.x + 1.0f, pos.y + 1.0f};
				const UiVec2 glowMax {pos.x + width - 1.0f, pos.y + 3.0f};
				ui.addRectFilled(drawList, &glowMin, &glowMax, MakeColor32(215, 181, 109, 52), 0.0f, 0);
			}
			if (ui.addLine != nullptr) {
				const UiVec2 tl {pos.x, pos.y};
				const UiVec2 tr {pos.x + width - 1.0f, pos.y};
				const UiVec2 bl {pos.x, pos.y + height};
				const UiVec2 br {pos.x + width - 1.0f, pos.y + height};
				ui.addLine(drawList, &tl, &tr, kColGoldHighlight, 1.0f);
				ui.addLine(drawList, &tl, &bl, kColGoldHighlight, 1.0f);
				ui.addLine(drawList, &tr, &br, kColGoldHighlight, 1.0f);
				const UiVec2 il0 {pos.x + 1.0f, pos.y + 1.0f};
				const UiVec2 il1 {pos.x + 1.0f, pos.y + height - 1.0f};
				const UiVec2 ir0 {pos.x + width - 2.0f, pos.y + 1.0f};
				const UiVec2 ir1 {pos.x + width - 2.0f, pos.y + height - 1.0f};
				ui.addLine(drawList, &il0, &il1, MakeColor32(229, 199, 132, 36), 1.0f);
				ui.addLine(drawList, &ir0, &ir1, MakeColor32(229, 199, 132, 36), 1.0f);
			}
			DrawCenteredText(ui, drawList, minP, maxP, kColGoldBright, span);
		} else {
			const UiColor32 bgCol     = hovered ? MakeColor32(28, 26, 23, 245) : kColTabInactiveBg;
			const UiColor32 borderCol = hovered ? kColBronzeBorder : kColBronzeInner;
			const UiColor32 textCol   = hovered ? kColLightGoldText : kColTabInactiveText;
			if (ui.addRectFilled != nullptr) {
				ui.addRectFilled(drawList, &minP, &maxP, bgCol, 0.0f, 0);
			}
			if (ui.addRect != nullptr) {
				ui.addRect(drawList, &minP, &maxP, borderCol, 0.0f, 0, 1.0f);
			}
			if (ui.addLine != nullptr) {
				const UiVec2 bl {pos.x, pos.y + height - 1.0f};
				const UiVec2 br {pos.x + width, pos.y + height - 1.0f};
				ui.addLine(drawList, &bl, &br, kColDividerRule, 1.0f);
			}
			DrawCenteredText(ui, drawList, minP, maxP, textCol, span);
		}
	}

	return clicked;
}

bool DrawD2rDiamondArrow(const SettingsUiImGui& ui, const char* id, bool pointsRight, float size,
                         bool disabled) noexcept {
	if (id == nullptr || size <= 0.0f) {
		return false;
	}
	const UiVec2 pos     = ui.GetCursorScreenPos();
	const bool   clicked = ui.InvisibleButton(id, {size, size});
	const bool   hovered = !disabled && ui.IsItemHovered();

	if (void* drawList = ui.getWindowDrawList != nullptr ? ui.getWindowDrawList() : nullptr) {
		const float cx = pos.x + size * 0.5f;
		const float cy = pos.y + size * 0.5f;
		const float r  = (std::max)(2.0f, size * 0.5f - 1.0f);

		if (ui.addRectFilled != nullptr) {
			const float  core = r * 0.48f;
			const UiVec2 cMin {cx - core, cy - core};
			const UiVec2 cMax {cx + core, cy + core};
			ui.addRectFilled(drawList, &cMin, &cMax, hovered ? kColSlateButton : kColBgSurface, 0.0f, 0);
		}
		const UiColor32 borderCol = disabled ? kColBronzeInner : (hovered ? kColGoldBright : kColGoldHighlight);
		DrawDiamondOutline(ui, drawList, cx, cy, r, borderCol, 1.2f);

		if (ui.addLine != nullptr) {
			const UiColor32 chevCol = disabled ? kColTextDisabled : (hovered ? kColGoldBright : kColLightGoldText);
			const float     ch      = r * 0.42f;
			const float     cw      = r * 0.28f;
			if (pointsRight) {
				const UiVec2 p0 {cx - cw * 0.6f, cy - ch};
				const UiVec2 p1 {cx + cw * 1.1f, cy};
				const UiVec2 p2 {cx - cw * 0.6f, cy + ch};
				ui.addLine(drawList, &p0, &p1, chevCol, 2.0f);
				ui.addLine(drawList, &p1, &p2, chevCol, 2.0f);
			} else {
				const UiVec2 p0 {cx + cw * 0.6f, cy - ch};
				const UiVec2 p1 {cx - cw * 1.1f, cy};
				const UiVec2 p2 {cx + cw * 0.6f, cy + ch};
				ui.addLine(drawList, &p0, &p1, chevCol, 2.0f);
				ui.addLine(drawList, &p1, &p2, chevCol, 2.0f);
			}
		}
	}

	return !disabled && clicked;
}

int DrawD2rCycler(const SettingsUiImGui& ui, int rowId, float controlX, float controlWidth,
                  const char* currentText) noexcept {
	constexpr float kArrowSize = 22.0f;
	constexpr float kGap       = 6.0f;
	const float     totalWidth = (std::max)(110.0f, (std::min)(controlWidth, 240.0f));
	const float     boxWidth   = (std::max)(50.0f, totalWidth - (kArrowSize * 2.0f) - (kGap * 2.0f));

	char prevId[48] {};
	char nextId[48] {};
	std::snprintf(prevId, sizeof(prevId), "##cycle_prev_%d", rowId);
	std::snprintf(nextId, sizeof(nextId), "##cycle_next_%d", rowId);

	int delta = 0;
	ui.SameLine(controlX, 0.0f);
	if (DrawD2rDiamondArrow(ui, prevId, false, kArrowSize)) {
		delta = -1;
	}
	ui.SameLine(0.0f, kGap);

	const UiVec2 boxPos = ui.GetCursorScreenPos();
	ui.Dummy(boxWidth, kArrowSize);
	if (void* drawList = ui.getWindowDrawList != nullptr ? ui.getWindowDrawList() : nullptr) {
		const UiVec2 minP {boxPos.x, boxPos.y};
		const UiVec2 maxP {boxPos.x + boxWidth, boxPos.y + kArrowSize};
		if (ui.addRectFilled != nullptr) {
			ui.addRectFilled(drawList, &minP, &maxP, kColBgSurface, 0.0f, 0);
		}
		if (ui.addRect != nullptr) {
			ui.addRect(drawList, &minP, &maxP, kColBronzeInner, 0.0f, 0, 1.0f);
		}
		if (currentText != nullptr && *currentText != '\0') {
			DrawCenteredText(ui, drawList, minP, maxP, kColLightGoldText,
			                 LabelSpan {currentText, currentText + std::strlen(currentText)});
		}
	}

	ui.SameLine(0.0f, kGap);
	if (DrawD2rDiamondArrow(ui, nextId, true, kArrowSize)) {
		delta = 1;
	}
	return delta;
}

bool DrawD2rCheckbox(const SettingsUiImGui& ui, int rowId, float controlX, bool& value) noexcept {
	constexpr float kBoxSize = 22.0f;
	char            chkId[48] {};
	std::snprintf(chkId, sizeof(chkId), "##chk_%d", rowId);

	ui.SameLine(controlX, 0.0f);
	const UiVec2 pos     = ui.GetCursorScreenPos();
	const bool   clicked = ui.InvisibleButton(chkId, {kBoxSize, kBoxSize});
	const bool   hovered = ui.IsItemHovered();
	if (clicked) {
		value = !value;
	}

	if (void* drawList = ui.getWindowDrawList != nullptr ? ui.getWindowDrawList() : nullptr) {
		const UiVec2 minP {pos.x, pos.y};
		const UiVec2 maxP {pos.x + kBoxSize, pos.y + kBoxSize};
		if (ui.addRectFilled != nullptr) {
			ui.addRectFilled(drawList, &minP, &maxP, hovered ? kColSlateButton : kColBgSurface, 0.0f, 0);
		}
		if (ui.addLine != nullptr) {
			const UiColor32 shadow = MakeColor32(0, 0, 0, 150);
			const UiVec2    tl {pos.x + 1.0f, pos.y + 1.0f};
			const UiVec2    tr {pos.x + kBoxSize - 2.0f, pos.y + 1.0f};
			const UiVec2    bl {pos.x + 1.0f, pos.y + kBoxSize - 2.0f};
			ui.addLine(drawList, &tl, &tr, shadow, 1.0f);
			ui.addLine(drawList, &tl, &bl, shadow, 1.0f);
		}
		if (ui.addRect != nullptr) {
			const UiColor32 borderCol = hovered ? kColGoldBright : (value ? kColGoldHighlight : kColBronzeBorder);
			ui.addRect(drawList, &minP, &maxP, borderCol, 0.0f, 0, 1.0f);
		}
		if (value && ui.addLine != nullptr) {
			const UiColor32 checkCol = hovered ? kColGoldBright : kColGoldHighlight;
			const UiVec2    p0 {pos.x + 5.0f, pos.y + 11.5f};
			const UiVec2    p1 {pos.x + 9.5f, pos.y + 16.0f};
			const UiVec2    p2 {pos.x + 17.0f, pos.y + 6.5f};
			ui.addLine(drawList, &p0, &p1, checkCol, 2.4f);
			ui.addLine(drawList, &p1, &p2, checkCol, 2.4f);
		}
	}

	return clicked;
}

void DrawD2rSliderStepper(const SettingsUiImGui& ui, int rowId, float controlX, float controlWidth, int& value,
                          int minValue, int maxValue) noexcept {
	value = std::clamp(value, minValue, maxValue);
	constexpr float kArrowSize = 22.0f;
	constexpr float kGap       = 6.0f;

	char prevId[48] {};
	char nextId[48] {};
	char sliderId[48] {};
	std::snprintf(prevId, sizeof(prevId), "##step_prev_%d", rowId);
	std::snprintf(nextId, sizeof(nextId), "##step_next_%d", rowId);
	std::snprintf(sliderId, sizeof(sliderId), "##slider_%d", rowId);

	ui.SameLine(controlX, 0.0f);
	if (DrawD2rDiamondArrow(ui, prevId, false, kArrowSize, value <= minValue)) {
		value = std::clamp(value - 1, minValue, maxValue);
	}
	ui.SameLine(0.0f, kGap);

	const float sliderWidth = (std::max)(100.0f, controlWidth - (kArrowSize * 2.0f) - (kGap * 2.0f));
	ThemeScope  sliderTheme;
	PushColor(ui, sliderTheme, kImGuiColFrameBg, kColBgSurface);
	PushColor(ui, sliderTheme, kImGuiColFrameBgHovered, kColSlateButton);
	PushColor(ui, sliderTheme, kImGuiColFrameBgActive, kColSlateButtonActive);
	PushColor(ui, sliderTheme, kImGuiColBorder, kColBronzeBorder);
	PushColor(ui, sliderTheme, kImGuiColSliderGrab, kColGoldHighlight);
	PushColor(ui, sliderTheme, kImGuiColSliderGrabActive, kColGoldBright);
	if (ui.pushItemWidth != nullptr) {
		ui.pushItemWidth(sliderWidth);
	}
	if (ui.sliderInt != nullptr) {
		ui.sliderInt(sliderId, &value, minValue, maxValue, "%d");
	}
	if (ui.popItemWidth != nullptr) {
		ui.popItemWidth();
	}
	PopOpenLoaderTheme(ui, sliderTheme);

	ui.SameLine(0.0f, kGap);
	if (DrawD2rDiamondArrow(ui, nextId, true, kArrowSize, value >= maxValue)) {
		value = std::clamp(value + 1, minValue, maxValue);
	}
	value = std::clamp(value, minValue, maxValue);
}

void DrawD2rModalFrame(const SettingsUiImGui& ui, UiVec2 windowPos, UiVec2 windowSize) noexcept {
	if (windowSize.x <= 4.0f || windowSize.y <= 4.0f || ui.getWindowDrawList == nullptr) {
		return;
	}
	void* drawList = ui.getWindowDrawList();
	if (drawList == nullptr) {
		return;
	}
	const UiVec2 minP {windowPos.x, windowPos.y};
	const UiVec2 maxP {windowPos.x + windowSize.x, windowPos.y + windowSize.y};
	if (ui.addRect != nullptr) {
		ui.addRect(drawList, &minP, &maxP, kColBronzeBorder, 0.0f, 0, 1.5f);
		if (windowSize.x > 10.0f && windowSize.y > 10.0f) {
			const UiVec2 innerMin {minP.x + 3.0f, minP.y + 3.0f};
			const UiVec2 innerMax {maxP.x - 3.0f, maxP.y - 3.0f};
			ui.addRect(drawList, &innerMin, &innerMax, kColBronzeInner, 0.0f, 0, 1.0f);
		}
	}
	if (ui.addLine != nullptr) {
		const float  arm = (std::min)(10.0f, (std::min)(windowSize.x, windowSize.y) * 0.25f);
		const UiVec2 tl {minP.x, minP.y};
		const UiVec2 tr {maxP.x - 1.0f, minP.y};
		const UiVec2 bl {minP.x, maxP.y - 1.0f};
		const UiVec2 br {maxP.x - 1.0f, maxP.y - 1.0f};

		const UiVec2 tlX {tl.x + arm, tl.y};
		const UiVec2 tlY {tl.x, tl.y + arm};
		const UiVec2 trX {tr.x - arm, tr.y};
		const UiVec2 trY {tr.x, tr.y + arm};
		const UiVec2 blX {bl.x + arm, bl.y};
		const UiVec2 blY {bl.x, bl.y - arm};
		const UiVec2 brX {br.x - arm, br.y};
		const UiVec2 brY {br.x, br.y - arm};

		ui.addLine(drawList, &tl, &tlX, kColGoldHighlight, 1.5f);
		ui.addLine(drawList, &tl, &tlY, kColGoldHighlight, 1.5f);
		ui.addLine(drawList, &tr, &trX, kColGoldHighlight, 1.5f);
		ui.addLine(drawList, &tr, &trY, kColGoldHighlight, 1.5f);
		ui.addLine(drawList, &bl, &blX, kColGoldHighlight, 1.5f);
		ui.addLine(drawList, &bl, &blY, kColGoldHighlight, 1.5f);
		ui.addLine(drawList, &br, &brX, kColGoldHighlight, 1.5f);
		ui.addLine(drawList, &br, &brY, kColGoldHighlight, 1.5f);
	}
}

void OpenShellPath(const std::filesystem::path& path) noexcept {
	if (path.empty()) {
		return;
	}
	try {
		const std::wstring target = path.wstring();
		if (target.empty()) {
			return;
		}
		ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
	} catch (...) {
	}
}

void OpenShellUrl(const char* url) noexcept {
	if (url == nullptr) {
		return;
	}
	const std::string_view sv(url);
	if (sv.size() <= 8 || sv.substr(0, 8) != "https://") {
		return;
	}
	for (const char ch : sv) {
		const auto u = static_cast<unsigned char>(ch);
		if (u <= 0x20 || u == 0x7F || ch == '"' || ch == '<' || ch == '>' || ch == '\\' || ch == '`') {
			return;
		}
	}
	try {
		const std::wstring target = Widen(sv);
		if (target.empty()) {
			return;
		}
		ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
	} catch (...) {
	}
}

uint32_t ParseHotkeyVirtualKey(std::string_view keyName) noexcept {
	if (keyName.empty()) {
		return VK_F10;
	}
	if ((keyName[0] == 'F' || keyName[0] == 'f') && (keyName.size() == 2 || keyName.size() == 3)) {
		int num = 0;
		bool digits = true;
		for (size_t i = 1; i < keyName.size(); ++i) {
			if (keyName[i] < '0' || keyName[i] > '9') {
				digits = false;
				break;
			}
			num = num * 10 + (keyName[i] - '0');
		}
		if (digits && num >= 1 && num <= 12) {
			return static_cast<uint32_t>(VK_F1 + (num - 1));
		}
	}
	if (keyName.size() == 1) {
		const unsigned char c = static_cast<unsigned char>(keyName[0]);
		if (c >= 'a' && c <= 'z') {
			return static_cast<uint32_t>(c - ('a' - 'A'));
		}
		if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
			return static_cast<uint32_t>(c);
		}
	}
	if (EqualsIgnoreAsciiCase(keyName, "Insert")) {
		return VK_INSERT;
	}
	if (EqualsIgnoreAsciiCase(keyName, "Delete")) {
		return VK_DELETE;
	}
	if (EqualsIgnoreAsciiCase(keyName, "Home")) {
		return VK_HOME;
	}
	if (EqualsIgnoreAsciiCase(keyName, "End")) {
		return VK_END;
	}
	if (EqualsIgnoreAsciiCase(keyName, "PageUp")) {
		return VK_PRIOR;
	}
	if (EqualsIgnoreAsciiCase(keyName, "PageDown")) {
		return VK_NEXT;
	}
	if (EqualsIgnoreAsciiCase(keyName, "Pause")) {
		return VK_PAUSE;
	}
	if (EqualsIgnoreAsciiCase(keyName, "ScrollLock")) {
		return VK_SCROLL;
	}
	if (EqualsIgnoreAsciiCase(keyName, "Backtick") || EqualsIgnoreAsciiCase(keyName, "Grave")
	    || EqualsIgnoreAsciiCase(keyName, "Oem3")) {
		return VK_OEM_3;
	}
	return VK_F10;
}

}
