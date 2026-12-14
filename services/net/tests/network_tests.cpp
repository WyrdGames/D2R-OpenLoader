#include "frontend_test.h"

#include <openloader/frontend/network.h>

#include FIXTURE_PATHS_HEADER

#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>

using namespace openloader::frontend;
using namespace openloader::frontend::test;
using D2RL::Network::ChannelHandle;
using D2RL::Network::ConnectionState;
using D2RL::Network::PeerHandle;
using D2RL::Network::RejectionReason;
using D2RL::Network::Result;

namespace {

constexpr uint64_t Second = 1'000'000'000ull;
constexpr uint64_t Token  = 0x1122334455667788ull;

struct FakeGame final : NetworkGame {
	NetworkReceiver*                                    receiver = nullptr;
	NetworkSession                                      session {NetworkRole::Local, 1, false};
	std::vector<std::vector<uint8_t>>                   toHost;
	std::vector<std::pair<uint32_t, std::vector<uint8_t>>> toClient;
	bool                                                sendOk     = true;
	uint64_t                                            now        = 100 * Second;
	bool                                                gameThread = true;
	std::map<uint32_t, D2RL::PlayerHandle>              players;
	std::vector<uint32_t>                               resolved;

	void Bind(NetworkReceiver* r) noexcept override { receiver = r; }
	NetworkSession Session() noexcept override { return session; }
	bool SendToHost(const uint8_t* p, size_t n) noexcept override {
		if (!sendOk) {
			return false;
		}
		toHost.emplace_back(p, p + n);
		return true;
	}
	bool SendToClient(uint32_t id, const uint8_t* p, size_t n) noexcept override {
		if (!sendOk) {
			return false;
		}
		toClient.emplace_back(id, std::vector<uint8_t>(p, p + n));
		return true;
	}
	uint64_t NowNs() noexcept override { return now; }
	bool OnGameThreadWithGame() noexcept override { return gameThread; }
	Result ResolvePeerPlayer(const openloader::core::OwnerKey&, uint32_t clientId, D2RL::PlayerHandle* player) noexcept override {
		resolved.push_back(clientId);
		const auto it = players.find(clientId);
		if (it == players.end()) {
			return Result::NotConnected;
		}
		*player = it->second;
		return Result::Success;
	}
};

// Callback log shared by the unit tests.
std::vector<std::string>                                                    g_events;
std::function<void(const D2RL::PluginContext*, ChannelHandle, PeerHandle)>  g_onHost;
std::function<void(const D2RL::PluginContext*, ChannelHandle)>              g_onClient;

std::string Text(const void* data, uint32_t size) {
	return size == 0 ? std::string() : std::string(static_cast<const char*>(data), size);
}

void __cdecl OnHost(const D2RL::PluginContext* context, ChannelHandle channel, PeerHandle peer, uint16_t messageId, const void* data,
                    uint32_t size, void*) noexcept {
	g_events.push_back("host:" + std::to_string(peer) + ":" + std::to_string(messageId) + ":" + Text(data, size));
	if (g_onHost) {
		g_onHost(context, channel, peer);
	}
}

void __cdecl OnClient(const D2RL::PluginContext* context, ChannelHandle channel, uint16_t messageId, const void* data, uint32_t size,
                      void*) noexcept {
	g_events.push_back("client:" + std::to_string(messageId) + ":" + Text(data, size));
	if (g_onClient) {
		g_onClient(context, channel);
	}
}

void __cdecl OnConnection(const D2RL::PluginContext*, const D2RL::Network::ConnectionEvent* event, void*) noexcept {
	g_events.push_back("conn:" + std::to_string(static_cast<uint32_t>(event->state)) + ":" +
	                   std::to_string(static_cast<uint32_t>(event->reason)) + ":" + std::to_string(event->peer));
}

void __cdecl OnHostFault(const D2RL::PluginContext*, ChannelHandle, PeerHandle, uint16_t, const void*, uint32_t, void*) noexcept {
	*static_cast<volatile int*>(nullptr) = 1;
}

bool HasEvent(const std::string& event) {
	for (const auto& line : g_events) {
		if (line == event) {
			return true;
		}
	}
	return false;
}

D2RL::Network::ChannelRegistration Registration(uint16_t localId, uint64_t token = Token) {
	D2RL::Network::ChannelRegistration registration {};
	registration.structSize         = D2RL::Network::ChannelRegistrationSize;
	registration.localChannelId     = localId;
	registration.compatibilityToken = token;
	registration.hostMessage        = OnHost;
	registration.clientMessage      = OnClient;
	registration.connectionState    = OnConnection;
	return registration;
}

struct Rig {
	Host                        host;
	FakeGame                    game;
	NetworkProvider             provider {game};
	const D2RL::NetworkService* net = nullptr;

	Rig() {
		g_events.clear();
		g_onHost   = nullptr;
		g_onClient = nullptr;
		CHECK(provider.AttachTo(*host.core));
		net = static_cast<const D2RL::NetworkService*>(provider.Table());
	}
	~Rig() {
		g_onHost   = nullptr;
		g_onClient = nullptr;
	}
};

// A loading owner with a load scope; Publish moves it to Published.
struct Plugin {
	Host&     host;
	FakeOwner owner;

	Plugin(Host& h, std::string id, D2RL::LoadScope scope = D2RL::LoadScope::Mod) : host(h), owner(*h.core, std::move(id), false) {
		owner.context.loadScope = scope;
	}
	const D2RL::PluginContext* ctx() const { return &owner.context; }
	void Publish() { CHECK(host.core->Owners().Publish(owner.key)); }
};

ChannelHandle RegisterPublished(Rig& rig, Plugin& plugin, uint16_t localId = 7, uint64_t token = Token) {
	const auto    registration = Registration(localId, token);
	ChannelHandle handle       = 0;
	CHECK_EQ(rig.net->registerChannel(plugin.ctx(), &registration, &handle), Result::Success);
	CHECK(handle != 0);
	plugin.Publish();
	return handle;
}

void Put16(std::vector<uint8_t>& out, uint16_t v) {
	out.push_back(static_cast<uint8_t>(v));
	out.push_back(static_cast<uint8_t>(v >> 8));
}

void Put32(std::vector<uint8_t>& out, uint32_t v) {
	for (int i = 0; i < 4; ++i) {
		out.push_back(static_cast<uint8_t>(v >> (8 * i)));
	}
}

uint16_t Get16(const std::vector<uint8_t>& p, size_t at) {
	return static_cast<uint16_t>(p[at] | (p[at + 1] << 8));
}

uint32_t Get32(const std::vector<uint8_t>& p, size_t at) {
	return static_cast<uint32_t>(p[at]) | (static_cast<uint32_t>(p[at + 1]) << 8) | (static_cast<uint32_t>(p[at + 2]) << 16) |
	       (static_cast<uint32_t>(p[at + 3]) << 24);
}

std::vector<uint8_t> Packet(uint8_t kind, uint16_t channel, uint16_t messageId, uint32_t sequence, const std::vector<uint8_t>& payload) {
	std::vector<uint8_t> out {'D', '2', 'R', 'L', 1, kind, 0, 0};
	Put16(out, channel);
	Put16(out, messageId);
	Put32(out, sequence);
	Put16(out, static_cast<uint16_t>(payload.size()));
	out.insert(out.end(), payload.begin(), payload.end());
	return out;
}

std::vector<uint8_t> ConnectPayload(const std::string& id, uint8_t scope, uint16_t localId, uint64_t token, uint32_t attempt) {
	std::vector<uint8_t> out;
	// Reference layout: id length, scope, local id, token, attempt, id.
	out.push_back(static_cast<uint8_t>(id.size()));
	out.push_back(scope);
	Put16(out, localId);
	Put32(out, static_cast<uint32_t>(token));
	Put32(out, static_cast<uint32_t>(token >> 32));
	Put32(out, attempt);
	out.insert(out.end(), id.begin(), id.end());
	return out;
}

std::vector<uint8_t> Payload(const std::vector<uint8_t>& packet) {
	return std::vector<uint8_t>(packet.begin() + 0x12, packet.end());
}

void Receive(Rig& rig, uint32_t clientId, const std::vector<uint8_t>& packet) {
	rig.game.receiver->ReceiveFromClient(clientId, packet.data(), packet.size());
}

void ReceiveHost(Rig& rig, const std::vector<uint8_t>& packet) {
	rig.game.receiver->ReceiveFromHost(packet.data(), packet.size());
}

// Host role: client `clientId` connects to the plugin channel; returns the
// accepted host channel id.
uint16_t ConnectRemote(Rig& rig, const std::string& id, uint16_t localId, uint32_t clientId, uint32_t attempt, uint64_t token = Token) {
	rig.game.toClient.clear();
	Receive(rig, clientId, Packet(1, 0, 0, 0, ConnectPayload(id, 1, localId, token, attempt)));
	CHECK_EQ(rig.game.toClient.size(), size_t {1});
	const auto& [to, packet] = rig.game.toClient[0];
	CHECK_EQ(to, clientId);
	CHECK_EQ(packet[5], uint8_t {2});
	CHECK_EQ(Get16(packet, 0x12), localId);
	CHECK_EQ(Get32(packet, 0x16), attempt);
	return Get16(packet, 0x14);
}

PeerHandle LastPeer() {
	// The host callback line is host:<peer>:...
	for (auto it = g_events.rbegin(); it != g_events.rend(); ++it) {
		if (it->rfind("host:", 0) == 0) {
			return std::stoull(it->substr(5, it->find(':', 5) - 5));
		}
	}
	return 0;
}

}

