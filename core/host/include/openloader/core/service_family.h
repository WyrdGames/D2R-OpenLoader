#pragma once

#include <memory>

namespace openloader::gamedata {
struct GameData;
}

namespace openloader::internal {
class HostServices;
class LifecycleHub;
class ThreadQueues;
}

namespace openloader::core {

class Core;
class CoreEventHub;
class LogSink;
class ServiceTables;
struct GameSymbols;
struct HostSettings;

namespace settings_ui {
class PluginSettingsStore;
}

// What a service family may touch while it registers.
struct ServiceFamilyContext {
	Core&                core;
	ServiceTables&       tables;   // Enable(provider) is the only way a catalog id starts answering
	gamedata::GameData&  gamedata; // families set only their own members; the host binds once after all families ran
	const GameSymbols*   symbols;  // null when the host supplies no symbol table
	CoreEventHub*        events;   // subscribe while the family is created, unsubscribe in its destructor
	LogSink&             log;
	internal::HostServices& host;
	internal::ThreadQueues& threads;
	internal::LifecycleHub& lifecycleHub; // a family removes its own sinks in its destructor
	const HostSettings*  settings = nullptr;
	settings_ui::PluginSettingsStore* pluginSettings = nullptr;
};

// A family owns its providers and game adapters. Its destructor must Disable and Reset
// every id it enabled before it frees them (the core registry holds raw pointers).
class ServiceFamily {
public:
	virtual ~ServiceFamily() = default;
};

// One definition per file under core/host/src/families. Each returns nullptr when it holds nothing.
std::unique_ptr<ServiceFamily> CreateUiFamily(ServiceFamilyContext& context);      // Panel 4, Input 7, Widget 12
std::unique_ptr<ServiceFamily> CreateDataFamily(ServiceFamilyContext& context);     // CustomTable 3, DataTable 8
std::unique_ptr<ServiceFamily> CreateItemFamily(ServiceFamilyContext& context);     // Inventory 5, GameRule 11, Item 15, ItemInteraction 17
std::unique_ptr<ServiceFamily> CreateNetworkFamily(ServiceFamilyContext& context);  // Network 6
std::unique_ptr<ServiceFamily> CreateOverlayFamily(ServiceFamilyContext& context);  // Overlay 20
std::unique_ptr<ServiceFamily> CreateLocalizationFamily(ServiceFamilyContext& context); // Localization 14
std::unique_ptr<ServiceFamily> CreateGameplayFamily(ServiceFamilyContext& context);     // the lifecycle gameplay poll's reader
std::unique_ptr<ServiceFamily> CreateSettingsUiFamily(ServiceFamilyContext& context);
std::unique_ptr<ServiceFamily> CreateMultiplayerUiFamily(ServiceFamilyContext& context);

}
