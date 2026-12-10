/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "fake_core.h"

// The reference fake: one write of every kind at prepare, one data write at initialize; e2e_parity.py holds the expected verdicts.

namespace {

uint8_t* g_image = nullptr;
uint64_t g_state = 0;

bool prepareSites(uint8_t* base) {
    using namespace fake;
    uint8_t* mid = site(base, kMidC);
    uint8_t* tramp = mid ? trampolineNear(base, reinterpret_cast<uint64_t>(mid) + 5) : nullptr;
    const uint8_t ret[1] = {0xC3};
    const uint8_t nops[5] = {0x90, 0x90, 0x90, 0x90, 0x90};
    uint64_t data = 0;
    std::memcpy(&data, kDataBytes, sizeof data);
    return tramp
        && hookAbs(site(base, kHookA), exportAddr(1))
        && hookAbs(site(base, kHookB), exportAddr(1202))
        && hookRel(mid, reinterpret_cast<uint64_t>(tramp))
        && writeCode(site(base, kRetD), ret, sizeof ret)
        && writeCode(site(base, kNopE), nops, sizeof nops, true)
        && writeSlot(site(base, kIatG), exportAddr(1))
        && writeSlot(site(base, kVtH), exportAddr(13))
        && writeSlot(site(base, kFnI), reinterpret_cast<uint64_t>(tramp))
        && writeSlot(site(base, kDpJ), reinterpret_cast<uint64_t>(&g_state))
        && writeSlot(site(base, kDataK), data);
}

} // namespace

extern "C" int32_t fake_prepare(void* base, uint64_t, const wchar_t*, uint32_t) {
    g_image = static_cast<uint8_t*>(base);
    return prepareSites(g_image) ? 1 : 0;
}

extern "C" int32_t fake_initialize() {
    uint8_t* slot = g_image ? fake::site(g_image, fake::kInitL) : nullptr;
    if (!slot)
        return 0;
    *slot = 1;
    return 1;
}

// Returned strings live on the heap: the worker never dereferences an address inside a core module.
extern "C" const char* fake_version() {
    static const char* const s = fake::heapString("fake 1.0", 8);
    return s;
}

extern "C" bool fake_is_in_game() { return false; }
extern "C" uint32_t fake_text_locale() { return 0x409; }
extern "C" uint32_t fake_audio_locale() { return 0x409; }

extern "C" const char* fake_string_by_id(uint32_t) {
    static const char* const s = fake::heapString("string", 6);
    return s;
}

extern "C" const wchar_t* fake_command_line() {
    static const wchar_t* const s = fake::heapString(L"fake.exe -parity", 16);
    return s;
}

#pragma comment(linker, "/EXPORT:fake_prepare,@2042,NONAME")
#pragma comment(linker, "/EXPORT:fake_initialize,@2040,NONAME")
#pragma comment(linker, "/EXPORT:fake_version,@1,NONAME")
#pragma comment(linker, "/EXPORT:fake_is_in_game,@13,NONAME")
#pragma comment(linker, "/EXPORT:fake_text_locale,@126,NONAME")
#pragma comment(linker, "/EXPORT:fake_audio_locale,@127,NONAME")
#pragma comment(linker, "/EXPORT:fake_string_by_id,@1202,NONAME")
#pragma comment(linker, "/EXPORT:fake_command_line,@2074,NONAME")
