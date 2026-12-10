// SPDX-License-Identifier: LGPL-3.0-or-later
#include "guarded_call.hpp"

namespace openloader::compat::detail {

bool RunGuarded(void (*fn)(void*), void* context, StructuredFilter, void*) {
	fn(context);
	return true;
}

}
