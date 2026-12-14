#include <openloader/runtime/detail/common.h>

#include <algorithm>
#include <cstring>

namespace openloader::runtime {

using namespace detail;
using D2RL::SharedEvents::ListenerHandle;
using D2RL::SharedEvents::Result;
namespace S = D2RL::SharedEvents;

enum class ListenerState : uint8_t { Staged = 0, Active = 1, Closing = 2 };

struct SharedEventServiceProvider::Registration {
	OwnerKey                 owner;
	Kind                     kind     = Kind::ItemTooltip;
	ListenerHandle           handle   = S::InvalidHandle;
	uint64_t                 order    = 0;
	int32_t                  priority = 0;
	int32_t                  slot     = 0;
	S::ItemTooltipRegion     region   = S::ItemTooltipRegion::Description;
	S::ItemTooltipPosition   position = S::ItemTooltipPosition::Top;
	S::ItemTooltipAnchor     anchor   = S::ItemTooltipAnchor::None;
	S::ItemTooltipFallback   fallback = S::ItemTooltipFallback::Omit;
	S::ItemTooltipCallback   tooltip  = nullptr;
	S::UiMessageCallback     message  = nullptr;
	void*                    userData = nullptr;
	ListenerState            state    = ListenerState::Staged;
	InFlight                 inFlight;
};

namespace {

using Provider_t = SharedEventServiceProvider;

// The registration whose callback this thread is running .
thread_local const Provider_t::Registration* t_current = nullptr;

Provider_t* Provider() noexcept {
	RuntimeServices* services = Services();
	return services != nullptr ? &services->sharedEvent : nullptr;
}

Result __cdecl RegisterItemTooltipListener(const D2RL::PluginContext* context, const S::ItemTooltipListener* listener,
                                           ListenerHandle* handle) noexcept {
	if (listener == nullptr || listener->structSize < S::ItemTooltipListenerRequiredSize) {
		return Result::InvalidArgument;
	}
	const auto region   = static_cast<uint32_t>(listener->region);
	const auto position = static_cast<uint32_t>(listener->position);
	const auto anchor   = static_cast<uint32_t>(listener->anchor);
	const auto fallback = static_cast<uint32_t>(listener->fallback);
	if (listener->flags != 0 || region >= 3 || position >= 4 || anchor >= 11 || fallback >= 3) {
		return Result::Unsupported;
	}
	if (position < 2 && (anchor != 0 || fallback != 0)) {
		return Result::Unsupported;
	}
	if (position >= 2 && (anchor == 0 || listener->region == S::ItemTooltipRegion::ActionFooter)) {
		return Result::Unsupported;
	}
	if (listener->callback == nullptr) {
		return Result::InvalidArgument;
	}
	try {
		auto registration      = std::make_shared<Provider_t::Registration>();
		registration->kind     = Provider_t::Kind::ItemTooltip;
		registration->priority = listener->priority;
		registration->slot     = listener->slot;
		registration->region   = listener->region;
		registration->position = listener->position;
		registration->anchor   = listener->anchor;
		registration->fallback = listener->fallback;
		registration->tooltip  = listener->callback;
		registration->userData = listener->userData;
		auto* provider         = Provider();
		if (provider == nullptr) {
			return Result::Unavailable;
		}
		return provider->Register(context, std::move(registration), handle);
	} catch (...) {
		return Result::Unavailable;
	}
}

Result __cdecl RegisterUiMessageListener(const D2RL::PluginContext* context, const S::UiMessageListener* listener,
                                         ListenerHandle* handle) noexcept {
	if (listener == nullptr || listener->structSize < S::UiMessageListenerRequiredSize) {
		return Result::InvalidArgument;
	}
	if (listener->flags != 0 || listener->reserved != 0) {
		return Result::Unsupported;
	}
	if (listener->callback == nullptr) {
		return Result::InvalidArgument;
	}
	try {
		auto registration      = std::make_shared<Provider_t::Registration>();
		registration->kind     = Provider_t::Kind::UiMessage;
		registration->priority = listener->priority;
		registration->message  = listener->callback;
		registration->userData = listener->userData;
		auto* provider         = Provider();
		if (provider == nullptr) {
			return Result::Unavailable;
		}
		return provider->Register(context, std::move(registration), handle);
	} catch (...) {
		return Result::Unavailable;
	}
}

template <Provider_t::Kind K>
Result __cdecl UnregisterListener(const D2RL::PluginContext* context, ListenerHandle handle) noexcept {
	if (context == nullptr || handle == S::InvalidHandle) {
		return Result::InvalidArgument;
	}
	auto* provider = Provider();
	return provider != nullptr ? provider->Unregister(context, K, handle) : Result::Unavailable;
}

const D2RL::SharedEventService g_table {
	.serviceSize                   = D2RL::SharedEventServiceSize,
	.serviceVersion                = D2RL::SharedEventService::AbiVersion,
	.registerItemTooltipListener   = RegisterItemTooltipListener,
	.unregisterItemTooltipListener = UnregisterListener<Provider_t::Kind::ItemTooltip>,
	.registerUiMessageListener     = RegisterUiMessageListener,
	.unregisterUiMessageListener   = UnregisterListener<Provider_t::Kind::UiMessage>,
};

void ReportListenerFault(const D2RL::PluginContext* context, const char* what, const api::FaultCapture& fault) noexcept {
	Log(core::LogLevel::Error, Format("Plugin %s failed in its %s listener.", PluginIdOf(context), what));
	// The capture holds an exception only when the listener raised one; a listener that returned something invalid
	// has no fault to describe, and the core then writes the dump without an exception record.
	ReportRuntimeFault(context, "A shared-event listener failed while running.", &fault);
}

}

namespace shared_events {

bool ResolvePlacement(const SharedEventServiceProvider::TooltipContribution& contribution, bool anchorPresent,
                      S::ItemTooltipPosition& resolved) noexcept {
	resolved = contribution.position;
	if (contribution.position == S::ItemTooltipPosition::Top || contribution.position == S::ItemTooltipPosition::Bottom
	    || anchorPresent) {
		return true;
	}
	switch (contribution.fallback) {
	case S::ItemTooltipFallback::RegionTop: resolved = S::ItemTooltipPosition::Top; return true;
	case S::ItemTooltipFallback::RegionBottom: resolved = S::ItemTooltipPosition::Bottom; return true;
	default: return false;
	}
}

}

SharedEventServiceProvider::SharedEventServiceProvider()  = default;
SharedEventServiceProvider::~SharedEventServiceProvider() = default;

const void* SharedEventServiceProvider::Table() const noexcept {
	return &g_table;
}

Result SharedEventServiceProvider::Register(const D2RL::PluginContext* context, std::shared_ptr<Registration> registration,
                                            ListenerHandle* handle) noexcept {
	if (context == nullptr || handle == nullptr) {
		return Result::InvalidArgument;
	}
	*handle = S::InvalidHandle;
	try {
		OwnerUse use = AcquireOwner(context, AcquirePolicy::Active);
		if (!use) {
			return Result::OwnerInactive;
		}
		registration->owner = use.Snapshot().key;
		registration->state = use.Snapshot().state == OwnerState::Published ? ListenerState::Active : ListenerState::Staged;
		std::lock_guard lock(mutex_);
		registration->handle = nextHandle_++;
		registration->order  = nextOrder_++;
		registrations_.push_back(registration);
		*handle = registration->handle;
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

Result SharedEventServiceProvider::Unregister(const D2RL::PluginContext* context, Kind kind, ListenerHandle handle) noexcept {
	try {
		OwnerUse use = AcquireOwner(context, AcquirePolicy::IncludeTeardown);
		if (!use) {
			return Result::OwnerInactive;
		}
		std::unique_lock lock(mutex_);
		const auto it = std::find_if(registrations_.begin(), registrations_.end(),
		                             [&](const auto& registration) { return registration->handle == handle; });
		if (it == registrations_.end() || (*it)->kind != kind) {
			return Result::NotFound;
		}
		std::shared_ptr<Registration> registration = *it;
		if (!(registration->owner == use.Snapshot().key)) {
			return Result::OwnerMismatch;
		}
		registrations_.erase(it);
		registration->state = ListenerState::Closing;
		if (t_current != registration.get()) {
			registration->inFlight.idle.wait(lock, [&] { return registration->inFlight.count == 0; });
		}
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

bool SharedEventServiceProvider::PublishOwner(const core::OwnerKey& owner) noexcept {
	std::lock_guard lock(mutex_);
	for (const auto& registration : registrations_) {
		if (registration->owner == owner && registration->state == ListenerState::Staged) {
			registration->state = ListenerState::Active;
		}
	}
	return true;
}

void SharedEventServiceProvider::QuiesceOwner(const core::OwnerKey& owner) noexcept {
	std::lock_guard lock(mutex_);
	for (const auto& registration : registrations_) {
		if (registration->owner == owner) {
			registration->state = ListenerState::Closing;
		}
	}
}

void SharedEventServiceProvider::FinalizeOwner(const core::OwnerKey& owner) noexcept {
	std::lock_guard lock(mutex_);
	std::erase_if(registrations_, [&](const auto& registration) { return registration->owner == owner; });
}

size_t SharedEventServiceProvider::RegistrationCount() const {
	std::lock_guard lock(mutex_);
	return registrations_.size();
}

// Active listeners of the kind, priority descending, then
// registration order.
std::vector<std::shared_ptr<SharedEventServiceProvider::Registration>> SharedEventServiceProvider::Snapshot(Kind kind) const {
	std::vector<std::shared_ptr<Registration>> snapshot;
	{
		std::lock_guard lock(mutex_);
		for (const auto& registration : registrations_) {
			if (registration->kind == kind && registration->state == ListenerState::Active) {
				snapshot.push_back(registration);
			}
		}
	}
	std::stable_sort(snapshot.begin(), snapshot.end(), [](const auto& a, const auto& b) {
		return a->priority != b->priority ? a->priority > b->priority : a->order < b->order;
	});
	return snapshot;
}

bool SharedEventServiceProvider::Enter(const std::shared_ptr<Registration>& registration) noexcept {
	std::lock_guard lock(mutex_);
	if (registration->state != ListenerState::Active) {
		return false;
	}
	++registration->inFlight.count;
	return true;
}

void SharedEventServiceProvider::Leave(const std::shared_ptr<Registration>& registration) noexcept {
	std::lock_guard lock(mutex_);
	if (--registration->inFlight.count == 0) {
		registration->inFlight.idle.notify_all();
	}
}

std::vector<SharedEventServiceProvider::TooltipContribution> SharedEventServiceProvider::DispatchItemTooltip(const void* item) noexcept {
	std::vector<TooltipContribution> contributions;
	try {
		RuntimeServices* services = Services();
		if (services == nullptr) {
			return contributions;
		}
		std::vector<char> buffer(TooltipCapacity);
		for (const auto& registration : Snapshot(Kind::ItemTooltip)) {
			OwnerUse use = AcquirePublishedOwner(registration->owner);
			if (!use || !Enter(registration)) {
				continue;
			}
			buffer[0] = '\0';
			S::ItemTooltipEvent event {};
			event.structSize = S::ItemTooltipEventSize;
			event.flags      = 0;
			event.item       = services->Hooks().ItemHandleFor(registration->owner, item);
			event.text       = buffer.data();
			event.length     = 0;
			event.capacity   = TooltipCapacity;
			const D2RL::PluginContext* context  = registration->owner.context;
			const Registration*        previous = t_current;
			t_current                           = registration.get();
			api::FaultCapture fault;
			const bool ran = Guarded([&] { registration->tooltip(context, &event, registration->userData); }, &fault);
			t_current      = previous;
			Leave(registration);
			const bool valid = ran && event.text == buffer.data() && event.capacity == TooltipCapacity
			                && event.length <= 0xFFFF && buffer[event.length] == '\0';
			if (!valid) {
				use.Release();
				ReportListenerFault(context, "item-tooltip", fault);
				continue;
			}
			if (event.length == 0) {
				continue;
			}
			TooltipContribution contribution;
			contribution.region   = registration->region;
			contribution.position = registration->position;
			contribution.anchor   = registration->anchor;
			contribution.fallback = registration->fallback;
			contribution.slot     = registration->slot;
			contribution.priority = registration->priority;
			contribution.order    = registration->order;
			// The native footer draws color codes literally.
			if (registration->region != S::ItemTooltipRegion::ActionFooter) {
				contribution.text.assign(shared_events::NeutralWhite);
			}
			contribution.text.append(buffer.data(), event.length);
			contributions.push_back(std::move(contribution));
		}
		// layout order within one resolved position.
		std::stable_sort(contributions.begin(), contributions.end(), [](const auto& a, const auto& b) {
			if (a.slot != b.slot) {
				return a.slot < b.slot;
			}
			if (a.priority != b.priority) {
				return a.priority > b.priority;
			}
			return a.order < b.order;
		});
	} catch (...) {
	}
	return contributions;
}

bool SharedEventServiceProvider::DispatchUiMessage(const char* target, const char* command, const char* text, uint64_t targetHash,
                                                   uint64_t commandHash, S::CharacterHardcoreMode hardcoreMode) noexcept {
	if (target == nullptr || command == nullptr || strnlen(target, MaxUiNameBytes) == MaxUiNameBytes
	    || strnlen(command, MaxUiNameBytes) == MaxUiNameBytes) {
		return false;
	}
	if (text != nullptr && strnlen(text, MaxUiTextBytes) == MaxUiTextBytes) {
		text = nullptr;
	}
	try {
		S::UiMessageEvent event {};
		event.structSize            = S::UiMessageEventSize;
		event.flags                 = 0;
		event.targetHash            = targetHash;
		event.commandHash           = commandHash;
		event.target                = target;
		event.command               = command;
		event.text                  = text;
		event.characterHardcoreMode = hardcoreMode;
		for (const auto& registration : Snapshot(Kind::UiMessage)) {
			OwnerUse use = AcquirePublishedOwner(registration->owner);
			if (!use || !Enter(registration)) {
				continue;
			}
			const D2RL::PluginContext* context  = registration->owner.context;
			const Registration*        previous = t_current;
			t_current                           = registration.get();
			S::UiMessageAction action           = S::UiMessageAction::Continue;
			api::FaultCapture fault;
			const bool ran = Guarded([&] { action = registration->message(context, &event, registration->userData); }, &fault);
			t_current      = previous;
			Leave(registration);
			if (!ran || (action != S::UiMessageAction::Continue && action != S::UiMessageAction::Consume)) {
				use.Release();
				ReportListenerFault(context, "UI-message", fault);
				continue;
			}
			if (action == S::UiMessageAction::Consume) {
				return true;
			}
		}
	} catch (...) {
	}
	return false;
}

}
