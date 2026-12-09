// Widget service (id 12) against a fake widget tree, plus a fixture plugin.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "frontend_test.h"

#include <openloader/frontend/widget.h>

#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include FIXTURE_PATHS_HEADER

using namespace openloader::frontend;
using namespace openloader::frontend::test;
using D2RL::Widgets::Rect;
using D2RL::Widgets::Result;
using D2RL::Widgets::UiAction;
using D2RL::Widgets::WidgetHandle;

namespace {

struct FakeWidget {
	std::string                              name;
	std::vector<std::unique_ptr<FakeWidget>> children;
	Rect                                     rect {1, 2, 3, 4};
	bool                                     visible    = true;
	bool                                     enabled    = true;
	bool                                     hasSetters = true;
	bool                                     inputBox   = false;
	bool                                     open       = true; // panels only
	std::string                              text;
	bool                                     nullData   = false;
	size_t                                   reportSize = static_cast<size_t>(-1);

	FakeWidget* Add(const std::string& childName) {
		children.push_back(std::make_unique<FakeWidget>());
		children.back()->name = childName;
		return children.back().get();
	}
};

struct FakeGame final : WidgetGame {
	DWORD                                    uiThread = GetCurrentThreadId();
	bool                                     rootPresent = true;
	std::vector<std::unique_ptr<FakeWidget>> panels;
	std::vector<std::string>                 broadcasts;

	FakeWidget* AddPanel(const std::string& name) {
		panels.push_back(std::make_unique<FakeWidget>());
		panels.back()->name = name;
		return panels.back().get();
	}

	bool IsUiThread() const noexcept override { return uiThread != 0 && uiThread == GetCurrentThreadId(); }
	NativeWidget FindPanel(const char* name) noexcept override {
		if (!rootPresent) {
			return nullptr;
		}
		for (auto& panel : panels) {
			if (panel->open && panel->name == name) {
				return panel.get();
			}
		}
		return nullptr;
	}
	NativeWidget FindChild(NativeWidget parent, const char* name) noexcept override {
		for (auto& child : static_cast<FakeWidget*>(parent)->children) {
			if (child->name == name) {
				return child.get();
			}
		}
		return nullptr;
	}
	Rect GetRect(NativeWidget widget) noexcept override { return static_cast<FakeWidget*>(widget)->rect; }
	bool SetVisible(NativeWidget widget, bool visible) noexcept override {
		auto* w = static_cast<FakeWidget*>(widget);
		if (!w->hasSetters) {
			return false;
		}
		w->visible = visible;
		return true;
	}
	bool SetEnabled(NativeWidget widget, bool enabled) noexcept override {
		auto* w = static_cast<FakeWidget*>(widget);
		if (!w->hasSetters) {
			return false;
		}
		w->enabled = enabled;
		return true;
	}
	bool IsInputTextBox(NativeWidget widget) noexcept override { return static_cast<FakeWidget*>(widget)->inputBox; }
	void ReadInputText(NativeWidget widget, const char** data, size_t* size) noexcept override {
		auto* w = static_cast<FakeWidget*>(widget);
		*data   = w->nullData ? nullptr : w->text.c_str();
		*size   = w->reportSize != static_cast<size_t>(-1) ? w->reportSize : w->text.size();
	}
	void BroadcastUiMessage(const char* target, const char* command, const char* text) noexcept override {
		broadcasts.push_back(std::string(target) + ":" + command + (text != nullptr ? std::string("|") + text : ""));
	}
};

// One host with the provider attached and a tree:
// PanelA { Box { Edit(input) }, Plain(no setters) }, PanelB {}
struct Fixture {
	Host           host;
	FakeGame       game;
	WidgetProvider provider {game};
	FakeWidget*    panelA = nullptr;
	FakeWidget*    box    = nullptr;
	FakeWidget*    edit   = nullptr;
	FakeWidget*    plain  = nullptr;

	Fixture() {
		panelA = game.AddPanel("PanelA");
		box    = panelA->Add("Box");
		edit   = box->Add("Edit");
		plain  = panelA->Add("Plain");
		edit->inputBox    = true;
		edit->text        = "hello";
		plain->hasSetters = false;
		game.AddPanel("PanelB");
		CHECK(provider.AttachTo(*host.core));
	}

