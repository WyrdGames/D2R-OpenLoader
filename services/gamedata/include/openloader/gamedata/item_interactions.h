#pragma once

#include <openloader/core/services.h>

#include <D2RLPlugin/item_interactions.h>

#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace openloader::gamedata {

class GameDataServices;

// Game access for the ItemInteraction service.
class ItemInteractionGame {
public:
	virtual ~ItemInteractionGame() = default;
	// The input-mode object; Unknown when null, Controller
	// when its is 1, otherwise KeyboardMouse.
	[[nodiscard]] virtual D2RL::ItemInteractions::InputSource CurrentInputSource() noexcept = 0;
	// Held modifier keys (the provider keeps the low three bits).
	[[nodiscard]] virtual uint32_t CurrentModifiers() noexcept = 0;
	// The containers this host dispatches; the service table advertises exactly these.
	[[nodiscard]] virtual uint32_t SupportedContainerMask() noexcept { return D2RL::ItemInteractions::SupportedContainerMask; }
};

// The ItemInteraction service (id 17). Reference table slots;
// listener registry (vector), mutex, handle
// counter, sequence counter.
class ItemInteractionProvider final : public core::ServiceProvider {
public:
	using Result = D2RL::ItemInteractions::Result;

	explicit ItemInteractionProvider(GameDataServices& services) noexcept;
	~ItemInteractionProvider() override;

	[[nodiscard]] D2RL::ServiceId Id() const noexcept override { return D2RL::ServiceId::ItemInteraction; }
	[[nodiscard]] uint32_t Version() const noexcept override { return 1; }
	[[nodiscard]] const void* Table() const noexcept override;

	bool PublishOwner(const core::OwnerKey& owner) noexcept override;
	void QuiesceOwner(const core::OwnerKey& owner) noexcept override;
	void FinalizeOwner(const core::OwnerKey& owner) noexcept override;

	Result RegisterListener(const D2RL::PluginContext* context, const D2RL::ItemInteractions::ItemInteractionListener* listener,
	                        D2RL::ItemInteractions::ListenerHandle* handle) noexcept;
	Result UnregisterListener(const D2RL::PluginContext* context, D2RL::ItemInteractions::ListenerHandle handle) noexcept;

	// Delivers an activation of a native item to the active
	// listeners, highest priority first (ties in registration order). True
	// when a listener consumed it.
	bool Dispatch(void* player, void* item, D2RL::Items::ItemContainer container, int32_t inventoryPage, int32_t cellX,
	              int32_t cellY) noexcept;

	[[nodiscard]] size_t ListenerCount() const;

private:
	// One registration (0x58 bytes in the reference vector).
	struct Listener {
		core::OwnerKey                                   owner;
		uint64_t                                         handle   = 0;
		int32_t                                          priority = 0;
		uint64_t                                         sequence = 0;
		uint32_t                                         mask     = 0;
		D2RL::ItemInteractions::ItemInteractionCallback callback = nullptr;
		void*                                            userData = nullptr;
		uint8_t                                          state    = 0;   //0 staged, 1 active, 2 removed
		uint32_t                                         inFlight = 0;
	};

	void FinishCall(Listener& listener) noexcept;
	[[nodiscard]] uint32_t HostContainerMask() const noexcept;

	GameDataServices&                      services_;
	mutable std::mutex                     mutex_;
	std::condition_variable                idle_;   // per-listener condvar
	std::vector<std::shared_ptr<Listener>> listeners_;
	uint64_t                               handleCounter_   = 0;
	uint64_t                               sequenceCounter_ = 0;
	// One immutable table per advertised mask; plugins keep the pointer.
	mutable std::vector<std::unique_ptr<const D2RL::ItemInteractionService>> tables_;
};

}
