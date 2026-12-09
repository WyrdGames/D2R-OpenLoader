/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "test_harness.h"
#include "pe_fixture.h"
#include "ol_mapper/pe_validate.h"
#include <cstring>

using namespace ol::mapper;

static void tv11_bad_magic() {
    auto data = mt::minimalPe64().build();
    data[0] = 0x00;
    data[1] = 0x00;
    ParsedImage img;
    auto r = validatePe64(data.data(), data.size(), img);
    MT_CHECK(!r.ok);
    MT_CHECK_STR_CONTAINS(r.diagnostic, "invalid DOS signature");
}

static void tv12_bad_machine() {
    mt::Pe64Builder b = mt::minimalPe64();
    b.machine = 0x014C;
    auto data = b.build();
    ParsedImage img;
    auto r = validatePe64(data.data(), data.size(), img);
    MT_CHECK(!r.ok);
    MT_CHECK_STR_CONTAINS(r.diagnostic, "unsupported machine type");
}

static void tv13_bad_opt_magic() {
    mt::Pe64Builder b = mt::minimalPe64();
    b.optMagic = 0x010B;
    auto data = b.build();
    ParsedImage img;
    auto r = validatePe64(data.data(), data.size(), img);
    MT_CHECK(!r.ok);
    MT_CHECK_STR_CONTAINS(r.diagnostic, "not a PE64 image");
}

static void tv14_zero_sections() {
    auto data = mt::minimalPe64().build();
    uint32_t peOff = 64;
    uint16_t zero = 0;
    std::memcpy(data.data() + peOff + 4 + 2, &zero, 2);
    ParsedImage img;
    auto r = validatePe64(data.data(), data.size(), img);
    MT_CHECK(!r.ok);
}

static void tv15_overlapping_sections() {
    mt::Pe64Builder b;
    std::vector<uint8_t> d1(0x100, 0xCC);
    d1[0] = 0xC3;
    b.addSection(".text", kScnMemExecute | kScnMemRead, d1);
    auto data = b.build();

    uint32_t peOff = 64;
    uint32_t coffOff = peOff + 4;
    uint16_t numSec = 2;
    std::memcpy(data.data() + coffOff + 2, &numSec, 2);

    uint32_t optSize;
    std::memcpy(&optSize, data.data() + coffOff + 16, 2);
    uint32_t secTableOff = coffOff + 20 + optSize;

    SectionHeader dupSec{};
    std::memcpy(dupSec.Name, ".dup\0\0\0\0", 8);
    dupSec.VirtualSize = 0x100;
    SectionHeader origSec;
    std::memcpy(&origSec, data.data() + secTableOff, sizeof(SectionHeader));
    dupSec.VirtualAddress = origSec.VirtualAddress;
    dupSec.Characteristics = kScnMemRead;

    data.resize(data.size() + 40, 0);
    std::memcpy(data.data() + secTableOff + 40, &dupSec, sizeof(SectionHeader));

    ParsedImage img;
    auto r = validatePe64(data.data(), data.size(), img);
    MT_CHECK(!r.ok);
}

static void tv16_entry_outside() {
    mt::Pe64Builder b = mt::minimalPe64();
    b.autoEntryPoint = false;
    b.entryPointRva = 0xFFFFF000u;
    auto data = b.build();
    ParsedImage img;
    auto r = validatePe64(data.data(), data.size(), img);
    MT_CHECK(!r.ok);
}

void run_pe_validate_tests() {
    std::printf("PE Validation Tests:\n");
    MT_RUN(tv11_bad_magic);
    MT_RUN(tv12_bad_machine);
    MT_RUN(tv13_bad_opt_magic);
    MT_RUN(tv14_zero_sections);
    MT_RUN(tv15_overlapping_sections);
    MT_RUN(tv16_entry_outside);
}
