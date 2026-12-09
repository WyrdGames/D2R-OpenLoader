// Fixture plugin for the game-data service scenarios. On load it queries the
// seven services and makes one registration or read on each. The host calls
// GamedataFixtureProbe to repeat the reads after publication and unload.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <D2RLPlugin/context.h>
#include <D2RLPlugin/custom_tables.h>
#include <D2RLPlugin/data_tables.h>
#include <D2RLPlugin/encounters.h>
#include <D2RLPlugin/game_rules.h>
#include <D2RLPlugin/inventory.h>
#include <D2RLPlugin/item.h>
#include <D2RLPlugin/item_interactions.h>
#include <D2RLPlugin/lifecycle.h>
#include <D2RLPlugin/services.h>

#include <cstdarg>
#include <cstdio>

#ifndef FIXTURE_ID
#define FIXTURE_ID "gamedata.fixture"
#endif

namespace {

using RecordFn = void(__cdecl*)(const char*);

void Record(const char* format, ...) {
	static RecordFn record = reinterpret_cast<RecordFn>(
		reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(nullptr), "D2RLTestRecord")));
	if (record == nullptr) {
		return;
	}
	char    line[512] {};
	va_list args;
	va_start(args, format);
	std::vsnprintf(line, sizeof(line), format, args);
	va_end(args);
	record(line);
}

const D2RL::PluginInfo Info {
	.infoSize    = sizeof(D2RL::PluginInfo),
	.abiVersion  = D2RL_PLUGIN_ABI_VERSION,
	.id          = FIXTURE_ID,
	.name        = "Game data fixture",
	.version     = "1.0.0",
	.author      = "Tests",
	.description = "Exercises the game-data services",
	.flags       = static_cast<D2RL::PluginFlags>(0x0C),
	.reserved    = {},
};

const D2RL::PluginContext*               g_context      = nullptr;
const D2RL::DataTableService*            g_dataTables   = nullptr;
const D2RL::CustomTableService*          g_customTables = nullptr;
const D2RL::GameRuleService*             g_gameRules    = nullptr;
const D2RL::EncounterService*            g_encounters   = nullptr;
const D2RL::ItemService*                 g_items        = nullptr;
const D2RL::ItemInteractionService*      g_interactions = nullptr;
const D2RL::InventoryService*            g_inventory    = nullptr;
D2RL::CustomTables::TableHandle          g_table        = 0;
D2RL::Encounters::ProviderHandle         g_provider     = 0;
D2RL::ItemInteractions::ListenerHandle   g_listener     = 0;
D2RL::Inventory::PageRegistrationHandle  g_page         = 0;

template <typename Service>
const Service* Query(const char* name) {
	const void* table  = nullptr;
	const auto  result = g_context->QueryService(Service::Id, Service::AbiVersion, &table);
	const auto* service = static_cast<const Service*>(table);
	Record("query:%s:%u:%u:%u", name, static_cast<uint32_t>(result), service != nullptr ? service->serviceSize : 0,
	       service != nullptr ? service->serviceVersion : 0);
	return service;
}

D2RL::Encounters::Result __cdecl DecideHerald(const D2RL::PluginContext*, const D2RL::Encounters::HeraldRequest*,
                                              D2RL::Encounters::HeraldDecision*, void*) noexcept {
	Record("herald:" FIXTURE_ID);
	return D2RL::Encounters::Result::Success;
}

D2RL::Encounters::Result __cdecl DecideBoss(const D2RL::PluginContext*, const D2RL::Encounters::BossRequest*,
                                            D2RL::Encounters::BossDecision*, void*) noexcept {
	Record("boss:" FIXTURE_ID);
	return D2RL::Encounters::Result::Success;
}

D2RL::ItemInteractions::Decision __cdecl OnInteraction(const D2RL::PluginContext*,
                                                       const D2RL::ItemInteractions::ItemInteractionEvent*, void*) noexcept {
	Record("interaction:" FIXTURE_ID);
	return D2RL::ItemInteractions::Decision::Continue;
}

