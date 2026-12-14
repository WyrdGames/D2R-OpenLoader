// Network service (id 6, v1).
// Each table entry is a noexcept wrapper that forwards to an implementation:
// registerChannel
// unregisterChannel
// getChannelInfo
// connectToHost
// sendToHost
// sendToClient
// getPeerPlayer
// Session pump, session reset, connection event emit
// Event dispatch, callback invoke, rate limiter
// Packet build, packet parse, client packet
// handler, host connect handler around.

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <openloader/core/fault.h>
#include <openloader/frontend/network.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <string_view>

namespace openloader::frontend {

namespace {

using D2RL::Network::ChannelHandle;
using D2RL::Network::ConnectionState;
using D2RL::Network::PeerHandle;
using D2RL::Network::RejectionReason;
using D2RL::Network::Result;

std::atomic<NetworkProvider*> g_provider {nullptr};

// Depth of network callbacks running on this thread (incremented around each
// plugin callback).
thread_local int t_callbackDepth = 0;

constexpr uint64_t Second          = 1'000'000'000ull;
constexpr uint64_t ConnectTimeout  = 5 * Second;       // = now + 5 s
constexpr uint64_t ConnectRetry    = Second / 2;       // = now + 0.5 s
constexpr size_t   HeaderSize      = 0x12;
constexpr uint32_t PacketOverhead  = 0x12;             // limiter cost is size
constexpr uint8_t  PacketVersion   = 1;

enum PacketKind : uint8_t {
	KindConnect = 1,
	KindAccept  = 2,
	KindReject  = 3,
	KindData    = 4,
	KindClose   = 5,
	KindLast    = 11, // the parser accepts 1..11; 6..11 are not handled by the channel code
};

struct BucketRates {
	double messagesPerSecond;
	double bytesPerSecond;
	double messageCap;
	double byteCap;
};

// Channel and peer buckets: 32 messages/s capped at 64, 8192 bytes/s capped
// at 16384 (arguments of the calls).
constexpr BucketRates TrafficRates {32.0, 8192.0, 64.0, 16384.0};
// Host connect-request bucket: 4 messages/s and 1024 bytes/s, byte cap 2048
// (inline limiter in the host connect handler). The message cap is loaded
// from together with the byte cap; UNCONFIRMED: 8.
constexpr BucketRates ConnectRates {4.0, 1024.0, 8.0, 2048.0};

template <class ChannelT>
void ResetTraffic(ChannelT& channel) {
	// on a new attempt: send and receive sequences restart at 1 and
	// both rate buckets are refilled.
	channel.sequence        = 1;
	channel.receiveSequence = 1;
	channel.hostBucket      = {};
	channel.localBucket     = {};
	channel.receiveBucket   = {};
}

bool Take(NetworkProvider::Bucket& bucket, uint64_t now, uint32_t cost, const BucketRates& rates) {
	if (bucket.last == 0) {
		bucket.last     = now == 0 ? 1 : now;
		bucket.messages = rates.messageCap;
		bucket.bytes    = rates.byteCap;
	} else {
		const double elapsed = static_cast<double>(now - bucket.last) / 1e9;
		bucket.last          = now;
		bucket.messages      = std::min(rates.messageCap, bucket.messages + elapsed * rates.messagesPerSecond);
		bucket.bytes         = std::min(rates.byteCap, bucket.bytes + elapsed * rates.bytesPerSecond);
	}
	if (bucket.messages < 1.0 || bucket.bytes < static_cast<double>(cost)) {
		return false;
	}
	bucket.messages -= 1.0;
	bucket.bytes -= static_cast<double>(cost);
	return true;
}

void Put16(std::vector<uint8_t>& out, uint16_t value) {
	out.push_back(static_cast<uint8_t>(value));
	out.push_back(static_cast<uint8_t>(value >> 8));
}

void Put32(std::vector<uint8_t>& out, uint32_t value) {
	for (int i = 0; i < 4; ++i) {
		out.push_back(static_cast<uint8_t>(value >> (8 * i)));
	}
}

uint16_t Get16(const uint8_t* p) {
	return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

uint32_t Get32(const uint8_t* p) {
	return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
	       (static_cast<uint32_t>(p[3]) << 24);
}

//"D2RL", version, kind, two zero bytes, channel, message id,
// sequence, payload length, payload.
std::vector<uint8_t> BuildPacket(uint8_t kind, uint16_t channel, uint16_t messageId, uint32_t sequence, const uint8_t* payload,
                                 size_t size) {
	std::vector<uint8_t> out;
	out.reserve(HeaderSize + size);
	out.insert(out.end(), {'D', '2', 'R', 'L', PacketVersion, kind, 0, 0});
	Put16(out, channel);
	Put16(out, messageId);
	Put32(out, sequence);
	Put16(out, static_cast<uint16_t>(size));
	if (size != 0) {
		out.insert(out.end(), payload, payload + size);
	}
	return out;
}

struct Packet {
	uint8_t        kind      = 0;
	uint16_t       channel   = 0;
	uint16_t       messageId = 0;
	uint32_t       sequence  = 0;
	const uint8_t* payload   = nullptr;
	uint16_t       size      = 0;
};

bool ParsePacket(const uint8_t* data, size_t size, Packet& packet) {
	if (data == nullptr || size < HeaderSize || std::memcmp(data, "D2RL", 4) != 0 || data[4] != PacketVersion) {
		return false;
	}
	packet.kind = data[5];
	if (packet.kind < KindConnect || packet.kind > KindLast || data[6] != 0 || data[7] != 0) {
		return false;
	}
	packet.channel   = Get16(data + 8);
	packet.messageId = Get16(data + 0xa);
	packet.sequence  = Get32(data + 0xc);
	packet.size      = Get16(data + 0x10);
	if (size != HeaderSize + packet.size) {
		return false;
	}
	if (packet.kind >= KindData && packet.size > D2RL::Network::MaxPayloadSize) {
		return false;
	}
	packet.payload = data + HeaderSize;
	return true;
}

// Structured-exception guards. Kept free of C++ objects so __try is allowed.
bool GuardedCopy(void* destination, const void* source, uint32_t size) noexcept {
	__try {
		std::memcpy(destination, source, size);
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
}

bool GuardedHost(D2RL::Network::HostMessageCallback callback, const D2RL::PluginContext* context, ChannelHandle channel,
                 PeerHandle peer, uint16_t messageId, const void* data, uint32_t size, void* userData,
                 api::FaultCapture* fault) noexcept {
	__try {
		callback(context, channel, peer, messageId, data, size, userData);
		return true;
	} __except (core::CaptureFault(GetExceptionInformation(), fault)) {
		return false;
	}
}

bool GuardedClient(D2RL::Network::ClientMessageCallback callback, const D2RL::PluginContext* context, ChannelHandle channel,
                   uint16_t messageId, const void* data, uint32_t size, void* userData, api::FaultCapture* fault) noexcept {
	__try {
		callback(context, channel, messageId, data, size, userData);
		return true;
	} __except (core::CaptureFault(GetExceptionInformation(), fault)) {
		return false;
	}
}

bool GuardedConnection(D2RL::Network::ConnectionStateCallback callback, const D2RL::PluginContext* context,
                       const D2RL::Network::ConnectionEvent* event, void* userData, api::FaultCapture* fault) noexcept {
	__try {
		callback(context, event, userData);
		return true;
	} __except (core::CaptureFault(GetExceptionInformation(), fault)) {
		return false;
	}
}

NetworkProvider* Attached() noexcept {
	return g_provider.load(std::memory_order_acquire);
}

Result __cdecl TableRegisterChannel(const D2RL::PluginContext* context, const D2RL::Network::ChannelRegistration* registration,
                                    ChannelHandle* handle) noexcept {
	auto* provider = Attached();
	return provider != nullptr ? provider->RegisterChannel(context, registration, handle) : Result::Unavailable;
}

Result __cdecl TableUnregisterChannel(const D2RL::PluginContext* context, ChannelHandle handle) noexcept {
	auto* provider = Attached();
	return provider != nullptr ? provider->UnregisterChannel(context, handle) : Result::Unavailable;
}

Result __cdecl TableGetChannelInfo(const D2RL::PluginContext* context, ChannelHandle handle, D2RL::Network::ChannelInfo* info) noexcept {
	auto* provider = Attached();
	return provider != nullptr ? provider->GetChannelInfo(context, handle, info) : Result::Unavailable;
}

Result __cdecl TableConnectToHost(const D2RL::PluginContext* context, ChannelHandle handle) noexcept {
	auto* provider = Attached();
	return provider != nullptr ? provider->ConnectToHost(context, handle) : Result::Unavailable;
}

Result __cdecl TableSendToHost(const D2RL::PluginContext* context, ChannelHandle handle, uint16_t messageId, const void* data,
                               uint32_t size) noexcept {
	auto* provider = Attached();
	return provider != nullptr ? provider->SendToHost(context, handle, messageId, data, size) : Result::Unavailable;
}

Result __cdecl TableSendToClient(const D2RL::PluginContext* context, ChannelHandle handle, PeerHandle peer, uint16_t messageId,
                                 const void* data, uint32_t size) noexcept {
	auto* provider = Attached();
	return provider != nullptr ? provider->SendToClient(context, handle, peer, messageId, data, size) : Result::Unavailable;
}

Result __cdecl TableGetPeerPlayer(const D2RL::PluginContext* context, ChannelHandle handle, PeerHandle peer,
                                  D2RL::PlayerHandle* player) noexcept {
	auto* provider = Attached();
	return provider != nullptr ? provider->GetPeerPlayer(context, handle, peer, player) : Result::Unavailable;
}

constexpr D2RL::NetworkService Table {
	.serviceSize       = D2RL::NetworkServiceSize,
	.serviceVersion    = D2RL::NetworkService::AbiVersion,
	.registerChannel   = TableRegisterChannel,
	.unregisterChannel = TableUnregisterChannel,
	.getChannelInfo    = TableGetChannelInfo,
	.connectToHost     = TableConnectToHost,
	.sendToHost        = TableSendToHost,
	.sendToClient      = TableSendToClient,
	.getPeerPlayer     = TableGetPeerPlayer,
};

struct DepthScope {
	DepthScope() { ++t_callbackDepth; }
	~DepthScope() { --t_callbackDepth; }
};

}

NetworkProvider::NetworkProvider(NetworkGame& game) : game_(game) {}

NetworkProvider::~NetworkProvider() {
	Detach();
}

const void* NetworkProvider::Table() const noexcept {
	return &openloader::frontend::Table;
}

void NetworkProvider::OnAttach() noexcept {
	g_provider.store(this, std::memory_order_release);
	game_.Bind(this);
}

void NetworkProvider::OnDetach() noexcept {
	game_.Bind(nullptr);
	NetworkProvider* expected = this;
	g_provider.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
}

size_t NetworkProvider::ChannelCount() const {
	Lock lock(mutex_);
	return channels_.size();
}

size_t NetworkProvider::PeerCount() const {
	Lock lock(mutex_);
	return peers_.size();
}

// ---------------------------------------------------------------------------
// Session state

bool NetworkProvider::Unavailable() const noexcept {
	switch (session_.role) {
	case NetworkRole::Host:
	case NetworkRole::Local: return false;
	case NetworkRole::Client: return !session_.hasTransport;
	default: return true;
	}
}

bool NetworkProvider::SessionCurrent(const Channel& channel) const noexcept {
	return channel.session == session_.sessionId;
}

void NetworkProvider::SetConnection(Channel& channel, ConnectionState state, RejectionReason reason, uint64_t peer,
                                    std::vector<Event>& events) {
	if (channel.connection == state && channel.reason == reason && channel.eventPeer == peer) {
		return;
	}
	channel.connection = state;
	channel.reason     = reason;
	channel.eventPeer  = peer;
	++channel.serial;
	if (channel.connectionState == nullptr || channel.stage != Stage::Active) {
		return;
	}
	Event event;
	event.kind    = EventKind::Connection;
	event.owner   = channel.owner;
	event.channel = channel.handle;
	event.peer    = peer;
	event.state   = state;
	event.reason  = reason;
	event.serial  = channel.serial;
	event.session = session_.sessionId;
	events.push_back(std::move(event));
}

void NetworkProvider::QueueMessage(const Channel& channel, EventKind kind, uint64_t peer, uint16_t messageId, const uint8_t* data,
                                   uint32_t size, std::vector<Event>& events) const {
	if ((kind == EventKind::HostMessage && channel.hostMessage == nullptr) ||
	    (kind == EventKind::ClientMessage && channel.clientMessage == nullptr)) {
		return;
	}
	Event event;
	event.kind      = kind;
	event.owner     = channel.owner;
	event.channel   = channel.handle;
	event.peer      = peer;
	event.messageId = messageId;
	event.data.assign(data, data + size);
	event.session = session_.sessionId;
	events.push_back(std::move(event));
}

// Notices role, session and transport changes ( resets
// every channel to Disconnected/None) and times out connect attempts.
void NetworkProvider::PumpLocked(std::vector<Event>& events) {
	const NetworkSession now = game_.Session();
	if (!sessionKnown_ || now.role != session_.role || now.sessionId != session_.sessionId || now.hasTransport != session_.hasTransport ||
	    now.transport != session_.transport) {
		session_         = now;
		sessionKnown_    = true;
		malformedLogged_ = false;
		nextHostId_      = 1;
		for (auto& [handle, channel] : channels_) {
			channel.remoteId  = 0;
			channel.attempt   = 0;
			channel.localPeer = 0;
			channel.deadline  = 0;
			channel.nextRetry = 0;
			ResetTraffic(channel);
			// A channel that is already Disconnected drops its reason and peer
			// without an event; any other state reports Disconnected/None.
			if (channel.connection == ConnectionState::Disconnected) {
				channel.reason    = RejectionReason::None;
				channel.eventPeer = 0;
				continue;
			}
			SetConnection(channel, ConnectionState::Disconnected, RejectionReason::None, 0, events);
		}
		peers_.clear();
		connectBuckets_.clear();
	}
	const uint64_t time = game_.NowNs();
	for (auto& [handle, channel] : channels_) {
		// Closing channels (owner quiesced) keep their connection state.
		if (channel.stage == Stage::Active && channel.connection == ConnectionState::Connecting && time >= channel.deadline) {
			channel.attempt = 0;
			SetConnection(channel, ConnectionState::Rejected, RejectionReason::HostUnavailable, 0, events);
		}
	}
}

NetworkProvider::Peer* NetworkProvider::FindPeer(uint64_t handle) {
	const auto it = peers_.find(handle);
	return it != peers_.end() ? &it->second : nullptr;
}

NetworkProvider::Peer* NetworkProvider::FindPeer(uint32_t clientId, uint16_t hostId) {
	for (auto& [handle, peer] : peers_) {
		if (peer.clientId == clientId && peer.hostId == hostId && peer.session == session_.sessionId) {
			return &peer;
		}
	}
	return nullptr;
}

// Close packets for every client connected to the channel (kind 5 with the
// peer's host channel id), then the peer records go.
void NetworkProvider::ClosePeersLocked(uint64_t channel, std::vector<Outgoing>& outgoing) {
	for (auto it = peers_.begin(); it != peers_.end();) {
		if (it->second.channel != channel) {
			++it;
			continue;
		}
		if (it->second.session == session_.sessionId) {
			outgoing.push_back({false, it->second.clientId, BuildPacket(KindClose, it->second.hostId, 0, 0, nullptr, 0)});
		}
		it = peers_.erase(it);
	}
}

void NetworkProvider::RemoveChannelLocked(Channel& channel, std::vector<Outgoing>& outgoing) {
	channel.stage = Stage::Closing;
	ClosePeersLocked(channel.handle, outgoing);
	if (session_.role == NetworkRole::Client && channel.connection == ConnectionState::Connected && SessionCurrent(channel) &&
	    channel.remoteId != 0) {
		outgoing.push_back({true, 0, BuildPacket(KindClose, channel.remoteId, 0, 0, nullptr, 0)});
	}
}

void NetworkProvider::WaitIdle(Lock& lock, uint64_t handle) {
	if (t_callbackDepth != 0) {
		return;
	}
	idle_.wait(lock, [&] {
		const auto it = channels_.find(handle);
		return it == channels_.end() || it->second.inFlight == 0;
	});
}

void NetworkProvider::Malformed() {
	if (malformedLogged_) {
		return;
	}
	malformedLogged_ = true;
	Log(core::LogLevel::Warn, "Dropped a malformed private OpenLoader plugin-network packet.");
}

// ---------------------------------------------------------------------------
// Dispatch

void NetworkProvider::Send(std::vector<Outgoing>& outgoing) {
	for (const auto& item : outgoing) {
		if (item.toHost) {
			game_.SendToHost(item.packet.data(), item.packet.size());
		} else {
			game_.SendToClient(item.clientId, item.packet.data(), item.packet.size());
		}
	}
	outgoing.clear();
}

void NetworkProvider::Flush(std::vector<Event>& events, std::vector<Outgoing>& outgoing) {
	Send(outgoing);
	Dispatch(events);
}

//. Each event re-validates its owner (published, same generation)
// and its channel (active, same session; a connection event must still be
// the latest one, a message needs its peer) before the callback runs.
void NetworkProvider::Dispatch(std::vector<Event>& events) {
	core::Core* core = AttachedCore();
	if (core == nullptr) {
		events.clear();
		return;
	}
	for (auto& event : events) {
		core::OwnerUse use = core->Owners().AcquirePublished(event.owner.context);
		if (!use || use.Snapshot().key.generation != event.owner.generation) {
			continue;
		}
		Lock lock(mutex_);
		const auto it = channels_.find(event.channel);
		if (it == channels_.end()) {
			continue;
		}
		Channel& channel = it->second;
		if (!(channel.owner == event.owner) || channel.stage != Stage::Active || event.session != session_.sessionId) {
			continue;
		}
		bool valid = false;
		switch (event.kind) {
		case EventKind::Connection:
			valid = channel.serial == event.serial && channel.connection == event.state && channel.reason == event.reason &&
			        channel.connectionState != nullptr;
			break;
		case EventKind::HostMessage: {
			const Peer* peer = FindPeer(event.peer);
			valid            = channel.hostMessage != nullptr &&
			        ((peer != nullptr && peer->channel == channel.handle) ||
			         (event.peer == channel.localPeer && channel.connection == ConnectionState::Connected));
			break;
		}
		case EventKind::ClientMessage:
			valid = channel.clientMessage != nullptr && channel.connection == ConnectionState::Connected;
			break;
		}
		if (!valid) {
			continue;
		}
		const auto hostMessage     = channel.hostMessage;
		const auto clientMessage   = channel.clientMessage;
		const auto connectionState = channel.connectionState;
		void*      userData        = channel.userData;
		++channel.inFlight;
		lock.unlock();

		const D2RL::PluginContext* context = event.owner.context;
		const void*                data    = event.data.empty() ? nullptr : event.data.data();
		const auto                 size    = static_cast<uint32_t>(event.data.size());
		bool                       ok      = true;
		api::FaultCapture          fault;
		{
			DepthScope depth;
			switch (event.kind) {
			case EventKind::HostMessage:
				ok = GuardedHost(hostMessage, context, event.channel, event.peer, event.messageId, data, size, userData, &fault);
				break;
			case EventKind::ClientMessage:
				ok = GuardedClient(clientMessage, context, event.channel, event.messageId, data, size, userData, &fault);
				break;
			case EventKind::Connection: {
				const D2RL::Network::ConnectionEvent connection {
					D2RL::Network::ConnectionEventSize, 0, event.channel, event.peer, event.state, event.reason};
				ok = GuardedConnection(connectionState, context, &connection, userData, &fault);
				break;
			}
			}
		}

		lock.lock();
		const auto after = channels_.find(event.channel);
		if (after != channels_.end() && after->second.inFlight != 0) {
			--after->second.inFlight;
		}
		lock.unlock();
		idle_.notify_all();

		if (!ok) {
			std::string line = "Plugin '";
			line += context->pluginId != nullptr ? context->pluginId : "";
			line += "' network callback raised a structured exception.";
			Log(core::LogLevel::Error, line);
			use.Release();
			// ReportPluginRuntimeFault(context, "Plugin callback failed",
			// "A network callback raised a structured exception.")
			core->HandleRuntimeFault(context, "A network callback raised a structured exception.", &fault);
		}
	}
	events.clear();
}

// ---------------------------------------------------------------------------
// Owner lifecycle

bool NetworkProvider::PublishOwner(const core::OwnerKey& owner) noexcept {
	Lock lock(mutex_);
	for (auto& [handle, channel] : channels_) {
		if (channel.owner == owner && channel.stage == Stage::Staged) {
			channel.stage = Stage::Active;
		}
	}
	return true;
}

// Quiesce closes the owner's channels but keeps their records in
// the Closing stage, so getChannelInfo and unregisterChannel still find them;
// finalize erases them.
void NetworkProvider::DropOwnerChannels(const core::OwnerKey& owner, bool notify) {
	std::vector<Outgoing> outgoing;
	{
		Lock                  lock(mutex_);
		std::vector<uint64_t> handles;
		for (auto& [handle, channel] : channels_) {
			if (channel.owner == owner) {
				handles.push_back(handle);
				if (channel.stage != Stage::Closing) {
					RemoveChannelLocked(channel, outgoing);
				}
			}
		}
		for (const uint64_t handle : handles) {
			WaitIdle(lock, handle);
			if (!notify) {
				channels_.erase(handle);
			}
		}
	}
	if (notify) {
		Send(outgoing);
	}
}

void NetworkProvider::QuiesceOwner(const core::OwnerKey& owner) noexcept {
	try {
		DropOwnerChannels(owner, true);
	} catch (...) {
	}
}

void NetworkProvider::FinalizeOwner(const core::OwnerKey& owner) noexcept {
	try {
		DropOwnerChannels(owner, false);
	} catch (...) {
	}
}

// ---------------------------------------------------------------------------
// Service entry points

Result NetworkProvider::RegisterChannel(const D2RL::PluginContext* context, const D2RL::Network::ChannelRegistration* registration,
                                        ChannelHandle* handle) noexcept {
	try {
		if (context == nullptr || registration == nullptr || handle == nullptr) {
			return Result::InvalidArgument;
		}
		*handle = D2RL::Network::InvalidChannelHandle;
		if (registration->structSize < D2RL::Network::ChannelRegistrationRequiredSize || registration->flags != 0 ||
		    registration->reserved != 0 || registration->reserved2 != 0 || registration->localChannelId == 0 ||
		    (registration->hostMessage == nullptr && registration->clientMessage == nullptr)) {
			return Result::InvalidArgument;
		}
		const core::OwnerUse use = AcquireOwner(context, core::AcquirePolicy::Active);
		if (!use) {
			return Result::OwnerInactive;
		}
		if (use.Snapshot().state != core::OwnerState::Loading) {
			return Result::Busy;
		}
		const size_t idLength = context->pluginId != nullptr ? strnlen(context->pluginId, 0x40) : 0;
		if (idLength == 0 || idLength >= 0x40) {
			return Result::InvalidArgument;
		}
		const auto scope = static_cast<uint32_t>(context->loadScope);
		if (scope != static_cast<uint32_t>(D2RL::LoadScope::Mod) && scope != static_cast<uint32_t>(D2RL::LoadScope::Global)) {
			return Result::InvalidArgument;
		}
		const std::string_view id(context->pluginId, idLength);

		Lock lock(mutex_);
		for (const auto& [existing, channel] : channels_) {
			if (channel.pluginId == id && channel.scope == scope && channel.localId == registration->localChannelId) {
				return Result::Conflict;
			}
		}
		Channel channel;
		channel.owner           = use.Snapshot().key;
		channel.handle          = channelHandles_.Next();
		channel.scope           = scope;
		channel.pluginId        = std::string(id);
		channel.localId         = registration->localChannelId;
		channel.token           = registration->compatibilityToken;
		channel.hostMessage     = registration->hostMessage;
		channel.clientMessage   = registration->clientMessage;
		channel.connectionState = registration->connectionState;
		channel.userData        = registration->userData;
		channel.stage           = Stage::Staged;
		const uint64_t value    = channel.handle;
		channels_.emplace(value, std::move(channel));
		*handle = value;
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

Result NetworkProvider::UnregisterChannel(const D2RL::PluginContext* context, ChannelHandle handle) noexcept {
	try {
		if (context == nullptr || handle == D2RL::Network::InvalidChannelHandle) {
			return Result::InvalidArgument;
		}
		const core::OwnerUse use = AcquireOwner(context, core::AcquirePolicy::IncludeTeardown);
		if (!use) {
			return Result::OwnerInactive;
		}
		std::vector<Outgoing> outgoing;
		{
			Lock       lock(mutex_);
			const auto it = channels_.find(handle);
			if (it == channels_.end()) {
				return Result::NotFound;
			}
			if (!(it->second.owner == use.Snapshot().key)) {
				return Result::OwnerMismatch;
			}
			// A channel quiesce already closed has sent its closes.
			if (it->second.stage != Stage::Closing) {
				RemoveChannelLocked(it->second, outgoing);
			}
			WaitIdle(lock, handle);
			channels_.erase(handle);
		}
		Send(outgoing);
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

Result NetworkProvider::GetChannelInfo(const D2RL::PluginContext* context, ChannelHandle handle, D2RL::Network::ChannelInfo* info) noexcept {
	try {
		if (context == nullptr || handle == D2RL::Network::InvalidChannelHandle || info == nullptr) {
			return Result::InvalidArgument;
		}
		const uint32_t capacity = info->structSize;
		if (capacity < D2RL::Network::ChannelInfoRequiredSize) {
			return Result::InvalidArgument;
		}
		const core::OwnerUse use = AcquireOwner(context, core::AcquirePolicy::IncludeTeardown);
		if (!use) {
			return Result::OwnerInactive;
		}
		std::vector<Event>    events;
		std::vector<Outgoing> outgoing;
		Result                result = Result::Success;
		{
			Lock lock(mutex_);
			PumpLocked(events);
			const auto it = channels_.find(handle);
			if (it == channels_.end()) {
				result = Result::NotFound;
			} else if (!(it->second.owner == use.Snapshot().key)) {
				result = Result::OwnerMismatch;
			} else {
				const Channel&             channel = it->second;
				D2RL::Network::ChannelInfo out {};
				out.structSize         = D2RL::Network::ChannelInfoSize;
				out.flags              = 0;
				out.handle             = channel.handle;
				out.ownerGeneration    = channel.owner.generation;
				out.compatibilityToken = channel.token;
				out.localChannelId     = channel.localId;
				out.reserved           = 0;
				const auto stage       = static_cast<uint8_t>(channel.stage);
				out.state              = stage <= 2 ? static_cast<D2RL::Network::ChannelState>(stage + 1) : D2RL::Network::ChannelState::Unknown;
				out.connectionState    = channel.connection;
				out.rejectionReason    = channel.reason;
				out.reserved2          = 0;
				std::memcpy(info, &out, std::min<uint32_t>(capacity, D2RL::Network::ChannelInfoSize));
			}
		}
		Flush(events, outgoing);
		return result;
	} catch (...) {
		return Result::Unavailable;
	}
}

Result NetworkProvider::ConnectToHost(const D2RL::PluginContext* context, ChannelHandle handle) noexcept {
	try {
		if (context == nullptr || handle == D2RL::Network::InvalidChannelHandle) {
			return Result::InvalidArgument;
		}
		const core::OwnerUse use = AcquireOwner(context, core::AcquirePolicy::Active);
		if (!use) {
			return Result::OwnerInactive;
		}
		std::vector<Event>    events;
		std::vector<Outgoing> outgoing;
		const Result          result = [&] {
            Lock lock(mutex_);
            PumpLocked(events);
            if (Unavailable()) {
                return Result::Unavailable;
            }
            const auto it = channels_.find(handle);
            if (it == channels_.end()) {
                return Result::NotFound;
            }
            Channel& channel = it->second;
            if (!(channel.owner == use.Snapshot().key)) {
                return Result::OwnerMismatch;
            }
            if (channel.stage != Stage::Active) {
                return Result::Busy;
            }
            if (channel.connection == ConnectionState::Connected) {
                return Result::Success;
            }
            const uint64_t now = game_.NowNs();
            if (session_.role != NetworkRole::Client) {
                // Host or local: the channel connects to itself.
                channel.remoteId  = channel.localId;
                channel.attempt   = 0;
                ResetTraffic(channel);
                channel.session   = session_.sessionId;
                channel.localPeer = nextPeer_;
                nextPeer_         = nextPeer_ + 1 == 0 ? 1 : nextPeer_ + 1;
                SetConnection(channel, ConnectionState::Connected, RejectionReason::None, channel.localPeer, events);
                return Result::Success;
            }
            if (channel.connection == ConnectionState::Connecting) {
                if (now < channel.nextRetry) {
                    return Result::Busy;
                }
                // A retry resends the current attempt; id and deadline stay.
            } else {
                channel.attempt  = nextAttempt_;
                nextAttempt_     = nextAttempt_ + 1 == 0 ? 1 : nextAttempt_ + 1;
                channel.deadline = now + ConnectTimeout;
                channel.session  = session_.sessionId;
                ResetTraffic(channel);
                SetConnection(channel, ConnectionState::Connecting, RejectionReason::None, 0, events);
            }
            channel.nextRetry = now + ConnectRetry;

            // Id length, scope, local channel id, token, attempt, id.
            std::vector<uint8_t> payload;
            payload.push_back(static_cast<uint8_t>(channel.pluginId.size()));
            payload.push_back(static_cast<uint8_t>(channel.scope));
            Put16(payload, channel.localId);
            Put32(payload, static_cast<uint32_t>(channel.token));
            Put32(payload, static_cast<uint32_t>(channel.token >> 32));
            Put32(payload, channel.attempt);
            payload.insert(payload.end(), channel.pluginId.begin(), channel.pluginId.end());
            const auto packet = BuildPacket(KindConnect, 0, 0, 0, payload.data(), payload.size());
            if (!game_.SendToHost(packet.data(), packet.size())) {
                channel.attempt = 0;
                SetConnection(channel, ConnectionState::Rejected, RejectionReason::HostUnavailable, 0, events);
                return Result::Unavailable;
            }
            return Result::Success;
		}();
		Flush(events, outgoing);
		return result;
	} catch (...) {
		return Result::Unavailable;
	}
}

Result NetworkProvider::SendToHost(const D2RL::PluginContext* context, ChannelHandle handle, uint16_t messageId, const void* data,
                                   uint32_t size) noexcept {
	try {
		if (context == nullptr || handle == D2RL::Network::InvalidChannelHandle) {
			return Result::InvalidArgument;
		}
		if (size > D2RL::Network::MaxPayloadSize) {
			return Result::PayloadTooLarge;
		}
		if (data == nullptr && size != 0) {
			return Result::InvalidArgument;
		}
		uint8_t payload[D2RL::Network::MaxPayloadSize];
		if (size != 0 && !GuardedCopy(payload, data, size)) {
			return Result::CallbackFault;
		}
		const core::OwnerUse use = AcquireOwner(context, core::AcquirePolicy::Active);
		if (!use) {
			return Result::OwnerInactive;
		}
		std::vector<Event>    events;
		std::vector<Outgoing> outgoing;
		const Result          result = [&] {
            Lock lock(mutex_);
            PumpLocked(events);
            if (Unavailable()) {
                return Result::Unavailable;
            }
            const auto it = channels_.find(handle);
            if (it == channels_.end()) {
                return Result::NotFound;
            }
            Channel& channel = it->second;
            if (!(channel.owner == use.Snapshot().key)) {
                return Result::OwnerMismatch;
            }
            if (channel.stage != Stage::Active) {
                return Result::OwnerInactive;
            }
            if (channel.connection != ConnectionState::Connected || !SessionCurrent(channel)) {
                return Result::NotConnected;
            }
            if (!Take(channel.hostBucket, game_.NowNs(), size + PacketOverhead, TrafficRates)) {
                return Result::RateLimited;
            }
            if (session_.role != NetworkRole::Client) {
                if (t_callbackDepth >= 2) {
                    return Result::Busy;
                }
                QueueMessage(channel, EventKind::HostMessage, channel.localPeer, messageId, payload, size, events);
                return Result::Success;
            }
            const auto packet = BuildPacket(KindData, channel.remoteId, messageId, channel.sequence, payload, size);
            channel.sequence  = channel.sequence + 1 == 0 ? 1 : channel.sequence + 1;
            if (!game_.SendToHost(packet.data(), packet.size())) {
                channel.remoteId = 0;
                SetConnection(channel, ConnectionState::Disconnected, RejectionReason::HostUnavailable, 0, events);
                return Result::Unavailable;
            }
            return Result::Success;
		}();
		Flush(events, outgoing);
		return result;
	} catch (...) {
		return Result::Unavailable;
	}
}

Result NetworkProvider::SendToClient(const D2RL::PluginContext* context, ChannelHandle handle, PeerHandle peer, uint16_t messageId,
                                     const void* data, uint32_t size) noexcept {
	try {
		if (context == nullptr || handle == D2RL::Network::InvalidChannelHandle || peer == D2RL::Network::InvalidPeerHandle) {
			return Result::InvalidArgument;
		}
		if (size > D2RL::Network::MaxPayloadSize) {
			return Result::PayloadTooLarge;
		}
		if (data == nullptr && size != 0) {
			return Result::InvalidArgument;
		}
		uint8_t payload[D2RL::Network::MaxPayloadSize];
		if (size != 0 && !GuardedCopy(payload, data, size)) {
			return Result::CallbackFault;
		}
		const core::OwnerUse use = AcquireOwner(context, core::AcquirePolicy::Active);
		if (!use) {
			return Result::OwnerInactive;
		}
		std::vector<Event>    events;
		std::vector<Outgoing> outgoing;
		const Result          result = [&] {
            Lock lock(mutex_);
            PumpLocked(events);
            if (Unavailable()) {
                return Result::Unavailable;
            }
            const auto it = channels_.find(handle);
            if (it == channels_.end()) {
                return Result::NotFound;
            }
            Channel& channel = it->second;
            if (!(channel.owner == use.Snapshot().key)) {
                return Result::OwnerMismatch;
            }
            if (channel.stage != Stage::Active) {
                return Result::OwnerInactive;
            }
            if (session_.role == NetworkRole::Client) {
                return Result::WrongRole;
            }
            const uint64_t now = game_.NowNs();
            if (peer == channel.localPeer && channel.connection == ConnectionState::Connected && SessionCurrent(channel)) {
                if (t_callbackDepth >= 3) {
                    return Result::Busy;
                }
                if (!Take(channel.localBucket, now, size + PacketOverhead, TrafficRates)) {
                    return Result::RateLimited;
                }
                QueueMessage(channel, EventKind::ClientMessage, 0, messageId, payload, size, events);
                return Result::Success;
            }
            Peer* target = FindPeer(peer);
            if (target == nullptr) {
                return Result::StaleHandle;
            }
            if (target->channel != handle) {
                return Result::OwnerMismatch;
            }
            if (target->session != session_.sessionId) {
                return Result::StaleHandle;
            }
            if (!Take(target->bucket, now, size + PacketOverhead, TrafficRates)) {
                return Result::RateLimited;
            }
            const auto packet = BuildPacket(KindData, target->hostId, messageId, target->sequence, payload, size);
            target->sequence  = target->sequence + 1 == 0 ? 1 : target->sequence + 1;
            if (!game_.SendToClient(target->clientId, packet.data(), packet.size())) {
                peers_.erase(peer);
                return Result::Unavailable;
            }
            return Result::Success;
		}();
		Flush(events, outgoing);
		return result;
	} catch (...) {
		return Result::Unavailable;
	}
}

Result NetworkProvider::GetPeerPlayer(const D2RL::PluginContext* context, ChannelHandle handle, PeerHandle peer,
                                      D2RL::PlayerHandle* player) noexcept {
	try {
		if (player == nullptr) {
			return Result::InvalidArgument;
		}
		*player = D2RL::InvalidPlayerHandle;
		if (context == nullptr || handle == D2RL::Network::InvalidChannelHandle || peer == D2RL::Network::InvalidPeerHandle) {
			return Result::InvalidArgument;
		}
		if (!game_.OnGameThreadWithGame()) {
			return Result::Busy;
		}
		const NetworkRole role = game_.Session().role;
		if (role != NetworkRole::Host && role != NetworkRole::Local) {
			return Result::WrongRole;
		}
		const core::OwnerUse use = AcquireOwner(context, core::AcquirePolicy::Active);
		if (!use || use.Snapshot().state != core::OwnerState::Published) {
			return Result::OwnerInactive;
		}
		uint32_t clientId = 0;
		{
			Lock       lock(mutex_);
			const auto it = channels_.find(handle);
			if (it == channels_.end()) {
				return Result::NotFound;
			}
			const Channel& channel = it->second;
			if (!(channel.owner == use.Snapshot().key)) {
				return Result::OwnerMismatch;
			}
			if (channel.stage != Stage::Active) {
				return Result::Busy;
			}
			if (peer == channel.localPeer && channel.connection == ConnectionState::Connected && SessionCurrent(channel)) {
				clientId = 0;
			} else {
				const Peer* remote = FindPeer(peer);
				if (remote == nullptr || remote->channel != handle) {
					return Result::NotConnected;
				}
				clientId = remote->clientId;
			}
		}
		return game_.ResolvePeerPlayer(use.Snapshot().key, clientId, player);
	} catch (...) {
		return Result::Unavailable;
	}
}

// ---------------------------------------------------------------------------
// Receive side

void NetworkProvider::Pump() noexcept {
	try {
		std::vector<Event>    events;
		std::vector<Outgoing> outgoing;
		{
			Lock lock(mutex_);
			PumpLocked(events);
		}
		Flush(events, outgoing);
	} catch (...) {
	}
}

// Host packets at a client. Only while the role is Client and a
// transport exists.
void NetworkProvider::ReceiveFromHost(const uint8_t* data, size_t size) noexcept {
	try {
		std::vector<Event>    events;
		std::vector<Outgoing> outgoing;
		{
			Lock lock(mutex_);
			// drops a malformed header before it pumps the session.
			Packet packet;
			const bool parsed = ParsePacket(data, size, packet);
			if (!parsed) {
				Malformed();
			} else {
				PumpLocked(events);
			}
			if (parsed && session_.role == NetworkRole::Client && !Unavailable()) {
				{
					switch (packet.kind) {
					case KindAccept: {
						// Channel, message id and sequence must be zero.
						if (packet.channel != 0 || packet.messageId != 0 || packet.sequence != 0 || packet.size != 8 ||
						    Get16(packet.payload + 2) == 0) {
							Malformed();
							break;
						}
						const uint16_t localId = Get16(packet.payload);
						const uint16_t hostId  = Get16(packet.payload + 2);
						const uint32_t attempt = Get32(packet.payload + 4);
						for (auto& [handle, channel] : channels_) {
							if (channel.localId == localId && channel.attempt == attempt && attempt != 0 &&
							    channel.connection == ConnectionState::Connecting && channel.stage == Stage::Active) {
								channel.remoteId  = hostId;
								channel.sequence  = 1;
								channel.localPeer = nextPeer_;
								nextPeer_         = nextPeer_ + 1 == 0 ? 1 : nextPeer_ + 1;
								SetConnection(channel, ConnectionState::Connected, RejectionReason::None, channel.localPeer, events);
								break;
							}
						}
						break;
					}
					case KindReject: {
						const uint8_t reason = packet.size == 8 ? packet.payload[2] : 0;
						// Same header rule as an accept.
						if (packet.channel != 0 || packet.messageId != 0 || packet.sequence != 0 || packet.size != 8 || reason < 1 ||
						    reason > 7 || packet.payload[3] != 0) {
							Malformed();
							break;
						}
						const uint16_t localId = Get16(packet.payload);
						const uint32_t attempt = Get32(packet.payload + 4);
						for (auto& [handle, channel] : channels_) {
							if (channel.localId == localId && channel.attempt == attempt && attempt != 0 &&
							    channel.connection == ConnectionState::Connecting && channel.stage == Stage::Active) {
								channel.attempt = 0;
								SetConnection(channel, ConnectionState::Rejected, static_cast<RejectionReason>(reason), 0, events);
								break;
							}
						}
						break;
					}
					case KindData:
						for (auto& [handle, channel] : channels_) {
							if (channel.remoteId == packet.channel && channel.connection == ConnectionState::Connected &&
							    SessionCurrent(channel) && channel.stage == Stage::Active) {
								// The sequence must be the next one expected; it
								// advances before the receive limiter, which drops silently.
								if (packet.sequence != channel.receiveSequence) {
									break;
								}
								channel.receiveSequence = packet.sequence + 1 == 0 ? 1 : packet.sequence + 1;
								if (Take(channel.receiveBucket, game_.NowNs(), packet.size + PacketOverhead, TrafficRates)) {
									QueueMessage(channel, EventKind::ClientMessage, 0, packet.messageId, packet.payload, packet.size, events);
								}
								break;
							}
						}
						break;
					case KindClose:
						// case 5: a close names a channel and carries nothing
						// else. The client does not answer it.
						if (packet.channel == 0 || packet.messageId != 0 || packet.sequence != 0 || packet.size != 0) {
							Malformed();
							break;
						}
						for (auto& [handle, channel] : channels_) {
							if (channel.remoteId == packet.channel && channel.connection == ConnectionState::Connected &&
							    SessionCurrent(channel)) {
								channel.remoteId  = 0;
								channel.attempt   = 0;
								channel.localPeer = 0;
								SetConnection(channel, ConnectionState::Disconnected, RejectionReason::RegistrationClosed, 0, events);
								break;
							}
						}
						break;
					default: break;
					}
				}
			}
		}
		Flush(events, outgoing);
	} catch (...) {
	}
}

void NetworkProvider::HandleConnectRequest(uint32_t clientId, const uint8_t* payload, size_t size, std::vector<Outgoing>& outgoing) {
	if (size < 1) {
		Malformed();
		return;
	}
	const size_t idLength = payload[0];
	if (idLength == 0 || idLength >= 0x40 || size != 1 + idLength + 1 + 2 + 4 + 4 + 4) {
		Malformed();
		return;
	}
	const uint8_t*         rest    = payload + 1;
	const std::string_view id(reinterpret_cast<const char*>(rest + 15), idLength);
	const uint32_t         scope   = rest[0];
	const uint16_t         localId = Get16(rest + 1);
	const uint64_t         token   = Get32(rest + 3) | (static_cast<uint64_t>(Get32(rest + 7)) << 32);
	const uint32_t         attempt = Get32(rest + 11);

	if (!Take(connectBuckets_[clientId], game_.NowNs(), static_cast<uint32_t>(size) + PacketOverhead, ConnectRates)) {
		return;
	}

	auto reject = [&](RejectionReason reason) {
		std::vector<uint8_t> body;
		Put16(body, localId);
		body.push_back(static_cast<uint8_t>(reason));
		body.push_back(0);
		Put32(body, attempt);
		outgoing.push_back({false, clientId, BuildPacket(KindReject, 0, 0, 0, body.data(), body.size())});
	};

	// The reference handler matches (id, scope, local channel id), then requires
	// an active channel with the same token. The rejection reason per case is
	// UNCONFIRMED (the reason argument of the reject builder is not known); the mapping follows the RejectionReason names.
	Channel* match      = nullptr;
	bool     knownId    = false;
	bool     knownScope = false;
	for (auto& [handle, channel] : channels_) {
		if (channel.pluginId != id) {
			continue;
		}
		knownId = true;
		if (channel.scope != scope) {
			continue;
		}
		knownScope = true;
		if (channel.localId == localId) {
			match = &channel;
			break;
		}
	}
	if (match == nullptr) {
		reject(!knownId ? RejectionReason::UnknownPlugin : !knownScope ? RejectionReason::ScopeMismatch : RejectionReason::UnknownChannel);
		return;
	}
	if (match->stage != Stage::Active) {
		reject(RejectionReason::RegistrationClosed);
		return;
	}
	if (match->token != token) {
		reject(RejectionReason::Incompatible);
		return;
	}

	auto accept = [&](uint16_t hostId) {
		std::vector<uint8_t> body;
		Put16(body, localId);
		Put16(body, hostId);
		Put32(body, attempt);
		outgoing.push_back({false, clientId, BuildPacket(KindAccept, 0, 0, 0, body.data(), body.size())});
	};

	for (auto it = peers_.begin(); it != peers_.end(); ++it) {
		Peer& peer = it->second;
		if (peer.clientId == clientId && peer.channel == match->handle && peer.session == session_.sessionId) {
			if (peer.attempt == attempt) {
				accept(peer.hostId);
				return;
			}
			peers_.erase(it);
			break;
		}
	}

	// Host channel ids are unique per client (counter, never 0).
	uint16_t hostId = 0;
	for (int tries = 0; tries < 0xffff; ++tries) {
		const uint16_t candidate = nextHostId_;
		nextHostId_              = nextHostId_ + 1 == 0 ? 1 : static_cast<uint16_t>(nextHostId_ + 1);
		bool used                = false;
		for (const auto& [handle, peer] : peers_) {
			if (peer.clientId == clientId && peer.hostId == candidate) {
				used = true;
				break;
			}
		}
		if (!used) {
			hostId = candidate;
			break;
		}
	}
	if (hostId == 0) {
		reject(RejectionReason::HostUnavailable);
		return;
	}
	Peer peer;
	peer.channel  = match->handle;
	peer.clientId = clientId;
	peer.hostId   = hostId;
	peer.attempt  = attempt;
	peer.handle   = nextPeer_;
	peer.session  = session_.sessionId;
	nextPeer_     = nextPeer_ + 1 == 0 ? 1 : nextPeer_ + 1;
	peers_.emplace(peer.handle, peer);
	accept(hostId);
}

void NetworkProvider::ReceiveFromClient(uint32_t clientId, const uint8_t* data, size_t size) noexcept {
	try {
		std::vector<Event>    events;
		std::vector<Outgoing> outgoing;
		{
			Lock lock(mutex_);
			PumpLocked(events);
			if (session_.role == NetworkRole::Host || session_.role == NetworkRole::Local) {
				Packet packet;
				if (!ParsePacket(data, size, packet)) {
					Malformed();
				} else {
					switch (packet.kind) {
					case KindConnect: HandleConnectRequest(clientId, packet.payload, packet.size, outgoing); break;
					case KindData: {
						Peer* peer = FindPeer(clientId, packet.channel);
						if (peer == nullptr) {
							break;
						}
						const auto it = channels_.find(peer->channel);
						if (it != channels_.end() && it->second.stage == Stage::Active) {
							QueueMessage(it->second, EventKind::HostMessage, peer->handle, packet.messageId, packet.payload, packet.size,
							             events);
						}
						break;
					}
					case KindClose: {
						Peer* peer = FindPeer(clientId, packet.channel);
						if (peer != nullptr) {
							peers_.erase(peer->handle);
						}
						break;
					}
					default: break;
					}
				}
			}
		}
		Flush(events, outgoing);
	} catch (...) {
	}
}

void NetworkProvider::ForgetClient(uint32_t clientId) noexcept {
	Lock lock(mutex_);
	std::erase_if(peers_, [clientId](const auto& entry) { return entry.second.clientId == clientId; });
	connectBuckets_.erase(clientId);
}

}
