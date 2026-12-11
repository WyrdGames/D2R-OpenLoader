// UI family contract tests: the real host against a fake symbol resolver. One scenario per run.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <compose.h>

#include <openloader/core/core_event_hub.h>
#include <openloader/core/host_session.h>
#include <openloader/frontend/input.h>
#include <openloader/runtime/runtime_services.h>

#include <D2RLPlugin/panels.h>
#include <D2RLPlugin/resources.h>
#include <D2RLPlugin/widgets.h>

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>

#include "panel_widget_game.h"
#include "seam_fakes.h"
#include "test_support.h"

namespace fs = std::filesystem;
using namespace openloader;
using openloader::test::HasRecord;

namespace {

constexpr const char* KeyStateSymbol = "core.fn.get_async_key_state";
constexpr uint32_t    VkF5 = 0x74, VkF6 = 0x75, VkF7 = 0x76, VkShift = 0x10;
constexpr uint32_t    ServiceQuerySuccess = 0, ServiceQueryUnavailable = 4;

std::set<uint32_t> g_down;

uint32_t FakeKeyState(uint32_t virtualKey) {
	return g_down.contains(virtualKey) ? 0x8001u : 0x0001u;
}

// The fake game behind the UI symbols: widgets, a message object and the calls on them, laid out as the test binds them.
namespace fake_game {

constexpr size_t NameSize = 0x80;

struct Message {
	char        target[NameSize];
	char        command[NameSize];
	const char* text;
	uint8_t     hasText;
	uintptr_t   release;
};

struct Key {
	char text[NameSize];
};

struct Type {
	Type* parent;
};

struct Widget {
	const uintptr_t*    vtable;
	const char*         name;
	Widget*             parent;
	Widget**            children;
	uint64_t            childCount;
	D2RL::Widgets::Rect rect;
	uint8_t             visible, active, mode;
	const char*         inputText;
	size_t              inputSize;
	int32_t             width, height, cellWidth, cellHeight, pageIndex, pageKind, columns, rows;
	const void*         page;
	uint32_t            refreshState;
};

struct Posted {
	std::string target, command, text;
	bool        hasText = false;
	int         count   = 0;
};

Type    g_baseType {nullptr}, g_inputType {&g_baseType}, g_plainType {&g_baseType};
Widget  g_root {}, g_panel {}, g_main {}, g_child {}, g_overlay {}, g_grid {};
Widget  g_charSelect {}, g_charSelectBg {}, g_charSelectCover {}, g_charSelectTabs {};
Widget  g_charList {}, g_createBtn {}, g_deleteBtn {}, g_convertBtn {};
bool    g_charSelectPresent = false;
bool    g_charSelectDirectTabs = false;
Widget* g_rootPointer = &g_root;
Widget* g_panelChildren[2] {&g_child, &g_grid};
int32_t g_pageRecord[4] {};
uintptr_t g_vtable[4], g_gridVtable[1];
Posted  g_posted;
int     g_setVisible = 0, g_setEnabled = 0, g_released = 0, g_refreshes = 0;
bool    g_gridBroken = false;
void*    g_refreshWidget = nullptr;
uint32_t g_refreshState  = 0;

void SetVisible(void* widget, bool value) { static_cast<Widget*>(widget)->visible = value; ++g_setVisible; }
void SetEnabled(void* widget, bool value) { static_cast<Widget*>(widget)->active = value; ++g_setEnabled; }
void* TypeOf(void* widget) { return widget == &g_child ? static_cast<void*>(&g_inputType) : static_cast<void*>(&g_plainType); }
void* InputType() { return &g_inputType; }

void* FindPanel(void* root, const char* name) {
	if (root != &g_root) {
		return nullptr;
	}
	if (std::strcmp(name, "TestPanel") == 0) {
		return &g_panel;
	}
	if (std::strcmp(name, "fx.input/main") == 0) {
		return &g_main;
	}
	if (g_charSelectPresent && std::strcmp(name, "CharacterSelectPanel") == 0) {
		return &g_charSelect;
	}
	return std::strcmp(name, "ControllerOverlay") == 0 ? &g_overlay : nullptr;
}

void* FindChild(void* widget, const char* name) {
	if (widget == &g_panel && std::strcmp(name, "Child") == 0) {
		return &g_child;
	}
	if (widget == &g_charSelect) {
		if (!g_charSelectDirectTabs && std::strcmp(name, "Background") == 0) {
			return &g_charSelectBg;
		}
		if (g_charSelectDirectTabs && std::strcmp(name, "Tabs") == 0) {
			return &g_charSelectTabs;
		}
		return nullptr;
	}
	if (widget == &g_charSelectBg) {
		if (std::strcmp(name, "BackgroundCover") == 0) {
			return &g_charSelectCover;
		}
		if (std::strcmp(name, "CharacterList") == 0) {
			return &g_charList;
		}
		return nullptr;
	}
	if (widget == &g_charSelectCover) {
		if (std::strcmp(name, "Tabs") == 0) {
			return &g_charSelectTabs;
		}
		if (std::strcmp(name, "CreateCharacter") == 0) {
			return &g_createBtn;
		}
		if (std::strcmp(name, "DeleteCharacter") == 0) {
			return &g_deleteBtn;
		}
		if (std::strcmp(name, "ConvertCharacter") == 0) {
			return &g_convertBtn;
		}
		return nullptr;
	}
	return nullptr;
}

void CopyName(char* out, const char* text) {
	std::memcpy(out, text, std::min(std::strlen(text), NameSize - 1));
}

void MakeKey(void* key, const char* text) { CopyName(static_cast<Key*>(key)->text, text); }

void Make(void* message, void* target, void* command) {
	auto* m = static_cast<Message*>(message);
	std::memset(m, 0, sizeof(*m));
	CopyName(m->target, static_cast<Key*>(target)->text);
	CopyName(m->command, static_cast<Key*>(command)->text);
}

void SetText(void* message, const char* text) {
	auto* m   = static_cast<Message*>(message);
	m->text    = text;
	m->hasText = 1;
	m->release = 0xBEEF;
}

void Post(void* message) {
	const auto* m = static_cast<Message*>(message);
	g_posted      = {m->target, m->command, m->hasText == 1 ? m->text : "", m->hasText == 1, g_posted.count + 1};
	if (g_posted.command == "OpenPanel" && g_posted.hasText && g_posted.text == "fx.input/main") {
		g_main.visible = g_main.active = 1;
	}
}

void Release(void*, uintptr_t) { ++g_released; }

void Refresh(void* widget, uint32_t state) { g_refreshWidget = widget; g_refreshState = state; ++g_refreshes; }

void SetSize(void* widget, const int32_t* size) {
	auto* w = static_cast<Widget*>(widget);
	if (!g_gridBroken) {
		w->width  = size[0];
		w->height = size[1];
	}
}

void SetPage(void* widget, const void* page) {
	auto*       w      = static_cast<Widget*>(widget);
	const auto* record = static_cast<const int32_t*>(page);
	w->pageKind        = record[0];
	w->pageIndex       = record[2];
}

void Reset() {
	g_root = {};
	g_panel = {};
	g_main = {};
	g_child = {};
	g_overlay = {};
	g_grid = {};
	g_charSelect = {};
	g_charSelectBg = {};
	g_charSelectCover = {};
	g_charSelectTabs = {};
	g_charList = {};
	g_createBtn = {};
	g_deleteBtn = {};
	g_convertBtn = {};
	g_charSelectPresent = false;
	g_charSelectDirectTabs = false;
	g_rootPointer = &g_root;
	g_vtable[1] = reinterpret_cast<uintptr_t>(&SetEnabled);
	g_vtable[2] = reinterpret_cast<uintptr_t>(&SetVisible);
	g_vtable[3] = reinterpret_cast<uintptr_t>(&TypeOf);
	g_panel.vtable      = g_vtable;
	g_panel.name        = "TestPanel";
	g_panel.visible     = g_panel.active = 1;
	g_panel.children    = g_panelChildren;
	g_panel.childCount  = 2;
	g_child.vtable      = g_vtable;
	g_child.name        = "Child";
	g_child.parent      = &g_panel;
	g_child.rect        = {5, 6, 70, 80};
	g_child.visible     = 1;
	static const char text[] = "hello";
	g_child.inputText   = text;
	g_child.inputSize   = sizeof(text) - 1;
	g_grid.vtable       = g_gridVtable;
	g_grid.name         = "Grid";
	g_grid.parent       = &g_panel;
	g_grid.cellWidth    = 10;
	g_grid.cellHeight   = 12;
	g_main.vtable       = g_vtable;
	g_overlay.vtable    = g_vtable;
	for (Widget* w : {&g_charSelect, &g_charSelectBg, &g_charSelectCover, &g_charSelectTabs,
	                  &g_charList, &g_createBtn, &g_deleteBtn, &g_convertBtn}) {
		w->vtable  = g_vtable;
		w->visible = 1;
		w->active  = 1;
	}
	g_pageRecord[0]     = 7;
	g_pageRecord[2]     = 3;
	g_posted            = {};
	g_setVisible = g_setEnabled = g_released = g_refreshes = 0;
	g_gridBroken = false;
	g_refreshWidget = nullptr;
	g_refreshState  = 0;
}

void Bind(std::map<std::string, uint64_t>& symbols) {
	const auto address = [](auto* function) { return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(function)); };
	symbols["game.var.root_ui"]                       = address(&g_rootPointer);
	symbols["game.fn.ui_find_panel"]                  = address(&FindPanel);
	symbols["game.fn.widget_find_child"]              = address(&FindChild);
	symbols["game.fn.input_text_box_type"]            = address(&InputType);
	symbols["game.fn.ui_message_make_key"]            = address(&MakeKey);
	symbols["game.fn.ui_message_make"]                = address(&Make);
	symbols["game.fn.ui_message_set_argument"]        = address(&SetText);
	symbols["game.fn.ui_message_post"]                = address(&Post);
	symbols["game.fn.ui_message_release"]             = address(&Release);
	symbols["game.fn.controller_overlay_refresh"]     = address(&Refresh);
	symbols["game.fn.grid_widget_set_size"]           = address(&SetSize);
	symbols["game.fn.grid_widget_set_page"]           = address(&SetPage);
	symbols["game.var.inventory_grid_vtable"]         = address(g_gridVtable);
	symbols["game.const.ui_message_size"]             = sizeof(Message);
	symbols["game.const.ui_message_key_size"]         = sizeof(Key);
	symbols["game.const.ui_message_name_size"]        = NameSize;
	symbols["game.const.widget_vtable_set_enabled"]   = sizeof(uintptr_t);
	symbols["game.const.widget_vtable_set_visible"]   = 2 * sizeof(uintptr_t);
	symbols["game.const.widget_vtable_type_info"]     = 3 * sizeof(uintptr_t);
	symbols["game.const.type_info_parent"]            = offsetof(Type, parent);
	symbols["game.const.grid_mode_player_page"]       = 6;
	symbols["game.field.ui_message.target"]           = offsetof(Message, target);
	symbols["game.field.ui_message.command"]          = offsetof(Message, command);
	symbols["game.field.ui_message.text"]             = offsetof(Message, text);
	symbols["game.field.ui_message.has_text"]         = offsetof(Message, hasText);
	symbols["game.field.ui_message.release"]          = offsetof(Message, release);
	symbols["game.field.widget.rect"]                 = offsetof(Widget, rect);
	symbols["game.field.widget.input_text"]           = offsetof(Widget, inputText);
	symbols["game.field.widget.visible"]              = offsetof(Widget, visible);
	symbols["game.field.widget.active"]               = offsetof(Widget, active);
	symbols["game.field.widget.children"]             = offsetof(Widget, children);
	symbols["game.field.widget.children_count"]       = offsetof(Widget, childCount);
	symbols["game.field.widget.name"]                 = offsetof(Widget, name);
	symbols["game.field.widget.parent"]               = offsetof(Widget, parent);
	symbols["game.field.widget.width"]                = offsetof(Widget, width);
	symbols["game.field.widget.height"]               = offsetof(Widget, height);
	symbols["game.field.controller_overlay.refresh_arg"] = offsetof(Widget, refreshState);
	symbols["game.field.grid_widget.cell_width"]      = offsetof(Widget, cellWidth);
	symbols["game.field.grid_widget.cell_height"]     = offsetof(Widget, cellHeight);
	symbols["game.field.grid_widget.page_index"]      = offsetof(Widget, pageIndex);
	symbols["game.field.grid_widget.page_kind"]       = offsetof(Widget, pageKind);
	symbols["game.field.grid_widget.page"]            = offsetof(Widget, page);
	symbols["game.field.grid_widget.columns"]         = offsetof(Widget, columns);
	symbols["game.field.grid_widget.rows"]            = offsetof(Widget, rows);
	symbols["game.field.grid_widget.mode"]            = offsetof(Widget, mode);
	symbols["game.field.grid_page.kind"]              = 0;
	symbols["game.field.grid_page.index"]             = 2 * sizeof(int32_t);
}

}

