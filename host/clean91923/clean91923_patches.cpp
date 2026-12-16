#include "clean91923_patches.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace olp::clean91923 {
namespace {

constexpr uint32_t kPageSize = 0x1000u;
constexpr uint32_t kIatRegionStart = 0x1000u;
constexpr uint32_t kThunkRegionStart = 0x1FF0u;
constexpr uint32_t kIatCodeRegionEnd = 0x3000u;

struct SectionSpan {
    uint32_t rva = 0;
    uint32_t size = 0;
    bool found = false;
};

struct ImageSections {
    SectionSpan text;
    SectionSpan rdata;
    SectionSpan data;
    SectionSpan olovl;
};

bool computeDisp32(uintptr_t target, uintptr_t nextInsn, int32_t& outDisp) noexcept {
    if (target >= nextInsn) {
        const uintptr_t delta = target - nextInsn;
        if (delta > static_cast<uintptr_t>(std::numeric_limits<int32_t>::max())) return false;
        outDisp = static_cast<int32_t>(delta);
        return true;
    }
    const uintptr_t delta = nextInsn - target;
    const uintptr_t maxNeg = static_cast<uintptr_t>(std::numeric_limits<int32_t>::max()) + 1u;
    if (delta > maxNeg) return false;
    outDisp = (delta == maxNeg) ? std::numeric_limits<int32_t>::min() : -static_cast<int32_t>(delta);
    return true;
}

bool sectionNameEquals(const BYTE name[IMAGE_SIZEOF_SHORT_NAME], const char* expected) noexcept {
    const size_t len = std::strlen(expected);
    if (len > IMAGE_SIZEOF_SHORT_NAME) return false;
    if (std::memcmp(name, expected, len) != 0) return false;
    return len == IMAGE_SIZEOF_SHORT_NAME || name[len] == 0;
}

bool inSection(const SectionSpan& sec, uint32_t rva, size_t len) noexcept {
    if (!sec.found || len == 0 || rva < sec.rva) return false;
    const uint64_t rel = static_cast<uint64_t>(rva) - static_cast<uint64_t>(sec.rva);
    if (rel > sec.size) return false;
    return static_cast<uint64_t>(len) <= static_cast<uint64_t>(sec.size) - rel;
}

bool validateTablePointers(const PatchTable& table, std::string& err) {
    if (table.thunkSlotCount > 0 && table.thunkSlots == nullptr) {
        err = "patch table thunkSlots is null";
        return false;
    }
    if (table.caveSize > 0 && table.caveBytes == nullptr) {
        err = "patch table caveBytes is null";
        return false;
    }
    if (table.caveRelocCount > 0 && table.caveRelocs == nullptr) {
        err = "patch table caveRelocs is null";
        return false;
    }
    if (table.byteBlobSize > 0 && (table.cleanBytes == nullptr || table.patchBytes == nullptr)) {
        err = "patch table cleanBytes or patchBytes is null";
        return false;
    }
    if (table.bytePatchCount > 0 && table.bytePatches == nullptr) {
        err = "patch table bytePatches is null";
        return false;
    }
    if (table.textRelocCount > 0 && table.textRelocs == nullptr) {
        err = "patch table textRelocs is null";
        return false;
    }
    if (table.ptrSlotPatchCount > 0 && table.ptrSlotPatches == nullptr) {
        err = "patch table ptrSlotPatches is null";
        return false;
    }
    if (table.kernel32OverrideCount > 0 && table.kernel32Overrides == nullptr) {
        err = "patch table kernel32Overrides is null";
        return false;
    }
    return true;
}

bool validateOverlayLayout(const PatchTable& table, std::string& err) {
    if (table.overlaySectionSize == 0 || (table.overlaySectionRva % kPageSize) != 0 ||
        (table.overlaySectionSize % kPageSize) != 0) {
        err = "patch table .olovl section range is not page-aligned";
        return false;
    }
    if (table.expectedExtendedSizeOfImage < table.expectedSizeOfImage ||
        table.overlaySectionRva > table.expectedExtendedSizeOfImage ||
        table.overlaySectionSize > table.expectedExtendedSizeOfImage - table.overlaySectionRva) {
        err = "patch table .olovl section exceeds expectedExtendedSizeOfImage";
        return false;
    }
    const uint32_t overlayEndRva = table.overlaySectionRva + table.overlaySectionSize;
    if ((table.iatBaseRva % kPageSize) != 0 || (table.auxDataBaseRva % kPageSize) != 0 ||
        (table.caveBaseRva % kPageSize) != 0) {
        err = "patch table IAT/aux-data/cave base RVAs must be page-aligned";
        return false;
    }
    if (table.iatBaseRva < table.overlaySectionRva || table.iatBaseRva > overlayEndRva ||
        table.auxDataBaseRva < table.iatBaseRva ||
        (table.auxDataBaseRva - table.iatBaseRva) < kIatCodeRegionEnd ||
        table.caveBaseRva < table.auxDataBaseRva || table.caveBaseRva >= overlayEndRva) {
        err = "patch table IAT/aux-data/cave subregions out of order or bounds";
        return false;
    }
    if (table.caveSize > static_cast<size_t>(overlayEndRva - table.caveBaseRva)) {
        err = "patch table caveSize exceeds .olovl cave subregion";
        return false;
    }
    return true;
}

bool parseImageSections(const uint8_t* imageBase, size_t imageSize, const PatchTable& table,
                        ImageSections& out, std::string& err) {
    out = {};
    if (imageBase == nullptr || imageSize < sizeof(IMAGE_DOS_HEADER)) {
        err = "invalid image base or image size smaller than DOS header";
        return false;
    }
    IMAGE_DOS_HEADER dos{};
    std::memcpy(&dos, imageBase, sizeof(dos));
    if (dos.e_magic != IMAGE_DOS_SIGNATURE) {
        err = "invalid PE DOS signature";
        return false;
    }
    if (dos.e_lfanew < 0) {
        err = "negative PE e_lfanew";
        return false;
    }
    const size_t ntOffset = static_cast<size_t>(dos.e_lfanew);
    if (ntOffset > imageSize || imageSize - ntOffset < sizeof(IMAGE_NT_HEADERS64)) {
        err = "PE NT headers extend beyond image size";
        return false;
    }
    IMAGE_NT_HEADERS64 nt{};
    std::memcpy(&nt, imageBase + ntOffset, sizeof(nt));
    if (nt.Signature != IMAGE_NT_SIGNATURE) {
        err = "invalid PE NT signature";
        return false;
    }
    if (nt.FileHeader.SizeOfOptionalHeader < sizeof(IMAGE_OPTIONAL_HEADER64)) {
        err = "PE OptionalHeader too small for PE32+";
        return false;
    }
    if (nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        err = "PE image is not PE32+ (Magic != 0x20B)";
        return false;
    }
    if (nt.FileHeader.TimeDateStamp != table.expectedTimeDateStamp) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "PE TimeDateStamp mismatch: expected 0x%08x, actual 0x%08x",
                      table.expectedTimeDateStamp, static_cast<unsigned>(nt.FileHeader.TimeDateStamp));
        err = buf;
        return false;
    }
    if (nt.OptionalHeader.SizeOfImage != table.expectedExtendedSizeOfImage) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "PE SizeOfImage mismatch: expected 0x%08x, actual 0x%08x",
                      table.expectedExtendedSizeOfImage, static_cast<unsigned>(nt.OptionalHeader.SizeOfImage));
        err = buf;
        return false;
    }
    if (imageSize < table.expectedExtendedSizeOfImage) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "mapped imageSize (0x%zx) < expectedExtendedSizeOfImage (0x%08x)",
                      imageSize, table.expectedExtendedSizeOfImage);
        err = buf;
        return false;
    }

    const size_t secTableOffset =
        ntOffset + offsetof(IMAGE_NT_HEADERS64, OptionalHeader) + nt.FileHeader.SizeOfOptionalHeader;
    const size_t secCount = nt.FileHeader.NumberOfSections;
    if (secTableOffset > imageSize ||
        secCount > (imageSize - secTableOffset) / sizeof(IMAGE_SECTION_HEADER)) {
        err = "PE section header table extends beyond image size";
        return false;
    }

    for (size_t i = 0; i < secCount; ++i) {
        IMAGE_SECTION_HEADER sec{};
        std::memcpy(&sec, imageBase + secTableOffset + i * sizeof(IMAGE_SECTION_HEADER), sizeof(sec));
        const uint32_t span = sec.Misc.VirtualSize != 0 ? sec.Misc.VirtualSize : sec.SizeOfRawData;
        auto assignSection = [&](SectionSpan& dst, const char* name) -> bool {
            if (dst.found) {
                err = std::string("duplicate PE section ") + name;
                return false;
            }
            if (sec.VirtualAddress >= table.expectedExtendedSizeOfImage ||
                span == 0 || span > table.expectedExtendedSizeOfImage - sec.VirtualAddress) {
                err = std::string("PE section ") + name + " has out-of-bounds span";
                return false;
            }
            dst.rva = sec.VirtualAddress;
            dst.size = span;
            dst.found = true;
            return true;
        };
        if (sectionNameEquals(sec.Name, ".text")) {
            if (!assignSection(out.text, ".text")) return false;
        } else if (sectionNameEquals(sec.Name, ".rdata")) {
            if (!assignSection(out.rdata, ".rdata")) return false;
        } else if (sectionNameEquals(sec.Name, ".data")) {
            if (!assignSection(out.data, ".data")) return false;
        } else if (sectionNameEquals(sec.Name, ".olovl")) {
            if (!assignSection(out.olovl, ".olovl")) return false;
            if (sec.VirtualAddress != table.overlaySectionRva ||
                sec.Misc.VirtualSize < table.overlaySectionSize) {
                char buf[160];
                std::snprintf(buf, sizeof(buf),
                              "PE section .olovl mismatch: expected RVA 0x%08x size >= 0x%x, actual 0x%08x size 0x%x",
                              table.overlaySectionRva, table.overlaySectionSize,
                              static_cast<unsigned>(sec.VirtualAddress),
                              static_cast<unsigned>(sec.Misc.VirtualSize));
                err = buf;
                return false;
            }
        }
    }

    if (!out.text.found || !out.rdata.found || !out.data.found || !out.olovl.found) {
        err = "missing required PE section (.text, .rdata, .data, or .olovl)";
        return false;
    }
    return true;
}

