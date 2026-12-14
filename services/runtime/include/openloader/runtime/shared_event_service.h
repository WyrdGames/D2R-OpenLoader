#pragma once

#include <openloader/core/services.h>

#include <D2RLPlugin/shared_events.h>

#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::runtime {

// SharedEventService v1: item-tooltip and UI-message
// listeners in one vector under one mutex.
class SharedEventServiceProvider final : public core::ServiceProvider {
public:
	static constexpr uint32_t TooltipCapacity = 0x10000; // shared text buffer, including the null
	static constexpr size_t   MaxUiNameBytes  = 128;     // target and command need a null within this
	static constexpr size_t   MaxUiTextBytes  = 0x10000;

	SharedEventServiceProvider();
	~SharedEventServiceProvider() override;

	[[nodiscard]] D2RL::ServiceId Id() const noexcept override { return D2RL::ServiceId::SharedEvent; }
	[[nodiscard]] uint32_t Version() const noexcept override { return D2RL::SharedEventService::AbiVersion; }
	[[nodiscard]] const void* Table() const noexcept override;

	// PublishOwnerSharedEventListeners, QuiesceOwnerSharedEventListeners
	// FinalizeOwnerSharedEventListeners.
	bool PublishOwner(const core::OwnerKey& owner) noexcept override;
	void QuiesceOwner(const core::OwnerKey& owner) noexcept override;
	void FinalizeOwner(const core::OwnerKey& owner) noexcept override;

	struct Registration;
	enum class Kind : uint8_t { ItemTooltip = 0, UiMessage = 1 };

	// RegisterSharedEventListener, UnregisterSharedEventListener.
	D2RL::SharedEvents::Result Register(const D2RL::PluginContext* context, std::shared_ptr<Registration> registration,
	                                    D2RL::SharedEvents::ListenerHandle* handle) noexcept;
	D2RL::SharedEvents::Result Unregister(const D2RL::PluginContext* context, Kind kind,
	                                      D2RL::SharedEvents::ListenerHandle handle) noexcept;

	// One listener's text for the hovered item, with its placement.
	struct TooltipContribution {
		D2RL::SharedEvents::ItemTooltipRegion   region   = D2RL::SharedEvents::ItemTooltipRegion::Description;
		D2RL::SharedEvents::ItemTooltipPosition position = D2RL::SharedEvents::ItemTooltipPosition::Top;
		D2RL::SharedEvents::ItemTooltipAnchor   anchor   = D2RL::SharedEvents::ItemTooltipAnchor::None;
		D2RL::SharedEvents::ItemTooltipFallback fallback = D2RL::SharedEvents::ItemTooltipFallback::Omit;
		int32_t     slot     = 0;
		int32_t     priority = 0;
		uint64_t    order    = 0;
		std::string text; // item text starts with the neutral-white color code; footer text does not
	};

	// Item tooltip: runs the tooltip listeners
	// in priority order and returns their contributions sorted for layout
	// (slot ascending, priority descending, registration order ascending).
	std::vector<TooltipContribution> DispatchItemTooltip(const void* item) noexcept;

	// UI message. True when a listener
	// consumed the message; the game's own handler is then skipped.
	bool DispatchUiMessage(const char* target, const char* command, const char* text, uint64_t targetHash, uint64_t commandHash,
	                       D2RL::SharedEvents::CharacterHardcoreMode hardcoreMode) noexcept;

	[[nodiscard]] size_t RegistrationCount() const;

private:
	std::vector<std::shared_ptr<Registration>> Snapshot(Kind kind) const;
	bool Enter(const std::shared_ptr<Registration>& registration) noexcept;
	void Leave(const std::shared_ptr<Registration>& registration) noexcept;

	mutable std::mutex                          mutex_;
	std::vector<std::shared_ptr<Registration>> registrations_;
	uint64_t                                    nextHandle_ = 1;
	uint64_t                                    nextOrder_  = 1;
};

namespace shared_events {

// The 4-byte prefix that starts each item-text tooltip contribution in neutral white
// (D2R color code "ÿc0", UTF-8).
inline constexpr std::string_view NeutralWhite = "\xC3\xBF" "c0";

// 64-bit FNV-1a over the bytes, case-sensitive. The game computes the UI
// message target and command hashes this way.
[[nodiscard]] constexpr uint64_t Fnv1a64(std::string_view text) noexcept {
	uint64_t hash = 0xcbf29ce484222325ULL;
	for (const char c : text) {
		hash ^= static_cast<uint8_t>(c);
		hash *= 0x100000001b3ULL;
	}
	return hash;
}

// Where a contribution goes when the native anchor line is missing:
// AboveAnchor/BelowAnchor fall back to the region top or bottom, or are
// omitted. Returns false when the contribution is omitted.
[[nodiscard]] bool ResolvePlacement(const SharedEventServiceProvider::TooltipContribution& contribution, bool anchorPresent,
                                    D2RL::SharedEvents::ItemTooltipPosition& resolved) noexcept;

}

}