FRONTEND_TEST(table_layout) {
	Rig rig;
	CHECK_EQ(rig.net->serviceSize, uint32_t {64});
	CHECK_EQ(rig.net->serviceVersion, uint32_t {1});
	CHECK(rig.provider.Id() == D2RL::ServiceId::Network);
	FakeOwner   owner(*rig.host.core, "net.query");
	const void* table = nullptr;
	CHECK(rig.host.core->Services().Query(&owner.context, D2RL::ServiceId::Network, 1, &table) == D2RL::ServiceQueryResult::Success);
	CHECK(table == rig.provider.Table());
	CHECK(rig.host.core->Services().Query(&owner.context, D2RL::ServiceId::Network, 2, &table) ==
	      D2RL::ServiceQueryResult::UnsupportedVersion);
	rig.provider.Detach();
	ChannelHandle handle = 0;
	const auto    reg    = Registration(7);
	CHECK_EQ(rig.net->registerChannel(&owner.context, &reg, &handle), Result::Unavailable);
}

FRONTEND_TEST(register_validation) {
	Rig           rig;
	Plugin        plugin(rig.host, "net.a");
	ChannelHandle handle = 99;
	auto          reg    = Registration(7);

	CHECK_EQ(rig.net->registerChannel(nullptr, &reg, &handle), Result::InvalidArgument);
	CHECK_EQ(handle, ChannelHandle {99});
	CHECK_EQ(rig.net->registerChannel(plugin.ctx(), nullptr, &handle), Result::InvalidArgument);
	CHECK_EQ(rig.net->registerChannel(plugin.ctx(), &reg, nullptr), Result::InvalidArgument);

	auto bad       = reg;
	bad.structSize = 48;
	CHECK_EQ(rig.net->registerChannel(plugin.ctx(), &bad, &handle), Result::InvalidArgument);
	CHECK_EQ(handle, ChannelHandle {0});
	bad       = reg;
	bad.flags = 1;
	CHECK_EQ(rig.net->registerChannel(plugin.ctx(), &bad, &handle), Result::InvalidArgument);
	bad          = reg;
	bad.reserved = 1;
	CHECK_EQ(rig.net->registerChannel(plugin.ctx(), &bad, &handle), Result::InvalidArgument);
	bad           = reg;
	bad.reserved2 = 1;
	CHECK_EQ(rig.net->registerChannel(plugin.ctx(), &bad, &handle), Result::InvalidArgument);
	bad                = reg;
	bad.localChannelId = 0;
	CHECK_EQ(rig.net->registerChannel(plugin.ctx(), &bad, &handle), Result::InvalidArgument);
	bad               = reg;
	bad.hostMessage   = nullptr;
	bad.clientMessage = nullptr;
	CHECK_EQ(rig.net->registerChannel(plugin.ctx(), &bad, &handle), Result::InvalidArgument);

	// One callback is enough.
	bad             = reg;
	bad.hostMessage = nullptr;
	bad.localChannelId = 8;
	CHECK_EQ(rig.net->registerChannel(plugin.ctx(), &bad, &handle), Result::Success);

	// Load scope must be Mod or Global.
	Plugin noScope(rig.host, "net.noscope", static_cast<D2RL::LoadScope>(0));
	CHECK_EQ(rig.net->registerChannel(noScope.ctx(), &reg, &handle), Result::InvalidArgument);

	// Plugin ids of 64 characters or more are rejected.
	Plugin longId(rig.host, std::string(64, 'a'));
	CHECK_EQ(rig.net->registerChannel(longId.ctx(), &reg, &handle), Result::InvalidArgument);
	Plugin maxId(rig.host, std::string(63, 'a'));
	CHECK_EQ(rig.net->registerChannel(maxId.ctx(), &reg, &handle), Result::Success);

	CHECK_EQ(rig.net->registerChannel(plugin.ctx(), &reg, &handle), Result::Success);
	const ChannelHandle first = handle;
	CHECK(first != 0);
	CHECK_EQ(rig.net->registerChannel(plugin.ctx(), &reg, &handle), Result::Conflict);
	CHECK_EQ(handle, ChannelHandle {0});

	// Same id and number in the other scope, and another plugin with the same number.
	Plugin global(rig.host, "net.a", D2RL::LoadScope::Global);
	CHECK_EQ(rig.net->registerChannel(global.ctx(), &reg, &handle), Result::Success);
	CHECK(handle != first);
	Plugin other(rig.host, "net.b");
	CHECK_EQ(rig.net->registerChannel(other.ctx(), &reg, &handle), Result::Success);
	CHECK_EQ(rig.provider.ChannelCount(), size_t {5});
}

FRONTEND_TEST(register_owner_states) {
	Rig                 rig;
	D2RL::PluginContext stranger {};
	stranger.pluginId  = "net.stranger";
	stranger.loadScope = D2RL::LoadScope::Mod;
	ChannelHandle handle = 0;
	const auto    reg    = Registration(7);
	CHECK_EQ(rig.net->registerChannel(&stranger, &reg, &handle), Result::OwnerInactive);

	// Registration is only open while the owner is loading.
	Plugin plugin(rig.host, "net.a");
	plugin.Publish();
	CHECK_EQ(rig.net->registerChannel(plugin.ctx(), &reg, &handle), Result::Busy);
	CHECK(rig.host.core->Owners().QuiescePublished(plugin.owner.key));
	CHECK_EQ(rig.net->registerChannel(plugin.ctx(), &reg, &handle), Result::OwnerInactive);
}

FRONTEND_TEST(unregister_paths) {
	Rig                 rig;
	Plugin              plugin(rig.host, "net.a");
	Plugin              other(rig.host, "net.b");
	const ChannelHandle handle = RegisterPublished(rig, plugin);
	other.Publish();

	CHECK_EQ(rig.net->unregisterChannel(nullptr, handle), Result::InvalidArgument);
	CHECK_EQ(rig.net->unregisterChannel(plugin.ctx(), 0), Result::InvalidArgument);
	D2RL::PluginContext stranger {};
	CHECK_EQ(rig.net->unregisterChannel(&stranger, handle), Result::OwnerInactive);
	CHECK_EQ(rig.net->unregisterChannel(plugin.ctx(), handle + 100), Result::NotFound);
	CHECK_EQ(rig.net->unregisterChannel(other.ctx(), handle), Result::OwnerMismatch);

	// Host role: a connected client gets a close packet.
	rig.game.session = {NetworkRole::Host, 1, true};
	const uint16_t hostId = ConnectRemote(rig, "net.a", 7, 9, 1);
	CHECK_EQ(rig.provider.PeerCount(), size_t {1});
	rig.game.toClient.clear();
	CHECK_EQ(rig.net->unregisterChannel(plugin.ctx(), handle), Result::Success);
	CHECK_EQ(rig.provider.ChannelCount(), size_t {0});
	CHECK_EQ(rig.provider.PeerCount(), size_t {0});
	CHECK_EQ(rig.game.toClient.size(), size_t {1});
	CHECK_EQ(rig.game.toClient[0].second[5], uint8_t {5});
	CHECK_EQ(Get16(rig.game.toClient[0].second, 8), hostId);
	CHECK_EQ(rig.net->unregisterChannel(plugin.ctx(), handle), Result::NotFound);

	// Allowed during teardown (states 3 and 4).
	Plugin              late(rig.host, "net.late");
	const ChannelHandle lateHandle = RegisterPublished(rig, late);
	(void)lateHandle;
	CHECK(rig.host.core->Owners().QuiescePublished(late.owner.key));
	// Quiesce keeps the record in the Closing stage, so unregister finds it.
	CHECK_EQ(rig.net->unregisterChannel(late.ctx(), lateHandle), Result::Success);
}