bool verifyOlovlZeroed(const uint8_t* imageBase, const PatchTable& table, std::string& err) {
    const uint8_t* p = imageBase + table.overlaySectionRva;
    for (uint32_t i = 0; i < table.overlaySectionSize; ++i) {
        if (p[i] != 0) {
            char buf[128];
            std::snprintf(buf, sizeof(buf), ".olovl is not zero-initialized at RVA 0x%08x (byte 0x%02x)",
                          table.overlaySectionRva + i, static_cast<unsigned>(p[i]));
            err = buf;
            return false;
        }
    }
    return true;
}

bool computeRelocValue(uintptr_t baseAddr, const PatchTable& table, const RelocEntry& r,
                       uint32_t& outRaw4, std::string& err) {
    const auto kind = static_cast<RelocKind>(r.kind);
    switch (kind) {
        case RelocKind::Rip32ToCompatIat: {
            int32_t disp = 0;
            const uintptr_t target =
                baseAddr + table.iatBaseRva + table.thunkSlots[r.targetIndex].iatOffset;
            if (!computeDisp32(target, baseAddr + r.nextInsnRva, disp)) {
                err = "Rip32ToCompatIat displacement out of int32 range";
                return false;
            }
            std::memcpy(&outRaw4, &disp, sizeof(outRaw4));
            return true;
        }
        case RelocKind::Rip32ToThunk: {
            int32_t disp = 0;
            const uintptr_t target =
                baseAddr + table.iatBaseRva + table.thunkSlots[r.targetIndex].thunkOffset;
            if (!computeDisp32(target, baseAddr + r.nextInsnRva, disp)) {
                err = "Rip32ToThunk displacement out of int32 range";
                return false;
            }
            std::memcpy(&outRaw4, &disp, sizeof(outRaw4));
            return true;
        }
        case RelocKind::Rip32ToCave: {
            int32_t disp = 0;
            const uintptr_t target = baseAddr + table.caveBaseRva + r.targetIndex;
            if (!computeDisp32(target, baseAddr + r.nextInsnRva, disp)) {
                err = "Rip32ToCave displacement out of int32 range";
                return false;
            }
            std::memcpy(&outRaw4, &disp, sizeof(outRaw4));
            return true;
        }
        case RelocKind::ImageRel32ToCave: {
            if (r.targetIndex > table.expectedExtendedSizeOfImage - table.caveBaseRva) {
                err = "ImageRel32ToCave exceeds extended image bounds";
                return false;
            }
            outRaw4 = table.caveBaseRva + r.targetIndex;
            return true;
        }
    }
    err = "unknown RelocKind";
    return false;
}

