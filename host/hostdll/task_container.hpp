// PRIVATE. The game's async-operation container behind D2RCore ordinal 1361, and the core.fn.task_* the host serves on it.
#pragma once

#include "olp/bindings.h"
#include "olp/compat_api.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <string>

namespace olp::host {

// Layouts of d2r-91923-clean, read from the 1361 body and the game's own constructor, registration and drain.
struct AsyncOp {
    void** vtable;
    int32_t refCount;
    uint8_t unknown0c[0x0c];
    uint64_t id;
    uint8_t unknown20[0x11];
    uint8_t running;
    uint8_t cancelRequested;  // bit 0
    uint8_t unknown33[0x05];
    int64_t lockOwner;  // owning thread id + 1, 0 when free
};
static_assert(offsetof(AsyncOp, refCount) == 0x08 && offsetof(AsyncOp, id) == 0x18 && offsetof(AsyncOp, running) == 0x31 &&
              offsetof(AsyncOp, cancelRequested) == 0x32 && offsetof(AsyncOp, lockOwner) == 0x38);
inline constexpr size_t kAsyncOpCancelSlot = 0x28 / sizeof(void*);

struct OpEntry {
    uint64_t id;
    AsyncOp* op;  // the map owns one reference
};

struct OpMap {
    uint32_t* buckets;
    OpEntry* entries;  // dense: the first `count` are live
    uint32_t* next;
    void* allocator;
    uint32_t bucketCount;
    uint32_t count;
    uint32_t capacity;
};

struct OpContainer {
    void* owner;
    SRWLOCK lock;
    uint64_t nextId;
    OpMap map;
};
static_assert(sizeof(OpEntry) == 0x10 && offsetof(OpContainer, lock) == 0x08 && offsetof(OpContainer, map) == 0x18 &&
              offsetof(OpContainer, map.entries) == 0x20 && offsetof(OpContainer, map.count) == 0x3c);

// A reference and, when this call took it, the operation lock: what the game's release helper consumes.
struct OpRef {
    AsyncOp* op;
    int64_t* lock;
};

// Resolves the game's operation lock, release and map-erase helpers; false (err set) when any is missing.
bool bindTaskContainer(const olp_bindings_t* table, uint8_t* base, size_t size, std::string& err);
const olp_binding* taskContainerBindings(size_t* count);

}  // namespace olp::host
