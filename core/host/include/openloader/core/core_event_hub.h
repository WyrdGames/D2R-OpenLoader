#pragma once

#include <openloader_internal/registry.h>

#include <algorithm>
#include <mutex>
#include <shared_mutex>
#include <vector>

namespace openloader::core {

// Fans the game events out to the service families, in subscription order; the first to consume an event ends it.
class CoreEventHub final : public internal::GameEventSink {
public:
	// Subscribe and Unsubscribe take the lock exclusively, so Unsubscribe returns only once no dispatch is still
	// running into the sink; the owner can then destroy it. Never call them from inside a dispatch. False when
	// already subscribed.
	bool Subscribe(internal::GameEventSink& sink) {
		std::unique_lock lock(mutex_);
		if (std::ranges::find(sinks_, &sink) != sinks_.end()) {
			return false;
		}
		sinks_.push_back(&sink);
		return true;
	}

	void Unsubscribe(internal::GameEventSink& sink) noexcept {
		std::unique_lock lock(mutex_);
		std::erase(sinks_, &sink);
	}

	void onOverlayFrame() noexcept override {
		std::shared_lock lock(mutex_);
		for (internal::GameEventSink* sink : sinks_) {
			sink->onOverlayFrame();
		}
	}

	bool onKeyEvent(uint32_t virtualKey, bool down) noexcept override {
		std::shared_lock lock(mutex_);
		return std::ranges::any_of(sinks_, [&](auto* sink) { return sink->onKeyEvent(virtualKey, down); });
	}

	bool onUiMessage(void* nativeMessage) noexcept override {
		std::shared_lock lock(mutex_);
		return std::ranges::any_of(sinks_, [&](auto* sink) { return sink->onUiMessage(nativeMessage); });
	}

	bool onItemGridEvent(const ol_item_grid_event& event) noexcept override {
		std::shared_lock lock(mutex_);
		return std::ranges::any_of(sinks_, [&](auto* sink) { return sink->onItemGridEvent(event); });
	}

	void onPluginPacket(uint32_t clientId, const uint8_t* packet, size_t size) noexcept override {
		std::shared_lock lock(mutex_);
		for (internal::GameEventSink* sink : sinks_) {
			sink->onPluginPacket(clientId, packet, size);
		}
	}

	void* onSavedPageLoadBegin(void* game, void* player) noexcept override {
		std::shared_lock lock(mutex_);
		for (internal::GameEventSink* sink : sinks_) {
			if (void* token = sink->onSavedPageLoadBegin(game, player)) {
				return token;
			}
		}
		return nullptr;
	}

	int32_t onSavedPagePlace(void* token, void* game, void* player, void** item, void** parentSlot) noexcept override {
		std::shared_lock lock(mutex_);
		for (internal::GameEventSink* sink : sinks_) {
			if (const int32_t result = sink->onSavedPagePlace(token, game, player, item, parentSlot); result != 0) {
				return result;
			}
		}
		return 0;
	}

	int32_t onSavedPageLoadEnd(void* token, int32_t loadSucceeded) noexcept override {
		std::shared_lock lock(mutex_);
		for (internal::GameEventSink* sink : sinks_) {
			if (const int32_t result = sink->onSavedPageLoadEnd(token, loadSucceeded); result != 0) {
				return result;
			}
		}
		return 0;
	}

	int32_t onNativePageGridDimensions(uint32_t* width, uint32_t* height) noexcept override {
		std::shared_lock lock(mutex_);
		for (internal::GameEventSink* sink : sinks_) {
			if (const int32_t result = sink->onNativePageGridDimensions(width, height); result != 0) {
				return result;
			}
		}
		return 0;
	}

	bool onCheckInventoryPage(intptr_t owner) noexcept override {
		std::shared_lock lock(mutex_);
		return std::ranges::any_of(sinks_, [&](auto* sink) { return sink->onCheckInventoryPage(owner); });
	}

	void onDispatchMonsterDeath(const void* eventData, uint32_t eventSize) noexcept override {
		std::shared_lock lock(mutex_);
		for (internal::GameEventSink* sink : sinks_) {
			sink->onDispatchMonsterDeath(eventData, eventSize);
		}
	}

