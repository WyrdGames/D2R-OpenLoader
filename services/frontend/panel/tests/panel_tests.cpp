// Panel service (id 4) against a fake panel manager, plus a fixture plugin.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "frontend_test.h"

#include <openloader/frontend/panel.h>

#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include FIXTURE_PATHS_HEADER

using namespace openloader::frontend;
using namespace openloader::frontend::test;
using namespace D2RL::Panels;

namespace {

constexpr uint32_t U(Result r) {
	return static_cast<uint32_t>(r);
}

// A panel manager: widgets that exist, and names that an open message loads.
struct FakeGame final : PanelGame {
	bool                                    root = true;
	std::map<std::string, PanelWidgetState> widgets;
	std::set<std::string>                   loadable;
	std::vector<std::string>                messages;
	bool                                    consumed  = false;
	uint32_t                                resource  = 0;
	int                                     refreshes = 0;
	uint32_t                                applyResult = 0;
	std::vector<std::string>                applied;
	std::function<void()>                   onFind;
	bool                                    stuck = false; // messages change nothing

	bool HasRootUi() noexcept override { return root; }

	std::optional<PanelWidgetState> FindPanel(const std::string& name) noexcept override {
		if (onFind) {
			auto hook = std::move(onFind);
			onFind    = nullptr;
			hook();
		}
		const auto it = widgets.find(name);
		return it != widgets.end() ? std::optional(it->second) : std::nullopt;
	}

	PanelMessageReport SendPanelMessage(PanelOp op, const std::string& name) noexcept override {
		static const char* commands[] = {"OpenPanel", "ClosePanel", "TogglePanel"};
		messages.push_back(std::string(commands[static_cast<uint32_t>(op)]) + "|" + name);
		if (stuck) {
			return {consumed};
		}
		auto it = widgets.find(name);
		if (it == widgets.end()) {
			if (op == PanelOp::Close || !loadable.contains(name)) {
				return {consumed};
			}
			it = widgets.emplace(name, PanelWidgetState {}).first;
		}
		bool open = op == PanelOp::Open || (op == PanelOp::Toggle && !(it->second.visible && it->second.active));
		it->second = {open, open};
		return {consumed};
	}

	uint32_t ResourceStatus(const std::string&) noexcept override { return resource; }
	void RefreshControllerOverlay() noexcept override { ++refreshes; }

	uint32_t ApplyPlayerPageGrid(const std::string& panel, const std::string& child,
	                             const PanelPageGrid& grid) noexcept override {
		applied.push_back(panel + ":" + child + ":" + std::to_string(grid.width));
		return applyResult;
	}

	std::map<std::string, const void*> grids; // "panel:child"
	std::map<const void*, uint8_t>     modes;
	int                                gridLookups = 0;

	const void* FindBoundGrid(const std::string& panel, const std::string& child) noexcept override {
		++gridLookups;
		const auto it = grids.find(panel + ":" + child);
		return IsOpen(panel) && it != grids.end() ? it->second : nullptr;
	}

	uint8_t GridMode(const void* widget) noexcept override {
		const auto it = modes.find(widget);
		return it != modes.end() ? it->second : 0;
	}

	uint32_t                 applyGridResult = 0;
	std::vector<const void*> appliedWidgets;
	bool                     acceptPage = true;

	uint32_t ApplyGrid(void* widget, const PanelPageGrid& grid) noexcept override {
		if (widget == nullptr || grid.page == nullptr || grid.width == 0 || grid.height == 0) {
			return 1u;
		}
		appliedWidgets.push_back(widget);
		return applyGridResult;
	}

	bool GridAcceptsPage(const void* widget, const PanelPageGrid& page) noexcept override {
		return acceptPage && widget != nullptr && page.page != nullptr && page.width > 0 && page.height > 0 && GridMode(widget) == 0;
	}

	bool IsStockInventoryOpen() noexcept override { return IsOpen("InventoryPanel"); }

	bool IsOpen(const std::string& name) const {
		const auto it = widgets.find(name);
		return it != widgets.end() && it->second.visible && it->second.active;
	}
};

struct FakePages final : PanelPageSource {
	Result   owner   = Result::Success;
	uint32_t resolve = 0;
	Result CheckPageOwner(const openloader::core::OwnerKey&, D2RL::Inventory::PageRegistrationHandle) noexcept override {
		return owner;
	}
	uint32_t ResolvePage(const openloader::core::OwnerKey&, D2RL::Inventory::PageRegistrationHandle, PanelPageGrid& grid) noexcept override {
		grid.width = 10;
		return resolve;
	}
};

template <typename F>
auto OnThread(F fn) {
	decltype(fn()) result {};
	std::thread    thread([&] { result = fn(); });
	thread.join();
	return result;
}

// Memory that faults on read.
const char* Unreadable() {
	static void* page = VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_NOACCESS);
	return static_cast<const char*>(page);
}

struct Fixture {
	Host          host;
	FakeGame      game;
	FakePages     pages;
	PanelProvider provider {game, &pages};

	Fixture() { CHECK(provider.AttachTo(*host.core)); }

	const D2RL::PanelService* Service(const D2RL::PluginContext* context) {
		const void* table = nullptr;
		CHECK(openloader::core::Core::Api().queryService(context, D2RL::ServiceId::Panel, 1, &table) ==
		      D2RL::ServiceQueryResult::Success);
		return static_cast<const D2RL::PanelService*>(table);
	}

	uint32_t Register(const FakeOwner& owner, const char* id, RegistrationHandle* handle, uint32_t flags = 0) {
		const PanelRegistration registration {PanelRegistrationSize, static_cast<PanelFlags>(flags), id};
		return U(Service(&owner.context)->registerPanel(&owner.context, &registration, handle));
	}

	RegistrationHandle Staged(const FakeOwner& owner, const char* id) {
		RegistrationHandle handle = 0;
		CHECK_EQ(Register(owner, id, &handle), 0u);
		CHECK(handle != 0);
		return handle;
	}

	bool Publish(const FakeOwner& owner) { return host.core->Owners().Publish(owner.key); }
};

ControllerRouteRegistration Route(RegistrationHandle panel, const char* label) {
	return {ControllerRouteRegistrationSize, static_cast<ControllerRouteFlags>(1), panel,
	        ControllerRoutePlacement::AfterPlayerInventory, 0, label};
}

}

FRONTEND_TEST(table_layout) {
	Fixture   f;
	FakeOwner owner(*f.host.core, "panel.a");
	const auto* service = f.Service(&owner.context);
	CHECK(service == f.provider.Table());
	CHECK_EQ(service->serviceSize, static_cast<uint32_t>(sizeof(D2RL::PanelService)));
	CHECK_EQ(service->serviceSize, 0x60u);
	CHECK_EQ(service->serviceVersion, 1u);
	CHECK(service->registerPanel && service->unregisterPanel && service->getPanelInfo && service->openPanel &&
	      service->closePanel && service->togglePanel && service->bindPlayerPageGrid &&
	      service->registerChildLayout && service->unregisterChildLayout && service->registerControllerRoute &&
	      service->unregisterControllerRoute);
	CHECK(f.provider.Id() == D2RL::ServiceId::Panel);
	CHECK_EQ(f.provider.Version(), 1u);

	// A detached provider leaves the table answering Unavailable.
	f.provider.Detach();
	CHECK_EQ(U(service->openPanel(&owner.context, 1)), U(Result::Unavailable));
}

FRONTEND_TEST(register_panel_validation) {
	Fixture   f;
	FakeOwner owner(*f.host.core, "panel.a", false);
	const auto* s = f.Service(&owner.context);
	RegistrationHandle h = 77;

	CHECK_EQ(U(s->registerPanel(&owner.context, nullptr, nullptr)), 1u);
	CHECK_EQ(U(s->registerPanel(&owner.context, nullptr, &h)), 1u);
	CHECK_EQ(h, 0u);
	PanelRegistration r {8, PanelFlags::None, "Ok"};
	CHECK_EQ(U(s->registerPanel(&owner.context, &r, &h)), 1u);
	r = {PanelRegistrationSize, PanelFlags::None, nullptr};
	CHECK_EQ(U(s->registerPanel(&owner.context, &r, &h)), 1u);
	CHECK_EQ(f.Register(owner, "Ok", &h, 4), 2u);
	CHECK_EQ(f.Register(owner, "", &h), 1u);
	CHECK_EQ(f.Register(owner, "bad id", &h), 1u);
	CHECK_EQ(f.Register(owner, "bad/id", &h), 1u);
	const std::string longId(65, 'a');
	CHECK_EQ(f.Register(owner, longId.c_str(), &h), 1u);
	CHECK_EQ(f.Register(owner, Unreadable(), &h), 10u);
	// Inactive owner: no context.
	r = {PanelRegistrationSize, PanelFlags::None, "Ok"};
	CHECK_EQ(U(s->registerPanel(nullptr, &r, &h)), 7u);

	const std::string maxId(64, 'b');
	CHECK_EQ(f.Register(owner, maxId.c_str(), &h, 3), 0u);
	CHECK_EQ(f.Register(owner, maxId.c_str(), &h), 4u);
	CHECK_EQ(h, 0u);

	// localIds are shared with child layouts.
	const ChildLayoutRegistration child {ChildLayoutRegistrationSize, static_cast<ChildLayoutFlags>(0),
	                                     StockPanel::PlayerInventory, 0, "Shared"};
	ChildLayoutHandle             ch = 0;
	CHECK_EQ(U(s->registerChildLayout(&owner.context, &child, &ch)), 0u);
	CHECK_EQ(f.Register(owner, "Shared", &h), 4u);

	// Registrations of one owner stay on one thread.
	CHECK_EQ(OnThread([&] { RegistrationHandle t = 0; return f.Register(owner, "Other", &t); }), 6u);

	// 64 panels per owner.
	for (int i = 1; i < 64; ++i) {
		CHECK_EQ(f.Register(owner, ("p" + std::to_string(i)).c_str(), &h), 0u);
	}
	CHECK_EQ(f.provider.PanelCount(owner.key), 64u);
	CHECK_EQ(f.Register(owner, "p64", &h), 3u);

	// Published owners cannot register.
	FakeOwner published(*f.host.core, "panel.b");
	CHECK_EQ(f.Register(published, "Late", &h), 6u);
}