FRONTEND_TEST(channel_info) {
	Rig           rig;
	Plugin        plugin(rig.host, "net.a");
	Plugin        other(rig.host, "net.b");
	ChannelHandle handle = 0;
	const auto    reg    = Registration(7);
	CHECK_EQ(rig.net->registerChannel(plugin.ctx(), &reg, &handle), Result::Success);

	D2RL::Network::ChannelInfo info {};
	info.structSize = D2RL::Network::ChannelInfoSize;
	CHECK_EQ(rig.net->getChannelInfo(nullptr, handle, &info), Result::InvalidArgument);
	CHECK_EQ(rig.net->getChannelInfo(plugin.ctx(), 0, &info), Result::InvalidArgument);
	CHECK_EQ(rig.net->getChannelInfo(plugin.ctx(), handle, nullptr), Result::InvalidArgument);
	info.structSize = 47;
	CHECK_EQ(rig.net->getChannelInfo(plugin.ctx(), handle, &info), Result::InvalidArgument);
	info.structSize = D2RL::Network::ChannelInfoSize;
	D2RL::PluginContext stranger {};
	CHECK_EQ(rig.net->getChannelInfo(&stranger, handle, &info), Result::OwnerInactive);
	CHECK_EQ(rig.net->getChannelInfo(plugin.ctx(), handle + 1, &info), Result::NotFound);
	CHECK_EQ(rig.net->getChannelInfo(other.ctx(), handle, &info), Result::OwnerMismatch);

	CHECK_EQ(rig.net->getChannelInfo(plugin.ctx(), handle, &info), Result::Success);
	CHECK_EQ(info.structSize, D2RL::Network::ChannelInfoSize);
	CHECK_EQ(info.flags, uint32_t {0});
	CHECK_EQ(info.handle, handle);
	CHECK_EQ(info.ownerGeneration, plugin.owner.key.generation);
	CHECK_EQ(info.compatibilityToken, Token);
	CHECK_EQ(info.localChannelId, uint16_t {7});
	CHECK(info.state == D2RL::Network::ChannelState::Staged);
	CHECK(info.connectionState == ConnectionState::Disconnected);
	CHECK(info.rejectionReason == RejectionReason::None);

	plugin.Publish();
	CHECK_EQ(rig.net->getChannelInfo(plugin.ctx(), handle, &info), Result::Success);
	CHECK(info.state == D2RL::Network::ChannelState::Active);

	// A 48-byte caller gets 48 bytes; reserved2 stays untouched.
	D2RL::Network::ChannelInfo small {};
	std::memset(&small, 0xab, sizeof(small));
	small.structSize = 48;
	CHECK_EQ(rig.net->getChannelInfo(plugin.ctx(), handle, &small), Result::Success);
	CHECK_EQ(small.structSize, D2RL::Network::ChannelInfoSize);
	CHECK_EQ(small.reserved2, uint32_t {0xabababab});
	CHECK_EQ(small.handle, handle);
}

FRONTEND_TEST(connect_local) {
	Rig           rig;
	Plugin        plugin(rig.host, "net.a");
	ChannelHandle handle = 0;
	const auto    reg    = Registration(7);
	CHECK_EQ(rig.net->registerChannel(plugin.ctx(), &reg, &handle), Result::Success);

	CHECK_EQ(rig.net->connectToHost(nullptr, handle), Result::InvalidArgument);
	CHECK_EQ(rig.net->connectToHost(plugin.ctx(), 0), Result::InvalidArgument);
	// Staged channel: owner still loading.
	CHECK_EQ(rig.net->connectToHost(plugin.ctx(), handle), Result::Busy);
	plugin.Publish();

	rig.game.session.role = NetworkRole::None;
	CHECK_EQ(rig.net->connectToHost(plugin.ctx(), handle), Result::Unavailable);
	rig.game.session.role = NetworkRole::Local;
	CHECK_EQ(rig.net->connectToHost(plugin.ctx(), handle + 1), Result::NotFound);
	Plugin other(rig.host, "net.b");
	other.Publish();
	CHECK_EQ(rig.net->connectToHost(other.ctx(), handle), Result::OwnerMismatch);
	D2RL::PluginContext stranger {};
	CHECK_EQ(rig.net->connectToHost(&stranger, handle), Result::OwnerInactive);

	g_events.clear();
	CHECK_EQ(rig.net->connectToHost(plugin.ctx(), handle), Result::Success);
	CHECK_EQ(g_events.size(), size_t {1});
	CHECK(g_events[0].rfind("conn:2:0:", 0) == 0);
	CHECK(g_events[0] != "conn:2:0:0");
	CHECK(rig.game.toHost.empty());
	CHECK_EQ(rig.net->connectToHost(plugin.ctx(), handle), Result::Success);
	CHECK_EQ(g_events.size(), size_t {1});

	// Host role connects the same way.
	Plugin              hostPlugin(rig.host, "net.h");
	const ChannelHandle hostHandle = RegisterPublished(rig, hostPlugin);
	rig.game.session.role          = NetworkRole::Host;
	CHECK_EQ(rig.net->connectToHost(hostPlugin.ctx(), hostHandle), Result::Success);
	D2RL::Network::ChannelInfo info {};
	info.structSize = sizeof(info);
	CHECK_EQ(rig.net->getChannelInfo(hostPlugin.ctx(), hostHandle, &info), Result::Success);
	CHECK(info.connectionState == ConnectionState::Connected);
}

FRONTEND_TEST(connect_client) {
	Rig                 rig;
	Plugin              plugin(rig.host, "net.a");
	const ChannelHandle handle = RegisterPublished(rig, plugin);

	rig.game.session = {NetworkRole::Client, 5, false};
	CHECK_EQ(rig.net->connectToHost(plugin.ctx(), handle), Result::Unavailable);
	rig.game.session.hasTransport = true;

	g_events.clear();
	CHECK_EQ(rig.net->connectToHost(plugin.ctx(), handle), Result::Success);
	CHECK(HasEvent("conn:1:0:0"));
	CHECK_EQ(rig.game.toHost.size(), size_t {1});
	const auto& request = rig.game.toHost[0];
	CHECK_EQ(request[5], uint8_t {1});
	CHECK_EQ(Get16(request, 8), uint16_t {0});
	const auto payload = Payload(request);
	CHECK(payload == ConnectPayload("net.a", 1, 7, Token, Get32(payload, 12)));
	const uint32_t attempt = Get32(payload, 12);
	CHECK(attempt != 0);

	// Retry gate: 0.5 s. A retry resends the same attempt without a new
	// Connecting event.
	CHECK_EQ(rig.net->connectToHost(plugin.ctx(), handle), Result::Busy);
	rig.game.now += Second / 2;
	g_events.clear();
	CHECK_EQ(rig.net->connectToHost(plugin.ctx(), handle), Result::Success);
	CHECK(g_events.empty());
	CHECK_EQ(rig.game.toHost.size(), size_t {2});
	CHECK(rig.game.toHost[1] == rig.game.toHost[0]);

	// An accept for another attempt is ignored; the current one connects.
	std::vector<uint8_t> accept;
	Put16(accept, 7);
	Put16(accept, 40);
	Put32(accept, attempt + 1);
	ReceiveHost(rig, Packet(2, 0, 0, 0, accept));
	D2RL::Network::ChannelInfo info {};
	info.structSize = sizeof(info);
	CHECK_EQ(rig.net->getChannelInfo(plugin.ctx(), handle, &info), Result::Success);
	CHECK(info.connectionState == ConnectionState::Connecting);
	accept.clear();
	Put16(accept, 7);
	Put16(accept, 40);
	Put32(accept, attempt);
	g_events.clear();
	ReceiveHost(rig, Packet(2, 0, 0, 0, accept));
	CHECK_EQ(g_events.size(), size_t {1});
	CHECK(g_events[0].rfind("conn:2:0:", 0) == 0);
	CHECK_EQ(rig.net->connectToHost(plugin.ctx(), handle), Result::Success);

	// Reject on a second channel, then a send failure on a third.
	Plugin              second(rig.host, "net.b");
	const ChannelHandle h2 = RegisterPublished(rig, second, 3);
	CHECK_EQ(rig.net->connectToHost(second.ctx(), h2), Result::Success);
	const uint32_t       attempt3 = Get32(rig.game.toHost.back(), 0x12 + 12);
	std::vector<uint8_t> reject;
	Put16(reject, 3);
	reject.push_back(4);
	reject.push_back(0);
	Put32(reject, attempt3);
	g_events.clear();
	ReceiveHost(rig, Packet(3, 0, 0, 0, reject));
	CHECK(HasEvent("conn:3:4:0"));

	Plugin              third(rig.host, "net.c");
	const ChannelHandle h3 = RegisterPublished(rig, third, 4);
	rig.game.sendOk        = false;
	g_events.clear();
	CHECK_EQ(rig.net->connectToHost(third.ctx(), h3), Result::Unavailable);
	// The Connecting event is superseded before dispatch (serial check).
	CHECK(!HasEvent("conn:1:0:0"));
	CHECK(HasEvent("conn:3:6:0"));
}

