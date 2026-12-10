/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "fake_core.h"

// The "ours" fake: a subset of the reference's writes, two different targets, one extra write, nothing at initialize,
// no 126/1202, a different Version string, and a bulk image write the reference's IsInGame does not make.

namespace {

uint8_t* g_image = nullptr;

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
    g_image = static_cast<uint8_t*>(base);
    return prepareSites(g_image) ? 1 : 0;
}

extern "C" int32_t fake_initialize() { return 1; }

extern "C" const char* fake_version() {
    static const char* const s = fake::heapString("fake 1.1", 8);
    return s;
}

// Fills the writable .rdata page from +0x100 into .data: one run past the bulk threshold; the worker restores it.
extern "C" bool fake_is_in_game() {
    uint8_t* rdata = g_image ? fake::sectionStart(g_image, ".rdata") : nullptr;
    uint8_t* data = g_image ? fake::sectionStart(g_image, ".data") : nullptr;
    if (rdata && data)
        std::memset(rdata + 0x100, 0xA5, static_cast<size_t>(data + 0x800 - (rdata + 0x100)));
    return false;
}

// Points data_k at export 1 during the call, so the result's write carries a core slot.
extern "C" uint32_t fake_audio_locale() {
    if (g_image) fake::writeSlot(fake::site(g_image, fake::kDataK), fake::exportAddr(1));
    return 0;
}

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