FRONTEND_TEST(register_needs_ui_thread) {
	Fixture   f;
	FakeOwner first(*f.host.core, "panel.a", false);
	f.Staged(first, "One");
	CHECK(f.Publish(first));
	CHECK_EQ(f.provider.UiThread(), static_cast<uint32_t>(GetCurrentThreadId()));

	FakeOwner second(*f.host.core, "panel.b", false);
	CHECK_EQ(OnThread([&] { RegistrationHandle h = 0; return f.Register(second, "Two", &h); }), 6u);
	CHECK_EQ(OnThread([&] {
		const ChildLayoutRegistration child {ChildLayoutRegistrationSize, static_cast<ChildLayoutFlags>(0),
		                                     StockPanel::PlayerInventory, 0, "Two"};
		ChildLayoutHandle             h = 0;
		return U(f.Service(&second.context)->registerChildLayout(&second.context, &child, &h));
	}), 6u);
	f.Staged(second, "Two");
}

FRONTEND_TEST(publish_rules) {
	Fixture f;
	// An owner without registrations publishes without capturing a thread.
	FakeOwner empty(*f.host.core, "panel.empty");
	CHECK_EQ(f.provider.UiThread(), 0u);

	// Registrations made on another thread fail publication.
	FakeOwner remote(*f.host.core, "panel.remote", false);
	CHECK_EQ(OnThread([&] { RegistrationHandle h = 0; return f.Register(remote, "Remote", &h); }), 0u);
	CHECK(!f.Publish(remote));
	CHECK_EQ(f.provider.UiThread(), 0u);

	FakeOwner local(*f.host.core, "panel.local", false);
	const auto handle = f.Staged(local, "Local");
	CHECK(f.provider.PanelState(handle) == RegistrationState::Staged);
	CHECK(f.Publish(local));
	CHECK(f.provider.PanelState(handle) == RegistrationState::Active);
	CHECK_EQ(f.provider.PanelName(handle).value_or(""), std::string("panel.local/Local"));
}

FRONTEND_TEST(unregister_panel) {
	Fixture   f;
	FakeOwner a(*f.host.core, "panel.a", false);
	FakeOwner b(*f.host.core, "panel.b", false);
	const auto* s = f.Service(&a.context);

	CHECK_EQ(U(s->unregisterPanel(nullptr, 1)), 1u);
	CHECK_EQ(U(s->unregisterPanel(&a.context, 0)), 1u);
	CHECK_EQ(U(s->unregisterPanel(&a.context, 999)), 5u);
	const auto staged = f.Staged(a, "Staged");
	CHECK_EQ(U(s->unregisterPanel(&b.context, staged)), 8u);
	CHECK_EQ(OnThread([&] { return U(s->unregisterPanel(&a.context, staged)); }), 6u);
	CHECK_EQ(U(s->unregisterPanel(&a.context, staged)), 0u);
	CHECK_EQ(U(s->unregisterPanel(&a.context, staged)), 5u);

	const auto open    = f.Staged(a, "Open");
	const auto missing = f.Staged(a, "Missing");
	const auto stuck   = f.Staged(a, "Stuck");
	CHECK(f.Publish(a));
	f.game.loadable.insert("panel.a/Open");
	CHECK_EQ(U(s->openPanel(&a.context, open)), 0u);
	CHECK(f.game.IsOpen("panel.a/Open"));
	CHECK_EQ(OnThread([&] { return U(s->unregisterPanel(&a.context, open)); }), 6u);
	CHECK_EQ(U(s->unregisterPanel(&a.context, open)), 0u);
	CHECK(!f.game.IsOpen("panel.a/Open"));
	CHECK_EQ(f.game.messages.back(), std::string("ClosePanel|panel.a/Open"));

	// No widget: closing succeeds without a message.
	const size_t sent = f.game.messages.size();
	CHECK_EQ(U(s->unregisterPanel(&a.context, missing)), 0u);
	CHECK_EQ(f.game.messages.size(), sent);

	// A close that fails keeps the registration in its previous state.
	f.game.widgets["panel.a/Stuck"] = {true, false};
	f.game.stuck                    = true;
	CHECK_EQ(U(s->unregisterPanel(&a.context, stuck)), 6u);
	CHECK(f.provider.PanelState(stuck) == RegistrationState::Active);
	f.game.stuck = false;
	f.game.root  = false;
	CHECK_EQ(U(s->unregisterPanel(&a.context, stuck)), 3u);
	CHECK(f.provider.PanelState(stuck) == RegistrationState::Active);
	f.game.root = true;
	CHECK_EQ(U(s->unregisterPanel(&a.context, stuck)), 0u);
}

FRONTEND_TEST(panel_info) {
	Fixture   f;
	FakeOwner a(*f.host.core, "panel.a", false);
	FakeOwner b(*f.host.core, "panel.b", false);
	const auto* s = f.Service(&a.context);
	PanelInfo   info {PanelInfoSize};

	CHECK_EQ(U(s->getPanelInfo(nullptr, 1, &info)), 1u);
	CHECK_EQ(U(s->getPanelInfo(&a.context, 0, &info)), 1u);
	CHECK_EQ(U(s->getPanelInfo(&a.context, 1, nullptr)), 1u);
	info.structSize = PanelInfoRequiredSize - 1;
	CHECK_EQ(U(s->getPanelInfo(&a.context, 1, &info)), 1u);
	info.structSize = PanelInfoSize;
	CHECK_EQ(U(s->getPanelInfo(&a.context, 999, &info)), 5u);

	const auto handle = f.Staged(a, "Info");
	CHECK_EQ(U(s->getPanelInfo(&b.context, handle, &info)), 8u);
	CHECK_EQ(OnThread([&] { PanelInfo i {PanelInfoSize}; return U(s->getPanelInfo(&a.context, handle, &i)); }), 6u);
	std::memset(&info, 0xcc, sizeof(info));
	info.structSize = PanelInfoSize;
	CHECK_EQ(U(s->getPanelInfo(&a.context, handle, &info)), 0u);
	CHECK_EQ(info.structSize, 0x28u);
	CHECK(info.handle == handle);
	CHECK_EQ(info.ownerGeneration, a.key.generation);
	CHECK(info.registrationState == RegistrationState::Staged);
	CHECK(info.presentationState == PresentationState::Closed);
	CHECK_EQ(info.reserved, 0u);

	// A short struct receives only its own size.
	std::memset(&info, 0xcc, sizeof(info));
	info.structSize = PanelInfoRequiredSize;
	CHECK_EQ(U(s->getPanelInfo(&a.context, handle, &info)), 0u);
	CHECK_EQ(info.structSize, PanelInfoRequiredSize);
	CHECK_EQ(info.reserved, 0xccccccccu);

	CHECK(f.Publish(a));
	info.structSize = PanelInfoSize;
	CHECK_EQ(OnThread([&] { PanelInfo i {PanelInfoSize}; return U(s->getPanelInfo(&a.context, handle, &i)); }), 6u);
	CHECK_EQ(U(s->getPanelInfo(&a.context, handle, &info)), 0u);
	CHECK(info.registrationState == RegistrationState::Active);
	CHECK(info.presentationState == PresentationState::Closed);
	f.game.widgets["panel.a/Info"] = {true, true};
	CHECK_EQ(U(s->getPanelInfo(&a.context, handle, &info)), 0u);
	CHECK(info.presentationState == PresentationState::Open);
	f.game.widgets["panel.a/Info"] = {false, true};
	CHECK_EQ(U(s->getPanelInfo(&a.context, handle, &info)), 0u);
	CHECK(info.presentationState == PresentationState::Unknown);
	f.game.widgets["panel.a/Info"] = {false, false};
	CHECK_EQ(U(s->getPanelInfo(&a.context, handle, &info)), 0u);
	CHECK(info.presentationState == PresentationState::Closed);
	f.game.root = false;
	CHECK_EQ(U(s->getPanelInfo(&a.context, handle, &info)), 3u);
}

