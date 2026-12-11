#pragma once

#include <openloader/core/services.h>

#include <D2RLPlugin/context.h>
#include <D2RLPlugin/inventory.h>

#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace openloader::gamedata {

class GameDataServices;

// Game access for the Inventory service. Native units and inventories are
// opaque pointers; the provider never dereferences them.
class InventoryGame {
public:
	// One shared-stash tab listed for a player.
	struct StashTab {
		uint32_t unitId = 0;          // tab node +0: unit id of the tab's player-type body
		uint32_t page   = UINT32_MAX; // zero-based tab number, UINT32_MAX for a tab the game hides
	};

	virtual ~InventoryGame() = default;

	// (unit): the unit's inventory, null when none or when its
	// +0 magic is not.
	[[nodiscard]] virtual void* UnitInventory(void* unit) noexcept = 0;
	// Inventory: first stored item.
	[[nodiscard]] virtual void* FirstItem(void* inventory) noexcept = 0;
	// [item]: next stored item.
	[[nodiscard]] virtual void* NextItem(void* item) noexcept = 0;
	// Unit +0 == 4 (item) with item data at.
	[[nodiscard]] virtual bool IsItemUnit(void* unit) noexcept = 0;
	// (inventory): the cursor item, or null.
	[[nodiscard]] virtual void* CursorItem(void* inventory) noexcept = 0;
	// (inventory, bodyLocation): the equipped item, or null.
	[[nodiscard]] virtual void* EquippedItem(void* inventory, int32_t bodyLocation) noexcept = 0;
	// The container derive from the item mode,
	// the location record and the shared-stash state check.
	[[nodiscard]] virtual D2RL::Items::ItemContainer ItemContainer(void* item) noexcept = 0;
	// Every ItemInfo field reads from the item except handle,
	// which the provider mints. False when item is not an item unit.
	[[nodiscard]] virtual bool ReadItemInfo(void* item, uint32_t sharedStashPage, D2RL::Items::ItemInfo& info) noexcept = 0;
	// The player's shared-stash tab list ( on the
	// player inventory, visible tabs). Non-success results end
	// the enumeration with that result. resolves each tab body by
	// unit id and keeps it only when HasSharedStashState holds.
	[[nodiscard]] virtual D2RL::Inventory::Result SharedStashTabs(void* player, std::vector<StashTab>& tabs) noexcept = 0;
	// (unit, 0xba) != 0: the unit carries the sharedstash state.
	[[nodiscard]] virtual bool HasSharedStashState(void* unit) noexcept = 0;

	// ItemTypes bank of (3) records, count).
	// Empty when the data tables or the records are missing.
	[[nodiscard]] virtual std::optional<uint32_t> ItemTypeCount() noexcept = 0;
	// Record (stride 0xe8) +0: the zero-padded four-byte code.
	[[nodiscard]] virtual D2RL::Inventory::ItemTypeFourCC ItemTypeCode(uint32_t row) noexcept = 0;
	// (item, row) != 0.
	[[nodiscard]] virtual bool ItemIsType(void* item, uint32_t row) noexcept = 0;
	// precondition: unit +0 == 4 and byte in 1..3.
	[[nodiscard]] virtual bool IsPolicyItem(void* item) noexcept = 0;

	// (handle, 0, kind, x, y): the local-player page move.
	[[nodiscard]] virtual D2RL::Inventory::Result ExecuteLocalMove(uint64_t page, D2RL::Inventory::LocalPlayerPageMoveKind kind,
	                                                               uint32_t x, uint32_t y) noexcept = 0;
	[[nodiscard]] virtual D2RL::Inventory::Result ExecuteMovePageToStock(uint64_t, int32_t, int32_t) noexcept {
		return D2RL::Inventory::Result::Unsupported;
	}
	[[nodiscard]] virtual D2RL::Inventory::Result ExecuteMoveStockToPage(uint64_t, int32_t, int32_t) noexcept {
		return D2RL::Inventory::Result::Unsupported;
	}

