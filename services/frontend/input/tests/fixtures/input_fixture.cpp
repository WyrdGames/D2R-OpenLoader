// Input fixture plugin. Queries InputService v1 while loading, registers one
// action bound to F5 (secondary Shift+F6) and records every result and event.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <D2RLPlugin/context.h>
#include <D2RLPlugin/input.h>
#include <D2RLPlugin/lifecycle.h>

#include <cstdarg>
#include <cstdio>

#ifndef FIXTURE_ID
#define FIXTURE_ID "input.plugin"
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
	.name        = "Input fixture",
	.version     = "1.0.0",
	.author      = "Tests",
	.description = "Input service fixture",
	.flags       = static_cast<D2RL::PluginFlags>(0x0C),
	.reserved    = {},
};

const D2RL::PluginContext* g_context = nullptr;
const D2RL::InputService*  g_input   = nullptr;
D2RL::Input::ActionHandle  g_action  = 0;
int                        g_token  = 0;

D2RL::Input::ActionResult __cdecl OnAction(const D2RL::PluginContext* context, const D2RL::Input::ActionEvent* event,
                                           void* userData) noexcept {
	Record("input.event:%u:%u:%u:%d:%d", static_cast<uint32_t>(event->kind), static_cast<uint32_t>(event->binding.key),
	       static_cast<uint32_t>(event->binding.modifier), context == g_context ? 1 : 0,
	       event->action == g_action && userData == &g_token ? 1 : 0);
	return D2RL::Input::ActionResult::Handled;
}

}

D2RL_PLUGIN_EXPORT const D2RL::PluginInfo* __cdecl D2RLoaderGetPluginInfo() noexcept {
	return &Info;
}

D2RL_PLUGIN_EXPORT bool __cdecl D2RLoaderLoadPlugin(const D2RL::PluginContext* context) noexcept {
	g_context         = context;
	const void* table = nullptr;
	const auto  query = context->QueryService(D2RL::ServiceId::Input, D2RL::InputService::AbiVersion, &table);
	g_input           = static_cast<const D2RL::InputService*>(table);
	Record("input.query:%u:%u:%u", static_cast<uint32_t>(query), g_input != nullptr ? g_input->serviceSize : 0,
	       g_input != nullptr ? g_input->serviceVersion : 0);
	if (g_input == nullptr) {
		return true;
	}

	const D2RL::Input::ActionRegistration registration {
		.structSize       = D2RL::Input::ActionRegistrationSize,
		.flags            = 0,
		.logicalId        = "toggle",
		.displayName      = "Toggle fixture",
		.category         = "",
		.defaultPrimary   = {D2RL::Input::Key::F5, D2RL::Input::Modifier::None},
		.defaultSecondary = {D2RL::Input::Key::F6, D2RL::Input::Modifier::Shift},
		.callback         = OnAction,
		.userData         = &g_token,
	};
	const auto registered = g_input->registerAction(context, &registration, &g_action);
	Record("input.register:%u:%d", static_cast<uint32_t>(registered), g_action != 0 ? 1 : 0);

	const auto duplicate = g_input->registerAction(context, &registration, nullptr);
	D2RL::Input::ActionHandle second = 0;
	const auto conflict  = g_input->registerAction(context, &registration, &second);
	Record("input.duplicate:%u:%u", static_cast<uint32_t>(duplicate), static_cast<uint32_t>(conflict));

	D2RL::Input::Binding binding {};
	const auto get = g_input->getBinding(context, g_action, D2RL::Input::BindingSlot::Secondary, &binding);
	Record("input.binding:%u:%u:%u", static_cast<uint32_t>(get), static_cast<uint32_t>(binding.key),
	       static_cast<uint32_t>(binding.modifier));
	return true;
}

D2RL_PLUGIN_EXPORT void __cdecl D2RLoaderUnloadPlugin() noexcept {
	if (g_input != nullptr) {
		D2RL::Input::Binding binding {};
		const auto get   = g_input->getBinding(g_context, g_action, D2RL::Input::BindingSlot::Primary, &binding);
		const auto unreg = g_input->unregisterAction(g_context, g_action);
		Record("input.unload:%u:%u", static_cast<uint32_t>(get), static_cast<uint32_t>(unreg));
	}
	g_context = nullptr;
	g_input   = nullptr;
	g_action  = 0;
}