FRONTEND_TEST(open_close_toggle) {
	Fixture   f;
	FakeOwner a(*f.host.core, "panel.a", false);
	FakeOwner b(*f.host.core, "panel.b", false);
	const auto* s      = f.Service(&a.context);
	const auto  handle = f.Staged(a, "Main");
	const std::string name = "panel.a/Main";

	for (auto fn : {s->openPanel, s->closePanel, s->togglePanel}) {
		CHECK_EQ(U(fn(nullptr, handle)), 1u);
		CHECK_EQ(U(fn(&a.context, 0)), 1u);
		CHECK_EQ(U(fn(&a.context, 999)), 5u);
		CHECK_EQ(U(fn(&b.context, handle)), 8u);
		CHECK_EQ(U(fn(&a.context, handle)), 6u); // still staged
	}
	CHECK(f.Publish(a));
	CHECK_EQ(OnThread([&] { return U(s->openPanel(&a.context, handle)); }), 6u);

	// Not loadable: open fails with NotFound and the diagnostic line.
	f.game.consumed = true;
	CHECK_EQ(U(s->openPanel(&a.context, handle)), 5u);
	CHECK(f.host.log.Contains("Plugin panel open failed: logical=\"panel.a/Main\", cached-before=no, "
	                          "fallback-resource=not-found, panel-message-consumed=yes. Enable "
	                          "d2rloader.developer.logs.json_resources and widget_panels for the resource trace."));
	f.game.resource = 1;
	CHECK_EQ(U(s->togglePanel(&a.context, handle)), 5u);
	CHECK(f.host.log.Contains("fallback-resource=found, panel-message-consumed=yes. The resource exists; verify "
	                          "valid JSON, a root type derived from Panel, and a root name equal to the logical "
	                          "name. Enable"));
	f.game.resource = 7;
	CHECK_EQ(U(s->openPanel(&a.context, handle)), 5u);
	CHECK(f.host.log.Contains("fallback-resource=unknown"));

	f.game.loadable.insert(name);
	CHECK_EQ(U(s->openPanel(&a.context, handle)), 0u);
	CHECK(f.game.IsOpen(name));
	CHECK_EQ(f.game.messages.back(), "OpenPanel|" + name);
	CHECK_EQ(U(s->openPanel(&a.context, handle)), 0u);
	CHECK_EQ(U(s->togglePanel(&a.context, handle)), 0u);
	CHECK(!f.game.IsOpen(name));
	CHECK_EQ(f.game.messages.back(), "TogglePanel|" + name);
	CHECK_EQ(U(s->togglePanel(&a.context, handle)), 0u);
	CHECK(f.game.IsOpen(name));
	CHECK_EQ(U(s->closePanel(&a.context, handle)), 0u);
	CHECK(!f.game.IsOpen(name));
	CHECK_EQ(f.game.messages.back(), "ClosePanel|" + name);

	// The panel manager ignoring the message leaves a mixed or wrong state.
	f.game.stuck         = true;
	f.game.widgets[name] = {true, false};
	CHECK_EQ(U(s->openPanel(&a.context, handle)), 6u);
	CHECK_EQ(U(s->closePanel(&a.context, handle)), 6u);
	f.game.widgets[name] = {false, false};
	CHECK_EQ(U(s->openPanel(&a.context, handle)), 6u);
	CHECK_EQ(U(s->togglePanel(&a.context, handle)), 6u);
	f.game.widgets[name] = {true, true};
	CHECK_EQ(U(s->closePanel(&a.context, handle)), 6u);
	CHECK_EQ(U(s->togglePanel(&a.context, handle)), 6u);
	f.game.stuck = false;

	f.game.root = false;
	CHECK_EQ(U(s->openPanel(&a.context, handle)), 3u);
	CHECK_EQ(U(s->closePanel(&a.context, handle)), 3u);
	f.game.root = true;

	// Quiesced owner: open cannot acquire the owner; close still can.
	f.game.widgets[name] = {true, true};
	CHECK(f.host.core->Owners().QuiescePublished(a.key));
	CHECK(f.provider.PanelState(handle) == RegistrationState::Closing);
	CHECK(!f.game.IsOpen(name));
	CHECK_EQ(U(s->openPanel(&a.context, handle)), 7u);
	CHECK_EQ(U(s->togglePanel(&a.context, handle)), 7u);
	CHECK_EQ(U(s->closePanel(&a.context, handle)), 0u);
}

FRONTEND_TEST(bind_player_page_grid) {
	Fixture   f;
	FakeOwner a(*f.host.core, "panel.a", false);
	FakeOwner b(*f.host.core, "panel.b", false);
	const auto* s      = f.Service(&a.context);
	const auto  handle = f.Staged(a, "Grid");
	const auto  other  = f.Staged(b, "Other");

	PlayerPageGridBinding binding {PlayerPageGridBindingSize, 0, handle, 5, "Grid"};
	CHECK_EQ(U(s->bindPlayerPageGrid(&a.context, nullptr)), 1u);
	binding.structSize = PlayerPageGridBindingRequiredSize - 1;
	CHECK_EQ(U(s->bindPlayerPageGrid(&a.context, &binding)), 1u);
	binding = {PlayerPageGridBindingSize, 0, 0, 5, "Grid"};
	CHECK_EQ(U(s->bindPlayerPageGrid(&a.context, &binding)), 1u);
	binding = {PlayerPageGridBindingSize, 0, handle, 0, "Grid"};
	CHECK_EQ(U(s->bindPlayerPageGrid(&a.context, &binding)), 1u);
	binding = {PlayerPageGridBindingSize, 0, handle, 5, nullptr};
	CHECK_EQ(U(s->bindPlayerPageGrid(&a.context, &binding)), 1u);
	binding = {PlayerPageGridBindingSize, 1, handle, 5, "Grid"};
	CHECK_EQ(U(s->bindPlayerPageGrid(&a.context, &binding)), 2u);
	binding = {PlayerPageGridBindingSize, 0, handle, 5, ""};
	CHECK_EQ(U(s->bindPlayerPageGrid(&a.context, &binding)), 1u);
	binding.childName = "tab\there";
	CHECK_EQ(U(s->bindPlayerPageGrid(&a.context, &binding)), 1u);
	const std::string longName(65, 'x');
	binding.childName = longName.c_str();
	CHECK_EQ(U(s->bindPlayerPageGrid(&a.context, &binding)), 1u);
	binding.childName = Unreadable();
	CHECK_EQ(U(s->bindPlayerPageGrid(&a.context, &binding)), 10u);
	binding.childName = "Grid Child";
	CHECK_EQ(U(s->bindPlayerPageGrid(nullptr, &binding)), 7u);
	f.pages.owner = Result::OwnerMismatch;
	CHECK_EQ(U(s->bindPlayerPageGrid(&a.context, &binding)), 8u);
	f.pages.owner = Result::Success;
	binding.panel = 999;
	CHECK_EQ(U(s->bindPlayerPageGrid(&a.context, &binding)), 5u);
	binding.panel = other;
	CHECK_EQ(U(s->bindPlayerPageGrid(&a.context, &binding)), 8u);
	binding.panel = handle;
	CHECK_EQ(OnThread([&] { return U(s->bindPlayerPageGrid(&a.context, &binding)); }), 6u);
	CHECK_EQ(U(s->bindPlayerPageGrid(&a.context, &binding)), 0u);
	CHECK_EQ(U(s->bindPlayerPageGrid(&a.context, &binding)), 4u);

	CHECK(f.Publish(a));
	CHECK_EQ(U(s->bindPlayerPageGrid(&a.context, &binding)), 6u);

	// Opening applies the bound page.
	const std::string name = "panel.a/Grid";
	f.game.loadable.insert(name);
	CHECK_EQ(U(s->openPanel(&a.context, handle)), 0u);
	CHECK_EQ(f.game.applied.back(), name + ":Grid Child:10");
	CHECK(f.game.IsOpen(name));

	// Resolve codes map through; a failed apply closes the panel again.
	const std::pair<uint32_t, uint32_t> codes[] = {{7, 7}, {1, 1}, {10, 10}, {4, 4}, {11, 4}, {3, 3}, {99, 3}};
	for (const auto& [code, expected] : codes) {
		f.pages.resolve = code;
		CHECK_EQ(U(s->openPanel(&a.context, handle)), expected);
		CHECK(!f.game.IsOpen(name));
	}
	f.pages.resolve    = 0;
	f.game.applyResult = 2;
	CHECK_EQ(U(s->togglePanel(&a.context, handle)), 2u);
	CHECK(!f.game.IsOpen(name));
	f.game.applyResult = 0;
	CHECK_EQ(U(s->togglePanel(&a.context, handle)), 0u);
	CHECK(f.game.IsOpen(name));
}

FRONTEND_TEST(bind_without_page_source) {
	Host          host;
	FakeGame      game;
	PanelProvider provider {game, nullptr};
	CHECK(provider.AttachTo(*host.core));
	FakeOwner owner(*host.core, "panel.a", false);
	const PanelRegistration     registration {PanelRegistrationSize, PanelFlags::None, "P"};
	RegistrationHandle          handle = 0;
	CHECK_EQ(U(provider.RegisterPanel(&owner.context, &registration, &handle)), 0u);
	const PlayerPageGridBinding binding {PlayerPageGridBindingSize, 0, handle, 1, "Child"};
	CHECK_EQ(U(provider.BindPlayerPageGrid(&owner.context, &binding)), 3u);
}

