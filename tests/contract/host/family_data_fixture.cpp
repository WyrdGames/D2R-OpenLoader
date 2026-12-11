// Plugin for the data family tests: registers one custom table, reads the data tables, and records what it gets.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <D2RLPlugin/context.h>
#include <D2RLPlugin/custom_tables.h>
#include <D2RLPlugin/data_tables.h>
#include <D2RLPlugin/lifecycle.h>
#include <D2RLPlugin/lifecycle_events.h>
#include <D2RLPlugin/services.h>

#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstring>

namespace {

namespace CT = D2RL::CustomTables;
namespace DT = D2RL::DataTables;
namespace L  = D2RL::Lifecycle;

struct Row {
	char     code[4];
	uint16_t level;
	uint32_t cost;
};

void Record(const char* format, ...) {
	using RecordFn = void(__cdecl*)(const char*);
	static const auto record = reinterpret_cast<RecordFn>(
		reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(nullptr), "D2RLTestRecord")));
	char    line[512] {};
	va_list args;
	va_start(args, format);
	std::vsnprintf(line, sizeof(line), format, args);
	va_end(args);
	record(line);
}

const D2RL::PluginInfo Info {
	.infoSize    = static_cast<uint32_t>(sizeof(D2RL::PluginInfo)),
	.abiVersion  = FIXTURE_ABI,
	.id          = FIXTURE_ID,
	.name        = "Custom table fixture",
	.version     = "1.0.0",
	.author      = "Tests",
	.description = "Data family contract fixture",
	.flags       = static_cast<D2RL::PluginFlags>(0x0C),
	.reserved    = {},
};

const D2RL::CustomTableService* g_tables = nullptr;
CT::TableHandle                 g_table  = CT::InvalidHandle;
const D2RL::DataTableService*   g_data   = nullptr;

void ReadBank(const D2RL::PluginContext* context, CT::TableBank bank) {
	CT::TableInfo info {};
	info.structSize = CT::TableInfoSize;
	const auto asked = g_tables->getTableInfo(context, g_table, bank, &info);
	Record("info:%u:%u:%u:%u", static_cast<uint32_t>(bank), static_cast<uint32_t>(asked), static_cast<uint32_t>(info.state),
	       info.rowCount);
	Row        rows[4] {};
	const auto copied = g_tables->copyRows(context, g_table, bank, info.revision, rows, sizeof(rows));
	Record("copy:%u:%u", static_cast<uint32_t>(bank), static_cast<uint32_t>(copied));
	for (uint32_t i = 0; copied == CT::Result::Success && i < info.rowCount && i < 4; ++i) {
		Record("row:%u:%s:%u:%u", static_cast<uint32_t>(bank), rows[i].code, rows[i].level, rows[i].cost);
	}
}

void __cdecl OnTablesLoaded(const D2RL::PluginContext* context, const L::DataTablesLoadedEvent* event, void*) noexcept {
	Record("tables-loaded:%llu", static_cast<unsigned long long>(event->revision));
	if (g_data != nullptr) {
		DT::RowView row {};
		row.structSize    = DT::RowViewSize;
		const auto result = g_data->findRowById(context, DT::Bank::Rotw, DT::TableId::Skills, 300, &row);
		Record("data-loaded:%u:%llu:%u", static_cast<uint32_t>(result), static_cast<unsigned long long>(row.revision), row.rowIndex);
	}
	if (g_tables != nullptr) {
		ReadBank(context, CT::TableBank::Rotw);
		ReadBank(context, CT::TableBank::Base);
	}
}

void __cdecl OnJoined(const D2RL::PluginContext*, const L::GameplayEvent*, void*) noexcept {
	Record("joined");
}

}

extern "C" {

__declspec(dllexport) const D2RL::PluginInfo* __cdecl D2RLoaderGetPluginInfo() noexcept {
	return &Info;
}

__declspec(dllexport) bool __cdecl D2RLoaderLoadPlugin(const D2RL::PluginContext* context) noexcept {
	const void* table = nullptr;
	if (context->QueryService(D2RL::ServiceId::Lifecycle, 1, &table) == D2RL::ServiceQueryResult::Success) {
		const auto*       lifecycle = static_cast<const D2RL::LifecycleService*>(table);
		L::ListenerHandle handle    = 0;
		const L::DataTablesLoadedListener loaded {.structSize = L::DataTablesLoadedListenerSize, .callback = OnTablesLoaded};
		(void)lifecycle->registerDataTablesLoadedListener(context, &loaded, &handle);
		const L::GameplayEventListener joined {
			.structSize = L::GameplayEventListenerSize, .kind = L::GameplayEventKind::GameJoined, .callback = OnJoined};
		(void)lifecycle->registerGameplayEventListener(context, &joined, &handle);
	}
	table = nullptr;
	if (context->QueryService(D2RL::ServiceId::DataTable, 1, &table) == D2RL::ServiceQueryResult::Success) {
		g_data = static_cast<const D2RL::DataTableService*>(table);
	}
	table             = nullptr;
	const auto result = context->QueryService(D2RL::ServiceId::CustomTable, 1, &table);
	Record("query:3:%u", static_cast<uint32_t>(result));
	if (result != D2RL::ServiceQueryResult::Success) {
		return true;
	}
	g_tables = static_cast<const D2RL::CustomTableService*>(table);
	const CT::ColumnDefinition columns[] {
		{CT::ColumnDefinitionSize, 0, "code", CT::ColumnType::Ascii, offsetof(Row, code), sizeof(Row::code), 0},
		{CT::ColumnDefinitionSize, 0, "level", CT::ColumnType::Word, offsetof(Row, level), 0, 0},
		{CT::ColumnDefinitionSize, 0, "cost", CT::ColumnType::Dword, offsetof(Row, cost), 0, 0},
	};
	const CT::TableRegistration registration {CT::TableRegistrationSize, 0, "items", CT::TableBank::All, sizeof(Row), columns, 3,
	                                          CT::ColumnDefinitionSize};
	Record("register:%u", static_cast<uint32_t>(g_tables->registerTable(context, &registration, &g_table)));
	return true;
}

__declspec(dllexport) void __cdecl D2RLoaderUnloadPlugin() noexcept {}

}
