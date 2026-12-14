#include <openloader/gamedata/items.h>

#include "gamedata_test_support.h"

#include <algorithm>
#include <climits>
#include <cstring>
#include <deque>
#include <map>

using namespace openloader::gamedata;
using namespace openloader::gamedata::test;
namespace Items = D2RL::Items;
using Items::Result;

namespace {

// ---------------------------------------------------------------------------
// Fake game: players, inventories with page grids, and items.

struct FakeItem;

struct FakeInventory {
	struct FakePlayer*     owner  = nullptr;
	FakeItem*              cursor = nullptr;
	std::vector<FakeItem*> items;
};

struct FakePlayer {
	uint32_t      id    = 0;
	void*         game  = nullptr;
	bool          stash = false;
	FakeInventory inventory;
};

struct FakeItem {
	uint32_t                    id      = 0;
	uint32_t                    seed0   = 0;
	uint32_t                    seed1   = 0;
	uint32_t                    ownerId = 0;
	bool                        alive   = true;
	FakeInventory*              inv     = nullptr;
	bool                        ground  = false;
	int32_t                     forcedKind = INT_MIN;
	uint8_t                     page    = 0;
	uint16_t                    x       = 0;
	uint16_t                    y       = 0;
	uint8_t                     extra   = 0;
	int32_t                     mode    = -1;
	uint32_t                    code    = 0;
	uint32_t                    classId = 0;
	uint32_t                    quality = 2;
	uint32_t                    level   = 1;
	uint32_t                    record  = UINT32_MAX;
	uint32_t                    flags   = 0;
	std::map<uint32_t, int64_t> stats;
	int32_t                     maxStack   = 0;
	int32_t                     maxDur     = 0;
	uint32_t                    maxSockets = 0;
	bool                        gold       = false;
	uint8_t                     w = 1;
	uint8_t                     h = 1;
	uint32_t                    prefixes[3] {};
	uint32_t                    suffixes[3] {};
	uint32_t                    genSeed  = 0;
	uint8_t                     pageByte = 0;
	uint32_t                    socketed = 0;
	uint32_t                    itemType = 0;
};

struct ItemClass {
	uint32_t code;
	bool     gold;
	int32_t  maxStack;
	int32_t  maxDur;
	uint32_t maxSockets;
	uint8_t  w;
	uint8_t  h;
};

constexpr uint32_t CodeSword  = Items::MakeItemCode("swd");
constexpr uint32_t CodeArrows = Items::MakeItemCode("aqv");
constexpr uint32_t CodeGold   = Items::MakeItemCode("gld");
constexpr uint32_t CodeRing   = Items::MakeItemCode("rin");

class FakeGame final : public ItemGame, public GameUnits {
public:
	explicit FakeGame(void* game) : game_(game) {
		players.push_back({});
		player           = &players.back();
		player->id       = 1;
		player->game     = game;
		player->inventory.owner = player;
		players.push_back({});
		stashUnit        = &players.back();
		stashUnit->id    = 900;
		stashUnit->game  = game;
		stashUnit->stash = true;
		stashUnit->inventory.owner = stashUnit;
		classes = {
			{CodeSword, false, 0, 50, 4, 1, 3},
			{CodeArrows, false, 500, 0, 0, 1, 1},
			{CodeGold, true, 0, 0, 0, 1, 1},
			{CodeRing, false, 0, 0, 0, 1, 1},
		};
	}

	// Knobs.
	bool               authoritative  = true;
	bool               bindFails      = false;
	bool               spawnFails     = false;
	bool               spawnSkewLevel = false;
	bool               tablesMissing  = false;
	bool               removeFails    = false;
	bool               placeFails     = false;
	bool               setModeFails   = false;
	bool               cloneFails     = false;
	bool               cloneIsSource  = false;
	bool               cloneSameGuid  = false;
	bool               statsFrozen    = false;
	bool               affixNoStat    = false;
	bool               affixSkewReal  = false;
	Items::AffixAugmentFailure affixFailure = Items::AffixAugmentFailure::None;
	uint64_t           capabilities = Items::ItemServiceCapabilityBit(Items::ItemServiceCapability::SharedStashWrite)
	                                | Items::ItemServiceCapabilityBit(Items::ItemServiceCapability::AffixAugment);
	uint64_t Capabilities() const noexcept override { return capabilities; }
	CustomPageView     customPage;
	uint32_t           policyVerdict  = 1;
	std::array<uint8_t, 0x200> bitmap {};

	// Observations.
	int                                   syncs   = 0;
	int                                   marks   = 0;
	int                                   statSends = 0;
	int                                   cursorCleared = 0;
	std::vector<uint32_t>                 actions;
	int                                   affixApplies = 0;

	std::deque<FakePlayer> players;
	FakePlayer*            player    = nullptr;
	FakePlayer*            stashUnit = nullptr;
	std::deque<FakeItem>   items;
	std::vector<ItemClass> classes;

	FakeItem& Add(uint32_t code, uint32_t quantity = 0) {
		items.push_back({});
		FakeItem& item = items.back();
		item.id        = nextId_++;
		item.seed0     = item.id * 7;
		item.seed1     = item.id * 13;
		item.ownerId   = player->id;
		for (uint32_t i = 0; i < classes.size(); ++i) {
			if (classes[i].code == code) {
				Apply(item, i);
			}
		}
		if (item.gold) {
			item.stats[StatGold] = quantity;
		} else if (item.maxStack > 0) {
			item.stats[StatQuantity] = quantity;
		}
		return item;
	}
	// Places an item in a page grid of an inventory.
	FakeItem& Store(FakeItem& item, FakeInventory& inv, uint8_t page, uint16_t x, uint16_t y) {
		item.inv  = &inv;
		item.page = page;
		item.x    = x;
		item.y    = y;
		item.mode = 0;
		inv.items.push_back(&item);
		return item;
	}
	FakeItem& OnCursor(FakeItem& item) {
		item.inv               = &player->inventory;
		item.mode              = 4;
		player->inventory.cursor = &item;
		return item;
	}

	// GameUnits
	void* LocalPlayer() noexcept override { return player; }
	void* FindPlayer(uint32_t unitId) noexcept override {
		for (auto& p : players) {
			if (p.id == unitId) {
				return &p;
			}
		}
		return nullptr;
	}
	void* FindItem(const ItemIdentity& identity) noexcept override {
		for (auto& item : items) {
			if (item.alive && item.id == identity.unitId && item.seed0 == identity.seed0 && item.seed1 == identity.seed1) {
				return &item;
			}
		}
		return nullptr;
	}
	uint32_t PlayerUnitId(void* unit) noexcept override { return P(unit)->id; }
	bool ReadItemIdentity(void* unit, ItemIdentity& identity) noexcept override {
		FakeItem* item = I(unit);
		if (item == nullptr || !item->alive) {
			return false;
		}
		identity = {item->id, item->seed0, item->seed1, item->ownerId};
		return true;
	}

	// ItemGame
	bool Authoritative() noexcept override { return authoritative; }
	bool BindSession(void* game, void* unit, ItemSession& session) noexcept override {
		if (bindFails || P(unit)->game != game) {
			return false;
		}
		session = {game, &client_, unit, &P(unit)->inventory};
		return true;
	}
	bool ReadItemInfo(void* unit, uint32_t sharedStashPage, Items::ItemInfo& info) noexcept override {
		FakeItem* item = I(unit);
		if (!item->alive) {
			return false;
		}
		const ItemLocation loc = Location(unit);
		info.code              = item->code;
		info.classId           = item->classId;
		info.runtimeId         = item->id;
		info.container         = Container(unit);
		info.inventoryPage     = loc.kind == 0 ? loc.page : -1;
		info.sharedStashPage   = info.container == Items::ItemContainer::SharedStash ? sharedStashPage : UINT32_MAX;
		info.x                 = loc.x;
		info.y                 = loc.y;
		info.quality           = static_cast<Items::Quality>(item->quality);
		info.itemLevel         = item->level;
		info.quantity          = static_cast<int32_t>(item->gold ? item->stats[StatGold] : item->maxStack > 0 ? item->stats[StatQuantity] : 1);
		info.durability        = static_cast<int32_t>(item->stats[StatDurability]);
		info.maximumDurability = item->maxDur;
		info.qualityRecordId   = static_cast<int32_t>(item->record);
		info.generationSeed    = item->genSeed;
		info.itemSeed          = item->seed1;
		info.stateFlags        = ((item->flags & ItemFlagIdentified) != 0 ? 1u : 0u) | ((item->flags & ItemFlagEthereal) != 0 ? 2u : 0u);
		info.socketCount       = static_cast<uint32_t>(item->stats[StatSockets]);
		info.socketedItemCount = item->socketed;
		std::copy(item->prefixes, item->prefixes + 3, info.prefixIds);
		std::copy(item->suffixes, item->suffixes + 3, info.suffixIds);
		return true;
	}
	void* SharedStashOwner(void* unit) noexcept override {
		FakeItem* item = I(unit);
		return item->inv != nullptr && item->inv->owner == stashUnit ? stashUnit : nullptr;
	}
	uint32_t SharedStashPageOf(void*, void* stashOwner, uint32_t& page) noexcept override {
		if (stashOwner != stashUnit) {
			return 5;
		}
		page = 0;
		return 0;
	}
	uint32_t ResolveSharedStashPage(void*, uint32_t page, void*& unit, void*& inventory) noexcept override {
		if (page != 0) {
			return 5;
		}
		unit      = stashUnit;
		inventory = &stashUnit->inventory;
		return 0;
	}
	Items::ItemContainer Container(void* unit) noexcept override {
		FakeItem*          item = I(unit);
		const ItemLocation loc  = Location(unit);
		if (loc.kind == LocationCursor) {
			return Items::ItemContainer::Cursor;
		}
		if (loc.kind == LocationGround) {
			return Items::ItemContainer::Ground;
		}
		if (loc.kind != LocationStored) {
			return Items::ItemContainer::Unknown;
		}
		if (item->inv == &stashUnit->inventory) {
			return Items::ItemContainer::SharedStash;
		}
		switch (loc.page) {
		case PageInventory:
			return Items::ItemContainer::Inventory;
		case PageCube:
			return Items::ItemContainer::Cube;
		case PageStash:
			return Items::ItemContainer::PersonalStash;
		case PageCustom:
			return Items::ItemContainer::CustomPage;
		default:
			return Items::ItemContainer::Unknown;
		}
	}
	ItemLocation Location(void* unit) noexcept override {
		FakeItem* item = I(unit);
		if (!item->alive) {
			return {-1, 0xff, 0, 0, 0};
		}
		if (item->forcedKind != INT_MIN) {
			return {item->forcedKind, 0xff, 0, 0, item->extra};
		}
		if (item->ground) {
			return {LocationGround, 0xff, item->x, item->y, 0};
		}
		if (item->inv != nullptr && item->inv->cursor == item) {
			return {LocationCursor, 0xff, 0, 0, 0};
		}
		if (item->inv != nullptr) {
			return {LocationStored, item->page, item->x, item->y, item->extra};
		}
		return {-1, 0xff, 0, 0, 0};
	}
	void* OwnerInventory(void* unit) noexcept override { return I(unit)->inv; }
	void* InventoryOwner(void* inventory) noexcept override { return static_cast<FakeInventory*>(inventory)->owner; }
	int32_t Mode(void* unit) noexcept override { return I(unit)->mode; }
	bool HasItemData(void* unit) noexcept override { return unit != nullptr && I(unit)->alive; }
	uint32_t UnitId(void* unit) noexcept override { return I(unit)->id; }
	bool IsGold(void* unit) noexcept override { return I(unit)->gold; }
	int64_t Stat(void* unit, uint32_t stat) noexcept override {
		auto& stats = I(unit)->stats;
		const auto it = stats.find(stat);
		return it != stats.end() ? it->second : 0;
	}
	int32_t MaxStack(void* unit) noexcept override { return I(unit)->maxStack; }
	int32_t MaxDurability(void* unit) noexcept override { return I(unit)->maxDur; }
	uint32_t MaxSockets(void* unit) noexcept override { return I(unit)->maxSockets; }
	bool HasFlag(void* unit, uint32_t flag) noexcept override { return (I(unit)->flags & flag) != 0; }
	uint32_t FlagWord(void* unit) noexcept override { return I(unit)->flags; }
	uint8_t PageByte(void* unit) noexcept override { return I(unit)->pageByte; }
	uint32_t Quality(void* unit) noexcept override { return I(unit)->quality; }
	uint32_t DataQuality(void* unit) noexcept override { return I(unit)->quality; }
	uint32_t ItemLevel(void* unit) noexcept override { return I(unit)->level; }
	uint32_t QualityRecord(void* unit) noexcept override { return I(unit)->record; }
	uint32_t Prefix(void* unit, uint32_t index) noexcept override { return I(unit)->prefixes[index]; }
	uint32_t Suffix(void* unit, uint32_t index) noexcept override { return I(unit)->suffixes[index]; }
	uint32_t GenerationSeed(void* unit) noexcept override { return I(unit)->genSeed; }
	uint32_t ItemSeed(void* unit) noexcept override { return I(unit)->seed1; }
	uint32_t SocketedCount(void* unit) noexcept override { return I(unit)->socketed; }
	bool ItemSize(void* unit, uint8_t& w, uint8_t& h) noexcept override {
		w = I(unit)->w;
		h = I(unit)->h;
		return true;
	}
	uint32_t ItemType(void* unit) noexcept override { return I(unit)->itemType; }

