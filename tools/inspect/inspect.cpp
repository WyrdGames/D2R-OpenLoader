#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "sha256.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace {

struct PeView {
    std::vector<uint8_t> bytes;
    const IMAGE_DOS_HEADER* dos = nullptr;
    const IMAGE_NT_HEADERS64* nt = nullptr;
    const IMAGE_SECTION_HEADER* sections = nullptr;
    uint16_t sectionCount = 0;

    bool inBounds(size_t offset, size_t size) const {
        return offset <= bytes.size() && size <= bytes.size() - offset;
    }

    bool rvaToFileOffset(uint32_t rva, size_t& outOffset) const {
        if (rva < nt->OptionalHeader.SizeOfHeaders && rva < bytes.size()) {
            outOffset = rva;
            return true;
        }
        for (uint16_t i = 0; i < sectionCount; ++i) {
            const auto& sec = sections[i];
            const uint32_t span = (sec.Misc.VirtualSize > sec.SizeOfRawData)
                ? sec.Misc.VirtualSize
                : sec.SizeOfRawData;
            if (rva >= sec.VirtualAddress && rva < sec.VirtualAddress + span) {
                const uint32_t delta = rva - sec.VirtualAddress;
                if (delta >= sec.SizeOfRawData) {
                    return false;
                }
                const size_t fileOff = static_cast<size_t>(sec.PointerToRawData) + delta;
                if (fileOff >= bytes.size()) {
                    return false;
                }
                outOffset = fileOff;
                return true;
            }
        }
        return false;
    }

    std::string readCStringAtRva(uint32_t rva) const {
        size_t off = 0;
        if (!rvaToFileOffset(rva, off)) {
            return "<invalid>";
        }
        size_t end = off;
        while (end < bytes.size() && bytes[end] != 0 && (end - off) < 256) {
            ++end;
        }
        return std::string(reinterpret_cast<const char*>(bytes.data() + off), end - off);
    }
};

bool loadPe64(const std::string& path, PeView& view, std::string& outErr) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in.is_open()) {
        outErr = "cannot open file: " + path;
        return false;
    }
    const std::streamoff size = in.tellg();
    if (size <= 0) {
        outErr = "file is empty: " + path;
        return false;
    }
    view.bytes.resize(static_cast<size_t>(size));
    in.seekg(0, std::ios::beg);
    if (!in.read(reinterpret_cast<char*>(view.bytes.data()), size)) {
        outErr = "failed reading file: " + path;
        return false;
    }

    if (!view.inBounds(0, sizeof(IMAGE_DOS_HEADER))) {
        outErr = "file too small for DOS header";
        return false;
    }
    view.dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(view.bytes.data());
    if (view.dos->e_magic != IMAGE_DOS_SIGNATURE || view.dos->e_lfanew < 0) {
        outErr = "invalid DOS signature";
        return false;
    }

    const size_t ntOff = static_cast<size_t>(view.dos->e_lfanew);
    if (!view.inBounds(ntOff, sizeof(IMAGE_NT_HEADERS64))) {
        outErr = "NT headers out of bounds";
        return false;
    }
    view.nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(view.bytes.data() + ntOff);
    if (view.nt->Signature != IMAGE_NT_SIGNATURE) {
        outErr = "invalid PE signature";
        return false;
    }
    if (view.nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
        view.nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        outErr = "not a PE64 (AMD64 / PE32+) image";
        return false;
    }

    const size_t secOff = ntOff + offsetof(IMAGE_NT_HEADERS64, OptionalHeader) +
                          view.nt->FileHeader.SizeOfOptionalHeader;
    view.sectionCount = view.nt->FileHeader.NumberOfSections;
    if (!view.inBounds(secOff, static_cast<size_t>(view.sectionCount) * sizeof(IMAGE_SECTION_HEADER))) {
        outErr = "section headers out of bounds";
        return false;
    }
    view.sections = reinterpret_cast<const IMAGE_SECTION_HEADER*>(view.bytes.data() + secOff);
    return true;
}

