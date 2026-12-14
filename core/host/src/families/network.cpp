#include <openloader/core/service_family.h>

#include "network_game.h"

#include <openloader/core/core_event_hub.h>
#include <openloader/core/file_hash.h>
#include <openloader/core/game_symbols.h>
#include <openloader/core/host_session.h>
#include <openloader/core/log.h>
#include <openloader/core/mod_info.h>
#include <openloader/core/startup_settings.h>
#include <openloader/net.h>

#include <openloader_internal/plugin_host.h>
#include <openloader_internal/registry.h>

#include "olw_tcpenv.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace openloader::core {

namespace {

using olnet::TcpEnvClientManifest;
using olnet::TcpEnvClientReply;
using olnet::TcpEnvHostVerifier;
using olnet::TcpEnvIdentity;

// Vanilla (no active mod) leaves every mod field empty.
TcpEnvIdentity LocalTcpEnvIdentity(const internal::AttachSnapshot& attach) {
	TcpEnvIdentity    identity;
	const LaunchScope launch = ResolveLaunchScope(ProcessEnvironment());
	identity.gameBuild       = std::string(attach.imageKey);
	if (launch.activeMod.empty()) {
		return identity;
	}
	identity.modName           = launch.activeMod;
	const std::wstring    mod  = Widen(launch.activeMod);
	const ModInfoMetadata info = LoadModInfo(launch.gameDirectory, mod);
	if (info.found) {
		identity.modSaveDir = info.savepath;
		const std::filesystem::path file =
			launch.gameDirectory / L"mods" / std::filesystem::path(mod) / (mod + L".mpq") / L"modinfo.json";
		identity.modInfoDigest = Sha256OfFile(file).value_or(std::string {});
	}
	return identity;
}

class NetworkFamily final : public ServiceFamily, public internal::GameEventSink, public internal::LifecycleSink {
public:
	NetworkFamily(ServiceTables& tables, CoreEventHub& events, internal::LifecycleHub& lifecycleHub, LogSink& log,
	              std::unique_ptr<frontend::NetworkGame> game, uint8_t packetId, TcpEnvIdentity identity)
		: tables_(tables), events_(events), lifecycleHub_(lifecycleHub), log_(log), game_(std::move(game)),
		  provider_(*game_), packetId_(packetId), identity_(std::move(identity)), verifier_(identity_) {}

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
		const uint8_t* inner = packet + 3;
		if (clientId == OL_PLUGIN_PACKET_FROM_HOST) {
			if (!ConsumeHostReply(inner, innerLen)) {
				provider_.ReceiveFromHost(inner, innerLen);
			}
		} else if (!ConsumeClientManifest(clientId, inner, innerLen)) {
			provider_.ReceiveFromClient(clientId, inner, innerLen);
		}
	}

	bool onTcpEnvDeliverClientManifest() noexcept override {
		try {
			const std::vector<std::vector<uint8_t>> fragments = TcpEnvClientManifest(identity_).fragments();
			for (const std::vector<uint8_t>& fragment : fragments) {
				if (!game_->SendToHost(fragment.data(), fragment.size())) {
					log_.Write(LogLevel::Warn, "TCP/IP environment: manifest fragment could not be sent to the host.");
					return false;
				}
			}
			log_.Write(LogLevel::Info, "TCP/IP environment: sent manifest mod=" + ModLabel() + " fragments=" +
			                               std::to_string(fragments.size()));
			return !fragments.empty();
		} catch (...) {
			return false;
		}
	}

	bool onTcpEnvClassifyOutgoing(const uint8_t*, uint32_t, int32_t* outVerdict) noexcept override {
		if (outVerdict == nullptr) {
			return false;
		}
		*outVerdict = OL_TCPENV_OUT_FORWARD;
		return true;
	}

	bool onTcpEnvAdmit(uint32_t clientId) noexcept override {
		try {
			// Client 0 is the hosting player and a local session has no remote peers; neither sends a manifest.
			if (clientId == 0 || game_->Session().role == frontend::NetworkRole::Local) {
				RecordAdmitted(clientId);
				return true;
			}
			const TcpEnvHostVerifier::Verdict verdict = verifier_.verdict(clientId);
			if (verdict == TcpEnvHostVerifier::Verdict::Match) {
				RecordAdmitted(clientId);
				log_.Write(LogLevel::Info, "TCP/IP environment: admitted cid=" + std::to_string(clientId));
				return true;
			}
			const char* reason = verdict == TcpEnvHostVerifier::Verdict::None ? "missing_manifest" : "refused";
			log_.Write(LogLevel::Warn, "TCP/IP environment: rejected cid=" + std::to_string(clientId) + " verdict=" + reason +
			                               " detail=" + verifier_.detail(clientId));
			return false;
		} catch (...) {
			return false;
		}
	}

