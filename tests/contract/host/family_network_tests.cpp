// Contract test: the network family over a fake symbol table, fake session/server, and fake event/lifecycle hubs.
#include "frontend_test.h"
#include "network_game.h"
#include "olw_tcpenv.h"
#include "seam_fakes.h"

#include <openloader/core/core_event_hub.h>
#include <openloader/core/game_symbols.h>
#include <openloader/core/host_session.h>
#include <openloader/core/service_family.h>
#include <openloader/frontend/network.h>
#include <openloader/gamedata/gamedata.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

using namespace openloader;
using D2RL::Network::ChannelHandle;
using D2RL::Network::ConnectionEvent;
using D2RL::Network::ConnectionState;
using D2RL::Network::PeerHandle;
using D2RL::Network::RejectionReason;
using D2RL::Network::Result;
using openloader::frontend::test::FakeOwner;
using openloader::frontend::test::Host;
using internal::compat::QueryResult;

namespace {

constexpr uint8_t  PacketId = 0xD0;
constexpr uint64_t Token    = 0x1122334455667788ull;

struct FakeSpan {
	const uint8_t* begin;
	const uint8_t* end;
};

struct FakeSession {
	uint32_t  pad0;
	uint32_t  kind;
	uint32_t  id;
	uintptr_t connection;
};

struct FakeUnit {
	uint32_t pad0;
	uint32_t id;
};

struct FakeClient {
	uint32_t    id;
	uint32_t    unitKind;
	uint32_t    unitId;
	void*       playerUnit;
	void*       game;
	FakeClient* next;
};

struct FakeServerGame {
	FakeClient* firstClient;
};

FakeSession                                            g_session {};
int                                                    g_serverInstance = 0;
FakeServerGame*                                        g_currentGame    = nullptr;
std::vector<std::vector<uint8_t>>                      g_hostSends;
std::vector<std::pair<uint32_t, std::vector<uint8_t>>> g_clientSends;
std::vector<std::string>                               g_callbacks;
PeerHandle                                             g_lastPeer = 0;

void ResetFakes() {
	g_session     = {0, 1, 1, 0};
	g_currentGame = nullptr;
	g_hostSends.clear();
	g_clientSends.clear();
	g_callbacks.clear();
	g_lastPeer = 0;
}

int64_t FakeSendActiveSessionPacket(void* session, const FakeSpan* span) {
	if (session != &g_session || span == nullptr || span->begin == nullptr || span->end < span->begin) {
		return 0;
	}
	g_hostSends.emplace_back(span->begin, span->end);
	return 1;
}

void* FakeServerInstance() {
	return &g_serverInstance;
}

void FakeServerSendPacketSpan(void* server, uint32_t clientId, const FakeSpan* span) {
	if (server != &g_serverInstance || span == nullptr || span->begin == nullptr || span->end < span->begin) {
		return;
	}
	g_clientSends.emplace_back(clientId, std::vector<uint8_t>(span->begin, span->end));
}

void* __cdecl FakeCurrentServerGame() {
	return g_currentGame;
}

struct Symbol {
	const char*      name;
	ol_symbol_kind_t kind;
	uint64_t         value;
};

template <class F>
Symbol Function(const char* name, F* function) {
	return {name, OL_SYM_FN, reinterpret_cast<uintptr_t>(function)};
}

std::vector<Symbol> RequiredSymbols() {
	return {
		{"game.var.active_session", OL_SYM_VAR, reinterpret_cast<uintptr_t>(&g_session)},
		{"game.field.session.kind", OL_SYM_FIELD, offsetof(FakeSession, kind)},
		{"game.field.session.id", OL_SYM_FIELD, offsetof(FakeSession, id)},
		{"game.field.session.connection", OL_SYM_FIELD, offsetof(FakeSession, connection)},
		Function("game.fn.orig_SendActiveGameSessionPacket", &FakeSendActiveSessionPacket),
		Function("game.fn.server_instance", &FakeServerInstance),
		Function("game.fn.server_send_packet_span", &FakeServerSendPacketSpan),
		{"game.field.game.first_client", OL_SYM_FIELD, offsetof(FakeServerGame, firstClient)},
		{"game.field.client.next", OL_SYM_FIELD, offsetof(FakeClient, next)},
		{"game.field.client.id", OL_SYM_FIELD, offsetof(FakeClient, id)},
		{"game.field.client.game", OL_SYM_FIELD, offsetof(FakeClient, game)},
		{"game.field.client.player_unit", OL_SYM_FIELD, offsetof(FakeClient, playerUnit)},
		{"game.field.client.unit_kind", OL_SYM_FIELD, offsetof(FakeClient, unitKind)},
		{"game.field.client.unit_id", OL_SYM_FIELD, offsetof(FakeClient, unitId)},
		{"game.field.unit.id", OL_SYM_FIELD, offsetof(FakeUnit, id)},
		{"game.const.plugin_channel_packet_id", OL_SYM_CONST, PacketId},
		{"game.const.session_role_offline", OL_SYM_CONST, 1},
		{"game.const.session_role_listen_bit", OL_SYM_CONST, 2},
	};
}

class SymbolHost final : public internal::HostServices {
public:
	std::vector<Symbol>      symbols = RequiredSymbols();
	internal::AttachSnapshot snapshot;