void printHeaders(const PeView& view) {
    const auto& fh = view.nt->FileHeader;
    const auto& oh = view.nt->OptionalHeader;
    std::printf("[HEADERS]\n");
    std::printf("  Machine=0x%04X Sections=%u TimeDateStamp=0x%08X Characteristics=0x%04X\n",
        fh.Machine, fh.NumberOfSections, fh.TimeDateStamp, fh.Characteristics);
    std::printf("  Magic=0x%04X EntryPointRVA=0x%08X ImageBase=0x%016llX SizeOfImage=0x%08X\n",
        oh.Magic, oh.AddressOfEntryPoint, static_cast<unsigned long long>(oh.ImageBase), oh.SizeOfImage);
    std::printf("  Subsystem=%u DllCharacteristics=0x%04X FileSize=%zu\n",
        oh.Subsystem, oh.DllCharacteristics, view.bytes.size());
}

void printSections(const PeView& view) {
    std::printf("[SECTIONS] count=%u\n", view.sectionCount);
    for (uint16_t i = 0; i < view.sectionCount; ++i) {
        const auto& s = view.sections[i];
        char name[9]{};
        std::memcpy(name, s.Name, 8);
        std::printf("  %-8s VA=0x%08X VSize=0x%08X RawOff=0x%08X RawSize=0x%08X Flags=0x%08X\n",
            name, s.VirtualAddress, s.Misc.VirtualSize, s.PointerToRawData, s.SizeOfRawData, s.Characteristics);
    }
}

void printImports(const PeView& view) {
    const auto& dir = view.nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    std::printf("[IMPORTS] rva=0x%08X size=0x%08X\n", dir.VirtualAddress, dir.Size);
    if (dir.VirtualAddress == 0 || dir.Size == 0) {
        std::printf("  (none)\n");
        return;
    }
    size_t off = 0;
    if (!view.rvaToFileOffset(dir.VirtualAddress, off)) {
        std::printf("  (invalid RVA)\n");
        return;
    }
    uint32_t dllCount = 0;
    uint32_t funcTotal = 0;
    while (view.inBounds(off, sizeof(IMAGE_IMPORT_DESCRIPTOR))) {
        const auto* desc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(view.bytes.data() + off);
        if (desc->Name == 0 && desc->FirstThunk == 0) {
            break;
        }
        const std::string dllName = view.readCStringAtRva(desc->Name);
        ++dllCount;

        const uint32_t thunkRva = desc->OriginalFirstThunk ? desc->OriginalFirstThunk : desc->FirstThunk;
        size_t thunkOff = 0;
        uint32_t dllFuncs = 0;
        std::vector<std::string> sampleNames;
        if (view.rvaToFileOffset(thunkRva, thunkOff)) {
            while (view.inBounds(thunkOff, sizeof(uint64_t))) {
                uint64_t entry = 0;
                std::memcpy(&entry, view.bytes.data() + thunkOff, sizeof(entry));
                if (entry == 0) {
                    break;
                }
                ++dllFuncs;
                ++funcTotal;
                if (sampleNames.size() < 12) {
                    if (entry & IMAGE_ORDINAL_FLAG64) {
                        char ordBuf[32];
                        std::snprintf(ordBuf, sizeof(ordBuf), "#%llu",
                            static_cast<unsigned long long>(entry & 0xFFFFu));
                        sampleNames.push_back(ordBuf);
                    } else {
                        sampleNames.push_back(view.readCStringAtRva(static_cast<uint32_t>(entry) + 2u));
                    }
                }
                thunkOff += sizeof(uint64_t);
            }
        }
        std::printf("  DLL=%s funcs=%u", dllName.c_str(), dllFuncs);
        if (!sampleNames.empty()) {
            std::printf(" [");
            for (size_t i = 0; i < sampleNames.size(); ++i) {
                if (i > 0) std::printf(", ");
                std::printf("%s", sampleNames[i].c_str());
            }
            if (dllFuncs > sampleNames.size()) {
                std::printf(", ...");
            }
            std::printf("]");
        }
        std::printf("\n");
        off += sizeof(IMAGE_IMPORT_DESCRIPTOR);
    }
    std::printf("  summary: dlls=%u total_imports=%u\n", dllCount, funcTotal);
}