bool verifyReadOnly(const uint8_t* imageBase, size_t imageSize, const ImageSections& sections,
                    const PatchTable& table, std::string& err) {
    const uintptr_t baseAddr = reinterpret_cast<uintptr_t>(imageBase);

    for (size_t i = 0; i < table.thunkSlotCount; ++i) {
        const ThunkSlotMeta& slot = table.thunkSlots[i];
        if (slot.iatOffset < kIatRegionStart ||
            slot.iatOffset > kIatCodeRegionEnd - sizeof(uint64_t) ||
            (slot.iatOffset % 8u) != 0) {
            char buf[128];
            std::snprintf(buf, sizeof(buf),
                          "thunkSlot[%zu] (ord %u) IAT offset 0x%04x out of [0x1000, 0x3000) or unaligned",
                          i, static_cast<unsigned>(slot.ordinal), static_cast<unsigned>(slot.iatOffset));
            err = buf;
            return false;
        }
        if (slot.thunkOffset != kNoThunk) {
            if (slot.thunkOffset < kIatRegionStart ||
                slot.thunkOffset > kIatCodeRegionEnd - 6u) {
                char buf[128];
                std::snprintf(buf, sizeof(buf),
                              "thunkSlot[%zu] (ord %u) thunk offset 0x%04x out of [0x1000, 0x2ffa]",
                              i, static_cast<unsigned>(slot.ordinal),
                              static_cast<unsigned>(slot.thunkOffset));
                err = buf;
                return false;
            }
            int32_t disp = 0;
            const uintptr_t slotAddr = baseAddr + table.iatBaseRva + slot.iatOffset;
            const uintptr_t nextInsn = baseAddr + table.iatBaseRva + slot.thunkOffset + 6u;
            if (!computeDisp32(slotAddr, nextInsn, disp)) {
                err = "thunk displacement out of int32 range";
                return false;
            }
        }
    }

    for (size_t i = 0; i < table.bytePatchCount; ++i) {
        const BytePatchEntry& e = table.bytePatches[i];
        if (e.sectionKind > 1) {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "bytePatch[%zu] RVA 0x%08x has invalid sectionKind %u",
                          i, e.rva, static_cast<unsigned>(e.sectionKind));
            err = buf;
            return false;
        }
        const SectionSpan& sec = (e.sectionKind == 0) ? sections.text : sections.data;
        if (!inSection(sec, e.rva, e.length)) {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "bytePatch[%zu] RVA 0x%08x len %u outside target section",
                          i, e.rva, static_cast<unsigned>(e.length));
            err = buf;
            return false;
        }
        if (static_cast<size_t>(e.blobOffset) > table.byteBlobSize ||
            static_cast<size_t>(e.length) > table.byteBlobSize - static_cast<size_t>(e.blobOffset)) {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "bytePatch[%zu] RVA 0x%08x blob range exceeds byteBlobSize",
                          i, e.rva);
            err = buf;
            return false;
        }
        if (static_cast<size_t>(e.relocStart) > table.textRelocCount ||
            static_cast<size_t>(e.relocCount) > table.textRelocCount - static_cast<size_t>(e.relocStart)) {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "bytePatch[%zu] RVA 0x%08x reloc range exceeds textRelocCount",
                          i, e.rva);
            err = buf;
            return false;
        }

        for (size_t j = 0; j < e.relocCount; ++j) {
            const size_t relIdx = static_cast<size_t>(e.relocStart) + j;
            const RelocEntry& r = table.textRelocs[relIdx];
            if (static_cast<size_t>(r.offsetInPatch) + 4 > e.length) {
                char buf[128];
                std::snprintf(buf, sizeof(buf), "reloc[%zu] offset %u + 4 exceeds patch length %u",
                              relIdx, static_cast<unsigned>(r.offsetInPatch), static_cast<unsigned>(e.length));
                err = buf;
                return false;
            }
            const auto kind = static_cast<RelocKind>(r.kind);
            if (kind == RelocKind::Rip32ToCompatIat || kind == RelocKind::Rip32ToThunk) {
                if (r.targetIndex >= table.thunkSlotCount || r.nextInsnRva > table.expectedExtendedSizeOfImage) {
                    char buf[128];
                    std::snprintf(buf, sizeof(buf), "reloc[%zu] targetIndex %u or nextInsnRva 0x%08x out of range",
                                  relIdx, r.targetIndex, r.nextInsnRva);
                    err = buf;
                    return false;
                }
                if (kind == RelocKind::Rip32ToThunk &&
                    table.thunkSlots[r.targetIndex].thunkOffset == kNoThunk) {
                    char buf[128];
                    std::snprintf(buf, sizeof(buf), "reloc[%zu] targets thunkSlot[%u] with kNoThunk",
                                  relIdx, r.targetIndex);
                    err = buf;
                    return false;
                }
            } else if (kind == RelocKind::Rip32ToCave) {
                if (r.targetIndex >= table.caveSize || r.nextInsnRva > table.expectedExtendedSizeOfImage) {
                    char buf[128];
                    std::snprintf(buf, sizeof(buf), "reloc[%zu] cave offset %u or nextInsnRva 0x%08x out of range",
                                  relIdx, r.targetIndex, r.nextInsnRva);
                    err = buf;
                    return false;
                }
            } else if (kind == RelocKind::ImageRel32ToCave) {
                if (r.targetIndex >= table.caveSize) {
                    char buf[128];
                    std::snprintf(buf, sizeof(buf), "reloc[%zu] cave offset %u out of range",
                                  relIdx, r.targetIndex);
                    err = buf;
                    return false;
                }
            } else {
                char buf[96];
                std::snprintf(buf, sizeof(buf), "reloc[%zu] unknown kind %u",
                              relIdx, static_cast<unsigned>(r.kind));
                err = buf;
                return false;
            }
            uint32_t raw4 = 0;
            if (!computeRelocValue(baseAddr, table, r, raw4, err)) {
                return false;
            }
        }

        const uint8_t* actual = imageBase + e.rva;
        const uint8_t* expected = table.cleanBytes + e.blobOffset;
        if (std::memcmp(actual, expected, e.length) != 0) {
            size_t diffOff = 0;
            while (diffOff < e.length && actual[diffOff] == expected[diffOff]) ++diffOff;
            char buf[160];
            std::snprintf(buf, sizeof(buf),
                          "clean bytes mismatch at bytePatch[%zu] RVA 0x%08x (diff +0x%zx): expected 0x%02x, actual 0x%02x",
                          i, e.rva, diffOff, static_cast<unsigned>(expected[diffOff]),
                          static_cast<unsigned>(actual[diffOff]));
            err = buf;
            return false;
        }
    }

    for (size_t i = 0; i < table.caveRelocCount; ++i) {
        const CaveReloc& cr = table.caveRelocs[i];
        if (static_cast<size_t>(cr.dispOffset) + 4 > table.caveSize ||
            static_cast<size_t>(cr.nextInsnOffset) > table.caveSize) {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "caveReloc[%zu] offset out of caveSize", i);
            err = buf;
            return false;
        }
        if (cr.targetImageRva >= imageSize || cr.targetImageRva >= table.expectedExtendedSizeOfImage) {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "caveReloc[%zu] targetImageRva 0x%08x out of image bounds",
                          i, cr.targetImageRva);
            err = buf;
            return false;
        }
        int32_t disp = 0;
        if (!computeDisp32(baseAddr + cr.targetImageRva,
                           baseAddr + table.caveBaseRva + cr.nextInsnOffset, disp)) {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "caveReloc[%zu] displacement out of int32 range", i);
            err = buf;
            return false;
        }
    }

    for (size_t i = 0; i < table.ptrSlotPatchCount; ++i) {
        const PtrSlotPatch& p = table.ptrSlotPatches[i];
        if (p.sectionKind > 1) {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "ptrSlotPatch[%zu] RVA 0x%08x has invalid sectionKind %u",
                          i, p.slotRva, static_cast<unsigned>(p.sectionKind));
            err = buf;
            return false;
        }
        if ((p.slotRva % 8u) != 0) {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "ptrSlotPatch[%zu] RVA 0x%08x is not 8-byte aligned", i, p.slotRva);
            err = buf;
            return false;
        }
        const SectionSpan& sec = (p.sectionKind == 0) ? sections.rdata : sections.data;
        if (!inSection(sec, p.slotRva, sizeof(uint64_t))) {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "ptrSlotPatch[%zu] RVA 0x%08x outside target section", i, p.slotRva);
            err = buf;
            return false;
        }
        if (p.slotIndex >= table.thunkSlotCount) {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "ptrSlotPatch[%zu] slotIndex %u >= thunkSlotCount %zu",
                          i, static_cast<unsigned>(p.slotIndex), table.thunkSlotCount);
            err = buf;
            return false;
        }
        if (table.thunkSlots[p.slotIndex].thunkOffset == kNoThunk) {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "ptrSlotPatch[%zu] RVA 0x%08x references thunkSlot[%u] with kNoThunk",
                          i, p.slotRva, static_cast<unsigned>(p.slotIndex));
            err = buf;
            return false;
        }
        uint64_t actual = 0;
        std::memcpy(&actual, imageBase + p.slotRva, sizeof(actual));
        const uint64_t expected =
            (p.expectedOrigRva == 0) ? 0ULL : (static_cast<uint64_t>(baseAddr) + p.expectedOrigRva);
        if (actual != expected) {
            char buf[160];
            std::snprintf(buf, sizeof(buf),
                          "ptrSlotPatch[%zu] RVA 0x%08x mismatch: expected 0x%016llx, actual 0x%016llx",
                          i, p.slotRva, static_cast<unsigned long long>(expected),
                          static_cast<unsigned long long>(actual));
            err = buf;
            return false;
        }
    }

    for (size_t i = 0; i < table.kernel32OverrideCount; ++i) {
        const Kernel32IatOverride& k = table.kernel32Overrides[i];
        if ((k.iatRva % 8u) != 0) {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "kernel32Override[%zu] RVA 0x%08x is not 8-byte aligned", i, k.iatRva);
            err = buf;
            return false;
        }
        if (!inSection(sections.rdata, k.iatRva, sizeof(uint64_t))) {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "kernel32Override[%zu] RVA 0x%08x outside .rdata", i, k.iatRva);
            err = buf;
            return false;
        }
        uint64_t actual = 0;
        std::memcpy(&actual, imageBase + k.iatRva, sizeof(actual));
        if (actual == 0) {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "kernel32Override[%zu] (%s) RVA 0x%08x is NULL",
                          i, k.exportName ? k.exportName : "<null>", k.iatRva);
            err = buf;
            return false;
        }
    }

    return true;
}

