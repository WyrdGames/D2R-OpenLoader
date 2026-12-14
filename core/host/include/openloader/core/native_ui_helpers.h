#pragma once

#include <openloader/core/game_symbols.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#if defined(_MSC_VER)
#include <excpt.h>
#endif

namespace openloader::core {

inline constexpr size_t kNativeUiMaxVtableOffset      = 0x1000;
inline constexpr size_t kNativeUiMaxMessageNameSize   = 0x1000;
inline constexpr size_t kNativeUiMaxMessageTextLength = 1024u;

struct NativeUiStringView {
	const char* data = nullptr;
	size_t      size = 0;
};

struct NativeUiRect {
	int32_t x      = 0;
	int32_t y      = 0;
	int32_t width  = 0;
	int32_t height = 0;
};

struct NativeUiWidgetBindings {
	using FindPanelFn            = void* (*)(void* root, const char* name);
	using FindChildFn            = void* (*)(void* widget, const char* name);
	using SetFlagFn              = void (*)(void* widget, bool value);
	using TextBoxSetTextFn       = void (*)(void* textBox, const NativeUiStringView* text);
	using ButtonStateFn          = void (*)(void* button);
	using PanelFocusFn           = void(OL_CALL*)(void* panel);
	using FocusableWidgetFocusFn = bool(OL_CALL*)(void* widget);
	using TabBarSelectTabFn      = void(OL_CALL*)(void* tabBar, int32_t tabIndex, bool playSound);