	const internal::AttachSnapshot& attach() const noexcept override { return snapshot; }
	bool hasLogSink() const noexcept override { return false; }
	bool hasPostToGameThread() const noexcept override { return false; }
	bool hasVfsRead() const noexcept override { return false; }
	bool hasGameSymbols() const noexcept override { return true; }
	void log(ol_log_level_t, const char*, const char*) noexcept override {}
	int32_t postToGameThread(ol_task_fn, void*) noexcept override { return OL_ERR_UNAVAILABLE; }
	int32_t vfsRead(const char*, void*, size_t, size_t*) noexcept override { return OL_ERR_UNAVAILABLE; }
	int32_t resolveGameSymbol(const char* name, ol_symbol_kind_t kind, uint64_t* outValue) noexcept override {
		for (const Symbol& symbol : symbols) {
			if (symbol.kind == kind && std::strcmp(symbol.name, name) == 0) {
				*outValue = symbol.value;
				return OL_SYM_OK;
			}
		}
		return OL_SYM_NOT_FOUND;
	}
};

struct Rig {
	Host                core;
	core::ServiceTables tables;
	core::CoreEventHub  events;
	SymbolHost          host;
	core::GameSymbols   symbols {host};
	gamedata::GameData  gamedata;
	fake::ThreadQueues  queues;
	fake::LifecycleHub  hub;

	Rig() { tables.Bind(core.core.get()); }

	void AddCurrentServerGameSymbol() {
		host.symbols.push_back(Function("host.fn.current_server_game", &FakeCurrentServerGame));
	}

	std::unique_ptr<core::ServiceFamily> Create() {
		core::ServiceFamilyContext context {*core.core, tables, gamedata, &symbols, &events, core.log, host, queues, hub};
		return core::CreateNetworkFamily(context);
	}