	const D2RL::WidgetService* Service(const D2RL::PluginContext* context) {
		const void* table = nullptr;
		CHECK(openloader::core::Core::Api().queryService(context, D2RL::ServiceId::Widget, 1, &table) ==
		      D2RL::ServiceQueryResult::Success);
		return static_cast<const D2RL::WidgetService*>(table);
	}
};

}

FRONTEND_TEST(table_layout) {
	Fixture f;
	FakeOwner owner(*f.host.core, "widget.layout");
	const auto* service = f.Service(&owner.context);
	CHECK_EQ(service->serviceSize, 0x40u);
	CHECK_EQ(service->serviceVersion, 1u);
	CHECK(service->findPanel && service->findWidget && service->getWidgetRect && service->setWidgetVisible &&
	      service->setWidgetEnabled && service->dispatchUiAction && service->getInputText);
	const void* table = nullptr;
	CHECK(openloader::core::Core::Api().queryService(&owner.context, D2RL::ServiceId::Widget, 2, &table) ==
	      D2RL::ServiceQueryResult::UnsupportedVersion);
	f.provider.Detach();
	CHECK(openloader::core::Core::Api().queryService(&owner.context, D2RL::ServiceId::Widget, 1, &table) ==
	      D2RL::ServiceQueryResult::Unavailable);
}

FRONTEND_TEST(find_panel_validation) {
	Fixture   f;
	FakeOwner owner(*f.host.core, "widget.panel");
	FakeOwner loading(*f.host.core, "widget.loading", false);
	const auto* s = f.Service(&owner.context);
	WidgetHandle h = 77;

	CHECK(s->findPanel(nullptr, "PanelA", &h) == Result::InvalidArgument && h == 77);
	CHECK(s->findPanel(&owner.context, "PanelA", nullptr) == Result::InvalidArgument);
	// Owner checks come before the name checks.
	CHECK(s->findPanel(&loading.context, nullptr, &h) == Result::OwnerInactive && h == 0);
	D2RL::PluginContext unknown = owner.context;
	CHECK(s->findPanel(&unknown, "PanelA", &h) == Result::OwnerInactive);
	CHECK(s->findPanel(&owner.context, nullptr, &h) == Result::InvalidArgument);
	CHECK(s->findPanel(&owner.context, "", &h) == Result::InvalidArgument);
	const std::string longest(127, 'x');
	const std::string tooLong(128, 'x');
	CHECK(s->findPanel(&owner.context, longest.c_str(), &h) == Result::NotFound);
	CHECK(s->findPanel(&owner.context, tooLong.c_str(), &h) == Result::InvalidArgument);
	CHECK(s->findPanel(&owner.context, "Missing", &h) == Result::NotFound && h == 0);
	f.game.rootPresent = false;
	CHECK(s->findPanel(&owner.context, "PanelA", &h) == Result::NotFound);
	f.game.rootPresent = true;
	CHECK(s->findPanel(&owner.context, "PanelA", &h) == Result::Success && h != 0);
	CHECK_EQ(f.provider.HandleCount(), 1u);
}

FRONTEND_TEST(wrong_thread) {
	Fixture   f;
	FakeOwner owner(*f.host.core, "widget.thread");
	const auto* s = f.Service(&owner.context);
	WidgetHandle panel = 0;
	CHECK(s->findPanel(&owner.context, "PanelA", &panel) == Result::Success);
	for (DWORD thread : {DWORD(0), GetCurrentThreadId() + 1}) {
		f.game.uiThread = thread;
		WidgetHandle h  = 5;
		Rect         r {};
		UiAction     action {sizeof(UiAction), 0, "PanelManager", "OpenPanel", nullptr};
		uint32_t     required = 0;
		CHECK(s->findPanel(&owner.context, "PanelA", &h) == Result::Busy && h == 0);
		CHECK(s->findWidget(&owner.context, panel, "Box", &h) == Result::Busy);
		CHECK(s->getWidgetRect(&owner.context, panel, &r) == Result::Busy);
		CHECK(s->setWidgetVisible(&owner.context, panel, false) == Result::Busy);
		CHECK(s->setWidgetEnabled(&owner.context, panel, false) == Result::Busy);
		CHECK(s->dispatchUiAction(&owner.context, &action) == Result::Busy);
		CHECK(s->getInputText(&owner.context, panel, nullptr, 0, &required) == Result::Busy && required == 0);
	}
	CHECK(f.game.broadcasts.empty());
}

