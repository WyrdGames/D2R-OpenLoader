// SPDX-License-Identifier: MIT
#include "d2rgs_loopback_helper.h"

#include <openloader/net.h>
#include <openloader/server_ref/d2rgs.h>
#include "olw_net.h"

#include <cstdint>
#include <deque>
#include <memory>
#include <utility>

namespace openloader::test {

namespace d2rgs  = openloader::server_ref::d2rgs;
namespace crypto = openloader::server_ref::crypto;

struct D2rgsJoinLoopback::Impl {
	openloader::olnet::JoinSession*      client = nullptr;
	std::unique_ptr<d2rgs::ServerSession> server;
	std::deque<d2rgs::Bytes>             toServer;
	std::deque<d2rgs::Bytes>             toClient;

	static int32_t OL_CALL SetReceiver(ol_net_receive_fn, ol_net_state_fn, void*, void*) noexcept { return OL_OK; }
	static int32_t OL_CALL Connect(const char*, uint32_t, uint32_t, void*) noexcept { return OL_OK; }
	static int32_t OL_CALL Send(const void* data, uint32_t size, void* ud) noexcept {
		const auto* bytes = static_cast<const uint8_t*>(data);
		static_cast<Impl*>(ud)->toServer.emplace_back(bytes, bytes + size);
		return OL_OK;
	}
	static int32_t OL_CALL Close(void*) noexcept { return OL_OK; }

	static const ol_net_backend& Backend() noexcept {
		static const ol_net_backend backend = [] {
			ol_net_backend b {};
			b.structSize  = OL_NET_BACKEND_V1_SIZE;
			b.setReceiver = &Impl::SetReceiver;
			b.connect     = &Impl::Connect;
			b.send        = &Impl::Send;
			b.close       = &Impl::Close;
			return b;
		}();
		return backend;
	}

	void ResetServer(bool allowDevTools) {
		toServer.clear();
		toClient.clear();
		d2rgs::SessionConfig cfg {};
		cfg.expected[OL_NET_GROUP_CONTRACT] = {
		    "contract", d2rgs::contractDigest(static_cast<uint8_t>(OL_WIRE_PROFILE_VANILLA))};
		cfg.expected[OL_NET_GROUP_MOD] = {"mod", crypto::sha256("mod", 3)};
		d2rgs::PolicyConfig policy {};
		policy.wireProfile   = OL_WIRE_PROFILE_VANILLA;
		policy.allowDevTools = allowDevTools;
		cfg.policy           = policy;
		server               = std::make_unique<d2rgs::ServerSession>(
		    std::move(cfg), [this](const d2rgs::Bytes& frame) { toClient.push_back(frame); });
	}

	void Pump() {
		while (!toServer.empty() || !toClient.empty()) {
			while (!toServer.empty()) {
				auto frame = std::move(toServer.front());
				toServer.pop_front();
				server->onFrame(frame.data(), frame.size());
			}
			while (!toClient.empty()) {
				auto frame = std::move(toClient.front());
				toClient.pop_front();
				client->onEnvelope(frame.data(), static_cast<uint32_t>(frame.size()));
			}
		}
	}
};

D2rgsJoinLoopback::D2rgsJoinLoopback(openloader::olnet::JoinSession& client) : impl_(std::make_unique<Impl>()) {
	impl_->client = &client;
	client.setNetBackend(&Impl::Backend(), impl_.get());
	openloader::olnet::ManifestBuilder mb;
	mb.setVersion(1, 0, 0);
	mb.setMod("e2e_mod", 1);
	const auto contract = d2rgs::contractDigest(static_cast<uint8_t>(OL_WIRE_PROFILE_VANILLA));
	mb.setGroupDigest(OL_NET_GROUP_CONTRACT, "contract", contract.data());
	const auto modHash = crypto::sha256("mod", 3);
	mb.setGroupDigest(OL_NET_GROUP_MOD, "mod", modHash.data());
	uint8_t env[32] = {};
	mb.setEnvironmentHash(env);
	client.setManifest(mb.build());
}

D2rgsJoinLoopback::~D2rgsJoinLoopback() = default;

void D2rgsJoinLoopback::Join(bool allowDevTools) {
	impl_->ResetServer(allowDevTools);
	ol_direct_join_request req {};
	req.structSize  = sizeof(req);
	req.port        = 4000;
	req.host        = "127.0.0.1";
	req.wireProfile = OL_WIRE_PROFILE_VANILLA;
	impl_->client->requestJoin(&req);
	impl_->client->onHostState(OL_NET_STATE_CONNECTED, OL_OK);
	impl_->Pump();
}

bool D2rgsJoinLoopback::ServerIsJoined() const noexcept {
	return impl_->server && impl_->server->state() == d2rgs::SessionState::Joined;
}

} // namespace openloader::test