	bool onTcpEnvIsAdmitted(uint32_t clientId) noexcept override {
		std::lock_guard lock(admittedMutex_);
		return admitted_.contains(clientId);
	}

	void onTcpEnvForgetClient(uint32_t clientId) noexcept override {
		{
			std::lock_guard lock(admittedMutex_);
			admitted_.erase(clientId);
		}
		verifier_.forgetClient(clientId);
		provider_.ForgetClient(clientId);
	}

	void onTcpEnvReset() noexcept override {
		{
			std::lock_guard lock(admittedMutex_);
			admitted_.clear();
		}
		verifier_.reset();
	}

	void onFrame(uint64_t) noexcept override { provider_.Pump(); }
	void onUiFrame(uint64_t) noexcept override { provider_.Pump(); }

private:
	// Host side: a type 7 fragment goes to the verifier, and a deciding fragment's reply goes back to the client.
	bool ConsumeClientManifest(uint32_t clientId, const uint8_t* inner, size_t size) noexcept {
		olnet::TcpEnvInner parsed;
		if (!olnet::parseTcpEnvInner(inner, size, &parsed) || parsed.type != OL_NET_TYPE_MANIFEST) {
			return false;
		}
		try {
			const TcpEnvHostVerifier::FragmentResult result = verifier_.onFragment(clientId, inner, size, game_->NowNs());
			if (result.replyPacket.empty()) {
				return true;
			}
			if (!game_->SendToClient(clientId, result.replyPacket.data(), result.replyPacket.size())) {
				log_.Write(LogLevel::Warn, "TCP/IP environment: reply could not be sent to cid=" + std::to_string(clientId));
			}
			if (result.verdict == TcpEnvHostVerifier::Verdict::Match) {
				log_.Write(LogLevel::Info, "TCP/IP environment: cid=" + std::to_string(clientId) + " " + result.detail);
			} else if (result.verdict == TcpEnvHostVerifier::Verdict::Refuse) {
				log_.Write(LogLevel::Warn, "TCP/IP environment: refused cid=" + std::to_string(clientId) + " " + result.detail);
			}
		} catch (...) {
		}
		return true;
	}

	// Client side: the host's type 8 Accept or type 9 Refuse.
	bool ConsumeHostReply(const uint8_t* inner, size_t size) noexcept {
		try {
			TcpEnvClientReply reply;
			if (!TcpEnvClientReply::parse(inner, size, &reply)) {
				return false;
			}
			log_.Write(reply.kind == TcpEnvClientReply::Kind::Accept ? LogLevel::Info : LogLevel::Warn,
			           "TCP/IP environment: host " + reply.logLine());
			return true;
		} catch (...) {
			return true;
		}
	}

	void RecordAdmitted(uint32_t clientId) {
		std::lock_guard lock(admittedMutex_);
		admitted_.insert(clientId);
	}

	[[nodiscard]] std::string ModLabel() const { return identity_.modName.empty() ? "<vanilla>" : identity_.modName; }

	ServiceTables&                         tables_;
	CoreEventHub&                          events_;
	internal::LifecycleHub&                lifecycleHub_;
	LogSink&                               log_;
	std::unique_ptr<frontend::NetworkGame> game_;
	frontend::NetworkProvider              provider_;
	uint8_t                                packetId_            = 0;
	bool                                   eventsSubscribed_    = false;
	bool                                   lifecycleSubscribed_ = false;
	const TcpEnvIdentity                   identity_;
	TcpEnvHostVerifier                     verifier_;
	mutable std::mutex                     admittedMutex_;
	std::unordered_set<uint32_t>           admitted_;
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
	auto family = std::make_unique<NetworkFamily>(context.tables, *context.events, context.lifecycleHub, context.log,
	                                              std::move(game), packetId, LocalTcpEnvIdentity(context.host.attach()));
	if (!family->Start(context.core)) {
		context.log.Write(LogLevel::Error, "Network service could not be registered.");
		return nullptr;
	}
	return family;
}

}