FRONTEND_TEST(find_widget_validation) {
	Fixture   f;
	FakeOwner owner(*f.host.core, "widget.child");
	FakeOwner other(*f.host.core, "widget.other");
	const auto* s = f.Service(&owner.context);
	WidgetHandle panel = 0, box = 0, edit = 0, h = 9;
	CHECK(s->findPanel(&owner.context, "PanelA", &panel) == Result::Success);

	CHECK(s->findWidget(nullptr, panel, "Box", &h) == Result::InvalidArgument && h == 9);
	CHECK(s->findWidget(&owner.context, panel, "Box", nullptr) == Result::InvalidArgument);
	CHECK(s->findWidget(&owner.context, 0, "Box", &h) == Result::InvalidArgument && h == 0);
	CHECK(s->findWidget(&owner.context, 0x7fffffff, "Box", &h) == Result::StaleHandle);
	CHECK(s->findWidget(&other.context, panel, "Box", &h) == Result::OwnerMismatch);
	CHECK(s->findWidget(&owner.context, panel, nullptr, &h) == Result::InvalidArgument);
	CHECK(s->findWidget(&owner.context, panel, "Nope", &h) == Result::NotFound && h == 0);
	CHECK(s->findWidget(&owner.context, panel, "Box", &box) == Result::Success);
	CHECK(s->findWidget(&owner.context, box, "Edit", &edit) == Result::Success);
	CHECK(box != panel && edit != box);

	// A parent that no longer resolves is NotFound here (StaleHandle elsewhere).
	f.panelA->open = false;
	CHECK(s->findWidget(&owner.context, box, "Edit", &h) == Result::NotFound);
	f.panelA->open = true;

	// Depth: a parent with 32 names below the panel is Unsupported.
	FakeWidget*  node   = f.game.panels[1].get();
	WidgetHandle parent = 0;
	CHECK(s->findPanel(&owner.context, "PanelB", &parent) == Result::Success);
	for (int depth = 1; depth <= 32; ++depth) {
		const std::string name = "n" + std::to_string(depth);
		node                   = node->Add(name);
		CHECK(s->findWidget(&owner.context, parent, name.c_str(), &parent) == Result::Success);
	}
	node->Add("n33");
	CHECK(s->findWidget(&owner.context, parent, "n33", &h) == Result::Unsupported);
	CHECK(s->findWidget(&owner.context, parent, nullptr, &h) == Result::Unsupported);
}

FRONTEND_TEST(handle_dedupe_and_counter) {
	Fixture   f;
	FakeOwner a(*f.host.core, "widget.a");
	FakeOwner b(*f.host.core, "widget.b");
	const auto* s = f.Service(&a.context);
	WidgetHandle first = 0, again = 0, other = 0, box1 = 0, box2 = 0;
	CHECK(s->findPanel(&a.context, "PanelA", &first) == Result::Success);
	CHECK_EQ(first, 1u);
	CHECK(s->findPanel(&a.context, "PanelA", &again) == Result::Success && again == first);
	CHECK(s->findWidget(&a.context, first, "Box", &box1) == Result::Success);
	CHECK(s->findWidget(&a.context, again, "Box", &box2) == Result::Success && box1 == box2);
	// The same path for another owner is a distinct handle.
	CHECK(s->findPanel(&b.context, "PanelA", &other) == Result::Success && other != first);
	CHECK_EQ(f.provider.HandleCount(a.key), 2u);
	CHECK_EQ(f.provider.HandleCount(b.key), 1u);
}

FRONTEND_TEST(handle_limit) {
	Fixture   f;
	FakeOwner owner(*f.host.core, "widget.limit");
	FakeOwner other(*f.host.core, "widget.other");
	const auto* s = f.Service(&owner.context);
	WidgetHandle panel = 0, h = 0;
	CHECK(s->findPanel(&owner.context, "PanelB", &panel) == Result::Success);
	for (int i = 0; i < 300; ++i) {
		f.game.panels[1]->Add("c" + std::to_string(i));
	}
	for (int i = 0; i < 255; ++i) {
		CHECK(s->findWidget(&owner.context, panel, ("c" + std::to_string(i)).c_str(), &h) == Result::Success);
	}
	CHECK_EQ(f.provider.HandleCount(owner.key), 256u);
	CHECK(s->findWidget(&owner.context, panel, "c255", &h) == Result::Unavailable && h == 0);
	// Existing paths still dedupe at the limit; other owners are unaffected.
	CHECK(s->findWidget(&owner.context, panel, "c0", &h) == Result::Success);
	CHECK(s->findPanel(&other.context, "PanelB", &h) == Result::Success);
}