void printRelocs(const PeView& view) {
    const auto& dir = view.nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    std::printf("[RELOCS] rva=0x%08X size=0x%08X\n", dir.VirtualAddress, dir.Size);
    if (dir.VirtualAddress == 0 || dir.Size == 0) {
        std::printf("  (none)\n");
        return;
    }
    size_t baseOff = 0;
    if (!view.rvaToFileOffset(dir.VirtualAddress, baseOff) || !view.inBounds(baseOff, dir.Size)) {
        std::printf("  (invalid RVA or truncated)\n");
        return;
    }
    size_t pos = 0;
    uint32_t blocks = 0;
    uint32_t dir64Count = 0;
    uint32_t absCount = 0;
    uint32_t otherCount = 0;
    while (pos + sizeof(IMAGE_BASE_RELOCATION) <= dir.Size) {
        const auto* blk = reinterpret_cast<const IMAGE_BASE_RELOCATION*>(view.bytes.data() + baseOff + pos);
        if (blk->SizeOfBlock < sizeof(IMAGE_BASE_RELOCATION) || pos + blk->SizeOfBlock > dir.Size) {
            break;
        }
        ++blocks;
        const size_t entryCount = (blk->SizeOfBlock - sizeof(IMAGE_BASE_RELOCATION)) / sizeof(uint16_t);
        const auto* entries = reinterpret_cast<const uint16_t*>(
            view.bytes.data() + baseOff + pos + sizeof(IMAGE_BASE_RELOCATION));
        for (size_t i = 0; i < entryCount; ++i) {
            const uint16_t type = entries[i] >> 12;
            if (type == IMAGE_REL_BASED_DIR64) {
                ++dir64Count;
            } else if (type == IMAGE_REL_BASED_ABSOLUTE) {
                ++absCount;
            } else {
                ++otherCount;
            }
        }
        std::printf("  block pageRVA=0x%08X size=%u entries=%zu\n",
            blk->VirtualAddress, blk->SizeOfBlock, entryCount);
        pos += blk->SizeOfBlock;
    }
    std::printf("  summary: blocks=%u dir64=%u pad=%u other=%u\n",
        blocks, dir64Count, absCount, otherCount);
}

void printTls(const PeView& view) {
    const auto& dir = view.nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_TLS];
    std::printf("[TLS] rva=0x%08X size=0x%08X\n", dir.VirtualAddress, dir.Size);
    if (dir.VirtualAddress == 0 || dir.Size == 0) {
        std::printf("  (none)\n");
        return;
    }
    size_t off = 0;
    if (!view.rvaToFileOffset(dir.VirtualAddress, off) || !view.inBounds(off, sizeof(IMAGE_TLS_DIRECTORY64))) {
        std::printf("  (invalid TLS directory)\n");
        return;
    }
    const auto* tls = reinterpret_cast<const IMAGE_TLS_DIRECTORY64*>(view.bytes.data() + off);
    const uint64_t imageBase = view.nt->OptionalHeader.ImageBase;
    std::printf("  RawData=0x%016llX..0x%016llX IndexVA=0x%016llX CallbacksVA=0x%016llX\n",
        static_cast<unsigned long long>(tls->StartAddressOfRawData),
        static_cast<unsigned long long>(tls->EndAddressOfRawData),
        static_cast<unsigned long long>(tls->AddressOfIndex),
        static_cast<unsigned long long>(tls->AddressOfCallBacks));

    uint32_t cbCount = 0;
    if (tls->AddressOfCallBacks >= imageBase) {
        const uint64_t cbRva64 = tls->AddressOfCallBacks - imageBase;
        size_t cbOff = 0;
        if (cbRva64 <= 0xFFFFFFFFull && view.rvaToFileOffset(static_cast<uint32_t>(cbRva64), cbOff)) {
            while (view.inBounds(cbOff, sizeof(uint64_t))) {
                uint64_t cbVa = 0;
                std::memcpy(&cbVa, view.bytes.data() + cbOff, sizeof(cbVa));
                if (cbVa == 0) {
                    break;
                }
                const uint64_t cbTargetRva = (cbVa >= imageBase) ? (cbVa - imageBase) : 0;
                std::printf("  callback[%u] VA=0x%016llX RVA=0x%08llX\n",
                    cbCount,
                    static_cast<unsigned long long>(cbVa),
                    static_cast<unsigned long long>(cbTargetRva));
                ++cbCount;
                cbOff += sizeof(uint64_t);
                if (cbCount >= 64) {
                    break;
                }
            }
        }
    }
    std::printf("  summary: callbacks=%u\n", cbCount);
}

