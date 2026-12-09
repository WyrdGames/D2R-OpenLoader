/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ol_mapper/mapper.h"
#include "ol_mapper/pe_validate.h"
#include "ol_mapper/relocations.h"
#include "ol_mapper/imports.h"
#include "ol_mapper/log.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace ol::mapper {

namespace {

DWORD sectionProtection(uint32_t characteristics) {
    bool exec  = (characteristics & kScnMemExecute) != 0;
    bool read  = (characteristics & kScnMemRead) != 0;
    bool write = (characteristics & kScnMemWrite) != 0;

    DWORD prot;
    if (exec && read && write) prot = PAGE_EXECUTE_READWRITE;
    else if (exec && read)     prot = PAGE_EXECUTE_READ;
    else if (exec && write)    prot = PAGE_EXECUTE_WRITECOPY;
    else if (exec)             prot = PAGE_EXECUTE;
    else if (read && write)    prot = PAGE_READWRITE;
    else if (read)             prot = PAGE_READONLY;
    else if (write)            prot = PAGE_WRITECOPY;
    else                       prot = PAGE_NOACCESS;

    if (characteristics & kScnMemNotCached)
        prot |= PAGE_NOCACHE;

    return prot;
}

bool matchDllName(const char* a, const char* b) {
    while (*a && *b) {
        char ca = (*a >= 'A' && *a <= 'Z') ? (*a + 32) : *a;
        char cb = (*b >= 'A' && *b <= 'Z') ? (*b + 32) : *b;
        if (ca != cb) return false;
        ++a; ++b;
    }
    return *a == *b;
}

const char* findRedirect(const char* dllName, const HandoffProfile* profile) {
    if (!profile || !profile->importRedirects)
        return nullptr;
    for (const ImportRedirect* r = profile->importRedirects; r->originalDll; ++r) {
        if (matchDllName(dllName, r->originalDll))
            return r->redirectDll;
    }
    return nullptr;
}

using TlsCallback = void (*)(void*, uint32_t, void*);

/* Structured exception handling lives in its own function: MSVC rejects
 * __try in a function that also needs C++ object unwinding (C2712). */
bool invokeTlsCallback(TlsCallback cb, void* base) noexcept {
    __try {
        cb(base, 1 /*DLL_PROCESS_ATTACH*/, nullptr);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

} // namespace

MapResult mapPe64(const std::vector<uint8_t>& fileData,
                  const ParsedImage& img,
                  const HandoffProfile* profile) {
    MapResult r;
    auto& log = globalLogger();

    auto preferred = reinterpret_cast<void*>(img.opt.ImageBase);
    void* base = VirtualAlloc(preferred, img.opt.SizeOfImage,
                              MEM_RESERVE, PAGE_NOACCESS);
    if (!base) {
        base = VirtualAlloc(nullptr, img.opt.SizeOfImage,
                            MEM_RESERVE, PAGE_NOACCESS);
    }
    if (!base) {
        r.exitCode = kExitVirtualAlloc;
        r.diagnostic = "VirtualAlloc reserve failed";
        return r;
    }

    r.image.base = base;
    r.image.sizeOfImage = img.opt.SizeOfImage;

    auto* bptr = static_cast<uint8_t*>(base);

    if (!VirtualAlloc(base, img.opt.SizeOfHeaders, MEM_COMMIT, PAGE_READWRITE)) {
        r.exitCode = kExitSectionMap;
        r.diagnostic = "VirtualAlloc commit headers failed";
        return r;
    }
    std::memcpy(bptr, fileData.data(), img.opt.SizeOfHeaders);

    DWORD oldProt;
    if (!VirtualProtect(base, img.opt.SizeOfHeaders, PAGE_READONLY, &oldProt)) {
        r.exitCode = kExitSectionMap;
        r.diagnostic = "VirtualProtect headers failed";
        return r;
    }

    for (uint16_t i = 0; i < img.numSections; ++i) {
        const auto& sec = img.sections[i];
        auto* secVA = bptr + sec.VirtualAddress;
        uint32_t vsize = sec.VirtualSize;
        uint32_t rawSize = sec.SizeOfRawData;
        uint32_t commitSize = (vsize > rawSize) ? vsize : rawSize;
        uint32_t remaining = img.opt.SizeOfImage - sec.VirtualAddress;
        if (commitSize > remaining)
            commitSize = remaining;
        commitSize = (commitSize + 0xFFF) & ~0xFFFu;

        if (!VirtualAlloc(secVA, commitSize, MEM_COMMIT, PAGE_READWRITE)) {
            r.exitCode = kExitSectionMap;
            r.diagnostic = "VirtualAlloc commit section failed";
            return r;
        }

        if (rawSize > 0) {
            uint32_t copySize = (rawSize < vsize) ? rawSize : vsize;
            std::memcpy(secVA, fileData.data() + sec.PointerToRawData, copySize);
        }
    }

    uint64_t actualBase = reinterpret_cast<uint64_t>(base);
    int64_t delta = static_cast<int64_t>(actualBase - img.opt.ImageBase);

    if (delta != 0) {
        if (img.opt.NumberOfRvaAndSizes <= kDirEntryBaseReloc ||
            img.opt.DataDirectories[kDirEntryBaseReloc].VirtualAddress == 0 ||
            img.opt.DataDirectories[kDirEntryBaseReloc].Size == 0) {
            r.exitCode = kExitRelocError;
            r.diagnostic = "image requires relocation but has no relocation directory";
            return r;
        }

        auto relocs = parseRelocations(bptr, img);
        if (!relocs.ok) {
            r.exitCode = kExitRelocError;
            r.diagnostic = relocs.diagnostic;
            return r;
        }

        for (const auto& e : relocs.entries) {
            applyRelocationInMemory(bptr, e.rva, e.type, delta);
        }
    }

    if (img.opt.NumberOfRvaAndSizes > kDirEntryImport) {
        uint32_t impRva = img.opt.DataDirectories[kDirEntryImport].VirtualAddress;
        if (impRva != 0) {
            auto* desc = reinterpret_cast<ImportDescriptor*>(bptr + impRva);
            while (desc->Name != 0) {
                const char* dllName = reinterpret_cast<const char*>(bptr + desc->Name);
                const char* redirect = findRedirect(dllName, profile);
                const char* loadName = redirect ? redirect : dllName;

                HMODULE hMod = LoadLibraryA(loadName);
                if (!hMod) {
                    r.exitCode = kExitImportDll;
                    r.diagnostic = std::string("failed to load dependency: ") + loadName;
                    return r;
                }

                uint32_t iltRva = (desc->OriginalFirstThunk != 0)
                                      ? desc->OriginalFirstThunk : desc->FirstThunk;
                auto* ilt = reinterpret_cast<uint64_t*>(bptr + iltRva);
                auto* iat = reinterpret_cast<uint64_t*>(bptr + desc->FirstThunk);

                while (*ilt != 0) {
                    FARPROC proc;
                    if (*ilt & kImportOrdinalFlag64) {
                        uint16_t ordinal = static_cast<uint16_t>(*ilt & 0xFFFF);
                        proc = GetProcAddress(hMod, MAKEINTRESOURCEA(ordinal));
                    } else {
                        uint32_t hintRva = static_cast<uint32_t>(*ilt);
                        const char* name = reinterpret_cast<const char*>(bptr + hintRva + 2);
                        proc = GetProcAddress(hMod, name);
                    }

                    if (!proc) {
                        r.exitCode = kExitImportFunc;
                        r.diagnostic = std::string("unresolved import: ") + dllName;
                        return r;
                    }

                    *iat = reinterpret_cast<uint64_t>(proc);
                    ++ilt;
                    ++iat;
                }

                ++desc;
            }
        }
    }

    if (img.opt.NumberOfRvaAndSizes > kDirEntryDelayImport) {
        uint32_t dlRva = img.opt.DataDirectories[kDirEntryDelayImport].VirtualAddress;
        uint32_t dlSize = img.opt.DataDirectories[kDirEntryDelayImport].Size;
        if (dlRva != 0 && dlSize != 0) {
            auto* desc = reinterpret_cast<DelayLoadDescriptor*>(bptr + dlRva);
            while (desc->DllNameRVA != 0) {
                const char* dllName = reinterpret_cast<const char*>(bptr + desc->DllNameRVA);
                const char* redirect = findRedirect(dllName, profile);
                const char* loadName = redirect ? redirect : dllName;

                HMODULE hMod = LoadLibraryA(loadName);
                if (!hMod) {
                    log.log(LogLevel::Warn, "delay-load DLL not found: %s", loadName);
                    ++desc;
                    continue;
                }

                auto* modSlot = reinterpret_cast<HMODULE*>(bptr + desc->ModuleHandleRVA);
                *modSlot = hMod;

                auto* nameTable = reinterpret_cast<uint64_t*>(bptr + desc->ImportNameTableRVA);
                auto* iat = reinterpret_cast<uint64_t*>(bptr + desc->ImportAddressTableRVA);

                while (*nameTable != 0) {
                    FARPROC proc = nullptr;
                    if (*nameTable & kImportOrdinalFlag64) {
                        uint16_t ordinal = static_cast<uint16_t>(*nameTable & 0xFFFF);
                        proc = GetProcAddress(hMod, MAKEINTRESOURCEA(ordinal));
                    } else {
                        uint32_t hintRva = static_cast<uint32_t>(*nameTable);
                        const char* name = reinterpret_cast<const char*>(bptr + hintRva + 2);
                        proc = GetProcAddress(hMod, name);
                    }

                    if (proc) {
                        *iat = reinterpret_cast<uint64_t>(proc);
                    } else {
                        log.log(LogLevel::Warn, "unresolved delay-load import: %s", dllName);
                    }

                    ++nameTable;
                    ++iat;
                }

                ++desc;
            }
        }
    }

    if (img.opt.NumberOfRvaAndSizes > kDirEntryException) {
        uint32_t excRva = img.opt.DataDirectories[kDirEntryException].VirtualAddress;
        uint32_t excSize = img.opt.DataDirectories[kDirEntryException].Size;
        if (excRva != 0 && excSize != 0) {
            auto* funcTable = reinterpret_cast<RUNTIME_FUNCTION*>(bptr + excRva);
            DWORD count = excSize / sizeof(RUNTIME_FUNCTION);
            if (RtlAddFunctionTable(funcTable, count, actualBase)) {
                r.image.functionTableAdded = true;
            } else {
                log.log(LogLevel::Warn, "RtlAddFunctionTable failed");
            }
        }
    }

    if (img.opt.NumberOfRvaAndSizes > kDirEntryTls) {
        uint32_t tlsRva = img.opt.DataDirectories[kDirEntryTls].VirtualAddress;
        uint32_t tlsSize = img.opt.DataDirectories[kDirEntryTls].Size;
        if (tlsRva != 0 && tlsSize != 0) {
            auto* tls = reinterpret_cast<TlsDirectory64*>(bptr + tlsRva);

            DWORD idx = TlsAlloc();
            if (idx != TLS_OUT_OF_INDEXES) {
                r.image.tlsIndex = idx;
                r.image.tlsAllocated = true;

                auto* indexSlot = reinterpret_cast<uint32_t*>(
                    bptr + (tls->AddressOfIndex - img.opt.ImageBase +
                            static_cast<uint64_t>(delta)));
                *indexSlot = idx;

                uint64_t templateSize = tls->EndAddressOfRawData - tls->StartAddressOfRawData;
                uint64_t totalSize = templateSize + tls->SizeOfZeroFill;
                if (totalSize > 0) {
                    auto* storage = static_cast<uint8_t*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, totalSize));
                    if (storage) {
                        uint64_t srcOff = tls->StartAddressOfRawData - img.opt.ImageBase +
                                          static_cast<uint64_t>(delta);
                        std::memcpy(storage, bptr + srcOff, static_cast<size_t>(templateSize));
                        TlsSetValue(idx, storage);
                    }
                }
            }

            if (tls->AddressOfCallBacks != 0) {
                uint64_t cbOff = tls->AddressOfCallBacks - img.opt.ImageBase +
                                 static_cast<uint64_t>(delta);
                auto** callbacks = reinterpret_cast<TlsCallback*>(bptr + cbOff);
                while (*callbacks) {
                    if (!invokeTlsCallback(*callbacks, base))
                        log.log(LogLevel::Warn, "TLS callback raised exception");
                    ++callbacks;
                }
            }
        }
    }

