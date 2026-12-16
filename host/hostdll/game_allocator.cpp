// PRIVATE. game.fn.mem_alloc, mem_free, string_init, string_free and excel_string_slot on the game's default allocator.

#include "host_internal.hpp"
#include "image_fn.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstring>

namespace olp::host {
namespace {

constexpr const char* kDefaultAllocator = "game.fn.default_allocator";
constexpr const char* kExcelFieldOffset = "game.field.excel_field.offset";

// Vtable slots and argument order: D2RCore ord 1004 at rva 0x80f5cc (alloc: allocator, bytes, 8) and 0x80f73b (free: allocator, ptr).
constexpr size_t kAllocSlot = 0x08 / sizeof(void*);
constexpr size_t kFreeSlot = 0x20 / sizeof(void*);
// Least alignment the game asks of this allocator (ord 1004 rva 0x80f600); ord 1184 and the game's string reserve ask 16.
constexpr size_t kMinAlignment = 8;

using DefaultAllocatorFn = void* (*)();
using AllocFn = void* (*)(void* self, size_t bytes, size_t alignment);
using FreeFn = void (*)(void* self, void* p);

DefaultAllocatorFn g_defaultAllocator = nullptr;
intptr_t g_excelFieldOffset = -1;

// The game's std::string as ord 1004 builds it at rva 0x80f68d: heap data unless capacity has the inline bit.
struct GameString {
    char* data;
    uint64_t size;
    uint64_t capacity;
    char inlineBuf[16];
};
static_assert(sizeof(GameString) == 0x28, "GameString size must match the game's 0x28-byte inline string");
constexpr uint64_t kInlineBit = 0x8000000000000000ull;
constexpr uint64_t kInlineCapacity = kInlineBit | 15;

[[noreturn]] void allocatorFailed(const char* what) noexcept {
    logf(OL_LOG_ERROR, "OLP-ALLOC %s returned no usable allocator (%s); ending the launch with exit code %d",
         kDefaultAllocator, what, OLP_EXIT_GAME_ALLOCATOR);
    TerminateProcess(GetCurrentProcess(), OLP_EXIT_GAME_ALLOCATOR);
    __fastfail(FAST_FAIL_FATAL_APP_EXIT);
}

void** allocatorVtable(void*& self, size_t slot) noexcept {
    self = g_defaultAllocator();
    if (!self) allocatorFailed("null object");
    void** vtable = *static_cast<void***>(self);
    if (!vtable || !vtable[slot]) allocatorFailed(vtable ? "null method" : "null vtable");
    return vtable;
}

// The compat seam's ol_cr_mem_alloc_fn: align is a power of two up to OL_CR_MEM_ALIGN_MAX.
void* memAlloc(size_t bytes, size_t align) noexcept {
    void* self = nullptr;
    void** vtable = allocatorVtable(self, kAllocSlot);
    return reinterpret_cast<AllocFn>(vtable[kAllocSlot])(self, bytes, align > kMinAlignment ? align : kMinAlignment);
}

void memFree(void* p) noexcept {
    if (!p) return;
    void* self = nullptr;
    void** vtable = allocatorVtable(self, kFreeSlot);
    reinterpret_cast<FreeFn>(vtable[kFreeSlot])(self, p);
}

// The empty inline string ord 1004 constructs at rva 0x80f68d before string_assign; raw memory, nothing is freed.
void stringInit(void* s) noexcept {
    if (!s) return;
    auto* str = static_cast<GameString*>(s);
    str->data = str->inlineBuf;
    str->size = 0;
    str->capacity = kInlineCapacity;
    std::memset(str->inlineBuf, 0, sizeof str->inlineBuf);
}

// Frees the heap buffer the way ord 1004 does at rva 0x80f72b, then leaves the empty inline string.
void stringFree(void* s) noexcept {
    if (!s) return;
    auto* str = static_cast<GameString*>(s);
    if (!(str->capacity & kInlineBit)) memFree(str->data);
    stringInit(s);
}

intptr_t fieldOffset(const olp_bindings_t* table, const char* name) noexcept {
    for (size_t i = 0; table && i < olp_bindings_count(table); ++i) {
        olp_binding_info_t b{};
        if (!olp_bindings_at(table, i, &b) || std::strcmp(b.name, name) != 0) continue;
        if (b.kind != OL_CR_BIND_FIELD || b.source != OLP_SOURCE_VALUE) return -1;
        const auto off = static_cast<intptr_t>(b.number);
        return off >= 0 ? off : -1;
    }
    return -1;
}

void* excelStringSlot(void* fld, void* rec, int32_t elem) noexcept {
    if (!fld || !rec || elem < 0 || g_excelFieldOffset < 0) return nullptr;
    const intptr_t off = *reinterpret_cast<const intptr_t*>(static_cast<const char*>(fld) + g_excelFieldOffset);
    return static_cast<char*>(rec) + off + static_cast<intptr_t>(elem) * static_cast<intptr_t>(sizeof(GameString));
}

}  // namespace

bool bindGameAllocator(const olp_bindings_t* table, uint8_t* base, size_t size, std::string& err) {
    g_excelFieldOffset = -1;
    uint8_t* fn = imageFn(table, base, size, kDefaultAllocator);
    if (!fn) {
        err = std::string("game allocator adapter needs ") + kDefaultAllocator + " as an in-image fn rva in the binding table";
        return false;
    }
    g_defaultAllocator = reinterpret_cast<DefaultAllocatorFn>(fn);
    g_excelFieldOffset = fieldOffset(table, kExcelFieldOffset);
    return true;
}

const olp_binding* gameAllocatorBindings(size_t* count) {
    static const olp_binding kBindings[] = {
        {"game.fn.mem_alloc", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&memAlloc)},
        {"game.fn.mem_free", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&memFree)},
        {"game.fn.string_free", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&stringFree)},
        {"game.fn.string_init", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&stringInit)},
        {"game.fn.excel_string_slot", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&excelStringSlot)},
    };
    const size_t total = sizeof kBindings / sizeof kBindings[0];
    *count = g_excelFieldOffset >= 0 ? total : total - 1;
    return kBindings;
}

}  // namespace olp::host
