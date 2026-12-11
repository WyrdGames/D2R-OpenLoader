#pragma once

#include <openloader_internal/registry.h>

#include <algorithm>
#include <vector>

namespace openloader::core {

// Fans the game events out to the service families, in subscription order; the first to consume an event ends it.
class CoreEventHub final : public internal::GameEventSink {
public:
	// Subscribe and Unsubscribe only during attach or detach, when no host callback can run. False when already subscribed.
	bool Subscribe(internal::GameEventSink& sink) {
		if (std::ranges::find(sinks_, &sink) != sinks_.end()) {
			return false;
		}
		sinks_.push_back(&sink);
		return true;
	}

	void Unsubscribe(internal::GameEventSink& sink) noexcept { std::erase(sinks_, &sink); }

	void onOverlayFrame() noexcept override {
		for (internal::GameEventSink* sink : sinks_) {
			sink->onOverlayFrame();
		}
	}

	bool onKeyEvent(uint32_t virtualKey, bool down) noexcept override {
		return std::ranges::any_of(sinks_, [&](auto* sink) { return sink->onKeyEvent(virtualKey, down); });
	}

	bool onUiMessage(void* nativeMessage) noexcept override {
		return std::ranges::any_of(sinks_, [&](auto* sink) { return sink->onUiMessage(nativeMessage); });
	}

	bool onItemGridEvent(const ol_item_grid_event& event) noexcept override {
		return std::ranges::any_of(sinks_, [&](auto* sink) { return sink->onItemGridEvent(event); });
	}

	void onPluginPacket(uint32_t clientId, const uint8_t* packet, size_t size) noexcept override {
		for (internal::GameEventSink* sink : sinks_) {
			sink->onPluginPacket(clientId, packet, size);
		}
	}

private:
	std::vector<internal::GameEventSink*> sinks_;
};

}
