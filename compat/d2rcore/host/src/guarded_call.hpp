/*
 * guarded_call.hpp -- Runs a call so that a structured exception reaches a filter before the stack unwinds.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#ifndef OPENLOADER_COMPAT_COMBAT_HOST_GUARDED_CALL_HPP
#define OPENLOADER_COMPAT_COMBAT_HOST_GUARDED_CALL_HPP

namespace openloader::compat::detail {

// Returns nonzero to swallow the structured exception (the call then returns false), zero to let it go on.
using StructuredFilter = int (*)(unsigned long code, const void* exceptionPointers, void* context) noexcept;

// Runs fn(context). A C++ exception leaves it as usual. Where there are no structured exceptions the filter is never called.
bool RunGuarded(void (*fn)(void*), void* context, StructuredFilter filter, void* filterContext);

}

#endif