FRONTEND_TEST(connect_client_timeout) {
	Rig                 rig;
	Plugin              plugin(rig.host, "net.a");
	const ChannelHandle handle = RegisterPublished(rig, plugin);
	rig.game.session           = {NetworkRole::Client, 5, true};
	CHECK_EQ(rig.net->connectToHost(plugin.ctx(), handle), Result::Success);
	g_events.clear();
	rig.game.now += 5 * Second - 1;
	rig.provider.Pump();
	CHECK(g_events.empty());
	rig.game.now += 1;
	rig.provider.Pump();
	CHECK(HasEvent("conn:3:6:0"));
}

FRONTEND_TEST(session_transport_change) {
	Rig                 rig;
	Plugin              plugin(rig.host, "net.a");
	const ChannelHandle handle = RegisterPublished(rig, plugin);
	rig.game.session           = {NetworkRole::Client, 5, true, 0x1000};
	CHECK_EQ(rig.net->connectToHost(plugin.ctx(), handle), Result::Success);
	std::vector<uint8_t> accept;
	Put16(accept, 7);
	Put16(accept, 40);
	Put32(accept, Get32(rig.game.toHost[0], 0x12 + 12));
	ReceiveHost(rig, Packet(2, 0, 0, 0, accept));
	CHECK_EQ(rig.net->sendToHost(plugin.ctx(), handle, 1, "x", 1), Result::Success);

	// Another transport object is a new session ( compares,
	// even though a transport is still present.
	rig.game.session.transport = 0x2000;
	g_events.clear();
	CHECK_EQ(rig.net->sendToHost(plugin.ctx(), handle, 1, "x", 1), Result::NotConnected);
	CHECK(HasEvent("conn:0:0:0"));
}

FRONTEND_TEST(accept_reject_header_rules) {
	Rig                 rig;
	Plugin              plugin(rig.host, "net.a");
	const ChannelHandle handle = RegisterPublished(rig, plugin);
	rig.game.session           = {NetworkRole::Client, 5, true};
	CHECK_EQ(rig.net->connectToHost(plugin.ctx(), handle), Result::Success);
	const uint32_t attempt = Get32(rig.game.toHost[0], 0x12 + 12);
	D2RL::Network::ChannelInfo info {};
	info.structSize = sizeof(info);

	// drop an accept or reject whose header carries a
	// channel, message id or sequence.
	std::vector<uint8_t> reject;
	Put16(reject, 7);
	reject.push_back(4);
	reject.push_back(0);
	Put32(reject, attempt);
	std::vector<uint8_t> accept;
	Put16(accept, 7);
	Put16(accept, 40);
	Put32(accept, attempt);
	g_events.clear();
	ReceiveHost(rig, Packet(3, 1, 0, 0, reject));
	ReceiveHost(rig, Packet(2, 1, 0, 0, accept));
	ReceiveHost(rig, Packet(2, 0, 1, 0, accept));
	ReceiveHost(rig, Packet(2, 0, 0, 1, accept));
	CHECK(g_events.empty());
	CHECK_EQ(rig.net->getChannelInfo(plugin.ctx(), handle, &info), Result::Success);
	CHECK(info.connectionState == ConnectionState::Connecting);

	ReceiveHost(rig, Packet(2, 0, 0, 0, accept));
	CHECK_EQ(rig.net->getChannelInfo(plugin.ctx(), handle, &info), Result::Success);
	CHECK(info.connectionState == ConnectionState::Connected);
}

FRONTEND_TEST(unregister_after_quiesce) {
	Rig                 rig;
	Plugin              plugin(rig.host, "net.a");
	const ChannelHandle handle = RegisterPublished(rig, plugin);
	rig.game.session           = {NetworkRole::Client, 5, true};
	CHECK_EQ(rig.net->connectToHost(plugin.ctx(), handle), Result::Success);
	std::vector<uint8_t> accept;
	Put16(accept, 7);
	Put16(accept, 40);
	Put32(accept, Get32(rig.game.toHost[0], 0x12 + 12));
	ReceiveHost(rig, Packet(2, 0, 0, 0, accept));

	// Quiesce sends the close once; the later unregister sends nothing.
	rig.game.toHost.clear();
	CHECK(rig.host.core->Owners().Drain(plugin.owner.key));
	CHECK_EQ(rig.game.toHost.size(), size_t {1});
	CHECK_EQ(rig.net->unregisterChannel(plugin.ctx(), handle), Result::Success);
	CHECK_EQ(rig.game.toHost.size(), size_t {1});
	CHECK_EQ(rig.provider.ChannelCount(), size_t {0});
}

FRONTEND_TEST(client_receive) {
	Rig                 rig;
	Plugin              plugin(rig.host, "net.a");
	const ChannelHandle handle = RegisterPublished(rig, plugin);
	rig.game.session           = {NetworkRole::Client, 5, true};
	CHECK_EQ(rig.net->connectToHost(plugin.ctx(), handle), Result::Success);
	const uint32_t       attempt = Get32(rig.game.toHost[0], 0x12 + 12);
	std::vector<uint8_t> accept;
	Put16(accept, 7);
	Put16(accept, 40);
	Put32(accept, attempt);
	ReceiveHost(rig, Packet(2, 0, 0, 0, accept));

	g_events.clear();
	ReceiveHost(rig, Packet(4, 40, 12, 1, {'h', 'i'}));
	CHECK(HasEvent("client:12:hi"));
	ReceiveHost(rig, Packet(4, 41, 12, 1, {'n', 'o'}));
	CHECK_EQ(g_events.size(), size_t {1});
	// Host data must carry the next expected sequence.
	ReceiveHost(rig, Packet(4, 40, 12, 1, {'n', 'o'}));
	ReceiveHost(rig, Packet(4, 40, 12, 3, {'n', 'o'}));
	CHECK_EQ(g_events.size(), size_t {1});
	ReceiveHost(rig, Packet(4, 40, 12, 2, {'o', 'k'}));
	CHECK(HasEvent("client:12:ok"));

	// Close: disconnected with RegistrationClosed and no answer to the host
	//. A close with a message id is malformed and ignored.
	rig.game.toHost.clear();
	g_events.clear();
	ReceiveHost(rig, Packet(5, 40, 1, 0, {}));
	CHECK(g_events.empty());
	ReceiveHost(rig, Packet(5, 40, 0, 0, {}));
	CHECK(HasEvent("conn:0:7:0"));
	CHECK(rig.game.toHost.empty());

	// Host packets are ignored outside the client role.
	rig.game.session = {NetworkRole::Host, 5, true};
	g_events.clear();
	ReceiveHost(rig, Packet(4, 40, 12, 1, {'h', 'i'}));
	CHECK(!HasEvent("client:12:hi"));
}

FRONTEND_TEST(send_to_host_validation) {
	Rig           rig;
	Plugin        plugin(rig.host, "net.a");
	ChannelHandle handle = 0;
	const auto    reg    = Registration(7);
	CHECK_EQ(rig.net->registerChannel(plugin.ctx(), &reg, &handle), Result::Success);
	uint8_t data[225] {};

	CHECK_EQ(rig.net->sendToHost(nullptr, handle, 1, data, 1), Result::InvalidArgument);
	CHECK_EQ(rig.net->sendToHost(plugin.ctx(), 0, 1, data, 1), Result::InvalidArgument);
	CHECK_EQ(rig.net->sendToHost(nullptr, handle, 1, data, 225), Result::InvalidArgument);
	CHECK_EQ(rig.net->sendToHost(plugin.ctx(), handle, 1, data, 225), Result::PayloadTooLarge);
	CHECK_EQ(rig.net->sendToHost(plugin.ctx(), handle, 1, nullptr, 225), Result::PayloadTooLarge);
	CHECK_EQ(rig.net->sendToHost(plugin.ctx(), handle, 1, nullptr, 1), Result::InvalidArgument);
	CHECK_EQ(rig.net->sendToHost(plugin.ctx(), handle, 1, reinterpret_cast<const void*>(uintptr_t {0x10}), 4), Result::CallbackFault);
	D2RL::PluginContext stranger {};
	CHECK_EQ(rig.net->sendToHost(&stranger, handle, 1, data, 1), Result::OwnerInactive);
	// Staged channel.
	CHECK_EQ(rig.net->sendToHost(plugin.ctx(), handle, 1, data, 1), Result::OwnerInactive);
	plugin.Publish();
	rig.game.session.role = NetworkRole::None;
	CHECK_EQ(rig.net->sendToHost(plugin.ctx(), handle, 1, data, 1), Result::Unavailable);
	rig.game.session.role = NetworkRole::Local;
	CHECK_EQ(rig.net->sendToHost(plugin.ctx(), handle + 1, 1, data, 1), Result::NotFound);
	Plugin other(rig.host, "net.b");
	other.Publish();
	CHECK_EQ(rig.net->sendToHost(other.ctx(), handle, 1, data, 1), Result::OwnerMismatch);
	CHECK_EQ(rig.net->sendToHost(plugin.ctx(), handle, 1, data, 1), Result::NotConnected);

	// Local delivery as a host message from the local peer; empty payload allowed.
	CHECK_EQ(rig.net->connectToHost(plugin.ctx(), handle), Result::Success);
	g_events.clear();
	CHECK_EQ(rig.net->sendToHost(plugin.ctx(), handle, 3, "abc", 3), Result::Success);
	CHECK_EQ(rig.net->sendToHost(plugin.ctx(), handle, 4, nullptr, 0), Result::Success);
	CHECK_EQ(g_events.size(), size_t {2});
	CHECK(g_events[0].rfind("host:", 0) == 0 && g_events[0].find(":3:abc") != std::string::npos);
	CHECK(g_events[1].find(":4:") != std::string::npos);
	CHECK_EQ(rig.net->sendToHost(plugin.ctx(), handle, 1, data, 224), Result::Success);
}

