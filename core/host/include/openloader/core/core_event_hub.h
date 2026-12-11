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

private:
	mutable std::shared_mutex       mutex_;
	std::vector<internal::GameEventSink*> sinks_;
};

}