	// (inlined): the local player of the client
	// global behind, with no thread gate. Its session
	// must be set, idx = at most 7, id = not
	// negative, and (idx) a player unit with that id; else null.
	[[nodiscard]] virtual void* PageLocalPlayer() noexcept = 0;
	// (use, player, null): whether the player's native custom grid
	// (inventory grid 8) accepts a width x height page. 0 accepts, 2 rejects
	// (size mismatch, unit flag bit 0x10 or state 0xd1), 3 for a missing
	// or foreign unit or inventory.
	[[nodiscard]] virtual D2RL::Inventory::Result CheckCustomGrid(void* player, uint32_t width, uint32_t height) noexcept = 0;
	[[nodiscard]] virtual bool ReadSavedItemPlacement(void* item, uint8_t& page, uint32_t& x, uint32_t& y, uint8_t& width,
	                                                  uint8_t& height) noexcept = 0;
	[[nodiscard]] virtual bool PlaceSavedCustomPageItem(void* inventory, void* item, uint32_t pageWidth, uint32_t pageHeight, uint32_t x,
	                                                    uint32_t y, uint8_t itemWidth, uint8_t itemHeight) noexcept = 0;
	[[nodiscard]] virtual bool PageCellOf(void*, uint32_t, uint32_t, int32_t& outX, int32_t& outY) noexcept {
		outX = 0;
		outY = 0;
		return false;
	}
	[[nodiscard]] virtual bool PageSnapshot(void*, uint32_t, uint32_t, void**, uint32_t, uint32_t& outCount) noexcept {
		outCount = 0;
		return false;
	}
	[[nodiscard]] virtual bool PageSnapshotConsistent(void*, void* const*, uint32_t) noexcept { return false; }
};

// The Inventory service (id 5). Reference table (slot list), one player
// page registration (mutex) and its
// custom-page backend (mutex).
class InventoryProvider final : public core::ServiceProvider {
public:
	using Result = D2RL::Inventory::Result;

	// Snapshot returned by AcquirePageUse.
	struct PageUse {
		uint64_t handle   = 0;
		uint64_t revision = 0;
		uint32_t width    = 0;
		uint32_t height   = 0;
	};

	explicit InventoryProvider(GameDataServices& services) noexcept;
	~InventoryProvider() override;

	[[nodiscard]] D2RL::ServiceId Id() const noexcept override { return D2RL::ServiceId::Inventory; }
	[[nodiscard]] uint32_t Version() const noexcept override { return 1; }
	[[nodiscard]] const void* Table() const noexcept override;

	bool PublishOwner(const core::OwnerKey& owner) noexcept override;
	void QuiesceOwner(const core::OwnerKey& owner) noexcept override;
	void FinalizeOwner(const core::OwnerKey& owner) noexcept override;

	// Plugin-facing functions, in table order.
	Result RegisterPlayerPage(const D2RL::PluginContext* context, const D2RL::Inventory::PlayerPageRegistration* registration,
	                          D2RL::Inventory::PageRegistrationHandle* handle) noexcept;
	Result UnregisterPlayerPage(const D2RL::PluginContext* context, D2RL::Inventory::PageRegistrationHandle handle) noexcept;
	Result GetRegistrationInfo(const D2RL::PluginContext* context, D2RL::Inventory::PageRegistrationHandle handle,
	                           D2RL::Inventory::PageRegistrationInfo* info) noexcept;
	Result ConfigurePlayerPage(const D2RL::PluginContext* context, D2RL::Inventory::PageRegistrationHandle handle,
	                           const D2RL::Inventory::PlayerPageConfiguration* configuration) noexcept;
	Result GetPlayerPageConfigurationInfo(const D2RL::PluginContext* context, D2RL::Inventory::PageRegistrationHandle handle,
	                                      D2RL::Inventory::PlayerPageConfigurationInfo* info) noexcept;
	Result ExecuteLocalPlayerMove(const D2RL::PluginContext* context, D2RL::Inventory::PageRegistrationHandle handle,
	                              const D2RL::Inventory::LocalPlayerPageMoveRequest* request) noexcept;
	Result IsItemTypeCodeKnown(const D2RL::PluginContext* context, D2RL::Inventory::ItemTypeFourCC itemType, bool* known) noexcept;
	Result ConfigurePlayerPageItemPolicy(const D2RL::PluginContext* context, const D2RL::Inventory::PlayerPageItemPolicy* policy) noexcept;
	Result ConfigurePlayerPageCharmPolicy(const D2RL::PluginContext*                           context,
	                                      const D2RL::Inventory::PlayerPageCharmPolicyConfiguration* configuration) noexcept;
	Result GetLocalPlayer(const D2RL::PluginContext* context, D2RL::PlayerHandle* player) noexcept;
	Result GetCursorItem(const D2RL::PluginContext* context, D2RL::PlayerHandle player, D2RL::ItemHandle* item) noexcept;
	Result GetEquippedItem(const D2RL::PluginContext* context, D2RL::PlayerHandle player, int32_t bodyLocation,
	                       D2RL::ItemHandle* item) noexcept;
	Result ForEachInventoryItem(const D2RL::PluginContext* context, D2RL::PlayerHandle player, const D2RL::Inventory::ItemFilter* filter,
	                            D2RL::Inventory::ItemCallback callback, void* userData) noexcept;