	uint32_t onInventoryResolvePage(uint64_t ownerToken, uint64_t page, ol_resolved_page* out) noexcept override {
		std::shared_lock lock(mutex_);
		for (internal::GameEventSink* sink : sinks_) {
			if (const uint32_t result = sink->onInventoryResolvePage(ownerToken, page, out); result != kInventoryResultUnavailable) {
				return result;
			}
		}
		return kInventoryResultUnavailable;
	}

	uint32_t onInventoryLocalPageMove(uint64_t ownerToken, uint64_t page, uint32_t kind, uint32_t x, uint32_t y) noexcept override {
		std::shared_lock lock(mutex_);
		for (internal::GameEventSink* sink : sinks_) {
			if (const uint32_t result = sink->onInventoryLocalPageMove(ownerToken, page, kind, x, y); result != kInventoryResultUnavailable) {
				return result;
			}
		}
		return kInventoryResultUnavailable;
	}

	uint32_t onInventoryMovePageToStock(uint64_t ownerToken, uint64_t page, int32_t x, int32_t y) noexcept override {
		std::shared_lock lock(mutex_);
		for (internal::GameEventSink* sink : sinks_) {
			if (const uint32_t result = sink->onInventoryMovePageToStock(ownerToken, page, x, y); result != kInventoryResultUnavailable) {
				return result;
			}
		}
		return kInventoryResultUnavailable;
	}

	uint32_t onInventoryMoveStockToPage(uint64_t ownerToken, uint64_t page, int32_t x, int32_t y) noexcept override {
		std::shared_lock lock(mutex_);
		for (internal::GameEventSink* sink : sinks_) {
			if (const uint32_t result = sink->onInventoryMoveStockToPage(ownerToken, page, x, y); result != kInventoryResultUnavailable) {
				return result;
			}
		}
		return kInventoryResultUnavailable;
	}

	bool onInventoryAcquirePageUse(ol_page_use* out) noexcept override {
		std::shared_lock lock(mutex_);
		return std::ranges::any_of(sinks_, [&](auto* sink) { return sink->onInventoryAcquirePageUse(out); });
	}

	void onInventoryReleasePageUse(const ol_page_use* use) noexcept override {
		std::shared_lock lock(mutex_);
		for (internal::GameEventSink* sink : sinks_) {
			sink->onInventoryReleasePageUse(use);
		}
	}

	bool onInventoryPageUseValid(const ol_page_use* use) noexcept override {
		std::shared_lock lock(mutex_);
		return std::ranges::any_of(sinks_, [&](auto* sink) { return sink->onInventoryPageUseValid(use); });
	}

	bool onInventoryPageCellOf(void* item, const ol_page_use* use, int32_t* outX, int32_t* outY) noexcept override {
		std::shared_lock lock(mutex_);
		return std::ranges::any_of(sinks_, [&](auto* sink) { return sink->onInventoryPageCellOf(item, use, outX, outY); });
	}

	bool onInventoryPageSnapshot(void* inventory, const ol_page_use* use, void** outItems, uint32_t capacity, uint32_t* outCount) noexcept override {
		std::shared_lock lock(mutex_);
		for (internal::GameEventSink* sink : sinks_) {
			if (sink->onInventoryPageSnapshot(inventory, use, outItems, capacity, outCount)) {
				return true;
			}
			if (outCount != nullptr && *outCount > capacity) {
				return false;
			}
		}
		return false;
	}

	bool onInventoryPageSnapshotConsistent(void* inventory, void* const* items, uint32_t count) noexcept override {
		std::shared_lock lock(mutex_);
		return std::ranges::any_of(sinks_, [&](auto* sink) { return sink->onInventoryPageSnapshotConsistent(inventory, items, count); });
	}

	int32_t onInventoryCharmContainerActive(uint8_t page) noexcept override {
		std::shared_lock lock(mutex_);
		for (internal::GameEventSink* sink : sinks_) {
			if (const int32_t result = sink->onInventoryCharmContainerActive(page); result >= 0) {
				return result;
			}
		}
		return -1;
	}

