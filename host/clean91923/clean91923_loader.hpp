// Binary .olpatch loader/serializer interface and owning storage for clean91923 PatchTable.
#pragma once

#include "clean91923_table.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace olp::clean91923 {

inline constexpr uint8_t kOlPatchMagic[4] = {'O', 'L', 'P', 'T'};
inline constexpr uint32_t kOlPatchVersion = 1u;
inline constexpr uint32_t kOlPatchHeaderSize = 120u;
inline constexpr size_t kOlPatchMaxFileSize = 16u * 1024u * 1024u;
inline constexpr uint32_t kOlPatchMaxKernel32Overrides = 64u;

class LoadedPatchTable {
public:
    LoadedPatchTable() = default;
    LoadedPatchTable(const LoadedPatchTable&) = delete;
    LoadedPatchTable& operator=(const LoadedPatchTable&) = delete;

    LoadedPatchTable(LoadedPatchTable&& other) noexcept
        : expectedTimeDateStamp_(std::exchange(other.expectedTimeDateStamp_, 0u)),
          expectedSizeOfImage_(std::exchange(other.expectedSizeOfImage_, 0u)),
          expectedExtendedSizeOfImage_(std::exchange(other.expectedExtendedSizeOfImage_, 0u)),
          overlaySectionRva_(std::exchange(other.overlaySectionRva_, 0u)),
          overlaySectionSize_(std::exchange(other.overlaySectionSize_, 0u)),
          iatBaseRva_(std::exchange(other.iatBaseRva_, 0u)),
          auxDataBaseRva_(std::exchange(other.auxDataBaseRva_, 0u)),
          caveBaseRva_(std::exchange(other.caveBaseRva_, 0u)),
          excludedSiteCount_(std::exchange(other.excludedSiteCount_, 0u)),
          thunkSlots_(std::move(other.thunkSlots_)),
          caveBytes_(std::move(other.caveBytes_)),
          caveRelocs_(std::move(other.caveRelocs_)),
          bytePatches_(std::move(other.bytePatches_)),
          cleanBytes_(std::move(other.cleanBytes_)),
          patchBytes_(std::move(other.patchBytes_)),
          textRelocs_(std::move(other.textRelocs_)),
          ptrSlotPatches_(std::move(other.ptrSlotPatches_)),
          kernel32Overrides_(std::move(other.kernel32Overrides_)),
          kernel32NameStorage_(std::move(other.kernel32NameStorage_)),
          fileSha256Hex_(std::move(other.fileSha256Hex_)),
          loaded_(std::exchange(other.loaded_, false)) {}

    LoadedPatchTable& operator=(LoadedPatchTable&& other) noexcept {
        if (this == &other) return *this;
        expectedTimeDateStamp_ = std::exchange(other.expectedTimeDateStamp_, 0u);
        expectedSizeOfImage_ = std::exchange(other.expectedSizeOfImage_, 0u);
        expectedExtendedSizeOfImage_ = std::exchange(other.expectedExtendedSizeOfImage_, 0u);
        overlaySectionRva_ = std::exchange(other.overlaySectionRva_, 0u);
        overlaySectionSize_ = std::exchange(other.overlaySectionSize_, 0u);
        iatBaseRva_ = std::exchange(other.iatBaseRva_, 0u);
        auxDataBaseRva_ = std::exchange(other.auxDataBaseRva_, 0u);
        caveBaseRva_ = std::exchange(other.caveBaseRva_, 0u);
        excludedSiteCount_ = std::exchange(other.excludedSiteCount_, 0u);
        thunkSlots_ = std::move(other.thunkSlots_);
        caveBytes_ = std::move(other.caveBytes_);
        caveRelocs_ = std::move(other.caveRelocs_);
        bytePatches_ = std::move(other.bytePatches_);
        cleanBytes_ = std::move(other.cleanBytes_);
        patchBytes_ = std::move(other.patchBytes_);
        textRelocs_ = std::move(other.textRelocs_);
        ptrSlotPatches_ = std::move(other.ptrSlotPatches_);
        kernel32Overrides_ = std::move(other.kernel32Overrides_);
        kernel32NameStorage_ = std::move(other.kernel32NameStorage_);
        fileSha256Hex_ = std::move(other.fileSha256Hex_);
        loaded_ = std::exchange(other.loaded_, false);
        return *this;
    }

    bool loaded() const noexcept { return loaded_; }

