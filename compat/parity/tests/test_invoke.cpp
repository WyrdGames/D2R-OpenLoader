/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ol_parity/arena.h"
#include "ol_parity/invoke.h"

#include <windows.h>

#include <intrin.h>

#include <cstdio>
#include <cstring>

using ol::parity::ArenaLayout;
using ol::parity::CallOutcome;
using ol::parity::guardedInvoke;
using ol::parity::PackedArgs;
using ol::parity::reserveArena;

namespace {

int g_failures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++g_failures;
    }
}

template <typename T>
uint64_t bitsOf(T value) {
    uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof(value));
    return bits;
}

double doubleOf(uint64_t bits) {
    double value = 0;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

struct Seen {
    uint64_t ints[12];
    double d1;
    float f3;
    double d7;
    uint64_t retMod16;
    intptr_t homeA0;
    intptr_t slotA4;
    intptr_t slotA11;
};
Seen g_seen;

intptr_t offsetFromReturn(const void* p, const void* ret) {
    return reinterpret_cast<intptr_t>(p) - reinterpret_cast<intptr_t>(ret);
}

__declspec(noinline) uint64_t intCallee(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5,
                                        uint64_t a6, uint64_t a7, uint64_t a8, uint64_t a9, uint64_t a10, uint64_t a11) {
    const void* ret = _AddressOfReturnAddress();
    const uint64_t got[12] = {a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11};
    std::memcpy(g_seen.ints, got, sizeof(got));
    g_seen.retMod16 = reinterpret_cast<uintptr_t>(ret) & 15;
    g_seen.homeA0 = offsetFromReturn(&a0, ret);
    g_seen.slotA4 = offsetFromReturn(&a4, ret);
    g_seen.slotA11 = offsetFromReturn(&a11, ret);
    uint64_t mix = 0;
    for (uint64_t v : got) {
        mix = mix * 31 + v;
    }
    return mix;
}

__declspec(noinline) double mixedCallee(uint64_t a0, double a1, uint64_t a2, float a3, uint64_t a4, uint64_t a5,
                                        uint64_t a6, double a7, uint64_t a8, uint64_t a9, uint64_t a10, uint64_t a11) {
    g_seen = Seen{};
    const uint64_t got[12] = {a0, 0, a2, 0, a4, a5, a6, 0, a8, a9, a10, a11};
    std::memcpy(g_seen.ints, got, sizeof(got));
    g_seen.d1 = a1;
    g_seen.f3 = a3;
    g_seen.d7 = a7;
    g_seen.retMod16 = reinterpret_cast<uintptr_t>(_AddressOfReturnAddress()) & 15;
    return a1 * 2.0 + static_cast<double>(a3) + a7 + static_cast<double>(a0 + a11);
}

int* volatile g_null = nullptr;

__declspec(noinline) uint64_t faultingCallee(uint64_t value) {
    *g_null = static_cast<int>(value);
    return value;
}

__declspec(noinline) uint64_t raisingCallee(uint64_t code) {
    RaiseException(static_cast<DWORD>(code), 0, 0, nullptr);
    return 0;
}

__declspec(noinline) uint64_t arenaStrlen(const char* s) { return std::strlen(s); }

// An incremental-link thunk (jmp rel32) stands in front of the real body in some builds.
uint64_t bodyOf(void* fn) {
    const auto* p = static_cast<const unsigned char*>(fn);
    if (p[0] == 0xE9) {
        int32_t rel = 0;
        std::memcpy(&rel, p + 1, sizeof(rel));
        return reinterpret_cast<uint64_t>(p + 5 + rel);
    }
    return reinterpret_cast<uint64_t>(p);
}

void testIntRoundTrip() {
    PackedArgs args;
    uint64_t expect = 0;
    for (size_t i = 0; i < 12; ++i) {
        args.ints[i] = 0x1111111100000000ull * (i + 1) + 0xA0 + i;
        expect = expect * 31 + args.ints[i];
    }
    const CallOutcome out = guardedInvoke(reinterpret_cast<void*>(&intCallee), args);
    check(!out.exception, "int callee ran without an exception");
    check(out.rax == expect, "int callee rax");
    check(std::memcmp(g_seen.ints, args.ints, sizeof(args.ints)) == 0, "int callee saw all 12 arguments");
    check(g_seen.retMod16 == 8, "stack 16-byte aligned at the call");
    check(g_seen.homeA0 == 8, "argument 0 homes in the shadow space");
    check(g_seen.slotA4 == 40, "argument 4 is the first stack slot past the shadow space");
    check(g_seen.slotA11 == 96, "argument 11 is the last stack slot");
}

void testMixedRoundTrip() {
    PackedArgs args;
    const uint64_t ints[12] = {7, 0, 0xDEADBEEFCAFEull, 0, 4, 5, 6, 0, 8, 9, 10, 0x8000000000000011ull};
    std::memcpy(args.ints, ints, sizeof(ints));
    args.dbl[1] = bitsOf(1.25);
    args.dbl[3] = bitsOf(-3.5f);
    args.ints[7] = bitsOf(1000.0625);
    const CallOutcome out = guardedInvoke(reinterpret_cast<void*>(&mixedCallee), args);
    check(!out.exception, "mixed callee ran without an exception");
    check(std::memcmp(g_seen.ints, ints, sizeof(ints)) == 0, "mixed callee integer arguments");
    check(g_seen.d1 == 1.25, "double in xmm1");
    check(g_seen.f3 == -3.5f, "float in xmm3");
    check(g_seen.d7 == 1000.0625, "double in a stack slot");
    check(g_seen.retMod16 == 8, "mixed callee stack alignment");
    const double expect = 1.25 * 2.0 + -3.5 + 1000.0625 + static_cast<double>(7 + 0x8000000000000011ull);
    check(doubleOf(out.xmm0) == expect, "mixed callee xmm0");
}

void testAccessViolation() {
    PackedArgs args;
    args.ints[0] = 5;
    void* fn = reinterpret_cast<void*>(&faultingCallee);
    const CallOutcome out = guardedInvoke(fn, args);
    check(out.exception, "faulting callee reports an exception");
    check(out.code == 0xC0000005u, "faulting callee code is 0xc0000005");
    const uint64_t body = bodyOf(fn);
    check(out.address >= body && out.address < body + 256, "fault address lies in the callee");
}

void testRaisedException() {
    PackedArgs args;
    args.ints[0] = 0xE0501234u;
    const CallOutcome out = guardedInvoke(reinterpret_cast<void*>(&raisingCallee), args);
    check(out.exception, "raising callee reports an exception");
    check(out.code == 0xE0501234u, "raised code passes through");
}

void testArena() {
    check(reserveArena(), "arena reserved");
    MEMORY_BASIC_INFORMATION mbi{};
    VirtualQuery(reinterpret_cast<void*>(OLPAR_ARENA_BASE), &mbi, sizeof(mbi));
    check(reinterpret_cast<uint64_t>(mbi.AllocationBase) == OLPAR_ARENA_BASE, "arena lands at the fixed base");
    check(mbi.State == MEM_COMMIT && mbi.Protect == PAGE_READWRITE, "arena committed read-write");
    check(mbi.RegionSize == OLPAR_ARENA_SIZE, "arena is 64 MiB");
    check(!reserveArena(), "a second reserve fails while the arena is held");

    ArenaLayout layout;
    const uint64_t s = layout.place("abc", 4);
    check(s == OLPAR_ARENA_BASE, "first placement at the arena start");
    check(std::memcmp(reinterpret_cast<void*>(s), "abc", 4) == 0, "placement copies the bytes");

    std::memset(reinterpret_cast<void*>(OLPAR_ARENA_BASE + 16), 0xFF, 8);
    const uint64_t z = layout.place(nullptr, 8);
    check(z == OLPAR_ARENA_BASE + 16, "second placement on the next 16-byte boundary");
    const unsigned char zeros[8]{};
    check(std::memcmp(reinterpret_cast<void*>(z), zeros, 8) == 0, "null data zeroes the buffer");

    const uint64_t w = layout.place("x", 1, 64);
    check(w == OLPAR_ARENA_BASE + 64, "custom alignment");
    check(layout.used() == 65, "used counts through the last byte");
    check(layout.place("x", 1, 3) == 0, "non power-of-two alignment is refused");
    check(layout.place(nullptr, OLPAR_ARENA_SIZE) == 0, "overflow returns 0");
    check(layout.used() == 65, "refused placements leave the cursor");

    layout.reset();
    check(layout.used() == 0, "reset rewinds the cursor");
    const uint64_t again = layout.place("hello", 6);
    check(again == OLPAR_ARENA_BASE, "placement after reset starts at the arena start");
    check(layout.place(nullptr, OLPAR_ARENA_SIZE - 16) == OLPAR_ARENA_BASE + 16, "the arena fills to its last byte");
    check(layout.place(nullptr, 1, 1) == 0, "a full arena returns 0");

    PackedArgs args;
    args.ints[0] = again;
    const CallOutcome out = guardedInvoke(reinterpret_cast<void*>(&arenaStrlen), args);
    check(!out.exception && out.rax == 5, "callee reads an arena string");
}

} // namespace

int main() {
    testIntRoundTrip();
    testMixedRoundTrip();
    testAccessViolation();
    testRaisedException();
    testIntRoundTrip();
    testArena();
    if (g_failures != 0) {
        std::printf("%d failure(s)\n", g_failures);
        return 1;
    }
    std::puts("test_invoke: ok");
    return 0;
}