	void* CursorItem(void* inventory) noexcept override { return static_cast<FakeInventory*>(inventory)->cursor; }
	void SetCursorItem(void* inventory, void* unit) noexcept override {
		auto* inv = static_cast<FakeInventory*>(inventory);
		if (inv->cursor != nullptr && inv->cursor != unit) {
			inv->cursor->inv = nullptr;
		}
		inv->cursor = I(unit);
		if (unit != nullptr) {
			I(unit)->inv = inv;
		}
	}
	bool RemoveFromInventory(void* unit) noexcept override {
		FakeItem* item = I(unit);
		if (removeFails || item->inv == nullptr) {
			return false;
		}
		auto& list = item->inv->items;
		list.erase(std::remove(list.begin(), list.end(), item), list.end());
		if (item->inv->cursor == item) {
			item->inv->cursor = nullptr;
		}
		item->inv = nullptr;
		return true;
	}
	void SetMode(void* unit, int32_t mode) noexcept override {
		if (!setModeFails) {
			I(unit)->mode = mode;
		}
	}
	void SetBodyLocation(void* unit, uint8_t value) noexcept override { I(unit)->extra = value; }
	void SetInventoryPage(void*, uint8_t) noexcept override {}
	void SetPageByte(void* unit, uint8_t value) noexcept override { I(unit)->pageByte = value; }
	bool PlaceInGrid(void* inventory, void* unit, uint32_t x, uint32_t y, int32_t grid, uint8_t page) noexcept override {
		auto*    inv = static_cast<FakeInventory*>(inventory);
		uint32_t gw  = 0;
		uint32_t gh  = 0;
		Dims(grid, page, gw, gh);
		FakeItem* item = I(unit);
		if (placeFails || !CellsFree(inv, page, gw, gh, x, y, item->w, item->h)) {
			return false;
		}
		Store(*item, *inv, page, static_cast<uint16_t>(x), static_cast<uint16_t>(y));
		return true;
	}
	int32_t GridIndex(void*, uint8_t page) noexcept override {
		uint32_t w = 0;
		uint32_t h = 0;
		Dims(page, page, w, h);
		return w != 0 ? page : -1;
	}
	void GridSize(void*, int32_t grid, uint32_t& w, uint32_t& h) noexcept override { Dims(grid, static_cast<uint8_t>(grid), w, h); }
	bool CellsFree(void* inventory, uint8_t page, uint32_t gw, uint32_t gh, uint32_t x, uint32_t y, uint32_t w, uint32_t h) noexcept override {
		if (inventory == nullptr || w == 0 || h == 0 || x >= gw || y >= gh || w > gw - x || h > gh - y) {
			return false;
		}
		for (FakeItem* other : static_cast<FakeInventory*>(inventory)->items) {
			if (other->page == page && other->inv->cursor != other && x < uint32_t {other->x} + other->w && other->x < x + w
			    && y < uint32_t {other->y} + other->h && other->y < y + h) {
				return false;
			}
		}
		return true;
	}
	uint32_t GridModel(void* inventory, uint8_t page, uint32_t width, uint32_t height, std::vector<void*>& cells) noexcept override {
		cells.assign(static_cast<size_t>(width) * height, nullptr);
		for (FakeItem* item : static_cast<FakeInventory*>(inventory)->items) {
			if (item->page != page || item->inv->cursor == item) {
				continue;
			}
			for (uint32_t yy = item->y; yy < uint32_t {item->y} + item->h; ++yy) {
				for (uint32_t xx = item->x; xx < uint32_t {item->x} + item->w; ++xx) {
					cells[static_cast<size_t>(yy) * width + xx] = item;
				}
			}
		}
		return 0;
	}
	CustomPageView CurrentCustomPage() noexcept override { return customPage; }
	uint32_t CustomPagePolicy(uint64_t, void*, uint32_t& verdict) noexcept override {
		verdict = policyVerdict;
		return 0;
	}

	void SetStat(void* unit, uint32_t stat, int64_t value) noexcept override {
		if (!statsFrozen) {
			I(unit)->stats[stat] = value;
		}
	}
	void SetFlag(void* unit, uint32_t flag, bool on) noexcept override {
		auto& flags = I(unit)->flags;
		flags       = on ? (flags | flag) : (flags & ~flag);
	}
	void SetFlagWord(void* unit, uint32_t flags) noexcept override { I(unit)->flags = flags; }
	void MakeEthereal(void* unit) noexcept override { I(unit)->flags |= ItemFlagEthereal; }
	void SetSockets(void* unit, uint32_t count) noexcept override {
		I(unit)->stats[StatSockets] = count;
		I(unit)->flags |= ItemFlagSocketed;
	}
	void SetItemLevel(void* unit, uint32_t level) noexcept override {
		if (!statsFrozen) {
			I(unit)->level = level;
		}
	}
	void FreeItem(void*, void* unit) noexcept override {
		FakeItem* item = I(unit);
		if (item->inv != nullptr) {
			RemoveFromInventoryAlways(*item);
		}
		item->alive = false;
	}
	void RemoveGroundItem(void*, void* unit) noexcept override { I(unit)->alive = false; }
	void MarkInventoryChanged(void*) noexcept override { ++marks; }
	void SyncPlayer(void*, void*) noexcept override { ++syncs; }
	void SendItemAction(void*, void*, void*, uint32_t action, uint32_t, uint32_t, uint8_t, uint8_t, uint32_t) noexcept override {
		actions.push_back(action);
	}
	void SendItemStat(void*, void*, uint32_t, int64_t) noexcept override { ++statSends; }
	void SendCursorCleared(void*, void*) noexcept override { ++cursorCleared; }

	bool Tables(void*, ItemTableInfo& info) noexcept override {
		if (tablesMissing) {
			return false;
		}
		info = {100, 20, 30, 25, true, 10, 10};
		return true;
	}
	bool FindItemClass(void*, uint32_t code, uint32_t& classId) noexcept override {
		for (uint32_t i = 0; i < classes.size(); ++i) {
			if (classes[i].code == code) {
				classId = i;
				return true;
			}
		}
		return false;
	}
	uint8_t* UniqueBitmap(void*) noexcept override { return bitmap.data(); }
	uint32_t DrawSeed(void*) noexcept override { return ++seed_; }
	bool DropPosition(void*, uint32_t& x, uint32_t& y) noexcept override {
		x = 5;
		y = 6;
		return true;
	}
	void* Room(void*) noexcept override { return &room_; }
	void* SpawnItem(void*, const NativeItemCreate& block, bool deterministic) noexcept override {
		if (spawnFails) {
			return nullptr;
		}
		FakeItem& item = Add(classes[block.classId].code);
		item.quality   = block.quality;
		item.level     = block.itemLevel + (spawnSkewLevel ? 1 : 0);
		item.record    = block.force != 0 && (block.quality == 5 || block.quality == 7) ? block.recordId : UINT32_MAX;
		item.genSeed   = deterministic || block.seed != 0 ? block.seed : 4242;
		if (deterministic || block.itemSeed != 0) {
			item.seed1 = block.itemSeed;
		}
		item.flags = block.itemFlags | (block.flags2 == 12 ? ItemFlagEthereal : 0);
		for (int i = 0; i < 3; ++i) {
			item.prefixes[i] = block.prefixes[i] != 0 ? block.prefixes[i] + 10 : 0;
			item.suffixes[i] = block.suffixes[i];
		}
		if (item.maxStack > 0) {
			item.stats[StatQuantity] = 1;
		}
		if (item.gold) {
			item.stats[StatGold] = 1;
		}
		if (block.spawnType == 3) {
			item.ground = true;
			item.mode   = 3;
			item.x      = static_cast<uint16_t>(block.x);
			item.y      = static_cast<uint16_t>(block.y);
		}
		return &item;
	}
	void ApplyProperty(void* unit, const Items::PropertySpec& property) noexcept override {
		I(unit)->stats[1000 + property.propertyId] = property.minimum;
	}

	bool Guid(void* unit, std::array<uint8_t, 16>& guid) noexcept override {
		guid.fill(0);
		const uint32_t id = I(unit)->id;
		std::memcpy(guid.data(), &id, sizeof(id));
		return true;
	}
	void* CloneItem(void*, void* unit) noexcept override {
		FakeItem* source = I(unit);
		source->flags |= 0x1; // the native copy dirties the source flags
		if (cloneIsSource) {
			return unit;
		}
		if (cloneFails) {
			return nullptr;
		}
		items.push_back(*source);
		FakeItem& copy = items.back();
		copy.inv       = nullptr;
		copy.mode      = -1;
		copy.forcedKind = INT_MIN;
		if (!cloneSameGuid) {
			copy.id = nextId_++;
		}
		copy.seed0 = 0;
		copy.seed1 = 0;
		copy.flags &= ~0x1u;
		return &copy;
	}
	bool ReadCloneKey(void* unit, ItemCloneKey& key) noexcept override {
		FakeItem* item = I(unit);
		key            = {item->inv == nullptr, item->classId, 0, item->level, 1, item->quality, item->seed0, item->seed1};
		return true;
	}
	void SetSeeds(void* unit, uint32_t low, uint32_t high) noexcept override {
		I(unit)->seed0 = low;
		I(unit)->seed1 = high;
	}
	bool SnapshotIdentity(void* unit, std::vector<uint8_t>& identity) noexcept override {
		FakeItem*      item = I(unit);
		const uint32_t fields[] {item->id, item->seed0, item->seed1, item->genSeed, item->quality, item->level, item->classId};
		identity.assign(reinterpret_cast<const uint8_t*>(fields), reinterpret_cast<const uint8_t*>(fields) + sizeof(fields));
		return true;
	}
	bool SnapshotStats(void* unit, StatSnapshot& stats) noexcept override {
		stats.clear();
		for (const auto& [key, value] : I(unit)->stats) {
			if (key >= 2000) {
				stats.emplace_back(key, value);
			}
		}
		return true;
	}
	Items::AffixAugmentFailure ApplyAffix(void* unit, Items::AffixSelection selection, Items::AffixKind kind, uint32_t affixId,
	                                      const AffixLimits& limits, AppliedAffix& applied, bool& touched) noexcept override {
		++affixApplies;
		if (affixFailure != Items::AffixAugmentFailure::None) {
			return affixFailure;
		}
		FakeItem* item = I(unit);
		uint32_t  pc   = 0;
		uint32_t  sc   = 0;
		while (pc < 3 && item->prefixes[pc] != 0) {
			++pc;
		}
		while (sc < 3 && item->suffixes[sc] != 0) {
			++sc;
		}
		if (limits.total <= pc + sc) {
			return Items::AffixAugmentFailure::AtCapacity;
		}
		if (kind == Items::AffixKind::Either) {
			kind = pc < limits.prefixes ? Items::AffixKind::Prefix : Items::AffixKind::Suffix;
		}
		const bool prefix = kind == Items::AffixKind::Prefix;
		if ((prefix ? limits.prefixes : limits.suffixes) <= (prefix ? pc : sc)) {
			return Items::AffixAugmentFailure::SideAtCapacity;
		}
		uint32_t id = affixId;
		if (selection == Items::AffixSelection::RandomEligible) {
			id = prefix ? 11 + pc : 1 + sc;
			if (affixSkewReal && affixApplies > 1) {
				++id;
			}
		} else if (id > 25) {
			return Items::AffixAugmentFailure::UnknownAffix;
		} else if (prefix ? (id <= 10 || id > 20) : id > 10) {
			return Items::AffixAugmentFailure::IneligibleAffix;
		}
		touched = true;
		const uint32_t slot = prefix ? pc : sc;
		(prefix ? item->prefixes : item->suffixes)[slot] = id;
		if (!affixNoStat) {
			item->stats[2000 + id] += 5;
		}
		applied = {kind, id, slot};
		return Items::AffixAugmentFailure::None;
	}

	void* Game() const { return game_; }

private:
	static FakeItem*   I(void* unit) { return static_cast<FakeItem*>(unit); }
	static FakePlayer* P(void* unit) { return static_cast<FakePlayer*>(unit); }

	void Apply(FakeItem& item, uint32_t classId) {
		const ItemClass& c = classes[classId];
		item.code          = c.code;
		item.classId       = classId;
		item.gold          = c.gold;
		item.maxStack      = c.maxStack;
		item.maxDur        = c.maxDur;
		item.maxSockets    = c.maxSockets;
		item.w             = c.w;
		item.h             = c.h;
	}
	void Dims(int32_t grid, uint8_t page, uint32_t& w, uint32_t& h) {
		w = 0;
		h = 0;
		if (grid == CustomPageGrid) {
			w = customPage.width;
			h = customPage.height;
			return;
		}
		switch (page) {
		case PageInventory:
			w = 4;
			h = 4;
			break;
		case PageCube:
			w = 3;
			h = 4;
			break;
		case PageStash:
			w = 6;
			h = 6;
			break;
		default:
			break;
		}
	}
	static void RemoveFromInventoryAlways(FakeItem& item) {
		auto& list = item.inv->items;
		list.erase(std::remove(list.begin(), list.end(), &item), list.end());
		if (item.inv->cursor == &item) {
			item.inv->cursor = nullptr;
		}
		item.inv = nullptr;
	}

