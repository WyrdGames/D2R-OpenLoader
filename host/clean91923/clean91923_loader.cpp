// Binary .olpatch v1 loader, validator, and serializer for clean91923 PatchTable.
#include "clean91923_loader.hpp"

#include "ol_mapper/sha256.h"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace olp::clean91923 {
namespace {

constexpr uint32_t kIatRegionStart = 0x1000u;
constexpr uint32_t kIatCodeRegionEnd = 0x3000u;
constexpr size_t kContentSha256Offset = 0x58u;
constexpr size_t kContentSha256Size = 32u;
constexpr size_t kThunkSlotWireSize = 8u;
constexpr size_t kCaveRelocWireSize = 8u;
constexpr size_t kBytePatchWireSize = 16u;
constexpr size_t kTextRelocWireSize = 12u;
constexpr size_t kPtrSlotPatchWireSize = 12u;
constexpr size_t kKernel32RecordHeaderSize = 8u;
constexpr size_t kMaxKernel32NameLen = 255u;

uint16_t readLe16(const uint8_t* p) noexcept {
    uint16_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    if constexpr (std::endian::native == std::endian::big) {
        v = static_cast<uint16_t>((v >> 8) | (v << 8));
    }
    return v;
}

uint32_t readLe32(const uint8_t* p) noexcept {
    uint32_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    if constexpr (std::endian::native == std::endian::big) {
        v = ((v & 0x000000FFu) << 24) | ((v & 0x0000FF00u) << 8) |
            ((v & 0x00FF0000u) >> 8) | ((v & 0xFF000000u) >> 24);
    }
    return v;
}

void appendLe16(std::vector<uint8_t>& dst, uint16_t v) {
    if constexpr (std::endian::native == std::endian::big) {
        v = static_cast<uint16_t>((v >> 8) | (v << 8));
    }
    const size_t off = dst.size();
    dst.resize(off + sizeof(v));
    std::memcpy(dst.data() + off, &v, sizeof(v));
}

void appendLe32(std::vector<uint8_t>& dst, uint32_t v) {
    if constexpr (std::endian::native == std::endian::big) {
        v = ((v & 0x000000FFu) << 24) | ((v & 0x0000FF00u) << 8) |
            ((v & 0x00FF0000u) >> 8) | ((v & 0xFF000000u) >> 24);
    }
    const size_t off = dst.size();
    dst.resize(off + sizeof(v));
    std::memcpy(dst.data() + off, &v, sizeof(v));
}

void computeContentSha256(const uint8_t* data, size_t size, uint8_t digest[kContentSha256Size]) noexcept {
    ol::mapper::Sha256Context ctx{};
    ol::mapper::sha256Init(ctx);
    ol::mapper::sha256Update(ctx, data, kContentSha256Offset);
    if (size > kOlPatchHeaderSize) {
        ol::mapper::sha256Update(ctx, data + kOlPatchHeaderSize, size - kOlPatchHeaderSize);
    }
    ol::mapper::sha256Final(ctx, digest);
}

bool isValidSha256Hex(std::string_view hex) noexcept {
    if (hex.size() != 64u) return false;
    for (char ch : hex) {
        const auto c = static_cast<unsigned char>(ch);
        const bool isHex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (!isHex) return false;
    }
    return true;
}

bool hexEqualsCaseInsensitive(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    unsigned char diff = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        const auto ca = static_cast<unsigned char>(a[i]);
        const auto cb = static_cast<unsigned char>(b[i]);
        const unsigned char la = (ca >= 'A' && ca <= 'F') ? static_cast<unsigned char>(ca + ('a' - 'A')) : ca;
        const unsigned char lb = (cb >= 'A' && cb <= 'F') ? static_cast<unsigned char>(cb + ('a' - 'A')) : cb;
        diff |= static_cast<unsigned char>(la ^ lb);
    }
    return diff == 0;
}

bool validateThunkSlot(const ThunkSlotMeta& slot, size_t index, bool hasPrev, uint16_t prevOrdinal, std::string& err) {
    if (slot.reserved != 0u) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "olpatch: thunkSlot[%zu] has non-zero reserved field", index);
        err = buf;
        return false;
    }
    if (slot.ordinal == 0u) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "olpatch: thunkSlot[%zu] has zero ordinal", index);
        err = buf;
        return false;
    }
    if (hasPrev && slot.ordinal <= prevOrdinal) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "olpatch: thunkSlot[%zu] ordinal %u is not strictly increasing (prev %u)",
                      index, static_cast<unsigned>(slot.ordinal), static_cast<unsigned>(prevOrdinal));
        err = buf;
        return false;
    }
    if (slot.iatOffset < kIatRegionStart || slot.iatOffset > kIatCodeRegionEnd - 8u || (slot.iatOffset % 8u) != 0u) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "olpatch: thunkSlot[%zu] iatOffset 0x%04x out of range or unaligned",
                      index, static_cast<unsigned>(slot.iatOffset));
        err = buf;
        return false;
    }
    if (slot.thunkOffset != kNoThunk &&
        (slot.thunkOffset < kIatRegionStart || slot.thunkOffset > kIatCodeRegionEnd - 6u)) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "olpatch: thunkSlot[%zu] thunkOffset 0x%04x out of range",
                      index, static_cast<unsigned>(slot.thunkOffset));
        err = buf;
        return false;
    }
    return true;
}

