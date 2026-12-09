// Network fixture plugin: queries Network v1 while loading, registers one
// channel and records every callback through D2RLTestRecord.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <D2RLPlugin/context.h>
#include <D2RLPlugin/lifecycle.h>
#include <D2RLPlugin/network.h>
#include <D2RLPlugin/services.h>

#include <cstdarg>
#include <cstdio>

#ifndef FIXTURE_ID
#define FIXTURE_ID "net.fixture"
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
	.name        = "Network fixture",
	.version     = "1.0.0",
	.author      = "Tests",
	.description = "Network service fixture",
	.flags       = static_cast<D2RL::PluginFlags>(0x0C),
	.reserved    = {},
};

const D2RL::PluginContext*    g_context = nullptr;
const D2RL::NetworkService*   g_network = nullptr;
D2RL::Network::ChannelHandle  g_channel = 0;

void __cdecl OnHost(const D2RL::PluginContext* context, D2RL::Network::ChannelHandle channel, D2RL::Network::PeerHandle peer,
                    uint16_t messageId, const void* data, uint32_t size, void* userData) noexcept {
	Record("host:%u:%.*s:%d", messageId, static_cast<int>(size), static_cast<const char*>(data),
	       context == g_context && userData == &g_channel ? 1 : 0);
	const auto result = g_network->sendToClient(context, channel, peer, static_cast<uint16_t>(messageId + 1), "pong", 4);
	Record("reply:%u", static_cast<uint32_t>(result));
}

void __cdecl OnClient(const D2RL::PluginContext*, D2RL::Network::ChannelHandle, uint16_t messageId, const void* data, uint32_t size,
                      void*) noexcept {
	Record("client:%u:%.*s", messageId, static_cast<int>(size), static_cast<const char*>(data));
}

void __cdecl OnConnection(const D2RL::PluginContext*, const D2RL::Network::ConnectionEvent* event, void*) noexcept {
	Record("conn:%u:%u:%d", static_cast<uint32_t>(event->state), static_cast<uint32_t>(event->reason), event->peer != 0 ? 1 : 0);
}

}

D2RL_PLUGIN_EXPORT const D2RL::PluginInfo* __cdecl D2RLoaderGetPluginInfo() noexcept {
	return &Info;
}

D2RL_PLUGIN_EXPORT bool __cdecl D2RLoaderLoadPlugin(const D2RL::PluginContext* context) noexcept {
	g_context         = context;
	const void* table = nullptr;
	const auto  query = context->QueryService(D2RL::ServiceId::Network, D2RL::NetworkService::AbiVersion, &table);
	Record("query:%u", static_cast<uint32_t>(query));
	if (query != D2RL::ServiceQueryResult::Success) {
		return true;
	}
	g_network = static_cast<const D2RL::NetworkService*>(table);
	Record("table:%u:%u", g_network->serviceSize, g_network->serviceVersion);

	D2RL::Network::ChannelRegistration registration {};
	registration.structSize         = D2RL::Network::ChannelRegistrationSize;
	registration.localChannelId     = 7;
	registration.compatibilityToken = 42;
	registration.hostMessage        = OnHost;
	registration.clientMessage      = OnClient;
	registration.connectionState    = OnConnection;
	registration.userData           = &g_channel;
	const auto result               = g_network->registerChannel(context, &registration, &g_channel);
	Record("register:%u:%llu", static_cast<uint32_t>(result), static_cast<unsigned long long>(g_channel));
	return true;
}

D2RL_PLUGIN_EXPORT void __cdecl D2RLoaderUnloadPlugin() noexcept {
	if (g_network != nullptr) {
		D2RL::Network::ChannelInfo info {};
		info.structSize   = D2RL::Network::ChannelInfoSize;
		const auto result = g_network->getChannelInfo(g_context, g_channel, &info);
		Record("unload:%u", static_cast<uint32_t>(result));
	}
	g_context = nullptr;
	g_network = nullptr;
}