	void*    game_;
	uint32_t nextId_ = 100;
	uint32_t seed_   = 0;
	int      client_ = 0;
	int      room_   = 0;
};

// One host, one bound fake, one published owner with a player handle.
struct Fixture {
	TestHost                  host;
	FakeGame                  game {&host.runtime};
	TestOwner&                owner;
	const D2RL::ItemService*  svc    = nullptr;
	D2RL::PlayerHandle        player = 0;

	Fixture() : owner(host.AddOwner("test.items")) {
		GameData data;
		data.units = &game;
		data.items = &game;
		host.Bind(data);
		svc    = host.Get<D2RL::ItemService>(owner);
		CHECK(svc != nullptr);
		player = host.Services().Handles().AcquirePlayer(owner.key, game.player->id);
	}
	const D2RL::PluginContext* Ctx() const { return &owner.context; }
	D2RL::ItemHandle Handle(const FakeItem& item, const TestOwner* who = nullptr) {
		return host.Services().Handles().AcquireItem((who != nullptr ? who : &owner)->key, item.id, item.seed0, item.seed1,
		                                             item.ownerId);
	}
	FakeItem* Find(D2RL::ItemHandle handle) {
		HandleRegistry::Item record;
		if (host.Services().Handles().ResolveItem(owner.key, handle, record) != HandleRegistry::Status::Ok) {
			return nullptr;
		}
		return static_cast<FakeItem*>(game.FindItem({record.unitId, record.seed0, record.seed1, record.ownerUnitId}));
	}
	FakeInventory& Inv() { return game.player->inventory; }
};

Items::ItemCreateSpec Spec(uint32_t code, Items::ItemContainer container = Items::ItemContainer::Inventory) {
	Items::ItemCreateSpec spec {};
	spec.structSize                 = Items::ItemCreateSpecSize;
	spec.code                       = code;
	spec.quality                    = Items::Quality::Normal;
	spec.qualityRecordId            = Items::RandomQualityRecord;
	spec.itemLevel                  = 10;
	spec.quantity                   = Items::DefaultValue;
	spec.durability                 = Items::DefaultValue;
	spec.destination.structSize     = Items::ItemDestinationSize;
	spec.destination.container      = container;
	return spec;
}

Result Create(Fixture& f, const Items::ItemCreateSpec& spec, D2RL::ItemHandle* out) {
	return f.svc->createItem(f.Ctx(), f.player, &spec, out);
}

Result CreateCode(Fixture& f, const Items::ItemCreateSpec& spec) {
	D2RL::ItemHandle out = 0;
	return Create(f, spec, &out);
}

}

// ---------------------------------------------------------------------------
// Query and binding.

GAMEDATA_TEST(UnboundIsUnavailable) {
	TestHost    host;
	auto&       owner = host.AddOwner("test.owner");
	const void* table = nullptr;
	CHECK(host.Query(owner, D2RL::ServiceId::Item, 1, &table) == D2RL::ServiceQueryResult::Unavailable);
	FakeGame game(&host.runtime);
	GameData partial;
	partial.items = &game;
	host.Bind(partial); // units missing
	CHECK(host.Query(owner, D2RL::ServiceId::Item, 1, &table) == D2RL::ServiceQueryResult::Unavailable);
}

GAMEDATA_TEST(QueryReturnsTable) {
	Fixture f;
	CHECK_EQ(f.svc->serviceSize, 0x70u);
	CHECK_EQ(f.svc->serviceVersion, 1u);
	CHECK_EQ(f.svc->capabilities, 3ull);
	CHECK(D2RL::HasItemServiceCapability(f.svc, Items::ItemServiceCapability::SharedStashWrite));
	CHECK(D2RL::HasItemServiceCapability(f.svc, Items::ItemServiceCapability::AffixAugment));
	CHECK(f.svc->getItemInfo && f.svc->createItem && f.svc->editItem && f.svc->destroyItem && f.svc->executeTransaction
	      && f.svc->editNativeItem && f.svc->executeExistingItemTransaction && f.svc->splitStack && f.svc->augmentItemAffix);
}

GAMEDATA_TEST(EveryCapabilityVariantIsFullSizeAndKeepsLegacyPrefix) {
	Fixture f;
	for (const uint64_t caps : {0ull, 1ull, 2ull, 3ull}) {
		f.game.capabilities = caps;
		const auto* legacy = f.host.Get<D2RL::ItemService>(f.owner);
		CHECK(legacy != nullptr);
		CHECK_EQ(legacy->serviceSize, 0x70u);
		CHECK_EQ(legacy->serviceVersion, D2RL::ItemService::AbiVersion);
		CHECK_EQ(legacy->capabilities, caps);
		CHECK(D2RL::HasItemServiceField(legacy, D2RL::ItemServiceSize));
		CHECK_EQ(D2RL::HasItemServiceCapability(legacy, Items::ItemServiceCapability::SharedStashWrite), (caps & 1) != 0);
		CHECK_EQ(D2RL::HasItemServiceCapability(legacy, Items::ItemServiceCapability::AffixAugment), (caps & 2) != 0);
		CHECK(legacy->getItemInfo && legacy->createItem && legacy->editItem && legacy->destroyItem && legacy->executeTransaction
		      && legacy->editNativeItem && legacy->executeExistingItemTransaction && legacy->splitStack && legacy->augmentItemAffix);
		const auto* table = reinterpret_cast<const ItemServiceV050*>(legacy);
		CHECK(table->getItemDetails != nullptr);
		CHECK(table->getItemTooltip != nullptr);
		CHECK(table->getItemPreviewTooltip != nullptr);
	}
}

GAMEDATA_TEST(DetailAndTooltipSlotsFailClosed) {
	Fixture     f;
	const auto* table   = reinterpret_cast<const ItemServiceV050*>(f.svc);
	auto*       details = reinterpret_cast<ItemDetails*>(uintptr_t {1});
	auto*       stats   = reinterpret_cast<ItemStatValue*>(uintptr_t {1});
	const auto* spec    = reinterpret_cast<const ItemPreviewSpec*>(uintptr_t {1});
	auto*       poison  = reinterpret_cast<char*>(uintptr_t {1});
	auto*       size    = reinterpret_cast<uint32_t*>(uintptr_t {1});
	const auto  expectAll = [&](const D2RL::PluginContext* ctx, Result expected) {
		CHECK(table->getItemDetails(ctx, 1, details, stats, 8) == expected);
		CHECK(table->getItemDetails(ctx, 0, nullptr, nullptr, 0) == expected);
		CHECK(table->getItemTooltip(ctx, 1, poison, 64, size) == expected);
		CHECK(table->getItemTooltip(ctx, 0, nullptr, 0, nullptr) == expected);
		CHECK(table->getItemPreviewTooltip(ctx, spec, poison, 64, size) == expected);
		CHECK(table->getItemPreviewTooltip(ctx, nullptr, nullptr, 0, nullptr) == expected);
	};
	expectAll(f.Ctx(), Result::Unsupported);
	expectAll(nullptr, Result::InvalidArgument);
	f.host.Services().Unbind();
	expectAll(f.Ctx(), Result::Unsupported);
}

GAMEDATA_TEST(UnbindAfterQueryIsUnavailable) {
	Fixture f;
	auto    spec = Spec(CodeSword);
	f.host.Services().Unbind();
	D2RL::ItemHandle out = 77;
	CHECK(Create(f, spec, &out) == Result::Unavailable);
	CHECK_EQ(out, 0ull);
	Items::ItemInfo info {};
	info.structSize = Items::ItemInfoSize;
	CHECK(f.svc->getItemInfo(f.Ctx(), 1, &info) == Result::Unavailable);
}

// ---------------------------------------------------------------------------
// getItemInfo.

GAMEDATA_TEST(GetItemInfoValidationAndThreads) {
	Fixture         f;
	FakeItem&       item = f.game.Store(f.game.Add(CodeArrows, 40), f.Inv(), 0, 1, 2);
	const auto      h    = f.Handle(item);
	Items::ItemInfo info {};
	info.structSize = Items::ItemInfoSize;
	CHECK(f.svc->getItemInfo(f.Ctx(), h, nullptr) == Result::InvalidArgument);
	info.structSize = Items::ItemInfoSize - 1;
	CHECK(f.svc->getItemInfo(f.Ctx(), h, &info) == Result::InvalidArgument);
	info.structSize = Items::ItemInfoSize;
	CHECK(f.svc->getItemInfo(nullptr, h, &info) == Result::InvalidArgument);
	f.host.runtime.uiThread   = false;
	f.host.runtime.gameThread = false;
	CHECK(f.svc->getItemInfo(f.Ctx(), h, &info) == Result::Busy);
	f.host.runtime.gameThread = true;
	CHECK(f.svc->getItemInfo(f.Ctx(), h, &info) == Result::Success);
	f.host.runtime.uiThread = true;
	CHECK(f.svc->getItemInfo(f.Ctx(), 0, &info) == Result::InvalidArgument);
}

GAMEDATA_TEST(GetItemInfoReadsItem) {
	Fixture   f;
	FakeItem& item = f.game.Store(f.game.Add(CodeArrows, 40), f.Inv(), 0, 1, 2);
	item.flags     = ItemFlagIdentified;
	const auto      h = f.Handle(item);
	Items::ItemInfo info {};
	info.structSize = Items::ItemInfoSize;
	CHECK(f.svc->getItemInfo(f.Ctx(), h, &info) == Result::Success);
	CHECK_EQ(info.structSize, Items::ItemInfoSize);
	CHECK_EQ(info.handle, h);
	CHECK_EQ(info.code, CodeArrows);
	CHECK(info.container == Items::ItemContainer::Inventory);
	CHECK_EQ(info.quantity, 40);
	CHECK_EQ(info.x, 1);
	CHECK_EQ(info.y, 2);
	CHECK_EQ(info.stateFlags, 1u);
	CHECK_EQ(info.sharedStashPage, UINT32_MAX);

	FakeItem& stashed = f.game.Store(f.game.Add(CodeRing), f.game.stashUnit->inventory, PageStash, 0, 0);
	Items::ItemInfo s {};
	s.structSize = Items::ItemInfoSize;
	CHECK(f.svc->getItemInfo(f.Ctx(), f.Handle(stashed), &s) == Result::Success);
	CHECK(s.container == Items::ItemContainer::SharedStash);
	CHECK_EQ(s.sharedStashPage, 0u);
}

GAMEDATA_TEST(GetItemInfoHandleErrors) {
	Fixture   f;
	auto&     other = f.host.AddOwner("test.other");
	FakeItem& item  = f.game.Store(f.game.Add(CodeRing), f.Inv(), 0, 0, 0);
	Items::ItemInfo info {};
	info.structSize = 0x1234; // larger than needed is fine; only copied on success
	CHECK(f.svc->getItemInfo(f.Ctx(), f.Handle(item, &other), &info) == Result::OwnerMismatch);
	CHECK_EQ(info.structSize, 0x1234u);
	CHECK(f.svc->getItemInfo(f.Ctx(), 0xdead, &info) == Result::StaleHandle);
	const auto h = f.Handle(item);
	item.alive   = false;
	CHECK(f.svc->getItemInfo(f.Ctx(), h, &info) == Result::StaleHandle);
	item.alive = true;
	f.host.runtime.sessionToken++;
	CHECK(f.svc->getItemInfo(f.Ctx(), h, &info) == Result::StaleHandle);
	auto& loading = f.host.AddOwner("test.loading", false);
	CHECK(f.svc->getItemInfo(&loading.context, h, &info) == Result::OwnerInactive);
}

// ---------------------------------------------------------------------------
// Mutation session.

GAMEDATA_TEST(SessionResults) {
	Fixture f;
	auto    spec = Spec(CodeRing);
	D2RL::ItemHandle out = 0;
	CHECK(f.svc->createItem(f.Ctx(), 0, &spec, &out) == Result::InvalidArgument);
	CHECK(f.svc->createItem(nullptr, f.player, &spec, &out) == Result::InvalidArgument);
	f.game.authoritative = false;
	CHECK(Create(f, spec, &out) == Result::NotAuthoritative);
	f.game.authoritative      = true;
	f.host.runtime.gameThread = false;
	CHECK(Create(f, spec, &out) == Result::Busy);
	f.host.runtime.gameThread    = true;
	f.host.runtime.scheduledGame = nullptr;
	CHECK(Create(f, spec, &out) == Result::Busy);
	f.host.runtime.scheduledGame = &f.host.runtime;
	auto& loading = f.host.AddOwner("test.loading", false);
	CHECK(f.svc->createItem(&loading.context, f.player, &spec, &out) == Result::OwnerInactive);
	auto& other = f.host.AddOwner("test.other");
	const auto foreign = f.host.Services().Handles().AcquirePlayer(other.key, f.game.player->id);
	CHECK(f.svc->createItem(f.Ctx(), foreign, &spec, &out) == Result::OwnerMismatch);
	CHECK(f.svc->createItem(f.Ctx(), 0x777, &spec, &out) == Result::StaleHandle);
	f.game.bindFails = true;
	CHECK(Create(f, spec, &out) == Result::Unavailable);
	f.game.bindFails = false;
	f.host.runtime.sessionToken++;
	CHECK(Create(f, spec, &out) == Result::StaleHandle);
	CHECK_EQ(out, 0ull);
}