// The fake host with a symbol resolver; the shared fake has none.
class SymbolHost final : public internal::HostServices {
public:
	internal::AttachSnapshot            snapshot;
	std::map<std::string, uint64_t>     symbols;
	bool                                hasSymbols = true;
	std::vector<std::string>            lines;
	mutable std::mutex                  mutex;

	const internal::AttachSnapshot& attach() const noexcept override { return snapshot; }
	bool hasLogSink() const noexcept override { return true; }
	bool hasPostToGameThread() const noexcept override { return false; }
	bool hasVfsRead() const noexcept override { return false; }
	bool hasGameSymbols() const noexcept override { return hasSymbols; }
	int32_t resolveGameSymbol(const char* name, ol_symbol_kind_t, uint64_t* out) noexcept override {
		const auto it = symbols.find(name);
		if (!hasSymbols || it == symbols.end()) {
			return OL_SYM_NOT_FOUND;
		}
		*out = it->second;
		return OL_SYM_OK;
	}
	void log(ol_log_level_t level, const char* subsystem, const char* message) noexcept override {
		std::lock_guard lock(mutex);
		lines.push_back(std::to_string(level) + " " + subsystem + " " + message);
	}
	int32_t postToGameThread(ol_task_fn, void*) noexcept override { return OL_ERR_UNAVAILABLE; }
	int32_t vfsRead(const char*, void*, size_t, size_t*) noexcept override { return OL_ERR_UNAVAILABLE; }
	size_t Count(const std::string& text) const {
		std::lock_guard lock(mutex);
		return static_cast<size_t>(std::count_if(lines.begin(), lines.end(), [&](const std::string& l) { return l.find(text) != std::string::npos; }));
	}
};

