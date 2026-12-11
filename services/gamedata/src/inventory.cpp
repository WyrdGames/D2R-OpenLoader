#include <openloader/gamedata/inventory.h>

#include <openloader/core/core.h>
#include <openloader/core/fault.h>
#include <openloader/gamedata/gamedata.h>

#include <excpt.h>

#include <algorithm>
#include <cstring>
#include <new>

namespace openloader::gamedata {

using namespace D2RL::Inventory;
using D2RL::Items::ItemContainer;
using D2RL::Items::ItemInfo;

namespace {

// Next value of a reference handle counter: zero is skipped.
uint64_t NextHandle(uint64_t& counter) noexcept {
	const uint64_t handle = counter == 0 ? 1 : counter;
	counter               = handle + 1;
	return handle;
}

//[0-9a-z] then [0-9a-z-._], 1..63 characters.
bool ValidLogicalId(const char* id) noexcept {
	const auto lowerOrDigit = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z'); };
	if (!lowerOrDigit(id[0])) {
		return false;
	}
	size_t length = 1;
	for (; id[length] != '\0'; ++length) {
		const char c = id[length];
		if (length >= 63 || !(lowerOrDigit(c) || c == '-' || c == '.' || c == '_')) {
			return false;
		}
	}
	return true;
}

size_t BoundedLength(const char* text, size_t limit) noexcept {
	size_t length = 0;
	while (length < limit && text[length] != '\0') {
		++length;
	}
	return length;
}

// Plugin callbacks run under a structured-exception guard, as the reference
// trampolines do.
bool GuardedPolicy(ItemPolicyCallback callback, const D2RL::PluginContext* context, const ItemPolicyRequest* request,
                   void* userData, uint32_t& decision) noexcept {
	__try {
		decision = static_cast<uint32_t>(callback(context, request, userData));
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
}

bool GuardedItemCallback(ItemCallback callback, const D2RL::PluginContext* context, const ItemInfo* info, void* userData,
                         uint32_t& action, api::FaultCapture* fault) noexcept {
	__try {
		action = static_cast<uint32_t>(callback(context, info, userData));
		return true;
	} __except (core::CaptureFault(GetExceptionInformation(), fault)) {
		return false;
	}
}

InventoryProvider* Provider() noexcept {
	GameDataServices* services = GameDataServices::Current();
	return services != nullptr ? &services->Inventory() : nullptr;
}

// Table entries (reference slots in the table forward to these).
Result __cdecl RegisterPlayerPageEntry(const D2RL::PluginContext* context, const PlayerPageRegistration* registration,
                                       PageRegistrationHandle* handle) noexcept {
	auto* provider = Provider();
	return provider != nullptr ? provider->RegisterPlayerPage(context, registration, handle) : Result::Unavailable;
}
Result __cdecl UnregisterPlayerPageEntry(const D2RL::PluginContext* context, PageRegistrationHandle handle) noexcept {
	auto* provider = Provider();
	return provider != nullptr ? provider->UnregisterPlayerPage(context, handle) : Result::Unavailable;
}
Result __cdecl GetRegistrationInfoEntry(const D2RL::PluginContext* context, PageRegistrationHandle handle,
                                        PageRegistrationInfo* info) noexcept {
	auto* provider = Provider();
	return provider != nullptr ? provider->GetRegistrationInfo(context, handle, info) : Result::Unavailable;
}
Result __cdecl ConfigurePlayerPageEntry(const D2RL::PluginContext* context, PageRegistrationHandle handle,
                                        const PlayerPageConfiguration* configuration) noexcept {
	auto* provider = Provider();
	return provider != nullptr ? provider->ConfigurePlayerPage(context, handle, configuration) : Result::Unavailable;
}
Result __cdecl GetPlayerPageConfigurationInfoEntry(const D2RL::PluginContext* context, PageRegistrationHandle handle,
                                                   PlayerPageConfigurationInfo* info) noexcept {
	auto* provider = Provider();
	return provider != nullptr ? provider->GetPlayerPageConfigurationInfo(context, handle, info) : Result::Unavailable;
}
Result __cdecl ExecuteLocalPlayerMoveEntry(const D2RL::PluginContext* context, PageRegistrationHandle handle,
                                           const LocalPlayerPageMoveRequest* request) noexcept {
	auto* provider = Provider();
	return provider != nullptr ? provider->ExecuteLocalPlayerMove(context, handle, request) : Result::Unavailable;
}
Result __cdecl IsItemTypeCodeKnownEntry(const D2RL::PluginContext* context, ItemTypeFourCC itemType, bool* known) noexcept {
	auto* provider = Provider();
	return provider != nullptr ? provider->IsItemTypeCodeKnown(context, itemType, known) : Result::Unavailable;
}
Result __cdecl ConfigurePlayerPageItemPolicyEntry(const D2RL::PluginContext* context, const PlayerPageItemPolicy* policy) noexcept {
	auto* provider = Provider();
	return provider != nullptr ? provider->ConfigurePlayerPageItemPolicy(context, policy) : Result::Unavailable;
}
Result __cdecl ConfigurePlayerPageCharmPolicyEntry(const D2RL::PluginContext*                 context,
                                                   const PlayerPageCharmPolicyConfiguration* configuration) noexcept {
	auto* provider = Provider();
	return provider != nullptr ? provider->ConfigurePlayerPageCharmPolicy(context, configuration) : Result::Unavailable;
}
Result __cdecl GetLocalPlayerEntry(const D2RL::PluginContext* context, D2RL::PlayerHandle* player) noexcept {
	auto* provider = Provider();
	return provider != nullptr ? provider->GetLocalPlayer(context, player) : Result::Unavailable;
}
Result __cdecl GetCursorItemEntry(const D2RL::PluginContext* context, D2RL::PlayerHandle player, D2RL::ItemHandle* item) noexcept {
	auto* provider = Provider();
	return provider != nullptr ? provider->GetCursorItem(context, player, item) : Result::Unavailable;
}
Result __cdecl GetEquippedItemEntry(const D2RL::PluginContext* context, D2RL::PlayerHandle player, int32_t bodyLocation,
                                    D2RL::ItemHandle* item) noexcept {
	auto* provider = Provider();
	return provider != nullptr ? provider->GetEquippedItem(context, player, bodyLocation, item) : Result::Unavailable;
}
Result __cdecl ForEachInventoryItemEntry(const D2RL::PluginContext* context, D2RL::PlayerHandle player, const ItemFilter* filter,
                                         ItemCallback callback, void* userData) noexcept {
	auto* provider = Provider();
	return provider != nullptr ? provider->ForEachInventoryItem(context, player, filter, callback, userData) : Result::Unavailable;
}

constexpr D2RL::InventoryService InventoryTable {
	D2RL::InventoryServiceSize,
	D2RL::InventoryService::AbiVersion,
	&RegisterPlayerPageEntry,
	&UnregisterPlayerPageEntry,
	&GetRegistrationInfoEntry,
	&ConfigurePlayerPageEntry,
	&GetPlayerPageConfigurationInfoEntry,
	&ExecuteLocalPlayerMoveEntry,
	&IsItemTypeCodeKnownEntry,
	&ConfigurePlayerPageItemPolicyEntry,
	&ConfigurePlayerPageCharmPolicyEntry,
	&GetLocalPlayerEntry,
	&GetCursorItemEntry,
	&GetEquippedItemEntry,
	&ForEachInventoryItemEntry,
};
static_assert(sizeof(InventoryTable) == 112);

constexpr uint32_t SharedStashBit = D2RL::Items::ContainerBit(ItemContainer::SharedStash);

}

struct InventoryProvider::EnumState {
	core::OwnerKey             owner;
	const D2RL::PluginContext* context  = nullptr;
	InventoryGame*             game     = nullptr;
	GameUnits*                 units    = nullptr;
	uint32_t                   mask     = 0;
	uint32_t                   playerId = 0;
	ItemCallback               callback = nullptr;
	void*                      userData = nullptr;
	bool                       stopped  = false;
};

InventoryProvider::InventoryProvider(GameDataServices& services) noexcept : services_(services) {}

InventoryProvider::~InventoryProvider() = default;

const void* InventoryProvider::Table() const noexcept {
	const GameData game = services_.Game();
	if (game.runtime == nullptr || game.units == nullptr || game.inventory == nullptr) {
		return nullptr;
	}
	return &InventoryTable;
}

bool InventoryProvider::ReadThreadAllowed() const noexcept {
	const GameRuntime* runtime = services_.Game().runtime;
	if (runtime == nullptr) {
		return false;
	}
	return runtime->OnUiThread() || (runtime->OnGameThread() && runtime->ScheduledGame() != nullptr);
}

InventoryProvider::Result InventoryProvider::CheckRegistrationLocked(const core::OwnerKey& owner, uint64_t handle) const noexcept {
	if (!registration_.registered || registration_.handle != handle) {
		return Result::NotFound;
	}
	if (!(registration_.owner == owner)) {
		return Result::OwnerMismatch;
	}
	return Result::Success;
}

InventoryProvider::Result InventoryProvider::CheckActiveOwnerTokenLocked(uint64_t ownerToken, uint64_t handle) const noexcept {
	if (!registration_.registered || registration_.handle != handle) {
		return Result::NotFound;
	}
	if (registration_.owner.generation != ownerToken) {
		return Result::OwnerMismatch;
	}
	if (registration_.state != PageRegistrationState::Active) {
		return Result::Busy;
	}
	return Result::Success;
}

// ---------------------------------------------------------------------------
// Custom-page backend (mutex)

bool InventoryProvider::BackendCreateLocked(uint64_t handle) noexcept {
	if (backend_.handle != 0) {
		return false;
	}
	backend_.config = static_cast<uint32_t>(PageConfigurationState::Reserved);
	backend_.reg    = 1;
	backend_.handle = handle;
	return true;
}

bool InventoryProvider::BackendActivateLocked(uint64_t handle) noexcept {
	if (backend_.handle != handle || backend_.reg != 1) {
		return false;
	}
	backend_.reg = 2;
	return true;
}

InventoryProvider::Result InventoryProvider::BackendConfigureLocked(uint64_t handle, uint32_t width, uint32_t height) noexcept {
	if (handle == 0) {
		return Result::InvalidArgument;
	}
	if (backend_.handle != handle) {
		return Result::NotFound;
	}
	if (backend_.reg == 3 || backend_.config == static_cast<uint32_t>(PageConfigurationState::Faulted)) {
		return Result::Busy;
	}
	if (width - 1 >= 16 || height - 1 >= 16) {
		return Result::Unsupported;
	}
	if (backend_.config == static_cast<uint32_t>(PageConfigurationState::Configured) && backend_.width == width &&
	    backend_.height == height) {
		return Result::Success;
	}
	if (backend_.uses != 0 || backend_.nativeUsed) {
		return Result::Busy;
	}
	backend_.config = static_cast<uint32_t>(PageConfigurationState::Configured);
	++backend_.revision;
	backend_.width  = width;
	backend_.height = height;
	return Result::Success;
}

InventoryProvider::Result InventoryProvider::BackendRemoveLocked(uint64_t handle) noexcept {
	if (handle == 0) {
		return Result::InvalidArgument;
	}
	if (backend_.handle != handle) {
		return Result::NotFound;
	}
	if (backend_.uses != 0) {
		return Result::Busy;
	}
	backend_ = Backend {};
	return Result::Success;
}

InventoryProvider::PageUse InventoryProvider::AcquirePageUse() noexcept {
	std::lock_guard lock(backendMutex_);
	if (backend_.reg != 2 || backend_.config != static_cast<uint32_t>(PageConfigurationState::Configured)) {
		return {};
	}
	++backend_.uses;
	return PageUse {backend_.handle, backend_.revision, backend_.width, backend_.height};
}

void InventoryProvider::ReleasePageUse(const PageUse& use) noexcept {
	if (use.handle == 0) {
		return;
	}
	bool idle = false;
	{
		std::lock_guard lock(backendMutex_);
		if (backend_.uses != 0 && backend_.handle == use.handle) {
			--backend_.uses;
			idle = backend_.uses == 0;
		}
	}
	if (idle) {
		backendIdle_.notify_all();
	}
}

bool InventoryProvider::PageUseValid(const PageUse& use) noexcept {
	if (use.handle == 0) {
		return false;
	}
	std::lock_guard lock(backendMutex_);
	return backend_.reg == 2 && backend_.config == static_cast<uint32_t>(PageConfigurationState::Configured) &&
	       backend_.handle == use.handle && backend_.revision == use.revision && backend_.width == use.width &&
	       backend_.height == use.height;
}

bool InventoryProvider::PageCellOf(void* item, const PageUse& use, int32_t& outX, int32_t& outY) noexcept {
	outX = 0;
	outY = 0;
	if (item == nullptr || !PageUseValid(use) || use.width - 1 >= 16 || use.height - 1 >= 16) {
		return false;
	}
	InventoryGame* game = services_.Game().inventory;
	return game != nullptr && game->PageCellOf(item, use.width, use.height, outX, outY);
}

bool InventoryProvider::PageSnapshot(void* inventory, const PageUse& use, void** outItems, uint32_t capacity, uint32_t& outCount) noexcept {
	outCount = 0;
	if (inventory == nullptr || !PageUseValid(use) || use.width - 1 >= 16 || use.height - 1 >= 16) {
		return false;
	}
	if (capacity > 0 && outItems == nullptr) {
		return false;
	}
	InventoryGame* game = services_.Game().inventory;
	return game != nullptr && game->PageSnapshot(inventory, use.width, use.height, outItems, capacity, outCount);
}

bool InventoryProvider::PageSnapshotConsistent(void* inventory, void* const* items, uint32_t count) noexcept {
	if (inventory == nullptr || (count > 0 && items == nullptr)) {
		return false;
	}
	InventoryGame* game = services_.Game().inventory;
	return game != nullptr && game->PageSnapshotConsistent(inventory, items, count);
}

// ---------------------------------------------------------------------------
// Player page lookups (Panel service)

InventoryProvider::Result InventoryProvider::CheckPageOwner(const core::OwnerKey& owner, uint64_t page) noexcept {
	if (page == 0) {
		return Result::InvalidArgument;
	}
	std::lock_guard lock(mutex_);
	if (!registration_.registered || registration_.handle != page) {
		return Result::NotFound;
	}
	if (!(registration_.owner == owner)) {
		return Result::OwnerMismatch;
	}
	return registration_.state == PageRegistrationState::Staged ? Result::Success : Result::Busy;
}

InventoryProvider::Result InventoryProvider::ResolveActivePage(uint64_t page, ResolvedPage& out) noexcept {
	if (page == 0) {
		return Result::InvalidArgument;
	}
	InventoryGame* game = services_.Game().inventory;
	PageUse        use  = AcquirePageUse();
	Result         rc   = Result::Unavailable;
	if (use.handle == page && PageUseValid(use)) {
		rc = Result::Unsupported;
		if (use.width - 1 < 16 && use.height - 1 < 16) {
			void* player = game != nullptr ? game->PageLocalPlayer() : nullptr;
			rc           = game != nullptr ? game->CheckCustomGrid(player, use.width, use.height) : Result::Unavailable;
			if (rc == Result::Success) {
				if (PageUseValid(use)) {
					out = ResolvedPage {player, use.width, use.height};
				} else {
					rc = Result::Unavailable;
				}
			}
		}
	}
	ReleasePageUse(use);
	return rc;
}

InventoryProvider::Result InventoryProvider::ResolvePage(const core::OwnerKey& owner, uint64_t page, ResolvedPage& out) noexcept {
	out = ResolvedPage {};
	{
		std::lock_guard lock(mutex_);
		if (!registration_.registered || registration_.handle != page) {
			return Result::NotFound;
		}
		if (!(registration_.owner == owner)) {
			return Result::OwnerMismatch;
		}
		if (registration_.state != PageRegistrationState::Active) {
			return Result::Busy;
		}
	}
	return ResolveActivePage(page, out);
}

InventoryProvider::Result InventoryProvider::ResolvePageByOwnerToken(uint64_t ownerToken, uint64_t page, ResolvedPage& out) noexcept {
	out = ResolvedPage {};
	if (page == InvalidHandle) {
		return Result::InvalidArgument;
	}
	{
		std::lock_guard lock(mutex_);
		if (const Result check = CheckActiveOwnerTokenLocked(ownerToken, page); check != Result::Success) {
			return check;
		}
	}
	return ResolveActivePage(page, out);
}

InventoryProvider::Result InventoryProvider::LocalPageMove(uint64_t ownerToken, uint64_t page, LocalPlayerPageMoveKind kind, uint32_t x,
                                                           uint32_t y) noexcept {
	if (page == InvalidHandle || (kind != LocalPlayerPageMoveKind::CursorToPage && kind != LocalPlayerPageMoveKind::PageToCursor)) {
		return Result::InvalidArgument;
	}
	{
		std::lock_guard lock(mutex_);
		if (const Result check = CheckActiveOwnerTokenLocked(ownerToken, page); check != Result::Success) {
			return check;
		}
	}
	InventoryGame* game = services_.Game().inventory;
	return game != nullptr ? game->ExecuteLocalMove(page, kind, x, y) : Result::Unavailable;
}

InventoryProvider::Result InventoryProvider::MovePageToStock(uint64_t ownerToken, uint64_t page, int32_t x, int32_t y) noexcept {
	if (page == InvalidHandle || x < 0 || y < 0) {
		return Result::InvalidArgument;
	}
	{
		std::lock_guard lock(mutex_);
		if (const Result check = CheckActiveOwnerTokenLocked(ownerToken, page); check != Result::Success) {
			return check;
		}
	}
	InventoryGame* game = services_.Game().inventory;
	return game != nullptr ? game->ExecuteMovePageToStock(page, x, y) : Result::Unavailable;
}

InventoryProvider::Result InventoryProvider::MoveStockToPage(uint64_t ownerToken, uint64_t page, int32_t x, int32_t y) noexcept {
	if (page == InvalidHandle || x < 0 || y < 0) {
		return Result::InvalidArgument;
	}
	{
		std::lock_guard lock(mutex_);
		if (const Result check = CheckActiveOwnerTokenLocked(ownerToken, page); check != Result::Success) {
			return check;
		}
	}
	InventoryGame* game = services_.Game().inventory;
	return game != nullptr ? game->ExecuteMoveStockToPage(page, x, y) : Result::Unavailable;
}

bool InventoryProvider::CheckInventoryPage(void* owner) noexcept {
	if (owner == nullptr) {
		return false;
	}
	InventoryGame* game = services_.Game().inventory;
	if (game == nullptr || game->PageLocalPlayer() != owner) {
		return false;
	}
	uint32_t w = 0;
	uint32_t h = 0;
	return NativeGridDimensions(w, h);
}

bool InventoryProvider::NativeGridDimensions(uint32_t& width, uint32_t& height) noexcept {
	std::lock_guard lock(backendMutex_);
	if (backend_.reg != 2 || backend_.config != static_cast<uint32_t>(PageConfigurationState::Configured)) {
		return false;
	}
	if (backend_.width - 1 >= 16 || backend_.height - 1 >= 16) {
		return false;
	}
	backend_.nativeUsed = true;
	width               = backend_.width;
	height              = backend_.height;
	return true;
}

InventoryProvider::Result InventoryProvider::FaultPage(uint64_t handle) noexcept {
	if (handle == 0) {
		return Result::InvalidArgument;
	}
	std::lock_guard lock(backendMutex_);
	if (backend_.handle != handle) {
		return Result::NotFound;
	}
	if (backend_.reg != 2) {
		return Result::Busy;
	}
	backend_.config = static_cast<uint32_t>(PageConfigurationState::Faulted);
	return Result::Success;
}

namespace {

struct SavedPageLoadToken {
	static constexpr uint32_t kMagic = 0x53504C54u;
	uint32_t                  magic  = kMagic;
	InventoryProvider::PageUse use;
	void*                     game    = nullptr;
	void*                     player  = nullptr;
	bool                      faulted = false;
};

}

void* InventoryProvider::SavedPageLoadBegin(void* game, void* player) noexcept {
	const PageUse use = AcquirePageUse();
	if (use.handle == 0) {
		return nullptr;
	}
	if (use.width - 1 >= 16 || use.height - 1 >= 16) {
		ReleasePageUse(use);
		return nullptr;
	}
	auto* token = new (std::nothrow) SavedPageLoadToken {SavedPageLoadToken::kMagic, use, game, player, false};
	if (token == nullptr) {
		ReleasePageUse(use);
		return nullptr;
	}
	return token;
}

int32_t InventoryProvider::SavedPagePlace(void* rawToken, void*, void* player, void** item, void** parentSlot) noexcept {
	if (rawToken == nullptr) {
		return 0;
	}
	auto* token = static_cast<SavedPageLoadToken*>(rawToken);
	if (token->magic != SavedPageLoadToken::kMagic) {
		return 0;
	}
	const auto fail = [&]() noexcept -> int32_t {
		token->faulted = true;
		return 0;
	};
	if (!PageUseValid(token->use) || player == nullptr || player != token->player || item == nullptr || *item == nullptr ||
	    (parentSlot != nullptr && *parentSlot != nullptr)) {
		return fail();
	}
	InventoryGame* game = services_.Game().inventory;
	if (game == nullptr || !game->IsItemUnit(*item)) {
		return fail();
	}
	void* inventory = game->UnitInventory(player);
	if (inventory == nullptr) {
		return fail();
	}
	uint8_t  page = 0xff;
	uint32_t x    = 0;
	uint32_t y    = 0;
	uint8_t  w    = 0;
	uint8_t  h    = 0;
	if (!game->ReadSavedItemPlacement(*item, page, x, y, w, h)) {
		return fail();
	}
	if (page != 6 || w == 0 || h == 0 || x >= token->use.width || y >= token->use.height || w > token->use.width - x ||
	    h > token->use.height - y) {
		return fail();
	}
	ItemPolicyDecision decision = ItemPolicyDecision::Unknown;
	if (EvaluateItemPolicy(token->use.handle, *item, ItemPlacementReason::SavedItemRestore, &decision) != Result::Success) {
		return fail();
	}
	if (decision != ItemPolicyDecision::Allow && decision != ItemPolicyDecision::RemoveOnly) {
		return fail();
	}
	if (!PageUseValid(token->use)) {
		return fail();
	}
	if (!game->PlaceSavedCustomPageItem(inventory, *item, token->use.width, token->use.height, x, y, w, h)) {
		return fail();
	}
	return 1;
}

bool InventoryProvider::SavedPageLoadEnd(void* rawToken, bool loadSucceeded) noexcept {
	if (rawToken == nullptr) {
		return false;
	}
	auto* token = static_cast<SavedPageLoadToken*>(rawToken);
	if (token->magic != SavedPageLoadToken::kMagic) {
		return false;
	}
	const bool valid = PageUseValid(token->use);
	const bool ok    = loadSucceeded && !token->faulted && valid;
	ReleasePageUse(token->use);
	token->magic = 0;
	delete token;
	return ok;
}

// ---------------------------------------------------------------------------
// Owner lifecycle

bool InventoryProvider::PublishOwner(const core::OwnerKey& owner) noexcept {
	// PublishOwnerInventoryRegistrations
	std::lock_guard lock(mutex_);
	if (!registration_.registered || !(registration_.owner == owner)) {
		return true;
	}
	std::lock_guard backendLock(backendMutex_);
	if (backend_.handle != registration_.handle || backend_.reg != 1) {
		return false;
	}
	backend_.reg             = 2;
	registration_.state      = PageRegistrationState::Active;
	registration_.ownerState = core::OwnerState::Published;
	return true;
}

void InventoryProvider::QuiesceOwner(const core::OwnerKey& owner) noexcept {
	// Drops the owner's player and item handles,
	// then closes its page.
	try {
		services_.Handles().ReleaseOwner(owner);
	} catch (...) {
	}
	std::lock_guard lock(mutex_);
	if (!registration_.registered || !(registration_.owner == owner)) {
		return;
	}
	registration_.state      = PageRegistrationState::Closing;
	registration_.ownerState = core::OwnerState::Quiesced;
	std::lock_guard backendLock(backendMutex_);
	if (backend_.handle == registration_.handle) {
		backend_.reg    = 3;
		backend_.config = static_cast<uint32_t>(PageConfigurationState::Closing);
	}
}

void InventoryProvider::FinalizeOwner(const core::OwnerKey& owner) noexcept {
	// Drops the handles, resets the backend once no
	// page use is in flight, then clears the registration.
	try {
		services_.Handles().ReleaseOwner(owner);
	} catch (...) {
	}
	std::lock_guard lock(mutex_);
	if (!registration_.registered || !(registration_.owner == owner)) {
		return;
	}
	{
		std::unique_lock backendLock(backendMutex_);
		backend_.reg = 3;
		if (backend_.handle != 0) {
			backend_.config = static_cast<uint32_t>(PageConfigurationState::Closing);
		}
		backendIdle_.wait(backendLock, [this] { return backend_.uses == 0; });
		backend_ = Backend {};
	}
	registration_ = Registration {};
}

// ---------------------------------------------------------------------------
// Page registration

Result InventoryProvider::RegisterPlayerPage(const D2RL::PluginContext* context, const PlayerPageRegistration* registration,
                                             PageRegistrationHandle* handle) noexcept {
	try {
		if (handle == nullptr) {
			return Result::InvalidArgument;
		}
		*handle = InvalidHandle;
		if (registration == nullptr || registration->structSize < PlayerPageRegistrationRequiredSize ||
		    registration->logicalId == nullptr) {
			return Result::InvalidArgument;
		}
		if (registration->flags != 0) {
			return Result::Unsupported;
		}
		if (!ValidLogicalId(registration->logicalId)) {
			return Result::InvalidArgument;
		}
		auto use = services_.Core().Owners().Acquire(context, core::AcquirePolicy::Active);
		if (!use) {
			return Result::OwnerInactive;
		}
		const char*  pluginId       = context->pluginId;
		const size_t pluginIdLength = pluginId != nullptr ? BoundedLength(pluginId, 64) : 0;
		if (pluginIdLength == 0 || pluginIdLength >= 64) {
			return Result::InvalidArgument;
		}
		if (context->loadScope != D2RL::LoadScope::Mod && context->loadScope != D2RL::LoadScope::Global) {
			return Result::InvalidArgument;
		}

		std::lock_guard lock(mutex_);
		if (registration_.registered) {
			return Result::Conflict;
		}
		Registration entry;
		entry.registered = true;
		entry.owner      = use.Snapshot().key;
		entry.ownerState = use.Snapshot().state;
		entry.handle     = NextHandle(handleCounter_);
		entry.loadScope  = context->loadScope;
		entry.state      = use.Snapshot().state == core::OwnerState::Loading ? PageRegistrationState::Staged
		                                                                     : PageRegistrationState::Active;
		entry.pluginId.assign(pluginId, pluginIdLength);
		entry.logicalId = registration->logicalId;

		std::lock_guard backendLock(backendMutex_);
		if (!BackendCreateLocked(entry.handle)) {
			return Result::Unavailable;
		}
		if (entry.state == PageRegistrationState::Active && !BackendActivateLocked(entry.handle)) {
			(void)BackendRemoveLocked(entry.handle);
			return Result::Unavailable;
		}
		registration_ = std::move(entry);
		*handle       = registration_.handle;
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

Result InventoryProvider::UnregisterPlayerPage(const D2RL::PluginContext* context, PageRegistrationHandle handle) noexcept {
	if (handle == InvalidHandle) {
		return Result::InvalidArgument;
	}
	auto use = services_.Core().Owners().Acquire(context, core::AcquirePolicy::IncludeTeardown);
	if (!use) {
		return Result::OwnerInactive;
	}
	std::lock_guard lock(mutex_);
	if (const Result check = CheckRegistrationLocked(use.Snapshot().key, handle); check != Result::Success) {
		return check;
	}
	{
		std::lock_guard backendLock(backendMutex_);
		if (const Result removed = BackendRemoveLocked(handle); removed != Result::Success) {
			return removed;
		}
	}
	registration_ = Registration {};
	return Result::Success;
}

Result InventoryProvider::GetRegistrationInfo(const D2RL::PluginContext* context, PageRegistrationHandle handle,
                                              PageRegistrationInfo* info) noexcept {
	if (handle == InvalidHandle || info == nullptr || info->structSize < PageRegistrationInfoRequiredSize) {
		return Result::InvalidArgument;
	}
	auto use = services_.Core().Owners().Acquire(context, core::AcquirePolicy::IncludeTeardown);
	if (!use) {
		return Result::OwnerInactive;
	}
	std::lock_guard lock(mutex_);
	if (const Result check = CheckRegistrationLocked(use.Snapshot().key, handle); check != Result::Success) {
		return check;
	}
	PageRegistrationInfo out {};
	out.structSize      = info->structSize;
	out.flags           = registration_.infoFlags;
	out.handle          = registration_.handle;
	out.ownerGeneration = registration_.owner.generation;
	out.state           = registration_.state;
	out.reserved        = 0;
	std::memcpy(info, &out, std::min<size_t>(info->structSize, sizeof(out)));
	return Result::Success;
}

Result InventoryProvider::ConfigurePlayerPage(const D2RL::PluginContext* context, PageRegistrationHandle handle,
                                              const PlayerPageConfiguration* configuration) noexcept {
	if (handle == InvalidHandle || configuration == nullptr || configuration->structSize < PlayerPageConfigurationRequiredSize) {
		return Result::InvalidArgument;
	}
	if (configuration->flags != 0) {
		return Result::Unsupported;
	}
	auto use = services_.Core().Owners().Acquire(context, core::AcquirePolicy::Active);
	if (!use) {
		return Result::OwnerInactive;
	}
	std::lock_guard lock(mutex_);
	if (const Result check = CheckRegistrationLocked(use.Snapshot().key, handle); check != Result::Success) {
		return check;
	}
	std::lock_guard backendLock(backendMutex_);
	return BackendConfigureLocked(handle, configuration->width, configuration->height);
}

Result InventoryProvider::GetPlayerPageConfigurationInfo(const D2RL::PluginContext* context, PageRegistrationHandle handle,
                                                         PlayerPageConfigurationInfo* info) noexcept {
	if (handle == InvalidHandle) {
		return Result::InvalidArgument;
	}
	if (info == nullptr || info->structSize < PlayerPageConfigurationInfoRequiredSize) {
		return Result::InvalidArgument;
	}
	auto use = services_.Core().Owners().Acquire(context, core::AcquirePolicy::IncludeTeardown);
	if (!use) {
		return Result::OwnerInactive;
	}
	std::lock_guard lock(mutex_);
	if (const Result check = CheckRegistrationLocked(use.Snapshot().key, handle); check != Result::Success) {
		return check;
	}
	std::lock_guard backendLock(backendMutex_);
	if (backend_.handle != handle) {
		return Result::NotFound;
	}
	PlayerPageConfigurationInfo out {};
	out.structSize            = info->structSize;
	out.flags                 = backend_.config == static_cast<uint32_t>(PageConfigurationState::Configured)
	                                ? PlayerPageConfigurationInfoFlagSaveLoadProtected
	                                : 0;
	out.handle                = backend_.handle;
	out.configurationRevision = backend_.revision;
	out.width                 = backend_.width;
	out.height                = backend_.height;
	out.state                 = static_cast<PageConfigurationState>(backend_.config);
	out.reserved              = 0;
	std::memcpy(info, &out, std::min<size_t>(info->structSize, sizeof(out)));
	return Result::Success;
}

Result InventoryProvider::ExecuteLocalPlayerMove(const D2RL::PluginContext* context, PageRegistrationHandle handle,
                                                 const LocalPlayerPageMoveRequest* request) noexcept {
	if (handle == InvalidHandle || request == nullptr || request->structSize < LocalPlayerPageMoveRequestRequiredSize) {
		return Result::InvalidArgument;
	}
	if (request->flags != 0) {
		return Result::Unsupported;
	}
	if (request->kind != LocalPlayerPageMoveKind::CursorToPage && request->kind != LocalPlayerPageMoveKind::PageToCursor) {
		return Result::InvalidArgument;
	}
	auto use = services_.Core().Owners().Acquire(context, core::AcquirePolicy::Active);
	if (!use || use.Snapshot().state != core::OwnerState::Published) {
		return Result::OwnerInactive;
	}
	{
		std::lock_guard lock(mutex_);
		if (const Result check = CheckRegistrationLocked(use.Snapshot().key, handle); check != Result::Success) {
			return check;
		}
		if (registration_.state != PageRegistrationState::Active) {
			return Result::Busy;
		}
	}
	// The move runs without the registration lock: it reaches the item policy
	// (EvaluateItemPolicy), which takes it.
	InventoryGame* game = services_.Game().inventory;
	if (game == nullptr) {
		return Result::Unavailable;
	}
	return game->ExecuteLocalMove(handle, request->kind, request->x, request->y);
}

Result InventoryProvider::IsItemTypeCodeKnown(const D2RL::PluginContext* context, ItemTypeFourCC itemType, bool* known) noexcept {
	//. No thread check.
	if (context == nullptr || known == nullptr) {
		return Result::InvalidArgument;
	}
	*known   = false;
	auto use = services_.Core().Owners().Acquire(context, core::AcquirePolicy::Active);
	if (!use || use.Snapshot().state != core::OwnerState::Published) {
		return Result::OwnerInactive;
	}
	InventoryGame* game = services_.Game().inventory;
	if (game == nullptr) {
		return Result::Unavailable;
	}
	const std::optional<uint32_t> count = game->ItemTypeCount();
	if (!count || *count == 0) {
		return Result::Unavailable;
	}
	for (uint32_t row = 0; row < *count; ++row) {
		if (ItemTypeFourCCEquals(game->ItemTypeCode(row), itemType)) {
			*known = true;
			break;
		}
	}
	return Result::Success;
}

Result InventoryProvider::ConfigurePlayerPageItemPolicy(const D2RL::PluginContext* context, const PlayerPageItemPolicy* policy) noexcept {
	if (context == nullptr || policy == nullptr || policy->structSize < PlayerPageItemPolicyRequiredSize ||
	    policy->page == InvalidHandle) {
		return Result::InvalidArgument;
	}
	if (policy->flags != 0) {
		return Result::Unsupported;
	}
	auto use = services_.Core().Owners().Acquire(context, core::AcquirePolicy::Active);
	if (!use) {
		return Result::OwnerInactive;
	}
	std::lock_guard lock(mutex_);
	if (const Result check = CheckRegistrationLocked(use.Snapshot().key, policy->page); check != Result::Success) {
		return check;
	}
	if (registration_.state == PageRegistrationState::Closing) {
		return Result::Busy;
	}
	registration_.policy   = policy->callback;
	registration_.userData = policy->callback != nullptr ? policy->userData : nullptr;
	return Result::Success;
}

Result InventoryProvider::ConfigurePlayerPageCharmPolicy(const D2RL::PluginContext*                 context,
                                                         const PlayerPageCharmPolicyConfiguration* configuration) noexcept {
	if (context == nullptr || configuration == nullptr ||
	    configuration->structSize < PlayerPageCharmPolicyConfigurationRequiredSize) {
		return Result::InvalidArgument;
	}
	const uint32_t policy = static_cast<uint32_t>(configuration->policy);
	if (policy - 1 >= 3 || configuration->page == InvalidHandle) {
		return Result::InvalidArgument;
	}
	const uint32_t tint = configuration->flags & PlayerPageInactiveCharmTintMask;
	if (tint >= 6 || configuration->flags >= 8) {
		return Result::Unsupported;
	}
	auto use = services_.Core().Owners().Acquire(context, core::AcquirePolicy::Active);
	if (!use) {
		return Result::OwnerInactive;
	}
	std::lock_guard lock(mutex_);
	if (const Result check = CheckRegistrationLocked(use.Snapshot().key, configuration->page); check != Result::Success) {
		return check;
	}
	if (registration_.state != PageRegistrationState::Staged) {
		return Result::Busy;
	}
	registration_.charmPolicy = policy;
	registration_.charmTint   = tint;
	return Result::Success;
}

bool InventoryProvider::CharmContainerActive(uint8_t container) const noexcept {
	std::lock_guard lock(mutex_);
	if (registration_.registered && registration_.state == PageRegistrationState::Active) {
		switch (static_cast<PlayerPageCharmPolicy>(registration_.charmPolicy)) {
		case PlayerPageCharmPolicy::StockInventoryAndPlayerPage:
			return container == 6 || container == 0;
		case PlayerPageCharmPolicy::PlayerPageOnly:
			return container == 6;
		default:
			break;
		}
	}
	return container == 0;
}

uint32_t InventoryProvider::InactiveCharmTint() const noexcept {
	std::lock_guard lock(mutex_);
	if (registration_.registered && registration_.state == PageRegistrationState::Active && registration_.charmTint <= 5) {
		return registration_.charmTint;
	}
	return 0;
}

Result InventoryProvider::EvaluateItemPolicy(uint64_t page, void* item, ItemPlacementReason reason,
                                             ItemPolicyDecision* decision) noexcept {
	try {
		if (page == InvalidHandle || item == nullptr || decision == nullptr) {
			return Result::InvalidArgument;
		}
		*decision = ItemPolicyDecision::Unknown;
		if (reason != ItemPlacementReason::LocalMove && reason != ItemPlacementReason::SavedItemRestore) {
			return Result::InvalidArgument;
		}
		core::OwnerKey     owner;
		ItemPolicyCallback callback = nullptr;
		void*              userData = nullptr;
		{
			std::lock_guard lock(mutex_);
			if (!registration_.registered || registration_.handle != page) {
				return Result::NotFound;
			}
			if (registration_.state != PageRegistrationState::Active) {
				return Result::Busy;
			}
			if (registration_.policy == nullptr) {
				*decision = ItemPolicyDecision::Allow;
				return Result::Success;
			}
			owner    = registration_.owner;
			callback = registration_.policy;
			userData = registration_.userData;
		}
		auto use = services_.Core().Owners().AcquirePublished(owner.context);
		if (!use || !(use.Snapshot().key == owner) || use.Snapshot().state != core::OwnerState::Published) {
			return Result::OwnerInactive;
		}

		// The item's type and every type it matches.
		InventoryGame* game = services_.Game().inventory;
		if (game == nullptr) {
			return Result::Unavailable;
		}
		if (!game->IsPolicyItem(item)) {
			return Result::InvalidArgument;
		}
		const std::optional<uint32_t> count = game->ItemTypeCount();
		if (!count) {
			return Result::Unavailable;
		}
		std::vector<ItemTypeFourCC> types;
		for (uint32_t row = 0; row < *count; ++row) {
			if (game->ItemIsType(item, row)) {
				types.push_back(game->ItemTypeCode(row));
			}
		}
		if (types.size() > UINT32_MAX) {
			return Result::Unavailable;
		}

		ItemPolicyRequest request {};
		request.structSize            = ItemPolicyRequestSize;
		request.flags                 = 0;
		request.page                  = page;
		request.reason                = reason;
		request.matchingItemTypeCount = static_cast<uint32_t>(types.size());
		request.matchingItemTypes     = types.empty() ? nullptr : types.data();
		uint32_t result               = 0;
		if (!GuardedPolicy(callback, owner.context, &request, userData, result) || result - 1 >= 3) {
			return Result::CallbackFault;
		}
		*decision = static_cast<ItemPolicyDecision>(result);
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

// ---------------------------------------------------------------------------
// Player and item reads

InventoryProvider::Result InventoryProvider::ResolvePlayer(const core::OwnerKey& owner, D2RL::PlayerHandle handle, void*& unit) noexcept {
	unit = nullptr;
	if (handle == D2RL::InvalidPlayerHandle) {
		return Result::InvalidArgument;
	}
	HandleRegistry::Player player;
	switch (services_.Handles().ResolvePlayer(owner, handle, player)) {
	case HandleRegistry::Status::Ok:
		break;
	case HandleRegistry::Status::OwnerMismatch:
		return Result::OwnerMismatch;
	default:
		return Result::StaleHandle;
	}
	GameUnits* units = services_.Game().units;
	unit             = units != nullptr ? units->FindPlayer(player.unitId) : nullptr;
	return unit != nullptr ? Result::Success : Result::StaleHandle;
}

Result InventoryProvider::GetLocalPlayer(const D2RL::PluginContext* context, D2RL::PlayerHandle* player) noexcept {
	try {
		if (player == nullptr) {
			return Result::InvalidArgument;
		}
		*player = D2RL::InvalidPlayerHandle;
		if (context == nullptr) {
			return Result::InvalidArgument;
		}
		if (!ReadThreadAllowed()) {
			return Result::Busy;
		}
		auto use = services_.Core().Owners().Acquire(context, core::AcquirePolicy::Active);
		if (!use || use.Snapshot().state != core::OwnerState::Published) {
			return Result::OwnerInactive;
		}
		const GameData game = services_.Game();
		if (game.runtime == nullptr || game.units == nullptr) {
			return Result::Unavailable;
		}
		if (game.runtime->OnUiThread() && game.runtime->SessionToken() != 0) {
			if (void* unit = game.units->LocalPlayer(); unit != nullptr) {
				const uint64_t handle = services_.Handles().AcquirePlayer(use.Snapshot().key, game.units->PlayerUnitId(unit));
				if (handle == 0) {
					return Result::Unavailable;
				}
				*player = handle;
				return Result::Success;
			}
		}
		if (game.runtime->OnGameThread() && game.runtime->ScheduledGame() != nullptr) {
			return Result::Busy;
		}
		return Result::Unavailable;
	} catch (...) {
		return Result::Unavailable;
	}
}

Result InventoryProvider::GetCursorItem(const D2RL::PluginContext* context, D2RL::PlayerHandle player, D2RL::ItemHandle* item) noexcept {
	try {
		if (item == nullptr) {
			return Result::InvalidArgument;
		}
		*item = D2RL::InvalidItemHandle;
		if (context == nullptr) {
			return Result::InvalidArgument;
		}
		if (!ReadThreadAllowed()) {
			return Result::Busy;
		}
		auto use = services_.Core().Owners().Acquire(context, core::AcquirePolicy::Active);
		if (!use || use.Snapshot().state != core::OwnerState::Published) {
			return Result::OwnerInactive;
		}
		const GameData game = services_.Game();
		if (game.inventory == nullptr || game.units == nullptr) {
			return Result::Unavailable;
		}
		void* unit = nullptr;
		if (const Result resolved = ResolvePlayer(use.Snapshot().key, player, unit); resolved != Result::Success) {
			return resolved;
		}
		void* inventory = game.inventory->UnitInventory(unit);
		if (inventory == nullptr) {
			return Result::Unavailable;
		}
		void* native = game.inventory->CursorItem(inventory);
		if (native == nullptr) {
			return Result::NotFound;
		}
		ItemIdentity identity;
		uint64_t     handle = 0;
		if (game.units->ReadItemIdentity(native, identity)) {
			handle = services_.Handles().AcquireItem(use.Snapshot().key, identity.unitId, identity.seed0, identity.seed1,
			                                         game.units->PlayerUnitId(unit));
		}
		if (handle == 0) {
			return Result::Unavailable;
		}
		*item = handle;
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

Result InventoryProvider::GetEquippedItem(const D2RL::PluginContext* context, D2RL::PlayerHandle player, int32_t bodyLocation,
                                          D2RL::ItemHandle* item) noexcept {
	try {
		if (item == nullptr) {
			return Result::InvalidArgument;
		}
		*item = D2RL::InvalidItemHandle;
		if (static_cast<uint32_t>(bodyLocation) >= 0x100) {
			return Result::InvalidArgument;
		}
		if (context == nullptr) {
			return Result::InvalidArgument;
		}
		if (!ReadThreadAllowed()) {
			return Result::Busy;
		}
		auto use = services_.Core().Owners().Acquire(context, core::AcquirePolicy::Active);
		if (!use || use.Snapshot().state != core::OwnerState::Published) {
			return Result::OwnerInactive;
		}
		const GameData game = services_.Game();
		if (game.inventory == nullptr || game.units == nullptr) {
			return Result::Unavailable;
		}
		void* unit = nullptr;
		if (const Result resolved = ResolvePlayer(use.Snapshot().key, player, unit); resolved != Result::Success) {
			return resolved;
		}
		void* inventory = game.inventory->UnitInventory(unit);
		if (inventory == nullptr) {
			return Result::Unavailable;
		}
		void* native = game.inventory->EquippedItem(inventory, bodyLocation);
		if (native == nullptr) {
			return Result::NotFound;
		}
		ItemIdentity identity;
		uint64_t     handle = 0;
		if (game.units->ReadItemIdentity(native, identity)) {
			handle = services_.Handles().AcquireItem(use.Snapshot().key, identity.unitId, identity.seed0, identity.seed1,
			                                         game.units->PlayerUnitId(unit));
		}
		if (handle == 0) {
			return Result::Unavailable;
		}
		*item = handle;
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

InventoryProvider::Result InventoryProvider::VisitItem(EnumState& state, void* item, uint32_t sharedStashPage) noexcept {
	const ItemContainer container = state.game->ItemContainer(item);
	if (((state.mask >> (static_cast<uint32_t>(container) & 0x1f)) & 1) == 0) {
		return Result::Success;
	}
	ItemInfo info {};
	if (!state.game->ReadItemInfo(item, sharedStashPage, info)) {
		return Result::InvalidArgument;
	}
	info.structSize = D2RL::Items::ItemInfoSize;
	ItemIdentity identity;
	uint64_t     handle = 0;
	if (state.units->ReadItemIdentity(item, identity)) {
		handle = services_.Handles().AcquireItem(state.owner, identity.unitId, identity.seed0, identity.seed1, state.playerId);
	}
	info.handle = handle;
	if (handle == 0) {
		return Result::Unavailable;
	}

	uint32_t          action = 0;
	const char*       detail = nullptr;
	api::FaultCapture fault;
	if (!GuardedItemCallback(state.callback, state.context, &info, state.userData, action, &fault)) {
		detail = "An inventory item callback raised a structured exception.";
	} else if (action == static_cast<uint32_t>(IterationAction::Continue)) {
		return Result::Success;
	} else if (action == static_cast<uint32_t>(IterationAction::Stop)) {
		state.stopped = true;
		return Result::Success;
	} else {
		detail = "An inventory item callback returned an invalid result.";
	}
	// ReportPluginRuntimeFault(context, "Plugin callback failed", detail)
	services_.Core().Log().Write(core::LogLevel::Error, std::string("Plugin callback failed: ") + detail);
	services_.Core().HandleRuntimeFault(state.context, detail, &fault);
	return Result::CallbackFault;
}

InventoryProvider::Result InventoryProvider::WalkInventory(EnumState& state, void* inventory, uint32_t sharedStashPage) noexcept {
	if (inventory == nullptr) {
		return Result::Unavailable;
	}
	std::vector<void*> seen;
	void*              item = state.game->FirstItem(inventory);
	do {
		if (item == nullptr) {
			// The cursor item is visited last unless the walk already saw it.
			void* cursor = state.game->CursorItem(inventory);
			if (cursor != nullptr && std::find(seen.begin(), seen.end(), cursor) == seen.end()) {
				return VisitItem(state, cursor, sharedStashPage);
			}
			return Result::Success;
		}
		if (seen.size() > 0xffff) {
			return Result::Unavailable;
		}
		if (std::find(seen.begin(), seen.end(), item) != seen.end() || !state.game->IsItemUnit(item)) {
			return Result::Unavailable;
		}
		seen.push_back(item);
		void* next = state.game->NextItem(item);
		if (const Result visited = VisitItem(state, item, sharedStashPage); visited != Result::Success) {
			return visited;
		}
		item = next;
	} while (!state.stopped);
	return Result::Success;
}

Result InventoryProvider::ForEachInventoryItem(const D2RL::PluginContext* context, D2RL::PlayerHandle player, const ItemFilter* filter,
                                               ItemCallback callback, void* userData) noexcept {
	try {
		if (callback == nullptr) {
			return Result::InvalidArgument;
		}
		uint32_t mask = D2RL::Items::AllItemContainers;
		if (filter != nullptr) {
			if (filter->structSize < ItemFilterRequiredSize) {
				return Result::InvalidArgument;
			}
			if (filter->reserved != 0 || filter->flags != 0) {
				return Result::Unsupported;
			}
			mask = filter->containerMask;
		}
		if (context == nullptr) {
			return Result::InvalidArgument;
		}
		if (!ReadThreadAllowed()) {
			return Result::Busy;
		}
		auto use = services_.Core().Owners().Acquire(context, core::AcquirePolicy::Active);
		if (!use || use.Snapshot().state != core::OwnerState::Published) {
			return Result::OwnerInactive;
		}
		const GameData game = services_.Game();
		if (game.inventory == nullptr || game.units == nullptr) {
			return Result::Unavailable;
		}
		void* unit = nullptr;
		if (const Result resolved = ResolvePlayer(use.Snapshot().key, player, unit); resolved != Result::Success) {
			return resolved;
		}
		EnumState state;
		state.owner    = use.Snapshot().key;
		state.context  = context;
		state.game     = game.inventory;
		state.units    = game.units;
		state.mask     = mask;
		state.playerId = game.units->PlayerUnitId(unit);
		state.callback = callback;
		state.userData = userData;

		Result result = WalkInventory(state, game.inventory->UnitInventory(unit), UINT32_MAX);
		if (result != Result::Success || state.stopped || (mask & SharedStashBit) == 0) {
			return result;
		}
		std::vector<InventoryGame::StashTab> tabs;
		if (const Result listed = game.inventory->SharedStashTabs(unit, tabs); listed != Result::Success) {
			return listed;
		}
		for (const auto& tab : tabs) {
			// The tab body by unit id (same lookup as),
			// skipped unless it carries the sharedstash state.
			void* body = game.units->FindPlayer(tab.unitId);
			if (body == nullptr || !game.inventory->HasSharedStashState(body)) {
				continue;
			}
			result = WalkInventory(state, game.inventory->UnitInventory(body), tab.page);
			if (result != Result::Success || state.stopped) {
				break;
			}
		}
		return result;
	} catch (...) {
		return Result::Unavailable;
	}
}

}
