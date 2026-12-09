#include <openloader/runtime/detail/common.h>

#include <algorithm>
#include <cstring>

namespace openloader::runtime {

using namespace detail;
namespace PC = D2RL::PluginCommunication;
using Result = PC::Result;
using Provider_t = PluginCommunicationServiceProvider;

struct PluginCommunicationServiceProvider::Subscription {
	OwnerKey           owner;
	PC::SubscriptionHandle handle = PC::InvalidSubscriptionHandle;
	std::string        publisherId;
	std::string        name;
	uint32_t           minimumVersion  = 0;
	uint32_t           minimumDataSize = 0;
	PC::EventCallback  callback        = nullptr;
	void*              userData        = nullptr;
	RecordState        state           = RecordState::Staged;
	InFlight           inFlight;
};

namespace communication {

bool IsValidName(const char* name) noexcept {
	if (name == nullptr) {
		return false;
	}
	const size_t length = strnlen(name, PC::MaxNameBytes + 1);
	if (length == 0 || length > PC::MaxNameBytes) {
		return false;
	}
	auto separator = [](char c) { return c == '-' || c == '.' || c == '_'; };
	for (size_t i = 0; i < length; ++i) {
		const char c = name[i];
		if (separator(c)) {
			if (i == 0 || i + 1 == length || separator(name[i - 1])) {
				return false;
			}
		} else if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) {
			return false;
		}
	}
	return true;
}

}

namespace {

constexpr auto Staged = Provider_t::RecordState::Staged;
constexpr auto Active = Provider_t::RecordState::Active;
constexpr auto Closed = Provider_t::RecordState::Closed;

// Subscriptions whose callbacks run on this thread, innermost last.
thread_local std::vector<const Provider_t::Subscription*> t_nesting;

uint32_t OwnNesting(const Provider_t::Subscription* subscription) noexcept {
	return static_cast<uint32_t>(std::count(t_nesting.begin(), t_nesting.end(), subscription));
}

Provider_t* Provider() noexcept {
	RuntimeServices* services = Services();
	return services != nullptr ? &services->communication : nullptr;
}

Result __cdecl PublishService(const D2RL::PluginContext* context, const PC::PublishServiceRequest* request) noexcept {
	auto* provider = Provider();
	return provider != nullptr ? provider->PublishService(context, request) : Result::Unavailable;
}

Result __cdecl AcquireService(const D2RL::PluginContext* context, const PC::AcquireServiceRequest* request,
                              PC::AcquiredService* acquired) noexcept {
	auto* provider = Provider();
	return provider != nullptr ? provider->AcquireService(context, request, acquired) : Result::Unavailable;
}

Result __cdecl ReleaseService(const D2RL::PluginContext* context, PC::ServiceHandle handle) noexcept {
	auto* provider = Provider();
	return provider != nullptr ? provider->ReleaseService(context, handle) : Result::Unavailable;
}

Result __cdecl SubscribeEvent(const D2RL::PluginContext* context, const PC::EventSubscription* subscription,
                              PC::SubscriptionHandle* handle) noexcept {
	auto* provider = Provider();
	return provider != nullptr ? provider->SubscribeEvent(context, subscription, handle) : Result::Unavailable;
}

Result __cdecl UnsubscribeEvent(const D2RL::PluginContext* context, PC::SubscriptionHandle handle) noexcept {
	auto* provider = Provider();
	return provider != nullptr ? provider->UnsubscribeEvent(context, handle) : Result::Unavailable;
}

Result __cdecl PublishEvent(const D2RL::PluginContext* context, const PC::PublishEventRequest* request) noexcept {
	auto* provider = Provider();
	return provider != nullptr ? provider->PublishEvent(context, request) : Result::Unavailable;
}

const D2RL::PluginCommunicationService g_table {
	.serviceSize      = D2RL::PluginCommunicationServiceSize,
	.serviceVersion   = D2RL::PluginCommunicationService::AbiVersion,
	.publishService   = PublishService,
	.acquireService   = AcquireService,
	.releaseService   = ReleaseService,
	.subscribeEvent   = SubscribeEvent,
	.unsubscribeEvent = UnsubscribeEvent,
	.publishEvent     = PublishEvent,
};

}

PluginCommunicationServiceProvider::PluginCommunicationServiceProvider()  = default;
PluginCommunicationServiceProvider::~PluginCommunicationServiceProvider() = default;

const void* PluginCommunicationServiceProvider::Table() const noexcept {
	return &g_table;
}