void writeCleanTextPatches(uint8_t* imageBase, const PatchTable& table) noexcept {
    for (size_t i = 0; i < table.bytePatchCount; ++i) {
        const BytePatchEntry& e = table.bytePatches[i];
        if (e.sectionKind == 0) {
            std::memcpy(imageBase + e.rva, table.cleanBytes + e.blobOffset, e.length);
        }
    }
}

void writeCleanRdataPatches(uint8_t* imageBase, const PatchTable& table,
                            const uint64_t* savedK32, size_t savedK32Count) noexcept {
    const uint64_t baseAddr = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(imageBase));
    for (size_t i = 0; i < table.ptrSlotPatchCount; ++i) {
        const PtrSlotPatch& p = table.ptrSlotPatches[i];
        if (p.sectionKind == 0) {
            const uint64_t orig = (p.expectedOrigRva == 0) ? 0ULL : (baseAddr + p.expectedOrigRva);
            std::memcpy(imageBase + p.slotRva, &orig, sizeof(orig));
        }
    }
    const size_t count = std::min(savedK32Count, table.kernel32OverrideCount);
    for (size_t i = 0; i < count; ++i) {
        std::memcpy(imageBase + table.kernel32Overrides[i].iatRva, &savedK32[i], sizeof(uint64_t));
    }
}

