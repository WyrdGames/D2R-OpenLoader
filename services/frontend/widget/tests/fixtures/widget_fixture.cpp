// Widget fixture plugin. Queries WidgetService v1 while loading (a call made
// before publication answers OwnerInactive), and exports functions the test
// drives once the owner is published. On unload it calls once more and
// records the result.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <D2RLPlugin/context.h>
#include <D2RLPlugin/lifecycle.h>
#include <D2RLPlugin/widgets.h>

#include <cstdarg>
#include <cstdio>

#ifndef FIXTURE_ID
#define FIXTURE_ID "widget.fixture"
#endif

namespace {

using RecordFn = void(__cdecl*)(const char*);
using D2RL::Widgets::Result;
using D2RL::Widgets::WidgetHandle;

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
	.name        = "Widget fixture",
	.version     = "1.0.0",
	.author      = "Tests",
	.description = "Widget service fixture",
	.flags       = static_cast<D2RL::PluginFlags>(0x0C),
	.reserved    = {},
};

const D2RL::PluginContext* g_context = nullptr;
const D2RL::WidgetService* g_widget  = nullptr;
WidgetHandle               g_last    = 0;

}

D2RL_PLUGIN_EXPORT const D2RL::PluginInfo* __cdecl D2RLoaderGetPluginInfo() noexcept {
	return &Info;
}

D2RL_PLUGIN_EXPORT bool __cdecl D2RLoaderLoadPlugin(const D2RL::PluginContext* context) noexcept {
	g_context         = context;
	const void* table = nullptr;
	const auto  query = context->QueryService(D2RL::ServiceId::Widget, D2RL::WidgetService::AbiVersion, &table);
	g_widget          = static_cast<const D2RL::WidgetService*>(table);
	Record("widget:query:%u:%u:%u", static_cast<uint32_t>(query), g_widget != nullptr ? g_widget->serviceSize : 0,
	       g_widget != nullptr ? g_widget->serviceVersion : 0);
	if (g_widget != nullptr) {
		WidgetHandle handle = 1;
		const auto   result = g_widget->findPanel(context, "PanelA", &handle);
		Record("widget:loadfind:%u", static_cast<uint32_t>(result));
	}
	return true;
}

D2RL_PLUGIN_EXPORT void __cdecl D2RLoaderUnloadPlugin() noexcept {
	if (g_widget != nullptr) {
		D2RL::Widgets::Rect rect {};
		Record("widget:unload:%u", static_cast<uint32_t>(g_widget->getWidgetRect(g_context, g_last, &rect)));
	}
	g_context = nullptr;
	g_widget  = nullptr;
}

// Finds a panel, and a child below it when child is non-null.
extern "C" __declspec(dllexport) uint32_t __cdecl WidgetFixtureFind(const char* panel, const char* child, uint64_t* handle) {
	if (g_widget == nullptr) {
		return static_cast<uint32_t>(Result::Unavailable);
	}
	WidgetHandle found  = 0;
	Result       result = g_widget->findPanel(g_context, panel, &found);
	if (result == Result::Success && child != nullptr) {
		const WidgetHandle parent = found;
		result                    = g_widget->findWidget(g_context, parent, child, &found);
	}
	if (result == Result::Success) {
		g_last = found;
	}
	*handle = found;
	return static_cast<uint32_t>(result);
}

extern "C" __declspec(dllexport) uint32_t __cdecl WidgetFixtureText(uint64_t handle, char* output, uint32_t size,
                                                                      uint32_t* required) {
	if (g_widget == nullptr) {
		return static_cast<uint32_t>(Result::Unavailable);
	}
	const auto result = g_widget->getInputText(g_context, handle, output, size, required);
	Record("widget:text:%u:%u:%s", static_cast<uint32_t>(result), required != nullptr ? *required : 0,
	       result == Result::Success && output != nullptr ? output : "-");
	return static_cast<uint32_t>(result);
}

extern "C" __declspec(dllexport) uint32_t __cdecl WidgetFixtureAction(const char* target, const char* command,
                                                                        const char* text) {
	if (g_widget == nullptr) {
		return static_cast<uint32_t>(Result::Unavailable);
	}
	const D2RL::Widgets::UiAction action {D2RL::Widgets::UiActionSize, 0, target, command, text};
	return static_cast<uint32_t>(g_widget->dispatchUiAction(g_context, &action));
}
