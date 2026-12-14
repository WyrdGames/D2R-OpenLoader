// UI family contract tests: the real host against a fake symbol resolver. One scenario per run.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>

#include <compose.h>

#include <openloader/backup/backup_manager.h>
#include <openloader/core/core_event_hub.h>
#include <openloader/core/host_session.h>
#include <openloader/core/multiplayer_ui.h>
#include <openloader/core/multiplayer_ui_layout.h>
#include <openloader/core/native_ui_helpers.h>
#include <openloader/core/settings_ui.h>
#include <openloader/core/settings_ui_layout.h>
#include <openloader/core/tcpip_launch.h>
#include <openloader/frontend/input.h>
#include <openloader/runtime/runtime_services.h>

#include <D2RLPlugin/panels.h>
#include <D2RLPlugin/resources.h>
#include <D2RLPlugin/widgets.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <vector>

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

constexpr size_t   NameSize              = 0x80;
constexpr uint32_t InputSourceController = 1;
constexpr uint32_t CharRefKindList       = 1;

struct CharRef {
	uint32_t kind;
	uint32_t index;
};

struct FrontendSelection {
	uint8_t valid;
	CharRef ref;
};

struct FrontendCharacter {
	char     name[64];
	uint8_t  classId;
	uint8_t  level;
	uint16_t progressFlags;
	uint8_t  mode;
};

struct TabBarSelectCall {
	void*   tabBar    = nullptr;
	int32_t tabIndex  = -1;
	bool    playSound = false;
};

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
	uint8_t             disabled;
	uint8_t             textBoxPlaceholder;
	uint32_t            inputSource;
	uint8_t             navRightPanelBoundary;
	int                 setVisibleCalls;
	int                 setEnabledCalls;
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
Widget  g_onlineSettings {}, g_optionsTabs {}, g_actionButtonsTable {}, g_settingsBg {}, g_onlineOptions {};
Widget  g_olSettingsPanel {}, g_olTabsBar {};
Widget  g_olGeneralTab {}, g_olGameplayTab {}, g_olExtensionsTab {}, g_olBackupTab {}, g_olAboutTab {};
Widget  g_olGenOpenModsBtn {}, g_olGpGroundSockets {}, g_olExtOpenModPluginsBtn {}, g_olExtOpenGlobalPluginsBtn {};
Widget  g_olBkAutoEnabled {}, g_olAbGitHubBtn {};
Widget  g_olFooterBar {}, g_olAcceptBtn {}, g_olStatusBanner {};
Widget  g_mainMenu {}, g_quickPlayBtn {}, g_mainMenuDivider {}, g_secondaryCtxBtn {};
Widget  g_mpPanel {}, g_mpFrame {}, g_mpModeTabs {}, g_mpHostTab {}, g_mpJoinTab {};
Widget  g_mpJoinIdle {}, g_mpJoinConn {}, g_mpHostActionBtn {}, g_mpJoinActionBtn {};
Widget  g_mpStatusBanner {};
FrontendCharacter g_selectedChar {};
bool    g_charSelectPresent = false;
bool    g_charSelectDirectTabs = false;
bool    g_onlineSettingsPresent = false;
bool    g_olSettingsPanelPresent = false;
bool    g_mainMenuPresent = false;
bool    g_mpPanelPresent = false;
bool    g_selectedOfflineCharPresent = false;
Widget* g_rootPointer = &g_root;
Widget* g_panelChildren[2] {&g_child, &g_grid};
Widget* g_onlineSettingsChildren[4] {&g_optionsTabs, &g_actionButtonsTable, &g_settingsBg, &g_onlineOptions};
int32_t g_pageRecord[4] {};
uintptr_t g_vtable[4], g_gridVtable[1];
Posted  g_posted;
std::vector<Posted> g_postedHistory;
std::map<const void*, std::string> g_textBoxTexts;
std::vector<TabBarSelectCall> g_tabBarSelectCalls;
std::vector<void*>            g_panelFocusCalls;
std::vector<void*>            g_widgetFocusCalls;
int     g_setVisible = 0, g_setEnabled = 0, g_released = 0, g_refreshes = 0;
int     g_onlineSettingsFindChildCalls = 0;
bool    g_gridBroken = false;
void*    g_refreshWidget = nullptr;
uint32_t g_refreshState  = 0;