FRONTEND_TEST(send_to_host_client_role) {
	Rig                 rig;
	Plugin              plugin(rig.host, "net.a");
	const ChannelHandle handle = RegisterPublished(rig, plugin);
	rig.game.session           = {NetworkRole::Client, 5, true};
	CHECK_EQ(rig.net->connectToHost(plugin.ctx(), handle), Result::Success);
	const uint32_t       attempt = Get32(rig.game.toHost[0], 0x12 + 12);
	std::vector<uint8_t> accept;
	Put16(accept, 7);
	Put16(accept, 40);
	Put32(accept, attempt);
	ReceiveHost(rig, Packet(2, 0, 0, 0, accept));

	rig.game.toHost.clear();
	CHECK_EQ(rig.net->sendToHost(plugin.ctx(), handle, 9, "xy", 2), Result::Success);
	CHECK_EQ(rig.net->sendToHost(plugin.ctx(), handle, 9, "z", 1), Result::Success);
	CHECK_EQ(rig.game.toHost.size(), size_t {2});
	CHECK(rig.game.toHost[0] == Packet(4, 40, 9, 1, {'x', 'y'}));
	CHECK(rig.game.toHost[1] == Packet(4, 40, 9, 2, {'z'}));

	// Transport failure disconnects with HostUnavailable.
	rig.game.sendOk = false;
	g_events.clear();
	CHECK_EQ(rig.net->sendToHost(plugin.ctx(), handle, 9, "z", 1), Result::Unavailable);
	CHECK(HasEvent("conn:0:6:0"));
	rig.game.sendOk = true;
	CHECK_EQ(rig.net->sendToHost(plugin.ctx(), handle, 9, "z", 1), Result::NotConnected);
	// Client role cannot send to clients.
	CHECK_EQ(rig.net->sendToClient(plugin.ctx(), handle, 1, 1, "z", 1), Result::WrongRole);
}

FRONTEND_TEST(send_rate_limit) {
	Rig                 rig;
	Plugin              plugin(rig.host, "net.a");
	const ChannelHandle handle = RegisterPublished(rig, plugin);
	CHECK_EQ(rig.net->connectToHost(plugin.ctx(), handle), Result::Success);
	// 64 messages burst, then RateLimited until time passes (32 per second).
	for (int i = 0; i < 64; ++i) {
		CHECK_EQ(rig.net->sendToHost(plugin.ctx(), handle, 1, "a", 1), Result::Success);
	}
	CHECK_EQ(rig.net->sendToHost(plugin.ctx(), handle, 1, "a", 1), Result::RateLimited);
	rig.game.now += Second / 32;
	CHECK_EQ(rig.net->sendToHost(plugin.ctx(), handle, 1, "a", 1), Result::Success);
	CHECK_EQ(rig.net->sendToHost(plugin.ctx(), handle, 1, "a", 1), Result::RateLimited);

	// Full payloads: 64 * (224 = 15488 of 16384 bytes, so the message
	// budget still binds first; the cap holds after a long pause.
	Plugin              bytes(rig.host, "net.b");
	const ChannelHandle h2 = RegisterPublished(rig, bytes);
	CHECK_EQ(rig.net->connectToHost(bytes.ctx(), h2), Result::Success);
	uint8_t big[224] {};
	for (int i = 0; i < 64; ++i) {
		CHECK_EQ(rig.net->sendToHost(bytes.ctx(), h2, 1, big, 224), Result::Success);
	}
	CHECK_EQ(rig.net->sendToHost(bytes.ctx(), h2, 1, big, 224), Result::RateLimited);
	rig.game.now += 60 * Second;
	for (int i = 0; i < 64; ++i) {
		CHECK_EQ(rig.net->sendToHost(bytes.ctx(), h2, 1, big, 224), Result::Success);
	}
	CHECK_EQ(rig.net->sendToHost(bytes.ctx(), h2, 1, big, 224), Result::RateLimited);
	// The other channel's bucket is separate.
	rig.game.now += Second / 32;
	CHECK_EQ(rig.net->sendToHost(plugin.ctx(), handle, 1, "a", 1), Result::Success);
}

FRONTEND_TEST(send_to_client_paths) {
	Rig                 rig;
	Plugin              plugin(rig.host, "net.a");
	Plugin              other(rig.host, "net.b");
	const ChannelHandle handle  = RegisterPublished(rig, plugin);
	const ChannelHandle handleB = RegisterPublished(rig, other);
	rig.game.session            = {NetworkRole::Host, 1, true};
	uint8_t data[225] {};

	CHECK_EQ(rig.net->sendToClient(nullptr, handle, 1, 1, data, 1), Result::InvalidArgument);
	CHECK_EQ(rig.net->sendToClient(plugin.ctx(), 0, 1, 1, data, 1), Result::InvalidArgument);
	CHECK_EQ(rig.net->sendToClient(plugin.ctx(), handle, 0, 1, data, 1), Result::InvalidArgument);
	CHECK_EQ(rig.net->sendToClient(plugin.ctx(), handle, 1, 1, data, 225), Result::PayloadTooLarge);
	CHECK_EQ(rig.net->sendToClient(plugin.ctx(), handle, 1, 1, nullptr, 2), Result::InvalidArgument);
	CHECK_EQ(rig.net->sendToClient(plugin.ctx(), handle, 1, 1, reinterpret_cast<const void*>(uintptr_t {0x10}), 2), Result::CallbackFault);
	D2RL::PluginContext stranger {};
	CHECK_EQ(rig.net->sendToClient(&stranger, handle, 1, 1, data, 1), Result::OwnerInactive);
	CHECK_EQ(rig.net->sendToClient(plugin.ctx(), handle + 100, 1, 1, data, 1), Result::NotFound);
	CHECK_EQ(rig.net->sendToClient(other.ctx(), handle, 1, 1, data, 1), Result::OwnerMismatch);
	CHECK_EQ(rig.net->sendToClient(plugin.ctx(), handle, 12345, 1, data, 1), Result::StaleHandle);

	// A remote peer on channel A.
	const uint16_t hostId = ConnectRemote(rig, "net.a", 7, 9, 1);
	g_events.clear();
	Receive(rig, 9, Packet(4, hostId, 2, 1, {'q'}));
	const PeerHandle peer = LastPeer();
	CHECK(peer != 0);
	CHECK(HasEvent("host:" + std::to_string(peer) + ":2:q"));

	rig.game.toClient.clear();
	CHECK_EQ(rig.net->sendToClient(plugin.ctx(), handle, peer, 3, "ok", 2), Result::Success);
	CHECK_EQ(rig.net->sendToClient(plugin.ctx(), handle, peer, 3, "ok", 2), Result::Success);
	CHECK_EQ(rig.game.toClient.size(), size_t {2});
	CHECK_EQ(rig.game.toClient[0].first, uint32_t {9});
	CHECK(rig.game.toClient[0].second == Packet(4, hostId, 3, 1, {'o', 'k'}));
	CHECK(rig.game.toClient[1].second == Packet(4, hostId, 3, 2, {'o', 'k'}));
	// The peer belongs to channel A.
	CHECK_EQ(rig.net->sendToClient(other.ctx(), handleB, peer, 3, "ok", 2), Result::OwnerMismatch);

	// Transport failure drops the peer.
	rig.game.sendOk = false;
	CHECK_EQ(rig.net->sendToClient(plugin.ctx(), handle, peer, 3, "ok", 2), Result::Unavailable);
	rig.game.sendOk = true;
	CHECK_EQ(rig.net->sendToClient(plugin.ctx(), handle, peer, 3, "ok", 2), Result::StaleHandle);

	// Local loopback: host channel connected to itself.
	CHECK_EQ(rig.net->connectToHost(plugin.ctx(), handle), Result::Success);
	g_events.clear();
	CHECK_EQ(rig.net->sendToHost(plugin.ctx(), handle, 5, "hi", 2), Result::Success);
	const PeerHandle local = LastPeer();
	CHECK_EQ(rig.net->sendToClient(plugin.ctx(), handle, local, 6, "yo", 2), Result::Success);
	CHECK(HasEvent("client:6:yo"));
}