	QueryResult Query(const FakeOwner& owner, uint32_t version, const void** table) {
		return tables.query(&owner.context, static_cast<uint32_t>(D2RL::ServiceId::Network), version, table);
	}
};

void __cdecl OnHostMessage(const D2RL::PluginContext*, ChannelHandle, PeerHandle peer, uint16_t messageId, const void* data,
                           uint32_t size, void*) noexcept {
	g_lastPeer = peer;
	const std::string text = size == 0 ? std::string() : std::string(static_cast<const char*>(data), size);
	g_callbacks.push_back("host:" + std::to_string(peer) + ":" + std::to_string(messageId) + ":" + text);
}

void __cdecl OnClientMessage(const D2RL::PluginContext*, ChannelHandle, uint16_t messageId, const void* data, uint32_t size,
                             void*) noexcept {
	const std::string text = size == 0 ? std::string() : std::string(static_cast<const char*>(data), size);
	g_callbacks.push_back("client:" + std::to_string(messageId) + ":" + text);
}

void __cdecl OnConnectionState(const D2RL::PluginContext*, const ConnectionEvent* event, void*) noexcept {
	g_lastPeer = event->peer;
	g_callbacks.push_back("conn:" + std::to_string(static_cast<uint32_t>(event->state)) + ":" +
	                      std::to_string(static_cast<uint32_t>(event->reason)));
}

D2RL::Network::ChannelRegistration MakeRegistration(uint16_t localId) {
	D2RL::Network::ChannelRegistration reg {};
	reg.structSize         = D2RL::Network::ChannelRegistrationSize;
	reg.localChannelId     = localId;
	reg.compatibilityToken = Token;
	reg.hostMessage        = OnHostMessage;
	reg.clientMessage      = OnClientMessage;
	reg.connectionState    = OnConnectionState;
	return reg;
}

std::vector<uint8_t> BuildInner(uint8_t kind, uint16_t channel, uint16_t messageId, uint32_t sequence,
                                const std::vector<uint8_t>& payload) {
	std::vector<uint8_t> out {'D', '2', 'R', 'L', 1, kind, 0, 0};
	out.push_back(static_cast<uint8_t>(channel));
	out.push_back(static_cast<uint8_t>(channel >> 8));
	out.push_back(static_cast<uint8_t>(messageId));
	out.push_back(static_cast<uint8_t>(messageId >> 8));
	for (int i = 0; i < 4; ++i) {
		out.push_back(static_cast<uint8_t>(sequence >> (8 * i)));
	}
	const auto len = static_cast<uint16_t>(payload.size());
	out.push_back(static_cast<uint8_t>(len));
	out.push_back(static_cast<uint8_t>(len >> 8));
	out.insert(out.end(), payload.begin(), payload.end());
	return out;
}

std::vector<uint8_t> WrapFrame(uint8_t opcode, const std::vector<uint8_t>& inner) {
	std::vector<uint8_t> frame;
	frame.push_back(opcode);
	frame.push_back(static_cast<uint8_t>(inner.size() & 0xFFu));
	frame.push_back(static_cast<uint8_t>((inner.size() >> 8) & 0xFFu));
	frame.insert(frame.end(), inner.begin(), inner.end());
	return frame;
}

std::vector<uint8_t> ConnectPayload(const std::string& pluginId, uint8_t scope, uint16_t localId, uint64_t token,
                                    uint32_t attempt) {
	std::vector<uint8_t> out;
	out.push_back(static_cast<uint8_t>(pluginId.size()));
	out.push_back(scope);
	out.push_back(static_cast<uint8_t>(localId));
	out.push_back(static_cast<uint8_t>(localId >> 8));
	for (int i = 0; i < 8; ++i) {
		out.push_back(static_cast<uint8_t>(token >> (8 * i)));
	}
	for (int i = 0; i < 4; ++i) {
		out.push_back(static_cast<uint8_t>(attempt >> (8 * i)));
	}
	out.insert(out.end(), pluginId.begin(), pluginId.end());
	return out;
}

uint16_t ReadU16(const uint8_t* p) {
	return static_cast<uint16_t>(static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8));
}

}

FRONTEND_TEST(family_network_missing_symbol) {
	ResetFakes();
	for (size_t absent = 0; absent < RequiredSymbols().size(); ++absent) {
		Rig               rig;
		const std::string name = rig.host.symbols[absent].name;
		rig.host.symbols.erase(rig.host.symbols.begin() + static_cast<std::ptrdiff_t>(absent));
		CHECK(rig.Create() == nullptr);
		CHECK_EQ(rig.core.log.Lines().size(), size_t {1});
		CHECK(rig.core.log.Contains(name + " is not bound"));
		FakeOwner   owner(*rig.core.core, "net.query");
		const void* table = nullptr;
		CHECK(rig.Query(owner, 1, &table) == QueryResult::Unavailable);
		CHECK(table == nullptr);
	}
}