struct Session;
Session* g_session = nullptr;

// One attach session with the fixture plugin loaded.
struct Session {
	fs::path                 root;
	std::string              pluginDirText, configText, keyText = "fakegame", manifestText = "manifest";
	fake::Registry           registry;
	SymbolHost               host;
	fake::ThreadQueues       queues;
	fake::LifecycleHub       hub;
	fake::HookService        hooks;
	fake::CompatAdapter      adapter;
	internal::AttachSnapshot snapshot;
	compose::ComposeContext  context {registry, snapshot};
	internal::PluginHost*    plugins = nullptr;
	bool                     started = false;

	Session(const std::string& name, bool bindKeyState, bool bindUi = false) {
		root = fs::path(FAMILY_UI_WORK_DIR) / name;
		std::error_code error;
		fs::remove_all(root, error);
		fs::create_directories(root / L"plugins");
		std::ofstream(root / L"OpenLoader.toml");
		openloader::test::CopyFile(FAMILY_UI_FIXTURE_DLL, root / L"plugins" / L"input.dll");
		pluginDirText             = core::Narrow((root / L"plugins").wstring());
		configText                = core::Narrow((root / L"OpenLoader.toml").wstring());
		snapshot.interfaceVersion = 1;
		snapshot.moduleBase       = 0x140000000;
		snapshot.moduleSize       = 0x1000;
		snapshot.imageKey         = keyText;
		snapshot.manifestPath     = manifestText;
		snapshot.configPath       = configText;
		snapshot.pluginDir        = pluginDirText;
		host.snapshot             = snapshot;
		if (bindKeyState) {
			host.symbols[KeyStateSymbol] = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&FakeKeyState));
		}
		if (bindUi) {
			fake_game::Bind(host.symbols);
		}
		g_down.clear();
		fake_game::Reset();
		openloader::test::ClearRecords();
	}
	~Session() { Stop(); }

	void Unbind(const char* symbol) { host.symbols.erase(symbol); }

	void Attach() {
		g_session = this;
		CHECK(registry.publishAs<internal::HostServices>(host));
		CHECK(registry.publishAs<internal::ThreadQueues>(queues));
		CHECK(registry.publishAs<internal::LifecycleHub>(hub));
		CHECK(registry.publishAs<internal::HookService>(hooks));
		CHECK(registry.publishAs<internal::compat::CompatAdapter>(adapter));
		CHECK_EQ(compose::composeHost(context), static_cast<int32_t>(OL_OK));
		started = true;
		adapter.source = registry.findAs<internal::compat::ServiceTableSource>();
		adapter.log    = &host;
		CHECK_EQ(compose::linkHost(context), static_cast<int32_t>(OL_OK));
		plugins = registry.findAs<internal::PluginHost>();
		CHECK_EQ(plugins->loadAll(), static_cast<int32_t>(OL_OK));
	}

	void Stop() {
		if (!started) {
			return;
		}
		started   = false;
		g_session = nullptr;
		hub.shutdown();
		plugins->unloadAll();
		compose::unlinkHost(context);
		compose::decomposeHost(context);
	}

	[[nodiscard]] core::HostSession& Host() const { return *static_cast<core::HostSession*>(plugins); }

	[[nodiscard]] const D2RL::PluginContext* PluginContext() const {
		const auto loaded = openloader::test::FindLoaded(Host().CoreRef().LoadedPlugins(), "fx.input");
		CHECK(loaded.has_value());
		return loaded->context;
	}

	internal::compat::QueryResult Query(uint32_t id, uint32_t version, const void** table) const {
		return adapter.source->query(PluginContext(), id, version, table);
	}
};

