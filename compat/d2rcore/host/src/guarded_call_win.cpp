// SPDX-License-Identifier: LGPL-3.0-or-later
#include "guarded_call.hpp"

#include <windows.h>

namespace openloader::compat::detail {

namespace {

constexpr DWORD kCppException = 0xE06D7363u;

int Filter(DWORD code, EXCEPTION_POINTERS* pointers, StructuredFilter filter, void* filterContext) {
	if (code == kCppException) return EXCEPTION_CONTINUE_SEARCH;
	return filter(code, pointers, filterContext) ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH;
}

}

bool RunGuarded(void (*fn)(void*), void* context, StructuredFilter filter, void* filterContext) {
	__try {
		fn(context);
		return true;
	} __except (Filter(GetExceptionCode(), GetExceptionInformation(), filter, filterContext)) {
		return false;
	}
}

}