void SetVisible(void* widget, bool value) {
	auto* w    = static_cast<Widget*>(widget);
	w->visible = value;
	++w->setVisibleCalls;
	++g_setVisible;
}
void SetEnabled(void* widget, bool value) {
	auto* w   = static_cast<Widget*>(widget);
	w->active = value;
	++w->setEnabledCalls;
	++g_setEnabled;
}
void SetTextBoxText(void* textBox, const core::NativeUiStringView* view) {
	if (textBox != nullptr && view != nullptr) {
		g_textBoxTexts[textBox] = view->data != nullptr ? std::string(view->data, view->size) : std::string();
	}
}
void EnableButton(void* button) {
	if (button != nullptr) {
		static_cast<Widget*>(button)->disabled = 0;
	}
}
void DisableButton(void* button) {
	if (button != nullptr) {
		static_cast<Widget*>(button)->disabled = 1;
	}
}
void OL_CALL TabBarSelectTab(void* tabBar, int32_t tabIndex, bool playSound) {
	g_tabBarSelectCalls.push_back({tabBar, tabIndex, playSound});
}
void OL_CALL PanelFocus(void* panel) {
	g_panelFocusCalls.push_back(panel);
}
bool OL_CALL FocusableWidgetFocus(void* widget) {
	g_widgetFocusCalls.push_back(widget);
	return true;
}
void GetSelectedOfflineCharacter(void* selectionOut) {
	auto* sel  = static_cast<FrontendSelection*>(selectionOut);
	*sel       = {};
	sel->valid = g_selectedOfflineCharPresent ? 1 : 0;
	sel->ref   = {CharRefKindList, 0};
}
void* CharacterAtRef(const void*) {
	return g_selectedOfflineCharPresent ? &g_selectedChar : nullptr;
}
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
	if (g_onlineSettingsPresent && std::strcmp(name, "OnlineGameSettingsPanel") == 0) {
		return &g_onlineSettings;
	}
	if (g_olSettingsPanelPresent && std::strcmp(name, core::kSettingsPanelName) == 0) {
		return &g_olSettingsPanel;
	}
	if (g_mainMenuPresent && std::strcmp(name, "MainMenuPanel") == 0) {
		return &g_mainMenu;
	}
	if (g_mpPanelPresent && std::strcmp(name, core::kMultiplayerPanelName) == 0) {
		return &g_mpPanel;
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
	if (widget == &g_onlineSettings) {
		++g_onlineSettingsFindChildCalls;
		if (std::strcmp(name, "OptionsTabs") == 0) {
			return &g_optionsTabs;
		}
		if (std::strcmp(name, "ActionButtonsTable") == 0) {
			return &g_actionButtonsTable;
		}
		if (std::strcmp(name, "SettingsBackground") == 0) {
			return &g_settingsBg;
		}
		if (std::strcmp(name, "OnlineGameOptionsPanel") == 0) {
			return &g_onlineOptions;
		}
		return nullptr;
	}
	if (widget == &g_olSettingsPanel) {
		if (std::strcmp(name, "OlTabsBar") == 0) {
			return &g_olTabsBar;
		}
		if (std::strcmp(name, "GeneralTabContent") == 0) {
			return &g_olGeneralTab;
		}
		if (std::strcmp(name, "GameplayTabContent") == 0) {
			return &g_olGameplayTab;
		}
		if (std::strcmp(name, "ExtensionsTabContent") == 0) {
			return &g_olExtensionsTab;
		}
		if (std::strcmp(name, "BackupTabContent") == 0) {
			return &g_olBackupTab;
		}
		if (std::strcmp(name, "AboutTabContent") == 0) {
			return &g_olAboutTab;
		}
		if (std::strcmp(name, "OlFooterBar") == 0) {
			return &g_olFooterBar;
		}
		if (std::strcmp(name, "OlStatusBanner") == 0) {
			return &g_olStatusBanner;
		}
		return nullptr;
	}
	if (widget == &g_olGeneralTab) {
		if (std::strcmp(name, "GenOpenModsBtn") == 0) {
			return &g_olGenOpenModsBtn;
		}
		return nullptr;
	}
	if (widget == &g_olGameplayTab) {
		if (std::strcmp(name, "GpGroundSockets") == 0) {
			return &g_olGpGroundSockets;
		}
		return nullptr;
	}
	if (widget == &g_olExtensionsTab) {
		if (std::strcmp(name, "ExtOpenModPluginsBtn") == 0) {
			return &g_olExtOpenModPluginsBtn;
		}
		if (std::strcmp(name, "ExtOpenGlobalPluginsBtn") == 0) {
			return &g_olExtOpenGlobalPluginsBtn;
		}
		return nullptr;
	}
	if (widget == &g_olBackupTab) {
		if (std::strcmp(name, "BkAutoEnabled") == 0) {
			return &g_olBkAutoEnabled;
		}
		return nullptr;
	}
	if (widget == &g_olAboutTab) {
		if (std::strcmp(name, "AbGitHubBtn") == 0) {
			return &g_olAbGitHubBtn;
		}
		return nullptr;
	}
	if (widget == &g_olFooterBar) {
		if (std::strcmp(name, "OlAcceptButton") == 0) {
			return &g_olAcceptBtn;
		}
		return nullptr;
	}
	if (widget == &g_mainMenu) {
		if (std::strcmp(name, "QuickPlayButton") == 0) {
			return &g_quickPlayBtn;
		}
		if (std::strcmp(name, "Divider") == 0) {
			return &g_mainMenuDivider;
		}
		if (std::strcmp(name, "SecondaryContextButton") == 0) {
			return &g_secondaryCtxBtn;
		}
		return nullptr;
	}
	if (widget == &g_mpPanel) {
		if (std::strcmp(name, "Frame") == 0) {
			return &g_mpFrame;
		}
		return nullptr;
	}
	if (widget == &g_mpFrame) {
		if (std::strcmp(name, "MpModeTabs") == 0) {
			return &g_mpModeTabs;
		}
		if (std::strcmp(name, "HostTabContent") == 0) {
			return &g_mpHostTab;
		}
		if (std::strcmp(name, "JoinTabContent") == 0) {
			return &g_mpJoinTab;
		}
		if (std::strcmp(name, "MpStatusBanner") == 0) {
			return &g_mpStatusBanner;
		}
		return nullptr;
	}
	if (widget == &g_mpHostTab) {
		if (std::strcmp(name, "MpHostActionBtn") == 0) {
			return &g_mpHostActionBtn;
		}
		return nullptr;
	}
	if (widget == &g_mpJoinTab) {
		if (std::strcmp(name, "JoinIdleContent") == 0) {
			return &g_mpJoinIdle;
		}
		if (std::strcmp(name, "JoinConnectingContent") == 0) {
			return &g_mpJoinConn;
		}
		return nullptr;
	}
	if (widget == &g_mpJoinIdle) {
		if (std::strcmp(name, "MpJoinActionBtn") == 0) {
			return &g_mpJoinActionBtn;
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
	g_postedHistory.push_back(g_posted);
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
	g_onlineSettings = {};
	g_optionsTabs = {};
	g_actionButtonsTable = {};
	g_settingsBg = {};
	g_onlineOptions = {};
	g_olSettingsPanel = {};
	g_olTabsBar = {};
	g_olGeneralTab = {};
	g_olGameplayTab = {};
	g_olExtensionsTab = {};
	g_olBackupTab = {};
	g_olAboutTab = {};
	g_olGenOpenModsBtn = {};
	g_olGpGroundSockets = {};
	g_olExtOpenModPluginsBtn = {};
	g_olExtOpenGlobalPluginsBtn = {};
	g_olBkAutoEnabled = {};
	g_olAbGitHubBtn = {};
	g_olFooterBar = {};
	g_olAcceptBtn = {};
	g_olStatusBanner = {};
	g_mainMenu = {};
	g_quickPlayBtn = {};
	g_mainMenuDivider = {};
	g_secondaryCtxBtn = {};
	g_mpPanel = {};
	g_mpFrame = {};
	g_mpModeTabs = {};
	g_mpHostTab = {};
	g_mpJoinTab = {};
	g_mpJoinIdle = {};
	g_mpJoinConn = {};
	g_mpHostActionBtn = {};
	g_mpJoinActionBtn = {};
	g_mpStatusBanner = {};
	g_selectedChar = {};
	std::memcpy(g_selectedChar.name, "Hero", 5);
	g_selectedChar.classId = 1;
	g_selectedChar.level   = 42;
	g_selectedChar.mode    = 1;
	g_charSelectPresent = false;
	g_charSelectDirectTabs = false;
	g_onlineSettingsPresent = false;
	g_olSettingsPanelPresent = false;
	g_mainMenuPresent = false;
	g_mpPanelPresent = false;
	g_selectedOfflineCharPresent = false;
	g_textBoxTexts.clear();
	g_tabBarSelectCalls.clear();
	g_panelFocusCalls.clear();
	g_widgetFocusCalls.clear();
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
	g_onlineSettings.vtable     = g_vtable;
	g_onlineSettings.name       = "OnlineGameSettingsPanel";
	g_onlineSettings.children   = g_onlineSettingsChildren;
	g_onlineSettings.childCount = 4;
	g_onlineSettings.rect       = {0, 0, 1440, 1800};
	g_optionsTabs.vtable        = g_vtable;
	g_optionsTabs.name          = "OptionsTabs";
	g_optionsTabs.parent        = &g_onlineSettings;
	g_optionsTabs.rect          = {-700, 140, 1400, 90};
	g_optionsTabs.visible       = 1;
	g_optionsTabs.active        = 1;
	g_actionButtonsTable.vtable = g_vtable;
	g_actionButtonsTable.name   = "ActionButtonsTable";
	g_actionButtonsTable.parent = &g_onlineSettings;
	g_actionButtonsTable.visible = 1;
	g_actionButtonsTable.active  = 1;
	g_settingsBg.vtable         = g_vtable;
	g_settingsBg.name           = "SettingsBackground";
	g_settingsBg.parent         = &g_onlineSettings;
	g_settingsBg.rect           = {-720, 240, 1440, 1680};
	g_settingsBg.visible        = 1;
	g_settingsBg.active         = 1;
	g_onlineOptions.vtable      = g_vtable;
	g_onlineOptions.name        = "OnlineGameOptionsPanel";
	g_onlineOptions.parent      = &g_onlineSettings;
	g_onlineOptions.rect        = {-680, 270, 1360, 1560};
	g_onlineOptions.visible     = 1;
	g_onlineOptions.active      = 1;
	g_olSettingsPanel.vtable    = g_vtable;
	g_olSettingsPanel.name      = core::kSettingsPanelName;
	g_olTabsBar.vtable          = g_vtable;
	g_olTabsBar.parent          = &g_olSettingsPanel;
	g_olTabsBar.visible         = 1;
	g_olTabsBar.active          = 1;
	for (Widget* w : {&g_olGeneralTab, &g_olGameplayTab, &g_olExtensionsTab, &g_olBackupTab, &g_olAboutTab,
	                  &g_olFooterBar, &g_olStatusBanner}) {
		w->vtable = g_vtable;
		w->parent = &g_olSettingsPanel;
	}
	for (auto [w, parent] : std::initializer_list<std::pair<Widget*, Widget*>> {
		     {&g_olGenOpenModsBtn, &g_olGeneralTab},
		     {&g_olGpGroundSockets, &g_olGameplayTab},
		     {&g_olExtOpenModPluginsBtn, &g_olExtensionsTab},
		     {&g_olExtOpenGlobalPluginsBtn, &g_olExtensionsTab},
		     {&g_olBkAutoEnabled, &g_olBackupTab},
		     {&g_olAbGitHubBtn, &g_olAboutTab}}) {
		w->vtable  = g_vtable;
		w->parent  = parent;
		w->visible = 1;
		w->active  = 1;
	}
	g_olAcceptBtn.vtable = g_vtable;
	g_olAcceptBtn.parent = &g_olFooterBar;
	g_mainMenu.vtable    = g_vtable;
	g_mainMenu.name      = "MainMenuPanel";
	g_mainMenu.visible   = 1;
	g_mainMenu.active    = 1;
	g_quickPlayBtn.vtable                = g_vtable;
	g_quickPlayBtn.parent                = &g_mainMenu;
	g_quickPlayBtn.visible               = 1;
	g_quickPlayBtn.active                = 1;
	g_quickPlayBtn.rect                  = {-305, 1865, 300, 80};
	g_quickPlayBtn.navRightPanelBoundary = 1;
	g_mainMenuDivider.vtable             = g_vtable;
	g_mainMenuDivider.parent             = &g_mainMenu;
	g_secondaryCtxBtn.vtable             = g_vtable;
	g_secondaryCtxBtn.parent             = &g_mainMenu;
	g_secondaryCtxBtn.disabled           = 1;
	g_mpPanel.vtable                     = g_vtable;
	g_mpPanel.name                       = core::kMultiplayerPanelName;
	g_mpFrame.vtable                     = g_vtable;
	g_mpFrame.parent                     = &g_mpPanel;
	g_mpFrame.visible                    = 1;
	g_mpFrame.active                     = 1;
	g_mpModeTabs.vtable                  = g_vtable;
	g_mpModeTabs.parent                  = &g_mpFrame;
	g_mpModeTabs.visible                 = 1;
	g_mpModeTabs.active                  = 1;
	g_mpHostTab.vtable                   = g_vtable;
	g_mpHostTab.parent                   = &g_mpFrame;
	g_mpHostTab.visible                  = 1;
	g_mpHostTab.active                   = 1;
	g_mpJoinTab.vtable                   = g_vtable;
	g_mpJoinTab.parent                   = &g_mpFrame;
	g_mpStatusBanner.vtable              = g_vtable;
	g_mpStatusBanner.parent              = &g_mpFrame;
	g_mpJoinIdle.vtable                  = g_vtable;
	g_mpJoinIdle.parent                  = &g_mpJoinTab;
	g_mpJoinIdle.visible                 = 1;
	g_mpJoinIdle.active                  = 1;
	g_mpJoinConn.vtable                  = g_vtable;
	g_mpJoinConn.parent                  = &g_mpJoinTab;
	g_mpHostActionBtn.vtable             = g_vtable;
	g_mpHostActionBtn.parent             = &g_mpHostTab;
	g_mpHostActionBtn.visible            = 1;
	g_mpHostActionBtn.active             = 1;
	g_mpJoinActionBtn.vtable             = g_vtable;
	g_mpJoinActionBtn.parent             = &g_mpJoinIdle;
	g_mpJoinActionBtn.visible            = 1;
	g_mpJoinActionBtn.active             = 1;
	g_pageRecord[0]     = 7;
	g_pageRecord[2]     = 3;
	g_posted            = {};
	g_postedHistory.clear();
	g_setVisible = g_setEnabled = g_released = g_refreshes = 0;
	g_onlineSettingsFindChildCalls = 0;
	g_gridBroken = false;
	g_refreshWidget = nullptr;
	g_refreshState  = 0;
}

void Bind(std::map<std::string, uint64_t>& symbols) {
	const auto address = [](auto* function) { return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(function)); };
	symbols["game.var.root_ui"]                       = address(&g_rootPointer);
	symbols["game.fn.ui_find_panel"]                  = address(&FindPanel);
	symbols["game.fn.widget_find_child"]              = address(&FindChild);
	symbols["game.fn.textbox_set_text"]               = address(&SetTextBoxText);
	symbols["game.fn.button_widget_enable"]           = address(&EnableButton);
	symbols["game.fn.button_widget_disable"]          = address(&DisableButton);
	symbols["game.fn.panel_focus"]                    = address(&PanelFocus);
	symbols["game.fn.focusable_widget_focus"]         = address(&FocusableWidgetFocus);
	symbols["game.fn.tab_bar_select_tab"]             = address(&TabBarSelectTab);
	symbols["game.fn.frontend_get_selected"]          = address(&GetSelectedOfflineCharacter);
	symbols["game.fn.frontend_character_at"]          = address(&CharacterAtRef);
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
	symbols["game.field.button_widget.text_box"]      = offsetof(Widget, textBoxPlaceholder);
	symbols["game.field.button_widget.disabled"]      = offsetof(Widget, disabled);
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
	symbols["game.field.root_ui.input_source"]        = offsetof(Widget, inputSource);
	symbols["game.const.input_source_controller"]     = InputSourceController;
	symbols["game.field.focusable_widget.nav_right_panel_boundary"] = offsetof(Widget, navRightPanelBoundary);
	symbols["game.field.frontend_selection.valid"]    = offsetof(FrontendSelection, valid);
	symbols["game.field.frontend_selection.ref"]      = offsetof(FrontendSelection, ref);
	symbols["game.field.char_ref.kind"]               = offsetof(CharRef, kind);
	symbols["game.field.frontend_character.name"]     = offsetof(FrontendCharacter, name);
	symbols["game.field.frontend_character.class"]    = offsetof(FrontendCharacter, classId);
	symbols["game.field.frontend_character.level"]    = offsetof(FrontendCharacter, level);
	symbols["game.field.frontend_character.progress_flags"] = offsetof(FrontendCharacter, progressFlags);
	symbols["game.field.frontend_character.mode"]     = offsetof(FrontendCharacter, mode);
	symbols["game.const.char_ref_size"]               = sizeof(CharRef);
	symbols["game.const.char_ref_kind_list"]          = CharRefKindList;
	symbols["game.const.progress_difficulty_mask"]    = 0xFFu;
	symbols["game.const.progress_difficulty_choice_classic"] = 4u;
	symbols["game.const.progress_difficulty_choice_other"]   = 5u;
	symbols["game.const.frontend_mode_classic"]       = 0u;
}

}

