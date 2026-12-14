#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <chrono>
#endif

#include "network_game.h"

#include <openloader/core/core.h>
#include <openloader/core/game_symbols.h>
#include <openloader/gamedata/gamedata.h>

#include <openloader_internal/thread_queue.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace openloader::core {

namespace {

constexpr size_t MaxInnerPacketSize = 512;
constexpr size_t FrameHeaderSize    = 3;
constexpr size_t MaxClientWalkHops  = 256;

struct GameSpan {
	const uint8_t* begin;
	const uint8_t* end;
};

using SendActiveSessionPacketFn = int64_t (*)(void* session, const GameSpan* span);
using ServerInstanceFn          = void* (*)();
using ServerSendPacketSpanFn    = void (*)(void* server, uint32_t clientId, const GameSpan* span);
using CurrentServerGameFn       = void* (__cdecl*)();

struct NetworkApi {
	void*                     activeSession           = nullptr;
	uintptr_t                 sessionKind             = 0;
	uintptr_t                 sessionId               = 0;
	uintptr_t                 sessionConnection       = 0;
	SendActiveSessionPacketFn sendActiveSessionPacket = nullptr;
	ServerInstanceFn          serverInstance          = nullptr;
	ServerSendPacketSpanFn    serverSendPacketSpan    = nullptr;
	uintptr_t                 gameFirstClient         = 0;
	uintptr_t                 clientNext              = 0;
	uintptr_t                 clientId                = 0;
	uintptr_t                 clientGame              = 0;
	uintptr_t                 clientPlayerUnit        = 0;
	uintptr_t                 clientUnitKind          = 0;
	uintptr_t                 clientUnitId            = 0;
	uintptr_t                 unitId                  = 0;
	uint8_t                   packetId                = 0;
	uint8_t                   sessionRoleOffline      = 0;
	uint8_t                   sessionRoleListenBit    = 0;
	CurrentServerGameFn       currentServerGame       = nullptr;
};

class Binder {
public:
	explicit Binder(const GameSymbols& symbols) noexcept : symbols_(symbols) {}

	template <class F>
	void Fn(const char* name, F& out) noexcept {
		if (missing_ == nullptr && (out = symbols_.Fn<F>(name)) == nullptr) {
			missing_ = name;
		}
	}

	void Var(const char* name, void*& out) noexcept {
		if (missing_ == nullptr && (out = symbols_.Var(name)) == nullptr) {
			missing_ = name;
		}
	}

	void Field(const char* name, uintptr_t& out) noexcept {
		if (missing_ != nullptr) {
			return;
		}
		if (const auto value = symbols_.Field(name)) {
			out = *value;
		} else {
			missing_ = name;
		}
	}

	void ConstByte(const char* name, uint8_t& out) noexcept {
		if (missing_ != nullptr) {
			return;
		}
		const auto value = symbols_.Const(name);
		if (value && *value <= 0xFFu) {
			out = static_cast<uint8_t>(*value);
		} else {
			missing_ = name;
		}
	}

