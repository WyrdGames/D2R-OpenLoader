// PRIVATE. Wine check of D2RCore ordinals 1361/1362 over the host's core.fn.task_*; args [image table] use the game's helpers.

#include "image_fn.hpp"
#include "task_container.hpp"

#include "openloader/compat/d2rcore_compose.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <deque>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

using olp::host::AsyncOp;
using olp::host::OpContainer;
using olp::host::OpEntry;
using olp::host::OpMap;
using olp::host::OpRef;

using OpLockFn = int64_t* (*)(int64_t*, AsyncOp*);
using DrainFn = void (*)(void*);
using CancelByIdFn = void (*)(void*, uint64_t);

constexpr uint32_t kCapacity = 128;
constexpr ptrdiff_t kContainerInManager = 8;
constexpr DWORD kWatchdogMs = 60000;

int g_failures = 0;
std::vector<std::string> g_errors;
std::atomic<int> g_cancelByIdCalls{0};
OpLockFn g_lock = nullptr;
DrainFn g_drain = nullptr;
CancelByIdFn g_cancelById = nullptr;

void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

void unlock(int64_t* held) {
    if (held) std::atomic_ref<int64_t>(*held).store(0);
}

// ---- stand-ins for the game's helpers, same contracts as host.task.* ------------

int64_t* standInLock(int64_t* word, AsyncOp*) {
    const int64_t me = static_cast<int64_t>(GetCurrentThreadId()) + 1;
    std::atomic_ref<int64_t> owner(*word);
    int64_t expected = 0;
    while (!owner.compare_exchange_weak(expected, me)) {
        if (expected == me) return nullptr;
        expected = 0;
        SwitchToThread();
    }
    return word;
}

void dropReference(AsyncOp* op) {
    if (std::atomic_ref<int32_t>(op->refCount).fetch_sub(1) == 1) reinterpret_cast<void (*)(AsyncOp*)>(op->vtable[1])(op);
}

void standInRelease(OpRef* ref) {
    unlock(ref->lock);
    if (ref->op) dropReference(ref->op);
}

// One hash bucket, so the chain is the whole map; the game's own erase walks it the same way.
bool standInErase(OpMap* map, const uint64_t* id) {
    uint32_t* link = &map->buckets[0];
    while (*link != UINT32_MAX && map->entries[*link].id != *id) link = &map->next[*link];
    const uint32_t found = *link;
    if (found == UINT32_MAX) return false;
    *link = map->next[found];
    const uint32_t last = --map->count;
    dropReference(map->entries[found].op);
    if (found != last) {
        uint32_t* moved = &map->buckets[0];
        while (*moved != last) moved = &map->next[*moved];
        *moved = found;
        map->entries[found] = map->entries[last];
        map->next[found] = map->next[last];
    }
    return true;
}

// ---- a game container and its operations ----------------------------------------

struct Container;

enum class Cancel { Completes, Ignored, Throws, Registers };

struct TestOp {
    AsyncOp op{};
    Cancel onCancel = Cancel::Completes;
    Container* home = nullptr;
    TestOp* child = nullptr;
    std::atomic<int> cancels{0};
    std::atomic<int> destroys{0};
    std::atomic<bool> callbackDone{true};
    bool destroyedEarly = false;
};

struct Container {
    OpContainer c{};
    uint32_t bucket = UINT32_MAX;
    uint32_t next[kCapacity]{};
    OpEntry entries[kCapacity]{};

    Container() {
        InitializeSRWLock(&c.lock);
        c.nextId = 1;
        c.map = {&bucket, entries, next, nullptr, 1, 0, kCapacity};
    }
    void add(TestOp& t);
    void* manager() { return reinterpret_cast<uint8_t*>(&c) - kContainerInManager; }
};

void destroyOp(AsyncOp* op) {
    auto* t = reinterpret_cast<TestOp*>(op);
    t->destroyedEarly = !t->callbackDone;
    ++t->destroys;
}

void cancelOp(AsyncOp* op) {
    auto* t = reinterpret_cast<TestOp*>(op);
    ++t->cancels;
    if (t->onCancel == Cancel::Throws) throw std::runtime_error("cancel");
    if (t->onCancel == Cancel::Ignored) return;
    if (t->onCancel == Cancel::Registers) {
        t->home->add(*t->child);
        g_cancelById(t->home->manager(), t->child->op.id);
        int64_t* again = g_lock(&op->lockOwner, op);
        check(again == nullptr, "the operation lock is already held by this thread inside cancel");
        unlock(again);
    }
    op->running = 0;
}

