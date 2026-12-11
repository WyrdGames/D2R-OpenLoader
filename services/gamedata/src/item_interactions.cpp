#include <openloader/gamedata/item_interactions.h>

#include <openloader/core/core.h>
#include <openloader/core/fault.h>
#include <openloader/gamedata/gamedata.h>

#include <excpt.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace openloader::gamedata {

using namespace D2RL::ItemInteractions;

namespace {

// The listener whose callback runs on this thread.
thread_local const void* tCurrentListener = nullptr;

bool GuardedListener(ItemInteractionCallback callback, const D2RL::PluginContext* context, const ItemInteractionEvent* event,
                     void* userData, uint32_t& decision, api::FaultCapture* fault) noexcept {
	__try {
		decision = static_cast<uint32_t>(callback(context, event, userData));
		return true;
	} __except (core::CaptureFault(GetExceptionInformation(), fault)) {
		return false;
	}
}

ItemInteractionProvider* Provider() noexcept {
	GameDataServices* services = GameDataServices::Current();
	return services != nullptr ? &services->ItemInteractions() : nullptr;
}

Result __cdecl RegisterListenerEntry(const D2RL::PluginContext* context, const ItemInteractionListener* listener,
                                     ListenerHandle* handle) noexcept {
	auto* provider = Provider();
	return provider != nullptr ? provider->RegisterListener(context, listener, handle) : Result::Unavailable;
}

Result __cdecl UnregisterListenerEntry(const D2RL::PluginContext* context, ListenerHandle handle) noexcept {
	auto* provider = Provider();
	return provider != nullptr ? provider->UnregisterListener(context, handle) : Result::Unavailable;
}

static_assert(sizeof(D2RL::ItemInteractionService) == 32);

uint64_t NextHandle(uint64_t& counter) noexcept {
	const uint64_t handle = counter == 0 ? 1 : counter;
	counter               = handle + 1;
	return handle;
}

}

ItemInteractionProvider::ItemInteractionProvider(GameDataServices& services) noexcept : services_(services) {}

ItemInteractionProvider::~ItemInteractionProvider() = default;

const void* ItemInteractionProvider::Table() const noexcept {
	const GameData game = services_.Game();
	if (game.runtime == nullptr || game.units == nullptr || game.itemInteractions == nullptr) {
		return nullptr;
	}
	const uint32_t mask = game.itemInteractions->SupportedContainerMask();
	try {
		std::lock_guard lock(mutex_);
		for (const auto& table : tables_) {
			if (table->supportedContainerMask == mask) {
				return table.get();
			}
		}
		tables_.push_back(std::make_unique<const D2RL::ItemInteractionService>(D2RL::ItemInteractionService {
			D2RL::ItemInteractionServiceSize,
			D2RL::ItemInteractionService::AbiVersion,
			&RegisterListenerEntry,
			&UnregisterListenerEntry,
			mask,
			0,
		}));
		return tables_.back().get();
	} catch (...) {
		return nullptr;
	}
}

uint32_t ItemInteractionProvider::HostContainerMask() const noexcept {
	const GameData game = services_.Game();
	return game.itemInteractions != nullptr ? game.itemInteractions->SupportedContainerMask() : SupportedContainerMask;
}

size_t ItemInteractionProvider::ListenerCount() const {
	std::lock_guard lock(mutex_);
	return listeners_.size();
}

bool ItemInteractionProvider::PublishOwner(const core::OwnerKey& owner) noexcept {
	// PublishOwnerItemInteractionRules
	std::lock_guard lock(mutex_);
	for (auto& listener : listeners_) {
		if (listener->owner == owner && listener->state == 0) {
			listener->state = 1;
		}
	}
	return true;
}

void ItemInteractionProvider::QuiesceOwner(const core::OwnerKey& owner) noexcept {
	std::lock_guard lock(mutex_);
	for (auto& listener : listeners_) {
		if (listener->owner == owner) {
			listener->state = 2;
		}
	}
}

void ItemInteractionProvider::FinalizeOwner(const core::OwnerKey& owner) noexcept {
	std::lock_guard lock(mutex_);
	std::erase_if(listeners_, [&](const std::shared_ptr<Listener>& listener) { return listener->owner == owner; });
}