GAMEDATA_TEST(OwnerTeardown) {
	Fixture   f;
	FakeItem& item = f.game.Store(f.game.Add(CodeRing), f.Inv(), 0, 0, 0);
	const auto h   = f.Handle(item);
	// Quiesce drops the owner's player and item handles.
	const size_t before = f.host.Services().Handles().Count();
	CHECK(before >= 2);
	f.host.Quiesce(f.owner);
	CHECK_EQ(f.host.Services().Handles().Count(), before - 2);
	Items::ItemInfo info {};
	info.structSize = Items::ItemInfoSize;
	CHECK(f.svc->getItemInfo(f.Ctx(), h, &info) == Result::OwnerInactive);
	CHECK(f.svc->destroyItem(f.Ctx(), f.player, h, Items::SocketedItemPolicy::RejectIfNotEmpty) == Result::OwnerInactive);
	f.host.Unload(f.owner);
	CHECK_EQ(f.host.Services().Handles().Count(), before - 2);
	CHECK(item.alive);
}

// ---------------------------------------------------------------------------
// createItem.

GAMEDATA_TEST(CreateValidation) {
	Fixture f;
	CHECK(f.svc->createItem(f.Ctx(), f.player, nullptr, nullptr) == Result::InvalidArgument);
	D2RL::ItemHandle out = 5;
	CHECK(f.svc->createItem(f.Ctx(), f.player, nullptr, &out) == Result::InvalidArgument);
	CHECK_EQ(out, 0ull);
	const auto expect = [&](Result expected, auto mutate) {
		auto spec = Spec(CodeSword);
		mutate(spec);
		CHECK(CreateCode(f, spec) == expected);
	};
	using S = Items::ItemCreateSpec;
	expect(Result::InvalidArgument, [](S& s) { s.structSize = Items::ItemCreateSpecRequiredSize - 1; });
	expect(Result::InvalidArgument, [](S& s) { s.destination.structSize = 31; });
	expect(Result::InvalidArgument, [](S& s) { s.destination.container = Items::ItemContainer::SharedStash; s.destination.structSize = 32; });
	expect(Result::InvalidArgument, [](S& s) { s.destination.container = Items::ItemContainer::SharedStash; s.structSize = 120; });
	expect(Result::InvalidArgument, [](S& s) { s.propertyCount = 65; });
	expect(Result::InvalidArgument, [](S& s) { s.propertyCount = 1; });
	expect(Result::CallbackFault, [](S& s) { s.propertyCount = 1; s.properties = reinterpret_cast<const Items::PropertySpec*>(uintptr_t {0x10}); });
	expect(Result::InvalidArgument, [](S& s) { s.flags = 2; });
	expect(Result::InvalidArgument, [](S& s) { s.destination.flags = 1; });
	expect(Result::InvalidArgument, [](S& s) { s.flags = 1; });
	expect(Result::InvalidArgument, [](S& s) { s.code = 0; });
	expect(Result::InvalidArgument, [](S& s) { s.itemLevel = 0; });
	expect(Result::InvalidArgument, [](S& s) { s.itemLevel = 0x80000000; });
	expect(Result::InvalidArgument, [](S& s) { s.quantity = 0xfffffffe; });
	expect(Result::InvalidArgument, [](S& s) { s.socketCount = 7; });
	expect(Result::InvalidArgument, [](S& s) { s.stateFlags = 4; });
	expect(Result::InvalidArgument, [](S& s) { s.quality = Items::Quality::Unknown; });
	expect(Result::InvalidArgument, [](S& s) { s.quality = static_cast<Items::Quality>(9); });
	expect(Result::InvalidArgument, [](S& s) { s.seedMode = static_cast<Items::SeedMode>(2); });
	expect(Result::InvalidArgument, [](S& s) { s.itemSeed = 5; });
	expect(Result::Unsupported, [](S& s) { s.destination.container = static_cast<Items::ItemContainer>(11); });
	expect(Result::Unsupported, [](S& s) { s.destination.container = Items::ItemContainer::Equipment; });
	expect(Result::Unsupported, [](S& s) { s.destination.container = Items::ItemContainer::Belt; });
	expect(Result::InvalidArgument, [](S& s) { s.destination.placement = static_cast<Items::Placement>(2); });
	expect(Result::InvalidArgument, [](S& s) { s.destination.container = Items::ItemContainer::CustomPage; });
	expect(Result::InvalidArgument, [](S& s) { s.destination.customPageHandle = 9; });
	expect(Result::NotFound, [](S& s) { s.code = Items::MakeItemCode("zzz"); });
	expect(Result::InvalidArgument, [](S& s) { s.prefixIds[0] = 10; });   // a suffix id in a prefix slot
	expect(Result::InvalidArgument, [](S& s) { s.prefixIds[1] = 21; });   // past the prefixes
	expect(Result::InvalidArgument, [](S& s) { s.suffixIds[0] = 11; });
	expect(Result::InvalidArgument, [](S& s) { s.qualityRecordId = 1; }); // record only with Set/Unique
	expect(Result::InvalidArgument, [](S& s) { s.quality = Items::Quality::Set; s.qualityRecordId = 20; });
	expect(Result::InvalidArgument, [](S& s) { s.destination.container = Items::ItemContainer::Ground; s.destination.placement = Items::Placement::Exact; s.destination.x = 0x80000000; });
	static const Items::PropertySpec bad[] = {{100, 0, 1, 1}};
	expect(Result::InvalidArgument, [](S& s) { s.propertyCount = 1; s.properties = bad; });
	static const Items::PropertySpec inverted[] = {{3, 0, 5, 1}};
	expect(Result::InvalidArgument, [](S& s) { s.propertyCount = 1; s.properties = inverted; });
	f.game.tablesMissing = true;
	expect(Result::Unavailable, [](S&) {});
	f.game.tablesMissing = false;
	CHECK(f.game.items.empty());
}

GAMEDATA_TEST(CreateInInventory) {
	Fixture f;
	auto    spec = Spec(CodeSword);
	spec.stateFlags = Items::ItemStateIdentified;
	static const Items::PropertySpec props[] = {{3, 0, 7, 9}};
	spec.propertyCount = 1;
	spec.properties    = props;
	spec.durability    = 20;
	spec.socketCount   = 2;
	D2RL::ItemHandle out = 0;
	CHECK(Create(f, spec, &out) == Result::Success);
	FakeItem* item = f.Find(out);
	CHECK(item != nullptr);
	CHECK_EQ(item->x, 0);
	CHECK_EQ(item->y, 0);
	CHECK((item->flags & ItemFlagIdentified) != 0);
	CHECK_EQ(item->stats[StatDurability], 20);
	CHECK_EQ(item->stats[StatSockets], 2);
	CHECK_EQ(item->stats[1003], 7);
	CHECK_EQ(f.game.syncs, 1);
	CHECK(!f.game.actions.empty() && f.game.actions.back() == 1);
	D2RL::ItemHandle second = 0;
	CHECK(Create(f, spec, &second) == Result::Success);
	CHECK_EQ(f.Find(second)->x, 1); // first fit, row-major, 1x3 sword
	spec.destination.placement = Items::Placement::Exact;
	spec.destination.x         = 1;
	CHECK(CreateCode(f, spec) == Result::Conflict);
	CHECK_EQ(f.Inv().items.size(), 2u);
	CHECK(!f.game.items.back().alive); // the rejected item was destroyed
}

GAMEDATA_TEST(CreateQuantityAndChecks) {
	Fixture f;
	auto    spec = Spec(CodeArrows);
	spec.quantity = 300;
	D2RL::ItemHandle out = 0;
	CHECK(Create(f, spec, &out) == Result::Success);
	CHECK_EQ(f.Find(out)->stats[StatQuantity], 300);
	spec.quantity = 501;
	CHECK(CreateCode(f, spec) == Result::InvalidArgument);
	CHECK(!f.game.items.back().alive);
	auto gold     = Spec(CodeGold);
	gold.quantity = 0;
	CHECK(CreateCode(f, gold) == Result::InvalidArgument);
	gold.quantity = 1000;
	CHECK(Create(f, gold, &out) == Result::Success);
	CHECK_EQ(f.Find(out)->stats[StatGold], 1000);
	auto ring       = Spec(CodeRing);
	ring.durability = 5; // ring has no durability
	CHECK(CreateCode(f, ring) == Result::InvalidArgument);
	ring.durability  = Items::DefaultValue;
	ring.stateFlags  = Items::ItemStateEthereal;
	CHECK(Create(f, ring, &out) == Result::Success);
	f.game.spawnSkewLevel = true;
	ring.stateFlags       = 0;
	CHECK(CreateCode(f, ring) == Result::Unsupported); // verifyCreatedItem
	f.game.spawnSkewLevel = false;
	f.game.spawnFails     = true;
	CHECK(CreateCode(f, ring) == Result::Unavailable);
}

GAMEDATA_TEST(CreateDeterministicAndAffixes) {
	Fixture f;
	auto    spec        = Spec(CodeRing);
	spec.quality        = Items::Quality::Magic;
	spec.prefixIds[0]   = 12;
	spec.suffixIds[0]   = 3;
	spec.seedMode       = Items::SeedMode::Deterministic;
	spec.generationSeed = 99;
	spec.itemSeed       = 77;
	D2RL::ItemHandle out = 0;
	CHECK(Create(f, spec, &out) == Result::Success);
	FakeItem* item = f.Find(out);
	CHECK_EQ(item->prefixes[0], 12u);
	CHECK_EQ(item->suffixes[0], 3u);
	CHECK_EQ(item->genSeed, 99u);
	spec.seedMode       = Items::SeedMode::Random;
	spec.generationSeed = 0;
	spec.itemSeed       = 0;
	CHECK(Create(f, spec, &out) == Result::Success);
	CHECK_EQ(f.Find(out)->genSeed, 1u); // drawn from the game seed
}

GAMEDATA_TEST(CreateUniqueBitmap) {
	Fixture f;
	auto    spec        = Spec(CodeRing);
	spec.quality        = Items::Quality::Unique;
	spec.qualityRecordId = 9;
	CHECK(CreateCode(f, spec) == Result::Success);
	CHECK((f.game.bitmap[1] & 0x02) != 0);
	CHECK(CreateCode(f, spec) == Result::Conflict);
	spec.flags = 1; // AllowDuplicateUnique
	CHECK(CreateCode(f, spec) == Result::Success);
	spec.qualityRecordId = 10;
	f.game.spawnFails    = true;
	CHECK(CreateCode(f, spec) == Result::Unavailable);
	CHECK((f.game.bitmap[1] & 0x04) == 0); // restored
	f.game.spawnFails = false;
	spec.qualityRecordId = 11;
	spec.destination.container = Items::ItemContainer::Cursor;
	f.game.OnCursor(f.game.Add(CodeRing));
	CHECK(CreateCode(f, spec) == Result::Conflict); // cursor occupied; rollback restores the bitmap
	CHECK((f.game.bitmap[1] & 0x08) == 0);
}

GAMEDATA_TEST(CreateDestinations) {
	Fixture f;
	D2RL::ItemHandle out = 0;
	auto cursor = Spec(CodeRing, Items::ItemContainer::Cursor);
	CHECK(Create(f, cursor, &out) == Result::Success);
	CHECK(f.Inv().cursor == f.Find(out));
	CHECK(CreateCode(f, cursor) == Result::Conflict);
	f.game.setModeFails = true;
	f.Inv().cursor->inv = nullptr;
	f.Inv().cursor      = nullptr;
	CHECK(CreateCode(f, cursor) == Result::Unavailable);
	f.game.setModeFails = false;

	auto ground = Spec(CodeRing, Items::ItemContainer::Ground);
	CHECK(Create(f, ground, &out) == Result::Success);
	CHECK(f.Find(out)->ground && f.Find(out)->x == 5);
	CHECK(!f.game.actions.empty() && f.game.actions.back() == 1);

	auto cube = Spec(CodeSword, Items::ItemContainer::Cube);
	CHECK(Create(f, cube, &out) == Result::Success);
	CHECK_EQ(f.Find(out)->page, PageCube);
	auto stash = Spec(CodeSword, Items::ItemContainer::PersonalStash);
	CHECK(Create(f, stash, &out) == Result::Success);
	CHECK_EQ(f.Find(out)->page, PageStash);

	auto shared = Spec(CodeRing, Items::ItemContainer::SharedStash);
	shared.destination.sharedStashPage = 3;
	CHECK(CreateCode(f, shared) == Result::NotFound);
	shared.destination.sharedStashPage = 0;
	const int marks = f.game.marks;
	CHECK(Create(f, shared, &out) == Result::Success);
	CHECK(f.Find(out)->inv == &f.game.stashUnit->inventory);
	CHECK_EQ(f.game.marks - marks, 2); // player and stash unit

	auto custom = Spec(CodeRing, Items::ItemContainer::CustomPage);
	custom.destination.customPageHandle = 44;
	CHECK(CreateCode(f, custom) == Result::Unavailable); // no page open
	f.game.customPage = {44, true, 2, 2};
	f.game.policyVerdict = 2;
	CHECK(CreateCode(f, custom) == Result::PolicyRejected);
	f.game.policyVerdict = 1;
	CHECK(Create(f, custom, &out) == Result::Success);
	CHECK_EQ(f.Find(out)->page, PageCustom);
	f.game.customPage = {44, true, 0, 2};
	CHECK(CreateCode(f, custom) == Result::Unsupported);
}

