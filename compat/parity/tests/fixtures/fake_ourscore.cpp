/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "fake_core.h"

// The "ours" fake: a subset of the reference's writes, two different targets, one extra write, nothing at initialize, no 126/1202.

namespace {

bool prepareSites(uint8_t* base) {
    using namespace fake;
    const uint8_t ret[1] = {0xC3};
    const uint8_t imm[1] = {0x02};
    uint64_t data = 0;
    std::memcpy(&data, kDataBytes, sizeof data);
    return hookAbs(site(base, kHookA), exportAddr(1))
        && hookAbs(site(base, kMidC), exportAddr(13))
        && writeCode(site(base, kRetD), ret, sizeof ret)
        && writeCode(site(base, kCodeF), imm, sizeof imm)
        && writeSlot(site(base, kIatG), exportAddr(1))
        && writeSlot(site(base, kVtH), exportAddr(13))
        && writeSlot(site(base, kFnI), exportAddr(1))
        && writeSlot(site(base, kDataK), data);
}

} // namespace

extern "C" int32_t fake_prepare(void* base, uint64_t, const wchar_t*, uint32_t) {
    return prepareSites(static_cast<uint8_t*>(base)) ? 1 : 0;
}

extern "C" int32_t fake_initialize() { return 1; }

extern "C" const char* fake_version() {
    static const char* const s = fake::heapString("fake 1.0", 8);
    return s;
}

extern "C" bool fake_is_in_game() { return true; }
extern "C" uint32_t fake_audio_locale() { return 0; }

extern "C" const wchar_t* fake_command_line() {
    static const wchar_t* const s = fake::heapString(L"fake.exe -parity", 16);
    return s;
}

#pragma comment(linker, "/EXPORT:fake_prepare,@2042,NONAME")
#pragma comment(linker, "/EXPORT:fake_initialize,@2040,NONAME")
#pragma comment(linker, "/EXPORT:fake_version,@1,NONAME")
#pragma comment(linker, "/EXPORT:fake_is_in_game,@13,NONAME")
#pragma comment(linker, "/EXPORT:fake_audio_locale,@127,NONAME")
#pragma comment(linker, "/EXPORT:fake_command_line,@2074,NONAME")
