#include <openloader/core/service_family.h>

#include "network_game.h"

#include <openloader/core/core_event_hub.h>
#include <openloader/core/game_symbols.h>
#include <openloader/core/host_session.h>
#include <openloader/core/log.h>

#include <openloader_internal/plugin_host.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>

namespace openloader::core {

namespace {

class NetworkFamily final : public ServiceFamily, public internal::GameEventSink, public internal::LifecycleSink {
public:
	NetworkFamily(ServiceTables& tables, CoreEventHub& events, internal::LifecycleHub& lifecycleHub,
	              std::unique_ptr<frontend::NetworkGame> game, uint8_t packetId)
		: tables_(tables), events_(events), lifecycleHub_(lifecycleHub), game_(std::move(game)), provider_(*game_),
		  packetId_(packetId) {}

	~NetworkFamily() override {
		if (lifecycleSubscribed_) {
			lifecycleHub_.removeSink(*this);
		}
		if (eventsSubscribed_) {
			events_.Unsubscribe(*this);
		}
		tables_.Disable(D2RL::ServiceId::Network);
	}

	bool Start(Core& core) {
		if (!provider_.AttachTo(core)) {
			return false;
		}
		if (!events_.Subscribe(*this)) {
			provider_.Detach();
			return false;
		}
		eventsSubscribed_ = true;
		if (!lifecycleHub_.addSink(*this)) {
			events_.Unsubscribe(*this);
			eventsSubscribed_ = false;
			provider_.Detach();
			return false;
		}
		lifecycleSubscribed_ = true;
		if (!tables_.Enable(provider_)) {
			lifecycleHub_.removeSink(*this);
			lifecycleSubscribed_ = false;
			events_.Unsubscribe(*this);
			eventsSubscribed_ = false;
			provider_.Detach();
			return false;
		}
		return true;
	}

	void onPluginPacket(uint32_t clientId, const uint8_t* packet, size_t size) noexcept override {
		if (packet == nullptr || size < 3 || packet[0] != packetId_) {
			return;
		}
		const uint16_t innerLen = static_cast<uint16_t>(static_cast<uint16_t>(packet[1]) | (static_cast<uint16_t>(packet[2]) << 8));
		if (3u + static_cast<size_t>(innerLen) > size) {
			return;
		}
		if (clientId == OL_PLUGIN_PACKET_FROM_HOST) {
			provider_.ReceiveFromHost(packet + 3, innerLen);
		} else {
			provider_.ReceiveFromClient(clientId, packet + 3, innerLen);
		}
	}

	void onFrame(uint64_t) noexcept override { provider_.Pump(); }
	void onUiFrame(uint64_t) noexcept override { provider_.Pump(); }

private:
	ServiceTables&                         tables_;
	CoreEventHub&                          events_;
	internal::LifecycleHub&                lifecycleHub_;
	std::unique_ptr<frontend::NetworkGame> game_;
	frontend::NetworkProvider              provider_;
	uint8_t                                packetId_            = 0;
	bool                                   eventsSubscribed_    = false;
	bool                                   lifecycleSubscribed_ = false;
};

}

std::unique_ptr<ServiceFamily> CreateNetworkFamily(ServiceFamilyContext& context) {
	if (context.symbols == nullptr || context.events == nullptr) {
		return nullptr;
	}
	uint8_t     packetId = 0;
	const char* missing  = nullptr;
	auto        game     = CreateNetworkGame(context.core, context.threads, *context.symbols, packetId, missing);
	if (game == nullptr) {
		context.log.Write(LogLevel::Warn, std::string("Network service not enabled: game symbol ") + missing + " is not bound.");
		return nullptr;
	}
	auto family = std::make_unique<NetworkFamily>(context.tables, *context.events, context.lifecycleHub, std::move(game), packetId);
	if (!family->Start(context.core)) {
		context.log.Write(LogLevel::Error, "Network service could not be registered.");
		return nullptr;
	}
	return family;
}

}