void* g_vtable[6] = {nullptr, reinterpret_cast<void*>(&destroyOp), nullptr, nullptr, nullptr, reinterpret_cast<void*>(&cancelOp)};

void Container::add(TestOp& t) {
    AcquireSRWLockExclusive(&c.lock);
    const uint32_t i = c.map.count++;
    t.home = this;
    t.op.vtable = g_vtable;
    t.op.refCount = 1;
    t.op.id = c.nextId++;
    entries[i] = {t.op.id, &t.op};
    next[i] = bucket;
    bucket = i;
    ReleaseSRWLockExclusive(&c.lock);
}

// ---- scenarios --------------------------------------------------------------------

void drainScenario(const char* source) {
    std::printf("-- ordinal 1361, %s helpers\n", source);
    Container box;
    std::deque<TestOp> ops(40);
    TestOp child;
    child.op.running = 1;
    for (size_t i = 0; i < ops.size(); ++i) {
        ops[i].op.running = i % 4 == 0 ? 0 : 1;
        if (i % 4 == 2) ops[i].onCancel = Cancel::Ignored;
    }
    ops[1].onCancel = Cancel::Registers;
    ops[1].child = &child;
    ops[3].onCancel = Cancel::Throws;
    ops[6].op.cancelRequested = 1;
    for (TestOp& t : ops) box.add(t);

    // Completes the operations cancel does not finish; the callback runs after running = 0 with the lock still held.
    std::thread worker([&] {
        Sleep(50);
        for (TestOp& t : ops) {
            if (t.onCancel != Cancel::Ignored && t.onCancel != Cancel::Throws) continue;
            if (!std::atomic_ref<uint8_t>(t.op.running).load()) continue;
            int64_t* held = g_lock(&t.op.lockOwner, &t.op);
            t.callbackDone = false;
            std::atomic_ref<uint8_t>(t.op.running).store(0);
            Sleep(5);
            t.callbackDone = true;
            unlock(held);
        }
    });
    const int callsBefore = g_cancelByIdCalls;
    g_drain(&box.c);
    const bool emptyOnReturn = box.c.map.count == 0;
    worker.join();

    check(emptyOnReturn && box.bucket == UINT32_MAX, "the container is empty when 1361 returns");
    bool once = true, destroyed = true, unlocked = true, waited = true, flagged = true;
    for (size_t i = 0; i < ops.size(); ++i) {
        const TestOp& t = ops[i];
        const int want = (i % 4 == 0 || i == 6) ? 0 : 1;
        once = once && t.cancels == want;
        flagged = flagged && (want == 0 || (t.op.cancelRequested & 1));
        destroyed = destroyed && t.destroys == 1 && t.op.refCount == 0;
        unlocked = unlocked && t.op.lockOwner == 0;
        waited = waited && !t.destroyedEarly;
    }
    check(once && flagged, "each running operation is flagged and cancelled once; finished and cancelled ones are not");
    check(destroyed, "every reference is balanced: each operation is destroyed exactly once");
    check(unlocked, "no operation lock is left held");
    check(waited, "no operation is dropped while its completion still holds the lock");
    check(child.cancels == 1 && child.destroys == 1, "an operation registered from inside a cancel is drained too");
    check(g_cancelByIdCalls == callsBefore, "1362 inside the drain of the same container is skipped");
    g_cancelById(box.manager(), 1);
    check(g_cancelByIdCalls == callsBefore + 1, "1362 forwards to the game once the drain has returned");

    TestOp late;
    late.op.running = 1;
    box.add(late);
    g_drain(&box.c);
    check(box.c.map.count == 0 && late.cancels == 1 && late.destroys == 1, "a later registration is accepted and drains");
}

template <typename F>
F hostFn(const char* name) {
    size_t n = 0;
    const olp_binding* b = olp::host::taskContainerBindings(&n);
    for (size_t i = 0; i < n; ++i)
        if (std::strcmp(b[i].name, name) == 0) return reinterpret_cast<F>(b[i].value);
    return nullptr;
}