FRONTEND_TEST(classify_grid_widget) {
	Fixture    f;
	FakeOwner  a(*f.host.core, "panel.a", false);
	const auto handle = f.Staged(a, "Grid");
	const auto plain  = f.Staged(a, "Plain");
	const PlayerPageGridBinding binding {PlayerPageGridBindingSize, 0, handle, 5, "Inv"};
	CHECK_EQ(U(f.provider.BindPlayerPageGrid(&a.context, &binding)), 0u);

	uint8_t bound[1] {}, stock[1] {}, page[1] {};
	const std::string name = "panel.a/Grid";
	f.game.grids[name + ":Inv"] = bound;
	f.game.modes[page]          = 6;
	f.game.modes[stock]         = 3;

	GridWidgetClaim claim;
	CHECK(f.provider.ClassifyGridWidget(nullptr, &claim) == GridWidgetClass::Orphan);
	// Staged: no active binding yet.
	CHECK(f.provider.ClassifyGridWidget(bound, &claim) == GridWidgetClass::Native);
	CHECK(f.provider.ClassifyGridWidget(page, &claim) == GridWidgetClass::Orphan);
	CHECK(f.provider.ClassifyGridWidget(stock, &claim) == GridWidgetClass::Native);

	CHECK(f.Publish(a));
	CHECK_EQ(f.game.gridLookups, 0);
	// Active but closed: the grid lookup finds nothing.
	CHECK(f.provider.ClassifyGridWidget(bound, &claim) == GridWidgetClass::Native);
	CHECK_EQ(f.game.gridLookups, 2);

	f.game.loadable.insert(name);
	CHECK_EQ(U(f.provider.Present(&a.context, handle, PanelOp::Open)), 0u);
	claim = {};
	CHECK(f.provider.ClassifyGridWidget(bound, &claim) == GridWidgetClass::Bound);
	CHECK(claim.owner == a.key && claim.page == 5 && claim.grid == bound);
	CHECK(f.provider.ClassifyGridWidget(bound, nullptr) == GridWidgetClass::Bound);
	claim = {};
	uint8_t other[1] {};
	CHECK(f.provider.ClassifyGridWidget(other, &claim) == GridWidgetClass::NativeWhileBound);
	CHECK(claim.page == 5 && claim.grid == bound);
	CHECK(f.provider.ClassifyGridWidget(page, &claim) == GridWidgetClass::Orphan);
	CHECK(f.provider.ClassifyGridWidget(stock, &claim) == GridWidgetClass::Native);
	(void)plain;

	f.provider.QuiesceOwner(a.key);
	CHECK(f.provider.ClassifyGridWidget(bound, &claim) == GridWidgetClass::Native);
}

FRONTEND_TEST(svc_panel_bridge_methods) {
	Fixture    f;
	FakeOwner  a(*f.host.core, "panel.a", false);
	const auto handle = f.Staged(a, "Grid");
	const PlayerPageGridBinding binding {PlayerPageGridBindingSize, 0, handle, 7, "Inv"};
	CHECK_EQ(U(f.provider.BindPlayerPageGrid(&a.context, &binding)), 0u);
	CHECK(f.Publish(a));

	uint8_t bound[1] {}, stock[1] {}, otherMode[1] {}, playerObj[1] {};
	const std::string   name = "panel.a/Grid";
	const PanelPageGrid validPage {playerObj, 10, 4};
	f.game.grids[name + ":Inv"] = bound;
	f.game.modes[otherMode]     = 3;
	f.game.loadable.insert(name);

	// ClassifyGridWidget claim.set and ownerToken (owner.generation) before and after open.
	GridWidgetClaim claim;
	claim.set = true;
	CHECK_EQ(static_cast<uint32_t>(f.provider.ClassifyGridWidget(stock, &claim)), 0u);
	CHECK(!claim.set);
	CHECK_EQ(claim.owner.generation, 0u);
	CHECK_EQ(claim.page, 0u);
	CHECK(claim.grid == nullptr);

	CHECK_EQ(static_cast<uint32_t>(f.provider.ClassifyGridWidget(nullptr, &claim)), 3u);
	CHECK(!claim.set);

	CHECK(!f.provider.GridAcceptsPage(stock, validPage));
	CHECK(!f.provider.PlayerPageOpenWithStockInventory());

	CHECK_EQ(U(f.provider.Present(&a.context, handle, PanelOp::Open)), 0u);

	CHECK_EQ(static_cast<uint32_t>(f.provider.ClassifyGridWidget(bound, &claim)), 1u);
	CHECK(claim.set);
	CHECK(claim.owner == a.key);
	CHECK(claim.owner.generation != 0u);
	CHECK_EQ(claim.owner.generation, a.key.generation);
	CHECK_EQ(claim.page, 7u);
	CHECK(claim.grid == bound);

	CHECK_EQ(static_cast<uint32_t>(f.provider.ClassifyGridWidget(stock, &claim)), 2u);
	CHECK(claim.set);
	CHECK_EQ(claim.owner.generation, a.key.generation);
	CHECK_EQ(claim.page, 7u);
	CHECK(claim.grid == bound);

	// ApplyGrid invalid args, success, and game failure.
	CHECK_EQ(f.provider.ApplyGrid(nullptr, validPage), 1u);
	CHECK_EQ(f.provider.ApplyGrid(bound, PanelPageGrid {nullptr, 10, 4}), 1u);
	CHECK_EQ(f.provider.ApplyGrid(bound, PanelPageGrid {playerObj, 0, 4}), 1u);
	CHECK_EQ(f.provider.ApplyGrid(bound, PanelPageGrid {playerObj, 10, 0}), 1u);
	CHECK(f.game.appliedWidgets.empty());

	CHECK_EQ(f.provider.ApplyGrid(bound, validPage), 0u);
	CHECK_EQ(f.game.appliedWidgets.size(), 1u);
	CHECK(f.game.appliedWidgets.back() == bound);

	f.game.applyGridResult = 3u;
	CHECK_EQ(f.provider.ApplyGrid(bound, validPage), 3u);
	f.game.applyGridResult = 0u;

	// GridAcceptsPage requires valid args, stock mode 0, game acceptance, and an open bound panel.
	CHECK(f.provider.GridAcceptsPage(stock, validPage));
	CHECK(!f.provider.GridAcceptsPage(nullptr, validPage));
	CHECK(!f.provider.GridAcceptsPage(stock, PanelPageGrid {nullptr, 10, 4}));
	CHECK(!f.provider.GridAcceptsPage(stock, PanelPageGrid {playerObj, 0, 4}));
	CHECK(!f.provider.GridAcceptsPage(stock, PanelPageGrid {playerObj, 10, 0}));
	CHECK(!f.provider.GridAcceptsPage(bound, validPage));
	CHECK(!f.provider.GridAcceptsPage(otherMode, validPage));
	f.game.acceptPage = false;
	CHECK(!f.provider.GridAcceptsPage(stock, validPage));
	f.game.acceptPage = true;

	// PlayerPageOpenWithStockInventory requires root UI, visible+active InventoryPanel, and an open bound panel.
	CHECK(!f.provider.PlayerPageOpenWithStockInventory());
	f.game.widgets["InventoryPanel"] = {true, false};
	CHECK(!f.provider.PlayerPageOpenWithStockInventory());
	f.game.widgets["InventoryPanel"] = {false, true};
	CHECK(!f.provider.PlayerPageOpenWithStockInventory());
	f.game.widgets["InventoryPanel"] = {true, true};
	CHECK(f.provider.PlayerPageOpenWithStockInventory());
	f.game.root = false;
	CHECK(!f.provider.PlayerPageOpenWithStockInventory());
	f.game.root = true;
	CHECK(f.provider.PlayerPageOpenWithStockInventory());

	f.provider.QuiesceOwner(a.key);
	CHECK(!f.provider.GridAcceptsPage(stock, validPage));
	CHECK(!f.provider.PlayerPageOpenWithStockInventory());
}

