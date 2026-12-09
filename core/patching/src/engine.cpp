#include "hook_engine.h"
#include "internal.h"
#include "memory.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <unordered_map>

namespace openloader::patching {
namespace detail {
namespace {

HostBridge*   g_bridge = nullptr;
EngineOptions g_options;
std::mutex    g_patchMutex;
std::atomic<NamedSiteProbe> g_namedSiteProbe{nullptr};

struct DirectHook {
	uint8_t*      address = nullptr;
	void*         detour  = nullptr;
	hooks::LinkId link    = 0;
	uint64_t      token   = 0;
};

struct DirectPatch {
	uint64_t             token   = 0;
	uint8_t*             address = nullptr;
	std::vector<uint8_t> original;
	std::vector<uint8_t> replacement;
};

struct OwnerState {
	std::vector<DirectHook>  hooks;
	std::vector<DirectPatch> patches;
};

// Guarded by g_patchMutex.
std::unordered_map<OwnerId, OwnerState> g_owners;

}

void SetNamedSiteExclusiveProbe(NamedSiteProbe probe) noexcept {
	g_namedSiteProbe.store(probe, std::memory_order_release);
}

bool NamedSiteExclusive(const uint8_t* address) noexcept {
	const NamedSiteProbe probe = g_namedSiteProbe.load(std::memory_order_acquire);
	return probe != nullptr && probe(address);
}

HostBridge* Bridge() noexcept {
	return g_bridge;
}

const EngineOptions& Options() noexcept {
	return g_options;
}

std::mutex& PatchMutex() noexcept {
	return g_patchMutex;
}

GameImage CurrentImage() noexcept {
	if (g_bridge == nullptr) return GameImage{};
	const uintptr_t base = g_bridge->GameImageBase();
	const uint32_t  size = g_bridge->GameImageSize();
	if (size != 0) return base != 0 ? GameImage{reinterpret_cast<uint8_t*>(base), size} : GameImage{};
	return ResolveGameImage(base);
}

bool RangeInImage(const GameImage& image, uint64_t rva, uint64_t size) noexcept {
	return image.base != nullptr && rva < image.size && image.size - rva >= size;
}

const char* ContextPluginId(const D2RL::PluginContext* context) noexcept {
	if (context == nullptr || context->contextSize < 200 || context->pluginId == nullptr || context->pluginId[0] == '\0') return nullptr;
	return context->pluginId;
}

void LogMessage(const D2RL::PluginContext* context, LogLevel level, const char* message) noexcept {
	if (g_bridge != nullptr) g_bridge->Log(context, level, message);
}

void LogPatchFailure(const D2RL::PluginContext* context, const char* kind, uint64_t rva, const char* reason) noexcept {
	char message[512];
	std::snprintf(message, sizeof(message), "Plugin %s patch failed at RVA 0x%" PRIX64 ": %s", kind, rva, reason);
	LogMessage(context, LogLevel::Error, message);
}

// LogPluginInlineHookError: the plugin log line, then a OpenLoader log line.
void LogHookFailure(const D2RL::PluginContext* context, uint64_t rva, const char* reason) noexcept {
	LogPatchFailure(context, "inline-hook", rva, reason);
	if (g_bridge == nullptr) return;
	const char* id = ContextPluginId(context);
	char        message[512];
	std::snprintf(message, sizeof(message), "Plugin %s could not install a Native Hook at RVA 0x%" PRIX64 ": %s", id != nullptr ? id : "unknown", rva,
	              reason);
	g_bridge->LogCore(LogLevel::Error, message);
}

OwnerUse::OwnerUse(const D2RL::PluginContext* context) noexcept {
	if (g_bridge != nullptr && context != nullptr) ok_ = g_bridge->AcquireOwnerUse(context, info_, use_);
}

OwnerUse::~OwnerUse() {
	if (ok_ && g_bridge != nullptr) g_bridge->ReleaseOwnerUse(use_);
}

namespace {

struct Owner {
	bool      found = false;
	OwnerInfo info{};
};

Owner FindOwner(const D2RL::PluginContext* context) noexcept {
	Owner owner;
	if (g_bridge != nullptr && context != nullptr) owner.found = g_bridge->FindOwner(context, owner.info);
	return owner;
}

// The range record takes the context's own pluginId field. Like the reference
// CopyPluginIdForPatchRange, contextSize is not checked here; RegisterRange
// accepts 1..63 characters.
const char* RecordPluginId(const D2RL::PluginContext* context) noexcept {
	return context != nullptr ? context->pluginId : nullptr;
}

// Checks the live bytes at address against the caller's expected bytes.
// Returns null on success, else the failure reason.
const char* ValidateExpectedBytes(const uint8_t* address, const void* expected, uint32_t expectedSize, uint32_t size) {
	if (expected == nullptr || expectedSize == 0) return "patch is missing its safety check bytes";
	if (expectedSize != size) return "safety check size does not match the patch size";
	std::vector<uint8_t> live(expectedSize);
	if (!memory::ReadBytes(address, live.data(), live.size())) return "game bytes could not be read";
	if (std::memcmp(live.data(), expected, expectedSize) != 0) return "game bytes did not match what the plugin expected";
	return nullptr;
}

bool ApplyDirectPatch(const D2RL::PluginContext* context, uint64_t rva, const char* kind, const void* expected, uint32_t expectedSize,
                      const void* bytes, uint32_t size) {
	std::lock_guard lock(g_patchMutex);
	if (size == 0) {
		LogPatchFailure(context, kind, rva, "patch size must be greater than zero");
		return false;
	}
	const GameImage image = CurrentImage();
	if (!RangeInImage(image, rva, size)) {
		LogPatchFailure(context, kind, rva, "patch range is outside D2R.exe");
		return false;
	}
	if (bytes == nullptr) {
		LogPatchFailure(context, kind, rva, "patch data is missing");
		return false;
	}
	uint8_t* const address = image.base + rva;
	if (const char* reason = ValidateExpectedBytes(address, expected, expectedSize, size)) {
		LogPatchFailure(context, kind, rva, reason);
		return false;
	}
	if (!memory::WriteProtectedBytes(address, bytes, size)) {
		LogPatchFailure(context, kind, rva, "could not write the patch");
		return false;
	}
	const Owner    owner = FindOwner(context);
	const uint64_t token = RegisterRange(owner.found ? owner.info.id : NoOwner, RecordPluginId(context), rva, size, false, nullptr);
	if (token == 0) {
		const bool restored = memory::WriteProtectedBytes(address, expected, size);
		LogPatchFailure(context, kind, rva,
		                restored ? "OpenLoader could not save the patch owner" : "OpenLoader could not save the patch owner or restore the original bytes");
		return false;
	}
	if (owner.found && owner.info.id != NoOwner) {
		DirectPatch patch;
		patch.token   = token;
		patch.address = address;
		patch.original.assign(static_cast<const uint8_t*>(expected), static_cast<const uint8_t*>(expected) + size);
		patch.replacement.assign(static_cast<const uint8_t*>(bytes), static_cast<const uint8_t*>(bytes) + size);
		g_owners[owner.info.id].patches.push_back(std::move(patch));
	}
	return true;
}

bool __cdecl PatchBytes(const D2RL::PluginContext* ctx, uint64_t rva, const void* expected, uint32_t expectedSize, const void* bytes, uint32_t size) noexcept {
	try {
		return ApplyDirectPatch(ctx, rva, "bytes", expected, expectedSize, bytes, size);
	}
	catch (...) {
		LogPatchFailure(ctx, "bytes", rva, "an unexpected error occurred while preparing the patch");
		return false;
	}
}

bool __cdecl PatchFill(const D2RL::PluginContext* ctx, uint64_t rva, const void* expected, uint32_t expectedSize, uint8_t value, uint32_t size) noexcept {
	const char* const kind = value == 0x90 ? "nop" : "fill";
	try {
		// Size and range are checked before the buffer is built.
		if (size == 0 || !RangeInImage(CurrentImage(), rva, size)) return ApplyDirectPatch(ctx, rva, kind, expected, expectedSize, &value, size);
		const std::vector<uint8_t> bytes(size, value);
		return ApplyDirectPatch(ctx, rva, kind, expected, expectedSize, bytes.data(), size);
	}
	catch (...) {
		LogPatchFailure(ctx, kind, rva, "an unexpected error occurred while preparing the patch");
		return false;
	}
}

bool __cdecl PatchWrite(const D2RL::PluginContext* ctx, uint64_t rva, const void* expected, uint32_t expectedSize, uint64_t value, uint32_t size) noexcept {
	try {
		if (size != 1 && size != 2 && size != 4 && size != 8) {
			LogPatchFailure(ctx, "write", rva, "patch size must be 1, 2, 4, or 8 bytes");
			return false;
		}
		uint8_t bytes[8];
		for (uint32_t i = 0; i < size; ++i) bytes[i] = static_cast<uint8_t>(value >> (8 * i));
		return ApplyDirectPatch(ctx, rva, "write", expected, expectedSize, bytes, size);
	}
	catch (...) {
		LogPatchFailure(ctx, "write", rva, "an unexpected error occurred while preparing the patch");
		return false;
	}
}

}

// Builds NOP fill followed by E9/E8 rel32 at the start. Returns null on
// success, else the failure reason.
const char* BuildRel32Patch(const GameImage& image, uint64_t rva, uint64_t targetRva, uint32_t size, D2RL::Rel32PatchKind kind, std::vector<uint8_t>& bytes) {
	if (targetRva >= image.size) return "patch range is outside D2R.exe";
	const int64_t rel = static_cast<int64_t>(targetRva) - static_cast<int64_t>(rva + 5);
	if (rel < INT32_MIN || rel > INT32_MAX) return "patch target is too far away";
	bytes.assign(size, 0x90);
	bytes[0]         = kind == D2RL::Rel32PatchKind::Jump ? 0xE9 : 0xE8;
	const auto rel32 = static_cast<int32_t>(rel);
	std::memcpy(bytes.data() + 1, &rel32, 4);
	return nullptr;
}

namespace {

bool __cdecl PatchRel32(const D2RL::PluginContext* ctx, uint64_t rva, const void* expected, uint32_t expectedSize, uint64_t targetRva, uint32_t size,
                        D2RL::Rel32PatchKind kind) noexcept {
	const char* const name = kind == D2RL::Rel32PatchKind::Call ? "call-rel32" : "jmp-rel32";
	try {
		if (kind != D2RL::Rel32PatchKind::Jump && kind != D2RL::Rel32PatchKind::Call) {
			LogPatchFailure(ctx, "jmp-rel32", rva, "patch type is invalid");
			return false;
		}
		if (size < 5) {
			LogPatchFailure(ctx, name, rva, "jump and call patches must be at least 5 bytes");
			return false;
		}
		const GameImage image = CurrentImage();
		if (!RangeInImage(image, rva, size)) {
			LogPatchFailure(ctx, name, rva, "patch range is outside D2R.exe");
			return false;
		}
		std::vector<uint8_t> bytes;
		if (const char* reason = BuildRel32Patch(image, rva, targetRva, size, kind, bytes)) {
			LogPatchFailure(ctx, name, rva, reason);
			return false;
		}
		return ApplyDirectPatch(ctx, rva, name, expected, expectedSize, bytes.data(), size);
	}
	catch (...) {
		LogPatchFailure(ctx, name, rva, "an unexpected error occurred while preparing the patch");
		return false;
	}
}

bool __cdecl CheckExpectedBytes(const D2RL::PluginContext* ctx, uint64_t rva, const void* expected, uint32_t expectedSize) noexcept {
	try {
		std::lock_guard lock(g_patchMutex);
		// Size, then range, then the expected-bytes check (which reports a
		// missing buffer), as in the reference function.
		if (expectedSize == 0) {
			LogPatchFailure(ctx, "safety-check", rva, "patch size must be greater than zero");
			return false;
		}
		const GameImage image = CurrentImage();
		if (!RangeInImage(image, rva, expectedSize)) {
			LogPatchFailure(ctx, "safety-check", rva, "patch range is outside D2R.exe");
			return false;
		}
		if (const char* reason = ValidateExpectedBytes(image.base + rva, expected, expectedSize, expectedSize)) {
			LogPatchFailure(ctx, "safety-check", rva, reason);
			return false;
		}
		return true;
	}
	catch (...) {
		LogPatchFailure(ctx, "safety-check", rva, "an unexpected error occurred while preparing the patch");
		return false;
	}
}

// Expected bytes as the code looked before any hook at `address`: live bytes
// with the span saved by an existing hook laid back over them.
const char* ValidateUnhookedView(uint8_t* address, const void* expected, uint32_t expectedSize) {
	std::vector<uint8_t> view(expectedSize);
	if (!memory::ReadBytes(address, view.data(), view.size())) return "game bytes could not be read";
	const hooks::HookInfo info = hooks::Query(address);
	if (info.exists) {
		for (uint32_t i = 0; i < info.patchSize; ++i) {
			const uint8_t* byte = info.patchStart + i;
			if (byte >= address && byte < address + expectedSize) view[static_cast<size_t>(byte - address)] = info.saved[i];
		}
	}
	if (std::memcmp(view.data(), expected, expectedSize) != 0) return "game bytes did not match what the plugin expected";
	return nullptr;
}

bool InstallHook(const D2RL::PluginContext* ctx, const D2RL::InlineHookRegistration* hook, bool chained) {
	if (hook == nullptr || hook->registrationSize < D2RL::InlineHookRegistrationRequiredSize) return false;
	const uint64_t rva  = hook->rva;
	void** const   slot = hook->registrationSize >= D2RL::InlineHookRegistrationOriginalSize ? hook->original : nullptr;
	if (hook->expected == nullptr || hook->expectedSize == 0) {
		LogHookFailure(ctx, rva, "patch is missing its safety check bytes");
		return false;
	}
	if (hook->target == nullptr) {
		LogHookFailure(ctx, rva, "hook target function is missing");
		return false;
	}
	const Owner owner = FindOwner(ctx);
	if (!owner.found) {
		LogHookFailure(ctx, rva, "OpenLoader could not find the plugin's runtime information");
		return false;
	}
	if (!owner.info.nativeHooks) {
		LogHookFailure(ctx, rva, "plugin must opt in to Native Hooks before installing hooks");
		return false;
	}

	std::lock_guard lock(g_patchMutex);
	const GameImage image = CurrentImage();
	if (!RangeInImage(image, rva, hook->expectedSize)) {
		LogHookFailure(ctx, rva, "patch range is outside D2R.exe");
		return false;
	}
	uint8_t* const address = image.base + rva;
	const char*    invalid = chained ? ValidateUnhookedView(address, hook->expected, hook->expectedSize)
	                                 : ValidateExpectedBytes(address, hook->expected, hook->expectedSize, hook->expectedSize);
	if (invalid != nullptr) {
		// The check logs its own reason; the hook failure line then always
		// reports a byte mismatch, as the reference core does.
		LogPatchFailure(ctx, "inline-hook", rva, invalid);
		LogHookFailure(ctx, rva, "game bytes did not match what the plugin expected");
		return false;
	}
	if (chained && NamedSiteExclusive(address)) {
		LogHookFailure(ctx, rva, "a manifest hook holds this site exclusively");
		return false;
	}
	// The original slot is cleared only once the checks have passed.
	if (slot != nullptr) *slot = nullptr;

	void*         callThrough = nullptr;
	hooks::LinkId link        = 0;
	if (chained) {
		// The slot is filled before the new detour becomes reachable.
		const hooks::Status status = hooks::CreateChained(address, hook->target, slot != nullptr ? slot : &callThrough, &link);
		if (slot != nullptr) callThrough = *slot;
		if (status != hooks::Status::Ok) {
			if (slot != nullptr) *slot = nullptr;
			LogHookFailure(ctx, rva, hooks::StatusToString(status));
			return false;
		}
	}
	else {
		hooks::Status status = hooks::Create(address, hook->target, &callThrough, &link);
		if (status != hooks::Status::Ok) {
			LogHookFailure(ctx, rva, hooks::StatusToString(status));
			return false;
		}
		if (slot != nullptr) *slot = callThrough;
		status = hooks::Enable(address);
		if (status != hooks::Status::Ok) {
			hooks::Remove(address, link);
			if (slot != nullptr) *slot = nullptr;
			LogHookFailure(ctx, rva, hooks::StatusToString(status));
			return false;
		}
	}

	const uint64_t token = RegisterRange(owner.info.id, RecordPluginId(ctx), rva, hook->expectedSize, true, callThrough);
	bool           tracked = token != 0;
	if (tracked) {
		try {
			g_owners[owner.info.id].hooks.push_back({address, hook->target, link, token});
		}
		catch (...) {
			EraseRange(token);
			tracked = false;
		}
	}
	if (!tracked) {
		hooks::Remove(address, link);
		if (slot != nullptr) *slot = nullptr;
		LogHookFailure(ctx, rva, "hook was installed, but OpenLoader could not track it safely");
		return false;
	}
	return true;
}

bool __cdecl InstallInlineHook(const D2RL::PluginContext* ctx, const D2RL::InlineHookRegistration* hook) noexcept {
	try {
		return InstallHook(ctx, hook, false);
	}
	catch (...) {
		LogPatchFailure(ctx, "inline-hook", hook != nullptr ? hook->rva : 0, "an unexpected error occurred while preparing the patch");
		return false;
	}
}

bool __cdecl InstallChainedInlineHook(const D2RL::PluginContext* ctx, const D2RL::InlineHookRegistration* hook) noexcept {
	try {
		return InstallHook(ctx, hook, true);
	}
	catch (...) {
		LogPatchFailure(ctx, "inline-hook", hook != nullptr ? hook->rva : 0, "an unexpected error occurred while preparing the patch");
		return false;
	}
}

bool __cdecl RemoveChainedInlineHook(const D2RL::PluginContext* ctx, uint64_t rva, void* target) noexcept {
	try {
		const Owner owner = FindOwner(ctx);
		if (!owner.found) return false;
		std::lock_guard lock(g_patchMutex);
		const auto      state = g_owners.find(owner.info.id);
		if (state == g_owners.end()) return false;
		const GameImage image = CurrentImage();
		if (!RangeInImage(image, rva, 1)) return false;
		uint8_t* const address = image.base + rva;
		auto&          list    = state->second.hooks;
		for (auto it = list.begin(); it != list.end(); ++it) {
			if (it->address != address || it->detour != target) continue;
			const hooks::Status status = hooks::Remove(address, it->link);
			if (status != hooks::Status::Ok && status != hooks::Status::NotCreated) return false;
			EraseRange(it->token);
			list.erase(it);
			return true;
		}
		return false;
	}
	catch (...) {
		return false;
	}
}

}
}

using namespace detail;

GameImage ResolveGameImage(uintptr_t base) {
	GameImage image;
	if (base == 0) return image;
	const auto* bytes = reinterpret_cast<const uint8_t*>(base);
	uint16_t    magic = 0;
	if (!memory::ReadBytes(bytes, &magic, sizeof(magic)) || magic != 0x5A4D) return image;
	int32_t lfanew = 0;
	if (!memory::ReadBytes(bytes + 0x3C, &lfanew, sizeof(lfanew)) || lfanew < 1 || lfanew > 0x100000) return image;
	uint32_t signature = 0;
	uint32_t sizeOfImage = 0;
	// SizeOfImage sits at offset 0x38 of the optional header (PE32 and PE32+).
	if (!memory::ReadBytes(bytes + lfanew, &signature, sizeof(signature)) || signature != 0x00004550) return image;
	if (!memory::ReadBytes(bytes + lfanew + 0x18 + 0x38, &sizeOfImage, sizeof(sizeOfImage))) return image;
	image.base = reinterpret_cast<uint8_t*>(base);
	image.size = sizeOfImage;
	return image;
}

void Initialize(HostBridge* bridge, const EngineOptions& options) {
	std::lock_guard lock(g_patchMutex);
	g_bridge  = bridge;
	g_options = options;
}

void Shutdown() {
	MutationReset();
	std::lock_guard lock(g_patchMutex);
	hooks::RemoveAll();
	ClearRanges();
	g_owners.clear();
}

void OnOwnerQuiesce(OwnerId owner) {
	MutationQuiesce(owner);
	if (!g_options.restoreDirectPatchesOnQuiesce) return;
	std::lock_guard lock(g_patchMutex);
	const auto      state = g_owners.find(owner);
	if (state == g_owners.end()) return;
	auto& patches = state->second.patches;
	for (auto it = patches.rbegin(); it != patches.rend(); ++it) {
		// Only bytes still holding this owner's replacement are put back, so a
		// later writer's change is never overwritten.
		std::vector<uint8_t> live(it->replacement.size());
		if (!memory::ReadBytes(it->address, live.data(), live.size()) || live != it->replacement) continue;
		if (memory::WriteProtectedBytes(it->address, it->original.data(), it->original.size())) EraseRange(it->token);
		else LogMessage(nullptr, LogLevel::Warn, "OpenLoader could not restore one direct patch during plugin cleanup.");
	}
	patches.clear();
}

void OnOwnerRemoveInlineHooks(OwnerId owner) {
	std::lock_guard lock(g_patchMutex);
	const auto      state = g_owners.find(owner);
	if (state == g_owners.end()) return;
	for (const DirectHook& hook : state->second.hooks) {
		const hooks::Status status = hooks::Remove(hook.address, hook.link);
		if (status == hooks::Status::Ok || status == hooks::Status::NotCreated) EraseRange(hook.token);
	}
	state->second.hooks.clear();
}

void OnOwnerFinalize(OwnerId owner) {
	MutationFinalize(owner);
	std::lock_guard lock(g_patchMutex);
	g_owners.erase(owner);
}

void FillPluginApi(D2RL::PluginApi& api) {
	api.patchBytes         = &PatchBytes;
	api.patchFill          = &PatchFill;
	api.patchWrite         = &PatchWrite;
	api.patchRel32         = &PatchRel32;
	api.checkExpectedBytes = &CheckExpectedBytes;
	api.installInlineHook  = &InstallInlineHook;
}

const ChainedHookExtension& ChainedHookExtensionTable() {
	static const ChainedHookExtension table{
	    static_cast<uint32_t>(sizeof(ChainedHookExtension)),
	    ChainedHookExtensionVersion,
	    &InstallChainedInlineHook,
	    &RemoveChainedInlineHook,
	};
	return table;
}

}