bool validateCaveReloc(const CaveReloc& reloc, size_t index, uint32_t caveSize,
                       uint32_t expectedExtendedSizeOfImage, std::string& err) {
    if (static_cast<uint32_t>(reloc.dispOffset) + 4u > caveSize ||
        static_cast<uint32_t>(reloc.nextInsnOffset) > caveSize) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "olpatch: caveReloc[%zu] offset out of caveSize", index);
        err = buf;
        return false;
    }
    if (reloc.targetImageRva >= expectedExtendedSizeOfImage) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "olpatch: caveReloc[%zu] targetImageRva 0x%08x out of image bounds",
                      index, reloc.targetImageRva);
        err = buf;
        return false;
    }
    return true;
}

bool validateBytePatch(const BytePatchEntry& entry, size_t index, uint32_t byteBlobSize,
                       uint32_t textRelocCount, uint32_t expectedExtendedSizeOfImage, std::string& err) {
    if (entry.length < 1u) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "olpatch: bytePatch[%zu] has zero length", index);
        err = buf;
        return false;
    }
    if (entry.sectionKind > 1u) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "olpatch: bytePatch[%zu] has invalid sectionKind %u",
                      index, static_cast<unsigned>(entry.sectionKind));
        err = buf;
        return false;
    }
    if (entry.reserved != 0u) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "olpatch: bytePatch[%zu] has non-zero reserved field", index);
        err = buf;
        return false;
    }
    if (static_cast<uint64_t>(entry.blobOffset) + static_cast<uint64_t>(entry.length) > byteBlobSize) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "olpatch: bytePatch[%zu] blob range exceeds byteBlobSize", index);
        err = buf;
        return false;
    }
    if (static_cast<uint64_t>(entry.relocStart) + static_cast<uint64_t>(entry.relocCount) > textRelocCount) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "olpatch: bytePatch[%zu] reloc range exceeds textRelocCount", index);
        err = buf;
        return false;
    }
    if (static_cast<uint64_t>(entry.rva) + static_cast<uint64_t>(entry.length) > expectedExtendedSizeOfImage) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "olpatch: bytePatch[%zu] RVA 0x%08x len %u exceeds image bounds",
                      index, entry.rva, static_cast<unsigned>(entry.length));
        err = buf;
        return false;
    }
    return true;
}

bool validateTextReloc(const RelocEntry& reloc, size_t index, const ThunkSlotMeta* thunkSlots, size_t thunkSlotCount,
                       uint32_t caveSize, uint32_t expectedExtendedSizeOfImage, std::string& err) {
    if (reloc.kind > 3u) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "olpatch: textReloc[%zu] has invalid kind %u",
                      index, static_cast<unsigned>(reloc.kind));
        err = buf;
        return false;
    }
    if (reloc.reserved != 0u) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "olpatch: textReloc[%zu] has non-zero reserved field", index);
        err = buf;
        return false;
    }
    const auto kind = static_cast<RelocKind>(reloc.kind);
    if (kind == RelocKind::Rip32ToCompatIat || kind == RelocKind::Rip32ToThunk) {
        if (reloc.targetIndex >= thunkSlotCount || reloc.nextInsnRva > expectedExtendedSizeOfImage) {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "olpatch: textReloc[%zu] targetIndex or nextInsnRva out of range", index);
            err = buf;
            return false;
        }
        if (kind == RelocKind::Rip32ToThunk && thunkSlots[reloc.targetIndex].thunkOffset == kNoThunk) {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "olpatch: textReloc[%zu] targets thunkSlot[%u] without thunk",
                          index, reloc.targetIndex);
            err = buf;
            return false;
        }
    } else if (kind == RelocKind::Rip32ToCave) {
        if (reloc.targetIndex >= caveSize || reloc.nextInsnRva > expectedExtendedSizeOfImage) {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "olpatch: textReloc[%zu] cave offset or nextInsnRva out of range", index);
            err = buf;
            return false;
        }
    } else {
        if (reloc.targetIndex >= caveSize) {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "olpatch: textReloc[%zu] cave offset out of range", index);
            err = buf;
            return false;
        }
        if (reloc.nextInsnRva != 0u) {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "olpatch: textReloc[%zu] ImageRel32ToCave has non-zero nextInsnRva 0x%08x",
                          index, reloc.nextInsnRva);
            err = buf;
            return false;
        }
    }
    return true;
}