FRONTEND_TEST(family_network_versions_and_teardown) {
	ResetFakes();
	Rig  rig;
	auto family = rig.Create();
	CHECK(family != nullptr);
	FakeOwner   owner(*rig.core.core, "net.ver");
	const void* table = nullptr;
	CHECK(rig.Query(owner, 1, &table) == QueryResult::Success);
	CHECK(table != nullptr);
	table = nullptr;
	CHECK(rig.Query(owner, 2, &table) == QueryResult::UnsupportedVersion);
	CHECK(table == nullptr);

	family.reset();
	CHECK(rig.Query(owner, 1, &table) == QueryResult::Unavailable);
	CHECK(table == nullptr);
	const auto dummy = WrapFrame(PacketId, BuildInner(4, 1, 1, 1, {'x'}));
	rig.events.onPluginPacket(OL_PLUGIN_PACKET_FROM_HOST, dummy.data(), dummy.size());
	rig.hub.frame(1);
	CHECK(g_callbacks.empty());
}

FRONTEND_TEST(family_network_local_and_framing) {
	ResetFakes();
	Rig  rig;
	auto family = rig.Create();
	CHECK(family != nullptr);
	FakeOwner   owner(*rig.core.core, "net.frame", false);
	owner.context.loadScope = D2RL::LoadScope::Mod;
	const void* table = nullptr;
	CHECK(rig.Query(owner, 1, &table) == QueryResult::Success);
	const auto* net = static_cast<const D2RL::NetworkService*>(table);

	const auto    reg    = MakeRegistration(7);
	ChannelHandle handle = 0;
	CHECK_EQ(net->registerChannel(&owner.context, &reg, &handle), Result::Success);
	CHECK(rig.core.core->Owners().Publish(owner.key));

	// Local role (3): connectToHost succeeds locally without emitting a transport packet.
	g_session = {0, 1, 10, 0};
	CHECK_EQ(net->connectToHost(&owner.context, handle), Result::Success);
	CHECK(g_hostSends.empty());
	CHECK_EQ(net->sendToHost(&owner.context, handle, 42, "hi", 2), Result::Success);
	CHECK(g_callbacks.size() >= 2);
	CHECK_EQ(g_callbacks.back(), std::string("host:" + std::to_string(g_lastPeer) + ":42:hi"));

	// Client role (2) with active transport: connectToHost emits a framed [0xd0, u16_le(len), inner...] packet.
	g_session = {0, 2, 11, 0xCAFE};
	rig.hub.frame(1);
	g_hostSends.clear();
	CHECK_EQ(net->connectToHost(&owner.context, handle), Result::Success);
	CHECK_EQ(g_hostSends.size(), size_t {1});
	const auto& frame = g_hostSends.back();
	CHECK(frame.size() >= 3 + 18);
	CHECK_EQ(frame[0], PacketId);
	CHECK_EQ(static_cast<size_t>(ReadU16(frame.data() + 1)) + 3u, frame.size());
	CHECK_EQ(std::memcmp(frame.data() + 3, "D2RL", 4), 0);
	CHECK_EQ(frame[3 + 5], uint8_t {1});

	// Host role (1): remote client connect emits framed Accept, and sendToClient emits framed Data.
	g_session = {0, 3, 12, 0xBEEF};
	rig.hub.frame(2);
	g_clientSends.clear();
	g_callbacks.clear();
	const auto connectInner = BuildInner(1, 0, 0, 0, ConnectPayload("net.frame", static_cast<uint8_t>(owner.context.loadScope), 7, Token, 1));
	const auto connectFrame = WrapFrame(PacketId, connectInner);
	rig.events.onPluginPacket(9, connectFrame.data(), connectFrame.size());
	CHECK_EQ(g_clientSends.size(), size_t {1});
	CHECK_EQ(g_clientSends[0].first, uint32_t {9});
	const auto& acceptFrame = g_clientSends[0].second;
	CHECK(acceptFrame.size() >= 3 + 18 + 8);
	CHECK_EQ(acceptFrame[0], PacketId);
	CHECK_EQ(static_cast<size_t>(ReadU16(acceptFrame.data() + 1)) + 3u, acceptFrame.size());
	CHECK_EQ(acceptFrame[3 + 5], uint8_t {2});
	const uint16_t hostId = ReadU16(acceptFrame.data() + 3 + 18 + 2);

	const auto dataFrame = WrapFrame(PacketId, BuildInner(4, hostId, 99, 1, {'o', 'k'}));
	rig.events.onPluginPacket(9, dataFrame.data(), dataFrame.size());
	CHECK(!g_callbacks.empty());
	CHECK_EQ(g_callbacks.back(), std::string("host:" + std::to_string(g_lastPeer) + ":99:ok"));

	g_clientSends.clear();
	CHECK_EQ(net->sendToClient(&owner.context, handle, g_lastPeer, 55, "pong", 4), Result::Success);
	CHECK_EQ(g_clientSends.size(), size_t {1});
	CHECK_EQ(g_clientSends[0].first, uint32_t {9});
	const auto& outFrame = g_clientSends[0].second;
	CHECK_EQ(outFrame[0], PacketId);
	CHECK_EQ(static_cast<size_t>(ReadU16(outFrame.data() + 1)) + 3u, outFrame.size());
	CHECK_EQ(outFrame[3 + 5], uint8_t {4});
	CHECK_EQ(std::memcmp(outFrame.data() + 3 + 18, "pong", 4), 0);
}

