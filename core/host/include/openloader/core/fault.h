#pragma once

#include <openloader/api/fault_capture.h>

namespace openloader::core {

// The filter of a structured-exception guard that wants the fault kept for the crash dump:
//
//     __try { callback(); } __except (CaptureFault(GetExceptionInformation(), &fault)) { ... }
//
// Copies the exception into *fault (the system's records are gone once the handler runs) and returns
// EXCEPTION_EXECUTE_HANDLER. A null fault only notes the exception code. Hand the same capture on to
// Core::HandleRuntimeFault; keep it alive until that returns. Nothing is stored per thread, so a fault can only ever
// be described by the capture of the guard that caught it.
int CaptureFault(void* exceptionPointers, api::FaultCapture* fault) noexcept;

}
