// HTTP fixture plugin. Queries HttpService v1 while loading, and exports
// FixtureHttpSend so the test can send once the owner is published (the
// reference send requires a published owner).
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <D2RLPlugin/context.h>
#include <D2RLPlugin/http.h>
#include <D2RLPlugin/lifecycle.h>

#include <cstdarg>
#include <cstdio>
#include <string>

#ifndef FIXTURE_ID
#define FIXTURE_ID "http.plugin"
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
	.name        = "Http fixture",
	.version     = "1.0.0",
	.author      = "Tests",
	.description = "Http service fixture",
	.flags       = static_cast<D2RL::PluginFlags>(0x0C),
	.reserved    = {},
};

const D2RL::PluginContext* g_context = nullptr;
const D2RL::HttpService*   g_http    = nullptr;

void __cdecl OnResponse(const D2RL::PluginContext* context, const D2RL::Http::Response* response, void*) noexcept {
	std::string body(static_cast<const char*>(response->body), response->bodySize);
	Record("http.response:%u:%u:%s:%d", static_cast<uint32_t>(response->result), response->statusCode, body.c_str(),
	       context == g_context ? 1 : 0);
}

D2RL::Http::Result Send(const char* url, D2RL::Http::RequestHandle* handle) {
	if (g_http == nullptr) {
		return D2RL::Http::Result::Unavailable;
	}
	const D2RL::Http::Request request {
		.structSize      = D2RL::Http::RequestSize,
		.flags           = 0,
		.method          = D2RL::Http::Method::Get,
		.timeoutMs       = 0,
		.url             = url,
		.headerCount     = 0,
		.bodySize        = 0,
		.headers         = nullptr,
		.body            = nullptr,
		.maxResponseSize = 0,
		.reserved        = 0,
	};
	return g_http->send(g_context, &request, OnResponse, nullptr, handle);
}

}

D2RL_PLUGIN_EXPORT const D2RL::PluginInfo* __cdecl D2RLoaderGetPluginInfo() noexcept {
	return &Info;
}

D2RL_PLUGIN_EXPORT bool __cdecl D2RLoaderLoadPlugin(const D2RL::PluginContext* context) noexcept {
	g_context         = context;
	const void* table = nullptr;
	const auto  query = context->QueryService(D2RL::ServiceId::Http, D2RL::HttpService::AbiVersion, &table);
	g_http            = static_cast<const D2RL::HttpService*>(table);
	Record("http.query:%u:%u:%u", static_cast<uint32_t>(query), g_http != nullptr ? g_http->serviceSize : 0,
	       g_http != nullptr ? g_http->serviceVersion : 0);
	D2RL::Http::RequestHandle handle = 1;
	const auto loadSend = Send("https://127.0.0.1/", &handle);
	Record("http.loadsend:%u:%llu", static_cast<uint32_t>(loadSend), static_cast<unsigned long long>(handle));
	return true;
}

D2RL_PLUGIN_EXPORT void __cdecl D2RLoaderUnloadPlugin() noexcept {
	Record("http.unload");
	g_context = nullptr;
	g_http    = nullptr;
}

extern "C" __declspec(dllexport) uint32_t __cdecl FixtureHttpSend(const char* url) {
	D2RL::Http::RequestHandle handle = 0;
	const auto result = Send(url, &handle);
	Record("http.send:%u:%d", static_cast<uint32_t>(result), handle != 0 ? 1 : 0);
	return static_cast<uint32_t>(result);
}