FRONTEND_TEST(rect_and_flags) {
	Fixture   f;
	FakeOwner owner(*f.host.core, "widget.rect");
	FakeOwner other(*f.host.core, "widget.other");
	const auto* s = f.Service(&owner.context);
	WidgetHandle panel = 0, box = 0, plain = 0;
	CHECK(s->findPanel(&owner.context, "PanelA", &panel) == Result::Success);
	CHECK(s->findWidget(&owner.context, panel, "Box", &box) == Result::Success);
	CHECK(s->findWidget(&owner.context, panel, "Plain", &plain) == Result::Success);
	f.box->rect = Rect {10, 20, 30, 40};

	Rect r {-1, -1, -1, -1};
	CHECK(s->getWidgetRect(nullptr, box, nullptr) == Result::InvalidArgument);
	CHECK(s->getWidgetRect(nullptr, box, &r) == Result::InvalidArgument);
	CHECK(s->getWidgetRect(&owner.context, 0, &r) == Result::InvalidArgument);
	CHECK(s->getWidgetRect(&owner.context, 999, &r) == Result::StaleHandle);
	CHECK(s->getWidgetRect(&other.context, box, &r) == Result::OwnerMismatch && r.x == -1);
	CHECK(s->getWidgetRect(&owner.context, box, &r) == Result::Success);
	CHECK(r.x == 10 && r.y == 20 && r.width == 30 && r.height == 40);

	CHECK(s->setWidgetVisible(&owner.context, box, false) == Result::Success && !f.box->visible);
	CHECK(s->setWidgetEnabled(&owner.context, box, false) == Result::Success && !f.box->enabled);
	CHECK(f.box->visible == false);
	CHECK(s->setWidgetVisible(&owner.context, box, true) == Result::Success && f.box->visible);
	CHECK(s->setWidgetVisible(&owner.context, plain, false) == Result::Unavailable);
	CHECK(s->setWidgetEnabled(&owner.context, plain, false) == Result::Unavailable);
	CHECK(s->setWidgetEnabled(&other.context, box, true) == Result::OwnerMismatch && !f.box->enabled);
	CHECK(s->setWidgetVisible(nullptr, box, true) == Result::InvalidArgument);
}

FRONTEND_TEST(handles_survive_reopen) {
	Fixture   f;
	FakeOwner owner(*f.host.core, "widget.reopen");
	const auto* s = f.Service(&owner.context);
	WidgetHandle panel = 0, edit = 0, box = 0;
	CHECK(s->findPanel(&owner.context, "PanelA", &panel) == Result::Success);
	CHECK(s->findWidget(&owner.context, panel, "Box", &box) == Result::Success);
	CHECK(s->findWidget(&owner.context, box, "Edit", &edit) == Result::Success);

	f.panelA->open = false;
	Rect r {};
	CHECK(s->getWidgetRect(&owner.context, edit, &r) == Result::StaleHandle);
	CHECK(s->setWidgetVisible(&owner.context, panel, true) == Result::StaleHandle);
	uint32_t required = 0;
	CHECK(s->getInputText(&owner.context, edit, nullptr, 0, &required) == Result::StaleHandle && required == 0);

	// Reopened as a new native object: the path still resolves.
	f.game.panels.erase(f.game.panels.begin());
	FakeWidget* reopened = f.game.AddPanel("PanelA");
	reopened->Add("Box")->Add("Edit")->rect = Rect {5, 6, 7, 8};
	CHECK(s->getWidgetRect(&owner.context, edit, &r) == Result::Success && r.x == 5 && r.height == 8);
	CHECK_EQ(f.provider.HandleCount(owner.key), 3u);
}

