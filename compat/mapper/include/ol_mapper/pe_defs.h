/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef OL_MAPPER_PE_DEFS_H
#define OL_MAPPER_PE_DEFS_H

#include <cstddef>
#include <cstdint>

namespace ol::mapper {

inline constexpr uint16_t kDosMagic       = 0x5A4D;
inline constexpr uint32_t kNtSignature    = 0x00004550;
inline constexpr uint16_t kMachineAmd64   = 0x8664;
inline constexpr uint16_t kPe64Magic      = 0x020B;

inline constexpr uint32_t kMinSectionAlignment = 0x1000;
inline constexpr uint32_t kMaxSectionAlignment = 0x10000;
inline constexpr uint32_t kMinFileAlignment    = 0x200;
inline constexpr uint32_t kMaxFileAlignment    = 0x10000;
inline constexpr uint32_t kMaxSizeOfImage      = 0x80000000u;
inline constexpr uint32_t kImageBaseAlign      = 0x10000;
inline constexpr uint16_t kMaxSections         = 96;
inline constexpr uint16_t kMaxRvaAndSizes      = 16;
inline constexpr uint16_t kMinOptHeaderSize    = 112;

inline constexpr int kDirEntryImport      = 1;
inline constexpr int kDirEntryException   = 3;
inline constexpr int kDirEntryBaseReloc   = 5;
inline constexpr int kDirEntryTls         = 9;
inline constexpr int kDirEntryDelayImport = 13;

inline constexpr uint16_t kRelocAbsolute = 0;
inline constexpr uint16_t kRelocHigh     = 1;
inline constexpr uint16_t kRelocLow      = 2;
inline constexpr uint16_t kRelocHighLow  = 3;
inline constexpr uint16_t kRelocDir64    = 10;

inline constexpr uint32_t kScnMemExecute    = 0x20000000u;
inline constexpr uint32_t kScnMemRead       = 0x40000000u;
inline constexpr uint32_t kScnMemWrite      = 0x80000000u;
inline constexpr uint32_t kScnMemNotCached  = 0x04000000u;
inline constexpr uint32_t kScnAlignMask     = 0x00F00000u;
inline constexpr uint32_t kScnAlignShift    = 20;

inline constexpr uint64_t kImportOrdinalFlag64 = 1ULL << 63;

#pragma pack(push, 1)

struct DosHeader {
    uint16_t e_magic;
    uint16_t e_cblp;
    uint16_t e_cp;
    uint16_t e_crlc;
    uint16_t e_cparhdr;
    uint16_t e_minalloc;
    uint16_t e_maxalloc;
    uint16_t e_ss;
    uint16_t e_sp;
    uint16_t e_csum;
    uint16_t e_ip;
    uint16_t e_cs;
    uint16_t e_lfarlc;
    uint16_t e_ovno;
    uint16_t e_res[4];
    uint16_t e_oemid;
    uint16_t e_oeminfo;
    uint16_t e_res2[10];
    int32_t  e_lfanew;
};

struct CoffFileHeader {
    uint16_t Machine;
    uint16_t NumberOfSections;
    uint32_t TimeDateStamp;
    uint32_t PointerToSymbolTable;
    uint32_t NumberOfSymbols;
    uint16_t SizeOfOptionalHeader;
    uint16_t Characteristics;
};

struct DataDirectory {
    uint32_t VirtualAddress;
    uint32_t Size;
};

struct OptionalHeader64 {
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
    DataDirectory DataDirectories[16];
};

struct SectionHeader {
    char     Name[8];
    uint32_t VirtualSize;
    uint32_t VirtualAddress;
    uint32_t SizeOfRawData;
    uint32_t PointerToRawData;
    uint32_t PointerToRelocations;
    uint32_t PointerToLinenumbers;
    uint16_t NumberOfRelocations;
    uint16_t NumberOfLinenumbers;
    uint32_t Characteristics;
};

struct ImportDescriptor {
    uint32_t OriginalFirstThunk;
    uint32_t TimeDateStamp;
    uint32_t ForwarderChain;
    uint32_t Name;
    uint32_t FirstThunk;
};

struct BaseRelocBlock {
    uint32_t VirtualAddress;
    uint32_t SizeOfBlock;
};

struct DelayLoadDescriptor {
    uint32_t Attributes;
    uint32_t DllNameRVA;
    uint32_t ModuleHandleRVA;
    uint32_t ImportAddressTableRVA;
    uint32_t ImportNameTableRVA;
    uint32_t BoundImportAddressTableRVA;
    uint32_t UnloadInformationTableRVA;
    uint32_t TimeDateStamp;
};

struct RuntimeFunction {
    uint32_t BeginAddress;
    uint32_t EndAddress;
    uint32_t UnwindInfoAddress;
};

struct TlsDirectory64 {
    uint64_t StartAddressOfRawData;
    uint64_t EndAddressOfRawData;
    uint64_t AddressOfIndex;
    uint64_t AddressOfCallBacks;
    uint32_t SizeOfZeroFill;
    uint32_t Characteristics;
};

#pragma pack(pop)

struct ParsedImage {
    DosHeader          dos{};
    CoffFileHeader     coff{};
    OptionalHeader64   opt{};
    SectionHeader      sections[kMaxSections]{};
    uint16_t           numSections{};
    uint64_t           fileSize{};
};

} // namespace ol::mapper

#endif