FRONTEND_TEST(child_layouts) {
	{
		Fixture   f;
	FakeOwner a(*f.host.core, "panel.a", false);
	FakeOwner b(*f.host.core, "panel.b", false);
	const auto* s = f.Service(&a.context);
	ChildLayoutHandle h = 9;
	ChildLayoutRegistration r {ChildLayoutRegistrationSize, static_cast<ChildLayoutFlags>(0),
	                           StockPanel::PlayerInventory, 0, "Child"};

	CHECK_EQ(U(s->registerChildLayout(&a.context, &r, nullptr)), 1u);
	CHECK_EQ(U(s->registerChildLayout(&a.context, nullptr, &h)), 1u);
	CHECK_EQ(h, 0u);
	r.structSize = ChildLayoutRegistrationRequiredSize - 1;
	CHECK_EQ(U(s->registerChildLayout(&a.context, &r, &h)), 1u);
	r.structSize = ChildLayoutRegistrationSize;
	r.localId    = nullptr;
	CHECK_EQ(U(s->registerChildLayout(&a.context, &r, &h)), 1u);
	r.localId = "Child";
	r.flags   = static_cast<ChildLayoutFlags>(3);
	CHECK_EQ(U(s->registerChildLayout(&a.context, &r, &h)), 2u);
	r.flags    = static_cast<ChildLayoutFlags>(2);
	r.reserved = 1;
	CHECK_EQ(U(s->registerChildLayout(&a.context, &r, &h)), 2u);
	r.reserved   = 0;
	r.stockPanel = StockPanel::Unknown;
	CHECK_EQ(U(s->registerChildLayout(&a.context, &r, &h)), 2u);
	r.stockPanel = StockPanel::PlayerInventory;
	r.localId    = "no good";
	CHECK_EQ(U(s->registerChildLayout(&a.context, &r, &h)), 1u);
	r.localId = Unreadable();
	CHECK_EQ(U(s->registerChildLayout(&a.context, &r, &h)), 10u);
	r.localId = "Child";
	CHECK_EQ(U(s->registerChildLayout(nullptr, &r, &h)), 7u);
	CHECK_EQ(U(s->registerChildLayout(&a.context, &r, &h)), 0u);
	const ChildLayoutHandle first = h;
	CHECK(first != 0);
	CHECK_EQ(U(s->registerChildLayout(&a.context, &r, &h)), 4u);
	f.Staged(a, "PanelId");
	r.localId = "PanelId";
	CHECK_EQ(U(s->registerChildLayout(&a.context, &r, &h)), 4u);
	CHECK_EQ(OnThread([&] {
		ChildLayoutRegistration t = r;
		t.localId                 = "Thread";
		ChildLayoutHandle th      = 0;
		return U(s->registerChildLayout(&a.context, &t, &th));
	}), 6u);
	for (int i = 1; i < 64; ++i) {
		const std::string id = "c" + std::to_string(i);
		r.localId            = id.c_str();
		CHECK_EQ(U(s->registerChildLayout(&a.context, &r, &h)), 0u);
	}
	r.localId = "c64";
	CHECK_EQ(U(s->registerChildLayout(&a.context, &r, &h)), 3u);
	CHECK_EQ(f.provider.ChildLayoutCount(), 64u);

	CHECK_EQ(U(s->unregisterChildLayout(nullptr, first)), 1u);
	CHECK_EQ(U(s->unregisterChildLayout(&a.context, 0)), 1u);
	CHECK_EQ(U(s->unregisterChildLayout(&a.context, 9999)), 5u);
	CHECK_EQ(U(s->unregisterChildLayout(&b.context, first)), 8u);
	CHECK_EQ(OnThread([&] { return U(s->unregisterChildLayout(&a.context, first)); }), 6u);
	CHECK_EQ(U(s->unregisterChildLayout(&a.context, first)), 0u);
	CHECK_EQ(U(s->unregisterChildLayout(&a.context, first)), 5u);

	// Active layouts unregister on the UI thread only, with no native call.
	CHECK(f.Publish(a));
	r.localId = "c1";
	ChildLayoutHandle active = 0;
	CHECK_EQ(U(s->registerChildLayout(&a.context, &r, &active)), 6u); // owner published
	const size_t sent = f.game.messages.size();
	CHECK_EQ(OnThread([&] { return U(s->unregisterChildLayout(&a.context, first + 1)); }), 6u);
	CHECK_EQ(U(s->unregisterChildLayout(&a.context, first + 1)), 0u);
	CHECK_EQ(f.game.messages.size(), sent);
	}

	// VisitActiveChildLayouts composition, flag filtering, lifecycle, and stockPanel matching.
	{
		Fixture     vf;
		FakeOwner   p1(*vf.host.core, "plugin.alpha", false);
		FakeOwner   p2(*vf.host.core, "plugin.beta", false);
		FakeOwner   p3(*vf.host.core, "plugin.staged", false);
		const auto* vs = vf.Service(&p1.context);

		auto regChild = [&](FakeOwner& owner, ChildLayoutFlags flags, const char* id) {
			ChildLayoutRegistration reg {ChildLayoutRegistrationSize, flags, StockPanel::PlayerInventory, 0, id};
			ChildLayoutHandle       handle = 0;
			CHECK_EQ(U(vs->registerChildLayout(&owner.context, &reg, &handle)), 0u);
			CHECK(handle != 0);
			return handle;
		};

		(void)regChild(p1, ChildLayoutFlags::None, "BothA");
		(void)regChild(p2, ChildLayoutFlags::KeyboardMouseOnly, "KbmB");
		(void)regChild(p1, ChildLayoutFlags::ControllerOnly, "CtrlA");
		(void)regChild(p2, ChildLayoutFlags::None, "BothB");
		const auto aUnreg = regChild(p1, ChildLayoutFlags::None, "Removed");
		(void)regChild(p3, ChildLayoutFlags::None, "Unpublished");

		auto collect = [&](uint32_t stockPanel, bool controller) {
			std::vector<std::string> visited;
			const bool ok = vf.provider.VisitActiveChildLayouts(
			    stockPanel, controller,
			    [](const char* fullName, void* userData) {
				    static_cast<std::vector<std::string>*>(userData)->emplace_back(fullName);
			    },
			    &visited);
			CHECK(ok);
			return visited;
		};

		const uint32_t invPanel = static_cast<uint32_t>(StockPanel::PlayerInventory);
		CHECK(!vf.provider.VisitActiveChildLayouts(invPanel, false, nullptr, nullptr));
		CHECK(collect(invPanel, false).empty());
		CHECK(collect(invPanel, true).empty());

		CHECK(vf.Publish(p1));
		CHECK(vf.Publish(p2));

		const auto kbmAll = collect(invPanel, false);
		CHECK(kbmAll == (std::vector<std::string> {"plugin.alpha/BothA", "plugin.beta/KbmB", "plugin.beta/BothB",
		                                           "plugin.alpha/Removed"}));
		const auto ctrlAll = collect(invPanel, true);
		CHECK(ctrlAll == (std::vector<std::string> {"plugin.alpha/BothA", "plugin.alpha/CtrlA", "plugin.beta/BothB",
		                                            "plugin.alpha/Removed"}));

		CHECK(collect(static_cast<uint32_t>(StockPanel::Unknown), false).empty());
		CHECK(collect(999u, false).empty());
		CHECK(collect(999u, true).empty());

		CHECK_EQ(U(vs->unregisterChildLayout(&p1.context, aUnreg)), 0u);
		const auto kbmAfterUnreg = collect(invPanel, false);
		CHECK(kbmAfterUnreg == (std::vector<std::string> {"plugin.alpha/BothA", "plugin.beta/KbmB", "plugin.beta/BothB"}));

		CHECK(vf.host.core->Owners().QuiescePublished(p1.key));
		const auto kbmAfterQuiesce = collect(invPanel, false);
		CHECK(kbmAfterQuiesce == (std::vector<std::string> {"plugin.beta/KbmB", "plugin.beta/BothB"}));
		const auto ctrlAfterQuiesce = collect(invPanel, true);
		CHECK(ctrlAfterQuiesce == (std::vector<std::string> {"plugin.beta/BothB"}));
	}
}