	// Game-hook paths.
	// Runs the page's item policy for a native item.
	Result EvaluateItemPolicy(uint64_t page, void* item, D2RL::Inventory::ItemPlacementReason reason,
	                          D2RL::Inventory::ItemPolicyDecision* decision) noexcept;
	// Whether charms in the container byte activate their bonuses.
	[[nodiscard]] bool CharmContainerActive(uint8_t container) const noexcept;
	// The configured inactive-charm tint, 0 when none.
	[[nodiscard]] uint32_t InactiveCharmTint() const noexcept;

	// Player page lookups for the Panel service.
	// A player page resolved by: the local player unit and the
	// configured size (the 16-byte record applies).
	struct ResolvedPage {
		void*    player = nullptr;
		uint32_t width  = 0;
		uint32_t height = 0;
	};
	// Success when the page is the owner's staged page;
	// InvalidArgument for page 0, NotFound, OwnerMismatch or Busy otherwise.
	[[nodiscard]] Result CheckPageOwner(const core::OwnerKey& owner, uint64_t page) noexcept;
	// The owner's active page through. NotFound,
	// OwnerMismatch, Busy (not active), Unavailable (no valid page use or
	// player), Unsupported (size or native grid mismatch) or Success.
	[[nodiscard]] Result ResolvePage(const core::OwnerKey& owner, uint64_t page, ResolvedPage& out) noexcept;
	[[nodiscard]] Result ResolvePageByOwnerToken(uint64_t ownerToken, uint64_t page, ResolvedPage& out) noexcept;
	[[nodiscard]] Result LocalPageMove(uint64_t ownerToken, uint64_t page, D2RL::Inventory::LocalPlayerPageMoveKind kind, uint32_t x,
	                                   uint32_t y) noexcept;
	[[nodiscard]] Result MovePageToStock(uint64_t ownerToken, uint64_t page, int32_t x, int32_t y) noexcept;
	[[nodiscard]] Result MoveStockToPage(uint64_t ownerToken, uint64_t page, int32_t x, int32_t y) noexcept;
	[[nodiscard]] bool   CheckInventoryPage(void* owner) noexcept;

	// Custom-page backend.
	// A use of the configured active page, or all zeros.
	[[nodiscard]] PageUse AcquirePageUse() noexcept;
	// Ends a use; a zero use or another page's use is ignored.
	void ReleasePageUse(const PageUse& use) noexcept;
	// The use still names the active configured page.
	[[nodiscard]] bool PageUseValid(const PageUse& use) noexcept;
	[[nodiscard]] bool PageCellOf(void* item, const PageUse& use, int32_t& outX, int32_t& outY) noexcept;
	[[nodiscard]] bool PageSnapshot(void* inventory, const PageUse& use, void** outItems, uint32_t capacity, uint32_t& outCount) noexcept;
	[[nodiscard]] bool PageSnapshotConsistent(void* inventory, void* const* items, uint32_t count) noexcept;
	// The native grid dimensions; marks the grid as used.
	[[nodiscard]] bool NativeGridDimensions(uint32_t& width, uint32_t& height) noexcept;
	// Moves the configuration to Faulted.
	Result FaultPage(uint64_t handle) noexcept;
	[[nodiscard]] void* SavedPageLoadBegin(void* game, void* player) noexcept;
	[[nodiscard]] int32_t SavedPagePlace(void* token, void* game, void* player, void** item, void** parentSlot) noexcept;
	[[nodiscard]] bool SavedPageLoadEnd(void* token, bool loadSucceeded) noexcept;