namespace fake_imgui {

using core::settings_ui::UiColor32;
using core::settings_ui::UiVec2;
using core::settings_ui::UiVec4;

struct ImGuiContext {
	UiVec2  displaySize {1920.0f, 1080.0f};
	uint8_t wantCaptureMouse    = 0;
	uint8_t wantCaptureKeyboard = 0;
};

ImGuiContext             g_context {};
void*                    g_contextPtr = &g_context;
int                      g_drawList   = 0;
std::vector<std::string> g_begunWindows;
std::vector<std::string> g_seenButtons;
std::string              g_currentWindow;
std::string              g_pendingClickLabel;
std::string              g_pendingClickWindow;
int                      g_clickedCount = 0;

void ClearFrame() {
	g_begunWindows.clear();
	g_seenButtons.clear();
	g_currentWindow.clear();
	g_clickedCount = 0;
}

void Reset() {
	g_context    = {};
	g_contextPtr = &g_context;
	g_pendingClickLabel.clear();
	g_pendingClickWindow.clear();
	ClearFrame();
}

bool MatchesPendingClick(const char* label) {
	if (label == nullptr || g_pendingClickLabel.empty()) {
		return false;
	}
	if (!g_pendingClickWindow.empty() && g_currentWindow != g_pendingClickWindow) {
		return false;
	}
	const std::string_view full(label);
	std::string_view       display = full;
	if (const size_t hash = display.find("##"); hash != std::string_view::npos) {
		display = display.substr(0, hash);
	}
	if (display.size() >= 2 && display.substr(display.size() - 2) == " *") {
		display.remove_suffix(2);
	}
	if (full == g_pendingClickLabel || core::settings_ui::EqualsIgnoreAsciiCase(display, g_pendingClickLabel)) {
		g_pendingClickLabel.clear();
		g_pendingClickWindow.clear();
		++g_clickedCount;
		return true;
	}
	return false;
}

bool Begin(const char* name, bool*, int) {
	g_currentWindow = name != nullptr ? name : "";
	g_begunWindows.push_back(g_currentWindow);
	return true;
}
void End() { g_currentWindow.clear(); }
void SetNextWindowPos(const UiVec2*, int, const UiVec2*) {}
void SetNextWindowSize(const UiVec2*, int) {}
bool BeginChild(const char*, const UiVec2*, bool, int) { return true; }
void EndChild() {}
void Dummy(const UiVec2*) {}
void SetCursorPos(const UiVec2*) {}
UiVec2* GetCursorScreenPos(UiVec2* out) {
	if (out != nullptr) {
		*out = {0.0f, 0.0f};
	}
	return out;
}
UiVec2* GetContentRegionAvail(UiVec2* out) {
	if (out != nullptr) {
		*out = {800.0f, 600.0f};
	}
	return out;
}
void SameLine(float, float) {}
void Separator() {}
void PushItemWidth(float) {}
void PopItemWidth() {}
void PushIdInt(int) {}
void PopId() {}
void PushStyleColorU32(int, UiColor32) {}
void PushStyleColorVec4(int, const UiVec4*) {}
void PopStyleColor(int) {}
void PushStyleVarFloat(int, float) {}
void PushStyleVarVec2(int, const UiVec2*) {}
void PopStyleVar(int) {}
bool Button(const char* label) {
	if (label != nullptr) {
		g_seenButtons.emplace_back(label);
	}
	return MatchesPendingClick(label);
}
bool Checkbox(const char*, bool*) { return false; }
bool SliderInt(const char*, int*, int, int, const char*) { return false; }
bool Selectable(const char* label, bool, int, const UiVec2*) {
	if (label != nullptr) {
		g_seenButtons.emplace_back(label);
	}
	return MatchesPendingClick(label);
}
bool InvisibleButton(const char* strId, const UiVec2*) { return MatchesPendingClick(strId); }
bool CollapsingHeader(const char*, int) { return false; }
bool IsItemHovered(int) { return false; }
void BeginTooltip() {}
void EndTooltip() {}
void Text(const char*, ...) {}
void TextWrapped(const char*, ...) {}
void TextColored(const UiVec4*, const char*, ...) {}
UiVec2* CalcTextSize(UiVec2* out, const char* begin, const char* end, bool, float) {
	if (out != nullptr) {
		size_t len = 0;
		if (begin != nullptr) {
			len = end != nullptr && end >= begin ? static_cast<size_t>(end - begin) : std::strlen(begin);
		}
		*out = {static_cast<float>(len) * 8.0f, 16.0f};
	}
	return out;
}
void* GetWindowDrawList() { return &g_drawList; }
void AddLine(void*, const UiVec2*, const UiVec2*, UiColor32, float) {}
void AddRect(void*, const UiVec2*, const UiVec2*, UiColor32, float, int, float) {}
void AddRectFilled(void*, const UiVec2*, const UiVec2*, UiColor32, float, int) {}
void AddText(void*, const void*, float, const UiVec2*, UiColor32, const char*, const char*, float, const void*) {}
void AddCircle(void*, const UiVec2*, float, UiColor32, int, float) {}
void AddCircleFilled(void*, const UiVec2*, float, UiColor32, int) {}

void Bind(std::map<std::string, uint64_t>& symbols) {
	const auto address = [](auto* fn) { return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(fn)); };
	symbols["game.var.imgui_context"]                       = address(&g_contextPtr);
	symbols["game.field.imgui_context.display_size"]        = offsetof(ImGuiContext, displaySize);
	symbols["game.field.imgui_context.want_capture_mouse"]  = offsetof(ImGuiContext, wantCaptureMouse);
	symbols["game.field.imgui_context.want_capture_keyboard"] = offsetof(ImGuiContext, wantCaptureKeyboard);
	symbols["game.fn.imgui_begin"]                          = address(&Begin);
	symbols["game.fn.imgui_end"]                            = address(&End);
	symbols["game.fn.imgui_set_next_window_pos"]            = address(&SetNextWindowPos);
	symbols["game.fn.imgui_set_next_window_size"]           = address(&SetNextWindowSize);
	symbols["game.fn.imgui_begin_child"]                    = address(&BeginChild);
	symbols["game.fn.imgui_end_child"]                      = address(&EndChild);
	symbols["game.fn.imgui_dummy"]                          = address(&Dummy);
	symbols["game.fn.imgui_set_cursor_pos"]                 = address(&SetCursorPos);
	symbols["game.fn.imgui_get_cursor_screen_pos"]          = address(&GetCursorScreenPos);
	symbols["game.fn.imgui_get_content_region_avail"]       = address(&GetContentRegionAvail);
	symbols["game.fn.imgui_same_line"]                      = address(&SameLine);
	symbols["game.fn.imgui_separator"]                      = address(&Separator);
	symbols["game.fn.imgui_push_item_width"]                = address(&PushItemWidth);
	symbols["game.fn.imgui_pop_item_width"]                 = address(&PopItemWidth);
	symbols["game.fn.imgui_push_id_int"]                    = address(&PushIdInt);
	symbols["game.fn.imgui_pop_id"]                         = address(&PopId);
	symbols["game.fn.imgui_push_style_color_u32"]           = address(&PushStyleColorU32);
	symbols["game.fn.imgui_push_style_color_vec4"]          = address(&PushStyleColorVec4);
	symbols["game.fn.imgui_pop_style_color"]                = address(&PopStyleColor);
	symbols["game.fn.imgui_push_style_var_float"]           = address(&PushStyleVarFloat);
	symbols["game.fn.imgui_push_style_var_vec2"]            = address(&PushStyleVarVec2);
	symbols["game.fn.imgui_pop_style_var"]                  = address(&PopStyleVar);
	symbols["game.fn.imgui_button"]                         = address(&Button);
	symbols["game.fn.imgui_checkbox"]                       = address(&Checkbox);
	symbols["game.fn.imgui_slider_int"]                     = address(&SliderInt);
	symbols["game.fn.imgui_selectable"]                     = address(&Selectable);
	symbols["game.fn.imgui_invisible_button"]               = address(&InvisibleButton);
	symbols["game.fn.imgui_collapsing_header"]              = address(&CollapsingHeader);
	symbols["game.fn.imgui_is_item_hovered"]                = address(&IsItemHovered);
	symbols["game.fn.imgui_begin_tooltip"]                  = address(&BeginTooltip);
	symbols["game.fn.imgui_end_tooltip"]                    = address(&EndTooltip);
	symbols["game.fn.imgui_text"]                           = address(&Text);
	symbols["game.fn.imgui_text_wrapped"]                   = address(&TextWrapped);
	symbols["game.fn.imgui_text_colored"]                   = address(&TextColored);
	symbols["game.fn.imgui_calc_text_size"]                 = address(&CalcTextSize);
	symbols["game.fn.imgui_get_window_draw_list"]           = address(&GetWindowDrawList);
	symbols["game.fn.imgui_draw_list_add_line"]             = address(&AddLine);
	symbols["game.fn.imgui_draw_list_add_rect"]             = address(&AddRect);
	symbols["game.fn.imgui_draw_list_add_rect_filled"]      = address(&AddRectFilled);
	symbols["game.fn.imgui_draw_list_add_text"]             = address(&AddText);
	symbols["game.fn.imgui_draw_list_add_circle"]           = address(&AddCircle);
	symbols["game.fn.imgui_draw_list_add_circle_filled"]    = address(&AddCircleFilled);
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

struct SessionOptions {
	bool bindKeyState = false;
	bool bindUi       = false;
	bool bindImGui    = false;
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

	Session(const std::string& name, SessionOptions options) {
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
		if (options.bindKeyState) {
			host.symbols[KeyStateSymbol] = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&FakeKeyState));
		}
		if (options.bindUi) {
			fake_game::Bind(host.symbols);
		}
		if (options.bindImGui) {
			fake_imgui::Bind(host.symbols);
		}
		g_down.clear();
		fake_game::Reset();
		fake_imgui::Reset();
		openloader::test::ClearRecords();
	}
	Session(const std::string& name, bool bindKeyState, bool bindUi = false, bool bindImGui = false)
		: Session(name, SessionOptions {bindKeyState, bindUi, bindImGui}) {}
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

	void UiFrame(uint64_t i) {
		for (auto* sink : hub.sinks) {
			sink->onUiFrame(i);
		}
	}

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

std::string ReadVirtualLayout(const Session& s, const char* path) {
	size_t layoutSize = 0;
	CHECK_EQ(s.Host().readPluginResource(path, nullptr, 0, &layoutSize),
	         static_cast<int32_t>(OL_ERR_BUFFER_TOO_SMALL));
	CHECK(layoutSize > 0);
	std::string layoutJson(layoutSize, '\0');
	size_t      bytesRead = 0;
	CHECK_EQ(s.Host().readPluginResource(path, layoutJson.data(), layoutJson.size(), &bytesRead),
	         static_cast<int32_t>(OL_OK));
	CHECK_EQ(bytesRead, layoutSize);
	return layoutJson;
}

void VerifyMultiplayerUiSync(Session& s, uint64_t nextFrame) {
	fake_game::g_tabBarSelectCalls.clear();
	fake_game::g_panelFocusCalls.clear();
	fake_game::g_widgetFocusCalls.clear();

	fake_game::g_mainMenuPresent             = true;
	fake_game::g_selectedOfflineCharPresent  = true;
	fake_game::g_quickPlayBtn.navRightPanelBoundary = 1;

	s.UiFrame(nextFrame++);
	CHECK_EQ(int {fake_game::g_secondaryCtxBtn.visible}, 1);
	CHECK_EQ(int {fake_game::g_secondaryCtxBtn.active}, 1);
	CHECK_EQ(int {fake_game::g_secondaryCtxBtn.disabled}, 0);
	CHECK_EQ(int {fake_game::g_quickPlayBtn.navRightPanelBoundary}, 0);
	CHECK_EQ(fake_game::g_textBoxTexts[&fake_game::g_secondaryCtxBtn.textBoxPlaceholder], std::string("MULTIPLAYER"));

	auto toLobby = NativeMessage("FrontEndNavigation", "ToLobby", nullptr);
	CHECK(s.Host().Events().onUiMessage(&toLobby));
	s.UiFrame(nextFrame++);
	CHECK(fake_game::g_posted.target == "PanelManager");
	CHECK(fake_game::g_posted.command == "OpenPanel");
	CHECK(fake_game::g_posted.hasText && fake_game::g_posted.text == core::kMultiplayerPanelName);
	CHECK(core::multiplayer_ui::IsMultiplayerUiOpen());

	fake_game::g_mpPanelPresent  = true;
	fake_game::g_mpPanel.visible = 1;
	fake_game::g_mpPanel.active  = 1;
	s.UiFrame(nextFrame++);
	CHECK_EQ(fake_game::g_tabBarSelectCalls.size(), size_t {1});
	CHECK(fake_game::g_tabBarSelectCalls.back().tabBar == &fake_game::g_mpModeTabs);
	CHECK_EQ(fake_game::g_tabBarSelectCalls.back().tabIndex, 0);
	CHECK(!fake_game::g_tabBarSelectCalls.back().playSound);
	CHECK_EQ(int {fake_game::g_mpHostTab.visible}, 1);
	CHECK_EQ(int {fake_game::g_mpJoinTab.visible}, 0);
	CHECK_EQ(fake_game::g_panelFocusCalls.size(), size_t {1});
	CHECK(fake_game::g_panelFocusCalls.back() == &fake_game::g_mpPanel);
	CHECK_EQ(fake_game::g_widgetFocusCalls.size(), size_t {1});
	CHECK(fake_game::g_widgetFocusCalls.back() == &fake_game::g_mpHostActionBtn);

	auto toJoin = NativeMessage("PanelManager", "OpenPanel", "OLMultiplayer:TabJoin");
	CHECK(s.Host().Events().onUiMessage(&toJoin));
	s.UiFrame(nextFrame++);
	CHECK_EQ(fake_game::g_tabBarSelectCalls.size(), size_t {2});
	CHECK(fake_game::g_tabBarSelectCalls.back().tabBar == &fake_game::g_mpModeTabs);
	CHECK_EQ(fake_game::g_tabBarSelectCalls.back().tabIndex, 1);
	CHECK(!fake_game::g_tabBarSelectCalls.back().playSound);
	CHECK_EQ(int {fake_game::g_mpHostTab.visible}, 0);
	CHECK_EQ(int {fake_game::g_mpJoinTab.visible}, 1);
	CHECK_EQ(fake_game::g_panelFocusCalls.size(), size_t {2});
	CHECK(fake_game::g_panelFocusCalls.back() == &fake_game::g_mpPanel);
	CHECK_EQ(fake_game::g_widgetFocusCalls.size(), size_t {2});
	CHECK(fake_game::g_widgetFocusCalls.back() == &fake_game::g_mpJoinActionBtn);

	auto toHost = NativeMessage("PanelManager", "OpenPanel", "OLMultiplayer:TabHost");
	CHECK(s.Host().Events().onUiMessage(&toHost));
	s.UiFrame(nextFrame++);
	CHECK_EQ(fake_game::g_tabBarSelectCalls.size(), size_t {3});
	CHECK(fake_game::g_tabBarSelectCalls.back().tabBar == &fake_game::g_mpModeTabs);
	CHECK_EQ(fake_game::g_tabBarSelectCalls.back().tabIndex, 0);
	CHECK(!fake_game::g_tabBarSelectCalls.back().playSound);
	CHECK_EQ(int {fake_game::g_mpHostTab.visible}, 1);
	CHECK_EQ(int {fake_game::g_mpJoinTab.visible}, 0);
	CHECK_EQ(fake_game::g_panelFocusCalls.size(), size_t {3});
	CHECK(fake_game::g_panelFocusCalls.back() == &fake_game::g_mpPanel);
	CHECK_EQ(fake_game::g_widgetFocusCalls.size(), size_t {3});
	CHECK(fake_game::g_widgetFocusCalls.back() == &fake_game::g_mpHostActionBtn);

	auto closeMp = NativeMessage("OpenLoaderMultiplayer", "Close", nullptr);
	CHECK(s.Host().Events().onUiMessage(&closeMp));
	CHECK(!core::multiplayer_ui::IsMultiplayerUiOpen());
	fake_game::g_mpPanel.visible = 0;
	fake_game::g_mpPanel.active  = 0;

	auto toggleMpBtn = NativeMessage("OpenLoaderSettings", "Toggle_ShowMpBtn", nullptr);
	auto applyCfg    = NativeMessage("OpenLoaderSettings", "Action_Apply", nullptr);
	CHECK(s.Host().Events().onUiMessage(&toggleMpBtn));
	CHECK(s.Host().Events().onUiMessage(&applyCfg));
	s.UiFrame(nextFrame++);
	CHECK_EQ(int {fake_game::g_secondaryCtxBtn.visible}, 0);
	CHECK_EQ(int {fake_game::g_secondaryCtxBtn.active}, 0);
	CHECK_EQ(int {fake_game::g_quickPlayBtn.navRightPanelBoundary}, 1);

	CHECK(s.Host().Events().onUiMessage(&toggleMpBtn));
	CHECK(s.Host().Events().onUiMessage(&applyCfg));
	s.UiFrame(nextFrame++);
	CHECK_EQ(int {fake_game::g_secondaryCtxBtn.visible}, 1);
	CHECK_EQ(int {fake_game::g_secondaryCtxBtn.active}, 1);
	CHECK_EQ(int {fake_game::g_quickPlayBtn.navRightPanelBoundary}, 0);

	s.Stop();
	CHECK_EQ(int {fake_game::g_secondaryCtxBtn.visible}, 0);
	CHECK_EQ(int {fake_game::g_quickPlayBtn.navRightPanelBoundary}, 1);
}