void MissingSymbol() {
	Session s("missing_symbol", false);
	s.Attach();
	const void* table = &s;
	CHECK(s.Query(7, 1, &table) == internal::compat::QueryResult::Unavailable);
	CHECK(table == nullptr);
	CHECK(!s.Host().Tables().IsEnabled(7));
	CHECK(HasRecord("query:7:" + std::to_string(ServiceQueryUnavailable)));
	CHECK_EQ(s.host.Count(KeyStateSymbol), size_t {1});
	CHECK(!s.Host().Events().onKeyEvent(VkF5, true));
	CHECK(frontend::InputProvider::Instance() == nullptr);
}

void NoSymbolTable() {
	Session s("no_symbol_table", true);
	s.host.hasSymbols = false;
	s.Attach();
	const void* table = nullptr;
	CHECK(s.Query(7, 1, &table) == internal::compat::QueryResult::Unavailable);
	CHECK(!s.Host().Tables().IsEnabled(7));
	CHECK_EQ(s.host.Count(KeyStateSymbol), size_t {1});
}

void FullResolver() {
	Session s("full_resolver", true);
	s.Attach();
	const void* table = nullptr;
	CHECK(s.Query(7, 1, &table) == internal::compat::QueryResult::Success);
	CHECK(table != nullptr);
	CHECK(static_cast<const D2RL::InputService*>(table)->serviceVersion == 1);
	table = &s;
	CHECK(s.Query(7, 2, &table) == internal::compat::QueryResult::UnsupportedVersion);
	CHECK(table == nullptr);
	CHECK(s.Host().Tables().IsEnabled(7));
	CHECK(HasRecord("query:7:" + std::to_string(ServiceQuerySuccess)));
	CHECK(HasRecord("register:fire:0"));
	CHECK(HasRecord("register:pass:0"));
	CHECK_EQ(s.host.Count(KeyStateSymbol), size_t {0});
}

void KeyDispatch() {
	Session s("key_dispatch", true);
	s.Attach();
	core::CoreEventHub& events = s.Host().Events();
	CHECK(events.onKeyEvent(VkF5, true));                // "fire" handles the press: consumed
	CHECK(HasRecord("action:fire:1"));
	CHECK(!events.onKeyEvent(VkF5, false));              // releases are never consumed
	CHECK(HasRecord("action:fire:2"));
	CHECK(!events.onKeyEvent(VkF6, true));               // "pass" sees the key and ignores it
	CHECK(HasRecord("action:pass:1"));
	CHECK(!events.onKeyEvent(VkF7, true));               // nothing bound
	g_down.insert(VkShift);                              // the modifier mask comes from the key-state symbol
	CHECK(!events.onKeyEvent(VkF5, true));
	s.Stop();
	CHECK(frontend::InputProvider::Instance() == nullptr);
}