// ---------------------------------------------------------------------------
// editItem.

GAMEDATA_TEST(EditValidation) {
	Fixture   f;
	FakeItem& sword = f.game.Store(f.game.Add(CodeSword), f.Inv(), 0, 0, 0);
	const auto h    = f.Handle(sword);
	Items::ItemEdit e {Items::ItemEditSize, 0, Items::EditFieldBit(Items::EditField::ItemLevel), 0, 0, 0, 5, 0};
	CHECK(f.svc->editItem(f.Ctx(), f.player, h, nullptr) == Result::InvalidArgument);
	auto bad = e;
	bad.structSize = 31;
	CHECK(f.svc->editItem(f.Ctx(), f.player, h, &bad) == Result::InvalidArgument);
	bad = e, bad.flags = 1;
	CHECK(f.svc->editItem(f.Ctx(), f.player, h, &bad) == Result::InvalidArgument);
	bad = e, bad.fields = 0;
	CHECK(f.svc->editItem(f.Ctx(), f.player, h, &bad) == Result::InvalidArgument);
	bad = e, bad.fields = 0x40;
	CHECK(f.svc->editItem(f.Ctx(), f.player, h, &bad) == Result::InvalidArgument);
	bad = e, bad.stateFlags = 4;
	CHECK(f.svc->editItem(f.Ctx(), f.player, h, &bad) == Result::InvalidArgument);
	CHECK(f.svc->editItem(f.Ctx(), f.player, 0, &e) == Result::InvalidArgument);
	auto& other = f.host.AddOwner("test.other");
	CHECK(f.svc->editItem(f.Ctx(), f.player, f.Handle(sword, &other), &e) == Result::OwnerMismatch);
	FakeItem& foreign = f.game.Add(CodeRing);
	foreign.ownerId   = 55;
	f.game.Store(foreign, f.Inv(), 0, 3, 3);
	CHECK(f.svc->editItem(f.Ctx(), f.player, f.Handle(foreign), &e) == Result::OwnerMismatch);
	FakeItem& stashed = f.game.Store(f.game.Add(CodeRing), f.game.stashUnit->inventory, PageStash, 0, 0);
	CHECK(f.svc->editItem(f.Ctx(), f.player, f.Handle(stashed), &e) == Result::Unsupported);
	FakeItem& worn = f.game.Add(CodeRing);
	worn.forcedKind = 1;
	CHECK(f.svc->editItem(f.Ctx(), f.player, f.Handle(worn), &e) == Result::Unsupported);

	const auto expect = [&](Result expected, FakeItem& item, Items::ItemEdit edit) {
		CHECK(f.svc->editItem(f.Ctx(), f.player, f.Handle(item), &edit) == expected);
	};
	using Items::EditField;
	using Items::EditFieldBit;
	expect(Result::InvalidArgument, sword, {32, 0, EditFieldBit(EditField::ItemLevel), 0, 0, 0, 0, 0});
	expect(Result::Unsupported, sword, {32, 0, EditFieldBit(EditField::Quantity), 0, 2, 0, 0, 0}); // not stackable
	FakeItem& arrows = f.game.Store(f.game.Add(CodeArrows, 10), f.Inv(), 0, 1, 0);
	expect(Result::InvalidArgument, arrows, {32, 0, EditFieldBit(EditField::Quantity), 0, 0, 0, 0, 0});
	expect(Result::Unsupported, arrows, {32, 0, EditFieldBit(EditField::Quantity), 0, 501, 0, 0, 0});
	arrows.stats[StatQuantity] = 600;
	expect(Result::Unavailable, arrows, {32, 0, EditFieldBit(EditField::Quantity), 0, 5, 0, 0, 0});
	arrows.stats[StatQuantity] = 10;
	FakeItem& gold = f.game.Store(f.game.Add(CodeGold, 0), f.Inv(), 0, 2, 0);
	expect(Result::Unavailable, gold, {32, 0, EditFieldBit(EditField::Quantity), 0, 5, 0, 0, 0});
	gold.stats[StatGold] = 50;
	expect(Result::InvalidArgument, gold, {32, 0, EditFieldBit(EditField::Quantity), 0, 0, 0, 0, 0});
	expect(Result::InvalidArgument, arrows, {32, 0, EditFieldBit(EditField::Durability), 0, 0, 1, 0, 0});
	expect(Result::InvalidArgument, sword, {32, 0, EditFieldBit(EditField::Durability), 0, 0, 51, 0, 0});
	expect(Result::InvalidArgument, sword, {32, 0, EditFieldBit(EditField::Sockets), 0, 0, 0, 0, 7});
	sword.socketed = 2;
	expect(Result::InvalidArgument, sword, {32, 0, EditFieldBit(EditField::Sockets), 0, 0, 0, 0, 1});
	sword.socketed = 0;
	expect(Result::Unsupported, sword, {32, 0, EditFieldBit(EditField::Sockets), 0, 0, 0, 0, 5});
	sword.flags |= ItemFlagEthereal;
	expect(Result::Unsupported, sword, {32, 0, EditFieldBit(EditField::Ethereal), 0, 0, 0, 0, 0});
	CHECK_EQ(f.game.syncs, 0);
}

GAMEDATA_TEST(EditApplies) {
	Fixture   f;
	FakeItem& sword = f.game.Store(f.game.Add(CodeSword), f.Inv(), 0, 0, 0);
	using Items::EditField;
	using Items::EditFieldBit;
	Items::ItemEdit e {32, 0,
	                   EditFieldBit(EditField::Durability) | EditFieldBit(EditField::Identified) | EditFieldBit(EditField::ItemLevel)
	                       | EditFieldBit(EditField::Sockets) | EditFieldBit(EditField::Ethereal),
	                   Items::ItemStateIdentified | Items::ItemStateEthereal, 0, 33, 44, 3};
	CHECK(f.svc->editItem(f.Ctx(), f.player, f.Handle(sword), &e) == Result::Success);
	CHECK_EQ(sword.stats[StatDurability], 33);
	CHECK_EQ(sword.level, 44u);
	CHECK_EQ(sword.stats[StatSockets], 3);
	CHECK((sword.flags & (ItemFlagIdentified | ItemFlagEthereal | ItemFlagSocketed)) == (ItemFlagIdentified | ItemFlagEthereal | ItemFlagSocketed));
	CHECK_EQ(f.game.statSends, 2);
	CHECK_EQ(f.game.syncs, 1);
	e = {32, 0, EditFieldBit(EditField::Sockets), 0, 0, 0, 0, 0};
	CHECK(f.svc->editItem(f.Ctx(), f.player, f.Handle(sword), &e) == Result::Success);
	CHECK((sword.flags & ItemFlagSocketed) == 0);
	FakeItem& arrows = f.game.OnCursor(f.game.Add(CodeArrows, 10));
	e = {32, 0, EditFieldBit(EditField::Quantity), 0, 400, 0, 0, 0};
	CHECK(f.svc->editItem(f.Ctx(), f.player, f.Handle(arrows), &e) == Result::Success);
	CHECK_EQ(arrows.stats[StatQuantity], 400);
	CHECK_EQ(f.game.actions.back(), 0u); // cursor resend
	f.game.statsFrozen = true;
	e = {32, 0, EditFieldBit(EditField::Sockets), 0, 0, 0, 0, 0};
	sword.stats[StatSockets] = 2;
	CHECK(f.svc->editItem(f.Ctx(), f.player, f.Handle(sword), &e) == Result::Unsupported); // verify failed, no rollback
}

// ---------------------------------------------------------------------------
// destroyItem.

GAMEDATA_TEST(DestroyPaths) {
	Fixture f;
	auto    destroy = [&](FakeItem& item, Items::SocketedItemPolicy policy) {
        return f.svc->destroyItem(f.Ctx(), f.player, f.Handle(item), policy);
	};
	FakeItem& sword = f.game.Store(f.game.Add(CodeSword), f.Inv(), 0, 0, 0);
	CHECK(f.svc->destroyItem(f.Ctx(), f.player, f.Handle(sword), static_cast<Items::SocketedItemPolicy>(2)) == Result::InvalidArgument);
	CHECK(f.svc->destroyItem(f.Ctx(), f.player, 0, Items::SocketedItemPolicy::RejectIfNotEmpty) == Result::InvalidArgument);
	sword.socketed = 1;
	CHECK(destroy(sword, Items::SocketedItemPolicy::RejectIfNotEmpty) == Result::Conflict);
	CHECK(destroy(sword, Items::SocketedItemPolicy::DestroyContents) == Result::Success);
	CHECK(!sword.alive && f.Inv().items.empty());
	CHECK_EQ(f.game.actions.back(), 0x20u);
	CHECK_EQ(f.game.syncs, 1);

	FakeItem& onCursor = f.game.OnCursor(f.game.Add(CodeRing));
	CHECK(destroy(onCursor, Items::SocketedItemPolicy::RejectIfNotEmpty) == Result::Success);
	CHECK(!onCursor.alive && f.Inv().cursor == nullptr);
	CHECK_EQ(f.game.cursorCleared, 1);

	FakeItem& dropped = f.game.Add(CodeRing);
	dropped.ground    = true;
	dropped.mode      = 3;
	CHECK(destroy(dropped, Items::SocketedItemPolicy::RejectIfNotEmpty) == Result::Success);
	CHECK(!dropped.alive);
	CHECK_EQ(f.game.syncs, 2); // ground removal sends nothing and does not sync

	FakeItem& belt  = f.game.Add(CodeRing);
	belt.forcedKind = 2;
	CHECK(destroy(belt, Items::SocketedItemPolicy::RejectIfNotEmpty) == Result::Unsupported);
	FakeItem& stuck = f.game.Store(f.game.Add(CodeRing), f.Inv(), 0, 3, 3);
	f.game.removeFails = true;
	CHECK(destroy(stuck, Items::SocketedItemPolicy::RejectIfNotEmpty) == Result::Unavailable);
	CHECK(stuck.alive);
}

// ---------------------------------------------------------------------------
// executeTransaction.

GAMEDATA_TEST(TransactionValidation) {
	Fixture                  f;
	FakeItem&                arrows = f.game.Store(f.game.Add(CodeArrows, 10), f.Inv(), 0, 0, 0);
	Items::TransactionInput  input {f.Handle(arrows), 3, Items::SocketedItemPolicy::RejectIfNotEmpty};
	Items::ItemCreateSpec    out  = Spec(CodeRing);
	D2RL::ItemHandle         made[2] {};
	Items::Transaction       base {Items::TransactionSize, 0, f.player, 1, 1, &input, &out, made, 2, 0};
	Items::TransactionResult res {16, 9, 9, 9};
	CHECK(f.svc->executeTransaction(f.Ctx(), &base, nullptr) == Result::InvalidArgument);
	res.structSize = 15;
	CHECK(f.svc->executeTransaction(f.Ctx(), &base, &res) == Result::InvalidArgument);
	CHECK_EQ(res.outputCount, 9u);
	res.structSize = 16;
	CHECK(f.svc->executeTransaction(f.Ctx(), nullptr, &res) == Result::InvalidArgument);
	CHECK(res.flags == 0 && res.outputCount == 0);
	const auto expect = [&](Result expected, auto mutate) {
		auto tx = base;
		mutate(tx);
		Items::TransactionResult r {16, 0, 0, 0};
		CHECK(f.svc->executeTransaction(f.Ctx(), &tx, &r) == expected);
		CHECK_EQ(r.outputCount, 0u);
	};
	using T = Items::Transaction;
	expect(Result::InvalidArgument, [](T& t) { t.structSize = 55; });
	expect(Result::InvalidArgument, [](T& t) { t.flags = 1; });
	expect(Result::InvalidArgument, [](T& t) { t.reserved = 1; });
	expect(Result::InvalidArgument, [](T& t) { t.player = 0; });
	expect(Result::InvalidArgument, [](T& t) { t.inputCount = 0; });
	expect(Result::InvalidArgument, [](T& t) { t.inputCount = 65; });
	expect(Result::InvalidArgument, [](T& t) { t.inputs = nullptr; });
	expect(Result::InvalidArgument, [](T& t) { t.outputCount = 65; t.outputCapacity = 65; });
	expect(Result::InvalidArgument, [](T& t) { t.outputCapacity = 0; });
	expect(Result::InvalidArgument, [](T& t) { t.outputItems = nullptr; });
	expect(Result::CallbackFault, [](T& t) { t.inputs = reinterpret_cast<const Items::TransactionInput*>(uintptr_t {0x10}); });
	Items::ItemCreateSpec two[2] = {Spec(CodeRing), Spec(CodeRing)};
	two[1].structSize            = 124;
	expect(Result::InvalidArgument, [&](T& t) { t.outputs = two; t.outputCount = 2; }); // strides differ
	f.host.runtime.gameThread = false;
	expect(Result::Busy, [](T&) {});
	f.host.runtime.gameThread = true;

	Items::TransactionInput dup[2] = {input, input};
	expect(Result::InvalidArgument, [&](T& t) { t.inputs = dup; t.inputCount = 2; });
	Items::TransactionInput tooMany = {input.item, 11, Items::SocketedItemPolicy::RejectIfNotEmpty};
	expect(Result::InvalidArgument, [&](T& t) { t.inputs = &tooMany; });
	Items::TransactionInput zero = {input.item, 0, Items::SocketedItemPolicy::RejectIfNotEmpty};
	expect(Result::InvalidArgument, [&](T& t) { t.inputs = &zero; });
	Items::TransactionInput policy = {input.item, 1, static_cast<Items::SocketedItemPolicy>(2)};
	expect(Result::InvalidArgument, [&](T& t) { t.inputs = &policy; });
	FakeItem& sword = f.game.Store(f.game.Add(CodeSword), f.Inv(), 0, 3, 0);
	sword.socketed  = 1;
	Items::TransactionInput socketed = {f.Handle(sword), 1, Items::SocketedItemPolicy::RejectIfNotEmpty};
	expect(Result::Conflict, [&](T& t) { t.inputs = &socketed; });
	Items::TransactionInput stale = {0x9999, 1, Items::SocketedItemPolicy::RejectIfNotEmpty};
	expect(Result::StaleHandle, [&](T& t) { t.inputs = &stale; });
	FakeItem& worn = f.game.Add(CodeRing);
	worn.forcedKind = 1;
	Items::TransactionInput equipped = {f.Handle(worn), 1, Items::SocketedItemPolicy::RejectIfNotEmpty};
	expect(Result::Unsupported, [&](T& t) { t.inputs = &equipped; });
	CHECK_EQ(arrows.stats[StatQuantity], 10);
	CHECK(sword.alive && worn.alive);
}