void SettingsUiGearOpensGameCreation() {
	Session s("settings_ui_gear_opens_game_creation", SessionOptions {.bindUi = true, .bindImGui = false});
	s.Attach();

	const std::string settingsPcJson = ReadVirtualLayout(s, core::kSettingsPanelVirtualPath);
	CHECK(settingsPcJson.find(core::kSettingsPanelName) != std::string::npos);
	CHECK(settingsPcJson.find("OlTabsBar") != std::string::npos);

	const std::string settingsControllerJson = ReadVirtualLayout(s, core::kSettingsPanelControllerVirtualPath);
	CHECK(settingsControllerJson.find(core::kSettingsPanelName) != std::string::npos);
	CHECK(settingsControllerJson.find("OlTabsBar") != std::string::npos);
	CHECK(settingsControllerJson.find("tabLeftIndicatorPosition") != std::string::npos);

	const std::string mpPcJson = ReadVirtualLayout(s, core::kMultiplayerPanelVirtualPath);
	CHECK(mpPcJson.find(core::kMultiplayerPanelName) != std::string::npos);
	CHECK(mpPcJson.find("MpModeTabs") != std::string::npos);

	const std::string mpControllerJson = ReadVirtualLayout(s, core::kMultiplayerPanelControllerVirtualPath);
	CHECK(mpControllerJson.find(core::kMultiplayerPanelName) != std::string::npos);
	CHECK(mpControllerJson.find("MpModeTabs") != std::string::npos);
	CHECK(mpControllerJson.find("MainPanelBG_Options") != std::string::npos);

	fake_game::g_charSelectPresent      = true;
	fake_game::g_onlineSettingsPresent  = true;
	fake_game::g_olSettingsPanelPresent = true;

	s.UiFrame(1);
	CHECK_EQ(fake_game::g_posted.count, 0);
	CHECK(fake_game::g_tabBarSelectCalls.empty());
	CHECK(fake_game::g_panelFocusCalls.empty());
	CHECK(fake_game::g_widgetFocusCalls.empty());
	CHECK_EQ(int {fake_game::g_optionsTabs.visible}, 1);
	CHECK_EQ(int {fake_game::g_optionsTabs.active}, 1);
	CHECK_EQ(int {fake_game::g_actionButtonsTable.visible}, 1);
	CHECK_EQ(int {fake_game::g_onlineOptions.visible}, 1);
	CHECK_EQ(int {fake_game::g_onlineOptions.active}, 1);

	fake_game::g_onlineSettings.visible = 1;
	fake_game::g_onlineSettings.active  = 1;
	s.UiFrame(2);
	CHECK_EQ(fake_game::g_posted.count, 1);
	CHECK(fake_game::g_posted.target == "PanelManager");
	CHECK(fake_game::g_posted.command == "OpenPanel");
	CHECK(fake_game::g_posted.hasText && fake_game::g_posted.text == core::kSettingsPanelName);

	fake_game::g_olSettingsPanel.visible = 1;
	fake_game::g_olSettingsPanel.active  = 1;
	s.UiFrame(3);
	CHECK_EQ(int {fake_game::g_optionsTabs.visible}, 0);
	CHECK_EQ(int {fake_game::g_optionsTabs.active}, 0);
	CHECK_EQ(int {fake_game::g_actionButtonsTable.visible}, 1);
	CHECK_EQ(int {fake_game::g_actionButtonsTable.active}, 1);
	CHECK_EQ(int {fake_game::g_onlineOptions.visible}, 1);
	CHECK_EQ(int {fake_game::g_onlineOptions.active}, 1);
	CHECK_EQ(fake_game::g_tabBarSelectCalls.size(), size_t {1});
	CHECK(fake_game::g_tabBarSelectCalls.back().tabBar == &fake_game::g_olTabsBar);
	CHECK_EQ(fake_game::g_tabBarSelectCalls.back().tabIndex, 0);
	CHECK(!fake_game::g_tabBarSelectCalls.back().playSound);
	CHECK_EQ(fake_game::g_panelFocusCalls.size(), size_t {1});
	CHECK(fake_game::g_panelFocusCalls.back() == &fake_game::g_onlineOptions);
	CHECK(fake_game::g_widgetFocusCalls.empty());
	CHECK_EQ(int {fake_game::g_olGeneralTab.visible}, 0);
	CHECK_EQ(int {fake_game::g_olFooterBar.visible}, 0);

	fake_game::g_onlineSettings.visible = 0;
	fake_game::g_onlineSettings.active  = 0;
	s.UiFrame(4);
	CHECK_EQ(fake_game::g_posted.count, 2);
	CHECK(fake_game::g_posted.target == "PanelManager");
	CHECK(fake_game::g_posted.command == "ClosePanel");
	CHECK(fake_game::g_posted.hasText && fake_game::g_posted.text == core::kSettingsPanelName);
	CHECK_EQ(int {fake_game::g_optionsTabs.visible}, 1);
	CHECK_EQ(int {fake_game::g_optionsTabs.active}, 1);
	CHECK_EQ(int {fake_game::g_actionButtonsTable.visible}, 1);
	CHECK_EQ(int {fake_game::g_actionButtonsTable.active}, 1);
	CHECK_EQ(int {fake_game::g_onlineOptions.visible}, 1);
	CHECK_EQ(int {fake_game::g_onlineOptions.active}, 1);

	fake_game::g_olSettingsPanel.visible = 0;
	fake_game::g_olSettingsPanel.active  = 0;
	VerifyMultiplayerUiSync(s, 5);
}

void SettingsUiTabSwitchHidesAndRestoresNative() {
	Session s("settings_ui_tab_switch_hides_and_restores_native", SessionOptions {.bindUi = true, .bindImGui = false});
	s.Attach();
	fake_game::g_charSelectPresent       = true;
	fake_game::g_onlineSettingsPresent   = true;
	fake_game::g_olSettingsPanelPresent  = true;
	fake_game::g_onlineSettings.visible  = 1;
	fake_game::g_onlineSettings.active   = 1;
	fake_game::g_olSettingsPanel.visible = 1;
	fake_game::g_olSettingsPanel.active  = 1;

	auto acceptChanges   = NativeMessage("OptionsPanelMessage", "AcceptChanges", nullptr);
	auto resetToDefaults = NativeMessage("OptionsPanelMessage", "ResetToDefaults", nullptr);

	s.UiFrame(1);
	CHECK_EQ(int {fake_game::g_optionsTabs.visible}, 0);
	CHECK_EQ(int {fake_game::g_actionButtonsTable.visible}, 1);
	CHECK_EQ(int {fake_game::g_onlineOptions.visible}, 1);
	CHECK_EQ(int {fake_game::g_onlineOptions.active}, 1);
	CHECK_EQ(fake_game::g_tabBarSelectCalls.size(), size_t {1});
	CHECK(fake_game::g_tabBarSelectCalls.back().tabBar == &fake_game::g_olTabsBar);
	CHECK_EQ(fake_game::g_tabBarSelectCalls.back().tabIndex, 0);
	CHECK(!fake_game::g_tabBarSelectCalls.back().playSound);
	CHECK_EQ(fake_game::g_panelFocusCalls.size(), size_t {1});
	CHECK(fake_game::g_panelFocusCalls.back() == &fake_game::g_onlineOptions);
	CHECK(fake_game::g_widgetFocusCalls.empty());
	CHECK_EQ(int {fake_game::g_olGeneralTab.visible}, 0);
	CHECK_EQ(int {fake_game::g_olFooterBar.visible}, 0);
	CHECK(!s.Host().Events().onUiMessage(&acceptChanges));
	CHECK(!s.Host().Events().onUiMessage(&resetToDefaults));

	auto toGeneral = NativeMessage("OpenLoaderSettings", "Tab1", nullptr);
	CHECK(s.Host().Events().onUiMessage(&toGeneral));
	s.UiFrame(2);
	CHECK_EQ(int {fake_game::g_optionsTabs.visible}, 0);
	CHECK_EQ(int {fake_game::g_actionButtonsTable.visible}, 0);
	CHECK_EQ(int {fake_game::g_actionButtonsTable.active}, 0);
	CHECK_EQ(int {fake_game::g_onlineOptions.visible}, 0);
	CHECK_EQ(int {fake_game::g_onlineOptions.active}, 0);
	CHECK_EQ(fake_game::g_tabBarSelectCalls.size(), size_t {2});
	CHECK(fake_game::g_tabBarSelectCalls.back().tabBar == &fake_game::g_olTabsBar);
	CHECK_EQ(fake_game::g_tabBarSelectCalls.back().tabIndex, 1);
	CHECK(!fake_game::g_tabBarSelectCalls.back().playSound);
	CHECK_EQ(fake_game::g_panelFocusCalls.size(), size_t {2});
	CHECK(fake_game::g_panelFocusCalls.back() == &fake_game::g_olSettingsPanel);
	CHECK_EQ(fake_game::g_widgetFocusCalls.size(), size_t {1});
	CHECK(fake_game::g_widgetFocusCalls.back() == &fake_game::g_olGenOpenModsBtn);
	CHECK_EQ(int {fake_game::g_olGeneralTab.visible}, 1);
	CHECK_EQ(int {fake_game::g_olFooterBar.visible}, 1);
	CHECK_EQ(int {fake_game::g_olAcceptBtn.disabled}, 1);

	fake_game::g_root.inputSource = fake_game::InputSourceController;
	s.UiFrame(3);
	CHECK_EQ(fake_game::g_panelFocusCalls.size(), size_t {3});
	CHECK(fake_game::g_panelFocusCalls.back() == &fake_game::g_olSettingsPanel);
	CHECK_EQ(fake_game::g_widgetFocusCalls.size(), size_t {2});
	CHECK(fake_game::g_widgetFocusCalls.back() == &fake_game::g_olGenOpenModsBtn);

	auto toggleNoDialogs = NativeMessage("OpenLoaderSettings", "Toggle_NoDialogs", nullptr);
	CHECK(s.Host().Events().onUiMessage(&toggleNoDialogs));
	s.UiFrame(4);
	CHECK_EQ(int {fake_game::g_olAcceptBtn.disabled}, 0);
	CHECK(s.Host().Events().onUiMessage(&resetToDefaults));
	s.UiFrame(5);
	CHECK_EQ(int {fake_game::g_olAcceptBtn.disabled}, 1);
	CHECK(s.Host().Events().onUiMessage(&toggleNoDialogs));
	s.UiFrame(6);
	CHECK_EQ(int {fake_game::g_olAcceptBtn.disabled}, 0);
	CHECK(s.Host().Events().onUiMessage(&acceptChanges));
	s.UiFrame(7);
	CHECK_EQ(int {fake_game::g_olAcceptBtn.disabled}, 1);

	auto toGameCreation = NativeMessage("OpenLoaderSettings", "Tab", "0");
	CHECK(s.Host().Events().onUiMessage(&toGameCreation));
	s.UiFrame(8);
	CHECK_EQ(int {fake_game::g_optionsTabs.visible}, 0);
	CHECK_EQ(int {fake_game::g_actionButtonsTable.visible}, 1);
	CHECK_EQ(int {fake_game::g_actionButtonsTable.active}, 1);
	CHECK_EQ(int {fake_game::g_onlineOptions.visible}, 1);
	CHECK_EQ(int {fake_game::g_onlineOptions.active}, 1);
	CHECK_EQ(fake_game::g_tabBarSelectCalls.size(), size_t {3});
	CHECK(fake_game::g_tabBarSelectCalls.back().tabBar == &fake_game::g_olTabsBar);
	CHECK_EQ(fake_game::g_tabBarSelectCalls.back().tabIndex, 0);
	CHECK(!fake_game::g_tabBarSelectCalls.back().playSound);
	CHECK_EQ(fake_game::g_panelFocusCalls.size(), size_t {4});
	CHECK(fake_game::g_panelFocusCalls.back() == &fake_game::g_onlineOptions);
	CHECK_EQ(fake_game::g_widgetFocusCalls.size(), size_t {2});
	CHECK_EQ(int {fake_game::g_olGeneralTab.visible}, 0);
	CHECK_EQ(int {fake_game::g_olFooterBar.visible}, 0);
	CHECK(!s.Host().Events().onUiMessage(&acceptChanges));
	CHECK(!s.Host().Events().onUiMessage(&resetToDefaults));

	uint64_t frame = 9;
	for (int tab = 1; tab <= 5; ++tab) {
		const std::string tabArg   = std::to_string(tab);
		auto              toTabMsg = NativeMessage("OpenLoaderSettings", "Tab", tabArg.c_str());
		const size_t      prevTabs = fake_game::g_tabBarSelectCalls.size();
		const size_t      prevPF   = fake_game::g_panelFocusCalls.size();
		const size_t      prevWF   = fake_game::g_widgetFocusCalls.size();
		CHECK(s.Host().Events().onUiMessage(&toTabMsg));
		s.UiFrame(frame++);
		CHECK_EQ(fake_game::g_tabBarSelectCalls.size(), prevTabs + 1u);
		CHECK(fake_game::g_tabBarSelectCalls.back().tabBar == &fake_game::g_olTabsBar);
		CHECK_EQ(fake_game::g_tabBarSelectCalls.back().tabIndex, tab);
		CHECK(!fake_game::g_tabBarSelectCalls.back().playSound);
		CHECK_EQ(fake_game::g_panelFocusCalls.size(), prevPF + 1u);
		CHECK(fake_game::g_panelFocusCalls.back() == &fake_game::g_olSettingsPanel);
		CHECK_EQ(fake_game::g_widgetFocusCalls.size(), prevWF + 1u);
		const void* expectedFocus = nullptr;
		switch (tab) {
		case 1: expectedFocus = &fake_game::g_olGenOpenModsBtn; break;
		case 2: expectedFocus = &fake_game::g_olGpGroundSockets; break;
		case 3:
			expectedFocus = fake_game::g_olExtOpenModPluginsBtn.visible
			                    ? static_cast<const void*>(&fake_game::g_olExtOpenModPluginsBtn)
			                    : static_cast<const void*>(&fake_game::g_olExtOpenGlobalPluginsBtn);
			break;
		case 4: expectedFocus = &fake_game::g_olBkAutoEnabled; break;
		case 5: expectedFocus = &fake_game::g_olAbGitHubBtn; break;
		}
		CHECK(fake_game::g_widgetFocusCalls.back() == expectedFocus);
		CHECK(s.Host().Events().onUiMessage(&acceptChanges));
		CHECK(s.Host().Events().onUiMessage(&resetToDefaults));
	}

	fake_game::g_onlineSettings.visible = 0;
	fake_game::g_onlineSettings.active  = 0;
	s.UiFrame(frame++);
	CHECK(fake_game::g_posted.target == "PanelManager");
	CHECK(fake_game::g_posted.command == "ClosePanel");
	CHECK(fake_game::g_posted.hasText && fake_game::g_posted.text == core::kSettingsPanelName);
	CHECK_EQ(int {fake_game::g_onlineOptions.visible}, 1);
	CHECK_EQ(int {fake_game::g_onlineOptions.active}, 1);
	CHECK_EQ(int {fake_game::g_actionButtonsTable.visible}, 1);
	CHECK_EQ(int {fake_game::g_actionButtonsTable.active}, 1);
	CHECK_EQ(int {fake_game::g_optionsTabs.visible}, 1);
	CHECK_EQ(int {fake_game::g_optionsTabs.active}, 1);
}