void callbackScenario() {
    const auto remove = hostFn<void (*)(void*, void*)>("core.fn.task_container_remove");
    const auto close = hostFn<bool (*)(void*)>("core.fn.task_container_close_if_empty");
    const auto snapshot = hostFn<uint32_t (*)(void*, void**, uint32_t)>("core.fn.task_container_snapshot");
    const auto claim = hostFn<bool (*)(void*)>("core.fn.task_item_claim_cancel");
    const auto release = hostFn<void (*)(void*)>("core.fn.task_item_release");
    const auto cancel = hostFn<void (*)(void*)>("core.fn.task_item_cancel");
    const auto finished = hostFn<bool (*)(void*)>("core.fn.task_item_finished");

    TestOp busy;
    busy.callbackDone = false;
    std::atomic<bool> held{false};
    std::thread completer([&] {
        int64_t* lock = g_lock(&busy.op.lockOwner, &busy.op);
        held = true;
        Sleep(50);
        busy.callbackDone = true;
        unlock(lock);
    });
    while (!held) SwitchToThread();
    const bool done = finished(&busy.op);
    check(done && busy.callbackDone, "finished waits out a completion that holds the operation lock");
    completer.join();

    TestOp raced;
    raced.op.vtable = g_vtable;
    raced.op.running = 1;
    const bool claimed = claim(&raced.op);
    raced.op.running = 0;
    cancel(&raced.op);
    check(claimed && raced.cancels == 0, "an operation that completed after the claim is not cancelled");

    Container box;
    TestOp a, b, impostor;
    a.op.running = 1;
    box.add(a);
    box.add(b);
    void* items[1] = {};
    check(snapshot(&box.c, items, 1) == 2 && items[0] == &a.op && a.op.refCount == 2 && b.op.refCount == 1,
          "snapshot fills up to capacity, references what it hands out and returns the total");
    release(items[0]);
    impostor.op.id = a.op.id;
    remove(&box.c, &impostor.op);
    check(box.c.map.count == 2 && a.destroys == 0, "remove leaves an entry that holds another operation");
    check(claim(&a.op) && !claim(&a.op) && !claim(&b.op), "claim succeeds once, and never for a finished operation");
    check(!close(&box.c), "close_if_empty refuses a container with entries");
    remove(&box.c, &a.op);
    remove(&box.c, &b.op);
    check(close(&box.c) && a.destroys == 1 && b.destroys == 1, "close_if_empty accepts the emptied container");
}

// ---- setup ------------------------------------------------------------------------

olp_bindings_t* tableFor(uintptr_t base, uint32_t imageSize, void* lockFn, void* releaseFn, void* eraseFn) {
    char line[256];
    std::string text = "schema = \"olp-bindings/1\"\n\n[image]\nkey = \"task-test\"\ntime_date_stamp = 0x1\n";
    std::snprintf(line, sizeof line, "size_of_image = 0x%x\nimage_base = 0x%llx\n", imageSize,
                  static_cast<unsigned long long>(base));
    text += line;
    const std::pair<const char*, void*> fns[] = {
        {"host.task.op_lock", lockFn}, {"host.task.op_release", releaseFn}, {"host.task.map_erase", eraseFn}};
    for (const auto& [name, fn] : fns) {
        if (!fn) continue;
        std::snprintf(line, sizeof line, "\n[[binding]]\nname = \"%s\"\nkind = \"fn\"\nrva = 0x%llx\ngroups = []\nevidence = \"t\"\n",
                      name, static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(fn) - base));
        text += line;
    }
    char err[256] = {};
    olp_bindings_t* table = olp_bindings_parse(text.data(), text.size(), err, sizeof err);
    if (!table) std::printf("table: %s\n", err);
    return table;
}

// Maps a file-layout image and points its KERNEL32-named imports at KERNEL32; nothing else in it runs.
uint8_t* mapImage(const char* path, size_t& size) {
    FILE* f = nullptr;
    if (fopen_s(&f, path, "rb") != 0 || !f) return nullptr;
    std::vector<uint8_t> file;
    uint8_t chunk[1 << 16];
    for (size_t n; (n = std::fread(chunk, 1, sizeof chunk, f)) != 0;) file.insert(file.end(), chunk, chunk + n);
    std::fclose(f);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(
        file.data() + reinterpret_cast<const IMAGE_DOS_HEADER*>(file.data())->e_lfanew);
    size = nt->OptionalHeader.SizeOfImage;
    auto* base = static_cast<uint8_t*>(VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    if (!base) return nullptr;
    std::memcpy(base, file.data(), nt->OptionalHeader.SizeOfHeaders);
    const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section)
        std::memcpy(base + section->VirtualAddress, file.data() + section->PointerToRawData, section->SizeOfRawData);
    const HMODULE kernel32 = GetModuleHandleW(L"kernel32.dll");
    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for (auto* d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); d->Name; ++d) {
        auto* lookup = reinterpret_cast<uint64_t*>(base + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
        auto* slot = reinterpret_cast<uint64_t*>(base + d->FirstThunk);
        for (; *lookup; ++lookup, ++slot) {
            if (IMAGE_SNAP_BY_ORDINAL64(*lookup)) continue;
            const auto* byName = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + *lookup);
            if (const FARPROC p = GetProcAddress(kernel32, byName->Name)) *slot = reinterpret_cast<uint64_t>(p);
        }
    }
    FlushInstructionCache(GetCurrentProcess(), base, size);
    return base;
}