	uint32_t onInventoryInactiveCharmTint() noexcept override {
		std::shared_lock lock(mutex_);
		for (internal::GameEventSink* sink : sinks_) {
			if (const uint32_t tint = sink->onInventoryInactiveCharmTint(); tint != kInactiveCharmTintDefault) {
				return tint;
			}
		}
		return kInactiveCharmTintDefault;
	}

	uint32_t onInventoryEvaluateItemPolicy(uint64_t page, void* item, uint32_t reason, uint32_t* outDecision) noexcept override {
		std::shared_lock lock(mutex_);
		for (internal::GameEventSink* sink : sinks_) {
			if (const uint32_t result = sink->onInventoryEvaluateItemPolicy(page, item, reason, outDecision); result != kInventoryResultUnavailable) {
				return result;
			}
		}
		return kInventoryResultUnavailable;
	}

	uint32_t onPanelClassifyGridWidget(void* grid, ol_grid_claim* out) noexcept override {
		std::shared_lock lock(mutex_);
		for (internal::GameEventSink* sink : sinks_) {
			if (const uint32_t result = sink->onPanelClassifyGridWidget(grid, out); result != kGridClassNative) {
				return result;
			}
		}
		if (out != nullptr) {
			*out = {};
		}
		return kGridClassNative;
	}

	uint32_t onPanelApplyPageGrid(void* grid, const ol_resolved_page* page) noexcept override {
		std::shared_lock lock(mutex_);
		for (internal::GameEventSink* sink : sinks_) {
			if (const uint32_t result = sink->onPanelApplyPageGrid(grid, page); result != kApplyPageGridUnavailable) {
				return result;
			}
		}
		return kApplyPageGridUnavailable;
	}

	bool onPanelGridAcceptsPage(void* grid, const ol_resolved_page* page) noexcept override {
		std::shared_lock lock(mutex_);
		return std::ranges::any_of(sinks_, [&](auto* sink) { return sink->onPanelGridAcceptsPage(grid, page); });
	}

	bool onPanelPlayerPageOpenWithStockInventory() noexcept override {
		std::shared_lock lock(mutex_);
		return std::ranges::any_of(sinks_, [&](auto* sink) { return sink->onPanelPlayerPageOpenWithStockInventory(); });
	}

	bool onSharedEventRunItemTooltipListeners(void* item, ol_item_tooltip_contribution_visitor_fn visitor, void* userData) noexcept override {
		std::shared_lock lock(mutex_);
		bool handled = false;
		for (internal::GameEventSink* sink : sinks_) {
			if (sink->onSharedEventRunItemTooltipListeners(item, visitor, userData)) {
				handled = true;
			}
		}
		return handled;
	}

	bool onPanelVisitChildLayouts(uint32_t stockPanel, bool controllerLayout, ol_panel_child_layout_visitor_fn visitor, void* visitorUserData) noexcept override {
		std::shared_lock lock(mutex_);
		bool handled = false;
		for (internal::GameEventSink* sink : sinks_) {
			if (sink->onPanelVisitChildLayouts(stockPanel, controllerLayout, visitor, visitorUserData)) {
				handled = true;
			}
		}
		return handled;
	}

	bool onPanelVisitControllerRoutes(bool clearDirty, ol_panel_controller_route_visitor_fn visitor, void* visitorUserData) noexcept override {
		std::shared_lock lock(mutex_);
		bool handled = false;
		for (internal::GameEventSink* sink : sinks_) {
			if (sink->onPanelVisitControllerRoutes(clearDirty, visitor, visitorUserData)) {
				handled = true;
			}
		}
		return handled;
	}

	bool onPanelSetControllerRouteActive(bool active) noexcept override {
		std::shared_lock lock(mutex_);
		bool handled = false;
		for (internal::GameEventSink* sink : sinks_) {
			if (sink->onPanelSetControllerRouteActive(active)) {
				handled = true;
			}
		}
		return handled;
	}