FRONTEND_TEST(callback_depth) {
	Rig                 rig;
	Plugin              plugin(rig.host, "net.a");
	const ChannelHandle handle = RegisterPublished(rig, plugin);
	CHECK_EQ(rig.net->connectToHost(plugin.ctx(), handle), Result::Success);

	// Host callback (depth 1) replies to the local client (allowed below
	// depth 3); the client callback (depth 2) sends to the host, which is
	// refused at depth 2 and above.
	std::vector<Result> results;
	g_onHost = [&](const D2RL::PluginContext* context, ChannelHandle channel, PeerHandle peer) {
		results.push_back(rig.net->sendToClient(context, channel, peer, 2, "r", 1));
	};
	g_onClient = [&](const D2RL::PluginContext* context, ChannelHandle channel) {
		results.push_back(rig.net->sendToHost(context, channel, 3, "s", 1));
	};
	CHECK_EQ(rig.net->sendToHost(plugin.ctx(), handle, 1, "x", 1), Result::Success);
	// The client callback runs inside the reply call, so its result lands first.
	CHECK_EQ(results.size(), size_t {2});
	CHECK_EQ(results[0], Result::Busy);
	CHECK_EQ(results[1], Result::Success);
	CHECK(HasEvent("client:2:r"));

	// Unregister from inside a callback does not wait for itself.
	g_onHost   = [&](const D2RL::PluginContext* context, ChannelHandle channel, PeerHandle) {
        results.push_back(rig.net->unregisterChannel(context, channel));
	};
	g_onClient = nullptr;
	results.clear();
	CHECK_EQ(rig.net->sendToHost(plugin.ctx(), handle, 1, "x", 1), Result::Success);
	CHECK_EQ(results.size(), size_t {1});
	CHECK_EQ(results[0], Result::Success);
	CHECK_EQ(rig.provider.ChannelCount(), size_t {0});
}

FRONTEND_TEST(host_receive) {
	Rig                 rig;
	Plugin              plugin(rig.host, "net.a");
	const ChannelHandle handle = RegisterPublished(rig, plugin);
	(void)handle;
	rig.game.session = {NetworkRole::Host, 1, true};

	const uint16_t hostId = ConnectRemote(rig, "net.a", 7, 9, 77);
	CHECK(hostId != 0);
	CHECK_EQ(rig.provider.PeerCount(), size_t {1});
	// The same attempt again gets the same accept; a new attempt replaces the peer.
	CHECK_EQ(ConnectRemote(rig, "net.a", 7, 9, 77), hostId);
	CHECK_EQ(rig.provider.PeerCount(), size_t {1});
	const uint16_t second = ConnectRemote(rig, "net.a", 7, 9, 78);
	CHECK(second != hostId);
	CHECK_EQ(rig.provider.PeerCount(), size_t {1});
	// Another client gets its own peer.
	ConnectRemote(rig, "net.a", 7, 10, 1);
	CHECK_EQ(rig.provider.PeerCount(), size_t {2});

	g_events.clear();
	Receive(rig, 9, Packet(4, second, 8, 1, {'d'}));
	CHECK_EQ(g_events.size(), size_t {1});
	Receive(rig, 9, Packet(4, hostId, 8, 1, {'d'})); // old id
	Receive(rig, 11, Packet(4, second, 8, 1, {'d'})); // other client
	CHECK_EQ(g_events.size(), size_t {1});

	// Close from the client removes its peer.
	Receive(rig, 9, Packet(5, second, 0, 0, {}));
	CHECK_EQ(rig.provider.PeerCount(), size_t {1});
	Receive(rig, 9, Packet(4, second, 8, 1, {'d'}));
	CHECK_EQ(g_events.size(), size_t {1});

	// Connect requests are rate limited per client.
	rig.game.toClient.clear();
	for (int i = 0; i < 20; ++i) {
		Receive(rig, 12, Packet(1, 0, 0, 0, ConnectPayload("net.a", 1, 7, Token, 100 + i)));
	}
	CHECK(rig.game.toClient.size() < 20);
	CHECK(!rig.game.toClient.empty());

	// Client packets are ignored in the client role.
	rig.game.session = {NetworkRole::Client, 1, true};
	rig.game.toClient.clear();
	Receive(rig, 13, Packet(1, 0, 0, 0, ConnectPayload("net.a", 1, 7, Token, 1)));
	CHECK(rig.game.toClient.empty());
}

FRONTEND_TEST(forget_client_drops_peers) {
	Rig                 rig;
	Plugin              plugin(rig.host, "net.a");
	Plugin              second(rig.host, "net.b");
	const ChannelHandle handle = RegisterPublished(rig, plugin);
	const ChannelHandle h2     = RegisterPublished(rig, second, 3);
	rig.game.session           = {NetworkRole::Host, 1, true};

	const uint16_t first = ConnectRemote(rig, "net.a", 7, 9, 1);
	Receive(rig, 9, Packet(4, first, 1, 1, {'a'}));
	const PeerHandle gone    = LastPeer();
	const uint16_t   another = ConnectRemote(rig, "net.b", 3, 9, 2);
	Receive(rig, 9, Packet(4, another, 1, 1, {'b'}));
	const PeerHandle goneToo = LastPeer();
	const uint16_t   kept    = ConnectRemote(rig, "net.a", 7, 10, 1);
	Receive(rig, 10, Packet(4, kept, 1, 1, {'c'}));
	const PeerHandle stays = LastPeer();
	CHECK_EQ(rig.provider.PeerCount(), size_t {3});

	rig.game.toClient.clear();
	g_events.clear();
	rig.provider.ForgetClient(11);
	CHECK_EQ(rig.provider.PeerCount(), size_t {3});
	rig.provider.ForgetClient(9);
	CHECK_EQ(rig.provider.PeerCount(), size_t {1});
	CHECK(rig.game.toClient.empty());
	CHECK(g_events.empty());

	CHECK_EQ(rig.net->sendToClient(plugin.ctx(), handle, gone, 2, "x", 1), Result::StaleHandle);
	CHECK_EQ(rig.net->sendToClient(second.ctx(), h2, goneToo, 2, "x", 1), Result::StaleHandle);
	CHECK(rig.game.toClient.empty());
	Receive(rig, 9, Packet(4, first, 1, 2, {'d'}));
	CHECK(g_events.empty());

	CHECK_EQ(rig.net->sendToClient(plugin.ctx(), handle, stays, 2, "x", 1), Result::Success);
	CHECK_EQ(rig.game.toClient.size(), size_t {1});
	CHECK_EQ(rig.game.toClient[0].first, uint32_t {10});
	CHECK(rig.game.toClient[0].second == Packet(4, kept, 2, 1, {'x'}));
}

FRONTEND_TEST(forget_then_reconnect) {
	Rig                 rig;
	Plugin              plugin(rig.host, "net.a");
	const ChannelHandle handle = RegisterPublished(rig, plugin);
	rig.game.session           = {NetworkRole::Host, 1, true};

	const uint16_t first = ConnectRemote(rig, "net.a", 7, 9, 1);
	Receive(rig, 9, Packet(4, first, 1, 1, {'a'}));
	const PeerHandle old = LastPeer();
	// Spend the connect budget, so the next connect needs the forgotten limiter state gone.
	for (int i = 0; i < 20; ++i) {
		Receive(rig, 9, Packet(1, 0, 0, 0, ConnectPayload("net.a", 1, 7, Token, 1)));
	}
	rig.provider.ForgetClient(9);
	CHECK_EQ(rig.provider.PeerCount(), size_t {0});

	// The same attempt number must build a new peer, not replay the old accept.
	const uint16_t fresh = ConnectRemote(rig, "net.a", 7, 9, 1);
	CHECK(fresh != first);
	CHECK_EQ(rig.provider.PeerCount(), size_t {1});
	g_events.clear();
	Receive(rig, 9, Packet(4, fresh, 1, 1, {'b'}));
	const PeerHandle peer = LastPeer();
	CHECK(peer != 0 && peer != old);
	rig.game.toClient.clear();
	CHECK_EQ(rig.net->sendToClient(plugin.ctx(), handle, old, 2, "x", 1), Result::StaleHandle);
	CHECK_EQ(rig.net->sendToClient(plugin.ctx(), handle, peer, 2, "x", 1), Result::Success);
	CHECK_EQ(rig.game.toClient.size(), size_t {1});
	CHECK(rig.game.toClient[0].second == Packet(4, fresh, 2, 1, {'x'}));
}

