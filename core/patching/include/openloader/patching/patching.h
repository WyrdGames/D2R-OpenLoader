#pragma once

// Patching engine: owner-scoped byte patches, native
// inline hooks, the Mutation and Diagnostics services, and startup JSON
// memory patches. The plugin host supplies owners through HostBridge and
// drives owner teardown through the OnOwner* entry points.

#include <D2RLPlugin/api.h>
#include <D2RLPlugin/context.h>
#include <D2RLPlugin/diagnostics.h>
#include <D2RLPlugin/hooks.h>
#include <D2RLPlugin/mutations.h>
#include <D2RLPlugin/patching.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::patching {

// Opaque owner identifier assigned by the host. Zero means "no owner record";
// direct byte patches from such a context are still tracked by plugin ID.
using OwnerId = uint64_t;
inline constexpr OwnerId NoOwner = 0;

struct OwnerInfo {
	OwnerId     id          = NoOwner;
	uint64_t    generation  = 0;
	// Plugin ID string recorded in range records. The engine copies it.
	const char* pluginId    = nullptr;
	// PluginFlags::NativeHooks from the plugin's metadata.
	bool        nativeHooks = false;
};

enum class LogLevel : uint32_t { Info, Warn, Error };

class HostBridge {
public:
	virtual ~HostBridge() = default;

	// Looks up the owner record for the original context address in any
	// state. Used by the direct PluginApi patch and hook functions.
	virtual bool FindOwner(const D2RL::PluginContext* context, OwnerInfo& owner) noexcept = 0;

	// Takes an owner-use reference with the acquisition policy flag clear
	// (loading or published owners only). Service methods call this.
	virtual bool AcquireOwnerUse(const D2RL::PluginContext* context, OwnerInfo& owner, uintptr_t& use) noexcept = 0;
	virtual void ReleaseOwnerUse(uintptr_t use) noexcept = 0;

	virtual void Log(const D2RL::PluginContext* context, LogLevel level, const char* message) noexcept = 0;

	// A line for the OpenLoader log itself rather than the plugin's log. The
	// reference core writes one there for every failed installInlineHook. The
	// default hands it to Log without a context.
	virtual void LogCore(LogLevel level, const char* message) noexcept { Log(nullptr, level, message); }

	// Base address of the loaded D2R.exe image, or zero before it is mapped.
	virtual uintptr_t GameImageBase() noexcept = 0;

	// Mapped bytes at GameImageBase when the host knows them (headers are then never read); zero reads SizeOfImage from the PE headers.
	virtual uint32_t GameImageSize() noexcept { return 0; }
};

struct EngineOptions {
	// Extension: restore direct PluginApi byte patches from saved original
	// bytes when the owner is quiesced. The reference core leaves them applied.
	bool restoreDirectPatchesOnQuiesce = false;
};

// Installs the host bridge. Must be called before any table function is used.
void Initialize(HostBridge* bridge, const EngineOptions& options = {});

// Removes every hook and range record and forgets all owners. Intended for
// process shutdown and tests; does not restore direct byte patches.
void Shutdown();

// ---------------------------------------------------------------------------
// Host entry points for owner teardown.
// Reference order on explicit unload: OnOwnerQuiesce, OnOwnerRemoveInlineHooks,
// the plugin's unload export, OnOwnerFinalize. On failed activation the host
// calls OnOwnerQuiesce and OnOwnerRemoveInlineHooks before releasing the DLL.
// The runtime-fault quiesce path calls only OnOwnerQuiesce.
// ---------------------------------------------------------------------------

// Restores the owner's committed and rollback-failed Mutation transactions in
// reverse order and closes its open ones.
void OnOwnerQuiesce(OwnerId owner);

// Removes the owner's direct native inline hooks. Status Ok or NotCreated
// drops the hook's range record. The owner's hook list is cleared either way.
void OnOwnerRemoveInlineHooks(OwnerId owner);

// Erases the owner's Mutation transaction records in any state and forgets
// the owner. Range records of direct byte patches remain (reference behaviour).
void OnOwnerFinalize(OwnerId owner);

// ---------------------------------------------------------------------------
// SDK-shaped function tables for the host to register.
// ---------------------------------------------------------------------------

// Fills patchBytes, patchFill, patchWrite, patchRel32, checkExpectedBytes and
// installInlineHook. Other fields are left untouched.
void FillPluginApi(D2RL::PluginApi& api);

// Service ID 19, version 1.
const D2RL::MutationService& MutationServiceTable();

// Service ID 10, version 1.
const D2RL::DiagnosticsService& DiagnosticsServiceTable();

