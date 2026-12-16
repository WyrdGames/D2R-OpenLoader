// PRIVATE. Header-only helper to materialize a runtime zero-BSS .olovl PE tail in OpenLoader\cache\.
// Never modifies the shipped clean image in OpenLoader\image\; adds only a 40-byte zero-initialized
// section header in unused PE header padding (zero extra code/data bytes on disk unless zero-pad needed).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace olp::clean91923 {

inline constexpr uint32_t kClean91923SizeOfImage    = 0x03e27000u;
inline constexpr uint32_t kExtended91923SizeOfImage = 0x03e2f000u;
inline constexpr uint32_t kOlovlSectionRva          = 0x03e27000u;
inline constexpr uint32_t kOlovlSectionSize         = 0x00008000u;
// IMAGE_SCN_CNT_UNINITIALIZED_DATA | IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_WRITE
inline constexpr uint32_t kOlovlSectionChars        = 0xC0000080u;

inline uint16_t readLe16(const uint8_t* p) noexcept {
    uint16_t v = 0;
    std::memcpy(&v, p, sizeof v);
    return v;
}

inline uint32_t readLe32(const uint8_t* p) noexcept {
    uint32_t v = 0;
    std::memcpy(&v, p, sizeof v);
    return v;
}

inline void writeLe16(uint8_t* p, uint16_t v) noexcept {
    std::memcpy(p, &v, sizeof v);
}

inline void writeLe32(uint8_t* p, uint32_t v) noexcept {
    std::memcpy(p, &v, sizeof v);
}

// Appends a zero-BSS `.olovl` section header into the unused zero padding before SizeOfHeaders.
// Leaves every existing section and file byte untouched.
inline bool buildExtendedBssPe(const std::vector<uint8_t>& cleanPeBytes,
                               uint32_t expectedCleanSizeOfImage,
                               uint32_t overlaySectionRva,
                               uint32_t overlaySectionSize,
                               std::vector<uint8_t>& outBytes,
                               std::string& err) {
    outBytes.clear();
    if (cleanPeBytes.size() < 0x40 || cleanPeBytes[0] != 'M' || cleanPeBytes[1] != 'Z') {
        err = "buildExtendedBssPe: invalid DOS header";
        return false;
    }
    const uint32_t eLfanew = readLe32(cleanPeBytes.data() + 0x3C);
    if (eLfanew < 0x40 || static_cast<size_t>(eLfanew) + 24 + 0xF0 > cleanPeBytes.size()) {
        err = "buildExtendedBssPe: e_lfanew out of bounds";
        return false;
    }
    if (std::memcmp(cleanPeBytes.data() + eLfanew, "PE\0\0", 4) != 0) {
        err = "buildExtendedBssPe: invalid PE signature";
        return false;
    }

    const size_t fileHdrOff = eLfanew + 4;
    const uint16_t numSections = readLe16(cleanPeBytes.data() + fileHdrOff + 2);
    const uint16_t optHdrSize  = readLe16(cleanPeBytes.data() + fileHdrOff + 16);
    const size_t optHdrOff = fileHdrOff + 20;
    if (optHdrSize < 0x70 || optHdrOff + optHdrSize > cleanPeBytes.size()) {
        err = "buildExtendedBssPe: optional header out of bounds";
        return false;
    }
    if (readLe16(cleanPeBytes.data() + optHdrOff) != 0x20Bu) {
        err = "buildExtendedBssPe: expected PE32+ optional header";
        return false;
    }

    const uint32_t sizeOfImage   = readLe32(cleanPeBytes.data() + optHdrOff + 56);
    const uint32_t sizeOfHeaders = readLe32(cleanPeBytes.data() + optHdrOff + 60);
    if (sizeOfImage != expectedCleanSizeOfImage) {
        err = "buildExtendedBssPe: unexpected SizeOfImage";
        return false;
    }
    if (overlaySectionRva != expectedCleanSizeOfImage || overlaySectionSize == 0 ||
        (overlaySectionSize & 0xFFFu) != 0) {
        err = "buildExtendedBssPe: invalid overlay section range";
        return false;
    }

    const size_t secTableOff = optHdrOff + optHdrSize;
    const size_t newSecOff   = secTableOff + static_cast<size_t>(numSections) * 40u;
    if (newSecOff + 40u > sizeOfHeaders || newSecOff + 40u > cleanPeBytes.size()) {
        err = "buildExtendedBssPe: insufficient header padding for .olovl section header";
        return false;
    }
    for (size_t i = 0; i < 40u; ++i) {
        if (cleanPeBytes[newSecOff + i] != 0) {
            err = "buildExtendedBssPe: header padding for .olovl section is non-zero";
            return false;
        }
    }

    outBytes = cleanPeBytes;
    // Update NumberOfSections, SizeOfImage, and clear CheckSum.
    writeLe16(outBytes.data() + fileHdrOff + 2, static_cast<uint16_t>(numSections + 1u));
    writeLe32(outBytes.data() + optHdrOff + 56, expectedCleanSizeOfImage + overlaySectionSize);
    writeLe32(outBytes.data() + optHdrOff + 64, 0u);

    // Write 40-byte IMAGE_SECTION_HEADER for `.olovl` (zero-BSS, 0 raw bytes on disk).
    uint8_t* sec = outBytes.data() + newSecOff;
    std::memcpy(sec + 0, ".olovl\0\0", 8);
    writeLe32(sec + 8,  overlaySectionSize); // Misc.VirtualSize
    writeLe32(sec + 12, overlaySectionRva);  // VirtualAddress
    writeLe32(sec + 16, 0u);                 // SizeOfRawData (0 -> pure OS zero-BSS)
    writeLe32(sec + 20, 0u);                 // PointerToRawData
    writeLe32(sec + 24, 0u);                 // PointerToRelocations
    writeLe32(sec + 28, 0u);                 // PointerToLinenumbers
    writeLe16(sec + 32, 0u);                 // NumberOfRelocations
    writeLe16(sec + 34, 0u);                 // NumberOfLinenumbers
    writeLe32(sec + 36, kOlovlSectionChars); // Characteristics
    return true;
}

}  // namespace olp::clean91923
