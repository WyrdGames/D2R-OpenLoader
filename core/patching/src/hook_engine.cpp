#include "hook_engine.h"

#include "memory.h"
#include "x64_decode.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>

// x64 inline hooks with relocated trampolines. The algorithm follows the
// published MinHook design so the observable results (patch shapes, status
// numbers, thread handling) match the hook engine bundled with the reference
// core: a disabled hook is created first, enabling writes a 5-byte rel32 jump
// to a relay (or a 5-byte jump above the entry plus a 2-byte short jump),
// and other threads are suspended while bytes change so instruction pointers
// inside the rewritten span can be moved.

namespace openloader::patching::hooks {
namespace {

constexpr size_t   SlotSize        = 128;
constexpr size_t   RelayOffset     = 0x6A;  // relay qword lands on an 8-byte boundary
constexpr size_t   TrampolineMax   = RelayOffset;
constexpr size_t   StubOffset      = 2;     // chain stub qword at offset 8
constexpr uint64_t MaxMemoryRange  = 0x40000000;  // 1 GiB either side of the target
constexpr size_t   MaxIPs          = 16;
constexpr size_t   JmpRelSize      = 5;
constexpr size_t   JmpShortSize    = 2;

// ---------------------------------------------------------------------------
// Slot allocator: executable blocks near the target so a rel32 jump reaches.
// ---------------------------------------------------------------------------

struct Block {
	uint8_t*              base = nullptr;
	size_t                size = 0;
	std::vector<uint32_t> freeSlots;
	size_t                used = 0;
};

std::vector<std::unique_ptr<Block>> g_blocks;

uintptr_t Granularity() {
	SYSTEM_INFO info{};
	GetSystemInfo(&info);
	return info.dwAllocationGranularity;
}

void* FindPrevFreeRegion(uintptr_t address, uintptr_t minAddress, uintptr_t granularity) {
	uintptr_t tryAddress = address - address % granularity;
	if (tryAddress < granularity) return nullptr;
	tryAddress -= granularity;
	while (tryAddress >= minAddress) {
		MEMORY_BASIC_INFORMATION info{};
		if (VirtualQuery(reinterpret_cast<void*>(tryAddress), &info, sizeof(info)) == 0) break;
		if (info.State == MEM_FREE) return reinterpret_cast<void*>(tryAddress);
		const auto allocationBase = reinterpret_cast<uintptr_t>(info.AllocationBase);
		if (allocationBase < granularity) break;
		tryAddress = allocationBase - granularity;
	}
	return nullptr;
}

void* FindNextFreeRegion(uintptr_t address, uintptr_t maxAddress, uintptr_t granularity) {
	uintptr_t tryAddress = address - address % granularity + granularity;
	while (tryAddress <= maxAddress) {
		MEMORY_BASIC_INFORMATION info{};
		if (VirtualQuery(reinterpret_cast<void*>(tryAddress), &info, sizeof(info)) == 0) break;
		if (info.State == MEM_FREE) return reinterpret_cast<void*>(tryAddress);
		tryAddress = reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize;
		tryAddress += granularity - 1;
		tryAddress -= tryAddress % granularity;
	}
	return nullptr;
}

bool InRange(const Block& block, uintptr_t origin) {
	const auto lo = reinterpret_cast<uintptr_t>(block.base);
	const auto hi = lo + block.size;
	const auto distance = [origin](uintptr_t value) { return value > origin ? value - origin : origin - value; };
	return distance(lo) < MaxMemoryRange && distance(hi) < MaxMemoryRange;
}

Block* NewBlockNear(uintptr_t origin) {
	SYSTEM_INFO info{};
	GetSystemInfo(&info);
	const uintptr_t granularity = info.dwAllocationGranularity;
	uintptr_t       minAddress  = reinterpret_cast<uintptr_t>(info.lpMinimumApplicationAddress);
	uintptr_t       maxAddress  = reinterpret_cast<uintptr_t>(info.lpMaximumApplicationAddress);
	if (origin > MaxMemoryRange && minAddress < origin - MaxMemoryRange) minAddress = origin - MaxMemoryRange;
	if (maxAddress > origin + MaxMemoryRange - granularity) maxAddress = origin + MaxMemoryRange - granularity;

	void* allocation = nullptr;
	for (uintptr_t cursor = origin; allocation == nullptr;) {
		void* candidate = FindPrevFreeRegion(cursor, minAddress, granularity);
		if (candidate == nullptr) break;
		allocation = VirtualAlloc(candidate, granularity, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
		cursor     = reinterpret_cast<uintptr_t>(candidate);
	}
	for (uintptr_t cursor = origin; allocation == nullptr;) {
		void* candidate = FindNextFreeRegion(cursor, maxAddress, granularity);
		if (candidate == nullptr) break;
		allocation = VirtualAlloc(candidate, granularity, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
		cursor     = reinterpret_cast<uintptr_t>(candidate);
	}
	if (allocation == nullptr) return nullptr;

	auto block  = std::make_unique<Block>();
	block->base = static_cast<uint8_t*>(allocation);
	block->size = granularity;
	std::memset(block->base, 0xCC, block->size);
	const auto slots = static_cast<uint32_t>(block->size / SlotSize);
	for (uint32_t i = slots; i-- > 0;) block->freeSlots.push_back(i);
	g_blocks.push_back(std::move(block));
	return g_blocks.back().get();
}

uint8_t* AllocateSlot(const void* nearAddress) {
	const auto origin = reinterpret_cast<uintptr_t>(nearAddress);
	Block*     chosen = nullptr;
	for (auto& block : g_blocks) {
		if (!block->freeSlots.empty() && InRange(*block, origin)) {
			chosen = block.get();
			break;
		}
	}
	if (chosen == nullptr) chosen = NewBlockNear(origin);
	if (chosen == nullptr) return nullptr;
	const uint32_t index = chosen->freeSlots.back();
	chosen->freeSlots.pop_back();
	++chosen->used;
	uint8_t* slot = chosen->base + static_cast<size_t>(index) * SlotSize;
	std::memset(slot, 0xCC, SlotSize);
	return slot;
}

void FreeSlot(uint8_t* slot) {
	if (slot == nullptr) return;
	for (auto it = g_blocks.begin(); it != g_blocks.end(); ++it) {
		Block& block = **it;
		if (slot >= block.base && slot < block.base + block.size) {
			std::memset(slot, 0xCC, SlotSize);
			block.freeSlots.push_back(static_cast<uint32_t>((slot - block.base) / SlotSize));
			if (--block.used == 0) {
				VirtualFree(block.base, 0, MEM_RELEASE);
				g_blocks.erase(it);
			}
			return;
		}
	}
}

// ---------------------------------------------------------------------------
// Hook records.
// ---------------------------------------------------------------------------

struct Link {
	LinkId    id       = 0;
	void*     detour   = nullptr;
	uint8_t*  stubSlot = nullptr;  // null for a link whose call-through is the trampoline
	uint64_t* stubDest = nullptr;
};

struct Hook {
	uint8_t*              target     = nullptr;
	uint8_t*              slot       = nullptr;
	uint8_t*              trampoline = nullptr;
	uint8_t*              relay      = nullptr;
	uint64_t*             relayDest  = nullptr;
	bool                  patchAbove = false;
	bool                  enabled    = false;
	bool                  queueEnable = false;
	uint8_t               backup[8]{};
	uint8_t               nIP = 0;
	uint8_t               oldIPs[MaxIPs]{};
	uint8_t               newIPs[MaxIPs]{};
	std::vector<Link>     links;
	std::vector<uint8_t*> retiredStubs;

	uint8_t* PatchStart() const { return patchAbove ? target - JmpRelSize : target; }
	size_t   PatchSize() const { return patchAbove ? JmpRelSize + JmpShortSize : JmpRelSize; }
};

std::mutex                         g_mutex;
std::vector<std::unique_ptr<Hook>> g_hooks;
LinkId                             g_nextLink = 1;

Hook* FindHook(const void* target) {
	for (auto& hook : g_hooks) {
		if (hook->target == target) return hook.get();
	}
	return nullptr;
}

void StoreQword(uint64_t* destination, const void* value) {
	InterlockedExchange64(reinterpret_cast<volatile LONG64*>(destination), static_cast<LONG64>(reinterpret_cast<uintptr_t>(value)));
}

size_t WriteJmpAbs(uint8_t* out, uint64_t destination) {
	out[0] = 0xFF;
	out[1] = 0x25;
	std::memset(out + 2, 0, 4);
	std::memcpy(out + 6, &destination, 8);
	return 14;
}

size_t WriteCallAbs(uint8_t* out, uint64_t destination) {
	const uint8_t prefix[] = {0xFF, 0x15, 0x02, 0x00, 0x00, 0x00, 0xEB, 0x08};
	std::memcpy(out, prefix, sizeof(prefix));
	std::memcpy(out + 8, &destination, 8);
	return 16;
}

size_t WriteJccAbs(uint8_t* out, uint8_t condition, uint64_t destination) {
	out[0] = static_cast<uint8_t>(0x71 ^ condition);  // inverted condition skips the absolute jump
	out[1] = 0x0E;
	return 2 + WriteJmpAbs(out + 2, destination);
}

bool IsCodePadding(const uint8_t* code, size_t size) {
	if (code[0] != 0x00 && code[0] != 0x90 && code[0] != 0xCC) return false;
	for (size_t i = 1; i < size; ++i) {
		if (code[i] != code[0]) return false;
	}
	return true;
}

// Readable bytes from address on, across adjacent committed regions (an
// instruction may straddle a protection boundary, as MinHook allows). Only
// the next 64 bytes matter to the decoder.
size_t ReadableBytes(const uint8_t* address) {
	constexpr size_t Wanted = 64;
	size_t           total  = 0;
	while (total < Wanted) {
		MEMORY_BASIC_INFORMATION info{};
		const uint8_t*           cursor = address + total;
		if (VirtualQuery(cursor, &info, sizeof(info)) != sizeof(info) || info.State != MEM_COMMIT) break;
		if ((info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0 || info.Protect == 0) break;
		total += static_cast<size_t>(static_cast<const uint8_t*>(info.BaseAddress) + info.RegionSize - cursor);
	}
	return total;
}

// Decodes one instruction, also refusing what MinHook's HDE64 flags as an
// error although the CPU accepts it: VEX and EVEX encodings (HDE64 reads
// C4, C5 and 62 as the opcodes invalid in 64-bit mode) and a REX prefix
// followed by another REX.
bool DecodeLikeMinHook(const uint8_t* source, size_t available, x64::Instruction& insn) {
	if (!x64::Decode(source, available, insn) || insn.vex) return false;
	for (size_t i = 0; i + 1 < insn.length; ++i) {
		const uint8_t byte = source[i];
		const bool    rex  = (byte & 0xF0) == 0x40;
		if (rex && (source[i + 1] & 0xF0) == 0x40) return false;
		const bool legacy = byte == 0x66 || byte == 0x67 || byte == 0xF0 || byte == 0xF2 || byte == 0xF3 || byte == 0x26 || byte == 0x2E ||
		                    byte == 0x36 || byte == 0x3E || byte == 0x64 || byte == 0x65;
		if (!rex && !legacy) break;
	}
	return true;
}

bool Fits32(int64_t value) {
	return value >= INT32_MIN && value <= INT32_MAX;
}

// Copies the prologue into the trampoline, rewriting position-dependent
// instructions, and appends a jump back to the first uncopied instruction.
bool BuildTrampoline(Hook& hook) {
	uint8_t* const target    = hook.target;
	uint8_t* const tramp     = hook.trampoline;
	size_t         readable  = ReadableBytes(target);
	size_t         oldPos    = 0;
	size_t         newPos    = 0;
	uintptr_t      jmpDest   = 0;
	bool           finished  = false;
	uint8_t        buffer[16];
	const auto     targetLo  = reinterpret_cast<uintptr_t>(target);
	const auto     isInside  = [targetLo](uintptr_t address) { return address >= targetLo && address < targetLo + JmpRelSize; };

	do {
		const uintptr_t oldInst = targetLo + oldPos;
		const uintptr_t newInst = reinterpret_cast<uintptr_t>(tramp) + newPos;
		const uint8_t*  source  = reinterpret_cast<const uint8_t*>(oldInst);
		size_t          copySize;
		size_t          length;

		if (oldPos >= JmpRelSize) {
			// MinHook decodes the instruction after the copied prologue too and
			// refuses the function when it is not a valid instruction.
			x64::Instruction next;
			if (readable <= oldPos || !DecodeLikeMinHook(source, readable - oldPos, next)) return false;
			copySize = WriteJmpAbs(buffer, oldInst);
			source   = buffer;
			length   = 0;
			finished = true;
		}
		else {
			x64::Instruction insn;
			if (readable <= oldPos || !DecodeLikeMinHook(source, readable - oldPos, insn)) return false;
			length   = insn.length;
			copySize = insn.length;
			const bool primary = insn.map == x64::OpcodeMap::Primary && !insn.vex;
			using x64::Branch;

			// 0x66 on a relative branch is ignored by Intel but truncates RIP
			// to 16 bits on AMD; there is no single equivalent to emit.
			if (insn.branch != Branch::None && insn.operand16 && !insn.rexW) return false;

			if (insn.ripRelative) {
				// [eip+disp32] wraps at 4 GiB; relocating it would change the address.
				if (insn.address32) return false;
				std::memcpy(buffer, source, length);
				int32_t disp = 0;
				std::memcpy(&disp, source + insn.dispOffset, 4);
				const int64_t absolute = static_cast<int64_t>(oldInst + length) + disp;
				const int64_t relative = absolute - static_cast<int64_t>(newInst + length);
				if (!Fits32(relative)) return false;
				const auto rel32 = static_cast<int32_t>(relative);
				std::memcpy(buffer + insn.dispOffset, &rel32, 4);
				source = buffer;
				if (primary && insn.opcode == 0xFF && insn.ModRMReg() == 4) finished = oldInst >= jmpDest;
			}
			else if (insn.branch == Branch::CallRel32) {
				copySize = WriteCallAbs(buffer, oldInst + length + static_cast<int64_t>(insn.relative));
				source   = buffer;
			}
			else if (insn.branch == Branch::JmpRel8 || insn.branch == Branch::JmpRel32) {
				const uintptr_t destination = oldInst + length + static_cast<int64_t>(insn.relative);
				if (isInside(destination)) {
					jmpDest = std::max(jmpDest, destination);
				}
				else {
					copySize = WriteJmpAbs(buffer, destination);
					source   = buffer;
					finished = oldInst >= jmpDest;
				}
			}
			else if (insn.branch == Branch::JccRel8 || insn.branch == Branch::JccRel32) {
				const uintptr_t destination = oldInst + length + static_cast<int64_t>(insn.relative);
				if (isInside(destination)) {
					jmpDest = std::max(jmpDest, destination);
				}
				else {
					copySize = WriteJccAbs(buffer, insn.condition, destination);
					source   = buffer;
				}
			}
			else if (insn.branch != Branch::None) {
				// LOOPcc and JRCXZ have no rel32 form; XBEGIN's abort target
				// cannot be redirected through an absolute jump.
				return false;
			}
			else if (primary && (insn.opcode == 0xC2 || insn.opcode == 0xC3)) {
				finished = oldInst >= jmpDest;
			}
			else if (primary && insn.opcode == 0xFF && insn.ModRMReg() == 4) {
				finished = oldInst >= jmpDest;
			}
		}

		// A branch inside the copied span relies on unchanged instruction lengths.
		if (oldInst < jmpDest && copySize != length) return false;
		if (newPos + copySize > TrampolineMax) return false;
		if (hook.nIP >= MaxIPs) return false;
		hook.oldIPs[hook.nIP] = static_cast<uint8_t>(oldPos);
		hook.newIPs[hook.nIP] = static_cast<uint8_t>(newPos);
		++hook.nIP;
		std::memcpy(tramp + newPos, source, copySize);
		newPos += copySize;
		oldPos += length;
	} while (!finished);

	// A function shorter than the jump can still be hooked when the bytes
	// after it, or the five bytes above its entry, are padding.
	if (oldPos < JmpRelSize && !IsCodePadding(target + oldPos, JmpRelSize - oldPos)) {
		if (oldPos < JmpShortSize && !IsCodePadding(target + oldPos, JmpShortSize - oldPos)) return false;
		if (!memory::IsExecutableAddress(target - JmpRelSize)) return false;
		if (!IsCodePadding(target - JmpRelSize, JmpRelSize)) return false;
		hook.patchAbove = true;
	}
	return true;
}

// ---------------------------------------------------------------------------
// Thread suspension.
// ---------------------------------------------------------------------------

enum class Action { Enable, Disable };

struct Change {
	Hook*  hook;
	Action action;
};

uintptr_t MapIP(const Change& change, uintptr_t ip) {
	const Hook& hook = *change.hook;
	const auto  target = reinterpret_cast<uintptr_t>(hook.target);
	const auto  tramp  = reinterpret_cast<uintptr_t>(hook.trampoline);
	if (change.action == Action::Enable) {
		for (uint8_t i = 0; i < hook.nIP; ++i) {
			if (ip == target + hook.oldIPs[i]) return tramp + hook.newIPs[i];
		}
		return 0;
	}
	if (hook.patchAbove && ip == target - JmpRelSize) return target;
	if (ip == reinterpret_cast<uintptr_t>(hook.relay)) return target;
	for (uint8_t i = 0; i < hook.nIP; ++i) {
		if (ip == tramp + hook.newIPs[i]) return target + hook.oldIPs[i];
	}
	return 0;
}

class FrozenThreads {
public:
	explicit FrozenThreads(const std::vector<Change>& changes) {
		const std::vector<DWORD> ids = OtherThreadIds();
		// No heap use after the first suspension: a suspended thread may own
		// the heap lock.
		handles_.reserve(ids.size());
		for (const DWORD id : ids) {
			const HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, id);
			if (thread == nullptr) continue;
			if (SuspendThread(thread) == static_cast<DWORD>(-1)) {
				CloseHandle(thread);
				continue;
			}
			handles_.push_back(thread);
			CONTEXT context{};
			context.ContextFlags = CONTEXT_CONTROL;
			if (!GetThreadContext(thread, &context)) continue;
			for (const Change& change : changes) {
				const uintptr_t moved = MapIP(change, context.Rip);
				if (moved != 0) {
					context.Rip = moved;
					SetThreadContext(thread, &context);
					break;
				}
			}
		}
	}

	~FrozenThreads() {
		for (const HANDLE thread : handles_) {
			ResumeThread(thread);
			CloseHandle(thread);
		}
	}

	FrozenThreads(const FrozenThreads&)            = delete;
	FrozenThreads& operator=(const FrozenThreads&) = delete;

private:
	std::vector<HANDLE> handles_;
};

// Writes the jump (or restores the saved bytes). Protection restore and cache
// flush results are ignored once the bytes are copied, as in MinHook.
Status WritePatch(Hook& hook, bool enable) {
	uint8_t* const start = hook.PatchStart();
	const size_t   size  = hook.PatchSize();
	uint8_t        bytes[8];
	if (enable) {
		const int64_t rel = reinterpret_cast<int64_t>(hook.relay) - reinterpret_cast<int64_t>(start + JmpRelSize);
		bytes[0]          = 0xE9;
		const auto rel32  = static_cast<int32_t>(rel);
		std::memcpy(bytes + 1, &rel32, 4);
		if (hook.patchAbove) {
			bytes[5] = 0xEB;
			bytes[6] = static_cast<uint8_t>(-static_cast<int>(JmpShortSize + JmpRelSize));
		}
	}
	else {
		std::memcpy(bytes, hook.backup, size);
	}
	DWORD previous = 0;
	if (!VirtualProtect(start, size, PAGE_EXECUTE_READWRITE, &previous)) return Status::MemoryProtect;
	std::memcpy(start, bytes, size);
	DWORD ignored = 0;
	VirtualProtect(start, size, previous, &ignored);
	FlushInstructionCache(GetCurrentProcess(), start, size);
	hook.enabled     = enable;
	hook.queueEnable = enable;
	return Status::Ok;
}

Status SetEnabled(Hook& hook, bool enable) {
	if (hook.enabled == enable) return enable ? Status::Enabled : Status::Disabled;
	std::vector<Change> changes{{&hook, enable ? Action::Enable : Action::Disable}};
	FrozenThreads       frozen(changes);
	return WritePatch(hook, enable);
}

void FreeHook(Hook& hook) {
	for (Link& link : hook.links) FreeSlot(link.stubSlot);
	for (uint8_t* stub : hook.retiredStubs) FreeSlot(stub);
	FreeSlot(hook.slot);
}

Status CreateLocked(void* target, void* detour, void** original, LinkId* link, Hook** created, PrepareFn prepare = nullptr,
                    void* prepareContext = nullptr) {
	if (FindHook(target) != nullptr) return Status::AlreadyCreated;
	if (!memory::IsExecutableAddress(target) || !memory::IsExecutableAddress(detour)) return Status::NotExecutable;

	auto hook        = std::make_unique<Hook>();
	hook->target     = static_cast<uint8_t*>(target);
	hook->slot       = AllocateSlot(target);
	if (hook->slot == nullptr) return Status::MemoryAlloc;
	hook->trampoline = hook->slot;
	hook->relay      = hook->slot + RelayOffset;
	hook->relayDest  = reinterpret_cast<uint64_t*>(hook->relay + 6);
	if (!BuildTrampoline(*hook)) {
		FreeSlot(hook->slot);
		return Status::UnsupportedFunction;
	}
	hook->relay[0] = 0xFF;
	hook->relay[1] = 0x25;
	std::memset(hook->relay + 2, 0, 4);
	StoreQword(hook->relayDest, detour);
	FlushInstructionCache(GetCurrentProcess(), hook->slot, SlotSize);
	std::memcpy(hook->backup, hook->PatchStart(), hook->PatchSize());

	Link first;
	first.id     = g_nextLink++;
	first.detour = detour;
	hook->links.push_back(first);
	if (prepare != nullptr) prepare(prepareContext, hook->trampoline);
	if (original != nullptr) *original = hook->trampoline;
	if (link != nullptr) *link = first.id;
	if (created != nullptr) *created = hook.get();
	g_hooks.push_back(std::move(hook));
	return Status::Ok;
}

void EraseHook(Hook* hook) {
	FreeHook(*hook);
	g_hooks.erase(std::remove_if(g_hooks.begin(), g_hooks.end(), [hook](const auto& entry) { return entry.get() == hook; }), g_hooks.end());
}

}

const char* StatusToString(Status status) noexcept {
	switch (status) {
	case Status::Ok: return "MH_OK";
	case Status::AlreadyInitialized: return "MH_ERROR_ALREADY_INITIALIZED";
	case Status::NotInitialized: return "MH_ERROR_NOT_INITIALIZED";
	case Status::AlreadyCreated: return "MH_ERROR_ALREADY_CREATED";
	case Status::NotCreated: return "MH_ERROR_NOT_CREATED";
	case Status::Enabled: return "MH_ERROR_ENABLED";
	case Status::Disabled: return "MH_ERROR_DISABLED";
	case Status::NotExecutable: return "MH_ERROR_NOT_EXECUTABLE";
	case Status::UnsupportedFunction: return "MH_ERROR_UNSUPPORTED_FUNCTION";
	case Status::MemoryAlloc: return "MH_ERROR_MEMORY_ALLOC";
	case Status::MemoryProtect: return "MH_ERROR_MEMORY_PROTECT";
	default: return "MH_UNKNOWN";
	}
}

Status Create(void* target, void* detour, void** original, LinkId* link) noexcept {
	try {
		std::lock_guard lock(g_mutex);
		return CreateLocked(target, detour, original, link, nullptr);
	}
	catch (...) {
		return Status::MemoryAlloc;
	}
}

Status CreateChained(void* target, void* detour, void** original, LinkId* link, PrepareFn prepare, void* prepareContext) noexcept {
	try {
		std::lock_guard lock(g_mutex);
		Hook* hook = FindHook(target);
		if (hook == nullptr) {
			Hook*        created = nullptr;
			const Status status  = CreateLocked(target, detour, original, link, &created, prepare, prepareContext);
			if (status != Status::Ok) return status;
			const Status enabled = SetEnabled(*created, true);
			if (enabled != Status::Ok) {
				if (original != nullptr) *original = nullptr;
				EraseHook(created);
				return enabled;
			}
			return Status::Ok;
		}
		if (!hook->enabled) return Status::Disabled;
		if (!memory::IsExecutableAddress(detour)) return Status::NotExecutable;

		Link added;
		added.id       = g_nextLink++;
		added.detour   = detour;
		added.stubSlot = AllocateSlot(target);
		if (added.stubSlot == nullptr) return Status::MemoryAlloc;
		uint8_t* stub  = added.stubSlot + StubOffset;
		stub[0]        = 0xFF;
		stub[1]        = 0x25;
		std::memset(stub + 2, 0, 4);
		added.stubDest = reinterpret_cast<uint64_t*>(stub + 6);
		// The new detour's call-through runs the current outermost detour.
		StoreQword(added.stubDest, reinterpret_cast<void*>(*hook->relayDest));
		FlushInstructionCache(GetCurrentProcess(), added.stubSlot, SlotSize);
		hook->links.push_back(added);
		if (prepare != nullptr) prepare(prepareContext, stub);
		if (original != nullptr) *original = stub;
		if (link != nullptr) *link = added.id;
		StoreQword(hook->relayDest, detour);
		return Status::Ok;
	}
	catch (...) {
		return Status::MemoryAlloc;
	}
}

Status Enable(void* target) noexcept {
	std::lock_guard lock(g_mutex);
	Hook* hook = FindHook(target);
	if (hook == nullptr) return Status::NotCreated;
	return SetEnabled(*hook, true);
}

Status Disable(void* target) noexcept {
	std::lock_guard lock(g_mutex);
	Hook* hook = FindHook(target);
	if (hook == nullptr) return Status::NotCreated;
	return SetEnabled(*hook, false);
}

Status QueueEnable(void* target) noexcept {
	std::lock_guard lock(g_mutex);
	Hook* hook = FindHook(target);
	if (hook == nullptr) return Status::NotCreated;
	hook->queueEnable = true;
	return Status::Ok;
}

Status ApplyQueued() noexcept {
	try {
		std::lock_guard     lock(g_mutex);
		std::vector<Change> changes;
		for (auto& hook : g_hooks) {
			if (hook->queueEnable != hook->enabled) changes.push_back({hook.get(), hook->queueEnable ? Action::Enable : Action::Disable});
		}
		if (changes.empty()) return Status::Ok;
		FrozenThreads frozen(changes);
		for (const Change& change : changes) {
			const Status status = WritePatch(*change.hook, change.action == Action::Enable);
			if (status != Status::Ok) return status;
		}
		return Status::Ok;
	}
	catch (...) {
		return Status::MemoryAlloc;
	}
}

Status Remove(void* target, LinkId link) noexcept {
	try {
		std::lock_guard lock(g_mutex);
		Hook* hook = FindHook(target);
		if (hook == nullptr) return Status::NotCreated;
		const auto found = std::find_if(hook->links.begin(), hook->links.end(), [link](const Link& entry) { return entry.id == link; });
		if (found == hook->links.end()) return Status::NotCreated;

		if (hook->links.size() == 1) {
			if (hook->enabled) {
				const Status status = SetEnabled(*hook, false);
				if (status != Status::Ok) return status;
			}
			EraseHook(hook);
			return Status::Ok;
		}

		// Unlink: whatever called this detour now calls its call-through.
		const size_t index = static_cast<size_t>(found - hook->links.begin());
		void* const  next  = index == 0 ? static_cast<void*>(hook->trampoline) : hook->links[index - 1].detour;
		if (index + 1 < hook->links.size()) StoreQword(hook->links[index + 1].stubDest, next);
		else StoreQword(hook->relayDest, next);
		// The removed link's stub stays valid until the whole hook goes away,
		// so a thread still inside the removed detour can call through.
		if (found->stubSlot != nullptr) hook->retiredStubs.push_back(found->stubSlot);
		hook->links.erase(found);
		return Status::Ok;
	}
	catch (...) {
		return Status::MemoryAlloc;
	}
}

HookInfo Query(void* target) noexcept {
	std::lock_guard lock(g_mutex);
	HookInfo        info;
	const Hook*     hook = FindHook(target);
	if (hook == nullptr) return info;
	info.exists     = true;
	info.enabled    = hook->enabled;
	info.patchAbove = hook->patchAbove;
	info.patchStart = hook->PatchStart();
	info.patchSize  = static_cast<uint32_t>(hook->PatchSize());
	std::memcpy(info.saved, hook->backup, info.patchSize);
	info.linkCount  = static_cast<uint32_t>(hook->links.size());
	info.trampoline = hook->trampoline;
	return info;
}

void RemoveAll() noexcept {
	std::lock_guard lock(g_mutex);
	for (auto& hook : g_hooks) {
		if (hook->enabled) SetEnabled(*hook, false);
		FreeHook(*hook);
	}
	g_hooks.clear();
}

// NtGetNextThread walks this process's threads only; a Toolhelp thread
// snapshot covers every thread on the system and takes tens of milliseconds
// on a busy machine. Falls back to the snapshot when ntdll lacks the export.
std::vector<unsigned long> OtherThreadIds() {
	using NtGetNextThreadFn = LONG(NTAPI*)(HANDLE, HANDLE, ACCESS_MASK, ULONG, ULONG, PHANDLE);
	static const auto nextThread = reinterpret_cast<NtGetNextThreadFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtGetNextThread"));
	std::vector<unsigned long> ids;
	const DWORD                self = GetCurrentThreadId();
	if (nextThread != nullptr) {
		HANDLE thread = nullptr;
		HANDLE next   = nullptr;
		while (nextThread(GetCurrentProcess(), thread, THREAD_QUERY_LIMITED_INFORMATION, 0, 0, &next) >= 0) {
			if (thread != nullptr) CloseHandle(thread);
			thread         = next;
			const DWORD id = GetThreadId(thread);
			if (id != 0 && id != self) ids.push_back(id);
		}
		if (thread != nullptr) CloseHandle(thread);
		return ids;
	}
	const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
	if (snapshot == INVALID_HANDLE_VALUE) return ids;
	THREADENTRY32 entry{};
	entry.dwSize = sizeof(entry);
	if (Thread32First(snapshot, &entry)) {
		do {
			if (entry.dwSize >= FIELD_OFFSET(THREADENTRY32, th32OwnerProcessID) + sizeof(DWORD) && entry.th32OwnerProcessID == GetCurrentProcessId()
			    && entry.th32ThreadID != self) {
				ids.push_back(entry.th32ThreadID);
			}
			entry.dwSize = sizeof(entry);
		} while (Thread32Next(snapshot, &entry));
	}
	CloseHandle(snapshot);
	return ids;
}

size_t DecodedLength(const uint8_t* code, size_t available) noexcept {
	x64::Instruction insn;
	return DecodeLikeMinHook(code, available, insn) ? insn.length : 0;
}

}
