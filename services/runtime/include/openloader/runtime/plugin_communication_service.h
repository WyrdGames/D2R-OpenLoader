#pragma once

#include <openloader/core/core.h>
#include <openloader/core/services.h>

#include <D2RLPlugin/plugin_communication.h>

#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace openloader::runtime {

// PluginCommunicationService v1: named service tables
// published by one plugin and acquired by others, and plugin events.
// It is also the dependency source for unload ordering: each outstanding
// handle is a consumer -> provider edge.
class PluginCommunicationServiceProvider final : public core::ServiceProvider, public core::DependencySource {
public:
	static constexpr uint32_t MaxEventNesting = 64; // per thread

	PluginCommunicationServiceProvider();
	~PluginCommunicationServiceProvider() override;

	[[nodiscard]] D2RL::ServiceId Id() const noexcept override { return D2RL::ServiceId::PluginCommunication; }
	[[nodiscard]] uint32_t Version() const noexcept override { return D2RL::PluginCommunicationService::AbiVersion; }
	[[nodiscard]] const void* Table() const noexcept override;

	// PublishOwnerPluginCommunicationRecords,
	// QuiesceOwnerPluginCommunication,
	// EraseOwnerPluginCommunicationRecords.
	bool PublishOwner(const core::OwnerKey& owner) noexcept override;
	void QuiesceOwner(const core::OwnerKey& owner) noexcept override;
	void FinalizeOwner(const core::OwnerKey& owner) noexcept override;

	// Edges for BuildPluginServiceDependencyUnloadOrder.
	[[nodiscard]] std::vector<std::pair<core::OwnerKey, core::OwnerKey>> ServiceHandleEdges() override;

	using Result = D2RL::PluginCommunication::Result;
	Result PublishService(const D2RL::PluginContext* context, const D2RL::PluginCommunication::PublishServiceRequest* request) noexcept;
	Result AcquireService(const D2RL::PluginContext* context, const D2RL::PluginCommunication::AcquireServiceRequest* request,
	                      D2RL::PluginCommunication::AcquiredService* acquired) noexcept;
	Result ReleaseService(const D2RL::PluginContext* context, D2RL::PluginCommunication::ServiceHandle handle) noexcept;
	Result SubscribeEvent(const D2RL::PluginContext* context, const D2RL::PluginCommunication::EventSubscription* subscription,
	                      D2RL::PluginCommunication::SubscriptionHandle* handle) noexcept;
	Result UnsubscribeEvent(const D2RL::PluginContext* context, D2RL::PluginCommunication::SubscriptionHandle handle) noexcept;
	Result PublishEvent(const D2RL::PluginContext* context, const D2RL::PluginCommunication::PublishEventRequest* request) noexcept;

	[[nodiscard]] size_t PublicationCount() const;
	[[nodiscard]] size_t AcquisitionCount() const;
	[[nodiscard]] size_t SubscriptionCount() const;

	enum class RecordState : uint8_t { Staged = 0, Active = 1, Closed = 2 };
	struct Subscription;

private:
	struct Publication {
		core::OwnerKey owner;
		std::string    providerId;
		std::string    name;
		uint32_t       version   = 0;
		uint32_t       tableSize = 0;
		const void*    table     = nullptr;
		RecordState    state     = RecordState::Staged;
	};
	struct Acquisition {
		D2RL::PluginCommunication::ServiceHandle handle = 0;
		core::OwnerKey                           consumer;
		core::OwnerKey                           provider;
	};

	bool DependsOnLocked(const core::OwnerKey& from, const core::OwnerKey& to) const;
	void Stop(const std::shared_ptr<Subscription>& subscription, std::unique_lock<std::mutex>& lock) noexcept;

	mutable std::mutex                          mutex_;
	std::vector<Publication>                    publications_;
	std::vector<Acquisition>                    acquisitions_;
	std::vector<std::shared_ptr<Subscription>> subscriptions_;
	uint64_t                                    nextAcquisition_  = 1;
	uint64_t                                    nextSubscription_ = 1;
};

namespace communication {

// Service names and plugin ids: 1..127 bytes of a-z, 0-9, '-',
// '.', '_', with a null within 128 bytes and no leading, trailing or
// adjacent separators.
[[nodiscard]] bool IsValidName(const char* name) noexcept;

}

}
