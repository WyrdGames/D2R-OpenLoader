#pragma once

#include <openloader/patching/patching.h>

#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::patching::detail {

// ---------------------------------------------------------------------------
// Range registry: every plugin-owned modification of game code (direct byte
// patches, direct hooks, committed Mutation operations). Records are kept in
// registration order and identified by a token from a counter starting at 1.
// ---------------------------------------------------------------------------

struct RangeRecord {
	uint64_t    token      = 0;
	OwnerId     owner      = NoOwner;
	uint64_t    rva        = 0;
	uint32_t    size       = 0;
	bool        isHook     = false;
	void*       trampoline = nullptr;  // call-through pointer of a hook record
	std::string pluginId;
};

// Returns the new token, or 0 when the plugin ID is not 1..63 characters or
// the record cannot be stored.
uint64_t RegisterRange(OwnerId owner, const char* pluginId, uint64_t rva, uint32_t size, bool isHook, void* trampoline) noexcept;
void     EraseRange(uint64_t token) noexcept;
bool     OverlapsRange(uint64_t rva, uint64_t size) noexcept;
// Records overlapping [rva, rva + size), in registration order.
std::vector<RangeRecord> SnapshotRanges(uint64_t rva, uint64_t size);
void     ClearRanges() noexcept;

// Half-open overlap with saturating range ends.
bool RangesOverlap(uint64_t aStart, uint64_t aSize, uint64_t bStart, uint64_t bSize) noexcept;

// ---------------------------------------------------------------------------
// Engine state shared by the direct API, Mutation and Diagnostics.
// ---------------------------------------------------------------------------

HostBridge*          Bridge() noexcept;
const EngineOptions& Options() noexcept;

// Serializes every change to game code. Lock order: Mutation mutex, then this
// mutex, then the registry and hook engine mutexes.
std::mutex& PatchMutex() noexcept;

GameImage CurrentImage() noexcept;
bool      RangeInImage(const GameImage& image, uint64_t rva, uint64_t size) noexcept;

// NOP fill with E9/E8 rel32 at the start. Returns null on success, else the
// failure reason.
const char* BuildRel32Patch(const GameImage& image, uint64_t rva, uint64_t targetRva, uint32_t size, D2RL::Rel32PatchKind kind,
                            std::vector<uint8_t>& bytes);

// Plugin ID string from the context, or null when the context is too small
// or the ID is empty.
const char* ContextPluginId(const D2RL::PluginContext* context) noexcept;

// "Plugin <kind> patch failed at RVA 0x<rva>: <reason>" at error level.
void LogPatchFailure(const D2RL::PluginContext* context, const char* kind, uint64_t rva, const char* reason) noexcept;
void LogMessage(const D2RL::PluginContext* context, LogLevel level, const char* message) noexcept;

// Owner-use reference held for the duration of a service call.
class OwnerUse {
public:
	explicit OwnerUse(const D2RL::PluginContext* context) noexcept;
	~OwnerUse();
	OwnerUse(const OwnerUse&)            = delete;
	OwnerUse& operator=(const OwnerUse&) = delete;

	bool             Ok() const noexcept { return ok_; }
	const OwnerInfo& Info() const noexcept { return info_; }

private:
	bool      ok_  = false;
	OwnerInfo info_{};
	uintptr_t use_ = 0;
};

// Set by the hook service: true while an exclusive manifest link holds the address; direct chained installs there are refused.
using NamedSiteProbe = bool (*)(const uint8_t* address) noexcept;
void SetNamedSiteExclusiveProbe(NamedSiteProbe probe) noexcept;
bool NamedSiteExclusive(const uint8_t* address) noexcept;

// Mutation service hooks used by the owner teardown entry points.
void MutationQuiesce(OwnerId owner);
void MutationFinalize(OwnerId owner);
void MutationReset();
// Transactions in list order, flattened for tests: handle, owner, state, op
// count, then per op its handle and kind | prepared << 8 | tracked << 9.
std::vector<uint64_t> MutationStateForTesting();

}