Result ItemInteractionProvider::RegisterListener(const D2RL::PluginContext* context, const ItemInteractionListener* listener,
                                                 ListenerHandle* handle) noexcept {
	try {
		if (listener == nullptr || listener->structSize < ItemInteractionListenerRequiredSize) {
			return Result::InvalidArgument;
		}
		ItemInteractionListener copy {};
		std::memcpy(&copy, listener, std::min<size_t>(listener->structSize, sizeof(copy)));
		if (copy.flags != 0 || copy.reserved != 0 || copy.reserved2 != 0) {
			return Result::Unsupported;
		}
		const uint32_t hostMask = HostContainerMask();
		const uint32_t mask     = copy.containerMask != 0 ? copy.containerMask : DefaultContainerMask & hostMask;
		if ((mask & ~hostMask) != 0) {
			return Result::Unsupported;
		}
		if (handle == nullptr || copy.callback == nullptr) {
			return Result::InvalidArgument;
		}
		*handle  = InvalidHandle;
		auto use = services_.Core().Owners().Acquire(context, core::AcquirePolicy::Active);
		if (!use) {
			return Result::OwnerInactive;
		}
		auto entry      = std::make_shared<Listener>();
		entry->owner    = use.Snapshot().key;
		entry->priority = copy.priority;
		entry->mask     = mask;
		entry->callback = copy.callback;
		entry->userData = copy.userData;
		entry->state    = use.Snapshot().state == core::OwnerState::Published ? 1 : 0;

		std::lock_guard lock(mutex_);
		entry->handle   = NextHandle(handleCounter_);
		entry->sequence = sequenceCounter_++;
		listeners_.push_back(entry);
		*handle = entry->handle;
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

Result ItemInteractionProvider::UnregisterListener(const D2RL::PluginContext* context, ListenerHandle handle) noexcept {
	if (context == nullptr || handle == InvalidHandle) {
		return Result::InvalidArgument;
	}
	auto use = services_.Core().Owners().Acquire(context, core::AcquirePolicy::IncludeTeardown);
	if (!use) {
		return Result::OwnerInactive;
	}
	std::unique_lock lock(mutex_);
	const auto it = std::find_if(listeners_.begin(), listeners_.end(),
	                             [&](const std::shared_ptr<Listener>& listener) { return listener->handle == handle; });
	if (it == listeners_.end()) {
		return Result::NotFound;
	}
	if (!((*it)->owner == use.Snapshot().key)) {
		return Result::OwnerMismatch;
	}
	std::shared_ptr<Listener> removed = *it;
	removed->state                    = 2;
	listeners_.erase(it);
	// A listener may unregister itself from its own callback; waiting there
	// would never finish.
	if (tCurrentListener != removed.get()) {
		idle_.wait(lock, [&] { return removed->inFlight == 0; });
	}
	return Result::Success;
}

void ItemInteractionProvider::FinishCall(Listener& listener) noexcept {
	{
		std::lock_guard lock(mutex_);
		if (listener.inFlight != 0) {
			--listener.inFlight;
		}
	}
	idle_.notify_all();
}

bool ItemInteractionProvider::Dispatch(void* player, void* item, D2RL::Items::ItemContainer container, int32_t inventoryPage,
                                       int32_t cellX, int32_t cellY) noexcept {
	try {
		const uint32_t containerValue = static_cast<uint32_t>(container);
		const uint32_t bit            = containerValue < 32 ? 1U << containerValue : 0;
		const GameData game           = services_.Game();
		if (game.itemInteractions == nullptr || game.units == nullptr || (bit & game.itemInteractions->SupportedContainerMask()) == 0) {
			return false;
		}
		const InputSource inputSource = game.itemInteractions->CurrentInputSource();
		const uint32_t    modifiers   = game.itemInteractions->CurrentModifiers() & AllModifiers;

		std::vector<std::shared_ptr<Listener>> active;
		{
			std::lock_guard lock(mutex_);
			for (const auto& listener : listeners_) {
				if (listener->state == 1) {
					active.push_back(listener);
				}
			}
		}
		// Priority descending, then registration order.
		std::stable_sort(active.begin(), active.end(), [](const auto& a, const auto& b) {
			if (a->priority != b->priority) {
				return a->priority > b->priority;
			}
			return a->sequence < b->sequence;
		});

		for (const auto& listener : active) {
			if ((listener->mask & bit) == 0 || listener->callback == nullptr) {
				continue;
			}
			auto use = services_.Core().Owners().AcquirePublished(listener->owner.context);
			if (!use || !(use.Snapshot().key == listener->owner)) {
				continue;
			}
			{
				std::lock_guard lock(mutex_);
				if (listener->state != 1) {
					continue;
				}
				++listener->inFlight;
			}
			const uint32_t playerUnitId = game.units->PlayerUnitId(player);
			ItemInteractionEvent event {};
			event.structSize = ItemInteractionEventSize;
			event.flags      = 0;
			event.player     = services_.Handles().AcquirePlayer(listener->owner, static_cast<uint32_t>(playerUnitId));
			ItemIdentity identity;
			event.item = game.units->ReadItemIdentity(item, identity)
			                 ? services_.Handles().AcquireItem(listener->owner, identity.unitId, identity.seed0, identity.seed1,
			                                                   static_cast<uint32_t>(playerUnitId))
			                 : 0;
			event.action        = Action::Activate;
			event.inputSource   = inputSource;
			event.modifiers     = modifiers;
			event.container     = container;
			event.inventoryPage = inventoryPage;
			event.cellX         = cellX;
			event.cellY         = cellY;

			bool              ok       = false;
			uint32_t          decision = 0;
			api::FaultCapture fault;
			if (event.player != 0 && event.item != 0) {
				const void* previous = tCurrentListener;
				tCurrentListener     = listener.get();
				ok                   = GuardedListener(listener->callback, listener->owner.context, &event, listener->userData, decision, &fault);
				tCurrentListener     = previous;
			}
			FinishCall(*listener);

			if (ok && decision == static_cast<uint32_t>(Decision::Continue)) {
				continue;
			}
			if (ok && decision == static_cast<uint32_t>(Decision::Consume)) {
				return true;
			}
			const char* pluginId = listener->owner.context->pluginId != nullptr ? listener->owner.context->pluginId : "<unknown>";
			char        message[512];
			std::snprintf(message, sizeof(message), "Plugin %s failed in its item-interaction listener.", pluginId);
			services_.Core().Log().Write(core::LogLevel::Error, message);
			// ReportPluginRuntimeFault(context, "Plugin callback failed",
			// "An item-interaction listener failed while running.")
			services_.Core().HandleRuntimeFault(listener->owner.context, "An item-interaction listener failed while running.",
			                                    &fault);
		}
		return false;
	} catch (...) {
		return false;
	}
}

}