bool validateBytePatchRelocOffsets(const BytePatchEntry* patches, size_t patchCount,
                                   const RelocEntry* relocs, std::string& err) {
    for (size_t i = 0; i < patchCount; ++i) {
        const BytePatchEntry& entry = patches[i];
        for (size_t j = 0; j < entry.relocCount; ++j) {
            const size_t relIdx = static_cast<size_t>(entry.relocStart) + j;
            if (static_cast<uint32_t>(relocs[relIdx].offsetInPatch) + 4u > entry.length) {
                char buf[128];
                std::snprintf(buf, sizeof(buf),
                              "olpatch: textReloc[%zu] offsetInPatch %u + 4 exceeds bytePatch[%zu] length %u",
                              relIdx, static_cast<unsigned>(relocs[relIdx].offsetInPatch), i,
                              static_cast<unsigned>(entry.length));
                err = buf;
                return false;
            }
        }
    }
    return true;
}

bool validatePtrSlotPatch(const PtrSlotPatch& patch, size_t index, const ThunkSlotMeta* thunkSlots,
                          size_t thunkSlotCount, uint32_t expectedExtendedSizeOfImage, std::string& err) {
    if (patch.sectionKind > 1u) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "olpatch: ptrSlotPatch[%zu] has invalid sectionKind %u",
                      index, static_cast<unsigned>(patch.sectionKind));
        err = buf;
        return false;
    }
    if (patch.reserved != 0u) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "olpatch: ptrSlotPatch[%zu] has non-zero reserved field", index);
        err = buf;
        return false;
    }
    if ((patch.slotRva % 8u) != 0u) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "olpatch: ptrSlotPatch[%zu] slotRva 0x%08x is not 8-byte aligned",
                      index, patch.slotRva);
        err = buf;
        return false;
    }
    if (static_cast<uint64_t>(patch.slotRva) + 8u > expectedExtendedSizeOfImage) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "olpatch: ptrSlotPatch[%zu] slotRva 0x%08x exceeds image bounds",
                      index, patch.slotRva);
        err = buf;
        return false;
    }
    if (patch.slotIndex >= thunkSlotCount) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "olpatch: ptrSlotPatch[%zu] slotIndex %u >= thunkSlotCount %zu",
                      index, static_cast<unsigned>(patch.slotIndex), thunkSlotCount);
        err = buf;
        return false;
    }
    if (thunkSlots[patch.slotIndex].thunkOffset == kNoThunk) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "olpatch: ptrSlotPatch[%zu] references thunkSlot[%u] without thunk",
                      index, static_cast<unsigned>(patch.slotIndex));
        err = buf;
        return false;
    }
    return true;
}

bool validateKernel32Header(uint32_t iatRva, uint16_t compatOrdinal, size_t nameLen, size_t index,
                            uint32_t expectedExtendedSizeOfImage, std::string& err) {
    if ((iatRva % 8u) != 0u) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "olpatch: kernel32Override[%zu] iatRva 0x%08x is not 8-byte aligned",
                      index, iatRva);
        err = buf;
        return false;
    }
    if (static_cast<uint64_t>(iatRva) + 8u > expectedExtendedSizeOfImage) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "olpatch: kernel32Override[%zu] iatRva 0x%08x exceeds image bounds",
                      index, iatRva);
        err = buf;
        return false;
    }
    if (compatOrdinal == 0u) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "olpatch: kernel32Override[%zu] has zero compatOrdinal", index);
        err = buf;
        return false;
    }
    if (nameLen < 1u || nameLen > kMaxKernel32NameLen) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "olpatch: kernel32Override[%zu] exportName length %zu out of [1, 255]",
                      index, nameLen);
        err = buf;
        return false;
    }
    return true;
}

bool validateKernel32NameBytes(const uint8_t* bytes, size_t len, size_t index, std::string& err) {
    for (size_t i = 0; i < len; ++i) {
        if (bytes[i] < 0x21u || bytes[i] > 0x7Eu) {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "olpatch: kernel32Override[%zu] exportName byte 0x%02x not printable ASCII",
                          index, static_cast<unsigned>(bytes[i]));
            err = buf;
            return false;
        }
    }
    return true;
}

}  // namespace