GAMEDATA_TEST(TransactionCommits) {
	Fixture   f;
	FakeItem& arrows = f.game.Store(f.game.Add(CodeArrows, 10), f.Inv(), 0, 0, 0);
	FakeItem& ring   = f.game.Store(f.game.Add(CodeRing), f.Inv(), 0, 1, 0);
	Items::TransactionInput in[2] = {{f.Handle(arrows), 3, Items::SocketedItemPolicy::RejectIfNotEmpty},
	                                 {f.Handle(ring), 1, Items::SocketedItemPolicy::RejectIfNotEmpty}};
	Items::ItemCreateSpec outs[2] = {Spec(CodeSword), Spec(CodeGold, Items::ItemContainer::Cursor)};
	outs[1].quantity              = 25;
	D2RL::ItemHandle         made[2] {};
	Items::Transaction       tx {Items::TransactionSize, 0, f.player, 2, 2, in, outs, made, 2, 0};
	Items::TransactionResult res {16, 0, 0, 0};
	CHECK(f.svc->executeTransaction(f.Ctx(), &tx, &res) == Result::Success);
	CHECK_EQ(res.outputCount, 2u);
	CHECK_EQ(arrows.stats[StatQuantity], 7);
	CHECK(!ring.alive);
	CHECK(f.Find(made[0]) != nullptr && f.Find(made[0])->code == CodeSword);
	CHECK(f.Inv().cursor == f.Find(made[1]));
	CHECK_EQ(f.game.syncs, 1);
}

GAMEDATA_TEST(TransactionRollsBack) {
	Fixture   f;
	FakeItem& ring   = f.game.Store(f.game.Add(CodeRing), f.Inv(), 0, 3, 3);
	FakeItem& onHand = f.game.OnCursor(f.game.Add(CodeArrows, 5));
	Items::TransactionInput in[2] = {{f.Handle(ring), 1, Items::SocketedItemPolicy::RejectIfNotEmpty},
	                                 {f.Handle(onHand), 5, Items::SocketedItemPolicy::RejectIfNotEmpty}};
	// The second output does not fit: four 1x3 swords in a 4x4 grid leave no room.
	Items::ItemCreateSpec outs[5] = {Spec(CodeSword), Spec(CodeSword), Spec(CodeSword), Spec(CodeSword), Spec(CodeSword)};
	D2RL::ItemHandle         made[5] {};
	Items::Transaction       tx {Items::TransactionSize, 0, f.player, 2, 5, in, outs, made, 5, 0};
	Items::TransactionResult res {16, 0, 0, 0};
	const size_t             before = f.game.items.size();
	CHECK(f.svc->executeTransaction(f.Ctx(), &tx, &res) == Result::Conflict);
	CHECK_EQ(res.outputCount, 0u);
	CHECK(made[0] == 0 && made[4] == 0);
	CHECK(ring.alive && ring.inv == &f.Inv() && ring.x == 3 && ring.y == 3);
	CHECK(onHand.alive && f.Inv().cursor == &onHand);
	for (size_t i = before; i < f.game.items.size(); ++i) {
		CHECK(!f.game.items[i].alive);
	}
	CHECK(!f.host.log.Contains("CRITICAL"));

	// A spawn failure after the inputs were detached cannot restore a grid input when placement fails.
	f.game.spawnFails = false;
	Items::ItemCreateSpec bad[1] = {Spec(CodeSword, Items::ItemContainer::Inventory)};
	bad[0].destination.placement = Items::Placement::Exact;
	bad[0].destination.x         = 3;
	bad[0].destination.y         = 3; // 1x3 sword does not fit at the bottom row
	Items::TransactionInput only[1] = {in[0]};
	Items::Transaction      tx2 {Items::TransactionSize, 0, f.player, 1, 1, only, bad, made, 1, 0};
	f.game.placeFails = false;
	// Make the grid restore fail: PlaceInGrid fails for the rollback too.
	struct Toggle {
		FakeGame& g;
		~Toggle() { g.placeFails = false; }
	} toggle {f.game};
	f.game.placeFails = true;
	CHECK(f.svc->executeTransaction(f.Ctx(), &tx2, &res) == Result::Conflict);
	CHECK(f.host.log.Contains("CRITICAL: An item-service transaction could not restore every detached input."));
}

// ---------------------------------------------------------------------------
// editNativeItem.

GAMEDATA_TEST(EditNativeItemPaths) {
	Fixture   f;
	FakeItem& ring = f.game.Store(f.game.Add(CodeRing), f.Inv(), 0, 0, 0);
	const auto h   = f.Handle(ring);
	static void* seen = nullptr;
	static void* seenUser = nullptr;
	const Items::NativeItemEditCallback cb = [](const D2RL::PluginContext*, void* item, void* user) noexcept {
		seen     = item;
		seenUser = user;
	};
	CHECK(f.svc->editNativeItem(nullptr, h, cb, nullptr) == Result::InvalidArgument);
	CHECK(f.svc->editNativeItem(f.Ctx(), h, nullptr, nullptr) == Result::InvalidArgument);
	CHECK(f.svc->editNativeItem(f.Ctx(), h, cb, nullptr) == Result::Unsupported);
	f.host.Services().Items().SetNativeHooksResolver([](const D2RL::PluginContext*) { return true; });
	f.host.runtime.gameThread = false;
	CHECK(f.svc->editNativeItem(f.Ctx(), h, cb, nullptr) == Result::Busy);
	f.host.runtime.gameThread = true;
	auto& loading = f.host.AddOwner("test.loading", false);
	CHECK(f.svc->editNativeItem(&loading.context, h, cb, nullptr) == Result::OwnerInactive);
	CHECK(f.svc->editNativeItem(f.Ctx(), 0x999, cb, nullptr) == Result::StaleHandle);
	int user = 0;
	CHECK(f.svc->editNativeItem(f.Ctx(), h, cb, &user) == Result::Success);
	CHECK(seen == &ring && seenUser == &user);
	f.host.Services().Items().SetNativeHooksResolver(nullptr);
}

// ---------------------------------------------------------------------------
// executeExistingItemTransaction.

namespace {

Items::ExistingItemOperation Op(Items::ExistingItemOperationKind kind, D2RL::ItemHandle item) {
	Items::ExistingItemOperation op {};
	op.structSize = Items::ExistingItemOperationSize;
	op.kind       = kind;
	op.item       = item;
	return op;
}

Items::ExistingItemOperation Move(D2RL::ItemHandle item, Items::ItemContainer container, Items::Placement placement = Items::Placement::Automatic,
                                  uint32_t x = 0, uint32_t y = 0) {
	auto op                          = Op(Items::ExistingItemOperationKind::Move, item);
	op.move.destination.structSize   = Items::ItemDestinationSize;
	op.move.destination.container    = container;
	op.move.destination.placement    = placement;
	op.move.destination.x            = x;
	op.move.destination.y            = y;
	return op;
}

}

GAMEDATA_TEST(ExistingValidation) {
	Fixture   f;
	FakeItem& arrows = f.game.Store(f.game.Add(CodeArrows, 10), f.Inv(), 0, 0, 0);
	auto      debit  = Op(Items::ExistingItemOperationKind::Debit, f.Handle(arrows));
	debit.debit.quantity = 2;
	Items::ExistingItemTransaction       base {Items::ExistingItemTransactionSize, 0, f.player, 1, 0, &debit};
	Items::ExistingItemTransactionResult r {16, 5, 5, 5};
	CHECK(f.svc->executeExistingItemTransaction(f.Ctx(), &base, nullptr) == Result::InvalidArgument);
	r.structSize = 15;
	CHECK(f.svc->executeExistingItemTransaction(f.Ctx(), &base, &r) == Result::InvalidArgument);
	CHECK_EQ(r.failureIndex, 5u);
	r.structSize = 16;
	CHECK(f.svc->executeExistingItemTransaction(f.Ctx(), nullptr, &r) == Result::InvalidArgument);
	CHECK(r.committedOperationCount == 0 && r.failureIndex == Items::NoFailedOperation);
	const auto run = [&](Items::ExistingItemTransaction tx, uint32_t index) {
		Items::ExistingItemTransactionResult out {16, 0, 7, 7};
		const Result rc = f.svc->executeExistingItemTransaction(f.Ctx(), &tx, &out);
		CHECK_EQ(out.failureIndex, index);
		CHECK_EQ(out.committedOperationCount, 0u);
		return rc;
	};
	using T = Items::ExistingItemTransaction;
	const auto with = [&](auto mutate) {
		T tx = base;
		mutate(tx);
		return tx;
	};
	constexpr uint32_t None = Items::NoFailedOperation;
	CHECK(run(with([](T& t) { t.operations = nullptr; }), None) == Result::InvalidArgument);
	CHECK(run(with([](T& t) { t.operationCount = 0; }), None) == Result::InvalidArgument);
	CHECK(run(with([](T& t) { t.operationCount = 4097; }), None) == Result::InvalidArgument);
	CHECK(run(with([](T& t) { t.player = 0; }), None) == Result::InvalidArgument);
	CHECK(run(with([](T& t) { t.reserved = 1; }), None) == Result::InvalidArgument);
	CHECK(run(with([](T& t) { t.flags = 1; }), None) == Result::InvalidArgument);
	CHECK(run(with([](T& t) { t.structSize = 31; }), None) == Result::InvalidArgument);
	auto small       = debit;
	small.structSize = 55;
	CHECK(run(with([&](T& t) { t.operations = &small; }), None) == Result::InvalidArgument);
	f.host.runtime.gameThread = false;
	CHECK(run(base, None) == Result::Busy);
	f.host.runtime.gameThread = true;

	const auto one = [&](Items::ExistingItemOperation op) { return run(with([&](T& t) { t.operations = &op; }), 0); };
	auto       o   = debit;
	o.flags        = 1;
	CHECK(one(o) == Result::InvalidArgument);
	o          = debit;
	o.reserved = 1;
	CHECK(one(o) == Result::InvalidArgument);
	o      = debit;
	o.kind = static_cast<Items::ExistingItemOperationKind>(4);
	CHECK(one(o) == Result::InvalidArgument);
	o      = debit;
	o.item = 0;
	CHECK(one(o) == Result::InvalidArgument);
	o                = debit;
	o.debit.quantity = 10;
	CHECK(one(o) == Result::Unsupported); // must leave a positive quantity
	o.debit.quantity = 11;
	CHECK(one(o) == Result::InvalidArgument);
	o.debit.quantity = 0;
	CHECK(one(o) == Result::InvalidArgument);
	o = Op(Items::ExistingItemOperationKind::Edit, debit.item);
	CHECK(one(o) == Result::InvalidArgument); // no fields
	o.edit.fields = Items::EditFieldBit(Items::EditField::Quantity);
	CHECK(one(o) == Result::InvalidArgument);
	o.edit.fields     = Items::EditFieldBit(Items::EditField::ItemLevel);
	o.edit.stateFlags = 1;
	CHECK(one(o) == Result::InvalidArgument);
	o.edit.stateFlags = 0;
	o.edit.itemLevel  = 0;
	CHECK(one(o) == Result::InvalidArgument);
	o.edit.fields     = Items::EditFieldBit(Items::EditField::Durability);
	CHECK(one(o) == Result::InvalidArgument); // arrows have no durability
	o = Move(debit.item, Items::ItemContainer::SharedStash);
	o.structSize = 56;
	CHECK(run(with([&](T& t) { t.operations = &o; }), 0) == Result::InvalidArgument);
	o = Move(debit.item, Items::ItemContainer::Cursor);
	CHECK(one(o) == Result::Unsupported);
	o = Move(debit.item, Items::ItemContainer::Inventory);
	o.move.destination.customPageHandle = 5;
	CHECK(one(o) == Result::InvalidArgument);

	Items::ExistingItemOperation pair[2] = {debit, debit};
	CHECK(run(with([&](T& t) { t.operations = pair; t.operationCount = 2; }), 1) == Result::InvalidArgument);
	CHECK_EQ(arrows.stats[StatQuantity], 10);
}

