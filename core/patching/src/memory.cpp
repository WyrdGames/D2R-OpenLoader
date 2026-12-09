#include "memory.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <atomic>
#include <cstring>

namespace openloader::patching::memory {
namespace {

std::atomic<ProtectFn> g_protectOverride{nullptr};

BOOL Protect(void* address, size_t size, DWORD protect, DWORD* old) noexcept {
	if (const ProtectFn fn = g_protectOverride.load(std::memory_order_acquire)) {
		unsigned long previous = 0;
		const int ok = fn(address, size, protect, &previous);
		*old = previous;
		return ok;
	}
	return VirtualProtect(address, size, protect, old);
}

struct ProtectedRegion {
	uint8_t* start;
	size_t   size;
	DWORD    previous;
};

constexpr size_t MaxRegions = 64;

}

void SetProtectOverrideForTesting(ProtectFn fn) noexcept {
	g_protectOverride.store(fn, std::memory_order_release);
}

bool WriteProtectedBytes(void* destination, const void* bytes, size_t size) noexcept {
	if (destination == nullptr || bytes == nullptr || size == 0) {
		return false;
	}
	auto* const begin = static_cast<uint8_t*>(destination);
	if (reinterpret_cast<uintptr_t>(begin) + size < reinterpret_cast<uintptr_t>(begin)) {
		return false;
	}
	uint8_t* const end = begin + size;

	// Protection is changed per region of uniform protection, so a span that
	// crosses pages with different protections gets each one back.
	ProtectedRegion regions[MaxRegions];
	size_t          count  = 0;
	uint8_t*        cursor = begin;
	bool            ok     = true;
	while (cursor < end) {
		MEMORY_BASIC_INFORMATION info{};
		if (VirtualQuery(cursor, &info, sizeof(info)) != sizeof(info) || info.State != MEM_COMMIT || count == MaxRegions) {
			ok = false;
			break;
		}
		uint8_t* const regionEnd = static_cast<uint8_t*>(info.BaseAddress) + info.RegionSize;
		const size_t   chunk     = static_cast<size_t>((regionEnd < end ? regionEnd : end) - cursor);
		DWORD          previous  = 0;
		if (!Protect(cursor, chunk, PAGE_EXECUTE_READWRITE, &previous)) {
			ok = false;
			break;
		}
		regions[count++] = {cursor, chunk, previous};
		cursor += chunk;
	}
	if (!ok) {
		for (size_t i = count; i-- > 0;) {
			DWORD ignored = 0;
			Protect(regions[i].start, regions[i].size, regions[i].previous, &ignored);
		}
		return false;
	}

	std::memcpy(destination, bytes, size);
	FlushInstructionCache(GetCurrentProcess(), destination, size);

	bool restored = true;
	for (size_t i = count; i-- > 0;) {
		DWORD ignored = 0;
		if (!Protect(regions[i].start, regions[i].size, regions[i].previous, &ignored)) {
			restored = false;
		}
	}
	return restored;
}

bool CompareExchangeSlot(void* slot, uint64_t expected, uint64_t desired) noexcept {
	if (slot == nullptr || (reinterpret_cast<uintptr_t>(slot) & 7u) != 0) {
		return false;
	}
	DWORD previous = 0;
	if (!Protect(slot, sizeof(uint64_t), PAGE_EXECUTE_READWRITE, &previous)) {
		return false;
	}
	const auto observed = static_cast<uint64_t>(InterlockedCompareExchange64(
	    reinterpret_cast<volatile LONG64*>(slot), static_cast<LONG64>(desired), static_cast<LONG64>(expected)));
	DWORD ignored = 0;
	const BOOL restored = Protect(slot, sizeof(uint64_t), previous, &ignored);
	return observed == expected && restored != FALSE;
}

bool ReadBytes(const void* source, void* destination, size_t size) noexcept {
	if (size == 0) {
		return true;
	}
	if (source == nullptr || destination == nullptr) {
		return false;
	}
	SIZE_T read = 0;
	return ReadProcessMemory(GetCurrentProcess(), source, destination, size, &read) && read == size;
}

bool IsExecutableAddress(const void* address) noexcept {
	MEMORY_BASIC_INFORMATION info{};
	if (address == nullptr || VirtualQuery(address, &info, sizeof(info)) != sizeof(info)) {
		return false;
	}
	if (info.State != MEM_COMMIT || (info.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0) {
		return false;
	}
	constexpr DWORD executable = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
	return (info.Protect & executable) != 0;
}

}