FRONTEND_TEST(controller_route) {
	{
		Fixture   f;
	FakeOwner a(*f.host.core, "panel.a", false);
	FakeOwner b(*f.host.core, "panel.b", false);
	const auto* s     = f.Service(&a.context);
	const auto  panel = f.Staged(a, "Routed");
	const auto  other = f.Staged(b, "Other");
	ControllerRouteHandle h = 5;

	ControllerRouteRegistration r = Route(panel, "@label");
	CHECK_EQ(U(s->registerControllerRoute(&a.context, &r, nullptr)), 1u);
	CHECK_EQ(U(s->registerControllerRoute(&a.context, nullptr, &h)), 1u);
	CHECK_EQ(h, 0u);
	r.structSize = ControllerRouteRegistrationRequiredSize - 1;
	CHECK_EQ(U(s->registerControllerRoute(&a.context, &r, &h)), 1u);
	CHECK_EQ(U(s->registerControllerRoute(&a.context, &(r = Route(0, "@label")), &h)), 1u);
	CHECK_EQ(U(s->registerControllerRoute(&a.context, &(r = Route(panel, nullptr)), &h)), 1u);
	r       = Route(panel, "@label");
	r.flags = static_cast<ControllerRouteFlags>(0);
	CHECK_EQ(U(s->registerControllerRoute(&a.context, &r, &h)), 2u);
	r           = Route(panel, "@label");
	r.placement = ControllerRoutePlacement::Unknown;
	CHECK_EQ(U(s->registerControllerRoute(&a.context, &r, &h)), 2u);
	r          = Route(panel, "@label");
	r.reserved = 1;
	CHECK_EQ(U(s->registerControllerRoute(&a.context, &r, &h)), 2u);
	for (const char* bad : {"label", "@", "@has space", "@a:", "@:b", "@a:b:c", "@n%zz:k", "@n%4:k"}) {
		CHECK_EQ(U(s->registerControllerRoute(&a.context, &(r = Route(panel, bad)), &h)), 1u);
	}
	const std::string longLabel = "@" + std::string(255, 'k');
	CHECK_EQ(U(s->registerControllerRoute(&a.context, &(r = Route(panel, longLabel.c_str())), &h)), 1u);
	CHECK_EQ(U(s->registerControllerRoute(&a.context, &(r = Route(panel, Unreadable())), &h)), 10u);
	r = Route(panel, "@label");
	CHECK_EQ(U(s->registerControllerRoute(nullptr, &r, &h)), 7u);
	CHECK_EQ(U(s->registerControllerRoute(&a.context, &(r = Route(999, "@label")), &h)), 5u);
	CHECK_EQ(U(s->registerControllerRoute(&a.context, &(r = Route(other, "@label")), &h)), 8u);
	r = Route(panel, "@label");
	CHECK_EQ(OnThread([&] { ControllerRouteHandle t = 0; return U(s->registerControllerRoute(&a.context, &r, &t)); }),
	         6u);

	// Explicit namespaces are kept; bare keys take the plugin id.
	CHECK_EQ(U(s->registerControllerRoute(&a.context, &(r = Route(panel, "@my.ns%41:key")), &h)), 0u);
	CHECK_EQ(f.provider.ControllerRouteLabel(), std::string("my.ns%41:key"));
	CHECK(f.provider.ControllerRouteDirty());
	const ControllerRouteHandle routed = h;
	CHECK_EQ(U(s->registerControllerRoute(&a.context, &(r = Route(panel, "@label")), &h)), 3u);
	CHECK_EQ(h, 0u);
	h = routed;
	// The routed panel cannot be unregistered.
	CHECK_EQ(U(s->unregisterPanel(&a.context, panel)), 4u);

	CHECK_EQ(U(s->unregisterControllerRoute(nullptr, h)), 1u);
	CHECK_EQ(U(s->unregisterControllerRoute(&a.context, 0)), 1u);
	CHECK_EQ(U(s->unregisterControllerRoute(&a.context, h + 100)), 5u);
	CHECK_EQ(U(s->unregisterControllerRoute(&b.context, h)), 8u);
	CHECK_EQ(OnThread([&] { return U(s->unregisterControllerRoute(&a.context, h)); }), 6u);
	CHECK_EQ(U(s->unregisterControllerRoute(&a.context, h)), 0u);
	CHECK(!f.provider.HasControllerRoute());

	CHECK_EQ(U(s->registerControllerRoute(&a.context, &(r = Route(panel, "@label")), &h)), 0u);
	CHECK_EQ(f.provider.ControllerRouteLabel(), std::string("panel.a:label"));

	// Active route: unregistering closes the panel and refreshes the overlay.
	CHECK(f.Publish(a));
	f.game.widgets["panel.a/Routed"] = {true, true};
	CHECK_EQ(OnThread([&] { return U(s->unregisterControllerRoute(&a.context, h)); }), 6u);
	f.game.stuck = true;
	CHECK_EQ(U(s->unregisterControllerRoute(&a.context, h)), 6u);
	CHECK(f.provider.HasControllerRoute());
	f.game.stuck = false;
	CHECK_EQ(U(s->unregisterControllerRoute(&a.context, h)), 0u);
	CHECK(!f.game.IsOpen("panel.a/Routed"));
	CHECK_EQ(f.game.refreshes, 1);
	CHECK(!f.provider.HasControllerRoute());
	CHECK_EQ(U(s->unregisterPanel(&a.context, panel)), 0u);
	}

	{
		Fixture     vf;
		FakeOwner   owner(*vf.host.core, "panel.a", false);
		const auto* vs = vf.Service(&owner.context);

		auto collect = [&](bool clearDirty) {
			std::vector<PanelProvider::ControllerRouteSnapshot> seen;
			struct Context {
				PanelProvider*                                       provider;
				std::vector<PanelProvider::ControllerRouteSnapshot>* seen;
			} ctx {&vf.provider, &seen};
			const bool hasRoute = vf.provider.VisitControllerRoutes(
			    clearDirty,
			    [](const PanelProvider::ControllerRouteSnapshot& route, void* userData) {
				    auto* c = static_cast<Context*>(userData);
				    (void)c->provider->ControllerRouteDirty();
				    c->seen->push_back(route);
			    },
			    &ctx);
			return std::pair {hasRoute, std::move(seen)};
		};

		auto [emptyHas, emptySeen] = collect(false);
		CHECK(!emptyHas);
		CHECK(emptySeen.empty());
		CHECK(!vf.provider.VisitControllerRoutes(true, nullptr, nullptr));
		CHECK(!vf.provider.SetControllerRouteActive(true));
		CHECK(!vf.provider.SetControllerRouteActive(false));

		const auto            p = vf.Staged(owner, "Stash");
		ControllerRouteHandle rh = 0;
		auto                  reg = Route(p, "@stash_tab");
		CHECK_EQ(U(vs->registerControllerRoute(&owner.context, &reg, &rh)), 0u);

		auto [stagedHas, stagedSeen] = collect(false);
		CHECK(stagedHas);
		CHECK_EQ(stagedSeen.size(), 1u);
		CHECK_EQ(stagedSeen[0].placement, 1u);
		CHECK_EQ(stagedSeen[0].flags, 1u);
		CHECK_EQ(stagedSeen[0].panelName, std::string("panel.a/Stash"));
		CHECK_EQ(stagedSeen[0].labelKey, std::string("panel.a:stash_tab"));
		CHECK(stagedSeen[0].dirty);
		CHECK(!stagedSeen[0].applied);
		CHECK(!stagedSeen[0].active);
		CHECK(vf.provider.ControllerRouteDirty());

		CHECK(!vf.provider.SetControllerRouteActive(true));
		CHECK(!vf.game.IsOpen("panel.a/Stash"));
		CHECK_EQ(vf.game.refreshes, 0);

		CHECK(vf.provider.VisitControllerRoutes(true, nullptr, nullptr));
		CHECK(!vf.provider.ControllerRouteDirty());
		auto [cleanStagedHas, cleanStagedSeen] = collect(false);
		CHECK(cleanStagedHas);
		CHECK_EQ(cleanStagedSeen.size(), 1u);
		CHECK(!cleanStagedSeen[0].dirty);
		CHECK(!cleanStagedSeen[0].active);

		CHECK(vf.Publish(owner));
		CHECK(vf.provider.ControllerRouteDirty());
		auto [activePeekHas, activePeekSeen] = collect(false);
		CHECK(activePeekHas);
		CHECK_EQ(activePeekSeen.size(), 1u);
		CHECK(activePeekSeen[0].active);
		CHECK(activePeekSeen[0].dirty);
		CHECK(!activePeekSeen[0].applied);
		CHECK_EQ(activePeekSeen[0].placement, 1u);
		CHECK_EQ(activePeekSeen[0].flags, 1u);
		CHECK_EQ(activePeekSeen[0].panelName, std::string("panel.a/Stash"));
		CHECK_EQ(activePeekSeen[0].labelKey, std::string("panel.a:stash_tab"));
		CHECK(vf.provider.ControllerRouteDirty());

		auto [activeClearHas, activeClearSeen] = collect(true);
		CHECK(activeClearHas);
		CHECK_EQ(activeClearSeen.size(), 1u);
		CHECK(activeClearSeen[0].dirty);
		CHECK(activeClearSeen[0].active);
		CHECK(!vf.provider.ControllerRouteDirty());

		auto [afterClearHas, afterClearSeen] = collect(false);
		CHECK(afterClearHas);
		CHECK_EQ(afterClearSeen.size(), 1u);
		CHECK(!afterClearSeen[0].dirty);
	}

	{
		Fixture     af;
		FakeOwner   owner(*af.host.core, "panel.a", false);
		const auto* as = af.Service(&owner.context);
		const auto  p  = af.Staged(owner, "Stash");
		const PlayerPageGridBinding binding {PlayerPageGridBindingSize, 0, p, 7, "StashGrid"};
		CHECK_EQ(U(as->bindPlayerPageGrid(&owner.context, &binding)), 0u);
		ControllerRouteHandle rh  = 0;
		auto                  reg = Route(p, "@stash_tab");
		CHECK_EQ(U(as->registerControllerRoute(&owner.context, &reg, &rh)), 0u);
		CHECK(af.Publish(owner));

		auto snapshot = [&]() {
			PanelProvider::ControllerRouteSnapshot out;
			CHECK(af.provider.VisitControllerRoutes(
			    false,
			    [](const PanelProvider::ControllerRouteSnapshot& route, void* userData) {
				    *static_cast<PanelProvider::ControllerRouteSnapshot*>(userData) = route;
			    },
			    &out));
			return out;
		};

		af.game.root = false;
		CHECK(!af.provider.SetControllerRouteActive(true));
		CHECK(af.game.messages.empty());
		af.game.root = true;

		CHECK(!af.provider.SetControllerRouteActive(true));
		CHECK(!af.game.IsOpen("panel.a/Stash"));
		CHECK(!snapshot().applied);

		af.game.loadable.insert("panel.a/Stash");
		af.pages.resolve = 3;
		CHECK(!af.provider.SetControllerRouteActive(true));
		CHECK(!af.game.IsOpen("panel.a/Stash"));
		CHECK(!snapshot().applied);
		CHECK_EQ(af.game.refreshes, 0);

		af.pages.resolve    = 0;
		af.game.applyResult = 2;
		CHECK(!af.provider.SetControllerRouteActive(true));
		CHECK(!af.game.IsOpen("panel.a/Stash"));
		CHECK(!snapshot().applied);
		CHECK_EQ(af.game.refreshes, 0);

		af.game.applyResult = 0;
		CHECK(af.provider.SetControllerRouteActive(true));
		CHECK(af.game.IsOpen("panel.a/Stash"));
		CHECK_EQ(af.game.applied.back(), std::string("panel.a/Stash:StashGrid:10"));
		const auto appliedSnap = snapshot();
		CHECK(appliedSnap.active);
		CHECK(appliedSnap.applied);
		CHECK(!appliedSnap.dirty);
		CHECK(!af.provider.ControllerRouteDirty());
		CHECK_EQ(af.game.refreshes, 0);

		CHECK(af.provider.SetControllerRouteActive(false));
		CHECK(!af.game.IsOpen("panel.a/Stash"));
		CHECK(!snapshot().applied);
		CHECK_EQ(af.game.refreshes, 1);

		CHECK(af.provider.SetControllerRouteActive(false));
		CHECK_EQ(af.game.refreshes, 1);

		CHECK(af.provider.SetControllerRouteActive(true));
		CHECK(af.game.IsOpen("panel.a/Stash"));
		af.game.widgets.erase("panel.a/Stash");
		CHECK(af.provider.SetControllerRouteActive(false));
		CHECK(!snapshot().applied);
		CHECK_EQ(af.game.refreshes, 2);
	}

	{
		Fixture     uf;
		FakeOwner   owner(*uf.host.core, "panel.a", false);
		const auto* us  = uf.Service(&owner.context);
		const auto  p   = uf.Staged(owner, "Stash");
		auto        reg = Route(p, "@stash_tab");
		ControllerRouteHandle rh = 0;
		CHECK_EQ(U(us->registerControllerRoute(&owner.context, &reg, &rh)), 0u);
		CHECK(uf.Publish(owner));
		CHECK(uf.provider.VisitControllerRoutes(true, nullptr, nullptr));
		CHECK(!uf.provider.ControllerRouteDirty());

		CHECK_EQ(U(us->unregisterControllerRoute(&owner.context, rh)), 0u);
		CHECK(!uf.provider.HasControllerRoute());
		CHECK(uf.provider.ControllerRouteDirty());
		CHECK_EQ(uf.game.refreshes, 1);
		CHECK(!uf.provider.VisitControllerRoutes(true, nullptr, nullptr));
		CHECK(!uf.provider.ControllerRouteDirty());
	}

	{
		Fixture     qf;
		FakeOwner   owner(*qf.host.core, "panel.a", false);
		const auto* qs  = qf.Service(&owner.context);
		const auto  p   = qf.Staged(owner, "Stash");
		auto        reg = Route(p, "@stash_tab");
		ControllerRouteHandle rh = 0;
		CHECK_EQ(U(qs->registerControllerRoute(&owner.context, &reg, &rh)), 0u);
		CHECK(qf.Publish(owner));
		qf.game.loadable.insert("panel.a/Stash");
		CHECK(qf.provider.SetControllerRouteActive(true));
		CHECK(qf.game.IsOpen("panel.a/Stash"));
		CHECK(!qf.provider.ControllerRouteDirty());
		CHECK_EQ(qf.game.refreshes, 0);

		CHECK(qf.host.core->Owners().Drain(owner.key));
		CHECK(!qf.game.IsOpen("panel.a/Stash"));
		CHECK(qf.provider.ControllerRouteDirty());
		CHECK_EQ(qf.game.refreshes, 1);
		const auto drained = qf.provider.Inspect();
		CHECK(drained.route.has_value());
		CHECK(drained.route->state == RegistrationState::Closing);
		CHECK(!drained.route->applied);
		CHECK(!qf.provider.VisitControllerRoutes(false, nullptr, nullptr));
		CHECK(qf.provider.ControllerRouteDirty());
		CHECK(!qf.provider.VisitControllerRoutes(true, nullptr, nullptr));
		CHECK(!qf.provider.ControllerRouteDirty());

		CHECK(qf.host.core->Owners().Finalize(owner.key));
		CHECK(!qf.provider.HasControllerRoute());
		CHECK(qf.provider.ControllerRouteDirty());
		CHECK_EQ(qf.game.refreshes, 1);
		CHECK(!qf.provider.VisitControllerRoutes(true, nullptr, nullptr));
		CHECK(!qf.provider.ControllerRouteDirty());
	}

	{
		Fixture     of;
		FakeOwner   owner(*of.host.core, "panel.a", false);
		const auto* os  = of.Service(&owner.context);
		const auto  p   = of.Staged(owner, "Stash");
		auto        reg = Route(p, "@stash_tab");
		ControllerRouteHandle rh = 0;
		CHECK_EQ(U(os->registerControllerRoute(&owner.context, &reg, &rh)), 0u);
		CHECK(of.Publish(owner));
		of.game.loadable.insert("panel.a/Stash");
		CHECK(of.provider.SetControllerRouteActive(true));
		CHECK_EQ(of.game.refreshes, 0);

		CHECK(OnThread([&] { return of.host.core->Owners().QuiescePublished(owner.key); }));
		CHECK(of.game.IsOpen("panel.a/Stash"));
		CHECK(of.provider.ControllerRouteDirty());
		CHECK_EQ(of.game.refreshes, 0);
		const auto quiesced = of.provider.Inspect();
		CHECK(quiesced.route.has_value());
		CHECK(!quiesced.route->applied);
		CHECK(quiesced.route->state == RegistrationState::Closing);

		CHECK(of.provider.VisitControllerRoutes(true, nullptr, nullptr) == false);
		CHECK(!of.provider.ControllerRouteDirty());
		of.provider.FinalizeOwner(owner.key);
		CHECK(!of.provider.HasControllerRoute());
		CHECK(of.provider.ControllerRouteDirty());
	}
}