GAMEDATA_TEST(ExistingCommits) {
	Fixture   f;
	FakeItem& arrows = f.game.Store(f.game.Add(CodeArrows, 10), f.Inv(), 0, 0, 0);
	FakeItem& sword  = f.game.OnCursor(f.game.Add(CodeSword));
	FakeItem& ring   = f.game.Store(f.game.Add(CodeRing), f.Inv(), 0, 1, 0);
	FakeItem& stash  = f.game.Store(f.game.Add(CodeRing), f.game.stashUnit->inventory, PageStash, 2, 2);
	ring.flags       = ItemFlagMoveMark;
	ring.pageByte    = 9;
	Items::ExistingItemOperation ops[4] = {Op(Items::ExistingItemOperationKind::Debit, f.Handle(arrows)),
	                                       Op(Items::ExistingItemOperationKind::Edit, f.Handle(sword)),
	                                       Move(f.Handle(ring), Items::ItemContainer::Cube, Items::Placement::Exact, 2, 3),
	                                       Move(f.Handle(stash), Items::ItemContainer::Inventory)};
	ops[0].debit.quantity = 4;
	ops[1].edit           = {Items::AllExistingItemEditFields, 1, 12, 30};
	Items::ExistingItemTransaction       tx {Items::ExistingItemTransactionSize, 0, f.player, 4, 0, ops};
	Items::ExistingItemTransactionResult r {16, 0, 0, 0};
	CHECK(f.svc->executeExistingItemTransaction(f.Ctx(), &tx, &r) == Result::Success);
	CHECK(r.committedOperationCount == 4 && r.failureIndex == Items::NoFailedOperation);
	CHECK_EQ(arrows.stats[StatQuantity], 6);
	CHECK(sword.stats[StatDurability] == 12 && sword.level == 30 && (sword.flags & ItemFlagIdentified) != 0);
	CHECK(ring.page == PageCube && ring.x == 2 && ring.y == 3 && ring.pageByte == 9 && (ring.flags & ItemFlagMoveMark) != 0);
	CHECK(stash.inv == &f.Inv() && stash.page == PageInventory && stash.x == 1 && stash.y == 0); // first fit: arrows hold 0,0, the ring left 1,0
	CHECK_EQ(f.game.syncs, 1);
}

GAMEDATA_TEST(ExistingPlanningAndRollback) {
	Fixture   f;
	FakeItem& a = f.game.Store(f.game.Add(CodeSword), f.Inv(), 0, 0, 0);
	FakeItem& b = f.game.Store(f.game.Add(CodeSword), f.Inv(), 0, 1, 0);
	// Swap columns 0 and 1: the planner lifts both before placing, so this succeeds.
	Items::ExistingItemOperation swap[2] = {Move(f.Handle(a), Items::ItemContainer::Inventory, Items::Placement::Exact, 1, 0),
	                                        Move(f.Handle(b), Items::ItemContainer::Inventory, Items::Placement::Exact, 0, 0)};
	Items::ExistingItemTransaction       tx {Items::ExistingItemTransactionSize, 0, f.player, 2, 0, swap};
	Items::ExistingItemTransactionResult r {16, 0, 0, 0};
	CHECK(f.svc->executeExistingItemTransaction(f.Ctx(), &tx, &r) == Result::Success);
	CHECK(a.x == 1 && b.x == 0);
	// Both into the same cell: the second fails with its index.
	Items::ExistingItemOperation clash[2] = {Move(f.Handle(a), Items::ItemContainer::Cube, Items::Placement::Exact, 0, 0),
	                                         Move(f.Handle(b), Items::ItemContainer::Cube, Items::Placement::Exact, 0, 1)};
	tx.operations = clash;
	CHECK(f.svc->executeExistingItemTransaction(f.Ctx(), &tx, &r) == Result::Conflict);
	CHECK_EQ(r.failureIndex, 1u);
	CHECK(a.page == PageInventory && b.page == PageInventory);
	// Native placement fails: moves roll back.
	Items::ExistingItemOperation one[1] = {Move(f.Handle(a), Items::ItemContainer::Cube)};
	tx.operations     = one;
	tx.operationCount = 1;
	f.game.placeFails = true;
	CHECK(f.svc->executeExistingItemTransaction(f.Ctx(), &tx, &r) == Result::Unavailable);
	CHECK(f.host.log.Contains("CRITICAL: An existing-item transaction could not restore every moved item."));
	f.game.placeFails = false;
	f.host.log.Clear();
	// Detach fails.
	f.game.Store(a, f.Inv(), PageInventory, 1, 0);
	f.game.removeFails = true;
	CHECK(f.svc->executeExistingItemTransaction(f.Ctx(), &tx, &r) == Result::Unavailable);
	CHECK_EQ(r.failureIndex, 0u);
	f.game.removeFails = false;
	// Verify fails after apply: the debit is rolled back.
	FakeItem& arrows = f.game.Store(f.game.Add(CodeArrows, 10), f.Inv(), PageCube, 0, 0);
	Items::ExistingItemOperation debit[1] = {Op(Items::ExistingItemOperationKind::Debit, f.Handle(arrows))};
	debit[0].debit.quantity = 3;
	tx.operations           = debit;
	f.game.statsFrozen      = true;
	CHECK(f.svc->executeExistingItemTransaction(f.Ctx(), &tx, &r) == Result::Unavailable);
	CHECK(r.failureIndex == 0 && arrows.stats[StatQuantity] == 10);
	CHECK(!f.host.log.Contains("CRITICAL")); // the unchanged stat restores cleanly
	f.game.statsFrozen = false;
}

GAMEDATA_TEST(ExistingCustomPage) {
	Fixture   f;
	FakeItem& ring    = f.game.Store(f.game.Add(CodeRing), f.Inv(), 0, 0, 0);
	auto      op      = Move(f.Handle(ring), Items::ItemContainer::CustomPage);
	op.move.destination.customPageHandle = 70;
	Items::ExistingItemTransaction       tx {Items::ExistingItemTransactionSize, 0, f.player, 1, 0, &op};
	Items::ExistingItemTransactionResult r {16, 0, 0, 0};
	CHECK(f.svc->executeExistingItemTransaction(f.Ctx(), &tx, &r) == Result::Unavailable); // page not open
	f.game.customPage    = {70, true, 3, 3};
	f.game.policyVerdict = 3;
	CHECK(f.svc->executeExistingItemTransaction(f.Ctx(), &tx, &r) == Result::PolicyRejected);
	f.game.policyVerdict = 1;
	CHECK(f.svc->executeExistingItemTransaction(f.Ctx(), &tx, &r) == Result::Success);
	CHECK(ring.page == PageCustom);
	auto back = Move(f.Handle(ring), Items::ItemContainer::Inventory);
	tx.operations = &back;
	CHECK(f.svc->executeExistingItemTransaction(f.Ctx(), &tx, &r) == Result::Success);
	CHECK(ring.page == PageInventory);
}

// ---------------------------------------------------------------------------
// splitStack.

GAMEDATA_TEST(SplitStackPaths) {
	Fixture   f;
	FakeItem& arrows = f.game.Store(f.game.Add(CodeArrows, 10), f.Inv(), 0, 2, 2);
	const auto h     = f.Handle(arrows);
	Items::SplitStackRequest q {Items::SplitStackRequestSize, 0, f.player, h, 4, 0};
	Items::SplitStackResult  r {24, 1, 1, 1, 1};
	CHECK(f.svc->splitStack(f.Ctx(), &q, nullptr) == Result::InvalidArgument);
	r.structSize = 23;
	CHECK(f.svc->splitStack(f.Ctx(), &q, &r) == Result::InvalidArgument);
	CHECK_EQ(r.remainingQuantity, 1u);
	r.structSize = 24;
	CHECK(f.svc->splitStack(f.Ctx(), nullptr, &r) == Result::InvalidArgument);
	CHECK(r.cursorItem == 0 && r.remainingQuantity == 0 && r.flags == 0);
	const auto expect = [&](Result expected, auto mutate) {
		auto request = q;
		mutate(request);
		Items::SplitStackResult out {24, 0, 0, 0, 0};
		CHECK(f.svc->splitStack(f.Ctx(), &request, &out) == expected);
		CHECK(out.cursorItem == 0);
	};
	using Q = Items::SplitStackRequest;
	expect(Result::InvalidArgument, [](Q& x) { x.sourceItem = 0; });
	expect(Result::InvalidArgument, [](Q& x) { x.quantity = 0; });
	expect(Result::InvalidArgument, [](Q& x) { x.reserved = 1; });
	expect(Result::InvalidArgument, [](Q& x) { x.flags = 1; });
	expect(Result::InvalidArgument, [](Q& x) { x.structSize = 31; });
	expect(Result::InvalidArgument, [](Q& x) { x.quantity = 10; });
	expect(Result::StaleHandle, [](Q& x) { x.sourceItem = 0x5555; });
	FakeItem& gold = f.game.Store(f.game.Add(CodeGold, 100), f.Inv(), 0, 0, 0);
	expect(Result::Unsupported, [&](Q& x) { x.sourceItem = f.Handle(gold); });
	FakeItem& ring = f.game.Store(f.game.Add(CodeRing), f.Inv(), 0, 1, 0);
	expect(Result::Unsupported, [&](Q& x) { x.sourceItem = f.Handle(ring); x.quantity = 1; });
	FakeItem& stashed = f.game.Store(f.game.Add(CodeArrows, 10), f.game.stashUnit->inventory, PageStash, 0, 0);
	expect(Result::Unsupported, [&](Q& x) { x.sourceItem = f.Handle(stashed); });
	f.game.cloneFails = true;
	expect(Result::Unavailable, [](Q&) {});
	CHECK((arrows.flags & 0x1) == 0); // the source flags survive the copy call
	f.game.cloneFails    = false;
	f.game.cloneSameGuid = true;
	const size_t count   = f.game.items.size();
	expect(Result::Unavailable, [](Q&) {});
	CHECK(!f.game.items[count].alive);
	f.game.cloneSameGuid = false;
	FakeItem& blocker = f.game.OnCursor(f.game.Add(CodeRing));
	expect(Result::Conflict, [](Q&) {});
	f.Inv().cursor = nullptr;
	blocker.inv    = nullptr;
	f.game.statsFrozen = true;
	expect(Result::Unavailable, [](Q&) {});
	f.game.statsFrozen = false;

	CHECK(f.svc->splitStack(f.Ctx(), &q, &r) == Result::Success);
	CHECK_EQ(r.remainingQuantity, 6u);
	CHECK_EQ(arrows.stats[StatQuantity], 6);
	FakeItem* copy = f.Find(r.cursorItem);
	CHECK(copy != nullptr && copy != &arrows && f.Inv().cursor == copy && copy->stats[StatQuantity] == 4);
	CHECK(f.Find(h) == &arrows);
	CHECK(!f.host.log.Contains("CRITICAL"));
}

// ---------------------------------------------------------------------------
// augmentItemAffix.

namespace {

Items::AffixAugmentRequest Augment(D2RL::PlayerHandle player, D2RL::ItemHandle item) {
	Items::AffixAugmentRequest rq {};
	rq.structSize = Items::AffixAugmentRequestSize;
	rq.player     = player;
	rq.item       = item;
	return rq;
}

FakeItem& Magic(Fixture& f) {
	FakeItem& ring   = f.game.Store(f.game.Add(CodeRing), f.Inv(), 0, 0, 0);
	ring.quality     = 4;
	ring.suffixes[0] = 2;
	return ring;
}

}

