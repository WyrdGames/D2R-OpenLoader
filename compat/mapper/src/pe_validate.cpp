/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ol_mapper/pe_validate.h"
#include <cstring>

namespace ol::mapper {

namespace {

inline bool isPow2(uint32_t v) { return v != 0 && (v & (v - 1)) == 0; }

template<typename T>
T readLE(const uint8_t* p) {
    T v{};
    std::memcpy(&v, p, sizeof(T));
    return v;
}

} // namespace

ValidationResult validatePe64(const uint8_t* data, size_t size, ParsedImage& out) {
    out = {};
    out.fileSize = size;

    if (size < 64)
        return {false, "file too small for DOS header"};

    std::memcpy(&out.dos, data, sizeof(DosHeader));

    if (out.dos.e_magic != kDosMagic)
        return {false, "invalid DOS signature"};

    auto lfanew = static_cast<uint32_t>(out.dos.e_lfanew);
    if (lfanew < 0x40 || lfanew > size - 4)
        return {false, "e_lfanew out of range"};

    uint32_t peOff = lfanew;
    if (peOff + 4 + sizeof(CoffFileHeader) > size)
        return {false, "file truncated at NT headers"};

    uint32_t sig = readLE<uint32_t>(data + peOff);
    if (sig != kNtSignature)
        return {false, "invalid PE signature"};

    std::memcpy(&out.coff, data + peOff + 4, sizeof(CoffFileHeader));

    if (out.coff.Machine != kMachineAmd64)
        return {false, "unsupported machine type"};

    if (out.coff.NumberOfSections < 1 || out.coff.NumberOfSections > kMaxSections)
        return {false, "invalid section count"};

    if (out.coff.SizeOfOptionalHeader < kMinOptHeaderSize)
        return {false, "optional header too small"};

    uint32_t optOff = peOff + 4 + sizeof(CoffFileHeader);
    uint32_t optEnd = optOff + out.coff.SizeOfOptionalHeader;
    if (optEnd > size)
        return {false, "file truncated at optional header"};

    size_t copySize = out.coff.SizeOfOptionalHeader < sizeof(OptionalHeader64)
                          ? out.coff.SizeOfOptionalHeader
                          : sizeof(OptionalHeader64);
    std::memcpy(&out.opt, data + optOff, copySize);

    if (out.opt.Magic != kPe64Magic)
        return {false, "not a PE64 image"};

    if (!isPow2(out.opt.SectionAlignment) ||
        out.opt.SectionAlignment < kMinSectionAlignment ||
        out.opt.SectionAlignment > kMaxSectionAlignment)
        return {false, "invalid SectionAlignment"};

    if (!isPow2(out.opt.FileAlignment) ||
        out.opt.FileAlignment < kMinFileAlignment ||
        out.opt.FileAlignment > kMaxFileAlignment)
        return {false, "invalid FileAlignment"};

    if (out.opt.FileAlignment > out.opt.SectionAlignment)
        return {false, "FileAlignment > SectionAlignment"};

    if (out.opt.SizeOfImage == 0 ||
        out.opt.SizeOfImage % out.opt.SectionAlignment != 0 ||
        out.opt.SizeOfImage > kMaxSizeOfImage)
        return {false, "invalid SizeOfImage"};

    if (out.opt.SizeOfImage < out.opt.SectionAlignment)
        return {false, "SizeOfImage < SectionAlignment"};

    if (out.opt.SizeOfHeaders == 0 ||
        out.opt.SizeOfHeaders % out.opt.FileAlignment != 0 ||
        out.opt.SizeOfHeaders > out.opt.SizeOfImage)
        return {false, "invalid SizeOfHeaders"};

    if (out.opt.ImageBase % kImageBaseAlign != 0)
        return {false, "ImageBase not aligned"};

    if (out.opt.AddressOfEntryPoint == 0)
        return {false, "AddressOfEntryPoint is zero"};

    if (out.opt.NumberOfRvaAndSizes < 1 || out.opt.NumberOfRvaAndSizes > kMaxRvaAndSizes)
        return {false, "invalid NumberOfRvaAndSizes"};

    if (size < out.opt.SizeOfHeaders)
        return {false, "file size < SizeOfHeaders"};

    uint32_t secOff = optEnd;
    uint32_t secEnd = secOff + uint32_t(out.coff.NumberOfSections) * sizeof(SectionHeader);
    if (secEnd > size)
        return {false, "file truncated at section headers"};

    out.numSections = out.coff.NumberOfSections;
    std::memcpy(out.sections, data + secOff,
                out.numSections * sizeof(SectionHeader));

    uint32_t prevEnd = 0;
    for (uint16_t i = 0; i < out.numSections; ++i) {
        const auto& s = out.sections[i];

        if (s.VirtualAddress % out.opt.SectionAlignment != 0)
            return {false, "section VirtualAddress not aligned"};

        if (s.VirtualSize == 0)
            return {false, "section VirtualSize is zero"};

        uint32_t extent = (s.SizeOfRawData > s.VirtualSize) ? s.SizeOfRawData : s.VirtualSize;
        uint64_t sEnd = uint64_t(s.VirtualAddress) + extent;
        if (sEnd > out.opt.SizeOfImage)
            return {false, "section extends past SizeOfImage"};

        if (s.SizeOfRawData > 0) {
            if (s.PointerToRawData % out.opt.FileAlignment != 0)
                return {false, "section PointerToRawData not aligned"};
            uint64_t fEnd = uint64_t(s.PointerToRawData) + s.SizeOfRawData;
            if (fEnd > size)
                return {false, "section raw data exceeds file size"};
        }

        if (i > 0 && s.VirtualAddress < prevEnd)
            return {false, "overlapping sections"};

        if (i > 0 && s.VirtualAddress <= out.sections[i-1].VirtualAddress)
            return {false, "sections not sorted by VirtualAddress"};

        prevEnd = s.VirtualAddress + extent;
    }

    bool epInSection = false;
    for (uint16_t i = 0; i < out.numSections; ++i) {
        const auto& s = out.sections[i];
        uint32_t vsize = (s.VirtualSize > 0) ? s.VirtualSize : s.SizeOfRawData;
        if (out.opt.AddressOfEntryPoint >= s.VirtualAddress &&
            out.opt.AddressOfEntryPoint < s.VirtualAddress + vsize) {
            epInSection = true;
            break;
        }
    }
    if (!epInSection)
        return {false, "AddressOfEntryPoint outside any section"};

    if (out.opt.NumberOfRvaAndSizes >= 2) {
        uint32_t impRva = out.opt.DataDirectories[kDirEntryImport].VirtualAddress;
        if (impRva != 0) {
            bool inSection = false;
            for (uint16_t i = 0; i < out.numSections; ++i) {
                const auto& s = out.sections[i];
                uint32_t vsize = (s.VirtualSize > 0) ? s.VirtualSize : s.SizeOfRawData;
                if (impRva >= s.VirtualAddress && impRva < s.VirtualAddress + vsize) {
                    inSection = true;
                    break;
                }
            }
            if (!inSection)
                return {false, "import directory RVA outside any section"};
        }
    }

    return {true, ""};
}

} // namespace ol::mapper