void compatLog(const char* level, const char* m) {
    if (level && std::strcmp(level, "ERROR") == 0) g_errors.emplace_back(m ? m : "");
}
void cancelById(void*, uint64_t) { ++g_cancelByIdCalls; }

// The public compat core registered over the host's callbacks, minus `without`.
bool registerCompat(const char* without) {
    ol_cr_bindings_t* bindings = ol_cr_bindings_create();
    ol_cr_export_table_t* exports = ol_cr_export_table_create();
    if (!bindings || !exports) return false;
    const auto bindFn = [&](const char* name, intptr_t value) {
        ol_cr_binding_value_t v{};
        v.fn = reinterpret_cast<void (*)(void)>(value);
        ol_cr_bindings_set(bindings, name, OL_CR_BIND_FN, v);
    };
    size_t count = 0;
    const olp_binding* tasks = olp::host::taskContainerBindings(&count);
    for (size_t i = 0; i < count; ++i)
        if (!without || std::strcmp(tasks[i].name, without) != 0) bindFn(tasks[i].name, tasks[i].value);
    bindFn("core.fn.log", reinterpret_cast<intptr_t>(&compatLog));
    bindFn("game.slot.async_cancel_by_id", reinterpret_cast<intptr_t>(&cancelById));
    ol_cr_binding_value_t offset{};
    offset.constant = kContainerInManager;
    ol_cr_bindings_set(bindings, "game.field.async_manager.container", OL_CR_BIND_FIELD, offset);
    ol_cr_register_all(exports, bindings);
    g_drain = reinterpret_cast<DrainFn>(ol_cr_export_table_find_by_ordinal(exports, 1361));
    g_cancelById = reinterpret_cast<CancelByIdFn>(ol_cr_export_table_find_by_ordinal(exports, 1362));
    return g_drain && g_cancelById;
}

}  // namespace

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::thread([] {
        Sleep(kWatchdogMs);
        std::printf("FAIL watchdog: the test hung\n");
        ExitProcess(99);
    }).detach();

    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(
        base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const uint32_t imageSize = nt->OptionalHeader.SizeOfImage;
    auto* self = reinterpret_cast<uint8_t*>(base);
    std::string err;

    olp_bindings_t* partial = tableFor(base, imageSize, &standInLock, &standInRelease, nullptr);
    check(partial && !olp::host::bindTaskContainer(partial, self, imageSize, err) &&
              err.find("host.task.map_erase") != std::string::npos,
          "the adapter refuses a table without one of its helpers and names it");
    olp_bindings_free(partial);
    olp_bindings_t* standIns = tableFor(base, imageSize, &standInLock, &standInRelease, &standInErase);
    if (!standIns || !olp::host::bindTaskContainer(standIns, self, imageSize, err)) return 2;
    g_lock = &standInLock;

    if (!registerCompat("core.fn.task_item_release")) return 3;
    Container untouched;
    TestOp kept;
    kept.op.running = 1;
    untouched.add(kept);
    g_drain(&untouched.c);
    check(untouched.c.map.count == 1 && kept.cancels == 0 && g_errors.size() == 1 &&
              g_errors[0] == "CancelDrainTaskContainer: core.fn.task_item_release is unbound",
          "with one callback missing, 1361 logs it and leaves the container alone");
    g_errors.clear();
    if (!registerCompat(nullptr)) return 3;

    callbackScenario();
    drainScenario("stand-in");

    if (argc == 3) {
        size_t gameSize = 0;
        uint8_t* game = mapImage(argv[1], gameSize);
        char tableErr[512] = {};
        olp_bindings_t* real = olp_bindings_load(argv[2], tableErr, sizeof tableErr);
        const bool bound = game && real && olp::host::bindTaskContainer(real, game, gameSize, err);
        check(bound, "the image maps and the binding table supplies its three helpers");
        if (bound) {
            g_lock = reinterpret_cast<OpLockFn>(olp::host::imageFn(real, game, gameSize, "host.task.op_lock"));
            callbackScenario();
            drainScenario("game image");
        } else {
            std::printf("%s %s\n", tableErr, err.c_str());
        }
        olp_bindings_free(real);
    }
    olp_bindings_free(standIns);

    for (const std::string& e : g_errors) std::printf("log: %s\n", e.c_str());
    check(g_errors.empty(), "1361 and 1362 report no missing binding");
    std::printf("%s task container (%d failure(s))\n", g_failures ? "FAIL" : "PASS", g_failures);
    return g_failures ? 1 : 0;
}
