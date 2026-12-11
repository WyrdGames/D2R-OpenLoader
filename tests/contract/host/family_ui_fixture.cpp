// Plugin for the UI family tests: registers two input actions and a panel, and records what reaches them.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <D2RLPlugin/context.h>
#include <D2RLPlugin/input.h>
#include <D2RLPlugin/panels.h>
#include <D2RLPlugin/services.h>

#include <cstdarg>
#include <cstdio>

namespace {

namespace In = D2RL::Input;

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
	.name        = "Input fixture",
	.version     = "1.0.0",
	.author      = "Tests",
	.description = "UI family contract fixture",
	.flags       = static_cast<D2RL::PluginFlags>(0x0C),
	.reserved    = {},
};

// "fire" handles a press; "pass" sees the key and leaves it to the game.
In::ActionResult __cdecl OnAction(const D2RL::PluginContext*, const In::ActionEvent* event, void* userData) noexcept {
	const char* name = static_cast<const char*>(userData);
	Record("action:%s:%u", name, static_cast<uint32_t>(event->kind));
	return event->kind == In::ActionEventKind::Pressed && name[0] == 'f' ? In::ActionResult::Handled : In::ActionResult::Ignored;
}

void Register(const D2RL::InputService* input, const D2RL::PluginContext* context, const char* name, In::Key key) {
	const In::ActionRegistration registration {
		.structSize       = In::ActionRegistrationSize,
		.flags            = 0,
		.logicalId        = name,
		.displayName      = name,
		.category         = "Tests",
		.defaultPrimary   = {key, In::Modifier::None},
		.defaultSecondary = {In::Key::None, In::Modifier::None},
		.callback         = OnAction,
		.userData         = const_cast<char*>(name),
	};
	In::ActionHandle handle = In::InvalidHandle;
	Record("register:%s:%u", name, static_cast<uint32_t>(input->registerAction(context, &registration, &handle)));
}

// Stages the panel, then lets the test send the game's open message for it while it is still staged.
void RegisterPanel(const D2RL::PluginContext* context) {
	namespace Pn = D2RL::Panels;
	const void* table  = nullptr;
	const auto  result = context->QueryService(D2RL::ServiceId::Panel, 1, &table);
	Record("query:4:%u", static_cast<uint32_t>(result));
	if (result != D2RL::ServiceQueryResult::Success) {
		return;
	}
	const auto*                 panels       = static_cast<const D2RL::PanelService*>(table);
	const Pn::PanelRegistration registration = {Pn::PanelRegistrationSize, Pn::PanelFlags::None, "main"};
	Pn::RegistrationHandle      handle       = Pn::InvalidHandle;
	Record("panel:register:%u", static_cast<uint32_t>(panels->registerPanel(context, &registration, &handle)));
	const Pn::PlayerPageGridBinding binding = {Pn::PlayerPageGridBindingSize, 0, handle, 1, "Grid"};
	Record("panel:bind:%u", static_cast<uint32_t>(panels->bindPlayerPageGrid(context, &binding)));
	Record("panel:handle:%llu", static_cast<unsigned long long>(handle));
	using ProbeFn = int(__cdecl*)(const char*, const char*);
	static const auto probe = reinterpret_cast<ProbeFn>(
		reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(nullptr), "D2RLTestUiProbe")));
	if (probe != nullptr) {
		Record("panel:staged:%d", probe("OpenPanel", FIXTURE_ID "/main"));
	}
}

}

extern "C" {

__declspec(dllexport) const D2RL::PluginInfo* __cdecl D2RLoaderGetPluginInfo() noexcept {
	return &Info;
}

__declspec(dllexport) bool __cdecl D2RLoaderLoadPlugin(const D2RL::PluginContext* context) noexcept {
	const void* table  = nullptr;
	const auto  result = context->QueryService(D2RL::ServiceId::Input, 1, &table);
	Record("query:7:%u", static_cast<uint32_t>(result));
	if (result == D2RL::ServiceQueryResult::Success) {
		const auto* input = static_cast<const D2RL::InputService*>(table);
		Register(input, context, "fire", In::Key::F5);
		Register(input, context, "pass", In::Key::F6);
	}
	RegisterPanel(context);
	const void* widget = nullptr;
	Record("query:12:%u", static_cast<uint32_t>(context->QueryService(D2RL::ServiceId::Widget, 1, &widget)));
	return true;
}

__declspec(dllexport) void __cdecl D2RLoaderUnloadPlugin() noexcept {}

}