	void**                 rootUi                         = nullptr;
	FindPanelFn            findPanel                      = nullptr;
	FindChildFn            findChild                      = nullptr;
	TextBoxSetTextFn       setText                        = nullptr;
	ButtonStateFn          enableButton                   = nullptr;
	ButtonStateFn          disableButton                  = nullptr;
	PanelFocusFn           panelFocusFn                   = nullptr;
	FocusableWidgetFocusFn widgetFocusFn                  = nullptr;
	TabBarSelectTabFn      tabBarSelectTabFn              = nullptr;
	size_t                 visibleOffset                  = 0;
	size_t                 activeOffset                   = 0;
	size_t                 rectOffset                     = 0;
	size_t                 textBoxOffset                  = 0;
	size_t                 disabledOffset                 = 0;
	size_t                 setVisibleSlot                 = 0;
	size_t                 setEnabledSlot                 = 0;
	uint32_t               rootUiInputSourceOffset        = 0;
	uint32_t               inputSourceController          = 0;
	uint32_t               navRightPanelBoundaryOffset    = 0;
	bool                   hasVisible                     = false;
	bool                   hasActive                      = false;
	bool                   hasRect                        = false;
	bool                   hasTextBox                     = false;
	bool                   hasDisabled                    = false;
	bool                   hasRootUiInputSourceOffset     = false;
	bool                   hasInputSourceController       = false;
	bool                   hasNavRightPanelBoundaryOffset = false;
	bool                   widgetsBound                   = false;
};

struct NativeUiMessageFieldOffsets {
	size_t targetOffset  = 0;
	size_t commandOffset = 0;
	size_t textOffset    = 0;
	size_t hasTextOffset = 0;
	size_t nameSize      = 0;
	bool   hasTextBound  = false;
	bool   bound         = false;
};

namespace detail {

template <class T>
[[nodiscard]] inline T ReadNativeWidgetField(const void* object, size_t offset) noexcept {
	T value {};
	std::memcpy(&value, static_cast<const uint8_t*>(object) + offset, sizeof(value));
	return value;
}

template <class T>
inline void WriteNativeWidgetField(void* object, size_t offset, T value) noexcept {
	std::memcpy(static_cast<uint8_t*>(object) + offset, &value, sizeof(value));
}

inline bool CallNativeVirtualSetter(void* widget, size_t slotOffset, bool value) noexcept {
	if (widget == nullptr || slotOffset == 0) {
		return false;
	}
	const auto* vtable = ReadNativeWidgetField<const uint8_t*>(widget, 0);
	if (vtable == nullptr) {
		return false;
	}
	const auto setter = reinterpret_cast<NativeUiWidgetBindings::SetFlagFn>(ReadNativeWidgetField<void*>(vtable, slotOffset));
	if (setter == nullptr) {
		return false;
	}
	setter(widget, value);
	return true;
}

inline bool FormatChildName(char* out, size_t outCap, const char* baseName, const char* suffix) noexcept {
	if (out == nullptr || outCap == 0 || baseName == nullptr || suffix == nullptr) {
		return false;
	}
	const size_t baseLen   = std::strlen(baseName);
	const size_t suffixLen = std::strlen(suffix);
	if (baseLen + suffixLen + 1 > outCap) {
		return false;
	}
	std::memcpy(out, baseName, baseLen);
	std::memcpy(out + baseLen, suffix, suffixLen + 1);
	return true;
}

// Plain SEH trampoline with no C++ unwindable objects so callers can use C++ types inside fn.
inline bool InvokeSehTrampoline(void (*fn)(void*) noexcept, void* ctx) noexcept {
#if defined(_MSC_VER)
	__try {
		fn(ctx);
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
#else
	fn(ctx);
	return true;
#endif
}

}

[[nodiscard]] inline NativeUiWidgetBindings ResolveNativeUiWidgetBindings(const GameSymbols& symbols) noexcept {
	NativeUiWidgetBindings b {};
	b.rootUi            = static_cast<void**>(symbols.Var("game.var.root_ui"));
	b.findPanel         = symbols.Fn<NativeUiWidgetBindings::FindPanelFn>("game.fn.ui_find_panel");
	b.findChild         = symbols.Fn<NativeUiWidgetBindings::FindChildFn>("game.fn.widget_find_child");
	b.setText           = symbols.Fn<NativeUiWidgetBindings::TextBoxSetTextFn>("game.fn.textbox_set_text");
	b.enableButton      = symbols.Fn<NativeUiWidgetBindings::ButtonStateFn>("game.fn.button_widget_enable");
	b.disableButton     = symbols.Fn<NativeUiWidgetBindings::ButtonStateFn>("game.fn.button_widget_disable");
	b.panelFocusFn      = symbols.Fn<NativeUiWidgetBindings::PanelFocusFn>("game.fn.panel_focus");
	b.widgetFocusFn     = symbols.Fn<NativeUiWidgetBindings::FocusableWidgetFocusFn>("game.fn.focusable_widget_focus");
	b.tabBarSelectTabFn = symbols.Fn<NativeUiWidgetBindings::TabBarSelectTabFn>("game.fn.tab_bar_select_tab");

	if (const auto off = symbols.Field("game.field.widget.visible")) {
		b.hasVisible    = true;
		b.visibleOffset = static_cast<size_t>(*off);
	}
	if (const auto off = symbols.Field("game.field.widget.active")) {
		b.hasActive    = true;
		b.activeOffset = static_cast<size_t>(*off);
	}
	if (const auto off = symbols.Field("game.field.widget.rect")) {
		b.hasRect    = true;
		b.rectOffset = static_cast<size_t>(*off);
	}
	if (const auto off = symbols.Field("game.field.button_widget.text_box")) {
		b.hasTextBox    = true;
		b.textBoxOffset = static_cast<size_t>(*off);
	}
	if (const auto off = symbols.Field("game.field.button_widget.disabled")) {
		b.hasDisabled    = true;
		b.disabledOffset = static_cast<size_t>(*off);
	}
	if (const auto slot = symbols.Const("game.const.widget_vtable_set_visible");
	    slot && *slot > 0 && *slot <= kNativeUiMaxVtableOffset) {
		b.setVisibleSlot = static_cast<size_t>(*slot);
	}
	if (const auto slot = symbols.Const("game.const.widget_vtable_set_enabled");
	    slot && *slot > 0 && *slot <= kNativeUiMaxVtableOffset) {
		b.setEnabledSlot = static_cast<size_t>(*slot);
	}
	if (const auto off = symbols.Field("game.field.root_ui.input_source");
	    off && *off <= (std::numeric_limits<uint32_t>::max)()) {
		b.hasRootUiInputSourceOffset = true;
		b.rootUiInputSourceOffset    = static_cast<uint32_t>(*off);
	}
	if (const auto val = symbols.Const("game.const.input_source_controller");
	    val && *val <= (std::numeric_limits<uint32_t>::max)()) {
		b.hasInputSourceController = true;
		b.inputSourceController    = static_cast<uint32_t>(*val);
	}
	if (const auto off = symbols.Field("game.field.focusable_widget.nav_right_panel_boundary");
	    off && *off <= (std::numeric_limits<uint32_t>::max)()) {
		b.hasNavRightPanelBoundaryOffset = true;
		b.navRightPanelBoundaryOffset    = static_cast<uint32_t>(*off);
	}

	b.widgetsBound = b.rootUi != nullptr && b.findPanel != nullptr && b.findChild != nullptr && b.setText != nullptr
	                 && b.enableButton != nullptr && b.disableButton != nullptr && b.hasVisible && b.hasActive
	                 && b.hasRect && b.hasTextBox && b.hasDisabled && b.setVisibleSlot != 0 && b.setEnabledSlot != 0;
	return b;
}

[[nodiscard]] inline void* FindPanel(const NativeUiWidgetBindings& b, const char* panelName) noexcept {
	if (b.rootUi == nullptr || b.findPanel == nullptr || panelName == nullptr) {
		return nullptr;
	}
	void* root = *b.rootUi;
	if (root == nullptr) {
		return nullptr;
	}
	return b.findPanel(root, panelName);
}

[[nodiscard]] inline void* FindChild(const NativeUiWidgetBindings& b, void* parent, const char* childName) noexcept {
	if (b.findChild == nullptr || parent == nullptr || childName == nullptr) {
		return nullptr;
	}
	return b.findChild(parent, childName);
}

[[nodiscard]] inline bool IsWidgetVisible(const NativeUiWidgetBindings& b, void* widget) noexcept {
	if (widget == nullptr || !b.hasVisible) {
		return false;
	}
	return detail::ReadNativeWidgetField<uint8_t>(widget, b.visibleOffset) != 0;
}

inline bool SetWidgetVisible(const NativeUiWidgetBindings& b, void* widget, bool visible) noexcept {
	if (widget == nullptr || b.setVisibleSlot == 0) {
		return false;
	}
	if (b.hasVisible && (detail::ReadNativeWidgetField<uint8_t>(widget, b.visibleOffset) != 0) == visible) {
		return true;
	}
	return detail::CallNativeVirtualSetter(widget, b.setVisibleSlot, visible);
}

inline bool SetWidgetEnabled(const NativeUiWidgetBindings& b, void* widget, bool enabled) noexcept {
	if (widget == nullptr || b.setEnabledSlot == 0) {
		return false;
	}
	if (b.hasActive && (detail::ReadNativeWidgetField<uint8_t>(widget, b.activeOffset) != 0) == enabled) {
		return true;
	}
	return detail::CallNativeVirtualSetter(widget, b.setEnabledSlot, enabled);
}

inline bool SetButtonEnabled(const NativeUiWidgetBindings& b, void* button, bool enabled) noexcept {
	if (button == nullptr) {
		return false;
	}
	if (enabled) {
		if (b.enableButton == nullptr) {
			return false;
		}
		if (!b.hasDisabled || detail::ReadNativeWidgetField<uint8_t>(button, b.disabledOffset) != 0) {
			b.enableButton(button);
		}
		return true;
	}
	if (b.disableButton == nullptr) {
		return false;
	}
	if (!b.hasDisabled || detail::ReadNativeWidgetField<uint8_t>(button, b.disabledOffset) == 0) {
		b.disableButton(button);
	}
	return true;
}

inline bool SetTextBoxText(const NativeUiWidgetBindings& b, void* textBox, std::string_view text) noexcept {
	if (textBox == nullptr || b.setText == nullptr) {
		return false;
	}
	const NativeUiStringView view {text.empty() ? "" : text.data(), text.size()};
	b.setText(textBox, &view);
	return true;
}

inline bool SetButtonText(const NativeUiWidgetBindings& b, void* button, std::string_view text) noexcept {
	if (button == nullptr || !b.hasTextBox || b.setText == nullptr) {
		return false;
	}
	void* textBox = static_cast<uint8_t*>(button) + b.textBoxOffset;
	return SetTextBoxText(b, textBox, text);
}

inline bool FocusPanel(const NativeUiWidgetBindings& b, void* panel) noexcept {
	if (panel == nullptr || b.panelFocusFn == nullptr) {
		return false;
	}
	b.panelFocusFn(panel);
	return true;
}

inline bool FocusWidget(const NativeUiWidgetBindings& b, void* widget) noexcept {
	if (widget == nullptr || b.widgetFocusFn == nullptr) {
		return false;
	}
	return b.widgetFocusFn(widget);
}

inline bool SelectTabBarIndex(const NativeUiWidgetBindings& b, void* tabBar, int32_t tabIndex,
                              bool playSound = false) noexcept {
	if (tabBar == nullptr || b.tabBarSelectTabFn == nullptr) {
		return false;
	}
	b.tabBarSelectTabFn(tabBar, tabIndex, playSound);
	return true;
}

[[nodiscard]] inline bool IsControllerInputActive(const NativeUiWidgetBindings& b) noexcept {
	if (b.rootUi == nullptr || !b.hasRootUiInputSourceOffset || !b.hasInputSourceController) {
		return false;
	}
	void* root = *b.rootUi;
	if (root == nullptr) {
		return false;
	}
	return detail::ReadNativeWidgetField<uint32_t>(root, b.rootUiInputSourceOffset) == b.inputSourceController;
}

inline bool SetNavRightPanelBoundary(const NativeUiWidgetBindings& b, void* widget, bool isBoundary) noexcept {
	if (widget == nullptr || !b.hasNavRightPanelBoundaryOffset) {
		return false;
	}
	detail::WriteNativeWidgetField<uint8_t>(widget, b.navRightPanelBoundaryOffset,
	                                        isBoundary ? uint8_t {1} : uint8_t {0});
	return true;
}

inline bool SetCheckboxPairState(const NativeUiWidgetBindings& b, void* container, const char* baseName, bool checked,
                                 bool enabled) noexcept {
	if (container == nullptr || baseName == nullptr) {
		return false;
	}
	char checkedName[256] {};
	char uncheckedName[256] {};
	if (!detail::FormatChildName(checkedName, sizeof(checkedName), baseName, "Checked")
	    || !detail::FormatChildName(uncheckedName, sizeof(uncheckedName), baseName, "Unchecked")) {
		return false;
	}
	if (void* checkboxBtn = FindChild(b, container, baseName); checkboxBtn != nullptr) {
		SetWidgetVisible(b, checkboxBtn, true);
		// Keep widget active so controller focus does not dead-end on disabled rows.
		SetWidgetEnabled(b, checkboxBtn, true);
		SetButtonEnabled(b, checkboxBtn, enabled);
		void* checkedWidget = FindChild(b, checkboxBtn, checkedName);
		if (checkedWidget == nullptr) {
			checkedWidget = FindChild(b, container, checkedName);
		}
		void* uncheckedWidget = FindChild(b, checkboxBtn, uncheckedName);
		if (uncheckedWidget == nullptr) {
			uncheckedWidget = FindChild(b, container, uncheckedName);
		}
		if (checkedWidget != nullptr) {
			SetWidgetVisible(b, checkedWidget, checked && enabled);
		}
		if (uncheckedWidget != nullptr) {
			SetWidgetVisible(b, uncheckedWidget, !checked && enabled);
		}
		return true;
	}
	void* checkedWidget   = FindChild(b, container, checkedName);
	void* uncheckedWidget = FindChild(b, container, uncheckedName);
	if (checkedWidget != nullptr) {
		SetWidgetVisible(b, checkedWidget, checked);
		SetWidgetEnabled(b, checkedWidget, checked && enabled);
		SetButtonEnabled(b, checkedWidget, enabled);
	}
	if (uncheckedWidget != nullptr) {
		SetWidgetVisible(b, uncheckedWidget, !checked);
		SetWidgetEnabled(b, uncheckedWidget, !checked && enabled);
		SetButtonEnabled(b, uncheckedWidget, enabled);
	}
	return checkedWidget != nullptr || uncheckedWidget != nullptr;
}

inline bool SetTabPairState(const NativeUiWidgetBindings& b, void* container, const char* baseName, bool active,
                            std::string_view label) noexcept {
	if (container == nullptr || baseName == nullptr) {
		return false;
	}
	char activeName[256] {};
	char inactiveName[256] {};
	if (!detail::FormatChildName(activeName, sizeof(activeName), baseName, "Active")
	    || !detail::FormatChildName(inactiveName, sizeof(inactiveName), baseName, "Inactive")) {
		return false;
	}
	void* activeWidget   = FindChild(b, container, activeName);
	void* inactiveWidget = FindChild(b, container, inactiveName);
	if (activeWidget != nullptr) {
		if (!label.empty()) {
			SetButtonText(b, activeWidget, label);
		}
		SetWidgetVisible(b, activeWidget, active);
		SetWidgetEnabled(b, activeWidget, active);
	}
	if (inactiveWidget != nullptr) {
		if (!label.empty()) {
			SetButtonText(b, inactiveWidget, label);
		}
		SetWidgetVisible(b, inactiveWidget, !active);
		SetWidgetEnabled(b, inactiveWidget, !active);
	}
	return activeWidget != nullptr || inactiveWidget != nullptr;
}

template <class Fn>
inline bool TryRunSeh(bool& faultLatched, Fn&& fn) noexcept {
	if (faultLatched) {
		return false;
	}
	struct CallState {
		std::remove_reference_t<Fn>* fn;
		bool                         threw = false;
	};
	CallState state {std::addressof(fn), false};
	auto thunk = [](void* raw) noexcept {
		auto* s = static_cast<CallState*>(raw);
		try {
			(*s->fn)();
		} catch (...) {
			s->threw = true;
		}
	};
	if (!detail::InvokeSehTrampoline(thunk, &state) || state.threw) {
		faultLatched = true;
		return false;
	}
	return true;
}

[[nodiscard]] inline NativeUiMessageFieldOffsets BindNativeUiMessageFields(const GameSymbols& symbols) noexcept {
	NativeUiMessageFieldOffsets fields {};
	const auto                  target   = symbols.Field("game.field.ui_message.target");
	const auto                  command  = symbols.Field("game.field.ui_message.command");
	const auto                  text     = symbols.Field("game.field.ui_message.text");
	const auto                  hasText  = symbols.Field("game.field.ui_message.has_text");
	const auto                  nameSize = symbols.Const("game.const.ui_message_name_size");
	if (target && command && nameSize && *nameSize > 0 && *nameSize <= kNativeUiMaxMessageNameSize) {
		fields.targetOffset  = static_cast<size_t>(*target);
		fields.commandOffset = static_cast<size_t>(*command);
		fields.nameSize      = static_cast<size_t>(*nameSize);
		fields.bound         = true;
	}
	if (fields.bound && text && hasText) {
		fields.textOffset    = static_cast<size_t>(*text);
		fields.hasTextOffset = static_cast<size_t>(*hasText);
		fields.hasTextBound  = true;
	}
	return fields;
}

template <class NeedTextFn>
[[nodiscard]] inline bool ReadNativeUiMessageFields(const NativeUiMessageFieldOffsets& fields,
                                                    const void* nativeMessage, std::string& outTarget,
                                                    std::string& outCommand, std::optional<std::string>& outText,
                                                    NeedTextFn&& needText) noexcept {
	if (!fields.bound || nativeMessage == nullptr || fields.nameSize == 0
	    || fields.nameSize > kNativeUiMaxMessageNameSize) {
		return false;
	}
	const auto*  base   = static_cast<const char*>(nativeMessage);
	const char*  target = base + fields.targetOffset;
	const size_t tLen   = strnlen(target, fields.nameSize);
	if (tLen == fields.nameSize) {
		return false;
	}
	const char*  command = base + fields.commandOffset;
	const size_t cLen    = strnlen(command, fields.nameSize);
	if (cLen == fields.nameSize) {
		return false;
	}
	try {
		const char* textPtr = nullptr;
		size_t      textLen = 0;
		if (std::forward<NeedTextFn>(needText)(std::string_view(target, tLen), std::string_view(command, cLen))
		    && fields.hasTextBound
		    && detail::ReadNativeWidgetField<uint8_t>(nativeMessage, fields.hasTextOffset) == 1u) {
			textPtr = detail::ReadNativeWidgetField<const char*>(nativeMessage, fields.textOffset);
			if (textPtr != nullptr) {
				textLen = strnlen(textPtr, kNativeUiMaxMessageTextLength);
			}
		}
		std::string                nextTarget(target, tLen);
		std::string                nextCommand(command, cLen);
		std::optional<std::string> nextText;
		if (textPtr != nullptr) {
			nextText.emplace(textPtr, textLen);
		}
		outTarget  = std::move(nextTarget);
		outCommand = std::move(nextCommand);
		outText    = std::move(nextText);
		return true;
	} catch (...) {
		return false;
	}
}

[[nodiscard]] inline bool ReadNativeUiMessageFields(const NativeUiMessageFieldOffsets& fields,
                                                    const void* nativeMessage, std::string& outTarget,
                                                    std::string& outCommand,
                                                    std::optional<std::string>& outText) noexcept {
	return ReadNativeUiMessageFields(fields, nativeMessage, outTarget, outCommand, outText,
	                                 [](std::string_view, std::string_view) noexcept { return true; });
}

}
