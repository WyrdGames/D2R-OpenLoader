#pragma once

#include <cstddef>
#include <cstdint>

namespace openloader::api {

// The exception one guard just caught, copied out of the handler's stack so a crash dump can still describe it.
//
// A guard that catches a fault fills the FaultCapture its caller handed it; the caller passes that same object on to
// whatever handles the fault. Nothing is kept per thread, so a later fault can never be described by an earlier one's
// data. The object must stay alive until the handler returns: the dump helper reads it from this process's memory
// while the faulting thread waits.
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324) // padded: the storage is deliberately 16-byte aligned for a CONTEXT
#endif
struct FaultCapture {
	// 0 / false until a guard fills it.
	unsigned long code     = 0;
	unsigned long threadId = 0;
	bool          valid    = false;

	// Room for the platform's copy of the exception (records and register context). Not initialised: a guard that
	// catches nothing must cost nothing.
	static constexpr size_t kStorageSize = 2048;
	alignas(16) unsigned char storage[kStorageSize];

	// Address, in this process, of the copied EXCEPTION_POINTERS; 0 when nothing was captured.
	[[nodiscard]] uintptr_t Pointers() const noexcept { return valid ? reinterpret_cast<uintptr_t>(storage) : 0; }
};
#ifdef _MSC_VER
#pragma warning(pop)
#endif

} // namespace openloader::api