FRONTEND_TEST(route_reserved_namespaces) {
	Fixture f;
	for (const char* id : {"d2r", "d2rloader", "bad id"}) {
		FakeOwner  owner(*f.host.core, id, false);
		const auto panel = f.Staged(owner, "P");
		auto       r     = Route(panel, "@key");
		ControllerRouteHandle h = 0;
		CHECK_EQ(U(f.Service(&owner.context)->registerControllerRoute(&owner.context, &r, &h)), 1u);
		r.localizedLabelKey = "@ns:key";
		CHECK_EQ(U(f.Service(&owner.context)->registerControllerRoute(&owner.context, &r, &h)), 0u);
		CHECK_EQ(U(f.Service(&owner.context)->unregisterControllerRoute(&owner.context, h)), 0u);
		CHECK(f.host.core->Owners().Rollback(owner.key));
	}
}

// checks the per-owner limit only after the panel loop, so a localId
// taken by one of the owner's panels answers Conflict even with 64 children.
FRONTEND_TEST(child_layout_limit_after_panel_conflict) {
	Fixture   f;
	FakeOwner a(*f.host.core, "panel.a", false);
	const auto* s = f.Service(&a.context);
	(void)f.Staged(a, "Taken");
	ChildLayoutHandle h = 0;
	std::vector<std::string> ids;
	for (int i = 0; i < 64; ++i) {
		ids.push_back("c" + std::to_string(i));
	}
	for (const auto& id : ids) {
		ChildLayoutRegistration r {ChildLayoutRegistrationSize, static_cast<ChildLayoutFlags>(0),
		                           StockPanel::PlayerInventory, 0, id.c_str()};
		CHECK_EQ(U(s->registerChildLayout(&a.context, &r, &h)), 0u);
	}
	ChildLayoutRegistration r {ChildLayoutRegistrationSize, static_cast<ChildLayoutFlags>(0),
	                           StockPanel::PlayerInventory, 0, "Taken"};
	CHECK_EQ(U(s->registerChildLayout(&a.context, &r, &h)), 4u);
	r.localId = "c3";
	CHECK_EQ(U(s->registerChildLayout(&a.context, &r, &h)), 4u);
	r.localId = "Fresh";
	CHECK_EQ(U(s->registerChildLayout(&a.context, &r, &h)), 3u);
}

// has no plugin id check: an owner without one gets past the owner
// checks and fails on the panel lookup instead of answering Busy.
FRONTEND_TEST(route_without_plugin_id) {
	Fixture   f;
	FakeOwner a(*f.host.core, "panel.a", false);
	FakeOwner b(*f.host.core, "", false);
	const auto  panel = f.Staged(a, "Routed");
	const auto* s     = f.Service(&b.context);
	ControllerRouteHandle h = 7;
	auto r = Route(panel, "@key");
	CHECK_EQ(U(s->registerControllerRoute(&b.context, &r, &h)), 8u);
	r.panel = 999;
	CHECK_EQ(U(s->registerControllerRoute(&b.context, &r, &h)), 5u);
	b.context.pluginId = nullptr;
	r.panel            = panel;
	CHECK_EQ(U(s->registerControllerRoute(&b.context, &r, &h)), 8u);
	CHECK_EQ(h, 0u);
	CHECK(!f.provider.HasControllerRoute());
}