	[[nodiscard]] const char* Missing() const noexcept { return missing_; }

private:
	const GameSymbols& symbols_;
	const char*        missing_ = nullptr;
};

// Structured-exception guards stay in plain functions with no C++ destructors.
bool ReadBytes(const void* base, size_t offset, void* out, size_t size) noexcept {
#ifdef _WIN32
	__try {
		std::memcpy(out, static_cast<const uint8_t*>(base) + offset, size);
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
#else
	std::memcpy(out, static_cast<const uint8_t*>(base) + offset, size);
	return true;
#endif
}

template <class T>
bool ReadField(const void* base, size_t offset, T& out) noexcept {
	return base != nullptr && ReadBytes(base, offset, &out, sizeof(T));
}

bool CallSendToHost(SendActiveSessionPacketFn fn, void* session, const GameSpan* span) noexcept {
#ifdef _WIN32
	__try {
		(void)fn(session, span);
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
#else
	(void)fn(session, span);
	return true;
#endif
}

void* CallPtrFn(void* (*fn)()) noexcept {
#ifdef _WIN32
	__try {
		return fn();
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return nullptr;
	}
#else
	return fn();
#endif
}

// Offline alone is single player, the listen bit alone a TCP client, both together the TCP host.
frontend::NetworkRole RoleOfSessionKind(uint32_t kind, const NetworkApi& api) noexcept {
	const uint32_t offline = api.sessionRoleOffline;
	const uint32_t listen  = api.sessionRoleListenBit;
	if (kind == offline) {
		return frontend::NetworkRole::Local;
	}
	if (kind == listen) {
		return frontend::NetworkRole::Client;
	}
	if (kind == (offline | listen)) {
		return frontend::NetworkRole::Host;
	}
	return frontend::NetworkRole::None;
}

bool CallSendToClient(ServerSendPacketSpanFn fn, void* server, uint32_t clientId, const GameSpan* span) noexcept {
#ifdef _WIN32
	__try {
		fn(server, clientId, span);
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
#else
	fn(server, clientId, span);
	return true;
#endif
}

class HostNetworkGame final : public frontend::NetworkGame {
public:
	HostNetworkGame(Core& core, const internal::ThreadQueues& threads, const NetworkApi& api) noexcept
		: core_(core), threads_(threads), api_(api) {}

	void Bind(frontend::NetworkReceiver*) noexcept override {}

	frontend::NetworkSession Session() noexcept override {
		frontend::NetworkSession session {};
		uint32_t                 kind       = 0;
		uint32_t                 id         = 0;
		uintptr_t                connection = 0;
		if (!ReadField(api_.activeSession, api_.sessionKind, kind) || !ReadField(api_.activeSession, api_.sessionId, id) ||
		    !ReadField(api_.activeSession, api_.sessionConnection, connection)) {
			return session;
		}
		session.role         = RoleOfSessionKind(kind, api_);
		session.sessionId    = id;
		session.hasTransport = connection != 0;
		session.transport    = static_cast<uint64_t>(connection);
		return session;
	}

	bool SendToHost(const uint8_t* packet, size_t size) noexcept override {
		if (packet == nullptr || size == 0 || size > MaxInnerPacketSize) {
			return false;
		}
		const frontend::NetworkSession session = Session();
		if (session.role != frontend::NetworkRole::Client || !session.hasTransport) {
			return false;
		}
		std::array<uint8_t, FrameHeaderSize + MaxInnerPacketSize> frame {};
		frame[0] = api_.packetId;
		frame[1] = static_cast<uint8_t>(size & 0xFFu);
		frame[2] = static_cast<uint8_t>((size >> 8) & 0xFFu);
		std::memcpy(frame.data() + FrameHeaderSize, packet, size);
		const GameSpan span {frame.data(), frame.data() + FrameHeaderSize + size};
		return CallSendToHost(api_.sendActiveSessionPacket, api_.activeSession, &span);
	}

	bool SendToClient(uint32_t clientId, const uint8_t* packet, size_t size) noexcept override {
		if (packet == nullptr || size == 0 || size > MaxInnerPacketSize) {
			return false;
		}
		void* server = CallPtrFn(api_.serverInstance);
		if (server == nullptr) {
			return false;
		}
		std::array<uint8_t, FrameHeaderSize + MaxInnerPacketSize> frame {};
		frame[0] = api_.packetId;
		frame[1] = static_cast<uint8_t>(size & 0xFFu);
		frame[2] = static_cast<uint8_t>((size >> 8) & 0xFFu);
		std::memcpy(frame.data() + FrameHeaderSize, packet, size);
		const GameSpan span {frame.data(), frame.data() + FrameHeaderSize + size};
		return CallSendToClient(api_.serverSendPacketSpan, server, clientId, &span);
	}

	uint64_t NowNs() noexcept override {
#ifdef _WIN32
		LARGE_INTEGER frequency {}, counter {};
		QueryPerformanceFrequency(&frequency);
		QueryPerformanceCounter(&counter);
		const auto f = static_cast<uint64_t>(frequency.QuadPart);
		const auto c = static_cast<uint64_t>(counter.QuadPart);
		return f != 0 ? (c / f) * 1'000'000'000ull + ((c % f) * 1'000'000'000ull) / f : 0;
#else
		const auto now = std::chrono::steady_clock::now().time_since_epoch();
		return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
#endif
	}

	bool OnGameThreadWithGame() noexcept override {
		return threads_.isGameThread() && CurrentServerGame() != nullptr;
	}

	D2RL::Network::Result ResolvePeerPlayer(const OwnerKey& owner, uint32_t clientId, D2RL::PlayerHandle* player) noexcept override {
		if (player == nullptr) {
			return D2RL::Network::Result::InvalidArgument;
		}
		*player = D2RL::InvalidPlayerHandle;
		if (api_.currentServerGame == nullptr) {
			return D2RL::Network::Result::Unavailable;
		}
		if (!threads_.isGameThread()) {
			return D2RL::Network::Result::Busy;
		}
		void* game = CurrentServerGame();
		if (game == nullptr) {
			return D2RL::Network::Result::Busy;
		}
		void* client = nullptr;
		if (!ReadField(game, api_.gameFirstClient, client)) {
			return D2RL::Network::Result::NotConnected;
		}
		for (size_t hops = 0; client != nullptr && hops < MaxClientWalkHops; ++hops) {
			uint32_t id = 0;
			if (!ReadField(client, api_.clientId, id)) {
				return D2RL::Network::Result::NotConnected;
			}
			if (id == clientId) {
				void*    ownerGame      = nullptr;
				void*    unit           = nullptr;
				uint32_t unitKind       = 1;
				uint32_t expectedUnitId = 0;
				uint32_t actualUnitId   = 0;
				if (!ReadField(client, api_.clientGame, ownerGame) || ownerGame != game ||
				    !ReadField(client, api_.clientPlayerUnit, unit) || unit == nullptr ||
				    !ReadField(client, api_.clientUnitKind, unitKind) || unitKind != 0 ||
				    !ReadField(client, api_.clientUnitId, expectedUnitId) ||
				    !ReadField(unit, api_.unitId, actualUnitId) || actualUnitId != expectedUnitId) {
					return D2RL::Network::Result::NotConnected;
				}
				gamedata::GameDataServices* services = gamedata::GameDataServices::For(core_);
				if (services == nullptr) {
					return D2RL::Network::Result::Unavailable;
				}
				const uint64_t handle = services->Handles().AcquirePlayer(owner, actualUnitId);
				if (handle == 0) {
					return D2RL::Network::Result::Unavailable;
				}
				*player = static_cast<D2RL::PlayerHandle>(handle);
				return D2RL::Network::Result::Success;
			}
			void* next = nullptr;
			if (!ReadField(client, api_.clientNext, next)) {
				return D2RL::Network::Result::NotConnected;
			}
			client = next;
		}
		return D2RL::Network::Result::NotConnected;
	}

private:
	void* CurrentServerGame() const noexcept {
		return api_.currentServerGame != nullptr ? CallPtrFn(api_.currentServerGame) : nullptr;
	}

	Core&                         core_;
	const internal::ThreadQueues& threads_;
	NetworkApi                    api_;
};

}

std::unique_ptr<frontend::NetworkGame> CreateNetworkGame(Core& core, const internal::ThreadQueues& threads,
                                                         const GameSymbols& symbols, uint8_t& packetId, const char*& missing) {
	NetworkApi api;
	Binder     bind(symbols);
	bind.Var("game.var.active_session", api.activeSession);
	bind.Field("game.field.session.kind", api.sessionKind);
	bind.Field("game.field.session.id", api.sessionId);
	bind.Field("game.field.session.connection", api.sessionConnection);
	bind.Fn("game.fn.orig_SendActiveGameSessionPacket", api.sendActiveSessionPacket);
	bind.Fn("game.fn.server_instance", api.serverInstance);
	bind.Fn("game.fn.server_send_packet_span", api.serverSendPacketSpan);
	bind.Field("game.field.game.first_client", api.gameFirstClient);
	bind.Field("game.field.client.next", api.clientNext);
	bind.Field("game.field.client.id", api.clientId);
	bind.Field("game.field.client.game", api.clientGame);
	bind.Field("game.field.client.player_unit", api.clientPlayerUnit);
	bind.Field("game.field.client.unit_kind", api.clientUnitKind);
	bind.Field("game.field.client.unit_id", api.clientUnitId);
	bind.Field("game.field.unit.id", api.unitId);
	bind.ConstByte("game.const.plugin_channel_packet_id", api.packetId);
	bind.ConstByte("game.const.session_role_offline", api.sessionRoleOffline);
	bind.ConstByte("game.const.session_role_listen_bit", api.sessionRoleListenBit);
	if (bind.Missing() != nullptr) {
		missing = bind.Missing();
		return nullptr;
	}
	if (api.sessionRoleOffline == 0 || api.sessionRoleListenBit == 0 || (api.sessionRoleOffline & api.sessionRoleListenBit) != 0) {
		missing = "invalid session role constants";
		return nullptr;
	}
	api.currentServerGame = symbols.Fn<CurrentServerGameFn>("host.fn.current_server_game");
	packetId              = api.packetId;
	missing               = nullptr;
	return std::make_unique<HostNetworkGame>(core, threads, api);
}

}
