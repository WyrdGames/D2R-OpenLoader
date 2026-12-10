/*
 * handoff.hpp — Clean-room D2RCore handoff group (Group 01) internals.
 *
 * PE64 structure definitions, module state and registration entry point
 * for the three launcher handoff exports.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#ifndef OPENLOADER_COMPAT_D2RCORE_HANDOFF_HPP
#define OPENLOADER_COMPAT_D2RCORE_HANDOFF_HPP

#include "openloader/compat/d2rcore_seam.h"

#include <cstdint>
#include <string>

namespace ol::cr::handoff {

/* ── PE64 structure definitions (cross-platform) ─────────────────────── */

#pragma pack(push, 1)

struct DosHeader {
    uint16_t e_magic;
    uint8_t  pad[0x3A];
    uint32_t e_lfanew;
};
static_assert(sizeof(DosHeader) == 0x40);

struct PeFileHeader {
    uint16_t Machine;
    uint16_t NumberOfSections;
    uint32_t TimeDateStamp;
    uint32_t PointerToSymbolTable;
    uint32_t NumberOfSymbols;
    uint16_t SizeOfOptionalHeader;
    uint16_t Characteristics;
};
static_assert(sizeof(PeFileHeader) == 20);

struct PeDataDirectory {
    uint32_t VirtualAddress;
    uint32_t Size;
};
static_assert(sizeof(PeDataDirectory) == 8);

struct PeOptionalHeader64 {
    uint16_t Magic;
    uint8_t  MajorLinkerVersion;
    uint8_t  MinorLinkerVersion;
    uint32_t SizeOfCode;
    uint32_t SizeOfInitializedData;
    uint32_t SizeOfUninitializedData;
    uint32_t AddressOfEntryPoint;
    uint32_t BaseOfCode;
    uint64_t ImageBase;
    uint32_t SectionAlignment;
    uint32_t FileAlignment;
    uint16_t MajorOperatingSystemVersion;
    uint16_t MinorOperatingSystemVersion;
    uint16_t MajorImageVersion;
    uint16_t MinorImageVersion;
    uint16_t MajorSubsystemVersion;
    uint16_t MinorSubsystemVersion;
    uint32_t Win32VersionValue;
    uint32_t SizeOfImage;
    uint32_t SizeOfHeaders;
    uint32_t CheckSum;
    uint16_t Subsystem;
    uint16_t DllCharacteristics;
    uint64_t SizeOfStackReserve;
    uint64_t SizeOfStackCommit;
    uint64_t SizeOfHeapReserve;
    uint64_t SizeOfHeapCommit;
    uint32_t LoaderFlags;
    uint32_t NumberOfRvaAndSizes;
};
static_assert(sizeof(PeOptionalHeader64) == 112);

struct PeTlsDirectory64 {
    uint64_t StartAddressOfRawData;
    uint64_t EndAddressOfRawData;
    uint64_t AddressOfIndex;
    uint64_t AddressOfCallBacks;
    uint32_t SizeOfZeroFill;
    uint32_t Characteristics;
};
static_assert(sizeof(PeTlsDirectory64) == 40);

#pragma pack(pop)

constexpr uint16_t DOS_MAGIC       = 0x5A4D;
constexpr uint32_t NT_SIGNATURE    = 0x00004550;
constexpr uint16_t OPT_MAGIC_PE32P = 0x020B;
constexpr uint16_t OPT_MAGIC_PE32  = 0x010B;
constexpr uint32_t NUM_DATA_DIRS   = 16;
constexpr uint32_t TLS_DIR_INDEX   = 9;
constexpr size_t   NT_HEADERS_SIZE = 4 + sizeof(PeFileHeader)
                                       + sizeof(PeOptionalHeader64)
                                       + NUM_DATA_DIRS * sizeof(PeDataDirectory);

/* ── Module state ────────────────────────────────────────────────────── */

struct State {
    bool prepared    = false;
    bool initialized = false;

    void*        game_base   = nullptr;
    uint64_t     image_size  = 0;
    std::wstring game_path;
    uint32_t     tls_dir_rva = 0;

    const ol_cr_bindings_t* bindings = nullptr;

    int  plugins_found   = 0;
    int  plugins_loaded  = 0;
    int  patches_applied = 0;
    int  patches_total   = 0;
    bool mod_dir_scanned = false;
    std::string active_mod;
};

State& state();
void   reset_state();

// True when `index` is the static TLS host's index, or without the host has a block on this thread; tests substitute their own.
using TlsIndexCheck = bool (*)(uint32_t index);
void set_tls_index_check(TlsIndexCheck check);

} // namespace ol::cr::handoff

#ifdef __cplusplus
extern "C" {
#endif

void ol_cr_register_handoff(ol_cr_export_table_t* exports,
                            const ol_cr_bindings_t* bindings);

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_COMPAT_D2RCORE_HANDOFF_HPP */
