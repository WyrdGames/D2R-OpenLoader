// PRIVATE. core.fn.task_*: the host side of D2RCore ordinal 1361; nothing here allocates or frees game memory.

#include "task_container.hpp"

#include "image_fn.hpp"

#include <atomic>

namespace olp::host {
namespace {

using OpLockFn = int64_t* (*)(int64_t* lockWord, AsyncOp* op);
using OpReleaseFn = void (*)(OpRef* ref);
using MapEraseFn = bool (*)(OpMap* map, const uint64_t* id);

OpLockFn g_opLock = nullptr;
OpReleaseFn g_opRelease = nullptr;
MapEraseFn g_mapErase = nullptr;

// The game's per-operation lock returns null, and nothing is released here, when this thread already holds it.
class OpGuard {
public:
    explicit OpGuard(AsyncOp* op) : held_(g_opLock(&op->lockOwner, op)) {}
    ~OpGuard() {
        if (held_) std::atomic_ref<int64_t>(*held_).store(0, std::memory_order_release);
    }
    OpGuard(const OpGuard&) = delete;
    OpGuard& operator=(const OpGuard&) = delete;

private:
    int64_t* held_;
};

uint32_t containerSnapshot(void* container, void** items, uint32_t capacity) noexcept {
    auto* c = static_cast<OpContainer*>(container);
    AcquireSRWLockShared(&c->lock);
    const uint32_t total = c->map.count;
    for (uint32_t i = 0; i < total && i < capacity; ++i) {
        AsyncOp* op = c->map.entries[i].op;
        std::atomic_ref<int32_t>(op->refCount).fetch_add(1);
        items[i] = op;
    }
    ReleaseSRWLockShared(&c->lock);
    return total;
}

void containerRemove(void* container, void* item) noexcept {
    auto* c = static_cast<OpContainer*>(container);
    auto* op = static_cast<AsyncOp*>(item);
    AcquireSRWLockExclusive(&c->lock);
    const uint64_t id = op->id;
    for (uint32_t i = 0; i < c->map.count; ++i) {
        if (c->map.entries[i].id != id) continue;
        if (c->map.entries[i].op == op) g_mapErase(&c->map, &id);
        break;
    }
    ReleaseSRWLockExclusive(&c->lock);
}

// Closes nothing: the game container has no closed state and D2RCore closes none; the public 1361 contract is being changed to match.
bool containerCloseIfEmpty(void* container) noexcept {
    auto* c = static_cast<OpContainer*>(container);
    AcquireSRWLockExclusive(&c->lock);
    const bool empty = c->map.count == 0;
    ReleaseSRWLockExclusive(&c->lock);
    return empty;
}

bool itemClaimCancel(void* item) {
    auto* op = static_cast<AsyncOp*>(item);
    const OpGuard guard(op);
    if (!op->running || (op->cancelRequested & 1)) return false;
    op->cancelRequested = 1;
    return true;
}

void itemCancel(void* item) {
    auto* op = static_cast<AsyncOp*>(item);
    const OpGuard guard(op);
    // The operation can complete after the claim, and D2RCore only cancels a running one, under its lock.
    if (op->running) reinterpret_cast<void (*)(AsyncOp*)>(op->vtable[kAsyncOpCancelSlot])(op);
}

// Read under the operation lock, as D2RCore does, so a completion that holds it is over before the entry goes.
bool itemFinished(void* item) {
    auto* op = static_cast<AsyncOp*>(item);
    const OpGuard guard(op);
    return !op->running;
}

// The game's helper drops the snapshot's reference and destroys the operation through its own vtable at zero.
void itemRelease(void* item) {
    OpRef ref{static_cast<AsyncOp*>(item), nullptr};
    g_opRelease(&ref);
}

template <typename F>
olp_binding fn(const char* name, F* f) {
    return {name, OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(f)};
}

}  // namespace

bool bindTaskContainer(const olp_bindings_t* table, uint8_t* base, size_t size, std::string& err) {
    const char* missing = nullptr;
    const auto resolve = [&](const char* name) {
        uint8_t* p = imageFn(table, base, size, name);
        if (!p && !missing) missing = name;
        return p;
    };
    uint8_t* opLock = resolve("host.task.op_lock");
    uint8_t* opRelease = resolve("host.task.op_release");
    uint8_t* mapErase = resolve("host.task.map_erase");
    if (missing) {
        err = std::string("task container adapter needs ") + missing + " as an in-image fn rva in the binding table";
        return false;
    }
    g_opLock = reinterpret_cast<OpLockFn>(opLock);
    g_opRelease = reinterpret_cast<OpReleaseFn>(opRelease);
    g_mapErase = reinterpret_cast<MapEraseFn>(mapErase);
    return true;
}

const olp_binding* taskContainerBindings(size_t* count) {
    static const olp_binding kBindings[] = {
        fn("core.fn.task_container_snapshot", &containerSnapshot),
        fn("core.fn.task_container_remove", &containerRemove),
        fn("core.fn.task_container_close_if_empty", &containerCloseIfEmpty),
        fn("core.fn.task_item_claim_cancel", &itemClaimCancel),
        fn("core.fn.task_item_cancel", &itemCancel),
        fn("core.fn.task_item_finished", &itemFinished),
        fn("core.fn.task_item_release", &itemRelease),
    };
    *count = sizeof kBindings / sizeof kBindings[0];
    return kBindings;
}

}  // namespace olp::host
