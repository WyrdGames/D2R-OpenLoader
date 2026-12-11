#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "ui_family.h"

#include <openloader/core/core_event_hub.h>
#include <openloader/core/game_symbols.h>
#include <openloader/core/log.h>
#include <openloader/core/settings.h>
#include <openloader/runtime/runtime_services.h>

#include <atomic>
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

struct TabsBinding {
	void**      rootUi;
	FindPanelFn findPanel;
	FindChildFn findChild;
	size_t      visibleOffset;
	size_t      activeOffset;
	size_t      setVisibleSlot;
	size_t      setEnabledSlot;
};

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

void HideCharSelectTabsUnchecked(const TabsBinding& binding) noexcept {
	void* root = binding.rootUi != nullptr ? *binding.rootUi : nullptr;
	if (root == nullptr) {
		return;
	}
	void* panel = binding.findPanel(root, "CharacterSelectPanel");
	if (panel == nullptr) {
		return;
	}
	void* tabs = FindCharSelectTabsWidget(binding.findChild, panel);
	if (tabs == nullptr) {
		return;
	}
	if (Read<uint8_t>(tabs, binding.visibleOffset) != 0) {
		CallVirtualSetter(tabs, binding.setVisibleSlot, false);
	}
	if (Read<uint8_t>(tabs, binding.activeOffset) != 0) {
		CallVirtualSetter(tabs, binding.setEnabledSlot, false);
	}
}

// Structured-exception guard stays in a plain function with no C++ destructors.
bool TryHideCharSelectTabs(const TabsBinding& binding) noexcept {
#ifdef _MSC_VER
	__try {
		HideCharSelectTabsUnchecked(binding);
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
#else
	HideCharSelectTabsUnchecked(binding);
	return true;
#endif
}

class CharSelectTabsFamily final : public ServiceFamily, public internal::GameEventSink {
public:
	CharSelectTabsFamily(CoreEventHub& events, LogSink& log, TabsBinding binding) noexcept
		: events_(events), log_(log), binding_(binding) {}

	~CharSelectTabsFamily() override {
		events_.Unsubscribe(*this);
	}

	[[nodiscard]] bool Start() { return events_.Subscribe(*this); }

	void onOverlayFrame() noexcept override {
		if (faulted_.load(std::memory_order_acquire)) {
			return;
		}
		const runtime::RuntimeServices* rt = runtime::ActiveRuntimeServices();
		if (rt != nullptr && rt->lifecycle.InActiveGame()) {
			return;
		}
		if (!TryHideCharSelectTabs(binding_)) {
			if (!faulted_.exchange(true, std::memory_order_acq_rel)) {
				log_.Write(LogLevel::Warn,
				           "Character Select Online/Offline tab hider faulted; disabling for the rest of this session.");
			}
		}
	}

private:
	CoreEventHub&     events_;
	LogSink&          log_;
	TabsBinding       binding_;
	std::atomic<bool> faulted_ {false};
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
	const TabsBinding binding {
		rootUi,
		findPanel,
		findChild,
		static_cast<size_t>(*visibleOffset),
		static_cast<size_t>(*activeOffset),
		static_cast<size_t>(*setVisibleSlot),
		static_cast<size_t>(*setEnabledSlot),
	};
	auto family = std::make_unique<CharSelectTabsFamily>(*context.events, context.log, binding);
	return family->Start() ? std::move(family) : nullptr;
}

}
