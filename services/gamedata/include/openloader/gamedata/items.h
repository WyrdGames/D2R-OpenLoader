#pragma once

#include <openloader/core/owners.h>
#include <openloader/core/services.h>

#include <D2RLPlugin/item.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <type_traits>
#include <utility>
#include <vector>

namespace openloader::gamedata {

class GameDataServices;

// Opaque: the vendored SDK headers this library builds against do not define these.
struct ItemDetails;
struct ItemStatValue;
struct ItemPreviewSpec;

using GetItemDetailsFn = D2RL::Items::Result(__cdecl*)(const D2RL::PluginContext* context, D2RL::ItemHandle item,
                                                       ItemDetails* details, ItemStatValue* stats, uint32_t capacity) noexcept;
using GetItemTooltipFn = D2RL::Items::Result(__cdecl*)(const D2RL::PluginContext* context, D2RL::ItemHandle item,
                                                       char* output, uint32_t outputSize, uint32_t* requiredSize) noexcept;
using GetItemPreviewTooltipFn = D2RL::Items::Result(__cdecl*)(const D2RL::PluginContext* context, const ItemPreviewSpec* spec,
                                                              char* output, uint32_t outputSize, uint32_t* requiredSize) noexcept;

// The ABI 1 Item service table, extended past the D2RL::ItemService prefix (SDK 0.4.0/0.5.0 layout).
struct ItemServiceV050 {
	uint32_t                                      serviceSize;
	uint32_t                                      serviceVersion;
	D2RL::Items::GetItemInfoFn                    getItemInfo;
	D2RL::Items::CreateItemFn                     createItem;
	D2RL::Items::EditItemFn                       editItem;
	D2RL::Items::DestroyItemFn                    destroyItem;
	D2RL::Items::ExecuteTransactionFn             executeTransaction;
	D2RL::Items::EditNativeItemFn                 editNativeItem;
	D2RL::Items::ExecuteExistingItemTransactionFn executeExistingItemTransaction;
	D2RL::Items::SplitStackFn                     splitStack;
	uint64_t                                      capabilities;
	D2RL::Items::AugmentItemAffixFn               augmentItemAffix;
	GetItemDetailsFn                              getItemDetails;
	GetItemTooltipFn                              getItemTooltip;
	GetItemPreviewTooltipFn                       getItemPreviewTooltip;
};

static_assert(std::is_standard_layout_v<ItemServiceV050> && std::is_trivially_copyable_v<ItemServiceV050>);
static_assert(sizeof(ItemServiceV050) == 0x70);
static_assert(offsetof(ItemServiceV050, serviceSize) == offsetof(D2RL::ItemService, serviceSize));
static_assert(offsetof(ItemServiceV050, serviceVersion) == offsetof(D2RL::ItemService, serviceVersion));
static_assert(offsetof(ItemServiceV050, getItemInfo) == 0x08 && offsetof(D2RL::ItemService, getItemInfo) == 0x08);
static_assert(offsetof(ItemServiceV050, createItem) == 0x10 && offsetof(D2RL::ItemService, createItem) == 0x10);
static_assert(offsetof(ItemServiceV050, editItem) == 0x18 && offsetof(D2RL::ItemService, editItem) == 0x18);
static_assert(offsetof(ItemServiceV050, destroyItem) == 0x20 && offsetof(D2RL::ItemService, destroyItem) == 0x20);
static_assert(offsetof(ItemServiceV050, executeTransaction) == 0x28 && offsetof(D2RL::ItemService, executeTransaction) == 0x28);
static_assert(offsetof(ItemServiceV050, editNativeItem) == 0x30 && offsetof(D2RL::ItemService, editNativeItem) == 0x30);
static_assert(offsetof(ItemServiceV050, executeExistingItemTransaction) == 0x38
              && offsetof(D2RL::ItemService, executeExistingItemTransaction) == 0x38);
static_assert(offsetof(ItemServiceV050, splitStack) == 0x40 && offsetof(D2RL::ItemService, splitStack) == 0x40);
static_assert(offsetof(ItemServiceV050, capabilities) == 0x48 && offsetof(D2RL::ItemService, capabilities) == 0x48);
static_assert(offsetof(ItemServiceV050, augmentItemAffix) == 0x50 && offsetof(D2RL::ItemService, augmentItemAffix) == 0x50);
static_assert(offsetof(ItemServiceV050, getItemDetails) == 0x58);
static_assert(offsetof(ItemServiceV050, getItemTooltip) == 0x60);
static_assert(offsetof(ItemServiceV050, getItemPreviewTooltip) == 0x68);

// The four native pointers every Item mutation works on (the item
// session: game, client, player unit, player inventory).
struct ItemSession {
	void* game      = nullptr;
	void* client    = nullptr;
	void* player    = nullptr;
	void* inventory = nullptr;
};

// The 16-byte location record of: +0 kind (item mode: 0 stored,
// 1 equipped, 2 belt, 3 ground, 4 cursor, 6 socketed), +4 page, +8 x, y,
// body/cell byte.
struct ItemLocation {
	int32_t  kind  = 0;
	uint8_t  page  = 0;
	uint16_t x     = 0;
	uint16_t y     = 0;
	uint8_t  extra = 0;
};

inline constexpr int32_t LocationStored = 0;
inline constexpr int32_t LocationGround = 3;
inline constexpr int32_t LocationCursor = 4;

// Native item flags and stats the service touches.
inline constexpr uint32_t ItemFlagIdentified = 0x10;
inline constexpr uint32_t ItemFlagSocketed   = 0x800;
inline constexpr uint32_t ItemFlagMoveMark   = 0x4000;
inline constexpr uint32_t ItemFlagEthereal   = 0x400000;
inline constexpr uint32_t StatGold           = 0x0e;
inline constexpr uint32_t StatQuantity       = 0x46;
inline constexpr uint32_t StatDurability     = 0x48;
inline constexpr uint32_t StatSockets        = 0xc2;

// Inventory grid pages ( page argument).
inline constexpr uint8_t PageInventory  = 0;
inline constexpr uint8_t PageCube       = 3;
inline constexpr uint8_t PageStash      = 4;
inline constexpr uint8_t PageCustom     = 6;
inline constexpr int32_t CustomPageGrid = INT32_MIN;

// The native item-creation block built by for.
struct NativeItemCreate {
	void*    source      = nullptr; // player unit
	void*    game        = nullptr;
	uint32_t itemLevel   = 0;
	uint32_t classId     = 0;       // items.txt row
	uint32_t spawnType   = 4;       // 3 ground, 4 otherwise
	uint32_t x           = 0;       // ground only
	uint32_t y           = 0;       // ground only
	void*    room        = nullptr; // ground only
	uint32_t force       = 0;
	uint32_t quality     = 0;
	uint32_t recordId    = 0;       // set/unique row, 0 when random
	uint32_t itemFlags   = 0;       // 0x10 when identified
	uint32_t seed        = 0;       // generation seed
	uint32_t itemSeed    = 0;
	uint32_t quantity    = 0;       // 0 = native default
	uint32_t prefixes[3] = {};      // table-local prefix ids
	uint32_t suffixes[3] = {};      // combined suffix ids
	uint32_t flags2      = 10;      // 10 normal, 12 ethereal
};

// The Properties/SetItems/UniqueItems/MagicAffix sizes and
// validate against (data tables of).
struct ItemTableInfo {
	uint64_t propertyRows = 0;
	uint64_t setRows      = 0;
	uint64_t uniqueRows   = 0;
	uint64_t affixRows    = 0;     // combined MagicSuffix/MagicPrefix/AutoMagic rows
	bool     affixLayout  = false; // == base, prefix and automagic starts ordered
	uint32_t suffixRows   = 0;     // combined ids 1..suffixRows are suffixes
	uint32_t prefixRows   = 0;     // then prefixRows prefixes
};

// A custom page snapshot.
struct CustomPageView {
	uint64_t handle = 0;
	bool     valid  = false;
	uint32_t width  = 0;
	uint32_t height = 0;
};

// Prefix and suffix ids of an item.
struct AffixSet {
	uint32_t prefixes[3]  = {};
	uint32_t suffixes[3]  = {};
	uint32_t prefixCount  = 0;
	uint32_t suffixCount  = 0;
	friend bool operator==(const AffixSet&, const AffixSet&) = default;
};

// Fields compares between an item and its temporary copy.
struct ItemCloneKey {
	bool     detached  = false; // copy == 0
	uint32_t classId   = 0;
	uint8_t  selector  = 0;
	uint32_t itemLevel = 0;
	uint16_t version   = 0;
	uint32_t quality   = 0;
	uint32_t seedLow   = 0;
	uint32_t seedHigh  = 0;
};

struct AffixLimits {
	uint32_t prefixes = 0;
	uint32_t suffixes = 0;
	uint32_t total    = 0;
};

struct AppliedAffix {
	D2RL::Items::AffixKind kind = D2RL::Items::AffixKind::Either;
	uint32_t               id   = 0;
	uint32_t               slot = 0;
	friend bool operator==(const AppliedAffix&, const AppliedAffix&) = default;
};

// Sorted {stat key, summed value} pairs of the magic stat lists.
using StatSnapshot = std::vector<std::pair<uint64_t, int64_t>>;

// Game access for the Item service. One method per native step the
// service takes. The service code drives them in the reference order.
class ItemGame {
public:
	virtual ~ItemGame() = default;

