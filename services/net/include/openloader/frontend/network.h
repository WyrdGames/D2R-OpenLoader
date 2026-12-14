#pragma once

// Network service (id 6, v1). Plugins register private channels keyed by
// (plugin id, load scope, local channel id); a client connects each channel
// to the host and both sides exchange messages of up to 224 bytes inside the
// game's own connection.

#include <openloader/frontend/common.h>

#include <D2RLPlugin/network.h>

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace openloader::frontend {

// Session role of the game session.
enum class NetworkRole : uint32_t {
	None   = 0,
	Host   = 1, // the game server of a multiplayer session
	Client = 2, // a TCP client; needs a transport
	Local  = 3, // single player: host and client in one process
};

struct NetworkSession {
	NetworkRole role         = NetworkRole::None;
	uint64_t    sessionId    = 0;
	bool        hasTransport = false; // != 0
	uint64_t    transport    = 0;     // identity; a different value is a new session
};

// Called by the game backend with packets it received. A packet is the inner
// D2RL packet (header plus payload) without the transport frame.
class NetworkReceiver {
public:
	virtual ~NetworkReceiver() = default;
	// A host packet arrived at this client.
	virtual void ReceiveFromHost(const uint8_t* packet, size_t size) noexcept = 0;
	// A client packet arrived at this host.
	virtual void ReceiveFromClient(uint32_t clientId, const uint8_t* packet, size_t size) noexcept = 0;
	// A remote client left this host: its peers and rate limit state go, with no packet or callback.
	virtual void ForgetClient(uint32_t clientId) noexcept = 0;
	// Session changes, connect timeouts and pending events.
	virtual void Pump() noexcept = 0;
};

// Game-side access used by the provider.
class NetworkGame {
public:
	virtual ~NetworkGame() = default;

	// The receiver the backend hands incoming packets to; null unbinds.
	virtual void Bind(NetworkReceiver* receiver) noexcept = 0;

	[[nodiscard]] virtual NetworkSession Session() noexcept = 0;
	// Send one inner packet. False when the transport refused it.
	virtual bool SendToHost(const uint8_t* packet, size_t size) noexcept                    = 0;
	virtual bool SendToClient(uint32_t clientId, const uint8_t* packet, size_t size) noexcept = 0;

	// Monotonic time in nanoseconds.
	[[nodiscard]] virtual uint64_t NowNs() noexcept = 0;

	// True on the game thread while a server game is current.
	[[nodiscard]] virtual bool OnGameThreadWithGame() noexcept = 0;

	// Resolves a game client id of the current game to a player handle.
	// Success, NotConnected (no such client or not in game) or Unavailable.
	virtual D2RL::Network::Result ResolvePeerPlayer(const core::OwnerKey& owner, uint32_t clientId, D2RL::PlayerHandle* player) noexcept = 0;
};

class NetworkProvider final : public ProviderBase, public NetworkReceiver {
public:
	explicit NetworkProvider(NetworkGame& game);
	~NetworkProvider() override;

	[[nodiscard]] D2RL::ServiceId Id() const noexcept override { return D2RL::ServiceId::Network; }
	[[nodiscard]] uint32_t Version() const noexcept override { return D2RL::NetworkService::AbiVersion; }
	[[nodiscard]] const void* Table() const noexcept override;

	bool PublishOwner(const core::OwnerKey& owner) noexcept override;
	void QuiesceOwner(const core::OwnerKey& owner) noexcept override;
	void FinalizeOwner(const core::OwnerKey& owner) noexcept override;

	void ReceiveFromHost(const uint8_t* packet, size_t size) noexcept override;
	void ReceiveFromClient(uint32_t clientId, const uint8_t* packet, size_t size) noexcept override;
	void ForgetClient(uint32_t clientId) noexcept override;
	void Pump() noexcept override;

	[[nodiscard]] size_t ChannelCount() const;
	[[nodiscard]] size_t PeerCount() const;

	// Service entry points (the static table forwards here).
	D2RL::Network::Result RegisterChannel(const D2RL::PluginContext* context, const D2RL::Network::ChannelRegistration* registration,
	                                      D2RL::Network::ChannelHandle* handle) noexcept;
	D2RL::Network::Result UnregisterChannel(const D2RL::PluginContext* context, D2RL::Network::ChannelHandle handle) noexcept;
	D2RL::Network::Result GetChannelInfo(const D2RL::PluginContext* context, D2RL::Network::ChannelHandle handle,
	                                     D2RL::Network::ChannelInfo* info) noexcept;
	D2RL::Network::Result ConnectToHost(const D2RL::PluginContext* context, D2RL::Network::ChannelHandle handle) noexcept;
	D2RL::Network::Result SendToHost(const D2RL::PluginContext* context, D2RL::Network::ChannelHandle handle, uint16_t messageId,
	                                 const void* data, uint32_t size) noexcept;
	D2RL::Network::Result SendToClient(const D2RL::PluginContext* context, D2RL::Network::ChannelHandle handle, D2RL::Network::PeerHandle peer,
	                                   uint16_t messageId, const void* data, uint32_t size) noexcept;
	D2RL::Network::Result GetPeerPlayer(const D2RL::PluginContext* context, D2RL::Network::ChannelHandle handle, D2RL::Network::PeerHandle peer,
	                                    D2RL::PlayerHandle* player) noexcept;

	// Token bucket of the send rate limiter.
	struct Bucket {
		uint64_t last     = 0;
		double   messages = 0;
		double   bytes    = 0;
	};

protected:
	void OnAttach() noexcept override;
	void OnDetach() noexcept override;

private:
	enum class Stage : uint8_t { Staged = 0, Active = 1, Closing = 2 };

	struct Channel {
		core::OwnerKey owner;
		uint64_t       handle = 0;
		uint32_t       scope  = 0;
		std::string    pluginId;
		uint16_t       localId = 0;
		uint64_t       token   = 0;
		D2RL::Network::HostMessageCallback     hostMessage     = nullptr;
		D2RL::Network::ClientMessageCallback   clientMessage   = nullptr;
		D2RL::Network::ConnectionStateCallback connectionState = nullptr;
		void*                                  userData        = nullptr;

		Stage                          stage      = Stage::Staged;
		D2RL::Network::ConnectionState connection = D2RL::Network::ConnectionState::Disconnected;
		D2RL::Network::RejectionReason reason     = D2RL::Network::RejectionReason::None;
		uint16_t                       remoteId   = 0;
		uint32_t                       attempt    = 0;
		uint64_t                       localPeer  = 0;
		uint32_t                       sequence   = 1;
		uint32_t                       receiveSequence = 1; //Next host data sequence
		uint64_t                       session    = 0;
		uint64_t                       serial     = 0;
		uint64_t                       eventPeer  = 0;
		uint64_t                       deadline   = 0;
		uint64_t                       nextRetry  = 0;
		Bucket                         localBucket;
		Bucket                         hostBucket;
		Bucket                         receiveBucket; //Host data received
		uint32_t                       inFlight = 0;
	};

	// Host-side record of one connected client channel.
	struct Peer {
		uint64_t channel  = 0;
		uint32_t clientId = 0;
		uint16_t hostId   = 0;
		uint32_t attempt  = 0;
		uint64_t handle   = 0;
		uint32_t sequence = 1;
		uint64_t session  = 0;
		Bucket   bucket;
	};

	enum class EventKind : uint8_t { HostMessage = 0, ClientMessage = 1, Connection = 2 };

	struct Event {
		EventKind                      kind = EventKind::Connection;
		core::OwnerKey                 owner;
		uint64_t                       channel   = 0;
		uint64_t                       peer      = 0;
		uint16_t                       messageId = 0;
		std::vector<uint8_t>           data;
		D2RL::Network::ConnectionState state  = D2RL::Network::ConnectionState::Disconnected;
		D2RL::Network::RejectionReason reason = D2RL::Network::RejectionReason::None;
		uint64_t                       serial  = 0;
		uint64_t                       session = 0;
	};

	struct Outgoing {
		bool                 toHost   = false;
		uint32_t             clientId = 0;
		std::vector<uint8_t> packet;
	};

	using Lock = std::unique_lock<std::mutex>;

	// Session handling under the lock.
	void PumpLocked(std::vector<Event>& events);
	[[nodiscard]] bool Unavailable() const noexcept;
	[[nodiscard]] bool SessionCurrent(const Channel& channel) const noexcept;
	void SetConnection(Channel& channel, D2RL::Network::ConnectionState state, D2RL::Network::RejectionReason reason, uint64_t peer,
	                   std::vector<Event>& events);
	void QueueMessage(const Channel& channel, EventKind kind, uint64_t peer, uint16_t messageId, const uint8_t* data, uint32_t size,
	                  std::vector<Event>& events) const;
	void RemoveChannelLocked(Channel& channel, std::vector<Outgoing>& outgoing);
	void ClosePeersLocked(uint64_t channel, std::vector<Outgoing>& outgoing);
	[[nodiscard]] Peer* FindPeer(uint64_t handle);
	[[nodiscard]] Peer* FindPeer(uint32_t clientId, uint16_t hostId);
	// Waits until no callback of the channel runs, unless this thread is
	// inside a network callback (unregister and quiesce).
	void WaitIdle(Lock& lock, uint64_t handle);
	void DropOwnerChannels(const core::OwnerKey& owner, bool notify);

	void HandleConnectRequest(uint32_t clientId, const uint8_t* payload, size_t size, std::vector<Outgoing>& outgoing);
	void Malformed();

	void Flush(std::vector<Event>& events, std::vector<Outgoing>& outgoing);
	void Dispatch(std::vector<Event>& events);
	void Send(std::vector<Outgoing>& outgoing);

	NetworkGame&       game_;
	mutable std::mutex mutex_;
	std::condition_variable idle_;

	std::map<uint64_t, Channel> channels_;
	std::map<uint64_t, Peer>    peers_; // by peer handle
	std::map<uint32_t, Bucket>  connectBuckets_;

	NetworkSession session_;
	bool           sessionKnown_     = false;
	bool           malformedLogged_  = false;
	HandleCounter  channelHandles_;
	uint64_t       nextPeer_    = 1;
	uint32_t       nextAttempt_ = 1;
	uint16_t       nextHostId_  = 1;
};

}