	uint32_t onKeybindEnumActions(ol_keybind_action_visitor_fn visitor, void* visitorUserData) noexcept override {
		std::shared_lock lock(mutex_);
		uint32_t total = 0u;
		for (internal::GameEventSink* sink : sinks_) {
			total += sink->onKeybindEnumActions(visitor, visitorUserData);
		}
		return total;
	}

	bool onKeybindAssign(int32_t actionId, int32_t slot, uint32_t encodedKey, const char** errOut) noexcept override {
		std::shared_lock lock(mutex_);
		for (internal::GameEventSink* sink : sinks_) {
			const char* err = nullptr;
			if (sink->onKeybindAssign(actionId, slot, encodedKey, &err)) {
				if (errOut != nullptr) {
					*errOut = nullptr;
				}
				return true;
			}
			if (err != nullptr) {
				if (errOut != nullptr) {
					*errOut = err;
				}
				return false;
			}
		}
		if (errOut != nullptr) {
			*errOut = nullptr;
		}
		return false;
	}

	bool onKeybindClear(int32_t actionId, int32_t slot) noexcept override {
		std::shared_lock lock(mutex_);
		return std::ranges::any_of(sinks_, [&](auto* sink) { return sink->onKeybindClear(actionId, slot); });
	}

	const char* onKeybindActionName(int32_t actionId) noexcept override {
		std::shared_lock lock(mutex_);
		for (internal::GameEventSink* sink : sinks_) {
			if (const char* name = sink->onKeybindActionName(actionId); name != nullptr) {
				return name;
			}
		}
		return nullptr;
	}

	const char* onKeybindKeyText(int32_t actionId, int32_t slot) noexcept override {
		std::shared_lock lock(mutex_);
		for (internal::GameEventSink* sink : sinks_) {
			if (const char* text = sink->onKeybindKeyText(actionId, slot); text != nullptr) {
				return text;
			}
		}
		return nullptr;
	}

	bool onKeybindIsBound(int32_t actionId, int32_t slot) noexcept override {
		std::shared_lock lock(mutex_);
		return std::ranges::any_of(sinks_, [&](auto* sink) { return sink->onKeybindIsBound(actionId, slot); });
	}

	void onKeybindPanelEvent(uint32_t eventKind, uint32_t arg) noexcept override {
		std::shared_lock lock(mutex_);
		for (internal::GameEventSink* sink : sinks_) {
			sink->onKeybindPanelEvent(eventKind, arg);
		}
	}

	bool onTcpEnvDeliverClientManifest() noexcept override {
		std::shared_lock lock(mutex_);
		return std::ranges::any_of(sinks_, [](auto* sink) { return sink->onTcpEnvDeliverClientManifest(); });
	}

	bool onTcpEnvClassifyOutgoing(const uint8_t* packet, uint32_t size, int32_t* outVerdict) noexcept override {
		std::shared_lock lock(mutex_);
		return std::ranges::any_of(sinks_, [&](auto* sink) { return sink->onTcpEnvClassifyOutgoing(packet, size, outVerdict); });
	}

	bool onTcpEnvAdmit(uint32_t clientId) noexcept override {
		std::shared_lock lock(mutex_);
		return std::ranges::any_of(sinks_, [&](auto* sink) { return sink->onTcpEnvAdmit(clientId); });
	}

	bool onTcpEnvIsAdmitted(uint32_t clientId) noexcept override {
		std::shared_lock lock(mutex_);
		return std::ranges::any_of(sinks_, [&](auto* sink) { return sink->onTcpEnvIsAdmitted(clientId); });
	}

	void onTcpEnvForgetClient(uint32_t clientId) noexcept override {
		std::shared_lock lock(mutex_);
		for (internal::GameEventSink* sink : sinks_) {
			sink->onTcpEnvForgetClient(clientId);
		}
	}

	void onTcpEnvReset() noexcept override {
		std::shared_lock lock(mutex_);
		for (internal::GameEventSink* sink : sinks_) {
			sink->onTcpEnvReset();
		}
	}

private:
	mutable std::shared_mutex       mutex_;
	std::vector<internal::GameEventSink*> sinks_;
};

}