void BindingsFile() {
	Session s("bindings_file", true);
	s.Attach();
	frontend::InputProvider* provider = frontend::InputProvider::Instance();
	CHECK(provider != nullptr);
	CHECK_EQ(provider->ActionCount(), size_t {2});
	CHECK(provider->SaveBindings());
	CHECK(fs::is_regular_file(s.root / L"config" / L"input-bindings.toml"));
}


using W = D2RL::Widgets::Result;

fake_game::Message NativeMessage(const char* target, const char* command, const char* text) {
	fake_game::Message message {};
	fake_game::CopyName(message.target, target);
	fake_game::CopyName(message.command, command);
	message.text    = text;
	message.hasText = text != nullptr ? 1 : 0;
	return message;
}

template <class T>
const T* QueryTable(const Session& s, uint32_t id) {
	const void* table = nullptr;
	CHECK(s.Query(id, 1, &table) == internal::compat::QueryResult::Success);
	return static_cast<const T*>(table);
}

void UiMissingSymbol(const char* service, uint32_t id, uint32_t otherId, std::vector<const char*> unbound, const char* first) {
	Session s(std::string(service) + "_missing_symbol", false, true);
	for (const char* symbol : unbound) {
		s.Unbind(symbol);
	}
	s.Attach();
	const void* table = &s;
	CHECK(s.Query(id, 1, &table) == internal::compat::QueryResult::Unavailable);
	CHECK(table == nullptr);
	CHECK(!s.Host().Tables().IsEnabled(id));
	CHECK(HasRecord("query:" + std::to_string(id) + ":" + std::to_string(ServiceQueryUnavailable)));
	for (const char* symbol : unbound) {
		CHECK_EQ(s.host.Count(symbol), size_t {symbol == first ? 1u : 0u});
	}
	CHECK(s.Query(otherId, 1, &table) == internal::compat::QueryResult::Success);
}

void PanelMissingSymbol() {
	UiMissingSymbol("panel", 4, 12, {"game.field.ui_message.text", "game.fn.controller_overlay_refresh"}, "game.fn.controller_overlay_refresh");
	CHECK(frontend::InputProvider::Instance() == nullptr);
}

void WidgetMissingSymbol() {
	UiMissingSymbol("widget", 12, 4, {"game.const.type_info_parent", "game.field.widget.input_text"}, "game.field.widget.input_text");
}

void UiNoSymbolTable() {
	Session s("ui_no_symbol_table", false, true);
	s.host.hasSymbols = false;
	s.Attach();
	const void* table = nullptr;
	CHECK(s.Query(4, 1, &table) == internal::compat::QueryResult::Unavailable);
	CHECK(s.Query(12, 1, &table) == internal::compat::QueryResult::Unavailable);
	CHECK(!s.Host().Tables().IsEnabled(4) && !s.Host().Tables().IsEnabled(12));
}

void UiFullResolver() {
	Session s("ui_full_resolver", false, true);
	s.Attach();
	const auto* panel  = QueryTable<D2RL::PanelService>(s, 4);
	const auto* widget = QueryTable<D2RL::WidgetService>(s, 12);
	CHECK(panel->serviceVersion == 1 && widget->serviceVersion == 1);
	const void* table = &s;
	CHECK(s.Query(4, 2, &table) == internal::compat::QueryResult::UnsupportedVersion);
	CHECK(table == nullptr);
	table = &s;
	CHECK(s.Query(12, 2, &table) == internal::compat::QueryResult::UnsupportedVersion);
	CHECK(s.Host().Tables().IsEnabled(4) && s.Host().Tables().IsEnabled(12));
	CHECK(HasRecord("query:4:" + std::to_string(ServiceQuerySuccess)));
	CHECK(HasRecord("query:12:" + std::to_string(ServiceQuerySuccess)));
	CHECK(HasRecord("panel:register:0"));
	CHECK_EQ(s.host.Count("game.var.root_ui"), size_t {0});
}

// bindPlayerPageGrid during load with no Inventory page registered: the page check answers, never the game.
void PanelBindNoPage() {
	Session s("panel_bind_no_page", false, true);
	s.Attach();
	const int index = openloader::test::FindRecord("panel:bind:");
	CHECK(index >= 0);
	const auto result = static_cast<D2RL::Panels::Result>(std::strtoul(openloader::test::Records()[static_cast<size_t>(index)].c_str() + std::strlen("panel:bind:"), nullptr, 10));
	std::printf("bindPlayerPageGrid without Inventory: %u\n", static_cast<uint32_t>(result));
	CHECK(result == D2RL::Panels::Result::Unavailable || result == D2RL::Panels::Result::NotFound);
	CHECK_EQ(fake_game::g_posted.count, 0);
}