FRONTEND_TEST(family_network_packet_routing_and_malformed) {
	ResetFakes();
	Rig  rig;
	auto family = rig.Create();
	CHECK(family != nullptr);
	FakeOwner   owner(*rig.core.core, "net.route", false);
	owner.context.loadScope = D2RL::LoadScope::Mod;
	const void* table = nullptr;
	CHECK(rig.Query(owner, 1, &table) == QueryResult::Success);
	const auto* net = static_cast<const D2RL::NetworkService*>(table);

	const auto    reg    = MakeRegistration(3);
	ChannelHandle handle = 0;
	CHECK_EQ(net->registerChannel(&owner.context, &reg, &handle), Result::Success);
	CHECK(rig.core.core->Owners().Publish(owner.key));

	// Client role: connect, then receive Accept and Data via OL_PLUGIN_PACKET_FROM_HOST.
	g_session = {0, 2, 20, 0x1234};
	CHECK_EQ(net->connectToHost(&owner.context, handle), Result::Success);
	CHECK_EQ(g_hostSends.size(), size_t {1});
	// Extract the attempt number from the outgoing Connect packet payload (offset 3 + 18 + 12).
	const auto& sent    = g_hostSends.back();
	const uint32_t attempt = static_cast<uint32_t>(sent[3 + 18 + 12]) | (static_cast<uint32_t>(sent[3 + 18 + 13]) << 8) |
	                         (static_cast<uint32_t>(sent[3 + 18 + 14]) << 16) | (static_cast<uint32_t>(sent[3 + 18 + 15]) << 24);
	std::vector<uint8_t> acceptPayload {3, 0, 5, 0, static_cast<uint8_t>(attempt), static_cast<uint8_t>(attempt >> 8),
	                                    static_cast<uint8_t>(attempt >> 16), static_cast<uint8_t>(attempt >> 24)};
	const auto acceptFrame = WrapFrame(PacketId, BuildInner(2, 0, 0, 0, acceptPayload));
	g_callbacks.clear();
	rig.events.onPluginPacket(OL_PLUGIN_PACKET_FROM_HOST, acceptFrame.data(), acceptFrame.size());
	CHECK(!g_callbacks.empty());
	CHECK_EQ(g_callbacks.back(), std::string("conn:2:0"));

	// Malformed / short / wrong-opcode / truncated frames are ignored safely.
	g_callbacks.clear();
	const uint8_t shortBuf[2] {PacketId, 0};
	rig.events.onPluginPacket(OL_PLUGIN_PACKET_FROM_HOST, nullptr, 10);
	rig.events.onPluginPacket(OL_PLUGIN_PACKET_FROM_HOST, shortBuf, 2);
	const auto wrongOp = WrapFrame(0xAA, BuildInner(4, 5, 1, 1, {'z'}));
	rig.events.onPluginPacket(OL_PLUGIN_PACKET_FROM_HOST, wrongOp.data(), wrongOp.size());
	uint8_t truncated[5] {PacketId, 50, 0, 'D', '2'};
	rig.events.onPluginPacket(OL_PLUGIN_PACKET_FROM_HOST, truncated, sizeof(truncated));
	CHECK(g_callbacks.empty());

	// Valid host data frame reaches ReceiveFromHost.
	const auto hostData = WrapFrame(PacketId, BuildInner(4, 5, 77, 1, {'h', 'i'}));
	rig.events.onPluginPacket(OL_PLUGIN_PACKET_FROM_HOST, hostData.data(), hostData.size());
	CHECK_EQ(g_callbacks.size(), size_t {1});
	CHECK_EQ(g_callbacks[0], std::string("client:77:hi"));
}

