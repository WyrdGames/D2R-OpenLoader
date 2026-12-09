// Overlay test plugin: queries Overlay v1 while loading, registers a frame
// callback that draws, and records what it sees through D2RLTestRecord.
// FIXTURE_FAULT makes the callback raise an access violation.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <D2RLPlugin/context.h>
#include <D2RLPlugin/lifecycle.h>
#include <D2RLPlugin/overlay.h>
#include <D2RLPlugin/services.h>

#include <cstdarg>
#include <cstdio>

#ifndef FIXTURE_ID
#define FIXTURE_ID "overlay.fixture"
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
	.infoSize    = static_cast<uint32_t>(sizeof(D2RL::PluginInfo)),
	.abiVersion  = D2RL_PLUGIN_ABI_VERSION,
	.id          = FIXTURE_ID,
	.name        = "Overlay fixture",
	.version     = "1.0.0",
	.author      = "Tests",
	.description = "Overlay test fixture",
	.flags       = static_cast<D2RL::PluginFlags>(0x0C),
	.reserved    = {},
};

const D2RL::OverlayService*   g_overlay = nullptr;
D2RL::Overlay::CallbackHandle g_handle  = D2RL::Overlay::InvalidCallbackHandle;
int                           g_token  = 0;

void __cdecl OnFrame(const D2RL::PluginContext* context, const D2RL::Overlay::Frame* frame, void* userData) noexcept {
#ifdef FIXTURE_FAULT
	Record("fault:%s", FIXTURE_ID);
	*static_cast<volatile int*>(nullptr) = 1;
#endif
	D2RL::Overlay::LineRequest line {};
	line.structSize = D2RL::Overlay::LineRequestSize;
	line.canvas     = frame->canvas;
	line.start      = {1.0f, 2.0f};
	line.end        = {3.0f, 4.0f};
	line.color      = {1.0f, 0.0f, 0.0f, 1.0f};
	line.thickness  = 1.0f;
	const auto lineResult = g_overlay->drawLine(context, &line);

	static const char text[] = "hello";
	D2RL::Overlay::TextRequest request {};
	request.structSize = D2RL::Overlay::TextRequestSize;
	request.canvas     = frame->canvas;
	request.position   = {5.0f, 6.0f};
	request.color      = {1.0f, 1.0f, 1.0f, 1.0f};
	request.text       = text;
	request.textLength = 5;
	const auto textResult = g_overlay->drawText(context, &request);

	// Left pushed on purpose; the loader pops it after the callback.
	D2RL::Overlay::ClipRequest clip {};
	clip.structSize = D2RL::Overlay::ClipRequestSize;
	clip.canvas     = frame->canvas;
	clip.rect       = {0.0f, 0.0f, 10.0f, 10.0f};
	const auto clipResult = g_overlay->pushClip(context, &clip);

	Record("frame:%s:%llu:%u:%u:%u:%d", FIXTURE_ID, static_cast<unsigned long long>(frame->frameNumber),
	       static_cast<uint32_t>(lineResult), static_cast<uint32_t>(textResult), static_cast<uint32_t>(clipResult),
	       userData == &g_token ? 1 : 0);
}

}

D2RL_PLUGIN_EXPORT const D2RL::PluginInfo* __cdecl D2RLoaderGetPluginInfo() noexcept {
	return &Info;
}

D2RL_PLUGIN_EXPORT bool __cdecl D2RLoaderLoadPlugin(const D2RL::PluginContext* context) noexcept {
	const void* table  = nullptr;
	const auto  query  = context->QueryService(D2RL::ServiceId::Overlay, D2RL::OverlayService::AbiVersion, &table);
	g_overlay          = static_cast<const D2RL::OverlayService*>(table);
	Record("query:%s:%u", FIXTURE_ID, static_cast<uint32_t>(query));
	if (g_overlay == nullptr) {
		return false;
	}
	D2RL::Overlay::CallbackRegistration registration {};
	registration.structSize = D2RL::Overlay::CallbackRegistrationSize;
	registration.phase      = D2RL::Overlay::Phase::AfterGameUi;
	registration.callback   = OnFrame;
	registration.userData   = &g_token;
	const auto result       = g_overlay->registerFrameCallback(context, &registration, &g_handle);
	Record("register:%s:%u:%llu", FIXTURE_ID, static_cast<uint32_t>(result), static_cast<unsigned long long>(g_handle));
	return result == D2RL::Overlay::Result::Success;
}

D2RL_PLUGIN_EXPORT void __cdecl D2RLoaderUnloadPlugin() noexcept {
	Record("unload:%s", FIXTURE_ID);
}
