// Declarative runtime patch & in-image .olovl table for d2r-91923-clean.exe.
#pragma once

#include <cstddef>
#include <cstdint>

namespace olp::clean91923 {

inline constexpr uint16_t kNoThunk = 0xFFFFu;

enum class RelocKind : uint8_t {
    Rip32ToCompatIat = 0,  // int32_t: (imageBase + iatBaseRva + thunkSlots[targetIndex].iatOffset) - (imageBase + nextInsnRva)
    Rip32ToThunk     = 1,  // int32_t: (imageBase + iatBaseRva + thunkSlots[targetIndex].thunkOffset) - (imageBase + nextInsnRva)
    Rip32ToCave      = 2,  // int32_t: (imageBase + caveBaseRva + targetIndex) - (imageBase + nextInsnRva)
    ImageRel32ToCave = 3,  // uint32_t: caveBaseRva + targetIndex (unsigned switch jmptbl)
};

// In-scope overlay IAT & 6-byte thunk offsets relative to iatBaseRva (excluded ordinals are omitted).
struct ThunkSlotMeta {
    uint16_t ordinal;     // OpenLoaderCompatCore.dll export ordinal
    uint16_t iatOffset;   // byte offset from iatBaseRva to 8-byte IAT slot
    uint16_t thunkOffset; // byte offset from iatBaseRva to 6-byte `ff 25 <disp32>` thunk, or kNoThunk
    uint16_t reserved;
};

// Verified contiguous byte patch inside .text (sectionKind == 0) or .data (sectionKind == 1).
struct BytePatchEntry {
    uint32_t rva;          // target RVA in mapped image
    uint32_t blobOffset;   // byte offset into cleanBytes and patchBytes (same length)
    uint16_t length;       // byte length (>= 1)
    uint16_t relocStart;   // start index in textRelocs (0 if relocCount == 0)
    uint16_t relocCount;   // number of RelocEntry items for this patch
    uint8_t  sectionKind;  // 0 = .text, 1 = .data
    uint8_t  reserved;
};

struct RelocEntry {
    uint16_t offsetInPatch; // byte offset inside BytePatchEntry where 4-byte disp/rva is written
    uint8_t  kind;          // RelocKind
    uint8_t  reserved;
    uint32_t nextInsnRva;   // RVA of next instruction (for Rip32*); 0 for ImageRel32ToCave
    uint32_t targetIndex;   // index into thunkSlots (for CompatIat/Thunk) or byte offset in cave (for Cave)
};

// Relocation inside the contiguous cave blob targeting the mapped clean image (.text/.rdata/.data).
struct CaveReloc {
    uint16_t dispOffset;     // byte offset in caveBytes where int32_t is written
    uint16_t nextInsnOffset; // byte offset in caveBytes of next instruction
    uint32_t targetImageRva; // RVA in mapped clean image
};

// 64-bit pointer slot write in .rdata (sectionKind 0) or .data (sectionKind 1) targeting a thunk slot.
struct PtrSlotPatch {
    uint32_t slotRva;         // 8-byte aligned slot RVA
    uint32_t expectedOrigRva; // 0 if clean slot must be NULL; else clean slot must equal imageBase + expectedOrigRva
    uint16_t slotIndex;       // index into thunkSlots (must have thunkOffset != kNoThunk)
    uint8_t  sectionKind;     // 0 = .rdata, 1 = .data
    uint8_t  reserved;
};

// Intercepted KERNEL32.dll IAT slot in .rdata -> OpenLoaderCompatCore.dll export.
struct Kernel32IatOverride {
    uint32_t    iatRva;        // RVA in .rdata
    uint16_t    compatOrdinal; // ordinal in OpenLoaderCompatCore.dll (informational)
    const char* exportName;    // e.g. "GetCommandLineW"
};

struct PatchTable {
    uint32_t expectedTimeDateStamp;        // 0x69a774a9
    uint32_t expectedSizeOfImage;          // 0x03e27000 (stock clean PE SizeOfImage)
    uint32_t expectedExtendedSizeOfImage;  // 0x03e2f000 (runtime BSS .olovl extended SizeOfImage)
    uint32_t overlaySectionRva;            // 0x03e27000
    uint32_t overlaySectionSize;           // 0x00008000
    uint32_t iatBaseRva;                   // 0x03e29000
    uint32_t auxDataBaseRva;               // 0x03e2c000
    uint32_t caveBaseRva;                  // 0x03e2d000
    uint32_t excludedSiteCount;            // MUST be 0 (hard invariant)

    const ThunkSlotMeta*       thunkSlots;        // sorted by ordinal, unique in-scope entries
    size_t                     thunkSlotCount;

    const uint8_t*             caveBytes;         // contiguous cave bytes (excluded caves padded with 0xCC)
    size_t                     caveSize;
    const CaveReloc*           caveRelocs;
    size_t                     caveRelocCount;

    const uint8_t*             cleanBytes;        // concatenated expected clean bytes
    const uint8_t*             patchBytes;        // concatenated patched bytes (pre-reloc)
    size_t                     byteBlobSize;

    const BytePatchEntry*      bytePatches;       // .text + .data byte patches
    size_t                     bytePatchCount;
    const RelocEntry*          textRelocs;
    size_t                     textRelocCount;

    const PtrSlotPatch*        ptrSlotPatches;    // .rdata + .data 64-bit pointer slots
    size_t                     ptrSlotPatchCount;

    const Kernel32IatOverride* kernel32Overrides; // intercepted KERNEL32.dll IAT slots
    size_t                     kernel32OverrideCount;
};

}  // namespace olp::clean91923