// The route handle counter advances before the label key is qualified.
FRONTEND_TEST(route_failed_label_consumes_handle) {
	Fixture   f;
	FakeOwner owner(*f.host.core, "d2r", false);
	const auto  panel = f.Staged(owner, "P");
	const auto* s     = f.Service(&owner.context);
	ControllerRouteHandle h = 0;
	auto r = Route(panel, "@key");
	CHECK_EQ(U(s->registerControllerRoute(&owner.context, &r, &h)), 1u);
	CHECK_EQ(U(s->registerControllerRoute(&owner.context, &r, &h)), 1u);
	r.localizedLabelKey = "@ns:key";
	CHECK_EQ(U(s->registerControllerRoute(&owner.context, &r, &h)), 0u);
	CHECK_EQ(h, 3u);
}

// A bare key takes the plugin id as namespace only when the id is 1..256 of
// [-_.A-Za-z0-9]; %XX escapes are accepted in explicit namespaces only.
FRONTEND_TEST(route_plugin_id_namespace_chars) {
	Fixture f;
	const std::string longest(256, 'p');
	const std::string tooLong(257, 'p');
	for (const auto& [id, expected] : {std::pair<std::string, uint32_t> {"a%41", 1u}, {"x:y", 1u}, {tooLong, 1u},
	                                   {longest, 0u}, {"Z_z-1.b", 0u}}) {
		FakeOwner  owner(*f.host.core, id, false);
		const auto panel = f.Staged(owner, "P");
		auto       r     = Route(panel, "@key");
		ControllerRouteHandle h = 0;
		CHECK_EQ(U(f.Service(&owner.context)->registerControllerRoute(&owner.context, &r, &h)), expected);
		if (expected == 0) {
			CHECK_EQ(f.provider.ControllerRouteLabel(), id + ":key");
		} else {
			r.localizedLabelKey = "@ns:key";
			CHECK_EQ(U(f.Service(&owner.context)->registerControllerRoute(&owner.context, &r, &h)), 0u);
		}
		CHECK_EQ(U(f.Service(&owner.context)->unregisterControllerRoute(&owner.context, h)), 0u);
		CHECK(f.host.core->Owners().Rollback(owner.key));
	}
}

FRONTEND_TEST(teardown_quiesce_finalize) {
	Fixture   f;
	FakeOwner a(*f.host.core, "panel.a", false);
	FakeOwner b(*f.host.core, "panel.b", false);
	const auto* s      = f.Service(&a.context);
	const auto  open   = f.Staged(a, "Open");
	const auto  closed = f.Staged(a, "Closed");
	const auto  keep   = f.Staged(b, "Keep");
	const ChildLayoutRegistration child {ChildLayoutRegistrationSize, static_cast<ChildLayoutFlags>(0),
	                                     StockPanel::PlayerInventory, 0, "Child"};
	ChildLayoutHandle             ch = 0;
	CHECK_EQ(U(s->registerChildLayout(&a.context, &child, &ch)), 0u);
	auto                  r  = Route(open, "@route");
	ControllerRouteHandle rh = 0;
	CHECK_EQ(U(s->registerControllerRoute(&a.context, &r, &rh)), 0u);
	CHECK(f.Publish(a));
	CHECK(f.Publish(b));
	f.game.loadable.insert("panel.a/Open");
	f.game.loadable.insert("panel.b/Keep");
	CHECK_EQ(U(s->openPanel(&a.context, open)), 0u);
	CHECK_EQ(U(s->openPanel(&b.context, keep)), 0u);
	f.game.messages.clear();

	CHECK(f.host.core->Owners().Drain(a.key));
	// Only panels that were active are closed natively.
	CHECK(!f.game.IsOpen("panel.a/Open"));
	CHECK(f.game.IsOpen("panel.b/Keep"));
	CHECK_EQ(f.game.messages.size(), 1u);
	CHECK(f.provider.PanelState(open) == RegistrationState::Closing);
	CHECK(f.provider.PanelState(closed) == RegistrationState::Closing);
	CHECK(f.provider.HasControllerRoute());
	// Draining owners still answer info and close.
	PanelInfo info {PanelInfoSize};
	CHECK_EQ(U(s->getPanelInfo(&a.context, open, &info)), 0u);
	CHECK(info.registrationState == RegistrationState::Closing);
	CHECK_EQ(U(s->openPanel(&a.context, open)), 7u);
	CHECK_EQ(U(s->closePanel(&a.context, closed)), 0u);

	CHECK(f.host.core->Owners().Finalize(a.key));
	CHECK_EQ(f.provider.PanelCount(a.key), 0u);
	CHECK_EQ(f.provider.PanelCount(), 1u);
	CHECK_EQ(f.provider.ChildLayoutCount(), 0u);
	CHECK(!f.provider.HasControllerRoute());
	CHECK_EQ(U(s->getPanelInfo(&b.context, keep, &info)), 0u);
}

FRONTEND_TEST(quiesce_off_ui_thread) {
	Fixture   f;
	FakeOwner a(*f.host.core, "panel.a", false);
	const auto open = f.Staged(a, "Open");
	CHECK(f.Publish(a));
	f.game.loadable.insert("panel.a/Open");
	CHECK_EQ(U(f.Service(&a.context)->openPanel(&a.context, open)), 0u);
	// Off the UI thread, quiesce only marks registrations closing.
	CHECK(OnThread([&] { return f.host.core->Owners().QuiescePublished(a.key); }));
	CHECK(f.provider.PanelState(open) == RegistrationState::Closing);
	CHECK(f.game.IsOpen("panel.a/Open"));
}

FRONTEND_TEST(stale_handles) {
	Fixture f;
	RegistrationHandle old = 0;
	{
		FakeOwner a(*f.host.core, "panel.a", false);
		old = f.Staged(a, "Same");
		CHECK(f.host.core->Owners().Rollback(a.key));
	}
	FakeOwner  again(*f.host.core, "panel.a", false);
	const auto* s     = f.Service(&again.context);
	const auto  fresh = f.Staged(again, "Same");
	CHECK(fresh != old);
	CHECK_EQ(U(s->openPanel(&again.context, old)), 5u);
	CHECK_EQ(U(s->unregisterPanel(&again.context, old)), 5u);

	// The registration disappears while the close runs unlocked.
	CHECK(f.Publish(again));
	f.game.widgets["panel.a/Same"] = {true, true};
	f.game.onFind = [&] { f.provider.FinalizeOwner(again.key); };
	CHECK_EQ(U(s->unregisterPanel(&again.context, fresh)), 9u);
	CHECK_EQ(f.provider.PanelCount(), 0u);
}

// Fixture plugin: queries Panel v1 and stages a panel, child layout and route
// while loading; the test opens the panel and unloads.
FRONTEND_TEST(plugin_panel_scenario) {
	using OpenFn   = uint32_t(__cdecl*)();
	using HandleFn = uint64_t(__cdecl*)();

	Game  game(FIXTURE_WORK_DIR, "panel_scenario");
	const auto path = game.Put(FIXTURE_DLL_panel_fixture, D2RL::LoadScope::Mod, L"panel_fixture.dll");
	Fixture f;
	f.host.core->LoadStartupPlugins(game.settings);
	CHECK(openloader::test::HasRecord("panel:query:0:96:1"));
	CHECK(openloader::test::HasRecord("panel:register:0:1"));
	CHECK(openloader::test::HasRecord("panel:child:0"));
	CHECK(openloader::test::HasRecord("panel:route:0"));
	CHECK(openloader::test::HasRecord("panel:loadopen:6"));
	const auto  plugins = f.host.core->LoadedPlugins();
	const auto  loaded  = FindLoaded(plugins, "panel.fixture");
	CHECK(loaded.has_value());
	CHECK_EQ(f.provider.PanelCount(loaded->owner), 1u);
	CHECK_EQ(f.provider.ControllerRouteLabel(), std::string("panel.fixture:stash_label"));

	HMODULE module = GetModuleHandleW(path.c_str());
	CHECK(module != nullptr);
	auto open   = reinterpret_cast<OpenFn>(reinterpret_cast<void*>(GetProcAddress(module, "PanelFixtureOpen")));
	auto handle = reinterpret_cast<HandleFn>(reinterpret_cast<void*>(GetProcAddress(module, "PanelFixtureHandle")));
	CHECK(open && handle);
	CHECK(f.provider.PanelState(handle()) == RegistrationState::Active);
	f.game.loadable.insert("panel.fixture/Stash");
	CHECK_EQ(open(), 0u);
	CHECK(f.game.IsOpen("panel.fixture/Stash"));

	f.host.core->UnloadLoadedPlugins();
	// Quiesce closed the panel before the unload export ran; the export saw
	// the registration closing, and finalize dropped everything.
	CHECK(!f.game.IsOpen("panel.fixture/Stash"));
	CHECK_EQ(f.game.messages.back(), std::string("ClosePanel|panel.fixture/Stash"));
	CHECK(openloader::test::HasRecord("panel:unload:0:3:1"));
	CHECK_EQ(f.provider.PanelCount(), 0u);
	CHECK_EQ(f.provider.ChildLayoutCount(), 0u);
	CHECK(!f.provider.HasControllerRoute());
}