bool loadPatchTableFromBytes(const uint8_t* data, size_t size, LoadedPatchTable& out, std::string& err,
                             std::string_view expectedFileSha256Hex) {
    out.clear();
    err.clear();

    if (size < kOlPatchHeaderSize) {
        err = "olpatch: input shorter than 120-byte header";
        return false;
    }
    if (data == nullptr) {
        err = "olpatch: null input buffer";
        return false;
    }
    if (size > kOlPatchMaxFileSize) {
        err = "olpatch: input exceeds maximum allowed file size";
        return false;
    }

    const std::string fileSha256Hex = ol::mapper::sha256Hex(data, size);
    if (!expectedFileSha256Hex.empty()) {
        if (!isValidSha256Hex(expectedFileSha256Hex)) {
            err = "olpatch: expectedFileSha256Hex must be 64 ASCII hex characters";
            return false;
        }
        if (!hexEqualsCaseInsensitive(fileSha256Hex, expectedFileSha256Hex)) {
            err = "olpatch: file SHA-256 mismatch";
            return false;
        }
    }

    if (std::memcmp(data, kOlPatchMagic, sizeof(kOlPatchMagic)) != 0) {
        err = "olpatch: invalid magic";
        return false;
    }
    const uint32_t version = readLe32(data + 0x04u);
    if (version != kOlPatchVersion) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "olpatch: unsupported version %u (expected %u)", version, kOlPatchVersion);
        err = buf;
        return false;
    }
    const uint32_t flags = readLe32(data + 0x08u);
    if (flags != 0u) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "olpatch: non-zero flags 0x%08x", flags);
        err = buf;
        return false;
    }
    const uint32_t headerSize = readLe32(data + 0x0Cu);
    if (headerSize != kOlPatchHeaderSize) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "olpatch: unexpected headerSize %u (expected %u)",
                      headerSize, kOlPatchHeaderSize);
        err = buf;
        return false;
    }

    uint8_t computedContentSha[kContentSha256Size]{};
    computeContentSha256(data, size, computedContentSha);
    if (std::memcmp(computedContentSha, data + kContentSha256Offset, kContentSha256Size) != 0) {
        err = "olpatch: embedded contentSha256 mismatch";
        return false;
    }

    const uint32_t expectedTimeDateStamp = readLe32(data + 0x10u);
    const uint32_t expectedSizeOfImage = readLe32(data + 0x14u);
    const uint32_t expectedExtendedSizeOfImage = readLe32(data + 0x18u);
    const uint32_t overlaySectionRva = readLe32(data + 0x1Cu);
    const uint32_t overlaySectionSize = readLe32(data + 0x20u);
    const uint32_t iatBaseRva = readLe32(data + 0x24u);
    const uint32_t auxDataBaseRva = readLe32(data + 0x28u);
    const uint32_t caveBaseRva = readLe32(data + 0x2Cu);
    const uint32_t excludedSiteCount = readLe32(data + 0x30u);
    const uint32_t thunkSlotCount = readLe32(data + 0x34u);
    const uint32_t caveSize = readLe32(data + 0x38u);
    const uint32_t caveRelocCount = readLe32(data + 0x3Cu);
    const uint32_t bytePatchCount = readLe32(data + 0x40u);
    const uint32_t byteBlobSize = readLe32(data + 0x44u);
    const uint32_t textRelocCount = readLe32(data + 0x48u);
    const uint32_t ptrSlotPatchCount = readLe32(data + 0x4Cu);
    const uint32_t kernel32OverrideCount = readLe32(data + 0x50u);
    const uint32_t reserved = readLe32(data + 0x54u);

    if (excludedSiteCount != 0u) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "olpatch: non-zero excludedSiteCount %u", excludedSiteCount);
        err = buf;
        return false;
    }
    if (reserved != 0u) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "olpatch: non-zero reserved header field 0x%08x", reserved);
        err = buf;
        return false;
    }
    if (kernel32OverrideCount > kOlPatchMaxKernel32Overrides) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "olpatch: kernel32OverrideCount %u exceeds cap %u",
                      kernel32OverrideCount, kOlPatchMaxKernel32Overrides);
        err = buf;
        return false;
    }

    const uint64_t minSize = static_cast<uint64_t>(kOlPatchHeaderSize) +
                             static_cast<uint64_t>(thunkSlotCount) * kThunkSlotWireSize +
                             static_cast<uint64_t>(caveSize) +
                             static_cast<uint64_t>(caveRelocCount) * kCaveRelocWireSize +
                             static_cast<uint64_t>(bytePatchCount) * kBytePatchWireSize +
                             static_cast<uint64_t>(byteBlobSize) * 2u +
                             static_cast<uint64_t>(textRelocCount) * kTextRelocWireSize +
                             static_cast<uint64_t>(ptrSlotPatchCount) * kPtrSlotPatchWireSize +
                             static_cast<uint64_t>(kernel32OverrideCount) * (kKernel32RecordHeaderSize + 1u);
    if (minSize > static_cast<uint64_t>(size)) {
        err = "olpatch: truncated section payload";
        return false;
    }

    LoadedPatchTable tmp;
    tmp.expectedTimeDateStamp_ = expectedTimeDateStamp;
    tmp.expectedSizeOfImage_ = expectedSizeOfImage;
    tmp.expectedExtendedSizeOfImage_ = expectedExtendedSizeOfImage;
    tmp.overlaySectionRva_ = overlaySectionRva;
    tmp.overlaySectionSize_ = overlaySectionSize;
    tmp.iatBaseRva_ = iatBaseRva;
    tmp.auxDataBaseRva_ = auxDataBaseRva;
    tmp.caveBaseRva_ = caveBaseRva;
    tmp.excludedSiteCount_ = excludedSiteCount;

    size_t cursor = kOlPatchHeaderSize;

    tmp.thunkSlots_.resize(thunkSlotCount);
    uint16_t prevOrdinal = 0u;
    for (size_t i = 0; i < thunkSlotCount; ++i) {
        ThunkSlotMeta& slot = tmp.thunkSlots_[i];
        slot.ordinal = readLe16(data + cursor + 0u);
        slot.iatOffset = readLe16(data + cursor + 2u);
        slot.thunkOffset = readLe16(data + cursor + 4u);
        slot.reserved = readLe16(data + cursor + 6u);
        cursor += kThunkSlotWireSize;
        if (!validateThunkSlot(slot, i, i > 0u, prevOrdinal, err)) return false;
        prevOrdinal = slot.ordinal;
    }

    tmp.caveBytes_.assign(data + cursor, data + cursor + caveSize);
    cursor += caveSize;

    tmp.caveRelocs_.resize(caveRelocCount);
    for (size_t i = 0; i < caveRelocCount; ++i) {
        CaveReloc& reloc = tmp.caveRelocs_[i];
        reloc.dispOffset = readLe16(data + cursor + 0u);
        reloc.nextInsnOffset = readLe16(data + cursor + 2u);
        reloc.targetImageRva = readLe32(data + cursor + 4u);
        cursor += kCaveRelocWireSize;
        if (!validateCaveReloc(reloc, i, caveSize, expectedExtendedSizeOfImage, err)) return false;
    }

    tmp.bytePatches_.resize(bytePatchCount);
    for (size_t i = 0; i < bytePatchCount; ++i) {
        BytePatchEntry& entry = tmp.bytePatches_[i];
        entry.rva = readLe32(data + cursor + 0u);
        entry.blobOffset = readLe32(data + cursor + 4u);
        entry.length = readLe16(data + cursor + 8u);
        entry.relocStart = readLe16(data + cursor + 10u);
        entry.relocCount = readLe16(data + cursor + 12u);
        entry.sectionKind = data[cursor + 14u];
        entry.reserved = data[cursor + 15u];
        cursor += kBytePatchWireSize;
        if (!validateBytePatch(entry, i, byteBlobSize, textRelocCount, expectedExtendedSizeOfImage, err)) return false;
    }

    tmp.cleanBytes_.assign(data + cursor, data + cursor + byteBlobSize);
    cursor += byteBlobSize;

    tmp.patchBytes_.assign(data + cursor, data + cursor + byteBlobSize);
    cursor += byteBlobSize;

    tmp.textRelocs_.resize(textRelocCount);
    for (size_t i = 0; i < textRelocCount; ++i) {
        RelocEntry& reloc = tmp.textRelocs_[i];
        reloc.offsetInPatch = readLe16(data + cursor + 0u);
        reloc.kind = data[cursor + 2u];
        reloc.reserved = data[cursor + 3u];
        reloc.nextInsnRva = readLe32(data + cursor + 4u);
        reloc.targetIndex = readLe32(data + cursor + 8u);
        cursor += kTextRelocWireSize;
        if (!validateTextReloc(reloc, i, tmp.thunkSlots_.data(), tmp.thunkSlots_.size(),
                               caveSize, expectedExtendedSizeOfImage, err)) {
            return false;
        }
    }
    if (!validateBytePatchRelocOffsets(tmp.bytePatches_.data(), tmp.bytePatches_.size(),
                                       tmp.textRelocs_.data(), err)) {
        return false;
    }

    tmp.ptrSlotPatches_.resize(ptrSlotPatchCount);
    for (size_t i = 0; i < ptrSlotPatchCount; ++i) {
        PtrSlotPatch& patch = tmp.ptrSlotPatches_[i];
        patch.slotRva = readLe32(data + cursor + 0u);
        patch.expectedOrigRva = readLe32(data + cursor + 4u);
        patch.slotIndex = readLe16(data + cursor + 8u);
        patch.sectionKind = data[cursor + 10u];
        patch.reserved = data[cursor + 11u];
        cursor += kPtrSlotPatchWireSize;
        if (!validatePtrSlotPatch(patch, i, tmp.thunkSlots_.data(), tmp.thunkSlots_.size(),
                                  expectedExtendedSizeOfImage, err)) {
            return false;
        }
    }

    tmp.kernel32Overrides_.resize(kernel32OverrideCount);
    std::vector<size_t> nameOffsets;
    nameOffsets.reserve(kernel32OverrideCount);
    for (size_t i = 0; i < kernel32OverrideCount; ++i) {
        if (size - cursor < kKernel32RecordHeaderSize) {
            err = "olpatch: truncated kernel32 override record header";
            return false;
        }
        const uint32_t iatRva = readLe32(data + cursor + 0u);
        const uint16_t compatOrdinal = readLe16(data + cursor + 4u);
        const uint16_t nameLen = readLe16(data + cursor + 6u);
        cursor += kKernel32RecordHeaderSize;
        if (!validateKernel32Header(iatRva, compatOrdinal, nameLen, i, expectedExtendedSizeOfImage, err)) return false;
        if (size - cursor < nameLen) {
            err = "olpatch: truncated kernel32 override exportName";
            return false;
        }
        if (!validateKernel32NameBytes(data + cursor, nameLen, i, err)) return false;
        nameOffsets.push_back(tmp.kernel32NameStorage_.size());
        const size_t baseOff = tmp.kernel32NameStorage_.size();
        tmp.kernel32NameStorage_.resize(baseOff + nameLen + 1u);
        std::memcpy(tmp.kernel32NameStorage_.data() + baseOff, data + cursor, nameLen);
        tmp.kernel32NameStorage_[baseOff + nameLen] = '\0';
        cursor += nameLen;

        tmp.kernel32Overrides_[i].iatRva = iatRva;
        tmp.kernel32Overrides_[i].compatOrdinal = compatOrdinal;
        tmp.kernel32Overrides_[i].exportName = nullptr;
    }

    // Wire exportName pointers after kernel32NameStorage_ stops growing so no reallocation invalidates them.
    for (size_t i = 0; i < kernel32OverrideCount; ++i) {
        tmp.kernel32Overrides_[i].exportName = tmp.kernel32NameStorage_.data() + nameOffsets[i];
    }

    if (cursor != size) {
        err = "olpatch: unexpected trailing bytes";
        return false;
    }

    tmp.fileSha256Hex_ = fileSha256Hex;
    tmp.loaded_ = true;
    out = std::move(tmp);
    return true;
}