	[[nodiscard]] virtual uint64_t Capabilities() const noexcept {
		return D2RL::Items::ItemServiceCapabilityBit(D2RL::Items::ItemServiceCapability::SharedStashWrite) |
		       D2RL::Items::ItemServiceCapabilityBit(D2RL::Items::ItemServiceCapability::AffixAugment);
	}

	// Session.
	// is 1 (local) or 3 (TCP/IP host).
	[[nodiscard]] virtual bool Authoritative() noexcept = 0;
	// (player) == game, (player) is the player's
	// inventory, (player) is a client of this game and player.
	[[nodiscard]] virtual bool BindSession(void* game, void* player, ItemSession& session) noexcept = 0;

	// Reads.
	// without the handle: every ItemInfo field from the native
	// item. sharedStashPage is reported only for shared-stash items. False
	// when item is not an item unit with item data.
	[[nodiscard]] virtual bool ReadItemInfo(void* item, uint32_t sharedStashPage, D2RL::Items::ItemInfo& info) noexcept = 0;
	// [] when (owner, 0xba) marks a shared-stash tab body, else null.
	[[nodiscard]] virtual void* SharedStashOwner(void* item) noexcept = 0;
	// The normal shared-stash tab number of stashOwner for player (Result code).
	[[nodiscard]] virtual uint32_t SharedStashPageOf(void* player, void* stashOwner, uint32_t& page) noexcept = 0;
	// with requireWritable: the stash unit and inventory of tab page (Result code).
	[[nodiscard]] virtual uint32_t ResolveSharedStashPage(void* player, uint32_t page, void*& unit, void*& inventory) noexcept = 0;
	// The ItemContainer an item is in.
	[[nodiscard]] virtual D2RL::Items::ItemContainer Container(void* item) noexcept = 0;
	[[nodiscard]] virtual ItemLocation Location(void* item) noexcept = 0;
	[[nodiscard]] virtual void* OwnerInventory(void* item) noexcept = 0;
	[[nodiscard]] virtual void* InventoryOwner(void* inventory) noexcept = 0;       // inventory
	[[nodiscard]] virtual int32_t Mode(void* item) noexcept = 0;
	[[nodiscard]] virtual bool HasItemData(void* item) noexcept = 0;                // != null
	[[nodiscard]] virtual uint32_t UnitId(void* unit) noexcept = 0;
	[[nodiscard]] virtual bool IsGold(void* item) noexcept = 0;                     // (item, 4)
	[[nodiscard]] virtual int64_t Stat(void* unit, uint32_t stat) noexcept = 0;     // (unit, stat, 0)
	[[nodiscard]] virtual int32_t MaxStack(void* item) noexcept = 0;
	[[nodiscard]] virtual int32_t MaxDurability(void* item) noexcept = 0;
	[[nodiscard]] virtual uint32_t MaxSockets(void* item) noexcept = 0;
	[[nodiscard]] virtual bool HasFlag(void* item, uint32_t flag) noexcept = 0;
	[[nodiscard]] virtual uint32_t FlagWord(void* item) noexcept = 0;
	[[nodiscard]] virtual uint8_t PageByte(void* item) noexcept = 0;
	[[nodiscard]] virtual uint32_t Quality(void* item) noexcept = 0;
	[[nodiscard]] virtual uint32_t DataQuality(void* item) noexcept = 0;
	[[nodiscard]] virtual uint32_t ItemLevel(void* item) noexcept = 0;
	[[nodiscard]] virtual uint32_t QualityRecord(void* item) noexcept = 0;
	[[nodiscard]] virtual uint32_t Prefix(void* item, uint32_t index) noexcept = 0;
	[[nodiscard]] virtual uint32_t Suffix(void* item, uint32_t index) noexcept = 0;
	[[nodiscard]] virtual uint32_t GenerationSeed(void* item) noexcept = 0;
	[[nodiscard]] virtual uint32_t ItemSeed(void* item) noexcept = 0;
	[[nodiscard]] virtual uint32_t SocketedCount(void* item) noexcept = 0;
	[[nodiscard]] virtual bool ItemSize(void* item, uint8_t& width, uint8_t& height) noexcept = 0;
	[[nodiscard]] virtual uint32_t ItemType(void* item) noexcept = 0;               // (0x3a jewel)