	[[nodiscard]] static constexpr uint32_t CompatInactiveCharmTint(uint32_t sdkTint) noexcept {
		return sdkTint >= 1u && sdkTint <= 5u ? sdkTint - 1u : 3u;
	}
	[[nodiscard]] static constexpr D2RL::Inventory::LocalPlayerPageMoveKind FromCompatMoveKind(uint32_t compatKind) noexcept {
		if (compatKind == 0u) {
			return D2RL::Inventory::LocalPlayerPageMoveKind::PageToCursor;
		}
		if (compatKind == 1u) {
			return D2RL::Inventory::LocalPlayerPageMoveKind::CursorToPage;
		}
		return D2RL::Inventory::LocalPlayerPageMoveKind::Unknown;
	}
	[[nodiscard]] static constexpr D2RL::Inventory::ItemPlacementReason FromCompatPolicyReason(uint32_t compatReason) noexcept {
		if (compatReason == 0u) {
			return D2RL::Inventory::ItemPlacementReason::LocalMove;
		}
		if (compatReason == 1u) {
			return D2RL::Inventory::ItemPlacementReason::SavedItemRestore;
		}
		return D2RL::Inventory::ItemPlacementReason::Unknown;
	}
	[[nodiscard]] static constexpr uint32_t ToCompatPolicyDecision(D2RL::Inventory::ItemPolicyDecision decision) noexcept {
		return decision == D2RL::Inventory::ItemPolicyDecision::Allow ? 0u : 1u;
	}

private:
	struct Registration {
		bool                                  registered = false;
		core::OwnerKey                        owner;
		core::OwnerState                      ownerState = core::OwnerState::Loading;
		uint64_t                              handle     = 0;
		D2RL::LoadScope                       loadScope {};
		uint32_t                              infoFlags  = 0;
		D2RL::Inventory::PageRegistrationState state = D2RL::Inventory::PageRegistrationState::Unknown;
		std::string                           pluginId;
		std::string                           logicalId;
		D2RL::Inventory::ItemPolicyCallback   policy   = nullptr;
		void*                                 userData = nullptr;
		uint32_t                              charmPolicy = 1;
		uint32_t                              charmTint   = 0;
	};
	struct Backend {
		uint64_t handle      = 0;
		uint64_t revision    = 0;
		uint32_t width       = 0;
		uint32_t height      = 0;
		uint32_t config      = 0; //PageConfigurationState
		uint32_t reserved    = 0;
		uint8_t  reg         = 0; //0 none, 1 staged, 2 active, 3 closing
		uint32_t uses        = 0;
		bool     nativeUsed  = false;
	};

	// Result of against the handle registry and units.
	Result ResolvePlayer(const core::OwnerKey& owner, D2RL::PlayerHandle handle, void*& unit) noexcept;
	// The shared thread gate: UI thread, or game thread inside a scheduled callback.
	[[nodiscard]] bool ReadThreadAllowed() const noexcept;
	// Returns OwnerMismatch / NotFound against the registration (lock held).
	[[nodiscard]] Result CheckRegistrationLocked(const core::OwnerKey& owner, uint64_t handle) const noexcept;
	[[nodiscard]] Result CheckActiveOwnerTokenLocked(uint64_t ownerToken, uint64_t handle) const noexcept;
	[[nodiscard]] Result ResolveActivePage(uint64_t page, ResolvedPage& out) noexcept;

	// Backend functions; callers hold backendMutex_.
	bool   BackendCreateLocked(uint64_t handle) noexcept;
	bool   BackendActivateLocked(uint64_t handle) noexcept;
	Result BackendConfigureLocked(uint64_t handle, uint32_t width, uint32_t height) noexcept;
	Result BackendRemoveLocked(uint64_t handle) noexcept;

	struct EnumState;
	Result VisitItem(EnumState& state, void* item, uint32_t sharedStashPage) noexcept;
	Result WalkInventory(EnumState& state, void* inventory, uint32_t sharedStashPage) noexcept;

	GameDataServices&       services_;
	mutable std::mutex      mutex_;
	Registration            registration_;
	uint64_t                handleCounter_ = 0;
	mutable std::mutex      backendMutex_;
	std::condition_variable backendIdle_;
	Backend                 backend_;
};

}