Result Provider_t::PublishService(const D2RL::PluginContext* context, const PC::PublishServiceRequest* request) noexcept {
	if (context == nullptr || request == nullptr || request->structSize < PC::PublishServiceRequestRequiredSize
	    || request->flags != 0) {
		return Result::InvalidArgument;
	}
	try {
		OwnerUse use = AcquireOwner(context, AcquirePolicy::Active);
		if (!use) {
			return Result::OwnerInactive;
		}
		if (!communication::IsValidName(context->pluginId) || !communication::IsValidName(request->name)) {
			return Result::InvalidArgument;
		}
		if (request->serviceVersion == 0 || request->tableSize == 0 || request->table == nullptr) {
			return Result::InvalidArgument;
		}
		std::lock_guard lock(mutex_);
		for (const auto& publication : publications_) {
			if (publication.state != Closed && publication.providerId == context->pluginId && publication.name == request->name) {
				return Result::AlreadyPublished;
			}
		}
		Publication publication;
		publication.owner      = use.Snapshot().key;
		publication.providerId = context->pluginId;
		publication.name       = request->name;
		publication.version    = request->serviceVersion;
		publication.tableSize  = request->tableSize;
		publication.table      = request->table;
		publication.state      = use.Snapshot().state == OwnerState::Published ? Active : Staged;
		publications_.push_back(std::move(publication));
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

// True when `from` reaches `to` over consumer -> provider handle edges.
bool Provider_t::DependsOnLocked(const OwnerKey& from, const OwnerKey& to) const {
	std::vector<OwnerKey> pending {from};
	std::vector<OwnerKey> seen;
	while (!pending.empty()) {
		const OwnerKey current = pending.back();
		pending.pop_back();
		if (current == to) {
			return true;
		}
		if (std::any_of(seen.begin(), seen.end(), [&](const OwnerKey& other) { return other == current; })) {
			continue;
		}
		seen.push_back(current);
		for (const auto& acquisition : acquisitions_) {
			if (acquisition.consumer == current) {
				pending.push_back(acquisition.provider);
			}
		}
	}
	return false;
}

Result Provider_t::AcquireService(const D2RL::PluginContext* context, const PC::AcquireServiceRequest* request,
                                  PC::AcquiredService* acquired) noexcept {
	if (context == nullptr || acquired == nullptr || acquired->structSize < PC::AcquiredServiceRequiredSize) {
		return Result::InvalidArgument;
	}
	std::memset(acquired, 0, sizeof(*acquired));
	acquired->structSize = PC::AcquiredServiceSize;
	if (request == nullptr || request->structSize < PC::AcquireServiceRequestRequiredSize || request->flags != 0) {
		return Result::InvalidArgument;
	}
	try {
		OwnerUse use = AcquireOwner(context, AcquirePolicy::Active);
		if (!use) {
			return Result::OwnerInactive;
		}
		if (!communication::IsValidName(request->providerPluginId) || !communication::IsValidName(request->name)) {
			return Result::InvalidArgument;
		}
		if (request->minimumVersion == 0 || request->minimumTableSize == 0) {
			return Result::InvalidArgument;
		}
		std::lock_guard lock(mutex_);
		const auto publication = std::find_if(publications_.begin(), publications_.end(), [&](const Publication& p) {
			return p.state == Active && p.providerId == request->providerPluginId && p.name == request->name;
		});
		if (publication == publications_.end()) {
			return Result::NotFound;
		}
		if (publication->version < request->minimumVersion) {
			return Result::UnsupportedVersion;
		}
		if (publication->tableSize < request->minimumTableSize) {
			return Result::TableTooSmall;
		}
		const OwnerKey consumer = use.Snapshot().key;
		if (publication->owner == consumer || DependsOnLocked(publication->owner, consumer)) {
			return Result::DependencyCycle;
		}
		Acquisition acquisition {nextAcquisition_++, consumer, publication->owner};
		acquisitions_.push_back(acquisition);
		acquired->handle         = acquisition.handle;
		acquired->table          = publication->table;
		acquired->serviceVersion = publication->version;
		acquired->tableSize      = publication->tableSize;
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

Result Provider_t::ReleaseService(const D2RL::PluginContext* context, PC::ServiceHandle handle) noexcept {
	if (context == nullptr) {
		return Result::InvalidArgument;
	}
	try {
		OwnerUse use = AcquireOwner(context, AcquirePolicy::IncludeTeardown);
		if (!use) {
			return Result::OwnerInactive;
		}
		if (handle == PC::InvalidServiceHandle) {
			return Result::InvalidArgument;
		}
		std::lock_guard lock(mutex_);
		const auto      it = std::find_if(acquisitions_.begin(), acquisitions_.end(),
		                                  [&](const Acquisition& acquisition) { return acquisition.handle == handle; });
		if (it == acquisitions_.end()) {
			return Result::NotFound;
		}
		if (!(it->consumer == use.Snapshot().key)) {
			return Result::OwnerMismatch;
		}
		acquisitions_.erase(it);
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

Result Provider_t::SubscribeEvent(const D2RL::PluginContext* context, const PC::EventSubscription* subscription,
                                  PC::SubscriptionHandle* handle) noexcept {
	if (context == nullptr || handle == nullptr) {
		return Result::InvalidArgument;
	}
	*handle = PC::InvalidSubscriptionHandle;
	if (subscription == nullptr || subscription->structSize < PC::EventSubscriptionRequiredSize || subscription->flags != 0) {
		return Result::InvalidArgument;
	}
	try {
		OwnerUse use = AcquireOwner(context, AcquirePolicy::Active);
		if (!use) {
			return Result::OwnerInactive;
		}
		if (!communication::IsValidName(subscription->publisherPluginId) || !communication::IsValidName(subscription->name)) {
			return Result::InvalidArgument;
		}
		if (subscription->minimumVersion == 0 || subscription->callback == nullptr) {
			return Result::InvalidArgument;
		}
		auto record             = std::make_shared<Subscription>();
		record->owner           = use.Snapshot().key;
		record->publisherId     = subscription->publisherPluginId;
		record->name            = subscription->name;
		record->minimumVersion  = subscription->minimumVersion;
		record->minimumDataSize = subscription->minimumDataSize;
		record->callback        = subscription->callback;
		record->userData        = subscription->userData;
		record->state           = use.Snapshot().state == OwnerState::Published ? Active : Staged;
		std::lock_guard lock(mutex_);
		record->handle = nextSubscription_++;
		subscriptions_.push_back(record);
		*handle = record->handle;
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

// StopPluginCommunicationSubscription: no new callbacks; wait for
// the ones in flight on other threads or further out on this thread's stack.
void Provider_t::Stop(const std::shared_ptr<Subscription>& subscription, std::unique_lock<std::mutex>& lock) noexcept {
	subscription->state  = Closed;
	const uint32_t own   = OwnNesting(subscription.get());
	subscription->inFlight.idle.wait(lock, [&] { return subscription->inFlight.count <= own; });
}

Result Provider_t::UnsubscribeEvent(const D2RL::PluginContext* context, PC::SubscriptionHandle handle) noexcept {
	if (context == nullptr) {
		return Result::InvalidArgument;
	}
	try {
		OwnerUse use = AcquireOwner(context, AcquirePolicy::IncludeTeardown);
		if (!use) {
			return Result::OwnerInactive;
		}
		if (handle == PC::InvalidSubscriptionHandle) {
			return Result::InvalidArgument;
		}
		std::unique_lock lock(mutex_);
		const auto       it = std::find_if(subscriptions_.begin(), subscriptions_.end(),
		                                   [&](const auto& subscription) { return subscription->handle == handle; });
		if (it == subscriptions_.end()) {
			return Result::NotFound;
		}
		const std::shared_ptr<Subscription> subscription = *it;
		if (!(subscription->owner == use.Snapshot().key)) {
			return Result::OwnerMismatch;
		}
		subscriptions_.erase(it);
		Stop(subscription, lock);
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

Result Provider_t::PublishEvent(const D2RL::PluginContext* context, const PC::PublishEventRequest* request) noexcept {
	if (context == nullptr || request == nullptr || request->flags != 0 || request->structSize < PC::PublishEventRequestRequiredSize
	    || request->dataSize > PC::MaxEventDataBytes || (request->data == nullptr && request->dataSize != 0)) {
		return Result::InvalidArgument;
	}
	try {
		OwnerUse use = AcquireOwner(context, AcquirePolicy::Active);
		if (!use || use.Snapshot().state != OwnerState::Published) {
			return Result::OwnerInactive;
		}
		if (!communication::IsValidName(context->pluginId) || !communication::IsValidName(request->name)) {
			return Result::InvalidArgument;
		}
		if (request->eventVersion == 0) {
			return Result::InvalidArgument;
		}
		const std::string publisher = context->pluginId;
		const std::string name      = request->name;
		const uint32_t    version   = request->eventVersion;
		std::vector<uint8_t> data(request->dataSize);
		if (!data.empty()) {
			std::memcpy(data.data(), request->data, data.size());
		}

		std::vector<std::shared_ptr<Subscription>> matching;
		{
			std::lock_guard lock(mutex_);
			for (const auto& subscription : subscriptions_) {
				if (subscription->publisherId == publisher && subscription->name == name
				    && subscription->minimumVersion <= version && subscription->minimumDataSize <= data.size()) {
					matching.push_back(subscription);
				}
			}
		}

		Result result = Result::Success;
		for (const auto& subscription : matching) {
			{
				std::lock_guard lock(mutex_);
				if (subscription->state != Active) {
					continue;
				}
				if (t_nesting.size() >= MaxEventNesting) {
					result = Result::LimitExceeded;
					continue;
				}
				++subscription->inFlight.count;
			}
			auto leave = [&] {
				std::lock_guard lock(mutex_);
				--subscription->inFlight.count;
				// Stop waits for the count to fall to its own nesting depth, not zero.
				subscription->inFlight.idle.notify_all();
			};
			OwnerUse subscriber = AcquirePublishedOwner(subscription->owner);
			if (!subscriber) {
				leave();
				continue;
			}
			PC::EventView view {};
			view.structSize        = PC::EventViewSize;
			view.flags             = 0;
			view.publisherPluginId = publisher.c_str();
			view.name              = name.c_str();
			view.eventVersion      = version;
			view.dataSize          = static_cast<uint32_t>(data.size());
			view.data              = data.empty() ? nullptr : data.data();
			const D2RL::PluginContext* target = subscription->owner.context;
			t_nesting.push_back(subscription.get());
			const bool ran = Guarded([&] { subscription->callback(target, &view, subscription->userData); });
			t_nesting.pop_back();
			leave();
			if (!ran) {
				result = Result::CallbackFault;
				Log(core::LogLevel::Error, "An inter-plugin event callback failed. OpenLoader stopped callbacks for that plugin.");
				subscriber.Release();
				if (RuntimeServices* services = Services()) {
					services->Core().Owners().QuiescePublished(subscription->owner);
				}
			}
		}
		return result;
	} catch (...) {
		return Result::Unavailable;
	}
}

bool Provider_t::PublishOwner(const core::OwnerKey& owner) noexcept {
	std::lock_guard lock(mutex_);
	for (auto& publication : publications_) {
		if (publication.owner == owner && publication.state == Staged) {
			publication.state = Active;
		}
	}
	for (const auto& subscription : subscriptions_) {
		if (subscription->owner == owner && subscription->state == Staged) {
			subscription->state = Active;
		}
	}
	return true;
}

void Provider_t::QuiesceOwner(const core::OwnerKey& owner) noexcept {
	try {
		std::unique_lock lock(mutex_);
		for (auto& publication : publications_) {
			if (publication.owner == owner) {
				publication.state = Closed;
			}
		}
		std::vector<std::shared_ptr<Subscription>> owned;
		for (const auto& subscription : subscriptions_) {
			if (subscription->owner == owner) {
				owned.push_back(subscription);
			}
		}
		for (const auto& subscription : owned) {
			Stop(subscription, lock);
		}
	} catch (...) {
	}
}

void Provider_t::FinalizeOwner(const core::OwnerKey& owner) noexcept {
	std::lock_guard lock(mutex_);
	std::erase_if(acquisitions_, [&](const Acquisition& a) { return a.consumer == owner || a.provider == owner; });
	std::erase_if(publications_, [&](const Publication& p) { return p.owner == owner; });
	std::erase_if(subscriptions_, [&](const auto& s) { return s->owner == owner; });
}

std::vector<std::pair<core::OwnerKey, core::OwnerKey>> Provider_t::ServiceHandleEdges() {
	std::lock_guard                                         lock(mutex_);
	std::vector<std::pair<core::OwnerKey, core::OwnerKey>> edges;
	for (const auto& acquisition : acquisitions_) {
		edges.emplace_back(acquisition.consumer, acquisition.provider);
	}
	return edges;
}

size_t Provider_t::PublicationCount() const {
	std::lock_guard lock(mutex_);
	return publications_.size();
}

size_t Provider_t::AcquisitionCount() const {
	std::lock_guard lock(mutex_);
	return acquisitions_.size();
}

size_t Provider_t::SubscriptionCount() const {
	std::lock_guard lock(mutex_);
	return subscriptions_.size();
}

}