FRONTEND_TEST(family_network_peer_player) {
	ResetFakes();
	// Unbound current_server_game: family starts, ResolvePeerPlayer returns Unavailable, getPeerPlayer returns Busy.
	{
		Rig  rig;
		auto family = rig.Create();
		CHECK(family != nullptr);
		FakeOwner   owner(*rig.core.core, "net.peer.unbound", false);
		owner.context.loadScope = D2RL::LoadScope::Mod;
		const void* table = nullptr;
		CHECK(rig.Query(owner, 1, &table) == QueryResult::Success);
		const auto*   net    = static_cast<const D2RL::NetworkService*>(table);
		const auto    reg    = MakeRegistration(4);
		ChannelHandle handle = 0;
		CHECK_EQ(net->registerChannel(&owner.context, &reg, &handle), Result::Success);
		CHECK(rig.core.core->Owners().Publish(owner.key));
		g_session = {0, 1, 30, 0};
		CHECK_EQ(net->connectToHost(&owner.context, handle), Result::Success);
		rig.queues.enterCallback(internal::ThreadRole::Game);

		D2RL::PlayerHandle player = 99;
		CHECK_EQ(net->getPeerPlayer(&owner.context, handle, g_lastPeer, &player), Result::Busy);
		CHECK_EQ(player, D2RL::InvalidPlayerHandle);

		uint8_t     pktId   = 0;
		const char* missing = nullptr;
		auto        game    = core::CreateNetworkGame(*rig.core.core, rig.queues, rig.symbols, pktId, missing);
		CHECK(game != nullptr);
		CHECK(!game->OnGameThreadWithGame());
		CHECK_EQ(game->ResolvePeerPlayer(owner.key, 0, &player), Result::Unavailable);
		CHECK_EQ(player, D2RL::InvalidPlayerHandle);
	}

	// Case 2: host.fn.current_server_game bound -> getPeerPlayer mints a GameDataServices player handle.
	{
		Rig                         rig;
		gamedata::GameDataServices* gd = gamedata::GameDataServices::For(*rig.core.core);
		CHECK(gd != nullptr);
		rig.AddCurrentServerGameSymbol();
		auto family = rig.Create();
		CHECK(family != nullptr);

		FakeOwner   owner(*rig.core.core, "net.peer.bound", false);
		owner.context.loadScope = D2RL::LoadScope::Mod;
		const void* table = nullptr;
		CHECK(rig.Query(owner, 1, &table) == QueryResult::Success);
		const auto*   net    = static_cast<const D2RL::NetworkService*>(table);
		const auto    reg    = MakeRegistration(8);
		ChannelHandle handle = 0;
		CHECK_EQ(net->registerChannel(&owner.context, &reg, &handle), Result::Success);
		CHECK(rig.core.core->Owners().Publish(owner.key));

		g_session = {0, 3, 31, 0xFACE};
		const auto connectFrame = WrapFrame(PacketId, BuildInner(1, 0, 0, 0,
		                                                         ConnectPayload("net.peer.bound",
		                                                                        static_cast<uint8_t>(owner.context.loadScope), 8, Token, 1)));
		rig.events.onPluginPacket(12, connectFrame.data(), connectFrame.size());
		CHECK_EQ(g_clientSends.size(), size_t {1});
		const uint16_t hostId    = ReadU16(g_clientSends[0].second.data() + 3 + 18 + 2);
		const auto     dataFrame = WrapFrame(PacketId, BuildInner(4, hostId, 1, 1, {'a'}));
		rig.events.onPluginPacket(12, dataFrame.data(), dataFrame.size());
		const PeerHandle peer = g_lastPeer;
		CHECK(peer != 0);

		FakeUnit       unit {0, 777};
		FakeServerGame serverGame {nullptr};
		FakeClient     client {12, 0, 777, &unit, &serverGame, nullptr};
		serverGame.firstClient = &client;
		g_currentGame          = &serverGame;
		rig.queues.enterCallback(internal::ThreadRole::Game);

		D2RL::PlayerHandle player = 0;
		CHECK_EQ(net->getPeerPlayer(&owner.context, handle, peer, &player), Result::Success);
		CHECK(player != D2RL::InvalidPlayerHandle);
		gamedata::HandleRegistry::Player resolved {};
		CHECK(gd->Handles().ResolvePlayer(owner.key, player, resolved) == gamedata::HandleRegistry::Status::Ok);
		CHECK_EQ(resolved.unitId, uint32_t {777});
	}
}