void SettingsUiF10CharSelectToggle() {
	Session s("settings_ui_f10_charselect_toggle", SessionOptions {.bindUi = true, .bindImGui = false});
	s.Attach();
	fake_game::g_charSelectPresent      = true;
	fake_game::g_onlineSettingsPresent  = true;
	fake_game::g_olSettingsPanelPresent = true;

	CHECK(s.Host().Events().onKeyEvent(VK_F10, true));
	s.UiFrame(1);
	CHECK_EQ(fake_game::g_posted.count, 1);
	CHECK(fake_game::g_posted.target == "PanelManager");
	CHECK(fake_game::g_posted.command == "OpenPanel");
	CHECK(fake_game::g_posted.hasText && fake_game::g_posted.text == "OnlineGameSettingsPanel");

	fake_game::g_onlineSettings.visible = 1;
	fake_game::g_onlineSettings.active  = 1;
	s.UiFrame(2);
	CHECK_EQ(fake_game::g_posted.count, 2);
	CHECK(fake_game::g_posted.target == "PanelManager");
	CHECK(fake_game::g_posted.command == "OpenPanel");
	CHECK(fake_game::g_posted.hasText && fake_game::g_posted.text == core::kSettingsPanelName);

	fake_game::g_olSettingsPanel.visible = 1;
	fake_game::g_olSettingsPanel.active  = 1;
	s.UiFrame(3);
	CHECK_EQ(int {fake_game::g_optionsTabs.visible}, 0);
	CHECK_EQ(int {fake_game::g_optionsTabs.active}, 0);
	CHECK_EQ(int {fake_game::g_actionButtonsTable.visible}, 0);
	CHECK_EQ(int {fake_game::g_actionButtonsTable.active}, 0);
	CHECK_EQ(int {fake_game::g_onlineOptions.visible}, 0);
	CHECK_EQ(int {fake_game::g_onlineOptions.active}, 0);
	CHECK_EQ(fake_game::g_tabBarSelectCalls.size(), size_t {1});
	CHECK(fake_game::g_tabBarSelectCalls.back().tabBar == &fake_game::g_olTabsBar);
	CHECK_EQ(fake_game::g_tabBarSelectCalls.back().tabIndex, 1);
	CHECK(!fake_game::g_tabBarSelectCalls.back().playSound);
	CHECK_EQ(fake_game::g_panelFocusCalls.size(), size_t {1});
	CHECK(fake_game::g_panelFocusCalls.back() == &fake_game::g_olSettingsPanel);
	CHECK_EQ(fake_game::g_widgetFocusCalls.size(), size_t {1});
	CHECK(fake_game::g_widgetFocusCalls.back() == &fake_game::g_olGenOpenModsBtn);
	CHECK_EQ(int {fake_game::g_olGeneralTab.visible}, 1);
	CHECK_EQ(int {fake_game::g_olFooterBar.visible}, 1);

	CHECK(s.Host().Events().onKeyEvent(VK_F10, true));
	s.UiFrame(4);
	CHECK_EQ(fake_game::g_posted.count, 3);
	CHECK(fake_game::g_posted.target == "PanelManager");
	CHECK(fake_game::g_posted.command == "ClosePanel");
	CHECK(fake_game::g_posted.hasText && fake_game::g_posted.text == "OnlineGameSettingsPanel");

	fake_game::g_onlineSettings.visible = 0;
	fake_game::g_onlineSettings.active  = 0;
	s.UiFrame(5);
	CHECK_EQ(fake_game::g_posted.count, 4);
	CHECK(fake_game::g_posted.target == "PanelManager");
	CHECK(fake_game::g_posted.command == "ClosePanel");
	CHECK(fake_game::g_posted.hasText && fake_game::g_posted.text == core::kSettingsPanelName);
	CHECK_EQ(int {fake_game::g_optionsTabs.visible}, 1);
	CHECK_EQ(int {fake_game::g_actionButtonsTable.visible}, 1);
	CHECK_EQ(int {fake_game::g_onlineOptions.visible}, 1);

	fake_game::g_olSettingsPanel.visible = 0;
	fake_game::g_olSettingsPanel.active  = 0;

	s.hub.gameCreate(1);
	CHECK(!s.Host().Events().onKeyEvent(VK_F10, true));
	s.UiFrame(6);
	CHECK_EQ(fake_game::g_posted.count, 4);
}

void SettingsUiNativeFaultLatch() {
	Session s("settings_ui_native_fault_latch", SessionOptions {.bindUi = true, .bindImGui = false});
	s.Attach();
	fake_game::g_charSelectPresent       = true;
	fake_game::g_onlineSettingsPresent   = true;
	fake_game::g_olSettingsPanelPresent  = true;
	fake_game::g_onlineSettings.visible  = 1;
	fake_game::g_onlineSettings.active   = 1;
	fake_game::g_olSettingsPanel.visible = 1;
	fake_game::g_olSettingsPanel.active  = 1;
	fake_game::g_optionsTabs.vtable      = reinterpret_cast<const uintptr_t*>(uintptr_t {0x1000});

	s.UiFrame(1);
	CHECK_EQ(s.host.Count("native widget access faulted"), size_t {1});
	CHECK_EQ(fake_game::g_optionsTabs.setVisibleCalls, 0);
	CHECK_EQ(fake_game::g_optionsTabs.setEnabledCalls, 0);
	CHECK_EQ(int {fake_game::g_optionsTabs.visible}, 1);
	CHECK_EQ(int {fake_game::g_optionsTabs.active}, 1);

	// Restore valid vtable and cycle panel visibility: latched fault must stop all subsequent native widget calls.
	fake_game::g_optionsTabs.vtable           = fake_game::g_vtable;
	fake_game::g_onlineSettingsFindChildCalls = 0;
	fake_game::g_onlineSettings.visible       = 0;
	fake_game::g_onlineSettings.active        = 0;
	s.UiFrame(2);

	fake_game::g_onlineSettings.visible = 1;
	fake_game::g_onlineSettings.active  = 1;
	s.UiFrame(3);
	CHECK_EQ(s.host.Count("native widget access faulted"), size_t {1});
	CHECK_EQ(fake_game::g_onlineSettingsFindChildCalls, 0);
	CHECK_EQ(fake_game::g_optionsTabs.setVisibleCalls, 0);
	CHECK_EQ(fake_game::g_optionsTabs.setEnabledCalls, 0);
	CHECK_EQ(fake_game::g_onlineOptions.setVisibleCalls, 0);
	CHECK_EQ(fake_game::g_onlineOptions.setEnabledCalls, 0);
	CHECK_EQ(int {fake_game::g_optionsTabs.visible}, 1);
	CHECK_EQ(int {fake_game::g_optionsTabs.active}, 1);

	auto toGeneral = NativeMessage("OpenLoaderSettings", "Tab", "1");
	CHECK(!s.Host().Events().onUiMessage(&toGeneral));
}

struct GuardedTextBuffer {
	void* region = nullptr;
	char* text   = nullptr;