void Register() {
	if (g_customTables != nullptr) {
		const D2RL::CustomTables::ColumnDefinition column {
			.structSize = D2RL::CustomTables::ColumnDefinitionSize,
			.flags      = 0,
			.name       = "value",
			.type       = D2RL::CustomTables::ColumnType::Dword,
			.offset     = 0,
			.length     = 0,
			.reserved   = 0,
		};
		const D2RL::CustomTables::TableRegistration registration {
			.structSize   = D2RL::CustomTables::TableRegistrationSize,
			.flags        = 0,
			.name         = "fixturetable",
			.banks        = D2RL::CustomTables::TableBank::All,
			.rowSize      = 4,
			.columns      = &column,
			.columnCount  = 1,
			.columnStride = D2RL::CustomTables::ColumnDefinitionSize,
		};
		const auto result = g_customTables->registerTable(g_context, &registration, &g_table);
		Record("customtable:register:%u:%d", static_cast<uint32_t>(result), g_table != 0 ? 1 : 0);
	}
	if (g_encounters != nullptr) {
		D2RL::Encounters::ProviderRegistration registration {};
		registration.structSize   = D2RL::Encounters::ProviderRegistrationSize;
		registration.decideHerald = DecideHerald;
		registration.decideBoss   = DecideBoss;
		const auto result         = g_encounters->registerProvider(g_context, &registration, &g_provider);
		Record("encounter:register:%u:%d", static_cast<uint32_t>(result), g_provider != 0 ? 1 : 0);
	}
	if (g_interactions != nullptr) {
		D2RL::ItemInteractions::ItemInteractionListener listener {};
		listener.structSize = D2RL::ItemInteractions::ItemInteractionListenerSize;
		listener.callback   = OnInteraction;
		const auto result   = g_interactions->registerListener(g_context, &listener, &g_listener);
		Record("interaction:register:%u:%d", static_cast<uint32_t>(result), g_listener != 0 ? 1 : 0);
	}
	if (g_inventory != nullptr) {
		const D2RL::Inventory::PlayerPageRegistration registration {
			.structSize = D2RL::Inventory::PlayerPageRegistrationSize,
			.flags      = 0,
			.logicalId  = "fixturepage",
		};
		const auto result = g_inventory->registerPlayerPage(g_context, &registration, &g_page);
		Record("inventory:register:%u:%d", static_cast<uint32_t>(result), g_page != 0 ? 1 : 0);
	}
}

void Read(const char* phase) {
	if (g_dataTables != nullptr) {
		D2RL::DataTables::TableView view {};
		view.structSize   = D2RL::DataTables::TableViewSize;
		const auto result = g_dataTables->getTable(g_context, D2RL::DataTables::Bank::Rotw,
		                                           D2RL::DataTables::TableId::ItemTypes, &view);
		Record("%s:datatable:%u:%u", phase, static_cast<uint32_t>(result), view.rowCount);
	}
	if (g_gameRules != nullptr) {
		uint32_t   maximum = 0;
		const auto result  = g_gameRules->getRuntimeMaxSkillLevel(g_context, 0, &maximum);
		Record("%s:gamerule:%u:%u", phase, static_cast<uint32_t>(result), maximum);
	}
	if (g_items != nullptr) {
		D2RL::Items::ItemInfo info {};
		info.structSize   = D2RL::Items::ItemInfoSize;
		const auto result = g_items->getItemInfo(g_context, 0x1234, &info);
		Record("%s:item:%u", phase, static_cast<uint32_t>(result));
	}
	if (g_customTables != nullptr) {
		D2RL::CustomTables::TableInfo info {};
		info.structSize   = D2RL::CustomTables::TableInfoSize;
		const auto result = g_customTables->getTableInfo(g_context, g_table, D2RL::CustomTables::TableBank::Rotw, &info);
		Record("%s:customtable:%u:%u", phase, static_cast<uint32_t>(result), static_cast<uint32_t>(info.state));
	}
	if (g_inventory != nullptr) {
		D2RL::Inventory::PageRegistrationInfo info {};
		info.structSize   = D2RL::Inventory::PageRegistrationInfoSize;
		const auto result = g_inventory->getRegistrationInfo(g_context, g_page, &info);
		Record("%s:inventory:%u:%u", phase, static_cast<uint32_t>(result), static_cast<uint32_t>(info.state));
		D2RL::PlayerHandle player       = 0;
		const auto         playerResult = g_inventory->getLocalPlayer(g_context, &player);
		Record("%s:localplayer:%u:%d", phase, static_cast<uint32_t>(playerResult), player != 0 ? 1 : 0);
	}
}

}

D2RL_PLUGIN_EXPORT const D2RL::PluginInfo* __cdecl D2RLoaderGetPluginInfo() noexcept {
	return &Info;
}

D2RL_PLUGIN_EXPORT bool __cdecl D2RLoaderLoadPlugin(const D2RL::PluginContext* context) noexcept {
	g_context      = context;
	g_customTables = Query<D2RL::CustomTableService>("customtable");
	g_inventory    = Query<D2RL::InventoryService>("inventory");
	g_dataTables   = Query<D2RL::DataTableService>("datatable");
	g_gameRules    = Query<D2RL::GameRuleService>("gamerule");
	g_items        = Query<D2RL::ItemService>("item");
	g_interactions = Query<D2RL::ItemInteractionService>("iteminteraction");
	g_encounters   = Query<D2RL::EncounterService>("encounter");
	Register();
	Read("load");
	return true;
}

D2RL_PLUGIN_EXPORT void __cdecl D2RLoaderUnloadPlugin() noexcept {
	Read("unload");
}

// Called by the host test after publication and after unload.
extern "C" __declspec(dllexport) void __cdecl GamedataFixtureProbe(const char* phase) {
	Read(phase);
}