FRONTEND_TEST(input_text) {
	Fixture   f;
	FakeOwner owner(*f.host.core, "widget.text");
	const auto* s = f.Service(&owner.context);
	WidgetHandle panel = 0, box = 0, edit = 0;
	CHECK(s->findPanel(&owner.context, "PanelA", &panel) == Result::Success);
	CHECK(s->findWidget(&owner.context, panel, "Box", &box) == Result::Success);
	CHECK(s->findWidget(&owner.context, box, "Edit", &edit) == Result::Success);

	uint32_t required = 0;
	char     buffer[16];
	std::memset(buffer, '#', sizeof(buffer));
	CHECK(s->getInputText(&owner.context, box, buffer, sizeof(buffer), &required) == Result::Unsupported && required == 0);
	CHECK(s->getInputText(&owner.context, edit, nullptr, 0, &required) == Result::BufferTooSmall && required == 6);
	CHECK(s->getInputText(&owner.context, edit, nullptr, 16, nullptr) == Result::BufferTooSmall);
	CHECK(s->getInputText(&owner.context, edit, buffer, 5, &required) == Result::BufferTooSmall && buffer[0] == '#');
	CHECK(s->getInputText(&owner.context, edit, buffer, 6, &required) == Result::Success);
	CHECK(std::strcmp(buffer, "hello") == 0);
	CHECK(s->getInputText(&owner.context, edit, buffer, sizeof(buffer), nullptr) == Result::Success);

	f.edit->text.clear();
	CHECK(s->getInputText(&owner.context, edit, buffer, 1, &required) == Result::Success && required == 1 && buffer[0] == 0);
	f.edit->nullData = true;
	CHECK(s->getInputText(&owner.context, edit, buffer, 1, &required) == Result::Success);
	f.edit->reportSize = 3;
	CHECK(s->getInputText(&owner.context, edit, buffer, 8, &required) == Result::Unavailable && required == 4);
	f.edit->nullData   = false;
	f.edit->reportSize = 0x100001;
	required           = 0;
	CHECK(s->getInputText(&owner.context, edit, buffer, 8, &required) == Result::Unavailable && required == 0);
	f.edit->reportSize = static_cast<size_t>(-1);
	CHECK(s->getInputText(nullptr, edit, buffer, 8, &required) == Result::InvalidArgument);
	CHECK(s->getInputText(&owner.context, 0, buffer, 8, &required) == Result::InvalidArgument);
}

FRONTEND_TEST(dispatch_ui_action) {
	Fixture   f;
	FakeOwner owner(*f.host.core, "widget.action");
	FakeOwner loading(*f.host.core, "widget.loading", false);
	const auto* s = f.Service(&owner.context);
	UiAction action {sizeof(UiAction), 0, "PanelManager", "OpenPanel", nullptr};

	CHECK(s->dispatchUiAction(nullptr, &action) == Result::InvalidArgument);
	CHECK(s->dispatchUiAction(&owner.context, nullptr) == Result::InvalidArgument);
	UiAction bad = action;
	bad.structSize = 0;
	CHECK(s->dispatchUiAction(&loading.context, &bad) == Result::OwnerInactive);
	CHECK(s->dispatchUiAction(&owner.context, &bad) == Result::InvalidArgument);
	bad            = action;
	bad.structSize = sizeof(UiAction) - 1;
	CHECK(s->dispatchUiAction(&owner.context, &bad) == Result::InvalidArgument);
	bad            = action;
	bad.structSize = sizeof(UiAction) + 8;
	CHECK(s->dispatchUiAction(&owner.context, &bad) == Result::Success);
	bad       = action;
	bad.flags = 1;
	CHECK(s->dispatchUiAction(&owner.context, &bad) == Result::Unsupported);
	bad        = action;
	bad.target = "";
	CHECK(s->dispatchUiAction(&owner.context, &bad) == Result::InvalidArgument);
	bad         = action;
	bad.command = nullptr;
	CHECK(s->dispatchUiAction(&owner.context, &bad) == Result::InvalidArgument);
	const std::string longName(128, 'c');
	bad         = action;
	bad.command = longName.c_str();
	CHECK(s->dispatchUiAction(&owner.context, &bad) == Result::InvalidArgument);
	const std::string longText(4096, 't');
	const std::string maxText(4095, 't');
	bad      = action;
	bad.text = longText.c_str();
	CHECK(s->dispatchUiAction(&owner.context, &bad) == Result::InvalidArgument);
	CHECK_EQ(f.game.broadcasts.size(), 1u);
	bad.text = maxText.c_str();
	CHECK(s->dispatchUiAction(&owner.context, &bad) == Result::Success);
	bad.text = "";
	CHECK(s->dispatchUiAction(&owner.context, &bad) == Result::Success);
	UiAction full {sizeof(UiAction), 0, "PanelManager", "OpenPanel", "SkillsTreePanel"};
	CHECK(s->dispatchUiAction(&owner.context, &full) == Result::Success);
	CHECK_EQ(f.game.broadcasts.size(), 4u);
	CHECK_EQ(f.game.broadcasts[0], std::string("PanelManager:OpenPanel"));
	CHECK_EQ(f.game.broadcasts[2], std::string("PanelManager:OpenPanel|"));
	CHECK_EQ(f.game.broadcasts[3], std::string("PanelManager:OpenPanel|SkillsTreePanel"));

	// An interceptor that consumes the message suppresses the broadcast.
	std::vector<std::string> seen;
	f.provider.SetUiMessageInterceptor([&](const char* target, const char* command, const char* text) {
		seen.push_back(std::string(target) + ":" + command + ":" + (text ? text : "-"));
		return std::strcmp(command, "Mine") == 0;
	});
	UiAction mine {sizeof(UiAction), 0, "PanelManager", "Mine", nullptr};
	CHECK(s->dispatchUiAction(&owner.context, &mine) == Result::Success);
	CHECK(s->dispatchUiAction(&owner.context, &action) == Result::Success);
	CHECK_EQ(seen.size(), 2u);
	CHECK_EQ(f.game.broadcasts.size(), 5u);
}

