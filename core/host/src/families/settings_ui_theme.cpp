#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>

#include <openloader/core/game_symbols.h>
#include <openloader/core/log.h>
#include <openloader/core/settings_ui.h>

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
constexpr int kImGuiStyleVarItemSpacing      = 13;
constexpr int kImGuiStyleVarGrabRounding     = 19;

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
	       && addLine != nullptr && addRect != nullptr && addRectFilled != nullptr && button != nullptr
	       && text != nullptr && sameLine != nullptr && separator != nullptr && checkbox != nullptr
	       && sliderInt != nullptr && invisibleButton != nullptr && beginChild != nullptr && endChild != nullptr;
}

ThemeScope PushOpenLoaderTheme(const SettingsUiImGui& ui) noexcept {
	ThemeScope scope;

	PushColor(ui, scope, kImGuiColText, kColTextPrimary);
	PushColor(ui, scope, kImGuiColTextDisabled, kColTextDisabled);
	PushColor(ui, scope, kImGuiColWindowBg, kColBgModal);
	PushColor(ui, scope, kImGuiColChildBg, kColBgSurface);
	PushColor(ui, scope, kImGuiColPopupBg, kColBgSurface);
	PushColor(ui, scope, kImGuiColBorder, kColBorderSubtle);
	PushColor(ui, scope, kImGuiColBorderShadow, MakeColor32(0, 0, 0, 0));
	PushColor(ui, scope, kImGuiColFrameBg, kColBgControl);
	PushColor(ui, scope, kImGuiColFrameBgHovered, kColBgControlHover);
	PushColor(ui, scope, kImGuiColFrameBgActive, kColBgControlActive);
	PushColor(ui, scope, kImGuiColScrollbarBg, kColBgModal);
	PushColor(ui, scope, kImGuiColScrollbarGrab, kColBgControl);
	PushColor(ui, scope, kImGuiColScrollbarGrabHovered, kColBgControlHover);
	PushColor(ui, scope, kImGuiColScrollbarGrabActive, kColAccentGoldDim);
	PushColor(ui, scope, kImGuiColCheckMark, kColAccentGold);
	PushColor(ui, scope, kImGuiColSliderGrab, kColAccentGoldDim);
	PushColor(ui, scope, kImGuiColSliderGrabActive, kColAccentGold);
	PushColor(ui, scope, kImGuiColButton, kColBgControl);
	PushColor(ui, scope, kImGuiColButtonHovered, kColBgControlHover);
	PushColor(ui, scope, kImGuiColButtonActive, kColBgControlActive);
	PushColor(ui, scope, kImGuiColHeader, kColBgControl);
	PushColor(ui, scope, kImGuiColHeaderHovered, kColBgControlHover);
	PushColor(ui, scope, kImGuiColHeaderActive, kColBgControlActive);
	PushColor(ui, scope, kImGuiColSeparator, kColBorderSubtle);
	PushColor(ui, scope, kImGuiColSeparatorHovered, kColBorderAccent);
	PushColor(ui, scope, kImGuiColSeparatorActive, kColAccentGold);

	PushVarFloat(ui, scope, kImGuiStyleVarWindowRounding, 4.0f);
	PushVarFloat(ui, scope, kImGuiStyleVarChildRounding, 3.0f);
	PushVarFloat(ui, scope, kImGuiStyleVarPopupRounding, 4.0f);
	PushVarFloat(ui, scope, kImGuiStyleVarFrameRounding, 3.0f);
	PushVarFloat(ui, scope, kImGuiStyleVarGrabRounding, 2.0f);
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
		ui.TextColoredUnformatted(Color32ToVec4(kColAccentGold), title);
	} else {
		ui.TextUnformatted(title);
	}
	if (ui.getWindowDrawList != nullptr && ui.addLine != nullptr && ui.getCursorScreenPos != nullptr
	    && ui.getContentRegionAvail != nullptr) {
		if (void* drawList = ui.getWindowDrawList()) {
			const UiVec2 cursor = ui.GetCursorScreenPos();
			const UiVec2 avail  = ui.GetContentRegionAvail();
			const float  width  = avail.x > 1.0f ? avail.x : 1.0f;
			const UiVec2 start {cursor.x, cursor.y};
			const UiVec2 finish {cursor.x + width, cursor.y};
			ui.addLine(drawList, &start, &finish, kColBorderSubtle, 1.0f);
			ui.Dummy(0.0f, 6.0f);
			return;
		}
	}
	if (ui.separator != nullptr) {
		ui.separator();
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
