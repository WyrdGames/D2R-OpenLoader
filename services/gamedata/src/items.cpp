// Item service (id 15). Table slots:
// getItemInfo
// createItem
// editItem
// destroyItem
// executeTransaction
// editNativeItem
// executeExistingItemTransaction
// splitStack
// augmentItemAffix
// getItemDetails
// getItemTooltip
// getItemPreviewTooltip
// Validation, staging, rollback and verification live here; every native
// step goes through ItemGame.

#include <openloader/gamedata/items.h>

#include <openloader/core/core.h>
#include <openloader/core/runtime.h>
#include <openloader/gamedata/gamedata.h>

#include "items_internal.h"

#include <algorithm>
#include <climits>
#include <cstring>
#include <excpt.h>

namespace openloader::gamedata {
namespace {

namespace Items = D2RL::Items;
using D2RL::ItemHandle;
using D2RL::PlayerHandle;
using D2RL::PluginContext;
using Items::Result;

constexpr uint32_t Ok               = 0;
constexpr uint32_t InvalidArgument  = 1;
constexpr uint32_t Unsupported      = 2;
constexpr uint32_t Unavailable      = 3;
constexpr uint32_t Conflict         = 4;
constexpr uint32_t NotFound         = 5;
constexpr uint32_t Busy             = 6;
constexpr uint32_t OwnerInactive    = 7;
constexpr uint32_t OwnerMismatch    = 8;
constexpr uint32_t StaleHandle      = 9;
constexpr uint32_t CallbackFault    = 10;
constexpr uint32_t PolicyRejected   = 11;
constexpr uint32_t NotAuthoritative = 12;

constexpr uint32_t ContainerCursor      = 2;
constexpr uint32_t ContainerInventory   = 4;
constexpr uint32_t ContainerCube        = 5;
constexpr uint32_t ContainerStash       = 7;
constexpr uint32_t ContainerSharedStash = 8;
constexpr uint32_t ContainerCustomPage  = 9;
constexpr uint32_t ContainerGround      = 10;

constexpr Result R(uint32_t code) noexcept {
	return static_cast<Result>(code);
}

// The property copy is guarded; a bad pointer is CallbackFault.
bool GuardedCopy(void* destination, const void* source, size_t size) noexcept {
	__try {
		std::memcpy(destination, source, size);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
	return true;
}

// The bound services of the active core.
struct Env {
	GameDataServices* services = nullptr;
	GameData          game;
	GameRuntime*      runtime = nullptr;
	GameUnits*        units   = nullptr;
	ItemGame*         items   = nullptr;

	[[nodiscard]] bool Bind() noexcept {
		services = GameDataServices::Current();
		if (services == nullptr) {
			return false;
		}
		game    = services->Game();
		runtime = game.runtime;
		units   = game.units;
		items   = game.items;
		return runtime != nullptr && units != nullptr && items != nullptr;
	}
	[[nodiscard]] ItemProvider&   Provider() const noexcept { return services->Items(); }
	[[nodiscard]] HandleRegistry& Handles() const noexcept { return services->Handles(); }
	[[nodiscard]] core::Core&     Core() const noexcept { return services->Core(); }
	void Log(core::LogLevel level, const char* text) const noexcept { services->Core().Log().Write(level, text); }
};

// session plus the owner use it holds.
struct Session : ItemSession {
	core::OwnerUse use;
	core::OwnerKey owner;
	uint32_t       playerId = 0;
};

// Player handle -> player unit.
uint32_t ResolvePlayerUnit(Env& env, const core::OwnerKey& owner, PlayerHandle handle, void*& unit) {
	HandleRegistry::Player record;
	switch (env.Handles().ResolvePlayer(owner, handle, record)) {
	case HandleRegistry::Status::Ok:
		break;
	case HandleRegistry::Status::OwnerMismatch:
		return OwnerMismatch;
	default:
		return StaleHandle;
	}
	unit = env.units->FindPlayer(record.unitId);
	return unit != nullptr ? Ok : StaleHandle;
}

uint32_t AcquireSession(Env& env, const PluginContext* ctx, PlayerHandle player, Session& session) {
	if (ctx == nullptr || player == 0) {
		return InvalidArgument;
	}
	if (!env.Bind()) {
		return Unavailable;
	}
	if (!env.items->Authoritative()) {
		return NotAuthoritative;
	}
	if (!env.runtime->OnGameThread()) {
		return Busy;
	}
	void* game = env.runtime->ScheduledGame();
	if (game == nullptr) {
		return Busy;
	}
	core::OwnerUse use = env.Core().Owners().Acquire(ctx, core::AcquirePolicy::Active);
	if (!use || use.Snapshot().state != core::OwnerState::Published) {
		return OwnerInactive;
	}
	void*          unit = nullptr;
	const uint32_t rc   = ResolvePlayerUnit(env, use.Snapshot().key, player, unit);
	if (rc != Ok) {
		return rc;
	}
	ItemSession bound;
	if (!env.items->BindSession(game, unit, bound)) {
		return Unavailable;
	}
	static_cast<ItemSession&>(session) = bound;
	session.owner                      = use.Snapshot().key;
	session.playerId                   = env.units->PlayerUnitId(unit);
	session.use                        = std::move(use);
	return Ok;
}

// Item handle -> item unit and the owning player's unit id.
uint32_t ResolveItemUnit(Env& env, const core::OwnerKey& owner, ItemHandle handle, void*& item, uint32_t& ownerId) {
	if (handle == 0) {
		return InvalidArgument;
	}
	HandleRegistry::Item record;
	switch (env.Handles().ResolveItem(owner, handle, record)) {
	case HandleRegistry::Status::Ok:
		break;
	case HandleRegistry::Status::OwnerMismatch:
		return OwnerMismatch;
	default:
		return StaleHandle;
	}
	ItemIdentity identity {record.unitId, record.seed0, record.seed1, record.ownerUnitId};
	item = env.units->FindItem(identity);
	if (item == nullptr) {
		return StaleHandle;
	}
	ownerId = record.ownerUnitId;
	if (ownerId == 0) {
		ItemIdentity current;
		if (env.units->ReadItemIdentity(item, current)) {
			ownerId = current.ownerUnitId;
		}
	}
	return Ok;
}

uint32_t ResolveOwnedItem(Env& env, const Session& session, ItemHandle handle, void*& item) {
	uint32_t       ownerId = 0;
	const uint32_t rc      = ResolveItemUnit(env, session.owner, handle, item, ownerId);
	if (rc != Ok) {
		return rc;
	}
	if (ownerId != session.playerId) {
		return OwnerMismatch;
	}
	void* inventory = env.items->OwnerInventory(item);
	return inventory != nullptr && inventory != session.inventory ? Unsupported : Ok;
}

// for a native item of the session player.
ItemHandle MintItemHandle(Env& env, const core::OwnerKey& owner, void* item, uint32_t ownerUnitId) {
	ItemIdentity identity;
	if (!env.units->ReadItemIdentity(item, identity)) {
		return 0;
	}
	return env.Handles().AcquireItem(owner, identity.unitId, identity.seed0, identity.seed1, ownerUnitId);
}

// The setter always returns 0, so the reference test is the mode it just wrote.
bool TrySetMode(ItemGame& items, void* item, int32_t mode) {
	items.SetMode(item, mode);
	return items.Mode(item) == mode;
}

void* Cursor(ItemGame& items, void* inventory) {
	return inventory != nullptr ? items.CursorItem(inventory) : nullptr;
}

uint32_t PackXY(uint32_t x, uint32_t y) {
	return (x & 0xffff) | (y << 16);
}

void SendCursorItem(ItemGame& items, const ItemSession& session, void* item) {
	items.SendItemAction(session.game, session.player, item, 0, 0x100000, 4, 0xff, 0, 0);
}

// Resend an item by its location.
uint32_t ResendByLocation(ItemGame& items, const ItemSession& session, void* item) {
	const ItemLocation loc = items.Location(item);
	if (loc.kind == LocationCursor) {
		SendCursorItem(items, session, item);
		return Ok;
	}
	if (loc.kind == LocationStored) {
		items.SendItemAction(session.game, session.player, item, 1, 2, 0, loc.page, loc.extra, PackXY(loc.x, loc.y));
		return Ok;
	}
	return Unsupported;
}

uint32_t LogicalQuantity(ItemGame& items, void* item, uint32_t& statId, uint32_t& quantity) {
	if (item == nullptr) {
		return InvalidArgument;
	}
	const bool    gold    = items.IsGold(item);
	statId                = gold ? StatGold : StatQuantity;
	const int64_t current = items.Stat(item, statId);
	if (gold) {
		if (current < 1 || current > INT32_MAX) {
			return Unavailable;
		}
		quantity = static_cast<uint32_t>(current);
		return Ok;
	}
	const int32_t maxStack = items.MaxStack(item);
	if (maxStack < 1) {
		quantity = 1;
		return Ok;
	}
	if (current > maxStack || current < 1) {
		return Unavailable;
	}
	quantity = static_cast<uint32_t>(current);
	return Ok;
}

// ---------------------------------------------------------------------------
// Staged creation.

struct CreateSpec {
	Items::ItemCreateSpec            spec {};
	std::vector<Items::PropertySpec> properties;
};

struct Staged {
	void*                         item          = nullptr;
	void*                         owner         = nullptr; // stash unit for shared-stash pages
	void*                         inventory     = nullptr;
	uint32_t                      container     = 0;
	uint8_t                       page          = 0xff;
	int32_t                       grid          = -1;
	uint32_t                      x             = 0;
	uint32_t                      y             = 0;
	bool                          placed        = false;
	bool                          snapshotValid = false;
	std::array<uint8_t, 0x200>    snapshot {};
};

// Copies a plugin ItemCreateSpec ( output loop).
// stride is the size actually present; the copy is min(stride, 0x80) bytes.
uint32_t CopyCreateSpec(const Items::ItemCreateSpec* source, uint32_t size, CreateSpec& out) {
	std::memset(&out.spec, 0, sizeof(out.spec));
	std::memcpy(&out.spec, source, std::min<uint32_t>(size, sizeof(Items::ItemCreateSpec)));
	const auto& s = out.spec;
	if (s.destination.structSize < Items::ItemDestinationRequiredSize) {
		return InvalidArgument;
	}
	if (s.destination.container == Items::ItemContainer::SharedStash
	    && (s.destination.structSize < Items::ItemDestinationSharedStashPageFieldEnd
	        || size < Items::ItemCreateSpecSharedStashPageFieldEnd)) {
		return InvalidArgument;
	}
	if (s.propertyCount > Items::MaxProperties) {
		return InvalidArgument;
	}
	if (s.propertyCount != 0 && s.properties == nullptr) {
		return InvalidArgument;
	}
	out.properties.resize(s.propertyCount);
	if (s.propertyCount != 0
	    && !GuardedCopy(out.properties.data(), s.properties, sizeof(Items::PropertySpec) * s.propertyCount)) {
		return CallbackFault;
	}
	out.spec.properties = out.properties.data();
	return Ok;
}

uint32_t ValidateAffixes(const ItemTableInfo& tables, const Items::ItemCreateSpec& s, uint32_t prefixes[3],
                         uint32_t suffixes[3]) {
	uint32_t S = 0;
	uint32_t P = 0;
	if (tables.affixRows != 0) {
		if (!tables.affixLayout) {
			return Unavailable;
		}
		S = tables.suffixRows;
		P = tables.prefixRows;
	}
	for (int i = 0; i < 3; ++i) {
		const uint32_t p = s.prefixIds[i];
		prefixes[i]      = 0;
		if (p != 0) {
			if (p <= S || p - S > P) {
				return InvalidArgument;
			}
			prefixes[i] = p - S;
		}
		const uint32_t x = s.suffixIds[i];
		suffixes[i]      = 0;
		if (x != 0) {
			if (static_cast<int32_t>(x) < 0 || x > S) {
				return InvalidArgument;
			}
			suffixes[i] = x;
		}
	}
	return Ok;
}

void DestroyUnit(ItemGame& items, void* game, void* item) {
	if (items.Mode(item) == LocationGround) {
		items.RemoveGroundItem(game, item);
	} else {
		items.FreeItem(game, item);
	}
}

uint32_t VerifyCreated(ItemGame& items, void* item, const Items::ItemCreateSpec& s) {
	if (!items.HasItemData(item)) {
		return Unsupported;
	}
	if (items.Quality(item) != static_cast<uint32_t>(s.quality) || items.ItemLevel(item) != s.itemLevel) {
		return Unsupported;
	}
	if (s.qualityRecordId != Items::RandomQualityRecord && items.QualityRecord(item) != s.qualityRecordId) {
		return Unsupported;
	}
	for (uint32_t i = 0; i < 3; ++i) {
		if (s.prefixIds[i] != 0 && items.Prefix(item, i) != s.prefixIds[i]) {
			return Unsupported;
		}
		if (s.suffixIds[i] != 0 && items.Suffix(item, i) != s.suffixIds[i]) {
			return Unsupported;
		}
	}
	if (s.seedMode == Items::SeedMode::Deterministic
	    && (items.GenerationSeed(item) != s.generationSeed || items.ItemSeed(item) != s.itemSeed)) {
		return Unsupported;
	}
	return Ok;
}

uint32_t ValidateAndSpawn(ItemGame& items, const ItemSession& session, const CreateSpec& cs, Staged& st) {
	const auto& s = cs.spec;
	if (s.flags > Items::AllItemCreateFlags || s.destination.flags != 0 || s.destination.reserved != 0) {
		return InvalidArgument;
	}
	if (s.flags != 0 && s.quality != Items::Quality::Unique) {
		return InvalidArgument;
	}
	if (s.code == 0 || static_cast<int32_t>(s.itemLevel) < 1) {
		return InvalidArgument;
	}
	const uint32_t quality = static_cast<uint32_t>(s.quality);
	if (static_cast<int32_t>(s.quantity) < -1 || static_cast<int32_t>(s.durability) < -1 || s.socketCount > 6
	    || s.stateFlags > Items::AllItemStates || quality - 1 > 7) {
		return InvalidArgument;
	}
	const uint32_t seedMode = static_cast<uint32_t>(s.seedMode);
	if (seedMode > 1) {
		return InvalidArgument;
	}
	if (seedMode == 0 && (s.itemSeed != 0 || s.generationSeed != 0)) {
		return InvalidArgument;
	}
	const uint32_t c = static_cast<uint32_t>(s.destination.container);
	if (c > ContainerGround || ((0x7b4u >> c) & 1) == 0) {
		return Unsupported;
	}
	if (static_cast<uint32_t>(s.destination.placement) > 1) {
		return InvalidArgument;
	}
	if ((c == ContainerCustomPage) == (s.destination.customPageHandle == 0)) {
		return InvalidArgument;
	}

	ItemTableInfo tables;
	if (!items.Tables(session.player, tables)) {
		return Unavailable;
	}
	uint32_t classId = 0;
	if (!items.FindItemClass(session.player, s.code, classId)) {
		return NotFound;
	}
	uint32_t prefixes[3] {};
	uint32_t suffixes[3] {};
	if (const uint32_t rc = ValidateAffixes(tables, s, prefixes, suffixes); rc != Ok) {
		return rc;
	}
	for (const auto& property : cs.properties) {
		if (static_cast<int32_t>(property.propertyId) < 0 || property.propertyId >= tables.propertyRows) {
			return InvalidArgument;
		}
		if (property.maximum < property.minimum) {
			return InvalidArgument;
		}
	}
	if (s.qualityRecordId != Items::RandomQualityRecord) {
		uint64_t rows = 0;
		if (s.quality == Items::Quality::Set) {
			rows = tables.setRows;
		} else if (s.quality == Items::Quality::Unique) {
			rows = tables.uniqueRows;
		} else {
			return InvalidArgument;
		}
		if (s.qualityRecordId >= rows) {
			return InvalidArgument;
		}
	}
	if (classId > 0x7fffffff) {
		return Unavailable;
	}
	uint8_t*   bitmap       = items.UniqueBitmap(session.game);
	const bool forcedUnique = s.qualityRecordId != Items::RandomQualityRecord && s.quality == Items::Quality::Unique;
	const bool allowDup     = (s.flags & Items::ItemCreateFlagBit(Items::ItemCreateFlag::AllowDuplicateUnique)) != 0;
	if (!allowDup && forcedUnique && s.qualityRecordId < 0x1000 && bitmap != nullptr
	    && (bitmap[s.qualityRecordId >> 3] & (1u << (s.qualityRecordId & 7))) != 0) {
		return Conflict;
	}

	NativeItemCreate block;
	block.source    = session.player;
	block.game      = session.game;
	block.itemLevel = s.itemLevel;
	block.classId   = classId;
	if (c == ContainerGround) {
		uint32_t x = 0;
		uint32_t y = 0;
		if (s.destination.placement == Items::Placement::Automatic) {
			if (!items.DropPosition(session.player, x, y)) {
				return Unavailable;
			}
		} else {
			if (static_cast<int32_t>(s.destination.x) < 0 || static_cast<int32_t>(s.destination.y) < 0) {
				return InvalidArgument;
			}
			x = s.destination.x;
			y = s.destination.y;
		}
		block.room = items.Room(session.player);
		if (block.room == nullptr) {
			return Unavailable;
		}
		block.x         = x;
		block.y         = y;
		block.spawnType = 3;
	}
	bool anyAffix = false;
	for (int i = 0; i < 3; ++i) {
		anyAffix = anyAffix || s.prefixIds[i] != 0 || s.suffixIds[i] != 0;
	}
	const bool force = s.qualityRecordId != Items::RandomQualityRecord
	                || (s.quality != Items::Quality::Set && s.quality != Items::Quality::Unique && anyAffix);
	uint32_t genSeed  = s.generationSeed;
	uint32_t itemSeed = s.itemSeed;
	if (force && seedMode == 0) {
		genSeed  = items.DrawSeed(session.game);
		itemSeed = items.DrawSeed(session.game);
	}
	block.force     = force ? 1 : 0;
	block.quality   = quality;
	block.recordId  = s.qualityRecordId != Items::RandomQualityRecord ? s.qualityRecordId : 0;
	block.itemFlags = (s.stateFlags & Items::ItemStateIdentified) != 0 ? ItemFlagIdentified : 0;
	block.seed      = genSeed;
	block.itemSeed  = itemSeed;
	block.quantity  = 0;
	for (int i = 0; i < 3; ++i) {
		block.prefixes[i] = prefixes[i];
		block.suffixes[i] = suffixes[i];
	}
	block.flags2 = (s.stateFlags & Items::ItemStateEthereal) != 0 ? 12 : 10;

	std::array<uint8_t, 0x200> snapshot {};
	const bool                 unique = s.quality == Items::Quality::Unique && bitmap != nullptr;
	if (unique) {
		std::memcpy(snapshot.data(), bitmap, snapshot.size());
		if (s.qualityRecordId == Items::RandomQualityRecord && allowDup) {
			std::memset(bitmap, 0, snapshot.size());
		}
	}
	void* item = items.SpawnItem(session.game, block, seedMode == 1);
	if (unique && s.qualityRecordId == Items::RandomQualityRecord && allowDup) {
		for (size_t i = 0; i < snapshot.size(); ++i) {
			bitmap[i] |= snapshot[i];
		}
	}
	uint32_t rc = Ok;
	if (item == nullptr) {
		rc = Unavailable;
	} else {
		for (const auto& property : cs.properties) {
			items.ApplyProperty(item, property);
		}
		if (s.socketCount != 0) {
			items.SetSockets(item, s.socketCount);
			if (items.Stat(item, StatSockets) != s.socketCount || !items.HasFlag(item, ItemFlagSocketed)) {
				rc = Unsupported;
			}
		}
		if (rc == Ok && s.quantity != Items::DefaultValue) {
			if (!items.IsGold(item)) {
				const int32_t maxStack = items.MaxStack(item);
				if (maxStack < 1 || s.quantity - 1 >= static_cast<uint32_t>(maxStack)) {
					rc = InvalidArgument;
				} else {
					items.SetStat(item, StatQuantity, s.quantity);
				}
			} else if (s.quantity == 0) {
				rc = InvalidArgument;
			} else {
				items.SetStat(item, StatGold, s.quantity);
			}
		}
		if (rc == Ok && s.durability != Items::DefaultValue) {
			const int32_t maxDurability = items.MaxDurability(item);
			if (maxDurability < 1 || static_cast<uint32_t>(maxDurability) < s.durability) {
				rc = InvalidArgument;
			} else {
				items.SetStat(item, StatDurability, s.durability);
			}
		}
		if (rc == Ok) {
			items.SetFlag(item, ItemFlagIdentified, (s.stateFlags & Items::ItemStateIdentified) != 0);
			const bool ethereal = items.HasFlag(item, ItemFlagEthereal);
			if (((s.stateFlags & Items::ItemStateEthereal) != 0) != ethereal) {
				rc = Unsupported;
			}
		}
		if (rc == Ok) {
			rc = VerifyCreated(items, item, s);
		}
		if (rc != Ok) {
			DestroyUnit(items, session.game, item);
		}
	}
	if (rc != Ok) {
		if (unique) {
			std::memcpy(bitmap, snapshot.data(), snapshot.size());
		}
		return rc;
	}
	if (forcedUnique && bitmap != nullptr && s.qualityRecordId < 0x1000) {
		bitmap[s.qualityRecordId >> 3] |= static_cast<uint8_t>(1u << (s.qualityRecordId & 7));
	}
	st.item = item;
	if (unique) {
		st.snapshot      = snapshot;
		st.snapshotValid = true;
	}
	if (c == ContainerGround) {
		st.placed    = true;
		st.container = ContainerGround;
		st.owner     = nullptr;
		st.inventory = nullptr;
		st.page      = 0xff;
		st.grid      = -1;
		st.x         = block.x;
		st.y         = block.y;
	}
	return Ok;
}

struct Storage {
	void*    owner     = nullptr;
	void*    inventory = nullptr;
	uint8_t  page      = 0;
	int32_t  grid      = -1;
	uint32_t width     = 0;
	uint32_t height    = 0;
};

uint32_t ResolveStorage(ItemGame& items, const ItemSession& session, const Items::ItemDestination& d, Storage& out) {
	out.owner     = session.player;
	out.inventory = session.inventory;
	switch (static_cast<uint32_t>(d.container)) {
	case ContainerInventory:
		out.page = PageInventory;
		break;
	case ContainerCube:
		out.page = PageCube;
		break;
	case ContainerStash:
		out.page = PageStash;
		break;
	case ContainerSharedStash: {
		void*          unit      = nullptr;
		void*          inventory = nullptr;
		const uint32_t rc        = items.ResolveSharedStashPage(session.player, d.sharedStashPage, unit, inventory);
		if (rc != Ok) {
			return rc;
		}
		out.owner     = unit;
		out.inventory = inventory;
		out.page      = PageStash;
		break;
	}
	case ContainerCustomPage: {
		const CustomPageView view = items.CurrentCustomPage();
		if (view.handle == 0 || view.handle != d.customPageHandle || !view.valid) {
			return Unavailable;
		}
		out.page   = PageCustom;
		out.grid   = CustomPageGrid;
		out.width  = view.width;
		out.height = view.height;
		return view.width == 0 || view.height == 0 ? Unsupported : Ok;
	}
	default:
		return Unsupported;
	}
	out.grid = items.GridIndex(out.owner, out.page);
	if (out.grid < 0) {
		return Unsupported;
	}
	items.GridSize(out.owner, out.grid, out.width, out.height);
	return out.width == 0 || out.height == 0 ? Unsupported : Ok;
}

uint32_t PlaceStaged(ItemGame& items, const ItemSession& session, Staged& st, const Items::ItemDestination& d) {
	void* item = st.item;
	if (item == nullptr) {
		return InvalidArgument;
	}
	if (st.placed) {
		return st.container != ContainerGround ? Conflict : Ok;
	}
	void* inventory = session.inventory;
	if (static_cast<uint32_t>(d.container) == ContainerCursor) {
		if (Cursor(items, inventory) != nullptr) {
			return Conflict;
		}
		if (!TrySetMode(items, item, LocationCursor)) {
			return Unavailable;
		}
		items.SetBodyLocation(item, 0);
		items.SetInventoryPage(item, 0xff);
		items.SetCursorItem(inventory, item);
		if (items.CursorItem(inventory) != item) {
			return Unavailable;
		}
		st.container = ContainerCursor;
		st.owner     = nullptr;
		st.inventory = nullptr;
		st.page      = 0xff;
		st.grid      = -1;
		st.x         = 0;
		st.y         = 0;
		st.placed    = true;
		return Ok;
	}
	Storage storage;
	if (const uint32_t rc = ResolveStorage(items, session, d, storage); rc != Ok) {
		return rc;
	}
	if (static_cast<uint32_t>(d.container) == ContainerCustomPage) {
		uint32_t verdict = 0;
		if (const uint32_t rc = items.CustomPagePolicy(d.customPageHandle, item, verdict); rc != Ok) {
			return rc;
		}
		if (verdict != 1) {
			return PolicyRejected;
		}
	}
	uint8_t w = 0;
	uint8_t h = 0;
	(void)items.ItemSize(item, w, h);
	uint32_t x = 0;
	uint32_t y = 0;
	if (d.placement == Items::Placement::Automatic) {
		bool found = false;
		for (y = 0; y < storage.height && !found; ++y) {
			for (x = 0; x < storage.width; ++x) {
				if (items.CellsFree(storage.inventory, storage.page, storage.width, storage.height, x, y, w, h)) {
					found = true;
					break;
				}
			}
			if (found) {
				break;
			}
		}
		if (!found) {
			return Conflict;
		}
	} else {
		x = d.x;
		y = d.y;
		if (!items.CellsFree(storage.inventory, storage.page, storage.width, storage.height, x, y, w, h)) {
			return Conflict;
		}
	}
	if (!TrySetMode(items, item, LocationStored)) {
		return Unavailable;
	}
	items.SetBodyLocation(item, 0);
	if (!items.PlaceInGrid(storage.inventory, item, x, y, storage.grid, storage.page)) {
		return Conflict;
	}
	st.container = static_cast<uint32_t>(d.container);
	st.owner     = storage.owner;
	st.inventory = storage.inventory;
	st.page      = storage.page;
	st.grid      = storage.grid;
	st.x         = x;
	st.y         = y;
	st.placed    = true;
	return Ok;
}

void RollbackStaged(ItemGame& items, const ItemSession& session, Staged& st) {
	if (st.snapshotValid && session.game != nullptr) {
		if (uint8_t* bitmap = items.UniqueBitmap(session.game); bitmap != nullptr) {
			std::memcpy(bitmap, st.snapshot.data(), st.snapshot.size());
		}
		st.snapshotValid = false;
	}
	void* item = st.item;
	if (item == nullptr) {
		return;
	}
	if (session.inventory != nullptr && items.CursorItem(session.inventory) == item) {
		items.SetCursorItem(session.inventory, nullptr);
	}
	if (items.HasItemData(item) && items.OwnerInventory(item) != nullptr) {
		(void)items.RemoveFromInventory(item);
	}
	DestroyUnit(items, session.game, item);
	st.item   = nullptr;
	st.placed = false;
}

void RefreshOwners(ItemGame& items, const ItemSession& session, const Staged* staged, size_t count) {
	items.MarkInventoryChanged(session.player);
	std::vector<void*> seen;
	for (size_t i = 0; i < count; ++i) {
		void* owner = staged[i].owner;
		if (owner != nullptr && owner != session.player && std::find(seen.begin(), seen.end(), owner) == seen.end()) {
			items.MarkInventoryChanged(owner);
			seen.push_back(owner);
		}
	}
}

// (the cursor form uses the cursor packet).
void NotifyStaged(ItemGame& items, const ItemSession& session, const Staged& st) {
	if (st.item == nullptr) {
		return;
	}
	if (st.container == ContainerCursor) {
		SendCursorItem(items, session, st.item);
		return;
	}
	void* owner = st.owner != nullptr ? st.owner : session.player;
	items.SendItemAction(session.game, owner, st.item, 1, 2, st.container == ContainerGround ? 3 : 0, st.page, 0,
	                     PackXY(st.x, st.y));
}

// ---------------------------------------------------------------------------
// Removal of existing items.

struct StagedInput {
	ItemHandle   handle    = 0;
	void*        item      = nullptr;
	ItemLocation loc;
	uint32_t     statId    = StatQuantity;
	uint32_t     logical   = 0;
	uint32_t     requested = 0;
	uint8_t      pageByte  = 0;
	bool         whole     = false;
	bool         detached  = false;
};

uint32_t Detach(ItemGame& items, const ItemSession& session, StagedInput& st) {
	if (st.item == nullptr || !st.whole) {
		return InvalidArgument;
	}
	if (st.loc.kind == LocationCursor) {
		items.SetCursorItem(session.inventory, nullptr);
		if (items.CursorItem(session.inventory) != nullptr) {
			return Unavailable;
		}
		return items.OwnerInventory(st.item) == nullptr ? Ok : Unavailable;
	}
	if (st.loc.kind != LocationStored) {
		return Unsupported;
	}
	return items.RemoveFromInventory(st.item) ? Ok : Unavailable;
}

void NotifyRemoved(ItemGame& items, const ItemSession& session, const StagedInput& st) {
	if (st.loc.kind == LocationCursor) {
		items.SendCursorCleared(session.client, session.player);
		return;
	}
	items.SendItemAction(session.game, session.player, st.item, 0x20, 4, static_cast<uint32_t>(st.loc.kind), st.loc.page,
	                     st.loc.extra, PackXY(st.loc.x, st.loc.y));
	void* cursor = items.CursorItem(session.inventory);
	if (cursor != nullptr && cursor != st.item) {
		SendCursorItem(items, session, cursor);
	}
}

bool RestoreInput(ItemGame& items, const ItemSession& session, const StagedInput& st) {
	if (st.item == nullptr || !st.whole || !st.detached) {
		return true;
	}
	void* item = st.item;
	if (st.loc.kind == LocationStored) {
		const uint8_t page = st.loc.page;
		const int32_t grid = page != PageCustom ? items.GridIndex(session.player, page) : CustomPageGrid;
		if (TrySetMode(items, item, LocationStored)) {
			items.SetBodyLocation(item, st.loc.extra);
			if (items.PlaceInGrid(session.inventory, item, st.loc.x, st.loc.y, grid, page)) {
				items.SetPageByte(item, st.pageByte);
				return true;
			}
		}
		return false;
	}
	if (st.loc.kind == LocationCursor) {
		if (TrySetMode(items, item, LocationCursor) && items.CursorItem(session.inventory) == nullptr) {
			items.SetInventoryPage(item, 0xff);
			items.SetCursorItem(session.inventory, item);
			return items.CursorItem(session.inventory) == item;
		}
		return false;
	}
	return false;
}

// ---------------------------------------------------------------------------
// getItemInfo.

Result __cdecl GetItemInfo(const PluginContext* ctx, ItemHandle handle, Items::ItemInfo* info) noexcept try {
	if (info == nullptr || info->structSize < Items::ItemInfoRequiredSize || ctx == nullptr) {
		return R(InvalidArgument);
	}
	Env env;
	if (!env.Bind()) {
		return R(Unavailable);
	}
	if (!env.runtime->OnUiThread() && (!env.runtime->OnGameThread() || env.runtime->ScheduledGame() == nullptr)) {
		return R(Busy);
	}
	core::OwnerUse use = env.Core().Owners().Acquire(ctx, core::AcquirePolicy::Active);
	if (!use || use.Snapshot().state != core::OwnerState::Published) {
		return R(OwnerInactive);
	}
	void*    item    = nullptr;
	uint32_t ownerId = 0;
	if (const uint32_t rc = ResolveItemUnit(env, use.Snapshot().key, handle, item, ownerId); rc != Ok) {
		return R(rc);
	}
	Items::ItemInfo out {};
	const Result    rc = ReadItemInfo(*env.services, use.Snapshot().key, item, ownerId, out);
	if (rc == Result::Success) {
		*info = out;
	}
	return rc;
} catch (...) {
	return R(Unavailable);
}

// ---------------------------------------------------------------------------
// createItem.

Result __cdecl CreateItem(const PluginContext* ctx, PlayerHandle player, const Items::ItemCreateSpec* spec,
                          ItemHandle* out) noexcept try {
	if (out == nullptr) {
		return R(InvalidArgument);
	}
	*out = 0;
	if (spec == nullptr) {
		return R(InvalidArgument);
	}
	const uint32_t size = spec->structSize;
	if (size < Items::ItemCreateSpecRequiredSize) {
		return R(InvalidArgument);
	}
	CreateSpec cs;
	if (const uint32_t rc = CopyCreateSpec(spec, size, cs); rc != Ok) {
		return R(rc);
	}
	Env     env;
	Session session;
	if (const uint32_t rc = AcquireSession(env, ctx, player, session); rc != Ok) {
		return R(rc);
	}
	ItemGame&       items = *env.items;
	std::lock_guard lock(env.Provider().Mutex());
	Staged          st;
	uint32_t        rc = ValidateAndSpawn(items, session, cs, st);
	if (rc == Ok) {
		rc = PlaceStaged(items, session, st, cs.spec.destination);
	}
	if (rc == Ok) {
		const ItemHandle h = MintItemHandle(env, session.owner, st.item, session.playerId);
		if (h == 0) {
			RollbackStaged(items, session, st);
			RefreshOwners(items, session, &st, 1);
			return R(Unavailable);
		}
		NotifyStaged(items, session, st);
		RefreshOwners(items, session, &st, 1);
		items.SyncPlayer(session.game, session.player);
		*out = h;
		return Result::Success;
	}
	RollbackStaged(items, session, st);
	RefreshOwners(items, session, &st, 1);
	return R(rc);
} catch (...) {
	return R(Unavailable);
}

// ---------------------------------------------------------------------------
// editItem, (ValidateEdit, ApplyEdit).

using items_detail::EditPlan;

uint32_t ValidateEdit(ItemGame& items, void* item, const Items::ItemEdit& e, EditPlan& plan) {
	using Items::EditField;
	using Items::EditFieldBit;
	if (item == nullptr) {
		return InvalidArgument;
	}
	if ((e.fields & EditFieldBit(EditField::ItemLevel)) != 0 && static_cast<int32_t>(e.itemLevel) < 1) {
		return InvalidArgument;
	}
	uint32_t statId = StatQuantity;
	if ((e.fields & EditFieldBit(EditField::Quantity)) != 0) {
		const bool    gold    = items.IsGold(item);
		const int64_t current = items.Stat(item, gold ? StatGold : StatQuantity);
		if (!gold) {
			const int32_t maxStack = items.MaxStack(item);
			if (maxStack > 0 && (current > maxStack || current < 1)) {
				return Unavailable;
			}
			if (static_cast<int32_t>(e.quantity) < 1) {
				return InvalidArgument;
			}
			const int32_t again = items.MaxStack(item);
			if (again < 1 || static_cast<uint32_t>(again) < e.quantity) {
				return Unsupported;
			}
		} else {
			if (current < 1 || current > INT32_MAX) {
				return Unavailable;
			}
			statId = StatGold;
			if (static_cast<int32_t>(e.quantity) < 1) {
				return InvalidArgument;
			}
		}
	}
	if ((e.fields & EditFieldBit(EditField::Durability)) != 0) {
		const int32_t maxDurability = items.MaxDurability(item);
		if (maxDurability < 1 || static_cast<uint32_t>(maxDurability) < e.durability) {
			return InvalidArgument;
		}
	}
	if ((e.fields & EditFieldBit(EditField::Sockets)) != 0) {
		if (e.socketCount > 6 || e.socketCount < items.SocketedCount(item)) {
			return InvalidArgument;
		}
		if (items.MaxSockets(item) < e.socketCount) {
			return Unsupported;
		}
	}
	const bool ethereal = items.HasFlag(item, ItemFlagEthereal);
	const bool wantEth  = (e.stateFlags & Items::ItemStateEthereal) != 0;
	if ((e.fields & EditFieldBit(EditField::Ethereal)) != 0 && !wantEth && ethereal) {
		return Unsupported;
	}
	plan.statId       = statId;
	plan.makeEthereal = (e.fields & EditFieldBit(EditField::Ethereal)) != 0 && wantEth && !ethereal;
	return Ok;
}

uint32_t ApplyEdit(ItemGame& items, const ItemSession& session, void* item, const Items::ItemEdit& e, const EditPlan& plan) {
	using Items::EditField;
	using Items::EditFieldBit;
	if (plan.makeEthereal) {
		items.MakeEthereal(item);
		if (!items.HasFlag(item, ItemFlagEthereal)) {
			return Unsupported;
		}
	}
	if ((e.fields & EditFieldBit(EditField::Sockets)) != 0) {
		const uint32_t n = e.socketCount;
		if (n == 0) {
			items.SetFlag(item, ItemFlagSocketed, false);
			items.SetStat(item, StatSockets, 0);
		} else {
			items.SetSockets(item, n);
		}
		if (items.Stat(item, StatSockets) != n || (n == 0) == items.HasFlag(item, ItemFlagSocketed)) {
			return Unsupported;
		}
	}
	if ((e.fields & EditFieldBit(EditField::Quantity)) != 0) {
		items.SetStat(item, plan.statId, e.quantity);
		items.SendItemStat(item, session.client, plan.statId, e.quantity);
	}
	if ((e.fields & EditFieldBit(EditField::Durability)) != 0) {
		items.SetStat(item, StatDurability, e.durability);
		items.SendItemStat(item, session.client, StatDurability, e.durability);
	}
	if ((e.fields & EditFieldBit(EditField::Identified)) != 0) {
		items.SetFlag(item, ItemFlagIdentified, (e.stateFlags & Items::ItemStateIdentified) != 0);
	}
	if ((e.fields & EditFieldBit(EditField::ItemLevel)) != 0) {
		items.SetItemLevel(item, e.itemLevel);
	}
	if ((e.fields & EditFieldBit(EditField::Sockets)) != 0) {
		items.SendItemStat(item, session.client, StatSockets, e.socketCount);
	}
	return ResendByLocation(items, session, item);
}

Result __cdecl EditItem(const PluginContext* ctx, PlayerHandle player, ItemHandle handle, const Items::ItemEdit* edit) noexcept try {
	if (edit == nullptr) {
		return R(InvalidArgument);
	}
	const Items::ItemEdit e = *edit;
	if (e.structSize < Items::ItemEditRequiredSize || e.flags != 0) {
		return R(InvalidArgument);
	}
	if (e.fields - 1u >= 0x3f || e.stateFlags >= 4) {
		return R(InvalidArgument);
	}
	Env     env;
	Session session;
	if (const uint32_t rc = AcquireSession(env, ctx, player, session); rc != Ok) {
		return R(rc);
	}
	ItemGame&       items = *env.items;
	std::lock_guard lock(env.Provider().Mutex());
	void*           item = nullptr;
	if (const uint32_t rc = ResolveOwnedItem(env, session, handle, item); rc != Ok) {
		return R(rc);
	}
	const ItemLocation loc = items.Location(item);
	if ((loc.kind & ~4) != 0) {
		return R(Unsupported);
	}
	EditPlan plan;
	uint32_t rc = (ValidateEdit)(items, item, e, plan); // parenthesized: no lookup into items_detail
	if (rc == Ok) {
		rc = (ApplyEdit)(items, session, item, e, plan);
	}
	if (rc == Ok) {
		items.SyncPlayer(session.game, session.player);
	}
	return R(rc);
} catch (...) {
	return R(Unavailable);
}

// ---------------------------------------------------------------------------
// destroyItem.

Result __cdecl DestroyItem(const PluginContext* ctx, PlayerHandle player, ItemHandle handle,
                           Items::SocketedItemPolicy policy) noexcept try {
	if (static_cast<uint32_t>(policy) >= 2) {
		return R(InvalidArgument);
	}
	Env     env;
	Session session;
	if (const uint32_t rc = AcquireSession(env, ctx, player, session); rc != Ok) {
		return R(rc);
	}
	ItemGame&       items = *env.items;
	std::lock_guard lock(env.Provider().Mutex());
	void*           item = nullptr;
	if (const uint32_t rc = ResolveOwnedItem(env, session, handle, item); rc != Ok) {
		return R(rc);
	}
	if (policy == Items::SocketedItemPolicy::RejectIfNotEmpty && items.SocketedCount(item) != 0) {
		return R(Conflict);
	}
	StagedInput st;
	st.handle   = handle;
	st.item     = item;
	st.pageByte = items.PageByte(item);
	st.whole    = true;
	st.loc      = items.Location(item);
	if (st.loc.kind == LocationGround) {
		items.RemoveGroundItem(session.game, item);
		return Result::Success;
	}
	if (const uint32_t rc = Detach(items, session, st); rc != Ok) {
		return R(rc);
	}
	NotifyRemoved(items, session, st);
	items.FreeItem(session.game, item);
	items.SyncPlayer(session.game, session.player);
	return Result::Success;
} catch (...) {
	return R(Unavailable);
}

// ---------------------------------------------------------------------------
// executeTransaction, (rollback).

void RollbackTransaction(Env& env, const ItemSession& session, std::vector<Staged>& outputs, std::vector<StagedInput>& inputs) {
	ItemGame& items = *env.items;
	for (auto it = outputs.rbegin(); it != outputs.rend(); ++it) {
		RollbackStaged(items, session, *it);
	}
	bool ok = true;
	for (auto it = inputs.rbegin(); it != inputs.rend(); ++it) {
		if (it->whole && it->detached) {
			ok = RestoreInput(items, session, *it) && ok;
		}
	}
	RefreshOwners(items, session, outputs.data(), outputs.size());
	if (!ok) {
		env.Log(core::LogLevel::Error, "CRITICAL: An item-service transaction could not restore every detached input.");
	}
}

Result __cdecl ExecuteTransaction(const PluginContext* ctx, const Items::Transaction* tx, Items::TransactionResult* res) noexcept try {
	if (res == nullptr || res->structSize < Items::TransactionResultRequiredSize) {
		return R(InvalidArgument);
	}
	*res = {Items::TransactionResultSize, 0, 0, 0};
	if (tx == nullptr) {
		return R(InvalidArgument);
	}
	const Items::Transaction t = *tx;
	if (t.structSize < Items::TransactionRequiredSize || t.flags != 0 || t.reserved != 0 || t.player == 0) {
		return R(InvalidArgument);
	}
	if (t.inputCount - 1 >= Items::MaxTransactionInputs || t.inputs == nullptr) {
		return R(InvalidArgument);
	}
	if (t.outputCount > Items::MaxTransactionOutputs || t.outputCapacity < t.outputCount) {
		return R(InvalidArgument);
	}
	if (t.outputCount != 0 && (t.outputs == nullptr || t.outputItems == nullptr)) {
		return R(InvalidArgument);
	}
	std::vector<Items::TransactionInput> in(t.inputCount);
	if (!GuardedCopy(in.data(), t.inputs, sizeof(Items::TransactionInput) * t.inputCount)) {
		return R(CallbackFault);
	}
	std::vector<CreateSpec> outs(t.outputCount);
	if (t.outputCount != 0) {
		const uint32_t stride = t.outputs->structSize;
		if (stride < Items::ItemCreateSpecRequiredSize) {
			return R(InvalidArgument);
		}
		const auto* base = reinterpret_cast<const uint8_t*>(t.outputs);
		for (uint32_t i = 0; i < t.outputCount; ++i) {
			const auto* source = reinterpret_cast<const Items::ItemCreateSpec*>(base + static_cast<size_t>(i) * stride);
			if (source->structSize != stride) {
				return R(InvalidArgument);
			}
			if (const uint32_t rc = CopyCreateSpec(source, stride, outs[i]); rc != Ok) {
				return R(rc);
			}
		}
	}

	Env     env;
	Session session;
	if (const uint32_t rc = AcquireSession(env, ctx, t.player, session); rc != Ok) {
		return R(rc);
	}
	ItemGame&                items = *env.items;
	std::lock_guard          lock(env.Provider().Mutex());
	std::vector<StagedInput> staged;
	staged.reserve(in.size());
	std::vector<Staged>     recs(outs.size());
	std::vector<ItemHandle> handles;
	handles.reserve(outs.size());

	for (const auto& input : in) {
		if (input.item == 0 || input.quantity == 0 || static_cast<uint32_t>(input.socketedItemPolicy) > 1) {
			return R(InvalidArgument);
		}
		for (const auto& st : staged) {
			if (st.handle == input.item) {
				return R(InvalidArgument);
			}
		}
		void* item = nullptr;
		if (const uint32_t rc = ResolveOwnedItem(env, session, input.item, item); rc != Ok) {
			return R(rc);
		}
		uint32_t statId  = StatQuantity;
		uint32_t logical = 0;
		if (const uint32_t rc = LogicalQuantity(items, item, statId, logical); rc != Ok) {
			return R(rc);
		}
		if (input.quantity > logical) {
			return R(InvalidArgument);
		}
		const bool whole = input.quantity == logical;
		if (statId == StatQuantity && !whole && items.MaxStack(item) < 1) {
			return R(Unsupported);
		}
		if (whole && items.SocketedCount(item) != 0 && input.socketedItemPolicy == Items::SocketedItemPolicy::RejectIfNotEmpty) {
			return R(Conflict);
		}
		StagedInput st;
		st.handle    = input.item;
		st.item      = item;
		st.statId    = statId;
		st.logical   = logical;
		st.requested = input.quantity;
		st.pageByte  = items.PageByte(item);
		st.whole     = whole;
		st.loc       = items.Location(item);
		if (whole && (st.loc.kind & ~4) != 0) {
			return R(Unsupported);
		}
		staged.push_back(st);
	}

	const auto fail = [&](uint32_t rc) {
		RollbackTransaction(env, session, recs, staged);
		return R(rc);
	};
	for (size_t i = 0; i < outs.size(); ++i) {
		if (const uint32_t rc = ValidateAndSpawn(items, session, outs[i], recs[i]); rc != Ok) {
			return fail(rc);
		}
	}
	for (auto& st : staged) {
		if (!st.whole) {
			continue;
		}
		if (st.loc.kind == LocationCursor) {
			items.SetCursorItem(session.inventory, nullptr);
			if (items.CursorItem(session.inventory) != nullptr || items.OwnerInventory(st.item) != nullptr) {
				return fail(Unavailable);
			}
		} else if (st.loc.kind == LocationStored) {
			if (!items.RemoveFromInventory(st.item)) {
				return fail(Unavailable);
			}
		} else {
			return fail(Unsupported);
		}
		st.detached = true;
	}
	for (size_t i = 0; i < recs.size(); ++i) {
		if (const uint32_t rc = PlaceStaged(items, session, recs[i], outs[i].spec.destination); rc != Ok) {
			return fail(rc);
		}
	}
	for (const auto& rec : recs) {
		const ItemHandle h = MintItemHandle(env, session.owner, rec.item, session.playerId);
		if (h == 0) {
			return fail(Unavailable);
		}
		handles.push_back(h);
	}
	for (const auto& st : staged) {
		if (!st.whole) {
			const uint32_t value = st.logical - st.requested;
			items.SetStat(st.item, st.statId, value);
			items.SendItemStat(st.item, session.client, st.statId, value);
		}
	}
	for (const auto& st : staged) {
		if (st.whole) {
			NotifyRemoved(items, session, st);
			items.FreeItem(session.game, st.item);
		}
	}
	for (const auto& rec : recs) {
		NotifyStaged(items, session, rec);
	}
	RefreshOwners(items, session, recs.data(), recs.size());
	items.SyncPlayer(session.game, session.player);
	if (!handles.empty() && !GuardedCopy(t.outputItems, handles.data(), sizeof(ItemHandle) * handles.size())) {
		return R(CallbackFault);
	}
	*res = {Items::TransactionResultSize, 0, static_cast<uint32_t>(handles.size()), 0};
	return Result::Success;
} catch (...) {
	return R(Unavailable);
}

// ---------------------------------------------------------------------------
// editNativeItem.

Result __cdecl EditNativeItem(const PluginContext* ctx, ItemHandle handle, Items::NativeItemEditCallback callback,
                              void* userData) noexcept {
	if (ctx == nullptr || callback == nullptr) {
		return R(InvalidArgument);
	}
	Env env;
	try {
		if (!env.Bind()) {
			return R(Unavailable);
		}
		if (!env.Provider().NativeHooks(ctx)) {
			return R(Unsupported);
		}
	} catch (...) {
		return R(Unavailable);
	}
	if (!env.runtime->OnGameThread() || env.runtime->ScheduledGame() == nullptr) {
		return R(Busy);
	}
	core::OwnerUse use = env.Core().Owners().Acquire(ctx, core::AcquirePolicy::Active);
	if (!use || use.Snapshot().state != core::OwnerState::Published) {
		return R(OwnerInactive);
	}
	void*    item    = nullptr;
	uint32_t ownerId = 0;
	uint32_t rc      = Ok;
	try {
		rc = ResolveItemUnit(env, use.Snapshot().key, handle, item, ownerId);
	} catch (...) {
		return R(Unavailable);
	}
	if (rc != Ok) {
		return R(rc);
	}
	callback(ctx, item, userData);
	return Result::Success;
}

// ---------------------------------------------------------------------------
// executeExistingItemTransaction.

using Kind = Items::ExistingItemOperationKind;

struct ExistingRecord {
	uint32_t                index    = 0;
	Kind                    kind     = Kind::Debit;
	ItemHandle              handle   = 0;
	void*                   item     = nullptr;
	ItemLocation            loc;
	uint32_t                flags    = 0;
	uint8_t                 pageByte = 0;
	// Debit
	uint32_t                statId   = StatQuantity;
	uint32_t                oldQty   = 0;
	uint32_t                newQty   = 0;
	// Edit
	int64_t                 oldDurability = 0;
	uint32_t                oldItemLevel  = 0;
	bool                    oldIdentified = false;
	Items::ExistingItemEdit edit {};
	// Move
	void*                   srcInv       = nullptr;
	void*                   srcOwner     = nullptr;
	uint32_t                srcStashPage = 0;
	int32_t                 srcGrid      = -1;
	uint8_t                 w            = 0;
	uint8_t                 h            = 0;
	Items::ItemDestination  dest {};
	uint32_t                dstContainer = 0;
	void*                   dstUnit      = nullptr;
	void*                   dstInv       = nullptr;
	uint8_t                 dstPage      = 0xff;
	int32_t                 dstGrid      = -1;
	uint32_t                dstX         = 0;
	uint32_t                dstY         = 0;
	bool                    detached     = false;
};

struct GridModel {
	void*              inventory = nullptr;
	uint8_t            page      = 0;
	int32_t            grid      = -1;
	uint32_t           width     = 0;
	uint32_t           height    = 0;
	std::vector<void*> cells;
};

GridModel* FindModel(std::vector<GridModel>& models, void* inventory, uint8_t page) {
	for (auto& model : models) {
		if (model.inventory == inventory && model.page == page) {
			return &model;
		}
	}
	return nullptr;
}

uint32_t GetGridModel(ItemGame& items, std::vector<GridModel>& models, void* inventory, uint8_t page, int32_t grid,
                      uint32_t width, uint32_t height) {
	if (inventory == nullptr || width == 0 || height == 0) {
		return InvalidArgument;
	}
	if (const GridModel* existing = FindModel(models, inventory, page); existing != nullptr) {
		return existing->grid != grid || existing->width != width || existing->height != height ? Conflict : Ok;
	}
	GridModel model {inventory, page, grid, width, height, {}};
	if (const uint32_t rc = items.GridModel(inventory, page, width, height, model.cells); rc != Ok) {
		return rc;
	}
	model.cells.resize(static_cast<size_t>(width) * height);
	models.push_back(std::move(model));
	return Ok;
}

bool RectIs(const GridModel& m, uint32_t x, uint32_t y, uint32_t w, uint32_t h, const void* value) {
	if (m.width == 0 || m.height == 0 || m.cells.size() != static_cast<size_t>(m.width) * m.height) {
		return false;
	}
	if (x >= m.width || y >= m.height || w > m.width - x || h > m.height - y) {
		return false;
	}
	for (uint32_t yy = y; yy < y + h; ++yy) {
		for (uint32_t xx = x; xx < x + w; ++xx) {
			if (m.cells[static_cast<size_t>(yy) * m.width + xx] != value) {
				return false;
			}
		}
	}
	return true;
}

void FillRect(GridModel& m, uint32_t x, uint32_t y, uint32_t w, uint32_t h, void* value) {
	for (uint32_t yy = y; yy < y + h; ++yy) {
		for (uint32_t xx = x; xx < x + w; ++xx) {
			m.cells[static_cast<size_t>(yy) * m.width + xx] = value;
		}
	}
}

uint32_t ResolveMoveItem(Env& env, const Session& session, ItemHandle handle, void*& item) {
	uint32_t       ownerId = 0;
	const uint32_t rc      = ResolveItemUnit(env, session.owner, handle, item, ownerId);
	if (rc != Ok) {
		return rc;
	}
	if (ownerId != session.playerId) {
		return OwnerMismatch;
	}
	void* inventory = env.items->OwnerInventory(item);
	if (inventory == session.inventory) {
		return Ok;
	}
	void*    owner = inventory != nullptr ? env.items->InventoryOwner(inventory) : nullptr;
	uint32_t page  = 0;
	return env.items->SharedStashPageOf(session.player, owner, page) != Ok ? Unsupported : Ok;
}

uint32_t SnapshotDebit(ItemGame& items, const Items::ExistingItemOperation& op, ExistingRecord& rec) {
	if (op.debit.quantity == 0 || op.debit.reserved != 0 || rec.item == nullptr) {
		return InvalidArgument;
	}
	uint32_t statId  = StatQuantity;
	uint32_t current = 0;
	if (const uint32_t rc = LogicalQuantity(items, rec.item, statId, current); rc != Ok) {
		return rc;
	}
	rec.oldQty = current;
	rec.statId = statId;
	if (op.debit.quantity > current) {
		return InvalidArgument;
	}
	if (op.debit.quantity == current) {
		return Unsupported;
	}
	rec.newQty = current - op.debit.quantity;
	return Ok;
}

uint32_t SnapshotEdit(ItemGame& items, const Items::ExistingItemOperation& op, ExistingRecord& rec) {
	const uint32_t f = op.edit.fields;
	if (f == 0 || (f & ~Items::AllExistingItemEditFields) != 0) {
		return InvalidArgument;
	}
	if (op.edit.stateFlags > 1) {
		return InvalidArgument;
	}
	if ((f & Items::EditFieldBit(Items::EditField::Identified)) == 0 && op.edit.stateFlags != 0) {
		return InvalidArgument;
	}
	if ((f & Items::EditFieldBit(Items::EditField::Durability)) != 0) {
		const int32_t maxDurability = items.MaxDurability(rec.item);
		if (maxDurability < 1 || static_cast<uint32_t>(maxDurability) < op.edit.durability) {
			return InvalidArgument;
		}
		const int64_t current = items.Stat(rec.item, StatDurability);
		if (current > INT32_MAX) {
			return Unavailable;
		}
		rec.oldDurability = current;
	}
	if ((f & Items::EditFieldBit(Items::EditField::ItemLevel)) != 0 && static_cast<int32_t>(op.edit.itemLevel) < 1) {
		return InvalidArgument;
	}
	rec.oldItemLevel  = items.ItemLevel(rec.item);
	rec.oldIdentified = items.HasFlag(rec.item, ItemFlagIdentified);
	rec.edit          = op.edit;
	return Ok;
}

uint32_t SnapshotSourceGrid(ItemGame& items, const Session& session, ExistingRecord& rec, uint64_t& customPage,
                            std::vector<GridModel>& models) {
	Items::ItemDestination d {};
	d.structSize = Items::ItemDestinationSize;
	d.container  = items.Container(rec.item);
	d.placement  = Items::Placement::Exact;
	if (d.container == Items::ItemContainer::SharedStash) {
		d.sharedStashPage = rec.srcStashPage;
	}
	if (d.container == Items::ItemContainer::CustomPage) {
		const CustomPageView view = items.CurrentCustomPage();
		if (view.handle == 0 || !view.valid) {
			return Unavailable;
		}
		d.customPageHandle = view.handle;
		if (customPage != 0 && customPage != view.handle) {
			return Conflict;
		}
		customPage = view.handle;
	}
	Storage storage;
	if (const uint32_t rc = ResolveStorage(items, session, d, storage); rc != Ok) {
		return rc;
	}
	if (storage.owner != rec.srcOwner || storage.inventory != rec.srcInv || storage.page != rec.loc.page) {
		return Unsupported;
	}
	if (const uint32_t rc = GetGridModel(items, models, storage.inventory, storage.page, storage.grid, storage.width, storage.height);
	    rc != Ok) {
		return rc;
	}
	rec.srcGrid    = storage.grid;
	GridModel* m   = FindModel(models, storage.inventory, storage.page);
	if (m == nullptr) {
		return Unavailable;
	}
	return RectIs(*m, rec.loc.x, rec.loc.y, rec.w, rec.h, rec.item) ? Ok : Unsupported;
}

uint32_t SnapshotMove(Env& env, const Session& session, const Items::ExistingItemOperation& op, ExistingRecord& rec,
                      uint64_t& customPage, std::vector<GridModel>& models) {
	ItemGame&      items  = *env.items;
	const uint32_t source = static_cast<uint32_t>(items.Container(rec.item));
	if (rec.loc.kind != LocationStored
	    || (source != ContainerInventory && source != ContainerCube && source != ContainerStash
	        && source != ContainerSharedStash && source != ContainerCustomPage)) {
		return Unsupported;
	}
	rec.srcInv   = items.OwnerInventory(rec.item);
	rec.srcOwner = rec.srcInv != nullptr ? items.InventoryOwner(rec.srcInv) : nullptr;
	if (rec.srcInv == nullptr || rec.srcOwner == nullptr) {
		return Unsupported;
	}
	if (source == ContainerSharedStash) {
		if (const uint32_t rc = items.SharedStashPageOf(session.player, rec.srcOwner, rec.srcStashPage); rc != Ok) {
			return rc;
		}
		void* unit      = nullptr;
		void* inventory = nullptr;
		if (const uint32_t rc = items.ResolveSharedStashPage(session.player, rec.srcStashPage, unit, inventory); rc != Ok) {
			return rc;
		}
		if (unit != rec.srcOwner || inventory != rec.srcInv) {
			return Unavailable;
		}
	} else if (rec.srcInv != session.inventory || rec.srcOwner != session.player) {
		return Unsupported;
	}
	(void)items.ItemSize(rec.item, rec.w, rec.h);
	if (rec.w == 0 || rec.h == 0) {
		return Unsupported;
	}
	rec.dest = op.move.destination;
	return SnapshotSourceGrid(items, session, rec, customPage, models);
}

uint32_t PlanMoves(ItemGame& items, const Session& session, std::vector<ExistingRecord>& records, uint64_t& customPage,
                   std::vector<GridModel>& models, uint32_t& failIndex) {
	const auto fail = [&](const ExistingRecord& rec, uint32_t rc) {
		failIndex = rec.index;
		return rc;
	};
	for (auto& rec : records) {
		if (rec.kind != Kind::Move) {
			continue;
		}
		const Items::ItemDestination& d = rec.dest;
		const uint32_t                c = static_cast<uint32_t>(d.container);
		if (rec.item == nullptr || d.structSize < Items::ItemDestinationRequiredSize || d.flags != 0 || d.reserved != 0
		    || (d.structSize < Items::ItemDestinationSharedStashPageFieldEnd && c == ContainerSharedStash)) {
			return fail(rec, InvalidArgument);
		}
		if (c != ContainerInventory && c != ContainerCube && c != ContainerStash && c != ContainerSharedStash
		    && c != ContainerCustomPage) {
			return fail(rec, Unsupported);
		}
		if (static_cast<uint32_t>(d.placement) > 1) {
			return fail(rec, InvalidArgument);
		}
		if (c == ContainerCustomPage) {
			if (d.customPageHandle == 0) {
				return fail(rec, InvalidArgument);
			}
			if (customPage != 0 && customPage != d.customPageHandle) {
				return fail(rec, Conflict);
			}
			customPage = d.customPageHandle;
		} else if (d.customPageHandle != 0) {
			return fail(rec, InvalidArgument);
		}
		Storage storage;
		if (const uint32_t rc = ResolveStorage(items, session, d, storage); rc != Ok) {
			return fail(rec, rc);
		}
		if (c == ContainerCustomPage) {
			uint32_t verdict = 0;
			if (const uint32_t rc = items.CustomPagePolicy(d.customPageHandle, rec.item, verdict); rc != Ok) {
				return fail(rec, rc);
			}
			if (verdict != 1) {
				return fail(rec, PolicyRejected);
			}
		}
		if (const uint32_t rc = GetGridModel(items, models, storage.inventory, storage.page, storage.grid, storage.width,
		                                     storage.height);
		    rc != Ok) {
			return fail(rec, rc);
		}
		rec.dstContainer = c;
		rec.dstUnit      = storage.owner;
		rec.dstInv       = storage.inventory;
		rec.dstPage      = storage.page;
		rec.dstGrid      = storage.grid;
		rec.dstX         = d.x;
		rec.dstY         = d.y;
	}
	for (auto& rec : records) {
		if (rec.kind != Kind::Move) {
			continue;
		}
		GridModel* m = FindModel(models, rec.srcInv, rec.loc.page);
		if (m == nullptr) {
			return fail(rec, Unavailable);
		}
		std::replace(m->cells.begin(), m->cells.end(), rec.item, static_cast<void*>(nullptr));
	}
	for (auto& rec : records) {
		if (rec.kind != Kind::Move) {
			continue;
		}
		GridModel* m = FindModel(models, rec.dstInv, rec.dstPage);
		if (m == nullptr) {
			return fail(rec, Unavailable);
		}
		if (m->width == 0 || m->height == 0 || m->cells.size() != static_cast<size_t>(m->width) * m->height) {
			return fail(rec, Conflict);
		}
		uint32_t x = 0;
		uint32_t y = 0;
		if (rec.dest.placement == Items::Placement::Automatic) {
			bool found = false;
			for (y = 0; y < m->height && !found; ++y) {
				for (x = 0; x < m->width; ++x) {
					if (RectIs(*m, x, y, rec.w, rec.h, nullptr)) {
						found = true;
						break;
					}
				}
				if (found) {
					break;
				}
			}
			if (!found) {
				return fail(rec, Conflict);
			}
		} else {
			x = rec.dstX;
			y = rec.dstY;
			if (!RectIs(*m, x, y, rec.w, rec.h, nullptr)) {
				return fail(rec, Conflict);
			}
		}
		FillRect(*m, x, y, rec.w, rec.h, rec.item);
		rec.dstX = x;
		rec.dstY = y;
	}
	return Ok;
}

void RestoreMoveMark(ItemGame& items, const ExistingRecord& rec) {
	items.SetFlag(rec.item, ItemFlagMoveMark, ((rec.flags >> 14) & 1) != 0);
	items.SetPageByte(rec.item, rec.pageByte);
}

bool AtLocation(ItemGame& items, void* item, void* inventory, uint8_t page, uint32_t x, uint32_t y) {
	const ItemLocation loc = items.Location(item);
	return items.OwnerInventory(item) == inventory && loc.kind == LocationStored && loc.page == page && loc.x == x && loc.y == y;
}

uint32_t PlaceMoved(ItemGame& items, ExistingRecord& rec) {
	if (!TrySetMode(items, rec.item, LocationStored)) {
		return Unavailable;
	}
	items.SetBodyLocation(rec.item, 0);
	if (!items.PlaceInGrid(rec.dstInv, rec.item, rec.dstX, rec.dstY, rec.dstGrid, rec.dstPage)) {
		return Conflict;
	}
	rec.detached = false;
	RestoreMoveMark(items, rec);
	if (!AtLocation(items, rec.item, rec.dstInv, rec.dstPage, rec.dstX, rec.dstY)
	    || ((items.FlagWord(rec.item) ^ rec.flags) & ~ItemFlagMoveMark) != 0) {
		return Unavailable;
	}
	return Ok;
}

void RefreshUnits(ItemGame& items, const ItemSession& session, const std::vector<ExistingRecord>& records) {
	std::vector<void*> units {session.player};
	for (const auto& rec : records) {
		if (rec.kind != Kind::Move) {
			continue;
		}
		for (void* unit : {rec.srcOwner, rec.dstUnit}) {
			if (unit != nullptr && std::find(units.begin(), units.end(), unit) == units.end()) {
				units.push_back(unit);
			}
		}
	}
	for (void* unit : units) {
		items.MarkInventoryChanged(unit);
	}
}

bool RollbackMoves(Env& env, const ItemSession& session, std::vector<ExistingRecord>& records) {
	ItemGame& items = *env.items;
	bool      ok    = true;
	for (auto& rec : records) {
		if (rec.kind != Kind::Move) {
			continue;
		}
		void* inventory = items.OwnerInventory(rec.item);
		if (inventory == rec.srcInv && AtLocation(items, rec.item, rec.srcInv, rec.loc.page, rec.loc.x, rec.loc.y)) {
			RestoreMoveMark(items, rec);
			rec.detached = false;
		} else if (inventory == rec.srcInv || inventory == rec.dstInv) {
			if (items.RemoveFromInventory(rec.item)) {
				rec.detached = true;
			} else {
				ok = false;
			}
		} else if (inventory == nullptr) {
			rec.detached = true;
		} else {
			ok = false;
		}
	}
	for (auto& rec : records) {
		if (rec.kind != Kind::Move || !rec.detached) {
			continue;
		}
		if (TrySetMode(items, rec.item, LocationStored)) {
			items.SetBodyLocation(rec.item, rec.loc.extra);
			if (items.PlaceInGrid(rec.srcInv, rec.item, rec.loc.x, rec.loc.y, rec.srcGrid, rec.loc.page)) {
				rec.detached = false;
				RestoreMoveMark(items, rec);
				if (AtLocation(items, rec.item, rec.srcInv, rec.loc.page, rec.loc.x, rec.loc.y)
				    && ((items.FlagWord(rec.item) ^ rec.flags) & ~ItemFlagMoveMark) == 0) {
					continue;
				}
			}
		}
		ok = false;
	}
	RefreshUnits(items, session, records);
	if (!ok) {
		env.Log(core::LogLevel::Error, "CRITICAL: An existing-item transaction could not restore every moved item.");
	}
	return ok;
}

void ApplyRecord(ItemGame& items, const ExistingRecord& rec) {
	if (rec.kind == Kind::Edit) {
		const uint32_t f = rec.edit.fields;
		if ((f & Items::EditFieldBit(Items::EditField::Durability)) != 0) {
			items.SetStat(rec.item, StatDurability, rec.edit.durability);
		}
		if ((f & Items::EditFieldBit(Items::EditField::Identified)) != 0) {
			items.SetFlag(rec.item, ItemFlagIdentified, (rec.edit.stateFlags & 1) != 0);
		}
		if ((f & Items::EditFieldBit(Items::EditField::ItemLevel)) != 0) {
			items.SetItemLevel(rec.item, rec.edit.itemLevel);
		}
	} else if (rec.kind == Kind::Debit) {
		items.SetStat(rec.item, rec.statId, rec.newQty);
	}
}

bool VerifyRecord(ItemGame& items, const ExistingRecord& rec) {
	switch (rec.kind) {
	case Kind::Move:
		return AtLocation(items, rec.item, rec.dstInv, rec.dstPage, rec.dstX, rec.dstY)
		    && ((items.FlagWord(rec.item) ^ rec.flags) & ~ItemFlagMoveMark) == 0 && items.PageByte(rec.item) == rec.pageByte;
	case Kind::Debit:
		return items.Stat(rec.item, rec.statId) == rec.newQty;
	case Kind::Edit: {
		const uint32_t f = rec.edit.fields;
		if ((f & Items::EditFieldBit(Items::EditField::Durability)) != 0 && items.Stat(rec.item, StatDurability) != rec.edit.durability) {
			return false;
		}
		if ((f & Items::EditFieldBit(Items::EditField::Identified)) != 0
		    && items.HasFlag(rec.item, ItemFlagIdentified) != ((rec.edit.stateFlags & 1) != 0)) {
			return false;
		}
		if ((f & Items::EditFieldBit(Items::EditField::ItemLevel)) != 0 && items.ItemLevel(rec.item) != rec.edit.itemLevel) {
			return false;
		}
		return true;
	}
	}
	return false;
}

void RollbackAll(Env& env, const ItemSession& session, std::vector<ExistingRecord>& records) {
	ItemGame& items = *env.items;
	bool      ok    = true;
	for (auto it = records.rbegin(); it != records.rend(); ++it) {
		const ExistingRecord& rec = *it;
		if (rec.kind == Kind::Edit) {
			const uint32_t f = rec.edit.fields;
			if ((f & Items::EditFieldBit(Items::EditField::Durability)) != 0) {
				items.SetStat(rec.item, StatDurability, rec.oldDurability);
				ok = items.Stat(rec.item, StatDurability) == rec.oldDurability && ok;
			}
			if ((f & Items::EditFieldBit(Items::EditField::Identified)) != 0) {
				items.SetFlag(rec.item, ItemFlagIdentified, rec.oldIdentified);
				ok = items.HasFlag(rec.item, ItemFlagIdentified) == rec.oldIdentified && ok;
			}
			if ((f & Items::EditFieldBit(Items::EditField::ItemLevel)) != 0) {
				items.SetItemLevel(rec.item, rec.oldItemLevel);
				ok = items.ItemLevel(rec.item) == rec.oldItemLevel && ok;
			}
		} else if (rec.kind == Kind::Debit) {
			items.SetStat(rec.item, rec.statId, rec.oldQty);
			ok = items.Stat(rec.item, rec.statId) == rec.oldQty && ok;
		}
	}
	ok = RollbackMoves(env, session, records) && ok;
	if (!ok) {
		env.Log(core::LogLevel::Error, "CRITICAL: An existing-item transaction could not restore every edited item.");
	}
}

void NotifyRecord(ItemGame& items, const ItemSession& session, const ExistingRecord& rec) {
	if (rec.kind == Kind::Edit) {
		if ((rec.edit.fields & Items::EditFieldBit(Items::EditField::Durability)) != 0) {
			items.SendItemStat(rec.item, session.client, StatDurability, rec.edit.durability);
		}
		(void)ResendByLocation(items, session, rec.item);
	} else if (rec.kind == Kind::Debit) {
		items.SendItemStat(rec.item, session.client, rec.statId, rec.newQty);
	}
}

void NotifyMove(ItemGame& items, const ItemSession& session, const ExistingRecord& rec) {
	items.SetPageByte(rec.item, rec.loc.page);
	items.SendItemAction(session.game, rec.srcOwner, rec.item, 0x20, 4, 0, rec.loc.page, rec.loc.extra, PackXY(rec.loc.x, rec.loc.y));
	items.SetPageByte(rec.item, rec.pageByte);
	items.SendItemAction(session.game, rec.dstUnit, rec.item, 1, 2, 0, rec.dstPage, 0, PackXY(rec.dstX, rec.dstY));
}

uint32_t FirstCustomPageMove(const std::vector<ExistingRecord>& records) {
	for (const auto& rec : records) {
		if (rec.kind == Kind::Move && (rec.loc.page == PageCustom || rec.dstContainer == ContainerCustomPage)) {
			return rec.index;
		}
	}
	return Items::NoFailedOperation;
}

Result ExistingTransaction(const PluginContext* ctx, const Items::ExistingItemTransaction* t,
                           Items::ExistingItemTransactionResult* r) {
	constexpr uint32_t Size = Items::ExistingItemTransactionResultSize;
	if (r == nullptr || r->structSize < Items::ExistingItemTransactionResultRequiredSize) {
		return R(InvalidArgument);
	}
	*r = {Size, 0, 0, Items::NoFailedOperation};
	if (t == nullptr) {
		return R(InvalidArgument);
	}
	const Items::ExistingItemTransaction tx = *t;
	if (tx.operations == nullptr || tx.operationCount == 0 || tx.operationCount > Items::MaxExistingItemOperations
	    || tx.player == 0 || tx.reserved != 0 || tx.flags != 0 || tx.structSize < Items::ExistingItemTransactionRequiredSize) {
		return R(InvalidArgument);
	}
	const uint32_t stride = tx.operations[0].structSize;
	if (stride < Items::ExistingItemOperationRequiredSize) {
		return R(InvalidArgument);
	}
	std::vector<Items::ExistingItemOperation> ops(tx.operationCount);
	const auto*                               base = reinterpret_cast<const uint8_t*>(tx.operations);
	for (uint32_t i = 0; i < tx.operationCount; ++i) {
		const auto* p = reinterpret_cast<const Items::ExistingItemOperation*>(base + static_cast<size_t>(i) * stride);
		if (p->structSize != stride) {
			return R(InvalidArgument);
		}
		std::memset(&ops[i], 0, sizeof(ops[i]));
		std::memcpy(&ops[i], p, std::min<uint32_t>(stride, sizeof(Items::ExistingItemOperation)));
	}
	Env     env;
	Session session;
	if (const uint32_t rc = AcquireSession(env, ctx, tx.player, session); rc != Ok) {
		*r = {Size, 0, 0, Items::NoFailedOperation};
		return R(rc);
	}
	ItemGame&                   items = *env.items;
	std::lock_guard             lock(env.Provider().Mutex());
	std::vector<ExistingRecord> records;
	records.reserve(ops.size());
	std::vector<GridModel> models;
	uint64_t               customPage = 0;

	for (uint32_t i = 0; i < tx.operationCount; ++i) {
		const auto& op   = ops[i];
		const auto  fail = [&](uint32_t rc) {
            *r = {Size, 0, 0, i};
            return R(rc);
		};
		if (op.structSize < Items::ExistingItemOperationRequiredSize || op.flags != 0 || op.reserved != 0) {
			return fail(InvalidArgument);
		}
		const uint32_t kind = static_cast<uint32_t>(op.kind);
		if (op.item == 0 || kind < 1 || kind > 3) {
			return fail(InvalidArgument);
		}
		if (op.structSize < Items::ExistingItemOperationSharedStashPageFieldEnd && op.kind == Kind::Move
		    && op.move.destination.container == Items::ItemContainer::SharedStash) {
			return fail(InvalidArgument);
		}
		for (const auto& rec : records) {
			if (rec.handle == op.item) {
				return fail(InvalidArgument);
			}
		}
		void*          item = nullptr;
		const uint32_t rc   = op.kind == Kind::Move ? ResolveMoveItem(env, session, op.item, item)
		                                            : ResolveOwnedItem(env, session, op.item, item);
		if (rc != Ok) {
			return fail(rc);
		}
		ExistingRecord rec;
		rec.index    = i;
		rec.kind     = op.kind;
		rec.handle   = op.item;
		rec.item     = item;
		rec.loc      = items.Location(item);
		rec.flags    = items.FlagWord(item);
		rec.pageByte = items.PageByte(item);
		if (op.kind != Kind::Move && (rec.loc.kind & ~4) != 0) {
			return fail(Unsupported);
		}
		const uint32_t snap = op.kind == Kind::Edit    ? SnapshotEdit(items, op, rec)
		                    : op.kind == Kind::Debit   ? SnapshotDebit(items, op, rec)
		                                               : SnapshotMove(env, session, op, rec, customPage, models);
		if (snap != Ok) {
			return fail(snap);
		}
		records.push_back(rec);
	}

	uint32_t failIndex = Items::NoFailedOperation;
	if (const uint32_t rc = PlanMoves(items, session, records, customPage, models, failIndex); rc != Ok) {
		*r = {Size, 0, 0, failIndex};
		return R(rc);
	}
	const CustomPageView page = items.CurrentCustomPage();
	if (customPage != 0 && !(page.handle == customPage && page.valid)) {
		*r = {Size, 0, 0, FirstCustomPageMove(records)};
		return R(Busy);
	}
	for (auto& rec : records) {
		if (rec.kind != Kind::Move) {
			continue;
		}
		if (!items.RemoveFromInventory(rec.item)) {
			if (items.OwnerInventory(rec.item) == nullptr) {
				rec.detached = true;
			}
			(void)RollbackMoves(env, session, records);
			*r = {Size, 0, 0, rec.index};
			return R(Unavailable);
		}
		rec.detached = true;
	}
	for (auto& rec : records) {
		if (rec.kind != Kind::Move) {
			continue;
		}
		if (const uint32_t c = PlaceMoved(items, rec); c != Ok) {
			if (items.OwnerInventory(rec.item) == rec.dstInv) {
				rec.detached = false;
			}
			const bool ok = RollbackMoves(env, session, records);
			*r            = {Size, 0, 0, rec.index};
			return R(ok ? c : Unavailable);
		}
	}
	if (customPage != 0 && !items.CurrentCustomPage().valid) {
		const bool ok = RollbackMoves(env, session, records);
		*r            = {Size, 0, 0, FirstCustomPageMove(records)};
		return R(ok ? Busy : Unavailable);
	}
	for (const auto& rec : records) {
		ApplyRecord(items, rec);
	}
	for (const auto& rec : records) {
		if (!VerifyRecord(items, rec)) {
			RollbackAll(env, session, records);
			*r = {Size, 0, 0, rec.index};
			return R(Unavailable);
		}
	}
	for (const auto& rec : records) {
		NotifyRecord(items, session, rec);
	}
	for (const auto& rec : records) {
		if (rec.kind == Kind::Move) {
			NotifyMove(items, session, rec);
		}
	}
	RefreshUnits(items, session, records);
	items.SyncPlayer(session.game, session.player);
	*r = {Size, 0, tx.operationCount, Items::NoFailedOperation};
	return Result::Success;
}

// wraps in Catch_All -> Unavailable.
Result __cdecl ExecuteExistingItemTransaction(const PluginContext* ctx, const Items::ExistingItemTransaction* t,
                                              Items::ExistingItemTransactionResult* r) noexcept try {
	return ExistingTransaction(ctx, t, r);
} catch (...) {
	return R(Unavailable);
}

// ---------------------------------------------------------------------------
// splitStack, (RollbackSplit).

void RollbackSplit(Env& env, const ItemSession& session, void* source, uint32_t original, Staged& stage) {
	ItemGame& items = *env.items;
	items.SetStat(source, StatQuantity, original);
	const int64_t quantity = items.Stat(source, StatQuantity);
	RollbackStaged(items, session, stage);
	items.MarkInventoryChanged(session.player);
	if (!(items.CursorItem(session.inventory) == nullptr && quantity == original)) {
		env.Log(core::LogLevel::Error, "CRITICAL: An item-service stack split could not restore the original state.");
	}
}

Result __cdecl SplitStack(const PluginContext* ctx, const Items::SplitStackRequest* q, Items::SplitStackResult* r) noexcept try {
	if (r == nullptr || r->structSize < Items::SplitStackResultRequiredSize) {
		return R(InvalidArgument);
	}
	*r = {Items::SplitStackResultSize, 0, 0, 0, 0};
	if (q == nullptr) {
		return R(InvalidArgument);
	}
	const Items::SplitStackRequest request = *q;
	if (request.sourceItem == 0 || request.quantity == 0 || request.reserved != 0 || request.flags != 0
	    || request.structSize < Items::SplitStackRequestRequiredSize) {
		return R(InvalidArgument);
	}
	Env     env;
	Session session;
	if (const uint32_t rc = AcquireSession(env, ctx, request.player, session); rc != Ok) {
		return R(rc);
	}
	ItemGame&       items = *env.items;
	std::lock_guard lock(env.Provider().Mutex());
	void*           inventory = session.inventory;
	if (items.CursorItem(inventory) != nullptr) {
		return R(Conflict);
	}
	void* source = nullptr;
	if (const uint32_t rc = ResolveOwnedItem(env, session, request.sourceItem, source); rc != Ok) {
		return R(rc);
	}
	if (items.OwnerInventory(source) != inventory) {
		return R(Unsupported);
	}
	if (items.Location(source).kind != LocationStored || items.SocketedCount(source) != 0) {
		return R(Unsupported);
	}
	uint32_t statId  = StatQuantity;
	uint32_t current = 0;
	if (const uint32_t rc = LogicalQuantity(items, source, statId, current); rc != Ok) {
		return R(rc);
	}
	if (statId != StatQuantity || items.MaxStack(source) <= 0) {
		return R(Unsupported);
	}
	if (request.quantity >= current) {
		return R(InvalidArgument);
	}
	const uint32_t remaining = current - request.quantity;

	std::array<uint8_t, 16> sourceId {};
	const bool              hadId      = items.Guid(source, sourceId);
	const uint32_t          savedFlags = items.FlagWord(source);
	void*                   copy       = items.CloneItem(session.game, source);
	items.SetFlagWord(source, savedFlags);
	if (copy == nullptr) {
		return R(Unavailable);
	}
	Staged stage;
	stage.item = copy;
	const auto destroy3 = [&] {
		RollbackStaged(items, session, stage);
		return R(Unavailable);
	};
	if (!items.HasItemData(copy) || items.OwnerInventory(copy) != nullptr) {
		return destroy3();
	}
	std::array<uint8_t, 16> copyId {};
	if (!items.Guid(copy, copyId) || (hadId && copyId == sourceId)) {
		return destroy3();
	}
	items.SetStat(copy, StatQuantity, request.quantity);
	if (items.Stat(copy, StatQuantity) != request.quantity) {
		return destroy3();
	}
	Items::ItemDestination dest {};
	dest.structSize = Items::ItemDestinationSize;
	dest.container  = Items::ItemContainer::Cursor;
	if (const uint32_t rc = PlaceStaged(items, session, stage, dest); rc != Ok) {
		RollbackStaged(items, session, stage);
		return R(rc);
	}
	items.SetStat(source, StatQuantity, remaining);
	const int64_t sourceQty = items.Stat(source, StatQuantity);
	const int64_t copyQty   = items.Stat(copy, StatQuantity);
	if (items.CursorItem(inventory) == copy && sourceQty == remaining && copyQty == request.quantity) {
		const ItemHandle h = MintItemHandle(env, session.owner, copy, session.playerId);
		if (h != 0) {
			items.SendItemStat(source, session.client, StatQuantity, remaining);
			(void)ResendByLocation(items, session, source);
			NotifyStaged(items, session, stage);
			items.SyncPlayer(session.game, session.player);
			*r = {Items::SplitStackResultSize, 0, h, remaining, 0};
			return Result::Success;
		}
	}
	RollbackSplit(env, session, source, current, stage);
	return R(Unavailable);
} catch (...) {
	return R(Unavailable);
}

// ---------------------------------------------------------------------------
// augmentItemAffix.

bool ReadAffixes(ItemGame& items, void* item, AffixSet& out) {
	if (item == nullptr || !items.HasItemData(item)) {
		return false;
	}
	AffixSet set;
	for (uint32_t i = 0; i < 3; ++i) {
		set.prefixes[i] = items.Prefix(item, i);
		set.suffixes[i] = items.Suffix(item, i);
	}
	const auto count = [](const uint32_t ids[3], uint32_t& n) {
		if ((ids[1] != 0 && ids[0] == 0) || (ids[2] != 0 && (ids[0] == 0 || ids[1] == 0))) {
			return false;
		}
		n = 0;
		while (n < 3 && ids[n] != 0) {
			++n;
		}
		return true;
	};
	if (!count(set.prefixes, set.prefixCount) || !count(set.suffixes, set.suffixCount)) {
		return false;
	}
	out = set;
	return true;
}

bool SameIds(const AffixSet& a, const AffixSet& b) {
	return std::equal(a.prefixes, a.prefixes + 3, b.prefixes) && std::equal(a.suffixes, a.suffixes + 3, b.suffixes);
}

// PayRec.
struct Payment {
	ItemHandle   handle    = 0;
	void*        unit      = nullptr;
	ItemLocation loc;
	uint32_t     statId    = StatQuantity;
	uint32_t     current   = 0;
	uint32_t     requested = 0;
	uint8_t      pageByte  = 0;
	bool         whole     = false;
	bool         removed   = false;
};

uint32_t PreparePayment(Env& env, const Session& session, const Items::AffixAugmentRequest& r, Payment& pay) {
	ItemGame& items = *env.items;
	if (r.paymentItem == 0) {
		return r.paymentQuantity != 0 ? InvalidArgument : Ok;
	}
	if (r.paymentQuantity == 0 || r.paymentItem == r.item) {
		return InvalidArgument;
	}
	void* unit = nullptr;
	if (const uint32_t rc = ResolveOwnedItem(env, session, r.paymentItem, unit); rc != Ok) {
		return rc;
	}
	uint32_t statId  = StatQuantity;
	uint32_t current = 0;
	if (const uint32_t rc = LogicalQuantity(items, unit, statId, current); rc != Ok) {
		return rc;
	}
	if (r.paymentQuantity > current) {
		return InvalidArgument;
	}
	const bool whole = r.paymentQuantity == current;
	if (whole && items.SocketedCount(unit) != 0) {
		return Conflict;
	}
	const ItemLocation loc = items.Location(unit);
	if ((loc.kind & ~4) != 0) {
		return Unsupported;
	}
	pay.handle    = r.paymentItem;
	pay.unit      = unit;
	pay.loc       = loc;
	pay.statId    = statId;
	pay.current   = current;
	pay.requested = r.paymentQuantity;
	pay.pageByte  = items.PageByte(unit);
	pay.whole     = whole;
	return Ok;
}

bool DebitPayment(ItemGame& items, const ItemSession& session, Payment& pay) {
	if (pay.unit == nullptr) {
		return true;
	}
	if (!pay.whole) {
		const uint32_t n = pay.current - pay.requested;
		items.SetStat(pay.unit, pay.statId, n);
		return items.Stat(pay.unit, pay.statId) == n;
	}
	bool ok = false;
	if (pay.loc.kind == LocationCursor) {
		items.SetCursorItem(session.inventory, nullptr);
		ok = items.CursorItem(session.inventory) == nullptr && items.OwnerInventory(pay.unit) == nullptr;
	} else if (pay.loc.kind == LocationStored) {
		ok = items.RemoveFromInventory(pay.unit);
	}
	if (ok) {
		pay.removed = true;
		return true;
	}
	pay.removed = items.OwnerInventory(pay.unit) == nullptr
	           && (pay.loc.kind == LocationStored
	               || (pay.loc.kind == LocationCursor && items.CursorItem(session.inventory) == nullptr));
	return false;
}

bool RestorePayment(ItemGame& items, const ItemSession& session, const Payment& pay) {
	if (pay.unit == nullptr) {
		return true;
	}
	if (pay.whole) {
		if (!pay.removed) {
			return true;
		}
		StagedInput st;
		st.item     = pay.unit;
		st.loc      = pay.loc;
		st.pageByte = pay.pageByte;
		st.whole    = true;
		st.detached = true;
		return RestoreInput(items, session, st);
	}
	items.SetStat(pay.unit, pay.statId, pay.current);
	return items.Stat(pay.unit, pay.statId) == pay.current;
}

void CommitPayment(ItemGame& items, const ItemSession& session, Payment& pay) {
	if (pay.unit == nullptr) {
		return;
	}
	if (pay.whole) {
		StagedInput st;
		st.item = pay.unit;
		st.loc  = pay.loc;
		NotifyRemoved(items, session, st);
		items.FreeItem(session.game, pay.unit);
		pay.unit = nullptr;
		return;
	}
	items.SendItemStat(pay.unit, session.client, pay.statId, pay.current - pay.requested);
}

bool VerifyOriginal(ItemGame& items, const ItemSession& session, void* item, const std::vector<uint8_t>& identity,
                    const AffixSet& before, const ItemLocation& loc) {
	std::vector<uint8_t> now;
	if (!items.SnapshotIdentity(item, now) || now != identity) {
		return false;
	}
	AffixSet affixes;
	if (!ReadAffixes(items, item, affixes) || !SameIds(affixes, before)) {
		return false;
	}
	const ItemLocation cur = items.Location(item);
	if (cur.kind != loc.kind || cur.page != loc.page || cur.x != loc.x || cur.y != loc.y || cur.extra != loc.extra) {
		return false;
	}
	if (loc.kind == LocationCursor) {
		return items.CursorItem(session.inventory) == item;
	}
	return items.OwnerInventory(item) == session.inventory;
}

bool VerifyClone(Env& env, void* item, const AffixSet& before, void* clone) {
	ItemGame&    items = *env.items;
	ItemCloneKey a;
	ItemCloneKey b;
	if (!items.ReadCloneKey(item, a) || !items.ReadCloneKey(clone, b) || !b.detached) {
		env.Log(core::LogLevel::Warn, "Could not add an affix: the temporary item copy is not detached.");
		return false;
	}
	AffixSet affixes;
	if (!ReadAffixes(items, clone, affixes) || !SameIds(affixes, before)) {
		env.Log(core::LogLevel::Warn, "Could not add an affix: the temporary item copy has different affixes.");
		return false;
	}
	if (a.classId != b.classId || a.selector != b.selector) {
		env.Log(core::LogLevel::Warn, "Could not add an affix: the temporary item copy has a different item type.");
		return false;
	}
	if (a.itemLevel != b.itemLevel || a.version != b.version || a.quality != b.quality) {
		env.Log(core::LogLevel::Warn, "Could not add an affix: the temporary item copy has different affix inputs.");
		return false;
	}
	if (a.seedLow != b.seedLow || a.seedHigh != b.seedHigh) {
		env.Log(core::LogLevel::Warn, "Could not add an affix: the temporary item copy has a different random state.");
		return false;
	}
	return true;
}

// after the native apply.
uint32_t ApplyAffixChecked(Env& env, void* item, const Items::AffixAugmentRequest& r, const AffixLimits& limits,
                           AppliedAffix& applied, bool& touched) {
	ItemGame& items = *env.items;
	AffixSet  before;
	(void)ReadAffixes(items, item, before);
	std::vector<uint8_t> identity;
	(void)items.SnapshotIdentity(item, identity);
	touched              = false;
	const auto f         = items.ApplyAffix(item, r.selection, r.kind, r.affixId, limits, applied, touched);
	const uint32_t fcode = static_cast<uint32_t>(f);
	if (fcode != 0) {
		return fcode;
	}
	AffixSet after;
	if (!ReadAffixes(items, item, after)) {
		env.Log(core::LogLevel::Warn, "Could not add an affix: the changed item affixes could not be read.");
		return 9;
	}
	bool exact = after.prefixCount + after.suffixCount == before.prefixCount + before.suffixCount + 1;
	if (exact) {
		const bool prefix = applied.kind == Items::AffixKind::Prefix;
		exact             = applied.slot == (prefix ? before.prefixCount : before.suffixCount) && applied.slot < 3;
		for (uint32_t i = 0; exact && i < 3; ++i) {
			const bool pSlot = prefix && i == applied.slot;
			const bool sSlot = !prefix && i == applied.slot;
			exact = (pSlot ? after.prefixes[i] == applied.id : after.prefixes[i] == before.prefixes[i])
			     && (sSlot ? after.suffixes[i] == applied.id : after.suffixes[i] == before.suffixes[i]);
		}
	}
	if (!exact) {
		env.Log(core::LogLevel::Warn, "Could not add an affix: the change did not fill exactly one slot.");
		return 9;
	}
	std::vector<uint8_t> now;
	if (!items.SnapshotIdentity(item, now) || now != identity) {
		env.Log(core::LogLevel::Warn, "Could not add an affix: the change altered the item identity.");
		return 9;
	}
	return 0;
}

bool DeltaMatches(const StatSnapshot& before, const StatSnapshot& cloneBefore, const StatSnapshot& cloneAfter,
                  const StatSnapshot& after) {
	if (before != cloneBefore) {
		return false;
	}
	std::vector<uint64_t> keys;
	for (const auto* list : {&before, &cloneBefore, &cloneAfter, &after}) {
		for (const auto& [key, value] : *list) {
			(void)value;
			keys.push_back(key);
		}
	}
	std::sort(keys.begin(), keys.end());
	keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
	const auto value = [](const StatSnapshot& list, uint64_t key) -> int64_t {
		const auto it = std::lower_bound(list.begin(), list.end(), std::pair<uint64_t, int64_t> {key, INT64_MIN});
		return it != list.end() && it->first == key ? it->second : 0;
	};
	bool changed = false;
	for (const uint64_t key : keys) {
		const int64_t cb = value(cloneBefore, key);
		const int64_t ca = value(cloneAfter, key);
		if (value(after, key) - value(before, key) != ca - cb) {
			return false;
		}
		changed = changed || ca != cb;
	}
	return changed;
}

// on the temporary copy.
void DiscardTemp(ItemGame& items, const ItemSession& session, void*& clone) {
	Staged st;
	st.item = clone;
	RollbackStaged(items, session, st);
	clone = st.item;
}

Result __cdecl AugmentItemAffix(const PluginContext* ctx, const Items::AffixAugmentRequest* rq, Items::AffixAugmentResult* out) noexcept try {
	// The slot is populated in every table, so bind and capability checks precede any read/write of caller buffers.
	Env env;
	if (!env.Bind()) {
		return R(Unavailable);
	}
	if ((env.items->Capabilities() & Items::ItemServiceCapabilityBit(Items::ItemServiceCapability::AffixAugment)) == 0) {
		return R(Unsupported);
	}
	if (out == nullptr || out->structSize < Items::AffixAugmentResultRequiredSize) {
		return R(InvalidArgument);
	}
	*out                 = {};
	out->structSize      = Items::AffixAugmentResultSize;
	uint32_t   nBefore   = 0;
	const auto fail      = [&](uint32_t failure) {
        out->failure       = static_cast<Items::AffixAugmentFailure>(failure);
        out->affixesBefore = nBefore;
	};
	if (rq == nullptr) {
		fail(1);
		return R(InvalidArgument);
	}
	const Items::AffixAugmentRequest r = *rq;
	if (r.item == 0 || r.reserved != 0 || r.flags != 0 || r.structSize < Items::AffixAugmentRequestRequiredSize
	    || static_cast<uint32_t>(r.kind) > 2) {
		fail(1);
		return R(InvalidArgument);
	}
	if (r.selection == Items::AffixSelection::RandomEligible) {
		if (r.affixId != 0) {
			fail(1);
			return R(InvalidArgument);
		}
	} else if (r.selection != Items::AffixSelection::ExplicitId || r.kind == Items::AffixKind::Either || r.affixId == 0) {
		fail(1);
		return R(InvalidArgument);
	}
	Session session;
	if (const uint32_t rc = AcquireSession(env, ctx, r.player, session); rc != Ok) {
		fail(1);
		return R(rc);
	}
	ItemGame&       items    = *env.items;
	ItemProvider&   provider = env.Provider();
	std::lock_guard lock(provider.Mutex());
	const uint64_t  epoch = env.Handles().Epoch();
	if (provider.AffixLatched(epoch)) {
		fail(11);
		return R(Unavailable);
	}
	const auto latch = [&](const char* text) {
		provider.LatchAffix(epoch);
		env.Log(core::LogLevel::Error, text);
		fail(11);
		return R(Unavailable);
	};

	void* item = nullptr;
	if (const uint32_t rc = ResolveOwnedItem(env, session, r.item, item); rc != Ok) {
		fail(2);
		return R(rc);
	}
	const ItemLocation tloc    = items.Location(item);
	const uint32_t     quality = items.DataQuality(item);
	if ((tloc.kind & ~4) != 0 || (quality | 2) != 6) {
		fail(2);
		return R(Unsupported);
	}
	AffixSet before;
	if (!ReadAffixes(items, item, before)) {
		fail(2);
		return R(Unsupported);
	}
	std::vector<uint8_t> identity;
	if (!items.SnapshotIdentity(item, identity) || (quality == 4 && (before.prefixCount > 1 || before.suffixCount > 1))) {
		fail(2);
		return R(Unsupported);
	}
	StatSnapshot statsBefore;
	if (!items.SnapshotStats(item, statsBefore)) {
		fail(2);
		return R(Unsupported);
	}
	nBefore = before.prefixCount + before.suffixCount;

	AffixLimits limits;
	if (quality == 6) {
		const uint32_t nativeTotal = items.ItemType(item) != 0x3a ? 6 : 4;
		limits.prefixes            = r.maxPrefixes != 0 ? r.maxPrefixes : 3;
		limits.suffixes            = r.maxSuffixes != 0 ? r.maxSuffixes : 3;
		limits.total               = r.maxAffixes != 0 ? r.maxAffixes : nativeTotal;
		if ((limits.prefixes | limits.suffixes) > 3 || limits.total > nativeTotal) {
			fail(1);
			return R(InvalidArgument);
		}
	} else {
		if (r.maxAffixes > 2 || (r.maxPrefixes | r.maxSuffixes) > 1) {
			fail(1);
			return R(InvalidArgument);
		}
		limits.prefixes = 1;
		limits.suffixes = 1;
		limits.total    = r.maxAffixes != 0 ? r.maxAffixes : 2;
	}

	Payment pay;
	if (const uint32_t rc = PreparePayment(env, session, r, pay); rc != Ok) {
		fail(10);
		return R(rc);
	}

	const uint32_t savedFlags = items.FlagWord(item);
	void*          clone      = items.CloneItem(session.game, item);
	items.SetFlagWord(item, savedFlags);
	const auto verifyOriginal = [&] { return VerifyOriginal(items, session, item, identity, before, tloc); };
	const auto dropTemp = [&] {
		if (clone == item) {
			return false;
		}
		DiscardTemp(items, session, clone);
		if (clone != nullptr) {
			return false;
		}
		return verifyOriginal();
	};
	constexpr const char* Removed =
		"The item changed while OpenLoader removed a temporary copy. Affix changes are blocked until the next game session.";
	const auto dropOr = [&](uint32_t failure) {
		if (!dropTemp()) {
			return latch(Removed);
		}
		fail(failure);
		return R(Unavailable);
	};

	if (!verifyOriginal()) {
		if (clone != item && clone != nullptr) {
			DiscardTemp(items, session, clone);
		}
		return latch("The item changed while OpenLoader made a temporary copy. Affix changes are blocked until the next game session.");
	}
	if (clone == item) {
		return latch("OpenLoader did not get a separate item copy. Affix changes are blocked until the next game session.");
	}
	if (clone == nullptr || !items.HasItemData(clone)) {
		return dropOr(8);
	}
	ItemCloneKey key;
	(void)items.ReadCloneKey(item, key);
	items.SetSeeds(clone, key.seedLow, key.seedHigh);
	if (!VerifyClone(env, item, before, clone)) {
		return dropOr(9);
	}
	StatSnapshot cloneBefore;
	if (!items.SnapshotStats(clone, cloneBefore) || cloneBefore != statsBefore) {
		return dropOr(9);
	}
	AppliedAffix   trial;
	bool           touched = false;
	const uint32_t f       = ApplyAffixChecked(env, clone, r, limits, trial, touched);
	if (f != 0) {
		if (!dropTemp()) {
			return latch(Removed);
		}
		fail(f);
		static constexpr uint32_t Map[5] = {4, 4, 1, 4, 4};
		return R(f >= 3 && f <= 7 ? Map[f - 3] : Unavailable);
	}
	AffixSet cloneAfter;
	if (!touched || !ReadAffixes(items, clone, cloneAfter)) {
		env.Log(core::LogLevel::Warn, "Could not add an affix: the temporary item's new affixes could not be read.");
		return dropOr(9);
	}
	StatSnapshot cloneAfterStats;
	if (!items.SnapshotStats(clone, cloneAfterStats) || cloneAfterStats == cloneBefore) {
		return dropOr(9);
	}
	if (!dropTemp()) {
		return latch(Removed);
	}
	StatSnapshot mid;
	if (!items.SnapshotStats(item, mid) || mid != statsBefore) {
		return latch("The item stats changed during the trial. Affix changes are blocked until the next game session.");
	}

	bool debited = false;
	try {
		debited = DebitPayment(items, session, pay);
	} catch (...) {
		return latch("CRITICAL: An affix payment changed unexpectedly. More affix changes are blocked until the next game session.");
	}
	if (!debited) {
		if (!RestorePayment(items, session, pay)) {
			return latch("CRITICAL: An affix payment could not be restored. More affix changes are blocked until the next game session.");
		}
		fail(10);
		return R(Unavailable);
	}

	AppliedAffix   real;
	bool           realTouched = false;
	const uint32_t g           = ApplyAffixChecked(env, item, r, limits, real, realTouched);
	AffixSet       after;
	StatSnapshot   afterStats;
	const bool     applied = g == 0 && ReadAffixes(items, item, after) && SameIds(after, cloneAfter) && real == trial;
	if (!applied || !items.SnapshotStats(item, afterStats) || !DeltaMatches(statsBefore, cloneBefore, cloneAfterStats, afterStats)) {
		if (!RestorePayment(items, session, pay) || realTouched) {
			return latch("An affix change could not prove a safe rollback. More affix changes are blocked until the next game session.");
		}
		fail(g != 0 ? g : 9);
		return R(Unavailable);
	}
	try {
		CommitPayment(items, session, pay);
	} catch (...) {
		return latch("An affix payment could not be completed safely. More affix changes are blocked until the next game session.");
	}
	try {
		(void)ResendByLocation(items, session, item);
		items.SyncPlayer(session.game, session.player);
	} catch (...) {
		return latch("An affix change could not be published safely. More affix changes are blocked until the next game session.");
	}
	out->failure         = Items::AffixAugmentFailure::None;
	out->appliedKind     = real.kind;
	out->appliedAffixId  = real.id;
	out->appliedSlot     = real.slot;
	out->affixesBefore   = nBefore;
	out->affixesAfter    = after.prefixCount + after.suffixCount;
	out->paymentConsumed = r.paymentQuantity;
	return Result::Success;
} catch (...) {
	return R(Unavailable);
}

// Details and tooltips are not implemented: these slots fail closed without touching caller buffers.
Result __cdecl GetItemDetails(const PluginContext* ctx, ItemHandle, ItemDetails*, ItemStatValue*, uint32_t) noexcept {
	return R(ctx == nullptr ? InvalidArgument : Unsupported);
}

Result __cdecl GetItemTooltip(const PluginContext* ctx, ItemHandle, char*, uint32_t, uint32_t*) noexcept {
	return R(ctx == nullptr ? InvalidArgument : Unsupported);
}

Result __cdecl GetItemPreviewTooltip(const PluginContext* ctx, const ItemPreviewSpec*, char*, uint32_t, uint32_t*) noexcept {
	return R(ctx == nullptr ? InvalidArgument : Unsupported);
}

constexpr uint64_t kCapSharedStashWrite = Items::ItemServiceCapabilityBit(Items::ItemServiceCapability::SharedStashWrite);
constexpr uint64_t kCapAffixAugment     = Items::ItemServiceCapabilityBit(Items::ItemServiceCapability::AffixAugment);

constexpr ItemServiceV050 MakeServiceTable(uint64_t capabilities) noexcept {
	return {
		static_cast<uint32_t>(sizeof(ItemServiceV050)),
		D2RL::ItemService::AbiVersion,
		&GetItemInfo,
		&CreateItem,
		&EditItem,
		&DestroyItem,
		&ExecuteTransaction,
		&EditNativeItem,
		&ExecuteExistingItemTransaction,
		&SplitStack,
		capabilities,
		&AugmentItemAffix,
		&GetItemDetails,
		&GetItemTooltip,
		&GetItemPreviewTooltip,
	};
}

constexpr ItemServiceV050 ServiceTables[4] {
	MakeServiceTable(0),
	MakeServiceTable(kCapSharedStashWrite),
	MakeServiceTable(kCapAffixAugment),
	MakeServiceTable(kCapSharedStashWrite | kCapAffixAugment),
};

bool DefaultNativeHooks(const PluginContext* context) {
	const core::Core* core = core::Core::Active();
	if (core == nullptr) {
		return false;
	}
	const auto runtime = core->ResolveRuntime(context);
	return runtime && D2RL::HasFlag(runtime->flags, D2RL::PluginFlags::NativeHooks);
}

}

// with the shared-stash page lookup of.
D2RL::Items::Result ReadItemInfo(GameDataServices& services, const core::OwnerKey& owner, void* item, uint32_t ownerUnitId,
                                 D2RL::Items::ItemInfo& info) {
	const GameData game = services.Game();
	if (game.units == nullptr || game.items == nullptr || item == nullptr) {
		return R(Unavailable);
	}
	ItemIdentity identity;
	if (!game.units->ReadItemIdentity(item, identity)) {
		return R(Unavailable);
	}
	if (ownerUnitId == 0) {
		ownerUnitId = identity.ownerUnitId;
	}
	uint32_t stashPage = UINT32_MAX;
	if (void* stashOwner = game.items->SharedStashOwner(item); stashOwner != nullptr) {
		if (void* player = game.units->FindPlayer(ownerUnitId); player != nullptr) {
			uint32_t page = UINT32_MAX;
			if (game.items->SharedStashPageOf(player, stashOwner, page) == Ok) {
				stashPage = page;
			}
		}
	}
	D2RL::Items::ItemInfo out {};
	if (!game.items->ReadItemInfo(item, stashPage, out)) {
		return R(Unavailable);
	}
	const ItemHandle handle = services.Handles().AcquireItem(owner, identity.unitId, identity.seed0, identity.seed1, ownerUnitId);
	if (handle == 0) {
		return R(Unavailable);
	}
	out.structSize = D2RL::Items::ItemInfoSize;
	out.flags      = 0;
	out.handle     = handle;
	info           = out;
	return D2RL::Items::Result::Success;
}

ItemProvider::ItemProvider(GameDataServices& services) noexcept : services_(services) {}

const void* ItemProvider::Table() const noexcept {
	const GameData game = services_.Game();
	if (game.runtime == nullptr || game.units == nullptr || game.items == nullptr) {
		return nullptr;
	}
	const uint64_t caps  = game.items->Capabilities();
	const size_t   index = ((caps & kCapSharedStashWrite) != 0 ? 1u : 0u) | ((caps & kCapAffixAugment) != 0 ? 2u : 0u);
	return &ServiceTables[index];
}

bool ItemProvider::NativeHooks(const D2RL::PluginContext* context) const {
	return nativeHooks_ != nullptr ? nativeHooks_(context) : DefaultNativeHooks(context);
}

namespace items_detail {

uint32_t ValidateEdit(ItemGame& items, void* item, const D2RL::Items::ItemEdit& edit, EditPlan& plan) {
	return gamedata::ValidateEdit(items, item, edit, plan);
}

uint32_t ApplyEdit(ItemGame& items, const ItemSession& session, void* item, const D2RL::Items::ItemEdit& edit,
                   const EditPlan& plan) {
	return gamedata::ApplyEdit(items, session, item, edit, plan);
}

uint32_t ResendByLocation(ItemGame& items, const ItemSession& session, void* item) {
	return gamedata::ResendByLocation(items, session, item);
}

uint32_t LogicalQuantity(ItemGame& items, void* item, uint32_t& statId, uint32_t& quantity) {
	return gamedata::LogicalQuantity(items, item, statId, quantity);
}

}

}
