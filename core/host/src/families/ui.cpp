#include "ui_family.h"

#include "panel_widget_game.h"

#include <openloader/core/core.h>
#include <openloader/core/core_event_hub.h>
#include <openloader/core/game_symbols.h>
#include <openloader/core/host_session.h>
#include <openloader/core/log.h>
#include <openloader/frontend/frontend.h>
#include <openloader/frontend/panel.h>
#include <openloader/frontend/widget.h>
#include <openloader/runtime/runtime_services.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::core {

namespace {

// The three UI services, destroyed in reverse order of creation.
class UiFamily final : public ServiceFamily {
public:
	explicit UiFamily(std::vector<std::unique_ptr<ServiceFamily>> parts) : parts_(std::move(parts)) {}

	~UiFamily() override {
		while (!parts_.empty()) {
			parts_.pop_back();
		}
	}

private:
	std::vector<std::unique_ptr<ServiceFamily>> parts_;
};

[[nodiscard]] bool IsPanelOpenCommand(std::string_view command) noexcept {
	return command == "OpenPanel" || command == "TogglePanel";
}

// Offers every UI message the game dispatches to the panel registry: a message that opens a plugin panel whose
// registration is not active is consumed, so the game never builds a panel its owner cannot serve.
class PanelMessageSink final : public internal::GameEventSink {
public:
	PanelMessageSink(frontend::PanelProvider& provider, UiMessageReader& reader) noexcept : provider_(provider), reader_(reader) {}

	bool onUiMessage(void* nativeMessage) noexcept override {
		try {
			UiMessage  message;
			const auto needText = [](std::string_view target, std::string_view command) noexcept {
				return target == "PanelManager" && IsPanelOpenCommand(command);
			};
			if (!reader_.Read(nativeMessage, message, needText) || message.target != "PanelManager"
			    || !IsPanelOpenCommand(message.command) || !message.text) {
				return false;
			}
			const auto inspection = provider_.Inspect();
			return std::ranges::any_of(inspection.panels, [&](const auto& panel) {
				return panel.fullName == *message.text && panel.state != D2RL::Panels::RegistrationState::Active;
			});
		} catch (...) {
			return false;
		}
	}

	uint32_t onPanelClassifyGridWidget(void* grid, ol_grid_claim* out) noexcept override {
		frontend::GridWidgetClaim claim {};
		const auto                kind = provider_.ClassifyGridWidget(grid, &claim);
		if (out != nullptr) {
			*out = {};
			if (claim.set) {
				out->ownerToken = claim.owner.generation;
				out->page       = claim.page;
				out->grid       = const_cast<void*>(claim.grid);
				out->isSet      = 1u;
			}
		}
		return static_cast<uint32_t>(kind);
	}

	uint32_t onPanelApplyPageGrid(void* grid, const ol_resolved_page* page) noexcept override {
		if (grid == nullptr || page == nullptr) {
			return kApplyPageGridUnavailable;
		}
		return provider_.ApplyGrid(grid, frontend::PanelPageGrid {page->player, page->width, page->height});
	}

	bool onPanelGridAcceptsPage(void* grid, const ol_resolved_page* page) noexcept override {
		if (grid == nullptr || page == nullptr) {
			return false;
		}
		return provider_.GridAcceptsPage(grid, frontend::PanelPageGrid {page->player, page->width, page->height});
	}

	bool onPanelPlayerPageOpenWithStockInventory() noexcept override {
		return provider_.PlayerPageOpenWithStockInventory();
	}

	bool onPanelVisitChildLayouts(uint32_t stockPanel, bool controllerLayout, ol_panel_child_layout_visitor_fn visitor,
	                              void* visitorUserData) noexcept override {
		return provider_.VisitActiveChildLayouts(stockPanel, controllerLayout, visitor, visitorUserData);
	}

	bool onPanelVisitControllerRoutes(bool clearDirty, ol_panel_controller_route_visitor_fn visitor,
	                                  void* visitorUserData) noexcept override {
		if (visitor == nullptr) {
			return provider_.VisitControllerRoutes(clearDirty, nullptr, nullptr);
		}
		struct VisitorContext {
			ol_panel_controller_route_visitor_fn visitor;
			void*                                userData;
		} context {visitor, visitorUserData};
		return provider_.VisitControllerRoutes(
		    clearDirty,
		    [](const frontend::PanelProvider::ControllerRouteSnapshot& snapshot, void* userData) {
			    const auto* ctx = static_cast<const VisitorContext*>(userData);
			    ol_panel_controller_route route {};
			    route.structSize = static_cast<uint32_t>(sizeof(route));
			    route.placement  = snapshot.placement;
			    route.flags      = snapshot.flags;
			    route.panelName  = snapshot.panelName.c_str();
			    route.labelKey   = snapshot.labelKey.c_str();
			    route.dirty      = snapshot.dirty ? 1u : 0u;
			    route.applied    = snapshot.applied ? 1u : 0u;
			    route.active     = snapshot.active ? 1u : 0u;
			    ctx->visitor(&route, ctx->userData);
		    },
		    &context);
	}

