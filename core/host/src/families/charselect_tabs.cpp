#include "ui_family.h"

#include <openloader/core/core_event_hub.h>
#include <openloader/core/game_symbols.h>
#include <openloader/core/settings.h>
#include <openloader/runtime/runtime_services.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>

namespace openloader::core {

namespace {

constexpr size_t kMaxVtableOffset = 0x1000;

using FindPanelFn = void* (*)(void* root, const char* name);
using FindChildFn = void* (*)(void* widget, const char* name);
using SetFlagFn   = void (*)(void* widget, bool value);

template <class T>
T Read(const void* object, size_t offset) noexcept {
	T value {};
	std::memcpy(&value, static_cast<const uint8_t*>(object) + offset, sizeof(value));
	return value;
}

void CallVirtualSetter(void* widget, size_t slotOffset, bool value) noexcept {
	if (widget == nullptr) {
		return;
	}
	const auto vtable = Read<const uint8_t*>(widget, 0);
	if (vtable == nullptr) {
		return;
	}
	const auto setter = reinterpret_cast<SetFlagFn>(Read<void*>(vtable, slotOffset));
	if (setter != nullptr) {
		setter(widget, value);
	}
}

void* FindCharSelectTabsWidget(FindChildFn findChild, void* panel) noexcept {
	if (void* bg = findChild(panel, "Background"); bg != nullptr) {
		if (void* cover = findChild(bg, "BackgroundCover"); cover != nullptr) {
			if (void* tabs = findChild(cover, "Tabs"); tabs != nullptr) {
				return tabs;
			}
		}
	}
	return findChild(panel, "Tabs");
}

class CharSelectTabsFamily final : public ServiceFamily, public internal::GameEventSink {
public:
	CharSelectTabsFamily(CoreEventHub& events, void** rootUi, FindPanelFn findPanel, FindChildFn findChild, size_t visibleOffset,
	                     size_t activeOffset, size_t setVisibleSlot, size_t setEnabledSlot) noexcept
		: events_(events), rootUi_(rootUi), findPanel_(findPanel), findChild_(findChild), visibleOffset_(visibleOffset),
		  activeOffset_(activeOffset), setVisibleSlot_(setVisibleSlot), setEnabledSlot_(setEnabledSlot) {}

	~CharSelectTabsFamily() override {
		events_.Unsubscribe(*this);
	}

	[[nodiscard]] bool Start() { return events_.Subscribe(*this); }

	void onOverlayFrame() noexcept override {
		const runtime::RuntimeServices* rt = runtime::ActiveRuntimeServices();
		if (rt != nullptr && rt->lifecycle.InActiveGame()) {
			return;
		}
		void* root = rootUi_ != nullptr ? *rootUi_ : nullptr;
		if (root == nullptr) {
			return;
		}
		void* panel = findPanel_(root, "CharacterSelectPanel");
		if (panel == nullptr) {
			return;
		}
		void* tabs = FindCharSelectTabsWidget(findChild_, panel);
		if (tabs == nullptr) {
			return;
		}
		if (Read<uint8_t>(tabs, visibleOffset_) != 0) {
			CallVirtualSetter(tabs, setVisibleSlot_, false);
		}
		if (Read<uint8_t>(tabs, activeOffset_) != 0) {
			CallVirtualSetter(tabs, setEnabledSlot_, false);
		}
	}

private:
	CoreEventHub& events_;
	void**        rootUi_;
	FindPanelFn   findPanel_;
	FindChildFn   findChild_;
	size_t        visibleOffset_;
	size_t        activeOffset_;
	size_t        setVisibleSlot_;
	size_t        setEnabledSlot_;
};

}

std::unique_ptr<ServiceFamily> CreateCharSelectTabsFamily(ServiceFamilyContext& context) {
	if (context.settings != nullptr && !context.settings->hideCharSelectOnlineTabs) {
		return nullptr;
	}
	if (context.events == nullptr || context.symbols == nullptr) {
		return nullptr;
	}
	auto**     rootUi         = static_cast<void**>(context.symbols->Var("game.var.root_ui"));
	const auto findPanel      = context.symbols->Fn<FindPanelFn>("game.fn.ui_find_panel");
	const auto findChild      = context.symbols->Fn<FindChildFn>("game.fn.widget_find_child");
	const auto visibleOffset  = context.symbols->Field("game.field.widget.visible");
	const auto activeOffset   = context.symbols->Field("game.field.widget.active");
	const auto setVisibleSlot = context.symbols->Const("game.const.widget_vtable_set_visible");
	const auto setEnabledSlot = context.symbols->Const("game.const.widget_vtable_set_enabled");
	if (rootUi == nullptr || findPanel == nullptr || findChild == nullptr || !visibleOffset || !activeOffset || !setVisibleSlot
	    || !setEnabledSlot || *setVisibleSlot == 0 || *setVisibleSlot > kMaxVtableOffset || *setEnabledSlot == 0
	    || *setEnabledSlot > kMaxVtableOffset) {
		return nullptr;
	}
	auto family = std::make_unique<CharSelectTabsFamily>(*context.events, rootUi, findPanel, findChild,
	                                                     static_cast<size_t>(*visibleOffset), static_cast<size_t>(*activeOffset),
	                                                     static_cast<size_t>(*setVisibleSlot), static_cast<size_t>(*setEnabledSlot));
	return family->Start() ? std::move(family) : nullptr;
}

}
