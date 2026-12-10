// SPDX-License-Identifier: LGPL-3.0-or-later

#ifndef OPENLOADER_COMPAT_D2RCORE_ITEM_READ_HPP
#define OPENLOADER_COMPAT_D2RCORE_ITEM_READ_HPP

#include <cstdint>

namespace ol::cr {

struct SaveCtx {
    bool wide = false;
    bool failed = false;
    uint32_t version = 0;
};

struct ItemReadState {
    bool wide = false;
    bool failed = false;
    uint32_t flags = 0;
};

// One per thread for every group: 1211 and 1212 set the item state that the nested 1320 reads.
inline thread_local SaveCtx* tl_read_context = nullptr;
inline thread_local ItemReadState tl_item_read{};

inline void mark_item_failed() {
    tl_item_read.failed = true;
    if (tl_read_context) tl_read_context->failed = true;
}

} // namespace ol::cr

#endif