bool loadPatchTableFromFile(const std::filesystem::path& path, LoadedPatchTable& out, std::string& err,
                            std::string_view expectedFileSha256Hex) {
    out.clear();
    err.clear();

    std::error_code ec;
    const bool isReg = std::filesystem::is_regular_file(path, ec);
    if (ec || !isReg) {
        err = "olpatch: path is not a regular file";
        return false;
    }

    const uintmax_t hintedSize = std::filesystem::file_size(path, ec);
    if (!ec && hintedSize > kOlPatchMaxFileSize) {
        err = "olpatch: file exceeds maximum allowed size";
        return false;
    }

    std::ifstream file(path, std::ios::binary);
    if (!file) {
        err = "olpatch: failed to open file";
        return false;
    }

    std::vector<uint8_t> bytes;
    if (!ec && hintedSize > 0u) {
        bytes.reserve(static_cast<size_t>(hintedSize));
    }

    constexpr size_t kChunkSize = 16u * 1024u;
    std::array<uint8_t, kChunkSize> chunk{};
    while (true) {
        file.read(reinterpret_cast<char*>(chunk.data()), static_cast<std::streamsize>(chunk.size()));
        const std::streamsize gotSigned = file.gcount();
        if (gotSigned < 0) {
            err = "olpatch: file read error";
            return false;
        }
        const size_t got = static_cast<size_t>(gotSigned);
        if (got > 0u) {
            if (got > kOlPatchMaxFileSize - bytes.size()) {
                err = "olpatch: file exceeds maximum allowed size";
                return false;
            }
            bytes.insert(bytes.end(), chunk.data(), chunk.data() + got);
        }
        if (file.bad()) {
            err = "olpatch: file stream I/O error";
            return false;
        }
        if (file.eof()) break;
        if (file.fail()) {
            err = "olpatch: file read failed";
            return false;
        }
    }

    return loadPatchTableFromBytes(bytes.data(), bytes.size(), out, err, expectedFileSha256Hex);
}

