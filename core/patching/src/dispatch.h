#pragma once

#include <openloader_internal/hook_service.h>

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

namespace openloader::patching::dispatch {

// What link_dispatch.asm reads through r11. Field offsets are part of the thunk.
struct Record {
	internal::InFlightGate* gate   = nullptr;  // entered for the duration of the call
	void*                   detour = nullptr;  // called while the gate is open
	void*                   next   = nullptr;  // jumped to when the gate is closed
};
static_assert(offsetof(Record, gate) == 0 && offsetof(Record, detour) == 8 && offsetof(Record, next) == 16);

// Atomic pointer stores: the thunk and detours read these fields on other threads.
void StorePointer(void** field, void* value) noexcept;

// Executable memory for entry stubs; stubs live until the arena goes away so a late thread never lands on freed code.
class StubArena {
public:
	StubArena() = default;
	~StubArena();
	StubArena(const StubArena&)            = delete;
	StubArena& operator=(const StubArena&) = delete;

	// Returns the stub entry for `record`, or null when no memory is available.
	uint8_t* MakeStub(Record* record) noexcept;

private:
	std::mutex         mutex_;
	std::vector<void*> chunks_;
	size_t             used_ = 0;
};

}

extern "C" {
// The shared thunk entered by every stub, with the record in r11.
void olLinkDispatch();
bool __cdecl olDispatchEnter(openloader::internal::InFlightGate* gate) noexcept;
void __cdecl olDispatchLeave(openloader::internal::InFlightGate* gate) noexcept;
}