	GuardedTextBuffer(size_t count, char fill) {
		SYSTEM_INFO info {};
		GetSystemInfo(&info);
		const size_t pageSize = static_cast<size_t>(info.dwPageSize);
		CHECK(pageSize >= count && count > 0);
		region = VirtualAlloc(nullptr, pageSize * 2u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
		CHECK(region != nullptr);
		auto* base       = static_cast<char*>(region);
		DWORD oldProtect = 0;
		CHECK(VirtualProtect(base + pageSize, pageSize, PAGE_NOACCESS, &oldProtect) != 0);
		text = base + pageSize - count;
		std::memset(text, fill, count);
	}

	GuardedTextBuffer(const GuardedTextBuffer&)            = delete;
	GuardedTextBuffer& operator=(const GuardedTextBuffer&) = delete;

	~GuardedTextBuffer() {
		if (region != nullptr) {
			VirtualFree(region, 0, MEM_RELEASE);
		}
	}
};

void UiMessageNonMatchingSkipsBogusText() {
	Session s("ui_message_non_matching_skips_bogus_text", SessionOptions {.bindUi = true, .bindImGui = false});
	s.Attach();
	core::CoreEventHub& events    = s.Host().Events();
	const auto*         bogusText = reinterpret_cast<const char*>(uintptr_t {0x189a});

	auto other = NativeMessage("SomeOtherPanel", "Tick", bogusText);
	CHECK(!events.onUiMessage(&other));
	auto closePanel = NativeMessage("PanelManager", "ClosePanel", bogusText);
	CHECK(!events.onUiMessage(&closePanel));
	auto toLobby = NativeMessage("FrontEndNavigation", "ToLobby", bogusText);
	CHECK(!events.onUiMessage(&toLobby));

	fake_game::g_charSelectPresent = true;
	CHECK(events.onUiMessage(&toLobby));
	fake_game::g_charSelectPresent = false;

	CHECK_EQ(s.host.Count("native widget access faulted"), size_t {0});
	CHECK_EQ(s.host.Count("message filter faulted"), size_t {0});

	auto settingsMsg = NativeMessage("OpenLoaderSettings", "Tab", "1");
	CHECK(events.onUiMessage(&settingsMsg));
	auto multiplayerMsg = NativeMessage("OpenLoaderMultiplayer", "Tab", "Join");
	CHECK(events.onUiMessage(&multiplayerMsg));

	const auto owner = s.Host().CoreRef().Owners().Find(s.PluginContext());
	CHECK(owner.has_value());
	CHECK(s.Host().CoreRef().Owners().QuiescePublished(owner->key));
	auto inactiveOpen = NativeMessage("PanelManager", "OpenPanel", "fx.input/main");
	CHECK(events.onUiMessage(&inactiveOpen));
}

void UiMessageBoundedTextRead() {
	GuardedTextBuffer guarded(core::kNativeUiMaxMessageTextLength, 'A');
	const std::string expectedGuarded(core::kNativeUiMaxMessageTextLength, 'A');

	{
		SymbolHost host;
		fake_game::Reset();
		fake_game::Bind(host.symbols);
		const core::GameSymbols symbols(host);
		std::string             missing;
		auto                    backend = core::CreatePanelBackend(symbols, missing);
		CHECK(backend.game && backend.messages && missing.empty());

		auto            guardedMsg = NativeMessage("PanelManager", "OpenPanel", guarded.text);
		core::UiMessage decoded {};
		CHECK(backend.messages->Read(&guardedMsg, decoded));
		CHECK(decoded.target == "PanelManager" && decoded.command == "OpenPanel");
		CHECK(decoded.text.has_value());
		CHECK_EQ(decoded.text->size(), core::kNativeUiMaxMessageTextLength);
		CHECK(*decoded.text == expectedGuarded);

		const std::string longBuf(core::kNativeUiMaxMessageTextLength + 176u, 'B');
		auto              longMsg = NativeMessage("PanelManager", "OpenPanel", longBuf.c_str());
		core::UiMessage   longDecoded {};
		const auto        needText = [](std::string_view target, std::string_view command) noexcept {
			return target == "PanelManager" && command == "OpenPanel";
		};
		CHECK(backend.messages->Read(&longMsg, longDecoded, needText));
		CHECK(longDecoded.text.has_value());
		CHECK_EQ(longDecoded.text->size(), core::kNativeUiMaxMessageTextLength);
		CHECK(*longDecoded.text == std::string(core::kNativeUiMaxMessageTextLength, 'B'));
	}

	Session s("ui_message_bounded_text_read", SessionOptions {.bindUi = true, .bindImGui = false});
	s.Attach();
	core::CoreEventHub& events     = s.Host().Events();
	auto                guardedMsg = NativeMessage("PanelManager", "OpenPanel", guarded.text);
	CHECK(!events.onUiMessage(&guardedMsg));
	CHECK_EQ(s.host.Count("native widget access faulted"), size_t {0});
	CHECK_EQ(s.host.Count("message filter faulted"), size_t {0});

	auto settingsMsg = NativeMessage("OpenLoaderSettings", "Tab", "1");
	CHECK(events.onUiMessage(&settingsMsg));
	auto multiplayerMsg = NativeMessage("OpenLoaderMultiplayer", "Tab", "Join");
	CHECK(events.onUiMessage(&multiplayerMsg));

	const auto owner = s.Host().CoreRef().Owners().Find(s.PluginContext());
	CHECK(owner.has_value());
	CHECK(s.Host().CoreRef().Owners().QuiescePublished(owner->key));
	auto inactiveOpen = NativeMessage("PanelManager", "OpenPanel", "fx.input/main");
	CHECK(events.onUiMessage(&inactiveOpen));
}

void UiMessageReaderSehFaultLatch() {
	{
		SymbolHost host;
		fake_game::Reset();
		fake_game::Bind(host.symbols);
		const core::GameSymbols symbols(host);
		std::string             missing;
		auto                    backend = core::CreatePanelBackend(symbols, missing);
		CHECK(backend.game && backend.messages && missing.empty());

		auto            valid = NativeMessage("PanelManager", "OpenPanel", "fx.input/main");
		core::UiMessage decoded {};
		CHECK(backend.messages->Read(&valid, decoded));
		CHECK(decoded.target == "PanelManager" && decoded.command == "OpenPanel");
		CHECK(decoded.text.has_value() && *decoded.text == "fx.input/main");

#if defined(_MSC_VER)
		auto            bogus = NativeMessage("PanelManager", "OpenPanel", reinterpret_cast<const char*>(uintptr_t {0x189a}));
		core::UiMessage faulted {};
		CHECK(!backend.messages->Read(&bogus, faulted));

		core::UiMessage afterFault {};
		CHECK(!backend.messages->Read(&valid, afterFault));
#endif
	}

	Session s("ui_message_reader_seh_fault_latch", SessionOptions {.bindUi = true, .bindImGui = false});
	s.Attach();
	const auto owner = s.Host().CoreRef().Owners().Find(s.PluginContext());
	CHECK(owner.has_value());
	CHECK(s.Host().CoreRef().Owners().QuiescePublished(owner->key));

	core::CoreEventHub& events    = s.Host().Events();
	auto                validOpen = NativeMessage("PanelManager", "OpenPanel", "fx.input/main");
	CHECK(events.onUiMessage(&validOpen));

#if defined(_MSC_VER)
	auto bogusOpen = NativeMessage("PanelManager", "OpenPanel", reinterpret_cast<const char*>(uintptr_t {0x189a}));
	CHECK(!events.onUiMessage(&bogusOpen));
	CHECK(!events.onUiMessage(&validOpen));
	CHECK_EQ(s.host.Count("native widget access faulted"), size_t {1});
	CHECK_EQ(s.host.Count("message filter faulted"), size_t {1});
	CHECK(!events.onUiMessage(&bogusOpen));
	CHECK_EQ(s.host.Count("native widget access faulted"), size_t {1});
	CHECK_EQ(s.host.Count("message filter faulted"), size_t {1});
#endif
}

std::string       g_fakeActiveSaveDir;
std::atomic<bool> g_fakeSavesIdle {true};

const char* FakeActiveSaveDirectory() {
	return g_fakeActiveSaveDir.c_str();
}

bool FakeAreSavesIdle() noexcept {
	return g_fakeSavesIdle.load(std::memory_order_acquire);
}

void WriteLe16(std::vector<uint8_t>& buf, size_t offset, uint16_t value) {
	buf[offset]     = static_cast<uint8_t>(value & 0xFFu);
	buf[offset + 1] = static_cast<uint8_t>((value >> 8) & 0xFFu);
}

void WriteLe32(std::vector<uint8_t>& buf, size_t offset, uint32_t value) {
	buf[offset]     = static_cast<uint8_t>(value & 0xFFu);
	buf[offset + 1] = static_cast<uint8_t>((value >> 8) & 0xFFu);
	buf[offset + 2] = static_cast<uint8_t>((value >> 16) & 0xFFu);
	buf[offset + 3] = static_cast<uint8_t>((value >> 24) & 0xFFu);
}

std::vector<uint8_t> BuildValidD2s(uint32_t version, uint8_t payloadTag, size_t size = 0x200) {
	std::vector<uint8_t> buf(size, payloadTag);
	WriteLe32(buf, 0x00, 0xAA55AA55u);
	WriteLe32(buf, 0x04, version);
	WriteLe32(buf, 0x08, static_cast<uint32_t>(size));
	WriteLe32(buf, 0x0C, 0u);
	const uint32_t checksum = backup::ComputeD2sChecksum(buf.data(), buf.size());
	WriteLe32(buf, 0x0C, checksum);
	return buf;
}

std::vector<uint8_t> BuildValidStash(uint32_t version, uint8_t payloadTag, size_t size = 0x80) {
	std::vector<uint8_t> buf(size, payloadTag);
	WriteLe32(buf, 0x00, 0xAA55AA55u);
	WriteLe32(buf, 0x04, 1u);
	WriteLe32(buf, 0x08, version);
	WriteLe32(buf, 0x0C, 50000u);
	WriteLe16(buf, 0x10, static_cast<uint16_t>(size));
	buf[0x14] = 1u;
	return buf;
}

void WriteBinaryFile(const fs::path& path, const std::vector<uint8_t>& bytes) {
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	CHECK(static_cast<bool>(out));
	if (!bytes.empty()) {
		out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
	}
	CHECK(static_cast<bool>(out));
}

std::vector<uint8_t> ReadBinaryFile(const fs::path& path) {
	std::ifstream in(path, std::ios::binary | std::ios::ate);
	CHECK(static_cast<bool>(in));
	const std::streampos endPos = in.tellg();
	CHECK(endPos >= 0);
	const auto           size = static_cast<size_t>(endPos);
	std::vector<uint8_t> buf(size);
	in.seekg(0, std::ios::beg);
	if (size > 0) {
		in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(size));
	}
	CHECK(static_cast<bool>(in));
	return buf;
}

void WriteBackupConfig(const fs::path& tomlPath, bool enabled, uint32_t maxBackups, bool includeSharedStashes) {
	std::ofstream cfg(tomlPath, std::ios::trunc);
	CHECK(static_cast<bool>(cfg));
	cfg << "[backup]\n"
	    << "enabled = " << (enabled ? "true" : "false") << "\n"
	    << "max_backups = " << maxBackups << "\n"
	    << "include_shared_stashes = " << (includeSharedStashes ? "true" : "false") << "\n";
	CHECK(static_cast<bool>(cfg));
}

void BindAutoBackupSymbols(Session& s, const fs::path& saveDir, bool initialIdle) {
	g_fakeActiveSaveDir = core::Narrow(saveDir.wstring());
	g_fakeSavesIdle.store(initialIdle, std::memory_order_release);
	s.host.symbols["core.fn.active_save_directory"] =
		static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&FakeActiveSaveDirectory));
	s.host.symbols["compat.fn.are_saves_idle"] =
		static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&FakeAreSavesIdle));
}

void SettingsUiAutoBackupWaitsForFrontendAndSavesIdle() {
	Session s("settings_ui_auto_backup_idle", SessionOptions {.bindUi = true, .bindImGui = false});
	const fs::path saveDir = s.root / L"saves";
	fs::create_directories(saveDir);
	WriteBackupConfig(s.root / L"OpenLoader.toml", true, 2u, true);

	const auto preFlushD2s    = BuildValidD2s(0x63u, 0x11u);
	const auto preFlushStash  = BuildValidStash(0x63u, 0x22u);
	const auto postFlushD2s   = BuildValidD2s(0x63u, 0x33u);
	const auto postFlushStash = BuildValidStash(0x63u, 0x44u);
	CHECK(backup::ValidateD2sBuffer(preFlushD2s.data(), preFlushD2s.size()));
	CHECK(backup::ValidateStashStreamBuffer(preFlushStash.data(), preFlushStash.size(), true));
	CHECK(backup::ValidateD2sBuffer(postFlushD2s.data(), postFlushD2s.size()));
	CHECK(backup::ValidateStashStreamBuffer(postFlushStash.data(), postFlushStash.size(), true));
	WriteBinaryFile(saveDir / L"Hero.d2s", preFlushD2s);
	WriteBinaryFile(saveDir / L"SharedStashSoftCoreV2.d2i", preFlushStash);
	BindAutoBackupSymbols(s, saveDir, false);
	s.Attach();

	const backup::BackupManager mgr(saveDir);
	s.hub.gameCreate(1);
	s.hub.gameDestroy(1);
	CHECK(mgr.ListSnapshots(backup::BackupTargetKind::Character, "Hero").empty());
	CHECK(mgr.ListSnapshots(backup::BackupTargetKind::SharedStash, "SharedStashSoftCoreV2").empty());
	CHECK_EQ(s.host.Count("[backup] Auto-backup complete:"), size_t {0});

	WriteBinaryFile(saveDir / L"Hero.d2s", postFlushD2s);
	WriteBinaryFile(saveDir / L"SharedStashSoftCoreV2.d2i", postFlushStash);

	fake_game::g_charSelectPresent = false;
	g_fakeSavesIdle.store(true, std::memory_order_release);
	s.UiFrame(1);
	CHECK(mgr.ListSnapshots(backup::BackupTargetKind::Character, "Hero").empty());
	CHECK(mgr.ListSnapshots(backup::BackupTargetKind::SharedStash, "SharedStashSoftCoreV2").empty());

	g_fakeSavesIdle.store(false, std::memory_order_release);
	fake_game::g_charSelectPresent = true;
	s.UiFrame(2);
	CHECK(mgr.ListSnapshots(backup::BackupTargetKind::Character, "Hero").empty());
	CHECK(mgr.ListSnapshots(backup::BackupTargetKind::SharedStash, "SharedStashSoftCoreV2").empty());

	g_fakeSavesIdle.store(true, std::memory_order_release);
	s.UiFrame(3);
	const auto charSnaps  = mgr.ListSnapshots(backup::BackupTargetKind::Character, "Hero");
	const auto stashSnaps = mgr.ListSnapshots(backup::BackupTargetKind::SharedStash, "SharedStashSoftCoreV2");
	CHECK_EQ(charSnaps.size(), size_t {1});
	CHECK_EQ(stashSnaps.size(), size_t {1});
	if (!charSnaps.empty()) {
		CHECK(ReadBinaryFile(charSnaps.front().snapshotDir / L"Hero.d2s") == postFlushD2s);
	}
	if (!stashSnaps.empty()) {
		CHECK(ReadBinaryFile(stashSnaps.front().snapshotDir / L"SharedStashSoftCoreV2.d2i") == postFlushStash);
	}
	const std::string expectedLog =
		"[backup] Auto-backup complete: characters=1 shared_stashes=1 skipped_unchanged=0 pruned=0 total_bytes="
		+ std::to_string(postFlushD2s.size() + postFlushStash.size());
	CHECK_EQ(s.host.Count(expectedLog), size_t {1});

	WriteBinaryFile(saveDir / L"Hero.d2s", BuildValidD2s(0x63u, 0x55u));
	s.UiFrame(4);
	CHECK_EQ(mgr.ListSnapshots(backup::BackupTargetKind::Character, "Hero").size(), size_t {1});
	CHECK_EQ(mgr.ListSnapshots(backup::BackupTargetKind::SharedStash, "SharedStashSoftCoreV2").size(), size_t {1});
	CHECK_EQ(s.host.Count("[backup] Auto-backup complete:"), size_t {1});
}