void PanelFilter() {
	Session s("panel_filter", false, true);
	s.Attach();
	core::CoreEventHub& events = s.Host().Events();
	CHECK(HasRecord("panel:staged:1"));                   // opening a staged plugin panel is consumed
	auto open = NativeMessage("PanelManager", "OpenPanel", "fx.input/main");
	CHECK(!events.onUiMessage(&open));                    // active now: the game opens it
	auto toggle = NativeMessage("PanelManager", "TogglePanel", "fx.input/main");
	CHECK(!events.onUiMessage(&toggle));
	auto close = NativeMessage("PanelManager", "ClosePanel", "fx.input/main");
	CHECK(!events.onUiMessage(&close));
	auto unknown = NativeMessage("PanelManager", "OpenPanel", "other/panel");
	CHECK(!events.onUiMessage(&unknown));
	auto elsewhere = NativeMessage("Other", "OpenPanel", "fx.input/main");
	CHECK(!events.onUiMessage(&elsewhere));
	auto noText = NativeMessage("PanelManager", "OpenPanel", nullptr);
	CHECK(!events.onUiMessage(&noText));
	auto unterminated = NativeMessage("PanelManager", "OpenPanel", "fx.input/main");
	std::memset(unterminated.target, 'a', sizeof(unterminated.target));
	CHECK(!events.onUiMessage(&unterminated));
}

void PanelPresent() {
	Session s("panel_present", false, true);
	s.Attach();
	const auto* panel = QueryTable<D2RL::PanelService>(s, 4);
	const int   index = openloader::test::FindRecord("panel:handle:");
	CHECK(index >= 0);
	const auto handle = std::strtoull(openloader::test::Records()[static_cast<size_t>(index)].c_str() + std::strlen("panel:handle:"), nullptr, 10);
	CHECK(handle != 0);
	CHECK(panel->openPanel(s.PluginContext(), handle) == D2RL::Panels::Result::Success);
	CHECK(fake_game::g_posted.target == "PanelManager" && fake_game::g_posted.command == "OpenPanel");
	CHECK(fake_game::g_posted.text == "fx.input/main");
	CHECK_EQ(fake_game::g_released, 1);
	D2RL::Panels::PanelInfo info {D2RL::Panels::PanelInfoSize};
	CHECK(panel->getPanelInfo(s.PluginContext(), handle, &info) == D2RL::Panels::Result::Success);
	CHECK(info.presentationState == D2RL::Panels::PresentationState::Open);
}

void WidgetCalls() {
	Session s("widget_calls", false, true);
	s.Attach();
	const auto*                 widget = QueryTable<D2RL::WidgetService>(s, 12);
	const D2RL::PluginContext*  ctx    = s.PluginContext();
	D2RL::Widgets::WidgetHandle panel = 0, child = 0;
	CHECK(widget->findPanel(ctx, "TestPanel", &panel) == W::Busy);       // no thread captured yet
	fake_game::g_rootPointer = nullptr;
	s.Host().Events().onOverlayFrame();                                   // a frame without a root UI captures nothing
	CHECK(widget->findPanel(ctx, "TestPanel", &panel) == W::Busy);
	fake_game::g_rootPointer = &fake_game::g_root;
	s.Host().Events().onOverlayFrame();
	CHECK(widget->findPanel(ctx, "Missing", &panel) == W::NotFound);
	CHECK(widget->findPanel(ctx, "TestPanel", &panel) == W::Success && panel != 0);
	CHECK(widget->findWidget(ctx, panel, "Child", &child) == W::Success && child != 0);
	CHECK(widget->findWidget(ctx, panel, "Absent", &child) == W::NotFound);
	CHECK(widget->findWidget(ctx, panel, "Child", &child) == W::Success);

	CHECK(widget->setWidgetVisible(ctx, child, false) == W::Success);
	CHECK_EQ(fake_game::g_setVisible, 1);
	CHECK_EQ(int {fake_game::g_child.visible}, 0);
	CHECK(widget->setWidgetEnabled(ctx, child, true) == W::Success);
	CHECK_EQ(fake_game::g_setEnabled, 1);
	CHECK_EQ(int {fake_game::g_child.active}, 1);

	D2RL::Widgets::Rect rect {};
	CHECK(widget->getWidgetRect(ctx, child, &rect) == W::Success);
	CHECK(rect.x == 5 && rect.y == 6 && rect.width == 70 && rect.height == 80);

	char     text[16] {};
	uint32_t required = 0;
	CHECK(widget->getInputText(ctx, child, text, sizeof(text), &required) == W::Success);
	CHECK(std::strcmp(text, "hello") == 0 && required == 6);
	CHECK(widget->getInputText(ctx, panel, text, sizeof(text), &required) != W::Success);   // not an input box

	const D2RL::Widgets::UiAction action {D2RL::Widgets::UiActionSize, 0, "PanelManager", "OpenPanel", "fx.input/main"};
	CHECK(widget->dispatchUiAction(ctx, &action) == W::Success);
	CHECK(fake_game::g_posted.target == "PanelManager" && fake_game::g_posted.command == "OpenPanel");
	CHECK(fake_game::g_posted.hasText && fake_game::g_posted.text == "fx.input/main");
	CHECK_EQ(fake_game::g_released, 1);

	fake_game::g_vtable[2] = 0;
	CHECK(widget->setWidgetVisible(ctx, child, true) == W::Unavailable);   // an empty setter slot is the service's Unavailable
}

