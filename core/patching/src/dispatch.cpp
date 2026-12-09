#include "dispatch.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <cstring>

extern "C" bool __cdecl olDispatchEnter(openloader::internal::InFlightGate* gate) noexcept {
	return gate->tryEnter();
}

extern "C" void __cdecl olDispatchLeave(openloader::internal::InFlightGate* gate) noexcept {
	gate->leave();
}

namespace openloader::patching::dispatch {
namespace {

constexpr size_t StubSize  = 32;
constexpr size_t ChunkSize = 64 * 1024;

}

void StorePointer(void** field, void* value) noexcept {
	InterlockedExchangePointer(field, value);
}

StubArena::~StubArena() {
	for (void* chunk : chunks_) VirtualFree(chunk, 0, MEM_RELEASE);
}

uint8_t* StubArena::MakeStub(Record* record) noexcept {
	try {
		std::lock_guard lock(mutex_);
		if (chunks_.empty() || used_ + StubSize > ChunkSize) {
			void* chunk = VirtualAlloc(nullptr, ChunkSize, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
			if (chunk == nullptr) return nullptr;
			chunks_.push_back(chunk);
			used_ = 0;
		}
		auto* const stub = static_cast<uint8_t*>(chunks_.back()) + used_;
		used_ += StubSize;
		// mov r11, record; mov r10, olLinkDispatch; jmp r10
		const auto recordAddress   = reinterpret_cast<uint64_t>(record);
		const auto dispatchAddress = reinterpret_cast<uint64_t>(&olLinkDispatch);
		std::memset(stub, 0xCC, StubSize);
		stub[0] = 0x49;
		stub[1] = 0xBB;
		std::memcpy(stub + 2, &recordAddress, 8);
		stub[10] = 0x49;
		stub[11] = 0xBA;
		std::memcpy(stub + 12, &dispatchAddress, 8);
		stub[20] = 0x41;
		stub[21] = 0xFF;
		stub[22] = 0xE2;
		FlushInstructionCache(GetCurrentProcess(), stub, StubSize);
		return stub;
	}
	catch (...) {
		return nullptr;
	}
}

}