FRONTEND_TEST(host_reject_reasons) {
	Rig           rig;
	Plugin        plugin(rig.host, "net.a");
	ChannelHandle staged = 0;
	auto          reg    = Registration(9);
	CHECK_EQ(rig.net->registerChannel(plugin.ctx(), &reg, &staged), Result::Success);
	RegisterPublished(rig, plugin, 7);
	Plugin        late(rig.host, "net.late");
	ChannelHandle lateHandle = 0;
	CHECK_EQ(rig.net->registerChannel(late.ctx(), &reg, &lateHandle), Result::Success); // stays staged
	rig.game.session = {NetworkRole::Host, 1, true};

	auto reason = [&](const std::string& id, uint8_t scope, uint16_t localId, uint64_t token) -> int {
		rig.game.toClient.clear();
		rig.game.now += Second; // keep the connect bucket filled
		Receive(rig, 9, Packet(1, 0, 0, 0, ConnectPayload(id, scope, localId, token, 5)));
		if (rig.game.toClient.size() != 1 || rig.game.toClient[0].second[5] != 3) {
			return -1;
		}
		const auto& packet = rig.game.toClient[0].second;
		CHECK_EQ(Get16(packet, 0x12), localId);
		CHECK_EQ(Get32(packet, 0x16), uint32_t {5});
		return packet[0x14];
	};
	CHECK_EQ(reason("net.none", 1, 7, Token), static_cast<int>(RejectionReason::UnknownPlugin));
	CHECK_EQ(reason("net.a", 2, 7, Token), static_cast<int>(RejectionReason::ScopeMismatch));
	CHECK_EQ(reason("net.a", 1, 8, Token), static_cast<int>(RejectionReason::UnknownChannel));
	CHECK_EQ(reason("net.a", 1, 7, Token + 1), static_cast<int>(RejectionReason::Incompatible));
	CHECK_EQ(reason("net.late", 1, 9, Token), static_cast<int>(RejectionReason::RegistrationClosed));
	CHECK_EQ(rig.provider.PeerCount(), size_t {0});
}

FRONTEND_TEST(malformed_packet_logged_once) {
	Rig                 rig;
	Plugin              plugin(rig.host, "net.a");
	RegisterPublished(rig, plugin);
	rig.game.session = {NetworkRole::Host, 1, true};
	const std::string message = "Dropped a malformed private OpenLoader plugin-network packet.";

	auto bad = Packet(4, 1, 1, 1, {'x'});
	bad[0]   = 'X';
	Receive(rig, 9, bad);
	CHECK(rig.host.log.Contains(message));
	size_t count = 0;
	for (const auto& line : rig.host.log.Lines()) {
		count += line.find(message) != std::string::npos ? 1 : 0;
	}
	CHECK_EQ(count, size_t {1});

	// Other malformed shapes in the same session do not log again.
	auto shortLength = Packet(4, 1, 1, 1, {'x', 'y'});
	shortLength.pop_back();
	Receive(rig, 9, shortLength);
	auto version = Packet(4, 1, 1, 1, {});
	version[4]   = 2;
	Receive(rig, 9, version);
	auto padding = Packet(4, 1, 1, 1, {});
	padding[6]   = 1;
	Receive(rig, 9, padding);
	Receive(rig, 9, Packet(4, 1, 1, 1, std::vector<uint8_t>(225, 0)));
	Receive(rig, 9, Packet(12, 1, 1, 1, {}));
	Receive(rig, 9, Packet(1, 0, 0, 0, {0}));
	count = 0;
	for (const auto& line : rig.host.log.Lines()) {
		count += line.find(message) != std::string::npos ? 1 : 0;
	}
	CHECK_EQ(count, size_t {1});

	// A new session logs again.
	rig.game.session.sessionId = 2;
	Receive(rig, 9, bad);
	count = 0;
	for (const auto& line : rig.host.log.Lines()) {
		count += line.find(message) != std::string::npos ? 1 : 0;
	}
	CHECK_EQ(count, size_t {2});
}

FRONTEND_TEST(session_change_resets) {
	Rig                 rig;
	Plugin              plugin(rig.host, "net.a");
	const ChannelHandle handle = RegisterPublished(rig, plugin);
	rig.game.session           = {NetworkRole::Host, 1, true};
	CHECK_EQ(rig.net->connectToHost(plugin.ctx(), handle), Result::Success);
	ConnectRemote(rig, "net.a", 7, 9, 1);
	CHECK_EQ(rig.provider.PeerCount(), size_t {1});

	g_events.clear();
	rig.game.session.sessionId = 2;
	rig.provider.Pump();
	CHECK(HasEvent("conn:0:0:0"));
	CHECK_EQ(rig.provider.PeerCount(), size_t {0});
	CHECK_EQ(rig.net->sendToHost(plugin.ctx(), handle, 1, "a", 1), Result::NotConnected);

	// A channel already Disconnected is reset without an event.
	g_events.clear();
	rig.game.session.sessionId = 3;
	rig.provider.Pump();
	CHECK(g_events.empty());

	// A client receive drops a malformed packet before it looks at the session
	// So a session flip seen only by that receive goes unnoticed.
	rig.game.session = {NetworkRole::Client, 3, true};
	rig.provider.Pump();
	CHECK_EQ(rig.net->connectToHost(plugin.ctx(), handle), Result::Success);
	rig.game.session = {NetworkRole::Local, 3, true};
	ReceiveHost(rig, {'X', '2', 'R', 'L'});
	rig.game.session = {NetworkRole::Client, 3, true};
	D2RL::Network::ChannelInfo info {};
	info.structSize = sizeof(info);
	CHECK_EQ(rig.net->getChannelInfo(plugin.ctx(), handle, &info), Result::Success);
	CHECK(info.connectionState == ConnectionState::Connecting);
}

FRONTEND_TEST(peer_player) {
	Rig                 rig;
	Plugin              plugin(rig.host, "net.a");
	Plugin              other(rig.host, "net.b");
	ChannelHandle       staged = 0;
	auto                reg    = Registration(9);
	CHECK_EQ(rig.net->registerChannel(plugin.ctx(), &reg, &staged), Result::Success);
	const ChannelHandle handle = RegisterPublished(rig, plugin);
	other.Publish();
	rig.game.session = {NetworkRole::Host, 1, true};
	rig.game.players = {{0, 0x1000}, {9, 0x2000}};

	D2RL::PlayerHandle player = 77;
	CHECK_EQ(rig.net->getPeerPlayer(plugin.ctx(), handle, 1, nullptr), Result::InvalidArgument);
	CHECK_EQ(rig.net->getPeerPlayer(nullptr, handle, 1, &player), Result::InvalidArgument);
	CHECK_EQ(player, D2RL::PlayerHandle {0});
	CHECK_EQ(rig.net->getPeerPlayer(plugin.ctx(), 0, 1, &player), Result::InvalidArgument);
	CHECK_EQ(rig.net->getPeerPlayer(plugin.ctx(), handle, 0, &player), Result::InvalidArgument);
	rig.game.gameThread = false;
	CHECK_EQ(rig.net->getPeerPlayer(plugin.ctx(), handle, 1, &player), Result::Busy);
	rig.game.gameThread = true;
	rig.game.session.role = NetworkRole::Client;
	CHECK_EQ(rig.net->getPeerPlayer(plugin.ctx(), handle, 1, &player), Result::WrongRole);
	rig.game.session.role = NetworkRole::Host;
	D2RL::PluginContext stranger {};
	CHECK_EQ(rig.net->getPeerPlayer(&stranger, handle, 1, &player), Result::OwnerInactive);
	Plugin loading(rig.host, "net.loading");
	CHECK_EQ(rig.net->getPeerPlayer(loading.ctx(), handle, 1, &player), Result::OwnerInactive);
	CHECK_EQ(rig.net->getPeerPlayer(plugin.ctx(), handle + 100, 1, &player), Result::NotFound);
	CHECK_EQ(rig.net->getPeerPlayer(other.ctx(), handle, 1, &player), Result::OwnerMismatch);
	CHECK_EQ(rig.net->getPeerPlayer(plugin.ctx(), handle, 12345, &player), Result::NotConnected);

	// Remote peer: client id 9.
	const uint16_t hostId = ConnectRemote(rig, "net.a", 7, 9, 1);
	Receive(rig, 9, Packet(4, hostId, 1, 1, {'p'}));
	const PeerHandle remote = LastPeer();
	CHECK_EQ(rig.net->getPeerPlayer(plugin.ctx(), handle, remote, &player), Result::Success);
	CHECK_EQ(player, D2RL::PlayerHandle {0x2000});
	CHECK_EQ(rig.game.resolved.back(), uint32_t {9});

	// Local peer: client id 0.
	CHECK_EQ(rig.net->connectToHost(plugin.ctx(), handle), Result::Success);
	CHECK_EQ(rig.net->sendToHost(plugin.ctx(), handle, 1, "l", 1), Result::Success);
	const PeerHandle local = LastPeer();
	CHECK_EQ(rig.net->getPeerPlayer(plugin.ctx(), handle, local, &player), Result::Success);
	CHECK_EQ(player, D2RL::PlayerHandle {0x1000});
	CHECK_EQ(rig.game.resolved.back(), uint32_t {0});

	// Backend failure passes through.
	rig.game.players.erase(9);
	CHECK_EQ(rig.net->getPeerPlayer(plugin.ctx(), handle, remote, &player), Result::NotConnected);
	CHECK_EQ(player, D2RL::PlayerHandle {0});
}