	// Inventory.
	// inventory or (inventory).
	[[nodiscard]] virtual void* CursorItem(void* inventory) noexcept = 0;
	virtual void SetCursorItem(void* inventory, void* item) noexcept = 0;
	[[nodiscard]] virtual bool RemoveFromInventory(void* item) noexcept = 0;        // == 1
	virtual void SetMode(void* item, int32_t mode) noexcept = 0;                    //Writes, sets bit 0
	virtual void SetBodyLocation(void* item, uint8_t value) noexcept = 0;
	virtual void SetInventoryPage(void* item, uint8_t page) noexcept = 0;
	virtual void SetPageByte(void* item, uint8_t value) noexcept = 0;
	// (inventory, item, x, y, grid, 0, page) == 1.
	[[nodiscard]] virtual bool PlaceInGrid(void* inventory, void* item, uint32_t x, uint32_t y, int32_t grid, uint8_t page) noexcept = 0;
	// (owner, page, != 1); negative when none.
	[[nodiscard]] virtual int32_t GridIndex(void* owner, uint8_t page) noexcept = 0;
	// Grid, 0, record): record bytes 0 and 1.
	virtual void GridSize(void* owner, int32_t grid, uint32_t& width, uint32_t& height) noexcept = 0;
	// The w x h rectangle at (x, y) of a gw x gh page is inside the page and empty.
	[[nodiscard]] virtual bool CellsFree(void* inventory, uint8_t page, uint32_t gw, uint32_t gh, uint32_t x, uint32_t y,
	                                     uint32_t w, uint32_t h) noexcept = 0;
	// cell copy: the occupant of every cell (row-major, width*height)
	// of a page, built from the item list for shared-stash pages (Result code).
	[[nodiscard]] virtual uint32_t GridModel(void* inventory, uint8_t page, uint32_t width, uint32_t height,
	                                         std::vector<void*>& cells) noexcept = 0;
	// The current custom page (Inventory service state).
	[[nodiscard]] virtual CustomPageView CurrentCustomPage() noexcept = 0;
	// Ask the custom page's plugin whether item may enter (Result code, verdict 1 accepts).
	[[nodiscard]] virtual uint32_t CustomPagePolicy(uint64_t handle, void* item, uint32_t& verdict) noexcept = 0;

