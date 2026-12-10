/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ol_mapper/tls.h"
#include <cstring>
#include <string>
#include <utility>

namespace ol::mapper {

namespace {

bool vaToRva(uint64_t va, uint64_t actualBase, uint32_t sizeOfImage,
             uint64_t span, uint32_t& rva) {
    if (va < actualBase) return false;
    uint64_t off = va - actualBase;
    if (off > sizeOfImage || span > sizeOfImage - off) return false;
    rva = static_cast<uint32_t>(off);
    return true;
}

TlsLayout failed(TlsLayout t, const char* diagnostic) {
    t.ok = false;
    t.diagnostic = diagnostic;
    return t;
}

} // namespace

TlsLayout resolveTlsLayout(const uint8_t* mapped, const ParsedImage& img,
                           uint64_t actualBase) {
    TlsLayout t;
    if (img.opt.NumberOfRvaAndSizes <= kDirEntryTls)
        return t;
    const DataDirectory& dir = img.opt.DataDirectories[kDirEntryTls];
    if (dir.VirtualAddress == 0 || dir.Size == 0)
        return t;
    t.present = true;

    const uint32_t sizeOfImage = img.opt.SizeOfImage;
    if (dir.VirtualAddress > sizeOfImage ||
        sizeof(TlsDirectory64) > sizeOfImage - dir.VirtualAddress)
        return failed(std::move(t), "TLS directory outside image");

    TlsDirectory64 d;
    std::memcpy(&d, mapped + dir.VirtualAddress, sizeof(d));

    if (d.EndAddressOfRawData < d.StartAddressOfRawData)
        return failed(std::move(t), "TLS template end precedes start");
    uint64_t rawSize = d.EndAddressOfRawData - d.StartAddressOfRawData;
    if (rawSize != 0 &&
        !vaToRva(d.StartAddressOfRawData, actualBase, sizeOfImage, rawSize, t.rawDataRva))
        return failed(std::move(t), "TLS template outside image");
    t.rawDataSize = static_cast<uint32_t>(rawSize);
    t.sizeOfZeroFill = d.SizeOfZeroFill;
    const uint32_t alignCode = (d.Characteristics & kScnAlignMask) >> kScnAlignShift;
    if (alignCode > 14)
        return failed(std::move(t), "TLS alignment code invalid");
    t.alignment = alignCode == 0 ? 0 : 1u << (alignCode - 1);

    if (!vaToRva(d.AddressOfIndex, actualBase, sizeOfImage, sizeof(uint32_t), t.indexRva))
        return failed(std::move(t), "TLS index slot outside image");

    if (d.AddressOfCallBacks != 0) {
        uint32_t slotRva;
        if (!vaToRva(d.AddressOfCallBacks, actualBase, sizeOfImage, sizeof(uint64_t), slotRva))
            return failed(std::move(t), "TLS callback array outside image");
        t.callbacksRva = slotRva;
        for (;;) {
            if (sizeof(uint64_t) > sizeOfImage - slotRva)
                return failed(std::move(t), "TLS callback array not terminated inside image");
            uint64_t cb;
            std::memcpy(&cb, mapped + slotRva, sizeof(cb));
            if (cb == 0) break;
            t.callbacks.push_back(cb);
            slotRva += sizeof(uint64_t);
        }
    }

    return t;
}

std::string checkStaticTlsFit(const TlsLayout& tls, uint32_t capacity,
                              uint32_t maxAlignment) {
    const uint64_t need = uint64_t{tls.rawDataSize} + tls.sizeOfZeroFill;
    if (need > capacity)
        return "TLS template of " + std::to_string(need) +
               " bytes exceeds the static TLS host capacity of " +
               std::to_string(capacity) + " bytes";
    if (tls.alignment > maxAlignment)
        return "TLS alignment of " + std::to_string(tls.alignment) +
               " bytes exceeds the static TLS host alignment of " +
               std::to_string(maxAlignment) + " bytes";
    return {};
}

void composeStaticTlsTemplate(const uint8_t* mapped, const TlsLayout& tls,
                              uint8_t* dst, uint32_t capacity) {
    std::memcpy(dst, mapped + tls.rawDataRva, tls.rawDataSize);
    std::memset(dst + tls.rawDataSize, 0, capacity - tls.rawDataSize);
}

} // namespace ol::mapper
