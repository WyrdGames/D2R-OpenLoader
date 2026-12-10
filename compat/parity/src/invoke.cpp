/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ol_parity/invoke.h"

#include <windows.h>

#include <malloc.h>

namespace ol::parity {

namespace {

int recordException(const EXCEPTION_POINTERS* info, CallOutcome* out) {
    out->exception = true;
    out->code = info->ExceptionRecord->ExceptionCode;
    out->address = reinterpret_cast<uint64_t>(info->ExceptionRecord->ExceptionAddress);
    return EXCEPTION_EXECUTE_HANDLER;
}

} // namespace

CallOutcome guardedInvoke(void* fn, const PackedArgs& args) {
    CallOutcome out;
    __try {
        olpar_invoke(fn, args.ints, args.dbl, &out.rax, &out.xmm0);
    } __except (recordException(GetExceptionInformation(), &out)) {
        if (out.code == EXCEPTION_STACK_OVERFLOW) {
            _resetstkoflw();
        }
    }
    return out;
}

} // namespace ol::parity