FRONTEND_TEST(teardown_quiesce_finalize) {
	Fixture   f;
	FakeOwner a(*f.host.core, "widget.quiesce");
	FakeOwner b(*f.host.core, "widget.finalize");
	const auto* s = f.Service(&a.context);
	WidgetHandle ha = 0, hb = 0;
	CHECK(s->findPanel(&a.context, "PanelA", &ha) == Result::Success);
	CHECK(s->findPanel(&b.context, "PanelA", &hb) == Result::Success);

	// Runtime-fault quiesce erases the owner's paths; the owner can no longer call.
	CHECK(f.host.core->Owners().QuiescePublished(a.key));
	CHECK_EQ(f.provider.HandleCount(a.key), 0u);
	CHECK_EQ(f.provider.HandleCount(b.key), 1u);
	Rect r {};
	CHECK(s->getWidgetRect(&a.context, ha, &r) == Result::OwnerInactive);

	// Drain quiesces, finalize erases again (no-op) and drops the record.
	CHECK(f.host.core->Owners().Drain(b.key));
	CHECK_EQ(f.provider.HandleCount(), 0u);
	CHECK(f.host.core->Owners().Finalize(b.key));
	CHECK(f.host.core->Owners().Rollback(a.key));
	CHECK_EQ(f.provider.HandleCount(), 0u);
}

FRONTEND_TEST(stale_after_reregistration) {
	Fixture   f;
	FakeOwner owner(*f.host.core, "widget.again");
	const auto* s = f.Service(&owner.context);
	WidgetHandle old = 0;
	CHECK(s->findPanel(&owner.context, "PanelA", &old) == Result::Success);
	CHECK(f.host.core->Owners().Rollback(owner.key));

	// The same context registers again with a new generation.
	const auto again = f.host.core->Owners().Register(&owner.context);
	CHECK(again.has_value() && again->generation != owner.key.generation);
	CHECK(f.host.core->Owners().Publish(*again));
	Rect r {};
	CHECK(s->getWidgetRect(&owner.context, old, &r) == Result::StaleHandle);
	WidgetHandle fresh = 0;
	CHECK(s->findPanel(&owner.context, "PanelA", &fresh) == Result::Success);
	CHECK(fresh != old);
	CHECK(s->getWidgetRect(&owner.context, fresh, &r) == Result::Success);
}

FRONTEND_TEST(detached_unavailable) {
	FakeGame       game;
	WidgetProvider provider {game};
	// Not attached: the static table has no instance to forward to.
	const auto* table = static_cast<const D2RL::WidgetService*>(provider.Table());
	WidgetHandle h    = 0;
	D2RL::PluginContext context {};
	CHECK(table->findPanel(&context, "PanelA", &h) == Result::Unavailable);
	{
		Host host;
		CHECK(provider.AttachTo(*host.core));
		CHECK(host.core->Services().Find(D2RL::ServiceId::Widget) == &provider);
		provider.Detach();
		CHECK(host.core->Services().Find(D2RL::ServiceId::Widget) != &provider);
	}
	CHECK(table->findPanel(&context, "PanelA", &h) == Result::Unavailable);
}