FRONTEND_TEST(callback_fault) {
	Rig           rig;
	Plugin        plugin(rig.host, "net.fault");
	auto          reg = Registration(7);
	reg.hostMessage   = OnHostFault;
	ChannelHandle handle = 0;
	CHECK_EQ(rig.net->registerChannel(plugin.ctx(), &reg, &handle), Result::Success);
	plugin.Publish();
	CHECK_EQ(rig.net->connectToHost(plugin.ctx(), handle), Result::Success);
	CHECK_EQ(rig.net->sendToHost(plugin.ctx(), handle, 1, "x", 1), Result::Success);
	CHECK(rig.host.log.Contains("Plugin 'net.fault' network callback raised a structured exception."));
	// The fault goes to the core's runtime fault handler, which quiesces the
	// owner as the reference handler does, so the plugin's later sends are refused.
	CHECK(rig.host.log.Contains("A network callback raised a structured exception."));
	CHECK(rig.host.core->Owners().Find(plugin.ctx())->state == openloader::core::OwnerState::Quiesced);
	CHECK_EQ(rig.net->sendToHost(plugin.ctx(), handle, 1, "x", 1), Result::OwnerInactive);
}

FRONTEND_TEST(quiesce_and_finalize) {
	Rig                 rig;
	Plugin              plugin(rig.host, "net.a");
	Plugin              keep(rig.host, "net.keep");
	const ChannelHandle handle = RegisterPublished(rig, plugin);
	const ChannelHandle kept   = RegisterPublished(rig, keep, 3);
	rig.game.session           = {NetworkRole::Host, 1, true};
	const uint16_t hostId      = ConnectRemote(rig, "net.a", 7, 9, 1);
	ConnectRemote(rig, "net.keep", 3, 9, 2);
	CHECK_EQ(rig.provider.PeerCount(), size_t {2});

	// Quiesce: the owner's peers go and clients get a close packet; the channel
	// record stays in the Closing stage until finalize. No callbacks run.
	rig.game.toClient.clear();
	g_events.clear();
	CHECK(rig.host.core->Owners().Drain(plugin.owner.key));
	CHECK_EQ(rig.provider.ChannelCount(), size_t {2});
	CHECK_EQ(rig.provider.PeerCount(), size_t {1});
	CHECK_EQ(rig.game.toClient.size(), size_t {1});
	CHECK_EQ(rig.game.toClient[0].second[5], uint8_t {5});
	CHECK_EQ(Get16(rig.game.toClient[0].second, 8), hostId);
	CHECK(g_events.empty());
	// Draining owners can still ask (teardown policy) and see the Closing channel.
	D2RL::Network::ChannelInfo info {};
	info.structSize = sizeof(info);
	CHECK_EQ(rig.net->getChannelInfo(plugin.ctx(), handle, &info), Result::Success);
	CHECK(info.state == D2RL::Network::ChannelState::Closing);
	CHECK_EQ(rig.net->sendToHost(plugin.ctx(), handle, 1, "x", 1), Result::OwnerInactive);

	CHECK(rig.host.core->Owners().Finalize(plugin.owner.key));
	CHECK_EQ(rig.provider.ChannelCount(), size_t {1});
	CHECK_EQ(rig.net->getChannelInfo(keep.ctx(), kept, &info), Result::Success);

	// A loading owner that fails publication (rollback) also loses its staged channels.
	Plugin        rolled(rig.host, "net.rolled");
	ChannelHandle staged = 0;
	auto          reg    = Registration(5);
	CHECK_EQ(rig.net->registerChannel(rolled.ctx(), &reg, &staged), Result::Success);
	CHECK_EQ(rig.provider.ChannelCount(), size_t {2});
	CHECK(rig.host.core->Owners().Rollback(rolled.owner.key));
	CHECK_EQ(rig.provider.ChannelCount(), size_t {1});
}

FRONTEND_TEST(stale_handle_after_reregister) {
	Rig                 rig;
	Plugin              plugin(rig.host, "net.a");
	const ChannelHandle handle = RegisterPublished(rig, plugin);
	const uint64_t      firstGeneration = plugin.owner.key.generation;
	CHECK(rig.host.core->Owners().Rollback(plugin.owner.key));

	// Same context address, new generation.
	const auto key = rig.host.core->Owners().Register(plugin.ctx());
	CHECK(key.has_value());
	CHECK(key->generation != firstGeneration);
	plugin.owner.key = *key;
	D2RL::Network::ChannelInfo info {};
	info.structSize = sizeof(info);
	CHECK_EQ(rig.net->getChannelInfo(plugin.ctx(), handle, &info), Result::NotFound);
	CHECK_EQ(rig.net->unregisterChannel(plugin.ctx(), handle), Result::NotFound);

	// Registering again gives a new handle; the number is free again.
	ChannelHandle fresh = 0;
	const auto    reg   = Registration(7);
	CHECK_EQ(rig.net->registerChannel(plugin.ctx(), &reg, &fresh), Result::Success);
	CHECK(fresh != handle);
	CHECK_EQ(rig.net->getChannelInfo(plugin.ctx(), fresh, &info), Result::Success);
	CHECK_EQ(info.ownerGeneration, key->generation);
}

FRONTEND_TEST(plugin_fixture) {
	Rig rig;
	openloader::test::ClearRecords();
	Game game(FIXTURE_WORK_DIR, "plugin_fixture");
	game.Put(FIXTURE_DLL_network_fixture, D2RL::LoadScope::Mod, L"network_fixture.dll");
	rig.host.core->LoadStartupPlugins(game.settings);

	const auto plugins = rig.host.core->LoadedPlugins();
	const auto  loaded = FindLoaded(plugins, "net.fixture");
	CHECK(loaded.has_value());
	CHECK(openloader::test::HasRecord("query:0"));
	CHECK(openloader::test::HasRecord("table:64:1"));
	const int at = openloader::test::FindRecord("register:0:");
	CHECK(at >= 0);
	const ChannelHandle handle = std::stoull(openloader::test::Records()[static_cast<size_t>(at)].substr(11));
	CHECK(handle != 0);
	CHECK_EQ(rig.provider.ChannelCount(), size_t {1});
	const D2RL::PluginContext* context = loaded->context;

	// Local session: connect, send, reply from inside the host callback.
	CHECK_EQ(rig.net->connectToHost(context, handle), Result::Success);
	CHECK(openloader::test::HasRecord("conn:2:0:1"));
	CHECK_EQ(rig.net->sendToHost(context, handle, 5, "ping", 4), Result::Success);
	CHECK(openloader::test::HasRecord("host:5:ping:1"));
	CHECK(openloader::test::HasRecord("client:6:pong"));
	CHECK(openloader::test::HasRecord("reply:0"));

	// Host session: a remote client connects and sends; the plugin replies to it.
	rig.game.session = {NetworkRole::Host, 2, true};
	const uint16_t hostId = ConnectRemote(rig, "net.fixture", 7, 9, 1, 42);
	CHECK(openloader::test::HasRecord("conn:0:0:0"));
	openloader::test::ClearRecords();
	rig.game.toClient.clear();
	Receive(rig, 9, Packet(4, hostId, 10, 1, {'h', 'e', 'y'}));
	CHECK(openloader::test::HasRecord("host:10:hey:1"));
	CHECK(openloader::test::HasRecord("reply:0"));
	CHECK_EQ(rig.game.toClient.size(), size_t {1});
	CHECK(rig.game.toClient[0].second == Packet(4, hostId, 11, 1, {'p', 'o', 'n', 'g'}));

	// Unload: quiesce closes the channel before the unload export runs and
	// tells the client; the export's unregister still finds the Closing record.
	rig.game.toClient.clear();
	rig.host.core->UnloadLoadedPlugins();
	CHECK(openloader::test::HasRecord("unload:0"));
	CHECK_EQ(rig.provider.ChannelCount(), size_t {0});
	CHECK_EQ(rig.provider.PeerCount(), size_t {0});
	CHECK_EQ(rig.game.toClient.size(), size_t {1});
	CHECK_EQ(rig.game.toClient[0].second[5], uint8_t {5});
}