FRONTEND_TEST(family_network_tcpenv_handshake) {
	ResetFakes();
	Rig  rig;
	auto family = rig.Create();
	CHECK(family != nullptr);

	g_session = {0, 2, 40, 0x1234};
	CHECK(rig.events.onTcpEnvDeliverClientManifest());
	CHECK(!g_hostSends.empty());
	int32_t verdict = -1;
	CHECK(rig.events.onTcpEnvClassifyOutgoing(nullptr, 0, &verdict));
	CHECK_EQ(verdict, int32_t {OL_TCPENV_OUT_FORWARD});
	const auto manifestFrames = g_hostSends;

	g_session = {0, 3, 41, 0xBEEF};
	CHECK(rig.events.onTcpEnvAdmit(0));
	CHECK(rig.events.onTcpEnvIsAdmitted(0));
	CHECK(!rig.events.onTcpEnvAdmit(5));
	CHECK(!rig.events.onTcpEnvIsAdmitted(5));
	g_clientSends.clear();
	g_callbacks.clear();
	for (const auto& frame : manifestFrames) {
		rig.events.onPluginPacket(5, frame.data(), frame.size());
	}
	CHECK(g_callbacks.empty());
	CHECK_EQ(g_clientSends.size(), size_t {1});
	CHECK_EQ(g_clientSends[0].first, uint32_t {5});
	CHECK_EQ(g_clientSends[0].second[3 + 5], uint8_t {OL_NET_TYPE_ACCEPT});
	CHECK(rig.events.onTcpEnvAdmit(5));
	CHECK(rig.events.onTcpEnvIsAdmitted(5));
	rig.events.onTcpEnvForgetClient(5);
	CHECK(!rig.events.onTcpEnvIsAdmitted(5));
	CHECK(!rig.events.onTcpEnvAdmit(5));

	olnet::TcpEnvIdentity other;
	other.gameBuild = "some-other-build";
	g_clientSends.clear();
	for (const auto& fragment : olnet::TcpEnvClientManifest(other).fragments()) {
		const auto frame = WrapFrame(PacketId, fragment);
		rig.events.onPluginPacket(6, frame.data(), frame.size());
	}
	CHECK_EQ(g_clientSends.size(), size_t {1});
	CHECK_EQ(g_clientSends[0].second[3 + 5], uint8_t {OL_NET_TYPE_REFUSE});
	CHECK(!rig.events.onTcpEnvAdmit(6));

	const auto accept = g_clientSends[0].second;
	g_session = {0, 2, 42, 0x1234};
	g_callbacks.clear();
	rig.events.onPluginPacket(OL_PLUGIN_PACKET_FROM_HOST, accept.data(), accept.size());
	CHECK(g_callbacks.empty());

	g_session = {0, 1, 43, 0};
	CHECK(rig.events.onTcpEnvAdmit(9));
	rig.events.onTcpEnvReset();
	CHECK(!rig.events.onTcpEnvIsAdmitted(0));
	CHECK(!rig.events.onTcpEnvIsAdmitted(9));
}