	bool onPanelSetControllerRouteActive(bool active) noexcept override {
		return provider_.SetControllerRouteActive(active);
	}

private:
	frontend::PanelProvider& provider_;
	UiMessageReader&         reader_;
};

class PanelFamily final : public ServiceFamily {
public:
	PanelFamily(ServiceFamilyContext& context, PanelBackend backend)
		: core_(context.core), tables_(context.tables), events_(*context.events), backend_(std::move(backend)),
		  provider_(*backend_.game, &frontend::InventoryPageSource()), sink_(provider_, *backend_.messages) {}

	~PanelFamily() override {
		events_.Unsubscribe(sink_);
		tables_.Disable(D2RL::ServiceId::Panel);
	}

	// Registers the provider, enables id 4, then starts listening for messages; nothing stays registered on failure.
	[[nodiscard]] bool Start() {
		if (!provider_.AttachTo(core_)) {
			return false;
		}
		if (!tables_.Enable(provider_) || !events_.Subscribe(sink_)) {
			tables_.Disable(D2RL::ServiceId::Panel);
			provider_.Detach();
			return false;
		}
		return true;
	}

private:
	Core&                   core_;
	ServiceTables&          tables_;
	CoreEventHub&           events_;
	PanelBackend            backend_;
	frontend::PanelProvider provider_;
	PanelMessageSink        sink_;
};

// The first overlay frame with a root UI runs on the thread Widget calls must come from.
class UiThreadSink final : public internal::GameEventSink {
public:
	UiThreadSink(RootUi& root, UiThreadMark& mark) noexcept : root_(root), mark_(mark) {}

	void onOverlayFrame() noexcept override {
		if (root_.Present()) {
			mark_.Capture();
		}
	}

private:
	RootUi&       root_;
	UiThreadMark& mark_;
};

class WidgetFamily final : public ServiceFamily {
public:
	WidgetFamily(ServiceFamilyContext& context, WidgetBackend backend, std::unique_ptr<UiThreadMark> thread)
		: core_(context.core), tables_(context.tables), events_(*context.events), thread_(std::move(thread)), backend_(std::move(backend)),
		  provider_(*backend_.game), sink_(*backend_.root, *thread_) {}

	~WidgetFamily() override {
		events_.Unsubscribe(sink_);
		tables_.Disable(D2RL::ServiceId::Widget);
	}

	[[nodiscard]] bool Start() {
		if (!provider_.AttachTo(core_)) {
			return false;
		}
		if (!tables_.Enable(provider_) || !events_.Subscribe(sink_)) {
			tables_.Disable(D2RL::ServiceId::Widget);
			provider_.Detach();
			return false;
		}
		return true;
	}

private:
	Core&                         core_;
	ServiceTables&                tables_;
	CoreEventHub&                 events_;
	std::unique_ptr<UiThreadMark> thread_;
	WidgetBackend                 backend_;
	frontend::WidgetProvider      provider_;
	UiThreadSink                  sink_;
};

// The shared checks of Panel and Widget: game events and a symbol table must exist.
[[nodiscard]] bool HasHostSupport(ServiceFamilyContext& context, const char* service) {
	if (context.events == nullptr) {
		context.log.Write(LogLevel::Warn, std::string(service) + " service unavailable: the host supplies no game events.");
		return false;
	}
	if (context.symbols == nullptr) {
		context.log.Write(LogLevel::Warn, std::string(service) + " service unavailable: the host binds no game symbols.");
		return false;
	}
	return true;
}

}

std::unique_ptr<ServiceFamily> CreatePanelFamily(ServiceFamilyContext& context) {
	if (!HasHostSupport(context, "Panel")) {
		return nullptr;
	}
	std::string               missing;
	runtime::RuntimeServices* services = runtime::ActiveRuntimeServices();
	auto backend = CreatePanelBackend(*context.symbols, missing, services != nullptr ? &services->resource : nullptr);
	if (!backend.game) {
		context.log.Write(LogLevel::Warn, "Panel service unavailable: the game symbol " + missing + " is not bound.");
		return nullptr;
	}
	auto family = std::make_unique<PanelFamily>(context, std::move(backend));
	if (!family->Start()) {
		context.log.Write(LogLevel::Warn, "Panel service unavailable: the provider could not be registered.");
		return nullptr;
	}
	return family;
}

std::unique_ptr<ServiceFamily> CreateWidgetFamily(ServiceFamilyContext& context) {
	if (!HasHostSupport(context, "Widget")) {
		return nullptr;
	}
	auto        thread = std::make_unique<UiThreadMark>();
	std::string missing;
	auto        backend = CreateWidgetBackend(*context.symbols, *thread, missing);
	if (!backend.game) {
		context.log.Write(LogLevel::Warn, "Widget service unavailable: the game symbol " + missing + " is not bound.");
		return nullptr;
	}
	auto family = std::make_unique<WidgetFamily>(context, std::move(backend), std::move(thread));
	if (!family->Start()) {
		context.log.Write(LogLevel::Warn, "Widget service unavailable: the provider could not be registered.");
		return nullptr;
	}
	return family;
}

std::unique_ptr<ServiceFamily> CreateUiFamily(ServiceFamilyContext& context) {
	std::vector<std::unique_ptr<ServiceFamily>> parts;
	for (auto create : {&CreateInputFamily, &CreatePanelFamily, &CreateWidgetFamily, &CreateCharSelectTabsFamily}) {
		if (auto part = create(context)) {
			parts.push_back(std::move(part));
		}
	}
	return parts.empty() ? nullptr : std::make_unique<UiFamily>(std::move(parts));
}

}