bool serializePatchTableToBytes(const PatchTable& table, std::vector<uint8_t>& out, std::string& err) {
    out.clear();
    err.clear();

    if (table.excludedSiteCount != 0u) {
        err = "olpatch: cannot serialize table with non-zero excludedSiteCount";
        return false;
    }
    constexpr size_t kMaxU32 = static_cast<size_t>(std::numeric_limits<uint32_t>::max());
    if (table.thunkSlotCount > kMaxU32 || table.caveSize > kMaxU32 || table.caveRelocCount > kMaxU32 ||
        table.bytePatchCount > kMaxU32 || table.byteBlobSize > kMaxU32 || table.textRelocCount > kMaxU32 ||
        table.ptrSlotPatchCount > kMaxU32) {
        err = "olpatch: section count exceeds uint32_t range";
        return false;
    }
    if (table.kernel32OverrideCount > kOlPatchMaxKernel32Overrides) {
        err = "olpatch: kernel32OverrideCount exceeds maximum cap";
        return false;
    }
    if (table.thunkSlotCount > 0u && table.thunkSlots == nullptr) {
        err = "olpatch: thunkSlots is null";
        return false;
    }
    if (table.caveSize > 0u && table.caveBytes == nullptr) {
        err = "olpatch: caveBytes is null";
        return false;
    }
    if (table.caveRelocCount > 0u && table.caveRelocs == nullptr) {
        err = "olpatch: caveRelocs is null";
        return false;
    }
    if (table.bytePatchCount > 0u && table.bytePatches == nullptr) {
        err = "olpatch: bytePatches is null";
        return false;
    }
    if (table.byteBlobSize > 0u && (table.cleanBytes == nullptr || table.patchBytes == nullptr)) {
        err = "olpatch: cleanBytes or patchBytes is null";
        return false;
    }
    if (table.textRelocCount > 0u && table.textRelocs == nullptr) {
        err = "olpatch: textRelocs is null";
        return false;
    }
    if (table.ptrSlotPatchCount > 0u && table.ptrSlotPatches == nullptr) {
        err = "olpatch: ptrSlotPatches is null";
        return false;
    }
    if (table.kernel32OverrideCount > 0u && table.kernel32Overrides == nullptr) {
        err = "olpatch: kernel32Overrides is null";
        return false;
    }

    const uint32_t thunkSlotCount = static_cast<uint32_t>(table.thunkSlotCount);
    const uint32_t caveSize = static_cast<uint32_t>(table.caveSize);
    const uint32_t caveRelocCount = static_cast<uint32_t>(table.caveRelocCount);
    const uint32_t bytePatchCount = static_cast<uint32_t>(table.bytePatchCount);
    const uint32_t byteBlobSize = static_cast<uint32_t>(table.byteBlobSize);
    const uint32_t textRelocCount = static_cast<uint32_t>(table.textRelocCount);
    const uint32_t ptrSlotPatchCount = static_cast<uint32_t>(table.ptrSlotPatchCount);
    const uint32_t kernel32OverrideCount = static_cast<uint32_t>(table.kernel32OverrideCount);

    uint16_t prevOrdinal = 0u;
    for (size_t i = 0; i < table.thunkSlotCount; ++i) {
        if (!validateThunkSlot(table.thunkSlots[i], i, i > 0u, prevOrdinal, err)) return false;
        prevOrdinal = table.thunkSlots[i].ordinal;
    }
    for (size_t i = 0; i < table.caveRelocCount; ++i) {
        if (!validateCaveReloc(table.caveRelocs[i], i, caveSize, table.expectedExtendedSizeOfImage, err)) return false;
    }
    for (size_t i = 0; i < table.bytePatchCount; ++i) {
        if (!validateBytePatch(table.bytePatches[i], i, byteBlobSize, textRelocCount,
                               table.expectedExtendedSizeOfImage, err)) {
            return false;
        }
    }
    for (size_t i = 0; i < table.textRelocCount; ++i) {
        if (!validateTextReloc(table.textRelocs[i], i, table.thunkSlots, table.thunkSlotCount,
                               caveSize, table.expectedExtendedSizeOfImage, err)) {
            return false;
        }
    }
    if (!validateBytePatchRelocOffsets(table.bytePatches, table.bytePatchCount, table.textRelocs, err)) return false;
    for (size_t i = 0; i < table.ptrSlotPatchCount; ++i) {
        if (!validatePtrSlotPatch(table.ptrSlotPatches[i], i, table.thunkSlots, table.thunkSlotCount,
                                  table.expectedExtendedSizeOfImage, err)) {
            return false;
        }
    }

    uint64_t k32SectionBytes = 0u;
    std::vector<size_t> k32NameLens;
    k32NameLens.reserve(table.kernel32OverrideCount);
    for (size_t i = 0; i < table.kernel32OverrideCount; ++i) {
        const Kernel32IatOverride& k = table.kernel32Overrides[i];
        if (k.exportName == nullptr) {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "olpatch: kernel32Override[%zu] has null exportName", i);
            err = buf;
            return false;
        }
        const size_t nameLen = std::strlen(k.exportName);
        if (!validateKernel32Header(k.iatRva, k.compatOrdinal, nameLen, i, table.expectedExtendedSizeOfImage, err)) {
            return false;
        }
        if (!validateKernel32NameBytes(reinterpret_cast<const uint8_t*>(k.exportName), nameLen, i, err)) return false;
        k32NameLens.push_back(nameLen);
        k32SectionBytes += kKernel32RecordHeaderSize + nameLen;
    }

    const uint64_t totalSize = static_cast<uint64_t>(kOlPatchHeaderSize) +
                               static_cast<uint64_t>(thunkSlotCount) * kThunkSlotWireSize +
                               static_cast<uint64_t>(caveSize) +
                               static_cast<uint64_t>(caveRelocCount) * kCaveRelocWireSize +
                               static_cast<uint64_t>(bytePatchCount) * kBytePatchWireSize +
                               static_cast<uint64_t>(byteBlobSize) * 2u +
                               static_cast<uint64_t>(textRelocCount) * kTextRelocWireSize +
                               static_cast<uint64_t>(ptrSlotPatchCount) * kPtrSlotPatchWireSize +
                               k32SectionBytes;
    if (totalSize > kOlPatchMaxFileSize) {
        err = "olpatch: serialized payload exceeds maximum allowed file size";
        return false;
    }

    std::vector<uint8_t> buf;
    buf.reserve(static_cast<size_t>(totalSize));

    buf.insert(buf.end(), kOlPatchMagic, kOlPatchMagic + sizeof(kOlPatchMagic));
    appendLe32(buf, kOlPatchVersion);
    appendLe32(buf, 0u);
    appendLe32(buf, kOlPatchHeaderSize);
    appendLe32(buf, table.expectedTimeDateStamp);
    appendLe32(buf, table.expectedSizeOfImage);
    appendLe32(buf, table.expectedExtendedSizeOfImage);
    appendLe32(buf, table.overlaySectionRva);
    appendLe32(buf, table.overlaySectionSize);
    appendLe32(buf, table.iatBaseRva);
    appendLe32(buf, table.auxDataBaseRva);
    appendLe32(buf, table.caveBaseRva);
    appendLe32(buf, table.excludedSiteCount);
    appendLe32(buf, thunkSlotCount);
    appendLe32(buf, caveSize);
    appendLe32(buf, caveRelocCount);
    appendLe32(buf, bytePatchCount);
    appendLe32(buf, byteBlobSize);
    appendLe32(buf, textRelocCount);
    appendLe32(buf, ptrSlotPatchCount);
    appendLe32(buf, kernel32OverrideCount);
    appendLe32(buf, 0u);
    buf.insert(buf.end(), kContentSha256Size, 0u);

    for (size_t i = 0; i < table.thunkSlotCount; ++i) {
        const ThunkSlotMeta& slot = table.thunkSlots[i];
        appendLe16(buf, slot.ordinal);
        appendLe16(buf, slot.iatOffset);
        appendLe16(buf, slot.thunkOffset);
        appendLe16(buf, slot.reserved);
    }

    if (table.caveSize > 0u) {
        buf.insert(buf.end(), table.caveBytes, table.caveBytes + table.caveSize);
    }

    for (size_t i = 0; i < table.caveRelocCount; ++i) {
        const CaveReloc& reloc = table.caveRelocs[i];
        appendLe16(buf, reloc.dispOffset);
        appendLe16(buf, reloc.nextInsnOffset);
        appendLe32(buf, reloc.targetImageRva);
    }

    for (size_t i = 0; i < table.bytePatchCount; ++i) {
        const BytePatchEntry& entry = table.bytePatches[i];
        appendLe32(buf, entry.rva);
        appendLe32(buf, entry.blobOffset);
        appendLe16(buf, entry.length);
        appendLe16(buf, entry.relocStart);
        appendLe16(buf, entry.relocCount);
        buf.push_back(entry.sectionKind);
        buf.push_back(entry.reserved);
    }

    if (table.byteBlobSize > 0u) {
        buf.insert(buf.end(), table.cleanBytes, table.cleanBytes + table.byteBlobSize);
        buf.insert(buf.end(), table.patchBytes, table.patchBytes + table.byteBlobSize);
    }

    for (size_t i = 0; i < table.textRelocCount; ++i) {
        const RelocEntry& reloc = table.textRelocs[i];
        appendLe16(buf, reloc.offsetInPatch);
        buf.push_back(reloc.kind);
        buf.push_back(reloc.reserved);
        appendLe32(buf, reloc.nextInsnRva);
        appendLe32(buf, reloc.targetIndex);
    }

    for (size_t i = 0; i < table.ptrSlotPatchCount; ++i) {
        const PtrSlotPatch& patch = table.ptrSlotPatches[i];
        appendLe32(buf, patch.slotRva);
        appendLe32(buf, patch.expectedOrigRva);
        appendLe16(buf, patch.slotIndex);
        buf.push_back(patch.sectionKind);
        buf.push_back(patch.reserved);
    }

    for (size_t i = 0; i < table.kernel32OverrideCount; ++i) {
        const Kernel32IatOverride& k = table.kernel32Overrides[i];
        const size_t nameLen = k32NameLens[i];
        appendLe32(buf, k.iatRva);
        appendLe16(buf, k.compatOrdinal);
        appendLe16(buf, static_cast<uint16_t>(nameLen));
        const auto* nameBytes = reinterpret_cast<const uint8_t*>(k.exportName);
        buf.insert(buf.end(), nameBytes, nameBytes + nameLen);
    }

    uint8_t digest[kContentSha256Size]{};
    computeContentSha256(buf.data(), buf.size(), digest);
    std::memcpy(buf.data() + kContentSha256Offset, digest, kContentSha256Size);

    out = std::move(buf);
    return true;
}

}  // namespace olp::clean91923
