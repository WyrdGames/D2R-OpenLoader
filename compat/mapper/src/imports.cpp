/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ol_mapper/imports.h"
#include <cstring>

namespace ol::mapper {

ImportParseResult parseImports(const uint8_t* imageBase,
                               const ParsedImage& img) {
    ImportParseResult result;

    if (img.opt.NumberOfRvaAndSizes <= kDirEntryImport)
        return result;

    uint32_t impRva  = img.opt.DataDirectories[kDirEntryImport].VirtualAddress;
    uint32_t impSize = img.opt.DataDirectories[kDirEntryImport].Size;
    if (impRva == 0 || impSize == 0)
        return result;

    const auto* desc = reinterpret_cast<const ImportDescriptor*>(imageBase + impRva);

    while (desc->Name != 0) {
        const char* dllName = reinterpret_cast<const char*>(imageBase + desc->Name);

        uint32_t iltRva = (desc->OriginalFirstThunk != 0)
                              ? desc->OriginalFirstThunk
                              : desc->FirstThunk;
        uint32_t iatRva = desc->FirstThunk;

        const auto* ilt = reinterpret_cast<const uint64_t*>(imageBase + iltRva);
        uint32_t slotIndex = 0;

        while (*ilt != 0) {
            ImportEntry entry;
            entry.dllName = dllName;
            entry.iatRva = iatRva + slotIndex * 8;

            if (*ilt & kImportOrdinalFlag64) {
                entry.byOrdinal = true;
                entry.ordinal = static_cast<uint16_t>(*ilt & 0xFFFF);
            } else {
                uint32_t hintNameRva = static_cast<uint32_t>(*ilt);
                const uint8_t* hintName = imageBase + hintNameRva;
                entry.funcName = reinterpret_cast<const char*>(hintName + 2);
            }

            result.entries.push_back(std::move(entry));
            ++ilt;
            ++slotIndex;
        }

        ++desc;
    }

    return result;
}

ImportParseResult parseDelayImports(const uint8_t* imageBase,
                                    const ParsedImage& img) {
    ImportParseResult result;

    if (img.opt.NumberOfRvaAndSizes <= kDirEntryDelayImport)
        return result;

    uint32_t dlRva  = img.opt.DataDirectories[kDirEntryDelayImport].VirtualAddress;
    uint32_t dlSize = img.opt.DataDirectories[kDirEntryDelayImport].Size;
    if (dlRva == 0 || dlSize == 0)
        return result;

    const auto* desc = reinterpret_cast<const DelayLoadDescriptor*>(imageBase + dlRva);

    while (desc->DllNameRVA != 0) {
        bool useRva = (desc->Attributes & 1) != 0;
        (void)useRva;

        const char* dllName = reinterpret_cast<const char*>(imageBase + desc->DllNameRVA);

        uint32_t intRva = desc->ImportNameTableRVA;
        uint32_t iatRva = desc->ImportAddressTableRVA;

        const auto* nameTable = reinterpret_cast<const uint64_t*>(imageBase + intRva);
        uint32_t slotIndex = 0;

        while (*nameTable != 0) {
            ImportEntry entry;
            entry.dllName = dllName;
            entry.iatRva = iatRva + slotIndex * 8;

            if (*nameTable & kImportOrdinalFlag64) {
                entry.byOrdinal = true;
                entry.ordinal = static_cast<uint16_t>(*nameTable & 0xFFFF);
            } else {
                uint32_t hintNameRva = static_cast<uint32_t>(*nameTable);
                const uint8_t* hintName = imageBase + hintNameRva;
                entry.funcName = reinterpret_cast<const char*>(hintName + 2);
            }

            result.entries.push_back(std::move(entry));
            ++nameTable;
            ++slotIndex;
        }

        ++desc;
    }

    return result;
}

} // namespace ol::mapper