	// Mutation.
	virtual void SetStat(void* unit, uint32_t stat, int64_t value) noexcept = 0;   // (unit, stat, value, 0)
	virtual void SetFlag(void* item, uint32_t flag, bool on) noexcept = 0;
	virtual void SetFlagWord(void* item, uint32_t flags) noexcept = 0;
	virtual void MakeEthereal(void* item) noexcept = 0;
	virtual void SetSockets(void* item, uint32_t count) noexcept = 0;
	virtual void SetItemLevel(void* item, uint32_t level) noexcept = 0;
	virtual void FreeItem(void* game, void* item) noexcept = 0;
	virtual void RemoveGroundItem(void* game, void* item) noexcept = 0;
	virtual void MarkInventoryChanged(void* unit) noexcept = 0;                      // (unit, 1)
	virtual void SyncPlayer(void* game, void* player) noexcept = 0;                  // (game, player, 0)
	// (game, unit, item, action, a5, a6, page, extra, xy).
	virtual void SendItemAction(void* game, void* unit, void* item, uint32_t action, uint32_t a5, uint32_t a6, uint8_t page,
	                            uint8_t extra, uint32_t xy) noexcept = 0;
	virtual void SendItemStat(void* item, void* client, uint32_t stat, int64_t value) noexcept = 0; // (item, client, 1, stat, value, 0)
	virtual void SendCursorCleared(void* client, void* player) noexcept = 0;         // packet 0x42

