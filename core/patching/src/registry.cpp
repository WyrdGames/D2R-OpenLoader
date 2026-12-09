#include "internal.h"

#include <cstring>

namespace openloader::patching::detail {
namespace {

std::mutex               g_rangeMutex;
std::vector<RangeRecord> g_ranges;
uint64_t                 g_nextToken = 1;

uint64_t SaturatingEnd(uint64_t start, uint64_t size) noexcept {
	const uint64_t end = start + size;
	return end < start ? UINT64_MAX : end;
}

}

bool RangesOverlap(uint64_t aStart, uint64_t aSize, uint64_t bStart, uint64_t bSize) noexcept {
	return aStart < SaturatingEnd(bStart, bSize) && bStart < SaturatingEnd(aStart, aSize);
}

uint64_t RegisterRange(OwnerId owner, const char* pluginId, uint64_t rva, uint32_t size, bool isHook, void* trampoline) noexcept {
	if (pluginId == nullptr) return 0;
	const size_t length = strnlen(pluginId, 64);
	if (length == 0 || length >= 64) return 0;
	try {
		std::lock_guard lock(g_rangeMutex);
		RangeRecord     record;
		record.token      = g_nextToken;
		record.owner      = owner;
		record.rva        = rva;
		record.size       = size;
		record.isHook     = isHook;
		record.trampoline = trampoline;
		record.pluginId.assign(pluginId, length);
		g_ranges.push_back(std::move(record));
		return g_nextToken++;
	}
	catch (...) {
		return 0;
	}
}

void EraseRange(uint64_t token) noexcept {
	if (token == 0) return;
	std::lock_guard lock(g_rangeMutex);
	for (auto it = g_ranges.begin(); it != g_ranges.end(); ++it) {
		if (it->token == token) {
			g_ranges.erase(it);
			return;
		}
	}
}

bool OverlapsRange(uint64_t rva, uint64_t size) noexcept {
	std::lock_guard lock(g_rangeMutex);
	for (const RangeRecord& record : g_ranges) {
		if (RangesOverlap(rva, size, record.rva, record.size)) return true;
	}
	return false;
}

std::vector<RangeRecord> SnapshotRanges(uint64_t rva, uint64_t size) {
	std::lock_guard          lock(g_rangeMutex);
	std::vector<RangeRecord> result;
	for (const RangeRecord& record : g_ranges) {
		if (RangesOverlap(rva, size, record.rva, record.size)) result.push_back(record);
	}
	return result;
}

void ClearRanges() noexcept {
	std::lock_guard lock(g_rangeMutex);
	g_ranges.clear();
	g_nextToken = 1;
}

}