// Fixture plugin: queries Widget v1 while loading (calls fail with
// OwnerInactive), then the host drives its exports after publication.
FRONTEND_TEST(plugin_widget_scenario) {
	using FindFn   = uint32_t(__cdecl*)(const char*, const char*, uint64_t*);
	using TextFn   = uint32_t(__cdecl*)(uint64_t, char*, uint32_t, uint32_t*);
	using ActionFn = uint32_t(__cdecl*)(const char*, const char*, const char*);

	Game  game(FIXTURE_WORK_DIR, "widget_scenario");
	const auto path = game.Put(FIXTURE_DLL_widget_fixture, D2RL::LoadScope::Mod, L"widget_fixture.dll");
	Fixture f;
	f.host.core->LoadStartupPlugins(game.settings);
	CHECK(openloader::test::HasRecord("widget:query:0:64:1"));
	CHECK(openloader::test::HasRecord("widget:loadfind:6"));
	const auto  plugins = f.host.core->LoadedPlugins();
	const auto  loaded  = FindLoaded(plugins, "widget.fixture");
	CHECK(loaded.has_value());

	HMODULE module = GetModuleHandleW(path.c_str());
	CHECK(module != nullptr);
	auto find   = reinterpret_cast<FindFn>(reinterpret_cast<void*>(GetProcAddress(module, "WidgetFixtureFind")));
	auto text   = reinterpret_cast<TextFn>(reinterpret_cast<void*>(GetProcAddress(module, "WidgetFixtureText")));
	auto action = reinterpret_cast<ActionFn>(reinterpret_cast<void*>(GetProcAddress(module, "WidgetFixtureAction")));
	CHECK(find && text && action);

	uint64_t box = 0, edit = 0;
	CHECK_EQ(find("PanelA", "Box", &box), 0u);
	CHECK_EQ(find("PanelA", "Missing", &edit), 4u);
	CHECK_EQ(f.provider.HandleCount(loaded->owner), 2u);
	uint64_t panelHandle = 0;
	CHECK_EQ(find("PanelA", nullptr, &panelHandle), 0u);
	CHECK(panelHandle != 0 && panelHandle != box);

	// Edit lives below Box: find it through the fixture's handle chain.
	const auto* service = f.Service(loaded->context);
	CHECK_EQ(static_cast<uint32_t>(service->findWidget(loaded->context, box, "Edit", &edit)), 0u);
	char     out[32] {};
	uint32_t required = 0;
	CHECK_EQ(text(edit, nullptr, 0, &required), 10u);
	CHECK_EQ(required, 6u);
	CHECK_EQ(text(edit, out, sizeof(out), &required), 0u);
	CHECK(openloader::test::HasRecord("widget:text:0:6:hello"));
	CHECK_EQ(action("PanelManager", "OpenPanel", "PanelB"), 0u);
	CHECK_EQ(f.game.broadcasts.back(), std::string("PanelManager:OpenPanel|PanelB"));

	f.host.core->UnloadLoadedPlugins();
	// During unload the owner is draining: calls answer OwnerInactive and the
	// paths are already gone.
	CHECK(openloader::test::HasRecord("widget:unload:6"));
	CHECK_EQ(f.provider.HandleCount(), 0u);
}

// Reference FindChildWidgetImpl rejects a parent once its children
// vector reaches 0x3e1 bytes: a path holds up to 32 names, the 33rd is refused.
FRONTEND_TEST(find_widget_allows_32_child_names) {
	Fixture      f;
	FakeOwner    owner(*f.host.core, "widget.depth32");
	const auto*  s      = f.Service(&owner.context);
	FakeWidget*  node   = f.game.panels[1].get();
	WidgetHandle parent = 0;
	WidgetHandle h      = 0;
	CHECK(s->findPanel(&owner.context, "PanelB", &parent) == Result::Success);
	for (int depth = 1; depth <= 31; ++depth) {
		const std::string name = "d" + std::to_string(depth);
		node                   = node->Add(name);
		CHECK(s->findWidget(&owner.context, parent, name.c_str(), &parent) == Result::Success);
	}
	node = node->Add("d32");
	CHECK(s->findWidget(&owner.context, parent, "d32", &h) == Result::Success);
	CHECK(h != 0);
	node->Add("d33");
	CHECK(s->findWidget(&owner.context, h, "d33", &h) == Result::Unsupported);
}