	// Creation.
	// Table sizes; false when the tables are missing.
	[[nodiscard]] virtual bool Tables(void* player, ItemTableInfo& info) noexcept = 0;
	// items.txt row whose code matches; false when none.
	[[nodiscard]] virtual bool FindItemClass(void* player, uint32_t code, uint32_t& classId) noexcept = 0;
	//0x200-byte bitmap of generated Unique rows.
	[[nodiscard]] virtual uint8_t* UniqueBitmap(void* game) noexcept = 0;
	// seed step: lo' = lo* + hi.
	[[nodiscard]] virtual uint32_t DrawSeed(void* game) noexcept = 0;
	[[nodiscard]] virtual bool DropPosition(void* player, uint32_t& x, uint32_t& y) noexcept = 0;
	[[nodiscard]] virtual void* Room(void* player) noexcept = 0;
	[[nodiscard]] virtual void* SpawnItem(void* game, const NativeItemCreate& block, bool deterministic) noexcept = 0;
	virtual void ApplyProperty(void* item, const D2RL::Items::PropertySpec& property) noexcept = 0;

	// Split and affix.
	[[nodiscard]] virtual bool Guid(void* item, std::array<uint8_t, 16>& guid) noexcept = 0;
	[[nodiscard]] virtual void* CloneItem(void* game, void* item) noexcept = 0;
	[[nodiscard]] virtual bool ReadCloneKey(void* item, ItemCloneKey& key) noexcept = 0;
	virtual void SetSeeds(void* item, uint32_t low, uint32_t high) noexcept = 0;
	// The identity bytes compares; false when unreadable.
	[[nodiscard]] virtual bool SnapshotIdentity(void* item, std::vector<uint8_t>& identity) noexcept = 0;
	// False when the stat lists cannot be read.
	[[nodiscard]] virtual bool SnapshotStats(void* item, StatSnapshot& stats) noexcept = 0;
	// up to the native apply: checks the current ids against the
	// affix table, picks the side and the affix,
	// applies it and restores the item
	// seed. Returns None or the failure (2..8); touched is set once the item
	// may have changed. The service checks the result.
	[[nodiscard]] virtual D2RL::Items::AffixAugmentFailure ApplyAffix(void* item, D2RL::Items::AffixSelection selection,
	                                                                  D2RL::Items::AffixKind kind, uint32_t affixId,
	                                                                  const AffixLimits& limits, AppliedAffix& applied,
	                                                                  bool& touched) noexcept = 0;
};

// The ItemInfo of a native item for owner, minting (or
// reusing) its handle. ownerUnitId 0 derives the owner from the item.
// Shared with Inventory's forEachInventoryItem. Returns an Items::Result.
[[nodiscard]] D2RL::Items::Result ReadItemInfo(GameDataServices& services, const core::OwnerKey& owner, void* item,
                                               uint32_t ownerUnitId, D2RL::Items::ItemInfo& info);

class ItemProvider final : public core::ServiceProvider {
public:
	explicit ItemProvider(GameDataServices& services) noexcept;
	[[nodiscard]] D2RL::ServiceId Id() const noexcept override { return D2RL::ServiceId::Item; }
	[[nodiscard]] uint32_t Version() const noexcept override { return 1; }
	[[nodiscard]] const void* Table() const noexcept override;

	[[nodiscard]] GameDataServices& Services() noexcept { return services_; }
	// Serializes every mutation (the reference loader recursive mutex).
	[[nodiscard]] std::recursive_mutex& Mutex() noexcept { return mutex_; }

	// The rollback-failed latch: the session epoch in which
	// an affix change could not be rolled back. Global, not per owner; it
	// stops matching when the epoch advances.
	[[nodiscard]] bool AffixLatched(uint64_t epoch) const noexcept { return latch_ == epoch; }
	void LatchAffix(uint64_t epoch) noexcept { latch_ = epoch; }

	// PluginFlags::NativeHooks of a context. The default reads the plugin
	// runtime; a context without one (test owners) has no NativeHooks.
	using NativeHooksResolver = bool (*)(const D2RL::PluginContext* context);
	void SetNativeHooksResolver(NativeHooksResolver resolver) noexcept { nativeHooks_ = resolver; }
	[[nodiscard]] bool NativeHooks(const D2RL::PluginContext* context) const;

private:
	GameDataServices&    services_;
	std::recursive_mutex mutex_;
	uint64_t             latch_       = 0;
	NativeHooksResolver  nativeHooks_ = nullptr;
};

}