void printExports(const PeView& view, uint32_t hashLength) {
    const auto& dir = view.nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    std::printf("[EXPORTS] rva=0x%08X size=0x%08X\n", dir.VirtualAddress, dir.Size);
    if (dir.VirtualAddress == 0 || dir.Size == 0) {
        std::printf("  (none)\n");
        return;
    }
    size_t off = 0;
    if (!view.rvaToFileOffset(dir.VirtualAddress, off) || !view.inBounds(off, sizeof(IMAGE_EXPORT_DIRECTORY))) {
        std::printf("  (invalid export directory)\n");
        return;
    }
    const auto* exp = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(view.bytes.data() + off);
    const std::string modName = view.readCStringAtRva(exp->Name);
    std::printf("  module=%s base=%u functions=%u names=%u\n",
        modName.c_str(), exp->Base, exp->NumberOfFunctions, exp->NumberOfNames);

    size_t funcsOff = 0;
    size_t namesOff = 0;
    size_t ordsOff = 0;
    if (!view.rvaToFileOffset(exp->AddressOfFunctions, funcsOff) ||
        !view.rvaToFileOffset(exp->AddressOfNames, namesOff) ||
        !view.rvaToFileOffset(exp->AddressOfNameOrdinals, ordsOff)) {
        std::printf("  (export tables out of bounds)\n");
        return;
    }

    for (uint32_t i = 0; i < exp->NumberOfNames; ++i) {
        if (!view.inBounds(namesOff + i * sizeof(uint32_t), sizeof(uint32_t)) ||
            !view.inBounds(ordsOff + i * sizeof(uint16_t), sizeof(uint16_t))) {
            break;
        }
        uint32_t nameRva = 0;
        uint16_t ordIdx = 0;
        std::memcpy(&nameRva, view.bytes.data() + namesOff + i * sizeof(uint32_t), sizeof(nameRva));
        std::memcpy(&ordIdx, view.bytes.data() + ordsOff + i * sizeof(uint16_t), sizeof(ordIdx));
        if (ordIdx >= exp->NumberOfFunctions ||
            !view.inBounds(funcsOff + ordIdx * sizeof(uint32_t), sizeof(uint32_t))) {
            continue;
        }
        uint32_t funcRva = 0;
        std::memcpy(&funcRva, view.bytes.data() + funcsOff + ordIdx * sizeof(uint32_t), sizeof(funcRva));
        const std::string symName = view.readCStringAtRva(nameRva);

        if (hashLength > 0) {
            size_t symOff = 0;
            if (view.rvaToFileOffset(funcRva, symOff) && view.inBounds(symOff, hashLength)) {
                const std::string digest = openloader::runtime::sha256Hex(view.bytes.data() + symOff, hashLength);
                std::printf("  export ord=%u name=%s rva=0x%08X len=%u sha256=%s\n",
                    exp->Base + ordIdx, symName.c_str(), funcRva, hashLength, digest.c_str());
                continue;
            }
        }
        std::printf("  export ord=%u name=%s rva=0x%08X\n",
            exp->Base + ordIdx, symName.c_str(), funcRva);
    }
}

}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "Usage: ol_inspect.exe <pe64-path> [--hash-exports <len>]\n");
        return 2;
    }

    std::string targetPath;
    uint32_t hashLength = 0;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--hash-exports") == 0 && i + 1 < argc) {
            hashLength = static_cast<uint32_t>(std::strtoul(argv[++i], nullptr, 0));
        } else if (targetPath.empty()) {
            targetPath = argv[i];
        } else {
            std::fprintf(stderr, "Unexpected argument: %s\n", argv[i]);
            return 2;
        }
    }

    if (targetPath.empty()) {
        std::fprintf(stderr, "Missing PE64 path\n");
        return 2;
    }

    PeView view{};
    std::string err;
    if (!loadPe64(targetPath, view, err)) {
        std::fprintf(stderr, "ol_inspect error: %s\n", err.c_str());
        return 1;
    }

    std::printf("ol_inspect target=%s\n", targetPath.c_str());
    printHeaders(view);
    printSections(view);
    printImports(view);
    printRelocs(view);
    printTls(view);
    printExports(view, hashLength);
    return 0;
}
