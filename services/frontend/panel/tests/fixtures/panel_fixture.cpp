// Panel fixture plugin. Queries PanelService v1 while loading and stages a
// panel, a child layout and a controller route. Exports let the test drive
// the panel once the owner is published. On unload it reads the panel info
// once more and records the result.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <D2RLPlugin/context.h>
#include <D2RLPlugin/lifecycle.h>
#include <D2RLPlugin/panels.h>

#include <cstdarg>
#include <cstdio>

#ifndef FIXTURE_ID
#define FIXTURE_ID "panel.fixture"
#endif

namespace {

using RecordFn = void(__cdecl*)(const char*);
using namespace D2RL::Panels;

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
	.name        = "Panel fixture",
	.version     = "1.0.0",
	.author      = "Tests",
	.description = "Panel service fixture",
	.flags       = static_cast<D2RL::PluginFlags>(0x0C),
	.reserved    = {},
};

const D2RL::PluginContext* g_context = nullptr;
const D2RL::PanelService*  g_panels  = nullptr;
RegistrationHandle         g_panel   = 0;

}

D2RL_PLUGIN_EXPORT const D2RL::PluginInfo* __cdecl D2RLoaderGetPluginInfo() noexcept {
	return &Info;
}

D2RL_PLUGIN_EXPORT bool __cdecl D2RLoaderLoadPlugin(const D2RL::PluginContext* context) noexcept {
	g_context         = context;
	const void* table = nullptr;
	const auto  query = context->QueryService(D2RL::ServiceId::Panel, D2RL::PanelService::AbiVersion, &table);
	g_panels          = static_cast<const D2RL::PanelService*>(table);
	Record("panel:query:%u:%u:%u", static_cast<uint32_t>(query), g_panels != nullptr ? g_panels->serviceSize : 0,
	       g_panels != nullptr ? g_panels->serviceVersion : 0);
	if (g_panels == nullptr) {
		return true;
	}
	const PanelRegistration panel {PanelRegistrationSize, PanelFlags::CloseOnEscape, "Stash"};
	const auto              registered = g_panels->registerPanel(context, &panel, &g_panel);
	Record("panel:register:%u:%d", static_cast<uint32_t>(registered), g_panel != 0 ? 1 : 0);

	const ChildLayoutRegistration child {ChildLayoutRegistrationSize, static_cast<ChildLayoutFlags>(0),
	                                     StockPanel::PlayerInventory, 0, "StashChild"};
	ChildLayoutHandle             childHandle = 0;
	Record("panel:child:%u", static_cast<uint32_t>(g_panels->registerChildLayout(context, &child, &childHandle)));

	const ControllerRouteRegistration route {ControllerRouteRegistrationSize, static_cast<ControllerRouteFlags>(1),
	                                         g_panel, ControllerRoutePlacement::AfterPlayerInventory, 0,
	                                         "@stash_label"};
	ControllerRouteHandle             routeHandle = 0;
	Record("panel:route:%u", static_cast<uint32_t>(g_panels->registerControllerRoute(context, &route, &routeHandle)));

	// Opening is only possible once published.
	Record("panel:loadopen:%u", static_cast<uint32_t>(g_panels->openPanel(context, g_panel)));
	return true;
}

D2RL_PLUGIN_EXPORT void __cdecl D2RLoaderUnloadPlugin() noexcept {
	if (g_panels != nullptr) {
		PanelInfo  info {PanelInfoSize};
		const auto result = g_panels->getPanelInfo(g_context, g_panel, &info);
		Record("panel:unload:%u:%u:%u", static_cast<uint32_t>(result), static_cast<uint32_t>(info.registrationState),
		       static_cast<uint32_t>(info.presentationState));
	}
	g_context = nullptr;
	g_panels  = nullptr;
}

extern "C" __declspec(dllexport) uint64_t __cdecl PanelFixtureHandle() {
	return g_panel;
}

extern "C" __declspec(dllexport) uint32_t __cdecl PanelFixtureOpen() {
	return g_panels != nullptr ? static_cast<uint32_t>(g_panels->openPanel(g_context, g_panel))
	                           : static_cast<uint32_t>(Result::Unavailable);
}