    for (uint16_t i = 0; i < img.numSections; ++i) {
        const auto& sec = img.sections[i];
        auto* secVA = bptr + sec.VirtualAddress;
        uint32_t vsize = sec.VirtualSize;
        uint32_t rawSize = sec.SizeOfRawData;
        uint32_t commitSize = (vsize > rawSize) ? vsize : rawSize;
        uint32_t remaining = img.opt.SizeOfImage - sec.VirtualAddress;
        if (commitSize > remaining)
            commitSize = remaining;
        commitSize = (commitSize + 0xFFF) & ~0xFFFu;

        DWORD prot = sectionProtection(sec.Characteristics);
        DWORD old;
        if (!VirtualProtect(secVA, commitSize, prot, &old)) {
            r.exitCode = kExitSectionMap;
            r.diagnostic = "VirtualProtect section failed";
            return r;
        }
    }

    r.ok = true;
    return r;
}

void freeMappedImage(MappedImage& mapped, const ParsedImage& img) {
    if (!mapped.base) return;

    if (mapped.functionTableAdded) {
        auto* bptr = static_cast<uint8_t*>(mapped.base);
        if (img.opt.NumberOfRvaAndSizes > kDirEntryException) {
            uint32_t excRva = img.opt.DataDirectories[kDirEntryException].VirtualAddress;
            if (excRva != 0) {
                auto* funcTable = reinterpret_cast<RUNTIME_FUNCTION*>(bptr + excRva);
                RtlDeleteFunctionTable(funcTable);
            }
        }
    }

    if (mapped.tlsAllocated) {
        void* storage = TlsGetValue(mapped.tlsIndex);
        if (storage) HeapFree(GetProcessHeap(), 0, storage);
        TlsFree(mapped.tlsIndex);
    }

    VirtualFree(mapped.base, 0, MEM_RELEASE);
    mapped.base = nullptr;
}

} // namespace ol::mapper

#endif // _WIN32
