#pragma once

#include <cstddef>
#include <cstdint>

namespace openloader::patching::memory {

// Makes the span writable, copies the bytes, flushes the instruction cache and
// restores the previous protection of every affected region. Returns false
// when a protection change fails. If restoring a protection fails after the
// copy, the bytes stay written and the result is still false. Uses no heap so
// it is safe while other threads are suspended.
bool WriteProtectedBytes(void* destination, const void* bytes, size_t size) noexcept;

// Atomically swaps the aligned 8-byte slot from `expected` to `desired` under a temporary protection change; false on mismatch or protect failure.
bool CompareExchangeSlot(void* slot, uint64_t expected, uint64_t desired) noexcept;

// Reads through ReadProcessMemory so unreadable spans fail instead of faulting.
bool ReadBytes(const void* source, void* destination, size_t size) noexcept;

// Committed memory with an execute protection and no guard or no-access bit.
bool IsExecutableAddress(const void* address) noexcept;

// Test seam: replaces VirtualProtect for WriteProtectedBytes. Pass nullptr to
// restore the system function.
using ProtectFn = int(__stdcall*)(void* address, size_t size, unsigned long newProtect, unsigned long* oldProtect);
void SetProtectOverrideForTesting(ProtectFn fn) noexcept;

}