void rollbackTextSection(uint8_t* imageBase, const SectionSpan& textSec, const PatchTable& table,
                         DWORD restoreProt, bool alreadyWritable) noexcept {
    DWORD oldProt = 0;
    bool writable = alreadyWritable;
    if (!writable) {
        writable = VirtualProtect(imageBase + textSec.rva, textSec.size, PAGE_EXECUTE_READWRITE, &oldProt) != 0;
    }
    if (writable) {
        writeCleanTextPatches(imageBase, table);
        DWORD tmp = 0;
        VirtualProtect(imageBase + textSec.rva, textSec.size, restoreProt, &tmp);
        FlushInstructionCache(GetCurrentProcess(), imageBase + textSec.rva, textSec.size);
    }
}

bool clearOlovlSection(uint8_t* imageBase, const PatchTable& table) noexcept {
    uint8_t* olovlBase = imageBase + table.overlaySectionRva;
    DWORD oldProt = 0;
    if (VirtualProtect(olovlBase, table.overlaySectionSize, PAGE_READWRITE, &oldProt) == 0) {
        return false;
    }
    std::memset(olovlBase, 0, table.overlaySectionSize);
    DWORD tmpProt = 0;
    const bool ok = VirtualProtect(olovlBase, table.overlaySectionSize, PAGE_READONLY, &tmpProt) != 0;
    FlushInstructionCache(GetCurrentProcess(), olovlBase, table.overlaySectionSize);
    return ok;
}

void* resolveOrdinalFromModule(void* ctx, uint16_t ordinal) {
    FARPROC proc = GetProcAddress(static_cast<HMODULE>(ctx), MAKEINTRESOURCEA(ordinal));
    return reinterpret_cast<void*>(proc);
}

void* resolveNameFromModule(void* ctx, const char* name) {
    FARPROC proc = GetProcAddress(static_cast<HMODULE>(ctx), name);
    return reinterpret_cast<void*>(proc);
}

}  // namespace

bool preparePatches(uint8_t* imageBase, size_t imageSize, void* compatModule,
                    const PatchTable& table, AppliedState& state, std::string& err) {
    if (compatModule == nullptr) {
        err = "preparePatches: compatModule is null";
        return false;
    }
    return preparePatchesWithResolver(imageBase, imageSize, compatModule,
                                      &resolveOrdinalFromModule, &resolveNameFromModule,
                                      table, state, err);
}

bool preparePatchesWithResolver(uint8_t* imageBase, size_t imageSize,
                                void* resolverCtx, OrdinalResolverFn resolveOrdinal, NameResolverFn resolveName,
                                const PatchTable& table, AppliedState& state, std::string& err) {
    err.clear();
    if (state.applied) {
        err = "preparePatches: patches are already applied";
        return false;
    }
    state = {};

    if (table.excludedSiteCount != 0) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "preparePatches: table has non-zero excludedSiteCount (%u)",
                      table.excludedSiteCount);
        err = buf;
        return false;
    }
    if (resolveOrdinal == nullptr || resolveName == nullptr) {
        err = "preparePatches: null resolver function";
        return false;
    }
    if (table.kernel32OverrideCount > std::size(state.resolvedKernel32Exports) ||
        table.kernel32OverrideCount > std::size(state.savedKernel32Iat)) {
        err = "preparePatches: kernel32OverrideCount exceeds AppliedState capacity";
        return false;
    }
    if (!validateTablePointers(table, err) || !validateOverlayLayout(table, err)) {
        return false;
    }

    ImageSections sections{};
    if (!parseImageSections(imageBase, imageSize, table, sections, err)) {
        return false;
    }
    if (!verifyOlovlZeroed(imageBase, table, err)) {
        return false;
    }

    std::vector<uint64_t> resolvedCompat(table.thunkSlotCount, 0);
    for (size_t i = 0; i < table.thunkSlotCount; ++i) {
        const uint16_t ord = table.thunkSlots[i].ordinal;
        void* fn = resolveOrdinal(resolverCtx, ord);
        if (fn == nullptr) {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "preparePatches: failed to resolve compat ordinal %u (index %zu)",
                          static_cast<unsigned>(ord), i);
            err = buf;
            return false;
        }
        resolvedCompat[i] = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(fn));
    }

    std::array<uint64_t, std::size(state.resolvedKernel32Exports)> resolvedK32{};
    for (size_t i = 0; i < table.kernel32OverrideCount; ++i) {
        const Kernel32IatOverride& k = table.kernel32Overrides[i];
        if (k.exportName == nullptr) {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "preparePatches: kernel32Override[%zu] has null exportName", i);
            err = buf;
            return false;
        }
        void* fn = resolveName(resolverCtx, k.exportName);
        if (fn == nullptr) {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "preparePatches: failed to resolve kernel32 override '%s' (RVA 0x%08x)",
                          k.exportName, k.iatRva);
            err = buf;
            return false;
        }
        resolvedK32[i] = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(fn));
    }

    if (!verifyReadOnly(imageBase, imageSize, sections, table, err)) {
        return false;
    }

    state.imageBase = imageBase;
    state.imageSize = imageSize;
    state.resolvedCompatExports = std::move(resolvedCompat);
    for (size_t i = 0; i < table.kernel32OverrideCount; ++i) {
        state.resolvedKernel32Exports[i] = resolvedK32[i];
    }
    state.prepared = true;
    state.applied = false;
    return true;
}