GAMEDATA_TEST(AffixWithoutCapabilityIsUnsupportedBeforeTheRequestIsRead) {
	for (const uint64_t caps : {0ull, 1ull}) {
		Fixture   f;
		FakeItem& ring      = Magic(f);
		auto      rq        = Augment(f.player, f.Handle(ring));
		f.game.capabilities = caps;
		const auto* svc    = f.host.Get<D2RL::ItemService>(f.owner);
		const auto  expect = [&](const D2RL::PluginContext* ctx, const Items::AffixAugmentRequest* request) {
			Items::AffixAugmentResult out {};
			out.structSize     = Items::AffixAugmentResultSize;
			out.appliedAffixId = 77;
			CHECK(svc->augmentItemAffix(ctx, request, &out) == Result::Unsupported);
			CHECK_EQ(out.appliedAffixId, 77u);
		};
		expect(f.Ctx(), &rq);
		expect(f.Ctx(), nullptr);
		expect(f.Ctx(), reinterpret_cast<const Items::AffixAugmentRequest*>(uintptr_t {1}));
		expect(nullptr, &rq);
		CHECK(svc->augmentItemAffix(f.Ctx(), &rq, nullptr) == Result::Unsupported);
		CHECK(svc->augmentItemAffix(f.Ctx(), &rq, reinterpret_cast<Items::AffixAugmentResult*>(uintptr_t {1})) == Result::Unsupported);
		f.host.runtime.gameThread = false;
		expect(f.Ctx(), &rq);
		CHECK_EQ(f.game.affixApplies, 0);
		CHECK(ring.suffixes[0] == 2 && ring.prefixes[0] == 0);
		// After unbind, the cached slot still fails closed without touching poisoned caller buffers.
		f.host.Services().Unbind();
		CHECK(svc->augmentItemAffix(f.Ctx(), reinterpret_cast<const Items::AffixAugmentRequest*>(uintptr_t {1}),
		                            reinterpret_cast<Items::AffixAugmentResult*>(uintptr_t {1})) == Result::Unavailable);
		CHECK(svc->augmentItemAffix(f.Ctx(), nullptr, nullptr) == Result::Unavailable);
	}
}

GAMEDATA_TEST(AffixValidation) {
	Fixture   f;
	FakeItem& ring = Magic(f);
	auto      base = Augment(f.player, f.Handle(ring));
	Items::AffixAugmentResult out {};
	out.structSize = 0x28;
	CHECK(f.svc->augmentItemAffix(f.Ctx(), &base, nullptr) == Result::InvalidArgument);
	out.structSize = 0x27;
	CHECK(f.svc->augmentItemAffix(f.Ctx(), &base, &out) == Result::InvalidArgument);
	out.structSize = 0x28;
	CHECK(f.svc->augmentItemAffix(f.Ctx(), nullptr, &out) == Result::InvalidArgument);
	CHECK(out.failure == Items::AffixAugmentFailure::InvalidRequest);
	const auto expect = [&](Result expected, Items::AffixAugmentFailure failure, auto mutate) {
		auto rq = base;
		mutate(rq);
		Items::AffixAugmentResult o {};
		o.structSize = 0x28;
		CHECK(f.svc->augmentItemAffix(f.Ctx(), &rq, &o) == expected);
		CHECK(o.failure == failure);
		CHECK(o.appliedAffixId == 0 && o.affixesAfter == 0);
		return o;
	};
	using A = Items::AffixAugmentRequest;
	using F = Items::AffixAugmentFailure;
	expect(Result::InvalidArgument, F::InvalidRequest, [](A& a) { a.item = 0; });
	expect(Result::InvalidArgument, F::InvalidRequest, [](A& a) { a.reserved = 1; });
	expect(Result::InvalidArgument, F::InvalidRequest, [](A& a) { a.flags = 1; });
	expect(Result::InvalidArgument, F::InvalidRequest, [](A& a) { a.structSize = 63; });
	expect(Result::InvalidArgument, F::InvalidRequest, [](A& a) { a.kind = static_cast<Items::AffixKind>(3); });
	expect(Result::InvalidArgument, F::InvalidRequest, [](A& a) { a.affixId = 3; });
	expect(Result::InvalidArgument, F::InvalidRequest, [](A& a) { a.selection = Items::AffixSelection::ExplicitId; a.affixId = 3; });
	expect(Result::InvalidArgument, F::InvalidRequest, [](A& a) { a.selection = Items::AffixSelection::ExplicitId; a.kind = Items::AffixKind::Prefix; });
	expect(Result::InvalidArgument, F::InvalidRequest, [](A& a) { a.selection = static_cast<Items::AffixSelection>(2); });
	f.host.runtime.gameThread = false;
	expect(Result::Busy, F::InvalidRequest, [](A&) {}); // session failures report InvalidRequest
	f.host.runtime.gameThread = true;
	expect(Result::StaleHandle, F::InvalidItem, [](A& a) { a.item = 0x4444; });
	FakeItem& plain = f.game.Store(f.game.Add(CodeRing), f.Inv(), 0, 1, 0);
	expect(Result::Unsupported, F::InvalidItem, [&](A& a) { a.item = f.Handle(plain); });
	FakeItem& worn = f.game.Add(CodeRing);
	worn.quality   = 6;
	worn.forcedKind = 1;
	expect(Result::Unsupported, F::InvalidItem, [&](A& a) { a.item = f.Handle(worn); });
	auto o = expect(Result::InvalidArgument, F::InvalidRequest, [](A& a) { a.maxPrefixes = 2; });
	CHECK_EQ(o.affixesBefore, 1u);
	expect(Result::InvalidArgument, F::InvalidRequest, [](A& a) { a.maxAffixes = 3; });
	FakeItem& jewel = f.game.Store(f.game.Add(CodeRing), f.Inv(), 0, 2, 0);
	jewel.quality   = 6;
	jewel.itemType  = 0x3a;
	expect(Result::InvalidArgument, F::InvalidRequest, [&](A& a) { a.item = f.Handle(jewel); a.maxAffixes = 5; });

	// Payment.
	expect(Result::InvalidArgument, F::PaymentFailed, [](A& a) { a.paymentQuantity = 1; });
	expect(Result::InvalidArgument, F::PaymentFailed, [&](A& a) { a.paymentItem = a.item; a.paymentQuantity = 1; });
	FakeItem& gold = f.game.Store(f.game.Add(CodeGold, 50), f.Inv(), 0, 3, 0);
	expect(Result::InvalidArgument, F::PaymentFailed, [&](A& a) { a.paymentItem = f.Handle(gold); a.paymentQuantity = 0; });
	expect(Result::InvalidArgument, F::PaymentFailed, [&](A& a) { a.paymentItem = f.Handle(gold); a.paymentQuantity = 51; });
	FakeItem& socketed = f.game.Store(f.game.Add(CodeSword), f.Inv(), 0, 3, 1);
	socketed.socketed  = 1;
	expect(Result::Conflict, F::PaymentFailed, [&](A& a) { a.paymentItem = f.Handle(socketed); a.paymentQuantity = 1; });
	FakeItem& stashed = f.game.Store(f.game.Add(CodeGold, 50), f.game.stashUnit->inventory, PageStash, 0, 0);
	expect(Result::Unsupported, F::PaymentFailed, [&](A& a) { a.paymentItem = f.Handle(stashed); a.paymentQuantity = 1; });
	CHECK_EQ(f.game.affixApplies, 0);
}

GAMEDATA_TEST(AffixAddsAndPays) {
	Fixture   f;
	FakeItem& ring = Magic(f);
	FakeItem& gold = f.game.Store(f.game.Add(CodeGold, 50), f.Inv(), 0, 3, 0);
	auto      rq   = Augment(f.player, f.Handle(ring));
	rq.paymentItem     = f.Handle(gold);
	rq.paymentQuantity = 20;
	Items::AffixAugmentResult out {};
	out.structSize = 0x28;
	CHECK(f.svc->augmentItemAffix(f.Ctx(), &rq, &out) == Result::Success);
	CHECK(out.failure == Items::AffixAugmentFailure::None);
	CHECK(out.appliedKind == Items::AffixKind::Prefix && out.appliedAffixId == 11 && out.appliedSlot == 0);
	CHECK(out.affixesBefore == 1 && out.affixesAfter == 2 && out.paymentConsumed == 20);
	CHECK_EQ(ring.prefixes[0], 11u);
	CHECK_EQ(gold.stats[StatGold], 30);
	CHECK_EQ(f.game.affixApplies, 2); // trial on the copy, then the item
	CHECK(f.game.items.back().alive == false); // the trial copy is gone
	// Now full: AtCapacity maps to Conflict.
	rq.paymentItem     = 0;
	rq.paymentQuantity = 0;
	CHECK(f.svc->augmentItemAffix(f.Ctx(), &rq, &out) == Result::Conflict);
	CHECK(out.failure == Items::AffixAugmentFailure::AtCapacity && out.affixesBefore == 2);

	// Whole payment, explicit suffix on a rare.
	FakeItem& rare = f.game.Store(f.game.Add(CodeRing), f.Inv(), PageCube, 0, 0);
	rare.quality   = 6;
	FakeItem& gem  = f.game.Store(f.game.Add(CodeRing), f.Inv(), PageCube, 1, 0);
	auto      ex   = Augment(f.player, f.Handle(rare));
	ex.selection       = Items::AffixSelection::ExplicitId;
	ex.kind            = Items::AffixKind::Suffix;
	ex.affixId         = 4;
	ex.paymentItem     = f.Handle(gem);
	ex.paymentQuantity = 1;
	CHECK(f.svc->augmentItemAffix(f.Ctx(), &ex, &out) == Result::Success);
	CHECK(out.appliedKind == Items::AffixKind::Suffix && out.appliedAffixId == 4 && !gem.alive);
	ex.affixId     = 26;
	ex.paymentItem = 0;
	ex.paymentQuantity = 0;
	CHECK(f.svc->augmentItemAffix(f.Ctx(), &ex, &out) == Result::InvalidArgument);
	CHECK(out.failure == Items::AffixAugmentFailure::UnknownAffix);
	ex.affixId = 12; // a prefix id on the suffix side
	CHECK(f.svc->augmentItemAffix(f.Ctx(), &ex, &out) == Result::Conflict);
	CHECK(out.failure == Items::AffixAugmentFailure::IneligibleAffix);
	f.game.affixFailure = Items::AffixAugmentFailure::NativeApplyFailed;
	CHECK(f.svc->augmentItemAffix(f.Ctx(), &ex, &out) == Result::Unavailable);
	CHECK(out.failure == Items::AffixAugmentFailure::NativeApplyFailed);
	f.game.affixFailure = Items::AffixAugmentFailure::None;
	f.game.affixNoStat  = true;
	ex.affixId          = 5;
	CHECK(f.svc->augmentItemAffix(f.Ctx(), &ex, &out) == Result::Unavailable);
	CHECK(out.failure == Items::AffixAugmentFailure::InvariantMismatch && rare.suffixes[1] == 0);
	CHECK(!f.host.log.Contains("blocked"));
}

GAMEDATA_TEST(AffixRealApplyMismatchRestoresPayment) {
	Fixture   f;
	FakeItem& ring = Magic(f);
	FakeItem& gold = f.game.Store(f.game.Add(CodeGold, 50), f.Inv(), 0, 3, 0);
	auto      rq   = Augment(f.player, f.Handle(ring));
	rq.paymentItem      = f.Handle(gold);
	rq.paymentQuantity  = 20;
	f.game.affixSkewReal = true;
	Items::AffixAugmentResult out {};
	out.structSize = 0x28;
	// The real apply picks a different affix than the trial; the item changed, so
	// rollback cannot be proven and the latch engages.
	CHECK(f.svc->augmentItemAffix(f.Ctx(), &rq, &out) == Result::Unavailable);
	CHECK(out.failure == Items::AffixAugmentFailure::RollbackFailed);
	CHECK_EQ(gold.stats[StatGold], 50);
	CHECK(f.host.log.Contains("An affix change could not prove a safe rollback. More affix changes are blocked until the next game session."));
}

GAMEDATA_TEST(AffixLatch) {
	Fixture   f;
	FakeItem& ring = Magic(f);
	auto      rq   = Augment(f.player, f.Handle(ring));
	Items::AffixAugmentResult out {};
	out.structSize       = 0x28;
	f.game.cloneIsSource = true;
	CHECK(f.svc->augmentItemAffix(f.Ctx(), &rq, &out) == Result::Unavailable);
	CHECK(out.failure == Items::AffixAugmentFailure::RollbackFailed && out.affixesBefore == 1);
	CHECK(f.host.log.Contains("OpenLoader did not get a separate item copy. Affix changes are blocked until the next game session."));
	f.game.cloneIsSource = false;
	CHECK(f.svc->augmentItemAffix(f.Ctx(), &rq, &out) == Result::Unavailable);
	CHECK(out.failure == Items::AffixAugmentFailure::RollbackFailed && out.affixesBefore == 0);
	// A new session advances the epoch and clears the latch; handles are re-acquired.
	f.host.runtime.sessionToken++;
	f.player = f.host.Services().Handles().AcquirePlayer(f.owner.key, f.game.player->id);
	rq       = Augment(f.player, f.Handle(ring));
	CHECK(f.svc->augmentItemAffix(f.Ctx(), &rq, &out) == Result::Success);
	// A clone that is not detached: VerifyClone warns and the copy is dropped.
	f.game.cloneFails = true;
	FakeItem& other   = Magic(f);
	other.x           = 2;
	auto again        = Augment(f.player, f.Handle(other));
	CHECK(f.svc->augmentItemAffix(f.Ctx(), &again, &out) == Result::Unavailable);
	CHECK(out.failure == Items::AffixAugmentFailure::NativeApplyFailed);
}

int main(int argc, char** argv) {
	return RunAll(argc, argv);
}
