#include "internal.h"
#include "memory.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <cstring>

// Diagnostics service (ID 10, version 1): compares live game bytes with the
// caller's expected bytes and attributes differing bytes to registered ranges.

namespace openloader::patching {
namespace detail {
namespace {

using namespace D2RL::Diagnostics;

constexpr uint32_t MaxQueryBytes = 65536;

bool QueryValid(const HookQuery* query) {
	return query != nullptr && query->structSize >= HookQueryRequiredSize && query->flags == 0 && query->reserved == 0 && query->expected != nullptr
	       && query->expectedSize >= 1 && query->expectedSize <= MaxQueryBytes;
}

// Copies the expected bytes and reads the live span under the patch mutex.
// No image bound applies and the image headers are not consulted (the
// reference service reads at the raw base); an overflowing or unreadable span
// is Unavailable.
Result ReadSpan(const HookQuery& query, std::vector<uint8_t>& expected, std::vector<uint8_t>& live, std::vector<RangeRecord>* records) {
	expected.assign(static_cast<const uint8_t*>(query.expected), static_cast<const uint8_t*>(query.expected) + query.expectedSize);
	live.resize(query.expectedSize);
	std::lock_guard lock(PatchMutex());
	const uintptr_t base  = Bridge() != nullptr ? Bridge()->GameImageBase() : 0;
	const uintptr_t start = base + query.rva;
	if (base == 0 || start < base || start + query.expectedSize < start) return Result::Unavailable;
	if (!memory::ReadBytes(reinterpret_cast<const void*>(start), live.data(), live.size())) return Result::Unavailable;
	if (records != nullptr) *records = SnapshotRanges(query.rva, query.expectedSize);
	return Result::Success;
}

ModificationKind KindOf(const RangeRecord& record) {
	return record.isHook ? ModificationKind::InlineHook : ModificationKind::BytePatch;
}

CallThroughState CallThroughOf(const RangeRecord& record) {
	if (!record.isHook) return CallThroughState::Unknown;
	if (record.trampoline == nullptr) return CallThroughState::No;
	MEMORY_BASIC_INFORMATION info{};
	if (VirtualQuery(record.trampoline, &info, sizeof(info)) != sizeof(info) || info.State != MEM_COMMIT) return CallThroughState::No;
	if ((info.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0) return CallThroughState::No;
	switch (info.Protect & 0xFF) {
	case PAGE_EXECUTE:
	case PAGE_EXECUTE_READ:
	case PAGE_EXECUTE_READWRITE:
	case PAGE_EXECUTE_WRITECOPY: return CallThroughState::Yes;
	default: return CallThroughState::No;
	}
}

void CopyOwnerId(char (&destination)[64], const std::string& id) {
	std::memset(destination, 0, sizeof(destination));
	std::memcpy(destination, id.data(), std::min<size_t>(id.size(), sizeof(destination) - 1));
}

ModificationRange MakeRange(uint64_t rva, uint32_t size, ModificationState state, ModificationKind kind, CallThroughState callThrough,
                            const std::string* owner) {
	ModificationRange range{};
	range.structSize  = ModificationRangeSize;
	range.rva         = rva;
	range.size        = size;
	range.state       = state;
	range.kind        = kind;
	range.callThrough = callThrough;
	if (owner != nullptr) CopyOwnerId(range.ownerPluginId, *owner);
	return range;
}

// For each run of differing bytes: the intersections with registered ranges
// (tracked) and the remaining uncovered bytes (untracked), sorted at the end.
std::vector<ModificationRange> BuildRanges(uint64_t rva, const std::vector<uint8_t>& expected, const std::vector<uint8_t>& live,
                                           const std::vector<RangeRecord>& records) {
	std::vector<ModificationRange> ranges;
	const size_t                   size = expected.size();
	std::vector<bool>              covered(size);
	for (size_t start = 0; start < size;) {
		if (expected[start] == live[start]) {
			++start;
			continue;
		}
		size_t end = start;
		while (end < size && expected[end] != live[end]) ++end;
		const uint64_t runStart = rva + start;
		const uint64_t runEnd   = rva + end;
		for (const RangeRecord& record : records) {
			const uint64_t recordEnd = record.rva + record.size < record.rva ? UINT64_MAX : record.rva + record.size;
			const uint64_t lo        = std::max(runStart, record.rva);
			const uint64_t hi        = std::min(runEnd, recordEnd);
			if (lo >= hi) continue;
			ranges.push_back(MakeRange(lo, static_cast<uint32_t>(hi - lo), ModificationState::Tracked, KindOf(record), CallThroughOf(record), &record.pluginId));
			for (uint64_t at = lo; at < hi; ++at) covered[static_cast<size_t>(at - rva)] = true;
		}
		for (size_t at = start; at < end;) {
			if (covered[at]) {
				++at;
				continue;
			}
			size_t gapEnd = at;
			while (gapEnd < end && !covered[gapEnd]) ++gapEnd;
			ranges.push_back(MakeRange(rva + at, static_cast<uint32_t>(gapEnd - at), ModificationState::Untracked, ModificationKind::Unknown,
			                           CallThroughState::Unknown, nullptr));
			at = gapEnd;
		}
		start = end;
	}
	// Final order: by rva, then size, then owner id (untracked ids are empty).
	std::stable_sort(ranges.begin(), ranges.end(), [](const ModificationRange& a, const ModificationRange& b) {
		if (a.rva != b.rva) return a.rva < b.rva;
		if (a.size != b.size) return a.size < b.size;
		return std::strcmp(a.ownerPluginId, b.ownerPluginId) < 0;
	});
	return ranges;
}

Result __cdecl QueryHookStatus(const D2RL::PluginContext* context, const HookQuery* query, HookStatus* status) noexcept {
	if (context == nullptr || query == nullptr || status == nullptr) return Result::InvalidArgument;
	const OwnerUse use(context);
	if (!use.Ok()) return Result::OwnerInactive;
	if (!QueryValid(query) || status->structSize < HookStatusRequiredSize) return Result::InvalidArgument;
	try {
		std::vector<uint8_t>     expected;
		std::vector<uint8_t>     live;
		std::vector<RangeRecord> records;
		const Result             read = ReadSpan(*query, expected, live, &records);
		if (read != Result::Success) return read;

		HookStatus out{};
		out.structSize = HookStatusSize;
		out.rva        = query->rva;
		out.size       = query->expectedSize;
		if (expected == live) {
			out.state = ModificationState::Unchanged;
			out.kind  = ModificationKind::Unknown;
		}
		else {
			bool                     hasHook = false;
			bool                     hasByte = false;
			std::vector<std::string> owners;
			for (const RangeRecord& record : records) {
				(record.isHook ? hasHook : hasByte) = true;
				if (std::find(owners.begin(), owners.end(), record.pluginId) == owners.end()) owners.push_back(record.pluginId);
			}
			out.state      = records.empty() ? ModificationState::Untracked : ModificationState::Tracked;
			out.kind       = static_cast<ModificationKind>((hasHook ? 2U : 0U) + (hasByte ? 1U : 0U));
			out.ownerCount = static_cast<uint32_t>(owners.size());
			if (owners.size() == 1) CopyOwnerId(out.ownerPluginId, owners.front());
		}
		*status = out;
		return Result::Success;
	}
	catch (...) {
		return Result::Unavailable;
	}
}

Result __cdecl EnumerateModificationRanges(const D2RL::PluginContext* context, const HookQuery* query, ModificationRange* ranges, uint32_t capacity,
                                           uint32_t* count) noexcept {
	if (count == nullptr || query == nullptr || context == nullptr) return Result::InvalidArgument;
	*count = 0;
	const OwnerUse use(context);
	if (!use.Ok()) return Result::OwnerInactive;
	if (!QueryValid(query)) return Result::InvalidArgument;
	try {
		std::vector<uint8_t>     expected;
		std::vector<uint8_t>     live;
		std::vector<RangeRecord> records;
		const Result             read = ReadSpan(*query, expected, live, &records);
		if (read != Result::Success) return read;

		const std::vector<ModificationRange> built = BuildRanges(query->rva, expected, live, records);
		const auto                           n     = static_cast<uint32_t>(built.size());
		*count = n;
		if (n > 0 && ranges == nullptr) return capacity == 0 ? Result::BufferTooSmall : Result::InvalidArgument;
		if (n > capacity) return Result::BufferTooSmall;
		std::copy(built.begin(), built.end(), ranges);
		return Result::Success;
	}
	catch (...) {
		return Result::Unavailable;
	}
}

}
}

const D2RL::DiagnosticsService& DiagnosticsServiceTable() {
	static const D2RL::DiagnosticsService table{
	    D2RL::DiagnosticsServiceSize,
	    D2RL::DiagnosticsService::AbiVersion,
	    &detail::QueryHookStatus,
	    &detail::EnumerateModificationRanges,
	};
	return table;
}

}