bool commitPatches(const PatchTable& table, AppliedState& state, ApplyStats& stats, std::string& err) {
    err.clear();
    stats = {};

    if (!state.prepared || state.applied || state.imageBase == nullptr) {
        err = "commitPatches: state must be prepared and not yet applied";
        return false;
    }
    if (table.excludedSiteCount != 0) {
        err = "commitPatches: table has non-zero excludedSiteCount";
        return false;
    }
    if (state.resolvedCompatExports.size() != table.thunkSlotCount ||
        table.kernel32OverrideCount > std::size(state.resolvedKernel32Exports)) {
        err = "commitPatches: prepared state does not match patch table";
        return false;
    }
    if (!validateTablePointers(table, err) || !validateOverlayLayout(table, err)) {
        return false;
    }

    uint8_t* imageBase = state.imageBase;
    const uintptr_t baseAddr = reinterpret_cast<uintptr_t>(imageBase);

    ImageSections sections{};
    if (!parseImageSections(imageBase, state.imageSize, table, sections, err)) {
        return false;
    }

    // Populate in-image .olovl (gap/header/aux-data zeroed, overlay IAT + 6-byte thunks, relocated cave).
    uint8_t* olovlBase = imageBase + table.overlaySectionRva;
    DWORD oldOlovlProt = 0;
    if (VirtualProtect(olovlBase, table.overlaySectionSize, PAGE_READWRITE, &oldOlovlProt) == 0) {
        err = "commitPatches: VirtualProtect(.olovl, RW) failed";
        return false;
    }

    std::memset(olovlBase, 0, table.overlaySectionSize);

    uint8_t* iatBase = imageBase + table.iatBaseRva;
    const uint32_t thunkFillStart = table.iatBaseRva + kThunkRegionStart;
    if (table.auxDataBaseRva > thunkFillStart) {
        std::memset(imageBase + thunkFillStart, 0xCC, table.auxDataBaseRva - thunkFillStart);
    }

    for (size_t i = 0; i < table.thunkSlotCount; ++i) {
        const ThunkSlotMeta& slot = table.thunkSlots[i];
        const uint64_t targetAddr = state.resolvedCompatExports[i];
        std::memcpy(iatBase + slot.iatOffset, &targetAddr, sizeof(targetAddr));
        if (slot.thunkOffset != kNoThunk) {
            const int32_t disp =
                static_cast<int32_t>(slot.iatOffset) -
                static_cast<int32_t>(static_cast<uint32_t>(slot.thunkOffset) + 6u);
            uint8_t* thunk = iatBase + slot.thunkOffset;
            thunk[0] = 0xFF;
            thunk[1] = 0x25;
            std::memcpy(thunk + 2, &disp, sizeof(disp));
            ++stats.thunksEmitted;
        }
    }

    uint8_t* caveBase = imageBase + table.caveBaseRva;
    const uint32_t overlayEndRva = table.overlaySectionRva + table.overlaySectionSize;
    const size_t caveSpan = static_cast<size_t>(overlayEndRva - table.caveBaseRva);
    std::memset(caveBase, 0xCC, caveSpan);
    if (table.caveSize > 0) {
        std::memcpy(caveBase, table.caveBytes, table.caveSize);
    }
    for (size_t i = 0; i < table.caveRelocCount; ++i) {
        const CaveReloc& cr = table.caveRelocs[i];
        int32_t disp = 0;
        computeDisp32(baseAddr + cr.targetImageRva,
                      reinterpret_cast<uintptr_t>(caveBase + cr.nextInsnOffset), disp);
        std::memcpy(caveBase + cr.dispOffset, &disp, sizeof(disp));
    }

    DWORD tmpProt = 0;
    const bool gapOk = (table.iatBaseRva == table.overlaySectionRva) ||
                       (VirtualProtect(olovlBase, table.iatBaseRva - table.overlaySectionRva,
                                       PAGE_NOACCESS, &tmpProt) != 0);
    const bool iatHdrOk = VirtualProtect(iatBase, kPageSize, PAGE_READONLY, &tmpProt) != 0;
    const uint32_t iatExecSize = table.auxDataBaseRva - (table.iatBaseRva + kPageSize);
    const bool iatExecOk =
        VirtualProtect(iatBase + kPageSize, iatExecSize, PAGE_EXECUTE_READ, &tmpProt) != 0;
    const bool auxDataOk = (table.caveBaseRva == table.auxDataBaseRva) ||
                           (VirtualProtect(imageBase + table.auxDataBaseRva,
                                           table.caveBaseRva - table.auxDataBaseRva,
                                           PAGE_READONLY, &tmpProt) != 0);
    const bool caveOk = VirtualProtect(caveBase, caveSpan, PAGE_EXECUTE_READ, &tmpProt) != 0;
    if (!gapOk || !iatHdrOk || !iatExecOk || !auxDataOk || !caveOk) {
        clearOlovlSection(imageBase, table);
        err = "commitPatches: VirtualProtect failed while locking .olovl sub-pages";
        stats = {};
        state.prepared = false;
        return false;
    }
    FlushInstructionCache(GetCurrentProcess(), iatBase + kPageSize, iatExecSize);
    FlushInstructionCache(GetCurrentProcess(), caveBase, caveSpan);

    bool hasTextPatches = false;
    for (size_t i = 0; i < table.bytePatchCount; ++i) {
        if (table.bytePatches[i].sectionKind == 0) {
            hasTextPatches = true;
            break;
        }
    }
    bool hasRdataWrites = table.kernel32OverrideCount > 0;
    if (!hasRdataWrites) {
        for (size_t i = 0; i < table.ptrSlotPatchCount; ++i) {
            if (table.ptrSlotPatches[i].sectionKind == 0) {
                hasRdataWrites = true;
                break;
            }
        }
    }

    auto applyEntryRelocs = [&](uint8_t* dst, const BytePatchEntry& e) {
        for (size_t j = 0; j < e.relocCount; ++j) {
            const RelocEntry& r = table.textRelocs[static_cast<size_t>(e.relocStart) + j];
            uint32_t raw4 = 0;
            std::string unusedErr;
            computeRelocValue(baseAddr, table, r, raw4, unusedErr);
            std::memcpy(dst + r.offsetInPatch, &raw4, sizeof(raw4));
            ++stats.textRelocsApplied;
        }
    };

    DWORD oldTextProt = PAGE_EXECUTE_READ;
    bool textWritten = false;
    if (hasTextPatches) {
        if (VirtualProtect(imageBase + sections.text.rva, sections.text.size,
                           PAGE_EXECUTE_READWRITE, &oldTextProt) == 0) {
            clearOlovlSection(imageBase, table);
            err = "commitPatches: VirtualProtect(.text, RWX) failed";
            stats = {};
            state.prepared = false;
            return false;
        }
        for (size_t i = 0; i < table.bytePatchCount; ++i) {
            const BytePatchEntry& e = table.bytePatches[i];
            if (e.sectionKind == 0) {
                uint8_t* dst = imageBase + e.rva;
                std::memcpy(dst, table.patchBytes + e.blobOffset, e.length);
                applyEntryRelocs(dst, e);
                ++stats.textPatchesApplied;
            }
        }
        if (VirtualProtect(imageBase + sections.text.rva, sections.text.size, oldTextProt, &tmpProt) == 0) {
            rollbackTextSection(imageBase, sections.text, table, oldTextProt, true);
            clearOlovlSection(imageBase, table);
            err = "commitPatches: VirtualProtect(.text, restore) failed";
            stats = {};
            state.prepared = false;
            return false;
        }
        FlushInstructionCache(GetCurrentProcess(), imageBase + sections.text.rva, sections.text.size);
        textWritten = true;
    }

    std::array<uint64_t, std::size(state.savedKernel32Iat)> localSavedK32{};
    if (hasRdataWrites) {
        DWORD oldRdataProt = PAGE_READONLY;
        if (VirtualProtect(imageBase + sections.rdata.rva, sections.rdata.size,
                           PAGE_READWRITE, &oldRdataProt) == 0) {
            if (textWritten) {
                rollbackTextSection(imageBase, sections.text, table, oldTextProt, false);
            }
            clearOlovlSection(imageBase, table);
            err = "commitPatches: VirtualProtect(.rdata, RW) failed";
            stats = {};
            state.prepared = false;
            return false;
        }
        for (size_t i = 0; i < table.ptrSlotPatchCount; ++i) {
            const PtrSlotPatch& p = table.ptrSlotPatches[i];
            if (p.sectionKind == 0) {
                const ThunkSlotMeta& slot = table.thunkSlots[p.slotIndex];
                const uint64_t val =
                    static_cast<uint64_t>(baseAddr) + table.iatBaseRva + slot.thunkOffset;
                std::memcpy(imageBase + p.slotRva, &val, sizeof(val));
                ++stats.rdataPtrSlotsWritten;
            }
        }
        for (size_t i = 0; i < table.kernel32OverrideCount; ++i) {
            const Kernel32IatOverride& k = table.kernel32Overrides[i];
            std::memcpy(&localSavedK32[i], imageBase + k.iatRva, sizeof(uint64_t));
            std::memcpy(imageBase + k.iatRva, &state.resolvedKernel32Exports[i], sizeof(uint64_t));
            ++stats.kernel32IatOverrides;
        }
        if (VirtualProtect(imageBase + sections.rdata.rva, sections.rdata.size, oldRdataProt, &tmpProt) == 0) {
            writeCleanRdataPatches(imageBase, table, localSavedK32.data(), table.kernel32OverrideCount);
            VirtualProtect(imageBase + sections.rdata.rva, sections.rdata.size, oldRdataProt, &tmpProt);
            if (textWritten) {
                rollbackTextSection(imageBase, sections.text, table, oldTextProt, false);
            }
            clearOlovlSection(imageBase, table);
            err = "commitPatches: VirtualProtect(.rdata, restore) failed";
            stats = {};
            state.prepared = false;
            return false;
        }
    }

    for (size_t i = 0; i < table.bytePatchCount; ++i) {
        const BytePatchEntry& e = table.bytePatches[i];
        if (e.sectionKind == 1) {
            uint8_t* dst = imageBase + e.rva;
            std::memcpy(dst, table.patchBytes + e.blobOffset, e.length);
            applyEntryRelocs(dst, e);
            ++stats.dataBytePatchesApplied;
        }
    }
    for (size_t i = 0; i < table.ptrSlotPatchCount; ++i) {
        const PtrSlotPatch& p = table.ptrSlotPatches[i];
        if (p.sectionKind == 1) {
            const ThunkSlotMeta& slot = table.thunkSlots[p.slotIndex];
            const uint64_t val =
                static_cast<uint64_t>(baseAddr) + table.iatBaseRva + slot.thunkOffset;
            std::memcpy(imageBase + p.slotRva, &val, sizeof(val));
            ++stats.dataPtrSlotsWritten;
        }
    }

    std::memset(state.savedKernel32Iat, 0, sizeof(state.savedKernel32Iat));
    for (size_t i = 0; i < table.kernel32OverrideCount; ++i) {
        state.savedKernel32Iat[i] = localSavedK32[i];
    }
    state.savedKernel32Count = static_cast<uint32_t>(table.kernel32OverrideCount);
    state.applied = true;

    stats.compatExportsResolved = static_cast<uint32_t>(table.thunkSlotCount);
    stats.caveRelocsApplied = static_cast<uint32_t>(table.caveRelocCount);
    return true;
}