// Extension (not in the reference core): opt-in chaining of several inline hooks
// at one address. The default installInlineHook keeps the reference result,
// which rejects a second hook at an already hooked address.
using RemoveChainedInlineHookFn = bool(__cdecl*)(const D2RL::PluginContext* ctx, uint64_t rva, void* target) noexcept;

struct ChainedHookExtension {
	uint32_t                  extensionSize;
	uint32_t                  extensionVersion;
	// Same registration and validation as installInlineHook. When the
	// address is already hooked, the expected bytes are compared with the
	// original bytes saved by the first hook, and the new detour is placed in
	// front of the existing ones. `original` calls the next detour in the
	// chain, ending at the relocated original code.
	D2RL::InstallInlineHookFn installChainedInlineHook;
	// Removes one chained or default hook of the caller at rva whose detour
	// is `target`. Other hooks at the address keep running.
	RemoveChainedInlineHookFn removeChainedInlineHook;
};
inline constexpr uint32_t ChainedHookExtensionVersion = 1;

const ChainedHookExtension& ChainedHookExtensionTable();

// ---------------------------------------------------------------------------
// Host inline hooks: hooks the host itself places on any executable address
// (for example to swap a host function). They have no
// owner and no range record. Status values are the MinHook numbers of
// installInlineHook (0 Ok, 3 already created, 8 unsupported prologue, ...).
// ---------------------------------------------------------------------------

int CreateHostInlineHook(void* target, void* detour, void** original) noexcept;
int EnableHostInlineHook(void* target) noexcept;
int DisableHostInlineHook(void* target) noexcept;
int InstallHostInlineHook(void* target, void* detour, void** original) noexcept;
int RemoveHostInlineHook(void* target) noexcept;

// ---------------------------------------------------------------------------
// Startup JSON memory patches.
// ---------------------------------------------------------------------------

enum class MultiplayerRole : uint32_t { Shared, Host, Client };

enum class MemoryPatchFileStatus : uint32_t { Applied, Failed, Disabled };

struct MemoryPatchFileResult {
	std::filesystem::path   path;
	MemoryPatchFileStatus   status = MemoryPatchFileStatus::Failed;
	std::string             error;            // failure or disabled reason
	std::string             name;
	std::string             description;
	bool                    hasMultiplayer      = false;
	bool                    multiplayerFallback = false;  // malformed metadata treated as shared
	std::string             multiplayerId;
	MultiplayerRole         role                = MultiplayerRole::Shared;
	uint32_t                operationCount      = 0;
	uint32_t                operationsApplied   = 0;
	bool                    fingerprintValid    = false;
	std::string             fingerprintError;
	std::array<uint8_t, 32> fingerprint{};    // SHA-256 of the effective writes
};

struct GameImage {
	uint8_t* base = nullptr;
	uint32_t size = 0;
};

// Reads the image size from the PE headers at base. Returns an empty image
// when the headers are invalid.
GameImage ResolveGameImage(uintptr_t base);

// Parses the whole recipe, fingerprints it when `result` is non-null, then
// applies the operations in order. Returns true if every operation applied.
bool ApplyMemoryPatchRecipe(std::string_view json, const GameImage& image, MemoryPatchFileResult* result);

// Applies every regular *.json file of `directory` in sorted path order, or
// records them as disabled with `disabledReason` when `enabled` is false.
void ScanMemoryPatchDirectory(const std::filesystem::path& directory, bool enabled, std::string_view disabledReason,
                              const GameImage& image, std::vector<MemoryPatchFileResult>& results);

// Active mod scope `<game>/mods/<mod>/d2rloader/patches/` first, then the
// global `<game>/d2rloader/patches/`.
void ApplyStartupMemoryPatches(const std::filesystem::path& gameDirectory, std::string_view activeMod,
                               bool allowModExtensions, bool allowGlobalExtensions, const GameImage& image,
                               std::vector<MemoryPatchFileResult>& results);

struct SharedPatchFingerprints {
	std::vector<std::array<uint8_t, 32>> digests;   // applied shared files with a valid digest
	bool                                 complete = true;
};

// Collects digests of applied shared-role files. A failed shared file, or an
// applied one without a valid digest, marks the group incomplete.
SharedPatchFingerprints CollectSharedPatchFingerprints(const std::vector<MemoryPatchFileResult>& results);

// SHA-256 of the effective writes as defined by the reference recipe format.
bool FingerprintEffectiveWrites(const std::vector<std::pair<uint64_t, std::vector<uint8_t>>>& writes,
                                std::array<uint8_t, 32>& digest, std::string* error);

}