void SettingsUiAutoBackupShutdownDrainAndReenterCancel() {
	{
		Session s("settings_ui_auto_backup_reenter_cancel", SessionOptions {.bindUi = true, .bindImGui = false});
		const fs::path saveDir = s.root / L"saves";
		fs::create_directories(saveDir);
		WriteBackupConfig(s.root / L"OpenLoader.toml", true, 2u, true);
		WriteBinaryFile(saveDir / L"Hero.d2s", BuildValidD2s(0x63u, 0x11u));
		WriteBinaryFile(saveDir / L"SharedStashSoftCoreV2.d2i", BuildValidStash(0x63u, 0x22u));
		BindAutoBackupSymbols(s, saveDir, false);
		s.Attach();

		const backup::BackupManager mgr(saveDir);
		s.hub.gameCreate(1);
		s.hub.gameDestroy(1);
		s.hub.gameCreate(2);
		fake_game::g_charSelectPresent = true;
		g_fakeSavesIdle.store(true, std::memory_order_release);
		s.UiFrame(1);
		CHECK(mgr.ListSnapshots(backup::BackupTargetKind::Character, "Hero").empty());
		CHECK(mgr.ListSnapshots(backup::BackupTargetKind::SharedStash, "SharedStashSoftCoreV2").empty());
		s.Stop();
		CHECK(mgr.ListSnapshots(backup::BackupTargetKind::Character, "Hero").empty());
		CHECK(mgr.ListSnapshots(backup::BackupTargetKind::SharedStash, "SharedStashSoftCoreV2").empty());
		CHECK_EQ(s.host.Count("[backup] Auto-backup complete:"), size_t {0});
	}

	{
		Session s("settings_ui_auto_backup_shutdown_drain", SessionOptions {.bindUi = true, .bindImGui = false});
		const fs::path saveDir = s.root / L"saves";
		fs::create_directories(saveDir);
		WriteBackupConfig(s.root / L"OpenLoader.toml", true, 2u, true);
		const auto preFlushD2s    = BuildValidD2s(0x63u, 0x11u);
		const auto preFlushStash  = BuildValidStash(0x63u, 0x22u);
		const auto postFlushD2s   = BuildValidD2s(0x63u, 0x66u);
		const auto postFlushStash = BuildValidStash(0x63u, 0x77u);
		WriteBinaryFile(saveDir / L"Hero.d2s", preFlushD2s);
		WriteBinaryFile(saveDir / L"SharedStashSoftCoreV2.d2i", preFlushStash);
		BindAutoBackupSymbols(s, saveDir, false);
		s.Attach();

		const backup::BackupManager mgr(saveDir);
		s.hub.gameCreate(1);
		s.hub.gameDestroy(1);
		CHECK(mgr.ListSnapshots(backup::BackupTargetKind::Character, "Hero").empty());
		CHECK(mgr.ListSnapshots(backup::BackupTargetKind::SharedStash, "SharedStashSoftCoreV2").empty());

		WriteBinaryFile(saveDir / L"Hero.d2s", postFlushD2s);
		WriteBinaryFile(saveDir / L"SharedStashSoftCoreV2.d2i", postFlushStash);
		s.Stop();

		const auto charSnaps  = mgr.ListSnapshots(backup::BackupTargetKind::Character, "Hero");
		const auto stashSnaps = mgr.ListSnapshots(backup::BackupTargetKind::SharedStash, "SharedStashSoftCoreV2");
		CHECK_EQ(charSnaps.size(), size_t {1});
		CHECK_EQ(stashSnaps.size(), size_t {1});
		CHECK(ReadBinaryFile(charSnaps.front().snapshotDir / L"Hero.d2s") == postFlushD2s);
		CHECK(ReadBinaryFile(stashSnaps.front().snapshotDir / L"SharedStashSoftCoreV2.d2i") == postFlushStash);
		CHECK_EQ(s.host.Count("[backup] Auto-backup complete:"), size_t {1});
	}

	{
		Session s("settings_ui_auto_backup_disabled", SessionOptions {.bindUi = true, .bindImGui = false});
		const fs::path saveDir = s.root / L"saves";
		fs::create_directories(saveDir);
		WriteBackupConfig(s.root / L"OpenLoader.toml", false, 2u, true);
		WriteBinaryFile(saveDir / L"Hero.d2s", BuildValidD2s(0x63u, 0x11u));
		WriteBinaryFile(saveDir / L"SharedStashSoftCoreV2.d2i", BuildValidStash(0x63u, 0x22u));
		BindAutoBackupSymbols(s, saveDir, true);
		s.Attach();

		const backup::BackupManager mgr(saveDir);
		fake_game::g_charSelectPresent = true;
		s.hub.gameCreate(1);
		s.hub.gameDestroy(1);
		s.UiFrame(1);
		s.Stop();
		CHECK(mgr.ListSnapshots(backup::BackupTargetKind::Character, "Hero").empty());
		CHECK(mgr.ListSnapshots(backup::BackupTargetKind::SharedStash, "SharedStashSoftCoreV2").empty());
		CHECK_EQ(s.host.Count("[backup] Auto-backup"), size_t {0});
	}
}

// The launch and TCP/IP session calls behind the multiplayer modal.
namespace fake_net {

struct LaunchParams {
	char     ip[core::tcpip::kLaunchIpBufferSize];
	uint32_t gameMode;
	uint32_t gameFlags;
	uint16_t port;
};

struct Listener {
	int32_t  state      = core::tcpip::kListenerIdle;
	int32_t  error      = 0;
	uint32_t generation = 0;
};

LaunchParams g_params {};
uint32_t     g_launchGameType = 0;
uint32_t     g_joinAttempts   = 0;
int32_t      g_sessionStatus  = core::tcpip::kClientSessionFailed;
Listener     g_listener {};
int          g_launches    = 0;
int          g_disconnects = 0;

void* GetLaunchParams() { return &g_params; }
void  LaunchCharacter(uint32_t, void*) { ++g_launches; }
int32_t  SessionStatus() { return g_sessionStatus; }
void     Disconnect() { ++g_disconnects; }
uint32_t JoinAttempts() { return g_joinAttempts; }
int32_t  ListenerState(uint16_t* port, int32_t* error, uint32_t* generation) {
	*port       = 0;
	*error      = g_listener.error;
	*generation = g_listener.generation;
	return g_listener.state;
}
bool PortFree(uint16_t, bool, int32_t*) noexcept { return true; }

core::tcpip::JoinPreflightResult g_preflight {};
core::tcpip::JoinPreflightResult Preflight(const char*, uint16_t) noexcept { return g_preflight; }

void Bind(std::map<std::string, uint64_t>& symbols) {
	const auto address = [](auto* target) { return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(target)); };
	symbols["game.fn.get_launch_parameters"]           = address(&GetLaunchParams);
	symbols["game.fn.frontend_launch_character"]       = address(&LaunchCharacter);
	symbols["game.fn.net_client_session_status"]       = address(&SessionStatus);
	symbols["game.fn.net_client_session_disconnect"]   = address(&Disconnect);
	symbols["core.fn.tcpip_join_attempts"]             = address(&JoinAttempts);
	symbols["core.fn.tcpip_listener_state"]            = address(&ListenerState);
	symbols["game.var.launch_game_type"]               = address(&g_launchGameType);
	symbols["game.field.launch_params.ip_address"]     = offsetof(LaunchParams, ip);
	symbols["game.field.launch_params.game_mode"]      = offsetof(LaunchParams, gameMode);
	symbols["game.field.launch_params.game_flags"]     = offsetof(LaunchParams, gameFlags);
	symbols["game.field.launch_params.port"]           = offsetof(LaunchParams, port);
}

} // namespace fake_net

// A loopback TCP listener holding a port the system picked.
struct PortHolder {
	SOCKET   socket_ = INVALID_SOCKET;
	uint16_t port    = 0;

	explicit PortHolder(uint32_t address, uint16_t requested = 0) {
		WSADATA data {};
		CHECK_EQ(WSAStartup(MAKEWORD(2, 2), &data), 0);
		socket_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		CHECK(socket_ != INVALID_SOCKET);
		sockaddr_in bound {};
		bound.sin_family      = AF_INET;
		bound.sin_port        = htons(requested);
		bound.sin_addr.s_addr = htonl(address);
		CHECK_EQ(bind(socket_, reinterpret_cast<const sockaddr*>(&bound), sizeof(bound)), 0);
		CHECK_EQ(listen(socket_, 1), 0);
		int length = sizeof(bound);
		CHECK_EQ(getsockname(socket_, reinterpret_cast<sockaddr*>(&bound), &length), 0);
		port = ntohs(bound.sin_port);
	}
	PortHolder(const PortHolder&)            = delete;
	PortHolder& operator=(const PortHolder&) = delete;
	~PortHolder() { Release(); }

	void Release() {
		if (socket_ != INVALID_SOCKET) {
			closesocket(socket_);
			socket_ = INVALID_SOCKET;
			WSACleanup();
		}
	}
};

struct MultiplayerModal {
	Session& s;
	uint64_t frame = 1;

	explicit MultiplayerModal(Session& session, uint16_t hostPort = 0, const std::string& recentIp = {}) : s(session) {
		fake_net::g_params         = {};
		fake_net::g_launchGameType = 0;
		fake_net::g_joinAttempts   = 0;
		fake_net::g_sessionStatus  = core::tcpip::kClientSessionFailed;
		fake_net::g_listener       = {};
		fake_net::g_launches       = 0;
		fake_net::g_disconnects    = 0;
		fake_net::g_preflight      = {core::tcpip::JoinPreflightState::Connected, 0};
		core::tcpip::SetJoinPreflightOverride(&fake_net::Preflight);
		fake_net::Bind(s.host.symbols);
		if (hostPort != 0) {
			std::ofstream(s.root / L"OpenLoader.toml", std::ios::trunc) << "[multiplayer]\nhost_port = " << hostPort << "\n";
		}
		if (!recentIp.empty()) {
			std::ofstream(s.root / L"OpenLoader.toml", std::ios::trunc)
				<< "[multiplayer]\nrecent_ips = \"" << recentIp << "\"\n";
		}
		s.Attach();
		fake_game::g_selectedOfflineCharPresent = true;
		ShowCharacterSelect(true);
	}

	void ShowCharacterSelect(bool shown) {
		fake_game::g_charSelectPresent = shown;
		fake_game::g_mainMenuPresent   = shown;
		Frame();
	}

	void Frame() { s.UiFrame(frame++); }

	void Open() {
		auto toLobby = NativeMessage("FrontEndNavigation", "ToLobby", nullptr);
		CHECK(s.Host().Events().onUiMessage(&toLobby));
		Frame();
		CHECK(IsOpen());
		ShowPanel();
		Frame();
	}

	void ShowPanel() {
		fake_game::g_mpPanelPresent  = true;
		fake_game::g_mpPanel.visible = 1;
		fake_game::g_mpPanel.active  = 1;
	}

	void Send(const char* command) {
		auto message = NativeMessage("OpenLoaderMultiplayer", command, nullptr);
		CHECK(s.Host().Events().onUiMessage(&message));
		Frame();
	}

	[[nodiscard]] static bool IsOpen() { return core::multiplayer_ui::IsMultiplayerUiOpen(); }
	[[nodiscard]] static std::string Banner() {
		return fake_game::g_textBoxTexts[&fake_game::g_mpStatusBanner];
	}
	static void CheckHostTab() {
		CHECK_EQ(int {fake_game::g_mpHostTab.visible}, 1);
		CHECK_EQ(int {fake_game::g_mpJoinTab.visible}, 0);
	}
	static void CheckJoinTab(bool connecting) {
		CHECK_EQ(int {fake_game::g_mpJoinTab.visible}, 1);
		CHECK_EQ(int {fake_game::g_mpJoinConn.visible}, connecting ? 1 : 0);
		CHECK_EQ(int {fake_game::g_mpJoinIdle.visible}, connecting ? 0 : 1);
	}
};