// The Panel game adapter against the fake game, without the plugin round trip.
void PanelBackend() {
	SymbolHost host;
	fake_game::Reset();
	fake_game::Bind(host.symbols);
	const core::GameSymbols symbols(host);
	std::string             missing;
	auto                    backend = core::CreatePanelBackend(symbols, missing);
	CHECK(backend.game && backend.messages && missing.empty());
	frontend::PanelGame& game = *backend.game;

	CHECK(game.HasRootUi());
	CHECK(game.FindPanel("Nothing") == std::nullopt);
	const auto state = game.FindPanel("TestPanel");
	CHECK(state && state->visible && state->active);
	CHECK(game.ResourceStatus("TestPanel") == 3);

	fake_game::g_overlay.refreshState = 0x12345678u;
	game.RefreshControllerOverlay();
	CHECK_EQ(fake_game::g_refreshes, 1);
	CHECK(fake_game::g_refreshWidget == &fake_game::g_overlay);
	CHECK_EQ(fake_game::g_refreshState, 0x12345678u);

	CHECK(game.SendPanelMessage(frontend::PanelOp::Toggle, "TestPanel").consumed);
	CHECK(fake_game::g_posted.command == "TogglePanel" && fake_game::g_posted.text == "TestPanel");

	const frontend::PanelPageGrid grid {fake_game::g_pageRecord, 2, 3};
	CHECK_EQ(game.FindBoundGrid("TestPanel", "Grid"), static_cast<const void*>(&fake_game::g_grid));
	CHECK_EQ(game.FindBoundGrid("TestPanel", "Child"), static_cast<const void*>(nullptr));   // a non-grid child
	CHECK_EQ(game.ApplyPlayerPageGrid("TestPanel", "Grid", grid), 0u);
	CHECK(fake_game::g_grid.columns == 2 && fake_game::g_grid.rows == 3);
	CHECK(fake_game::g_grid.width == 20 && fake_game::g_grid.height == 36);
	CHECK(fake_game::g_grid.pageIndex == 3 && fake_game::g_grid.pageKind == 7);
	CHECK_EQ(int {game.GridMode(&fake_game::g_grid)}, 6);
	CHECK_EQ(game.ApplyPlayerPageGrid("TestPanel", "Missing", grid), 5u);
	CHECK_EQ(game.ApplyPlayerPageGrid("Nothing", "Grid", grid), 5u);
	CHECK_EQ(game.ApplyPlayerPageGrid("TestPanel", "Grid", {fake_game::g_pageRecord, 0, 3}), 2u);
	fake_game::g_gridBroken = true;
	fake_game::g_grid.width = fake_game::g_grid.height = 0;
	CHECK_EQ(game.ApplyPlayerPageGrid("TestPanel", "Grid", grid), 3u);                       // the widget did not take the size
	fake_game::g_panel.active = 0;
	CHECK_EQ(game.FindBoundGrid("TestPanel", "Grid"), static_cast<const void*>(nullptr));    // a closed panel binds nothing

	Session s("panel_backend_resources", false, true);
	s.Attach();
	runtime::RuntimeServices* services = runtime::ActiveRuntimeServices();
	CHECK(services != nullptr);
	auto withResources = core::CreatePanelBackend(symbols, missing, &services->resource);
	CHECK(withResources.game && withResources.messages && missing.empty());
	CHECK_EQ(withResources.game->ResourceStatus("fx.input/missing"), 0u);

	const std::string                     payload = "{\"type\":\"Panel\"}";
	D2RL::Resources::RegistrationHandle   handle  = D2RL::Resources::InvalidHandle;
	const D2RL::Resources::ResourceRegistration sdReg {
		D2RL::Resources::ResourceRegistrationSize, 0, "data/global/ui/layouts/fx.input/alpha.json", payload.data(), payload.size()};
	CHECK(services->resource.Register(s.PluginContext(), &sdReg, &handle) == D2RL::Resources::Result::Success);
	const D2RL::Resources::ResourceRegistration hdReg {
		D2RL::Resources::ResourceRegistrationSize, 0, "data/global/ui/layouts/fx.input/betahd.json", payload.data(), payload.size()};
	CHECK(services->resource.Register(s.PluginContext(), &hdReg, &handle) == D2RL::Resources::Result::Success);
	const auto ownerUse = s.Host().CoreRef().Owners().Acquire(s.PluginContext(), core::AcquirePolicy::Active);
	CHECK(ownerUse && services->resource.PublishOwner(ownerUse.Snapshot().key));
	CHECK_EQ(withResources.game->ResourceStatus("fx.input/alpha"), 1u);
	CHECK_EQ(withResources.game->ResourceStatus("fx.input/beta"), 1u);
	CHECK_EQ(withResources.game->ResourceStatus("fx.input/missing"), 0u);
}