    PatchTable view() const noexcept {
        PatchTable t{};
        if (!loaded_) return t;
        t.expectedTimeDateStamp = expectedTimeDateStamp_;
        t.expectedSizeOfImage = expectedSizeOfImage_;
        t.expectedExtendedSizeOfImage = expectedExtendedSizeOfImage_;
        t.overlaySectionRva = overlaySectionRva_;
        t.overlaySectionSize = overlaySectionSize_;
        t.iatBaseRva = iatBaseRva_;
        t.auxDataBaseRva = auxDataBaseRva_;
        t.caveBaseRva = caveBaseRva_;
        t.excludedSiteCount = excludedSiteCount_;
        t.thunkSlots = thunkSlots_.empty() ? nullptr : thunkSlots_.data();
        t.thunkSlotCount = thunkSlots_.size();
        t.caveBytes = caveBytes_.empty() ? nullptr : caveBytes_.data();
        t.caveSize = caveBytes_.size();
        t.caveRelocs = caveRelocs_.empty() ? nullptr : caveRelocs_.data();
        t.caveRelocCount = caveRelocs_.size();
        t.cleanBytes = cleanBytes_.empty() ? nullptr : cleanBytes_.data();
        t.patchBytes = patchBytes_.empty() ? nullptr : patchBytes_.data();
        t.byteBlobSize = cleanBytes_.size();
        t.bytePatches = bytePatches_.empty() ? nullptr : bytePatches_.data();
        t.bytePatchCount = bytePatches_.size();
        t.textRelocs = textRelocs_.empty() ? nullptr : textRelocs_.data();
        t.textRelocCount = textRelocs_.size();
        t.ptrSlotPatches = ptrSlotPatches_.empty() ? nullptr : ptrSlotPatches_.data();
        t.ptrSlotPatchCount = ptrSlotPatches_.size();
        t.kernel32Overrides = kernel32Overrides_.empty() ? nullptr : kernel32Overrides_.data();
        t.kernel32OverrideCount = kernel32Overrides_.size();
        return t;
    }

    const std::string& fileSha256Hex() const noexcept { return fileSha256Hex_; }

    void clear() noexcept {
        expectedTimeDateStamp_ = 0u;
        expectedSizeOfImage_ = 0u;
        expectedExtendedSizeOfImage_ = 0u;
        overlaySectionRva_ = 0u;
        overlaySectionSize_ = 0u;
        iatBaseRva_ = 0u;
        auxDataBaseRva_ = 0u;
        caveBaseRva_ = 0u;
        excludedSiteCount_ = 0u;
        thunkSlots_.clear();
        caveBytes_.clear();
        caveRelocs_.clear();
        bytePatches_.clear();
        cleanBytes_.clear();
        patchBytes_.clear();
        textRelocs_.clear();
        ptrSlotPatches_.clear();
        kernel32Overrides_.clear();
        kernel32NameStorage_.clear();
        fileSha256Hex_.clear();
        loaded_ = false;
    }

private:
    friend bool loadPatchTableFromBytes(const uint8_t* data, size_t size, LoadedPatchTable& out, std::string& err,
                                        std::string_view expectedFileSha256Hex);
    friend bool loadPatchTableFromFile(const std::filesystem::path& path, LoadedPatchTable& out, std::string& err,
                                       std::string_view expectedFileSha256Hex);

    uint32_t expectedTimeDateStamp_ = 0u;
    uint32_t expectedSizeOfImage_ = 0u;
    uint32_t expectedExtendedSizeOfImage_ = 0u;
    uint32_t overlaySectionRva_ = 0u;
    uint32_t overlaySectionSize_ = 0u;
    uint32_t iatBaseRva_ = 0u;
    uint32_t auxDataBaseRva_ = 0u;
    uint32_t caveBaseRva_ = 0u;
    uint32_t excludedSiteCount_ = 0u;
    std::vector<ThunkSlotMeta> thunkSlots_;
    std::vector<uint8_t> caveBytes_;
    std::vector<CaveReloc> caveRelocs_;
    std::vector<BytePatchEntry> bytePatches_;
    std::vector<uint8_t> cleanBytes_;
    std::vector<uint8_t> patchBytes_;
    std::vector<RelocEntry> textRelocs_;
    std::vector<PtrSlotPatch> ptrSlotPatches_;
    std::vector<Kernel32IatOverride> kernel32Overrides_;
    // Single contiguous NUL-terminated buffer so exportName pointers survive std::vector moves.
    std::vector<char> kernel32NameStorage_;
    std::string fileSha256Hex_;
    bool loaded_ = false;
};

bool loadPatchTableFromBytes(const uint8_t* data, size_t size, LoadedPatchTable& out, std::string& err,
                             std::string_view expectedFileSha256Hex = {});

bool loadPatchTableFromFile(const std::filesystem::path& path, LoadedPatchTable& out, std::string& err,
                            std::string_view expectedFileSha256Hex = {});

bool serializePatchTableToBytes(const PatchTable& table, std::vector<uint8_t>& out, std::string& err);

}  // namespace olp::clean91923
