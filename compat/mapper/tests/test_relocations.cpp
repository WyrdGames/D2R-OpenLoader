/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "test_harness.h"
#include "pe_fixture.h"
#include "ol_mapper/pe_validate.h"
#include "ol_mapper/relocations.h"
#include <cstring>

using namespace ol::mapper;

static std::vector<uint8_t> mapFlat(const std::vector<uint8_t>& file,
                                    const ParsedImage& img) {
    std::vector<uint8_t> mapped(img.opt.SizeOfImage, 0);
    std::memcpy(mapped.data(), file.data(),
                std::min<size_t>(img.opt.SizeOfHeaders, file.size()));
    for (uint16_t i = 0; i < img.numSections; ++i) {
        auto& s = img.sections[i];
        if (s.SizeOfRawData > 0) {
            uint32_t copyLen = std::min(s.SizeOfRawData, s.VirtualSize);
            if (copyLen == 0) copyLen = s.SizeOfRawData;
            std::memcpy(mapped.data() + s.VirtualAddress,
                        file.data() + s.PointerToRawData, copyLen);
        }
    }
    return mapped;
}

static void tv02_reloc_dir64() {
    uint32_t targetOff = 8;
    auto b = mt::minimalPe64WithReloc(kRelocDir64, targetOff);
    auto data = b.build();

    ParsedImage img;
    auto vr = validatePe64(data.data(), data.size(), img);
    MT_CHECK(vr.ok);

    auto mapped = mapFlat(data, img);
    auto relocs = parseRelocations(mapped.data(), img);
    MT_CHECK(relocs.ok);
    MT_CHECK(relocs.entries.size() >= 1);
    MT_CHECK_EQ(relocs.entries[0].type, kRelocDir64);

    int64_t delta = 0x10000;
    for (auto& e : relocs.entries)
        applyRelocationInMemory(mapped.data(), e.rva, e.type, delta);

    uint64_t val;
    std::memcpy(&val, mapped.data() + img.sections[0].VirtualAddress + targetOff, 8);
    uint64_t expected = img.opt.ImageBase + img.sections[0].VirtualAddress + targetOff + delta;
    MT_CHECK_EQ(val, expected);
}

static void tv03_reloc_highlow() {
    uint32_t targetOff = 8;
    auto b = mt::minimalPe64WithReloc(kRelocHighLow, targetOff);
    auto data = b.build();

    ParsedImage img;
    auto vr = validatePe64(data.data(), data.size(), img);
    MT_CHECK(vr.ok);

    auto mapped = mapFlat(data, img);
    auto relocs = parseRelocations(mapped.data(), img);
    MT_CHECK(relocs.ok);
    MT_CHECK(relocs.entries.size() >= 1);
    MT_CHECK_EQ(relocs.entries[0].type, kRelocHighLow);

    uint32_t origVal;
    std::memcpy(&origVal, mapped.data() + relocs.entries[0].rva, 4);

    int64_t delta = 0x20000;
    for (auto& e : relocs.entries)
        applyRelocationInMemory(mapped.data(), e.rva, e.type, delta);

    uint32_t newVal;
    std::memcpy(&newVal, mapped.data() + relocs.entries[0].rva, 4);
    MT_CHECK_EQ(newVal, origVal + uint32_t(delta));
}

static void tv04_reloc_absolute() {
    mt::Pe64Builder b;
    std::vector<uint8_t> textData(32, 0);
    textData[0] = 0xC3;
    b.addSection(".text", kScnMemExecute | kScnMemRead, textData);

    uint32_t relocRva = 0x2000;
    BaseRelocBlock block;
    block.VirtualAddress = 0x1000;
    block.SizeOfBlock = 8 + 4;
    uint16_t absEntry = 0;
    uint16_t padEntry = 0;
    std::vector<uint8_t> relocData(block.SizeOfBlock, 0);
    std::memcpy(relocData.data(), &block, 8);
    std::memcpy(relocData.data() + 8, &absEntry, 2);
    std::memcpy(relocData.data() + 10, &padEntry, 2);
    b.addSection(".reloc", kScnMemRead, relocData);
    b.setDataDir(kDirEntryBaseReloc, relocRva, block.SizeOfBlock);

    auto data = b.build();
    ParsedImage img;
    auto vr = validatePe64(data.data(), data.size(), img);
    MT_CHECK(vr.ok);

    auto mapped = mapFlat(data, img);
    auto relocs = parseRelocations(mapped.data(), img);
    MT_CHECK(relocs.ok);
    MT_CHECK_EQ(relocs.entries.size(), size_t{0});
}

void run_relocation_tests() {
    std::printf("Relocation Tests:\n");
    MT_RUN(tv02_reloc_dir64);
    MT_RUN(tv03_reloc_highlow);
    MT_RUN(tv04_reloc_absolute);
}