void CharSelectTabsHidden() {
	Session s("charselect_tabs_hidden", false, true);
	s.Attach();
	fake_game::g_charSelectPresent = true;

	s.Host().Events().onOverlayFrame();
	CHECK_EQ(int {fake_game::g_charSelectTabs.visible}, 0);
	CHECK_EQ(int {fake_game::g_charSelectTabs.active}, 0);
	CHECK_EQ(fake_game::g_setVisible, 1);
	CHECK_EQ(fake_game::g_setEnabled, 1);

	for (const fake_game::Widget* sibling : {&fake_game::g_charSelect, &fake_game::g_charSelectBg,
	                                         &fake_game::g_charSelectCover, &fake_game::g_charList,
	                                         &fake_game::g_createBtn, &fake_game::g_deleteBtn, &fake_game::g_convertBtn}) {
		CHECK_EQ(int {sibling->visible}, 1);
		CHECK_EQ(int {sibling->active}, 1);
	}

	// Already hidden and disabled: subsequent frames avoid redundant virtual calls.
	s.Host().Events().onOverlayFrame();
	CHECK_EQ(fake_game::g_setVisible, 1);
	CHECK_EQ(fake_game::g_setEnabled, 1);

	// Re-shown by game navigation: next frame hides and disables it again.
	fake_game::g_charSelectTabs.visible = 1;
	fake_game::g_charSelectTabs.active  = 1;
	s.Host().Events().onOverlayFrame();
	CHECK_EQ(int {fake_game::g_charSelectTabs.visible}, 0);
	CHECK_EQ(int {fake_game::g_charSelectTabs.active}, 0);
	CHECK_EQ(fake_game::g_setVisible, 2);
	CHECK_EQ(fake_game::g_setEnabled, 2);

	// Direct-child Tabs layout fallback.
	fake_game::g_charSelectDirectTabs   = true;
	fake_game::g_charSelectTabs.visible = 1;
	fake_game::g_charSelectTabs.active  = 1;
	s.Host().Events().onOverlayFrame();
	CHECK_EQ(int {fake_game::g_charSelectTabs.visible}, 0);
	CHECK_EQ(int {fake_game::g_charSelectTabs.active}, 0);
	CHECK_EQ(fake_game::g_setVisible, 3);
	CHECK_EQ(fake_game::g_setEnabled, 3);
}

void CharSelectTabsToggleOff() {
	Session s("charselect_tabs_toggle_off", false, true);
	{
		std::ofstream cfg(s.root / L"OpenLoader.toml", std::ios::trunc);
		cfg << "[ui]\nhide_charselect_online_tabs = false\n";
	}
	s.Attach();
	fake_game::g_charSelectPresent = true;

	s.Host().Events().onOverlayFrame();
	CHECK_EQ(int {fake_game::g_charSelectTabs.visible}, 1);
	CHECK_EQ(int {fake_game::g_charSelectTabs.active}, 1);
	CHECK_EQ(fake_game::g_setVisible, 0);
	CHECK_EQ(fake_game::g_setEnabled, 0);
}

void CharSelectTabsFaultLatch() {
	Session s("charselect_tabs_fault_latch", false, true);
	s.Attach();
	fake_game::g_charSelectPresent     = true;
	fake_game::g_charSelectTabs.vtable = reinterpret_cast<const uintptr_t*>(uintptr_t {0x1000});

	s.Host().Events().onOverlayFrame();
	CHECK_EQ(s.host.Count("tab hider faulted"), size_t {1});
	CHECK_EQ(fake_game::g_setVisible, 0);
	CHECK_EQ(fake_game::g_setEnabled, 0);

	// Latched off after the first fault: later frames do not touch Tabs or log again.
	fake_game::g_charSelectTabs.vtable = fake_game::g_vtable;
	s.Host().Events().onOverlayFrame();
	CHECK_EQ(s.host.Count("tab hider faulted"), size_t {1});
	CHECK_EQ(int {fake_game::g_charSelectTabs.visible}, 1);
	CHECK_EQ(int {fake_game::g_charSelectTabs.active}, 1);
	CHECK_EQ(fake_game::g_setVisible, 0);
	CHECK_EQ(fake_game::g_setEnabled, 0);
}

}

extern "C" __declspec(dllexport) int __cdecl D2RLTestUiProbe(const char* command, const char* text) {
	auto message = NativeMessage("PanelManager", command, text);
	return g_session->Host().Events().onUiMessage(&message) ? 1 : 0;
}

int main(int argc, char** argv) {
	openloader::test::DisableErrorDialogs();
	const std::map<std::string, void (*)()> scenarios {
		{"missing_symbol", MissingSymbol}, {"no_symbol_table", NoSymbolTable}, {"full_resolver", FullResolver},
		{"key_dispatch", KeyDispatch},     {"bindings_file", BindingsFile},
		{"panel_missing_symbol", PanelMissingSymbol}, {"widget_missing_symbol", WidgetMissingSymbol},
		{"ui_no_symbol_table", UiNoSymbolTable},     {"ui_full_resolver", UiFullResolver},
		{"panel_bind_no_page", PanelBindNoPage},     {"panel_filter", PanelFilter},
		{"panel_present", PanelPresent},             {"widget_calls", WidgetCalls},
		{"panel_backend", PanelBackend},             {"charselect_tabs_hidden", CharSelectTabsHidden},
		{"charselect_tabs_toggle_off", CharSelectTabsToggleOff},
		{"charselect_tabs_fault_latch", CharSelectTabsFaultLatch}};
	const auto scenario = argc > 1 ? scenarios.find(argv[1]) : scenarios.end();
	if (scenario == scenarios.end()) {
		std::fprintf(stderr, "usage: ol_family_ui_contract_tests <scenario>\n");
		return 2;
	}
	scenario->second();
	std::printf("scenario %s passed\n", argv[1]);
	return 0;
}