bool applyPatches(uint8_t* imageBase, size_t imageSize, void* compatModule,
                  const PatchTable& table, AppliedState& state, ApplyStats& stats, std::string& err) {
    stats = {};
    if (!preparePatches(imageBase, imageSize, compatModule, table, state, err)) {
        return false;
    }
    return commitPatches(table, state, stats, err);
}

bool applyPatchesWithResolver(uint8_t* imageBase, size_t imageSize,
                              void* resolverCtx, OrdinalResolverFn resolveOrdinal, NameResolverFn resolveName,
                              const PatchTable& table, AppliedState& state, ApplyStats& stats, std::string& err) {
    stats = {};
    if (!preparePatchesWithResolver(imageBase, imageSize, resolverCtx, resolveOrdinal, resolveName,
                                    table, state, err)) {
        return false;
    }
    return commitPatches(table, state, stats, err);
}

bool unapplyPatches(const PatchTable& table, AppliedState& state, std::string& err) noexcept {
    try {
        err.clear();
        if (!state.applied || state.imageBase == nullptr) {
            err = "unapplyPatches: patches are not applied";
            return false;
        }
        if (state.savedKernel32Count != table.kernel32OverrideCount ||
            state.savedKernel32Count > std::size(state.savedKernel32Iat)) {
            err = "unapplyPatches: savedKernel32Count mismatch";
            return false;
        }
        if (!validateTablePointers(table, err) || !validateOverlayLayout(table, err)) {
            return false;
        }

        ImageSections sections{};
        if (!parseImageSections(state.imageBase, state.imageSize, table, sections, err)) {
            return false;
        }
        for (size_t i = 0; i < table.bytePatchCount; ++i) {
            const BytePatchEntry& e = table.bytePatches[i];
            if (e.sectionKind > 1) {
                err = "unapplyPatches: invalid bytePatch sectionKind";
                return false;
            }
            const SectionSpan& sec = (e.sectionKind == 0) ? sections.text : sections.data;
            if (!inSection(sec, e.rva, e.length) ||
                static_cast<size_t>(e.blobOffset) > table.byteBlobSize ||
                static_cast<size_t>(e.length) > table.byteBlobSize - static_cast<size_t>(e.blobOffset)) {
                err = "unapplyPatches: bytePatch out of bounds";
                return false;
            }
        }
        for (size_t i = 0; i < table.ptrSlotPatchCount; ++i) {
            const PtrSlotPatch& p = table.ptrSlotPatches[i];
            if (p.sectionKind > 1 || (p.slotRva % 8u) != 0) {
                err = "unapplyPatches: invalid ptrSlotPatch";
                return false;
            }
            const SectionSpan& sec = (p.sectionKind == 0) ? sections.rdata : sections.data;
            if (!inSection(sec, p.slotRva, sizeof(uint64_t))) {
                err = "unapplyPatches: ptrSlotPatch out of bounds";
                return false;
            }
        }
        for (size_t i = 0; i < table.kernel32OverrideCount; ++i) {
            const Kernel32IatOverride& k = table.kernel32Overrides[i];
            if ((k.iatRva % 8u) != 0 || !inSection(sections.rdata, k.iatRva, sizeof(uint64_t))) {
                err = "unapplyPatches: kernel32Override out of bounds";
                return false;
            }
        }

        uint8_t* imageBase = state.imageBase;
        const uint64_t baseAddr = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(imageBase));

        bool hasTextPatches = false;
        for (size_t i = 0; i < table.bytePatchCount; ++i) {
            if (table.bytePatches[i].sectionKind == 0) {
                hasTextPatches = true;
                break;
            }
        }
        if (hasTextPatches) {
            DWORD oldProt = 0;
            if (VirtualProtect(imageBase + sections.text.rva, sections.text.size,
                               PAGE_EXECUTE_READWRITE, &oldProt) == 0) {
                err = "unapplyPatches: VirtualProtect(.text, RWX) failed";
                return false;
            }
            writeCleanTextPatches(imageBase, table);
            DWORD tmpProt = 0;
            if (VirtualProtect(imageBase + sections.text.rva, sections.text.size, oldProt, &tmpProt) == 0) {
                err = "unapplyPatches: VirtualProtect(.text, restore) failed";
                return false;
            }
            FlushInstructionCache(GetCurrentProcess(), imageBase + sections.text.rva, sections.text.size);
        }

        bool hasRdataWrites = table.kernel32OverrideCount > 0;
        if (!hasRdataWrites) {
            for (size_t i = 0; i < table.ptrSlotPatchCount; ++i) {
                if (table.ptrSlotPatches[i].sectionKind == 0) {
                    hasRdataWrites = true;
                    break;
                }
            }
        }
        if (hasRdataWrites) {
            DWORD oldProt = 0;
            if (VirtualProtect(imageBase + sections.rdata.rva, sections.rdata.size,
                               PAGE_READWRITE, &oldProt) == 0) {
                err = "unapplyPatches: VirtualProtect(.rdata, RW) failed";
                return false;
            }
            writeCleanRdataPatches(imageBase, table, state.savedKernel32Iat, state.savedKernel32Count);
            DWORD tmpProt = 0;
            if (VirtualProtect(imageBase + sections.rdata.rva, sections.rdata.size, oldProt, &tmpProt) == 0) {
                err = "unapplyPatches: VirtualProtect(.rdata, restore) failed";
                return false;
            }
        }

        for (size_t i = 0; i < table.bytePatchCount; ++i) {
            const BytePatchEntry& e = table.bytePatches[i];
            if (e.sectionKind == 1) {
                std::memcpy(imageBase + e.rva, table.cleanBytes + e.blobOffset, e.length);
            }
        }
        for (size_t i = 0; i < table.ptrSlotPatchCount; ++i) {
            const PtrSlotPatch& p = table.ptrSlotPatches[i];
            if (p.sectionKind == 1) {
                const uint64_t orig = (p.expectedOrigRva == 0) ? 0ULL : (baseAddr + p.expectedOrigRva);
                std::memcpy(imageBase + p.slotRva, &orig, sizeof(orig));
            }
        }

        if (!clearOlovlSection(imageBase, table)) {
            err = "unapplyPatches: failed to zero and protect .olovl";
            return false;
        }

        state.applied = false;
        state.prepared = false;
        state.resolvedCompatExports.clear();
        std::memset(state.resolvedKernel32Exports, 0, sizeof(state.resolvedKernel32Exports));
        std::memset(state.savedKernel32Iat, 0, sizeof(state.savedKernel32Iat));
        state.savedKernel32Count = 0;
        state.imageBase = nullptr;
        state.imageSize = 0;
        return true;
    } catch (...) {
        return false;
    }
}

}  // namespace olp::clean91923