void MultiplayerHostPortOccupied() {
	auto       holder = std::make_unique<PortHolder>(INADDR_LOOPBACK);
	const auto port   = holder->port;

	Session          s("multiplayer_host_port_occupied", SessionOptions {.bindUi = true});
	MultiplayerModal modal(s, port);
	modal.Open();
	modal.Send("Host");

	CHECK(modal.IsOpen());
	modal.CheckHostTab();
	CHECK_EQ(fake_net::g_launches, 0);
	CHECK(modal.Banner().starts_with("Port " + std::to_string(port) + " is unavailable (error "));
	CHECK(modal.Banner().find("(error 0)") == std::string::npos);
	CHECK_EQ(s.host.Count("TCP/IP host not launched"), size_t {1});

	holder.reset();
	{
		PortHolder wildcard(INADDR_ANY, port);
		modal.Send("Host");
		CHECK(modal.IsOpen());
		CHECK_EQ(fake_net::g_launches, 0);
		CHECK_EQ(s.host.Count("TCP/IP host not launched"), size_t {2});
	}

	modal.Send("Host");
	CHECK(!modal.IsOpen());
	CHECK_EQ(fake_net::g_launches, 1);
	CHECK_EQ(fake_net::g_params.gameMode, core::tcpip::kLaunchModeTcpIpHost);
	CHECK_EQ(fake_net::g_params.port, port);
}

void MultiplayerHostListenerFailed() {
	core::tcpip::SetHostPortProbeOverride(&fake_net::PortFree);
	Session          s("multiplayer_host_listener_failed", SessionOptions {.bindUi = true});
	MultiplayerModal modal(s, 4321);
	// An earlier launch's failure must not be reported against this one.
	fake_net::g_listener = {core::tcpip::kListenerFailed, 1, 3};
	modal.Open();
	modal.Send("Host");
	CHECK(!modal.IsOpen());
	CHECK_EQ(fake_net::g_launches, 1);
	modal.Frame();
	CHECK(!modal.IsOpen());

	modal.ShowCharacterSelect(false);
	fake_net::g_listener = {core::tcpip::kListenerFailed, 10048, 4};
	modal.Frame();
	CHECK(!modal.IsOpen());

	modal.ShowCharacterSelect(true);
	CHECK(modal.IsOpen());
	modal.CheckHostTab();
	CHECK_EQ(modal.Banner(), std::string("Port 4321 unavailable (error 10048). Retry."));
	CHECK_EQ(fake_net::g_launchGameType, core::tcpip::kLaunchGameTypeSinglePlayer);
	CHECK_EQ(fake_net::g_params.gameMode, core::tcpip::kLaunchModeSinglePlayer);

	// Retry, and a failure arriving while Character Select never hid.
	modal.Send("Host");
	CHECK(!modal.IsOpen());
	CHECK_EQ(fake_net::g_launches, 2);
	fake_net::g_listener = {core::tcpip::kListenerFailed, 10013, 5};
	modal.Frame();
	CHECK(modal.IsOpen());
	CHECK_EQ(modal.Banner(), std::string("Port 4321 unavailable (error 10013). Retry."));

	// Ready settles the attempt, so a later failure is not this launch's.
	modal.Send("Host");
	CHECK_EQ(fake_net::g_launches, 3);
	fake_net::g_listener = {core::tcpip::kListenerReady, 0, 6};
	modal.Frame();
	fake_net::g_listener = {core::tcpip::kListenerFailed, 10048, 7};
	modal.Frame();
	CHECK(!modal.IsOpen());
	core::tcpip::SetHostPortProbeOverride(nullptr);
}

void MultiplayerJoinRetry() {
	const std::string failed = "Failed to connect to 127.0.0.1:4000.";
	Session           s("multiplayer_join_retry", SessionOptions {.bindUi = true});
	MultiplayerModal  modal(s);
	fake_net::g_joinAttempts = 5;
	modal.Open();
	modal.Send("TabJoin");

	modal.Send("Join");
	CHECK_EQ(fake_net::g_launches, 1);
	modal.CheckJoinTab(true);
	Sleep(2100);
	modal.Frame();
	modal.CheckJoinTab(true);
	CHECK_EQ(fake_net::g_disconnects, 0);

	fake_net::g_joinAttempts = 6;
	modal.Frame();
	CHECK(modal.IsOpen());
	modal.CheckJoinTab(false);
	CHECK_EQ(fake_net::g_disconnects, 1);
	CHECK_EQ(modal.Banner(), failed);
	CHECK_EQ(fake_net::g_launchGameType, core::tcpip::kLaunchGameTypeSinglePlayer);

	// Retry clears the banner; the Cancel button returns to an idle tab without one.
	modal.Send("Join");
	CHECK_EQ(fake_net::g_launches, 2);
	modal.CheckJoinTab(true);
	CHECK_EQ(modal.Banner(), std::string());
	modal.Send("CancelConnect");
	CHECK(modal.IsOpen());
	modal.CheckJoinTab(false);
	CHECK_EQ(fake_net::g_disconnects, 2);
	CHECK_EQ(modal.Banner(), std::string());
	CHECK_EQ(fake_net::g_launchGameType, core::tcpip::kLaunchGameTypeSinglePlayer);

	modal.Send("Join");
	CHECK_EQ(fake_net::g_launches, 3);
	CHECK(s.Host().Events().onKeyEvent(VK_ESCAPE, true));
	modal.Frame();
	CHECK(modal.IsOpen());
	modal.CheckJoinTab(false);
	CHECK_EQ(fake_net::g_disconnects, 3);
	CHECK_EQ(modal.Banner(), std::string());

	// A session seen pending fails at once even without a new join attempt.
	modal.Send("Join");
	fake_net::g_sessionStatus = core::tcpip::kClientSessionPending;
	modal.Frame();
	fake_net::g_sessionStatus = core::tcpip::kClientSessionFailed;
	modal.Frame();
	modal.CheckJoinTab(false);
	CHECK_EQ(fake_net::g_disconnects, 4);
	CHECK_EQ(modal.Banner(), failed);

	modal.Send("Join");
	CHECK_EQ(fake_net::g_launches, 5);
	fake_net::g_sessionStatus = core::tcpip::kClientSessionConnected;
	modal.Frame();
	CHECK(!modal.IsOpen());
	CHECK_EQ(fake_net::g_disconnects, 4);

	// In game, then back on Character Select: idle again.
	modal.ShowCharacterSelect(false);
	fake_net::g_sessionStatus = core::tcpip::kClientSessionFailed;
	modal.ShowCharacterSelect(true);
	modal.Open();
	modal.CheckJoinTab(false);
	CHECK_EQ(modal.Banner(), std::string());
	CHECK_EQ(fake_net::g_launchGameType, core::tcpip::kLaunchGameTypeSinglePlayer);
}

void MultiplayerJoinPreflight() {
	using State = core::tcpip::JoinPreflightState;
	const std::string endpoint = "127.0.0.1:4000";
	Session           s("multiplayer_join_preflight", SessionOptions {.bindUi = true});
	MultiplayerModal  modal(s);
	modal.Open();
	modal.Send("TabJoin");

	const auto checkIdle = [&](const std::string& banner) {
		CHECK(modal.IsOpen());
		modal.CheckJoinTab(false);
		CHECK_EQ(modal.Banner(), banner);
		CHECK_EQ(fake_net::g_launches, 0);
		CHECK_EQ(fake_net::g_disconnects, 0);
		CHECK_EQ(fake_net::g_launchGameType, core::tcpip::kLaunchGameTypeSinglePlayer);
	};
	const auto joinPending = [&] {
		fake_net::g_preflight = {State::Pending, 0};
		modal.Send("Join");
		modal.Frame();
		modal.CheckJoinTab(true);
		CHECK_EQ(modal.Banner(), std::string());
		CHECK_EQ(fake_net::g_launches, 0);
	};

	joinPending();
	modal.Send("CancelConnect");
	checkIdle({});
	fake_net::g_preflight = {State::Connected, 0};
	modal.Frame();
	checkIdle({});

	joinPending();
	CHECK(s.Host().Events().onKeyEvent(VK_ESCAPE, true));
	modal.Frame();
	checkIdle({});

	const std::string refused = "Failed to connect to " + endpoint + " (error 10061).";
	joinPending();
	fake_net::g_preflight = {State::Failed, 10061};
	modal.Frame();
	checkIdle(refused);

	fake_net::g_preflight = {State::Failed, 10051};
	modal.Send("Join");
	checkIdle("Failed to connect to " + endpoint + " (error 10051).");

	joinPending();
	Sleep(2100);
	modal.Frame();
	modal.CheckJoinTab(true);
	Sleep(8000);
	modal.Frame();
	checkIdle("Failed to connect to " + endpoint + " (timed out).");
	CHECK_EQ(s.host.Count("Connection to " + endpoint + " timed out."), size_t {1});

	// Leaving Character Select drops the attempt; a late answer must not launch it.
	joinPending();
	modal.ShowCharacterSelect(false);
	fake_net::g_preflight = {State::Connected, 0};
	modal.ShowCharacterSelect(true);
	modal.Open();
	checkIdle({});

	joinPending();
	fake_net::g_preflight = {State::Connected, 0};
	modal.Frame();
	modal.CheckJoinTab(true);
	CHECK_EQ(fake_net::g_launches, 1);
	CHECK_EQ(fake_net::g_params.gameMode, core::tcpip::kLaunchModeTcpIpClient);
	CHECK_EQ(fake_net::g_params.port, uint16_t {4000});
	CHECK_EQ(std::string(fake_net::g_params.ip), std::string("127.0.0.1"));
	modal.Send("CancelConnect");
	CHECK_EQ(fake_net::g_disconnects, 1);
}

// Real sockets: a port nobody listens on, then one that accepts.
void MultiplayerJoinSocket() {
	auto             holder = std::make_unique<PortHolder>(INADDR_LOOPBACK);
	const uint16_t   port   = holder->port;
	const std::string endpoint = "127.0.0.1:" + std::to_string(port);
	holder.reset();

	Session          s("multiplayer_join_socket", SessionOptions {.bindUi = true});
	MultiplayerModal modal(s, 0, endpoint);
	core::tcpip::SetJoinPreflightOverride(nullptr);
	modal.Open();
	modal.Send("TabJoin");

	const auto pumpUntil = [&](const auto& done) {
		for (int i = 0; i < 160 && !done(); ++i) {
			Sleep(50);
			modal.Frame();
		}
		CHECK(done());
	};

	modal.Send("Join");
	pumpUntil([&] { return !modal.Banner().empty(); });
	CHECK(modal.IsOpen());
	modal.CheckJoinTab(false);
	CHECK(modal.Banner().starts_with("Failed to connect to " + endpoint + " (error "));
	CHECK(modal.Banner().find("(error 0)") == std::string::npos);
	CHECK_EQ(fake_net::g_launches, 0);

	PortHolder listener(INADDR_LOOPBACK, port);
	modal.Send("Join");
	pumpUntil([&] { return fake_net::g_launches != 0; });
	CHECK_EQ(fake_net::g_launches, 1);
	CHECK_EQ(fake_net::g_params.port, port);
	CHECK_EQ(modal.Banner(), std::string());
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
		{"charselect_tabs_fault_latch", CharSelectTabsFaultLatch},
		{"settings_ui_gear_opens_game_creation", SettingsUiGearOpensGameCreation},
		{"settings_ui_tab_switch_hides_and_restores_native", SettingsUiTabSwitchHidesAndRestoresNative},
		{"settings_ui_f10_charselect_toggle", SettingsUiF10CharSelectToggle},
		{"settings_ui_native_fault_latch", SettingsUiNativeFaultLatch},
		{"settings_ui_auto_backup_waits_for_frontend_and_saves_idle", SettingsUiAutoBackupWaitsForFrontendAndSavesIdle},
		{"settings_ui_auto_backup_shutdown_drain_and_reenter_cancel", SettingsUiAutoBackupShutdownDrainAndReenterCancel},
		{"ui_message_non_matching_skips_bogus_text", UiMessageNonMatchingSkipsBogusText},
		{"ui_message_bounded_text_read", UiMessageBoundedTextRead},
		{"ui_message_reader_seh_fault_latch", UiMessageReaderSehFaultLatch},
		{"multiplayer_host_port_occupied", MultiplayerHostPortOccupied},
		{"multiplayer_host_listener_failed", MultiplayerHostListenerFailed},
		{"multiplayer_join_retry", MultiplayerJoinRetry},
		{"multiplayer_join_preflight", MultiplayerJoinPreflight},
		{"multiplayer_join_socket", MultiplayerJoinSocket}};
	const auto scenario = argc > 1 ? scenarios.find(argv[1]) : scenarios.end();
	if (scenario == scenarios.end()) {
		std::fprintf(stderr, "usage: ol_family_ui_contract_tests <scenario>\n");
		return 2;
	}
	scenario->second();
	std::printf("scenario %s passed\n", argv[1]);
	return 0;
}
