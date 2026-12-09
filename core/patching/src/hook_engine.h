#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace openloader::patching::hooks {

// Status values match the MinHook status numbers that the reference core
// checks (0 OK, 4 not created).
enum class Status : int {
	Unknown            = -1,
	Ok                 = 0,
	AlreadyInitialized = 1,
	NotInitialized     = 2,
	AlreadyCreated     = 3,
	NotCreated         = 4,
	Enabled            = 5,
	Disabled           = 6,
	NotExecutable      = 7,
	UnsupportedFunction = 8,
	MemoryAlloc        = 9,
	MemoryProtect      = 10,
};

const char* StatusToString(Status status) noexcept;

using LinkId = uint64_t;

// Creates a disabled hook. `original` receives the trampoline that runs the
// relocated prologue and jumps back. A target that already has a hook fails
// with AlreadyCreated, which is the reference one-hook-per-address result.
Status Create(void* target, void* detour, void** original, LinkId* link) noexcept;

// Called with the new link's call-through before its detour is reachable, under the engine lock; must not re-enter the engine.
using PrepareFn = void (*)(void* context, void* original) noexcept;

// Extension: adds a detour in front of an enabled hook at `target`, or creates
// and enables a new hook when the target has none. `original` of the new link
// calls the previously outermost detour.
Status CreateChained(void* target, void* detour, void** original, LinkId* link, PrepareFn prepare = nullptr, void* prepareContext = nullptr) noexcept;

Status Enable(void* target) noexcept;
Status Disable(void* target) noexcept;
Status QueueEnable(void* target) noexcept;
Status ApplyQueued() noexcept;

// Removes one link. When it is the last link of the target, the hook is
// disabled (restoring the saved bytes) and its trampoline freed.
Status Remove(void* target, LinkId link) noexcept;

struct HookInfo {
	bool     exists     = false;
	bool     enabled    = false;
	bool     patchAbove = false;
	uint8_t* patchStart = nullptr;  // first byte written by Enable
	uint32_t patchSize  = 0;        // 5, or 7 for a patch-above hook
	uint8_t  saved[8]{};            // original bytes of [patchStart, patchStart + patchSize)
	uint32_t linkCount  = 0;
	void*    trampoline = nullptr;
};

HookInfo Query(void* target) noexcept;

// Removes every hook and frees all trampoline memory.
void RemoveAll() noexcept;

// Ids of this process's threads other than the calling one.
std::vector<unsigned long> OtherThreadIds();

// Length of the instruction at `code` as the trampoline builder decodes it,
// or 0 when the builder refuses it.
size_t DecodedLength(const uint8_t* code, size_t available) noexcept;

}
