/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ol_mapper/relocations.h"
#include <cstring>

namespace ol::mapper {

RelocParseResult parseRelocations(const uint8_t* imageBase,
                                  const ParsedImage& img) {
    RelocParseResult result;

    if (img.opt.NumberOfRvaAndSizes <= kDirEntryBaseReloc)
        return result;

    uint32_t relocRva  = img.opt.DataDirectories[kDirEntryBaseReloc].VirtualAddress;
    uint32_t relocSize = img.opt.DataDirectories[kDirEntryBaseReloc].Size;
    if (relocRva == 0 || relocSize == 0)
        return result;

    const uint8_t* base = imageBase + relocRva;
    uint32_t offset = 0;

    while (offset + sizeof(BaseRelocBlock) <= relocSize) {
        BaseRelocBlock block;
        std::memcpy(&block, base + offset, sizeof(block));

        if (block.SizeOfBlock < 8) {
            result.ok = false;
            result.diagnostic = "relocation block size < 8";
            return result;
        }

        if (offset + block.SizeOfBlock > relocSize) {
            result.ok = false;
            result.diagnostic = "relocation block extends past directory";
            return result;
        }

        uint32_t entryCount = (block.SizeOfBlock - 8) / 2;
        const uint8_t* entries = base + offset + 8;

        for (uint32_t i = 0; i < entryCount; ++i) {
            uint16_t entry;
            std::memcpy(&entry, entries + i * 2, 2);
            uint16_t type = entry >> 12;
            uint16_t off  = entry & 0x0FFF;

            if (type == kRelocAbsolute)
                continue;

            RelocEntry e;
            e.rva = block.VirtualAddress + off;
            e.type = type;
            result.entries.push_back(e);
        }

        offset += block.SizeOfBlock;
    }

    return result;
}

void applyRelocationInMemory(uint8_t* mapped, uint32_t rva,
                             uint16_t type, int64_t delta) {
    switch (type) {
    case kRelocAbsolute:
        break;
    case kRelocHigh: {
        uint16_t val;
        std::memcpy(&val, mapped + rva, 2);
        val = uint16_t(val + uint16_t(delta >> 16));
        std::memcpy(mapped + rva, &val, 2);
        break;
    }
    case kRelocLow: {
        uint16_t val;
        std::memcpy(&val, mapped + rva, 2);
        val = uint16_t(val + uint16_t(delta & 0xFFFF));
        std::memcpy(mapped + rva, &val, 2);
        break;
    }
    case kRelocHighLow: {
        uint32_t val;
        std::memcpy(&val, mapped + rva, 4);
        val += static_cast<uint32_t>(delta);
        std::memcpy(mapped + rva, &val, 4);
        break;
    }
    case kRelocDir64: {
        uint64_t val;
        std::memcpy(&val, mapped + rva, 8);
        val += static_cast<uint64_t>(delta);
        std::memcpy(mapped + rva, &val, 8);
        break;
    }
    default:
        break;
    }
}

} // namespace ol::mapper
