// PRIVATE. Exports of the clean-room compat core that the private DLL serves itself (TITLE_STARTUP.md).
#pragma once

#include "openloader/compat/d2rcore_seam.h"

#include <cstddef>
#include <cstdint>

namespace olp::compat {

struct OverrideCounts {
    uint32_t stages = 0;
    uint32_t widget = 0;
    uint32_t keys = 0;
};

// Repoints filled thunk slots; each override set is installed whole when the bindings carry it, a partial set fails.
bool installOverrides(const ol_cr_bindings_t* bindings, OverrideCounts& out, char* err, size_t errCap);

}  // namespace olp::compat
