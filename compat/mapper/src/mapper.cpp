/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ol_mapper/mapper.h"
#include "ol_mapper/pe_validate.h"
#include "ol_mapper/process_identity.h"
#include "ol_mapper/relocations.h"
#include "ol_mapper/imports.h"
#include "ol_mapper/log.h"
#include "ol_mapper/static_tls.h"
#include "ol_mapper/tls.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstring>

namespace ol::mapper {

namespace {

constexpr int      kDirEntryLoadConfig            = 10;
constexpr uint32_t kLoadConfigStackGuardOffset    = 0x58;
constexpr uint32_t kLoadConfigStackGuardMinSize   = 0x60;

bool fail(MapResult& r, int exitCode, std::string diagnostic) {
    r.exitCode = exitCode;
    r.diagnostic = std::move(diagnostic);
    return false;
}

std::string withError(const char* what, DWORD err) {
    return std::string(what) + " (error " + std::to_string(err) + ")";
}

std::string atRva(const char* what, uint32_t rva) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), " at RVA 0x%x", rva);
    return std::string(what) + buf;
}

// Image views take copy-on-write protections; IMAGE_SCN_MEM_NOT_CACHED is ignored, as by the native loader.
DWORD sectionProtection(uint32_t characteristics) {
    bool exec  = (characteristics & kScnMemExecute) != 0;
    bool read  = (characteristics & kScnMemRead) != 0;
    bool write = (characteristics & kScnMemWrite) != 0;

    if (exec && write) return PAGE_EXECUTE_WRITECOPY;
    if (exec && read)  return PAGE_EXECUTE_READ;
    if (exec)          return PAGE_EXECUTE;
    if (write)         return PAGE_WRITECOPY;
    if (read)          return PAGE_READONLY;
    return PAGE_NOACCESS;
}

uint32_t sectionCommitSize(const ParsedImage& img, const SectionHeader& sec) {
    uint32_t size = (sec.VirtualSize > sec.SizeOfRawData) ? sec.VirtualSize : sec.SizeOfRawData;
    uint32_t remaining = img.opt.SizeOfImage - sec.VirtualAddress;
    if (size > remaining)
        size = remaining;
    return (size + 0xFFF) & ~0xFFFu;
}

const DataDirectory* directory(const ParsedImage& img, int index) {
    if (img.opt.NumberOfRvaAndSizes <= static_cast<uint32_t>(index))
        return nullptr;
    const DataDirectory& d = img.opt.DataDirectories[index];
    return (d.VirtualAddress != 0 && d.Size != 0) ? &d : nullptr;
}

size_t headerImageBaseOffset(const ParsedImage& img) {
    return static_cast<uint32_t>(img.dos.e_lfanew) + 4 + sizeof(CoffFileHeader) +
           offsetof(OptionalHeader64, ImageBase);
}

uint64_t readU64(const uint8_t* p) {
    uint64_t v;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

void writeU64(uint8_t* p, uint64_t v) {
    std::memcpy(p, &v, sizeof(v));
}

bool relocate(uint8_t* image, const ParsedImage& img, int64_t delta, MapResult& r) {
    const DataDirectory* dir = directory(img, kDirEntryBaseReloc);
    if (!dir)
        return fail(r, kExitRelocError, "image requires relocation but has no relocation directory");
    if (uint64_t(dir->VirtualAddress) + dir->Size > img.opt.SizeOfImage)
        return fail(r, kExitRelocError, "relocation directory extends past SizeOfImage");

    auto relocs = parseRelocations(image, img);
    if (!relocs.ok)
        return fail(r, kExitRelocError, relocs.diagnostic);

    for (const auto& e : relocs.entries) {
        uint32_t width = e.type == kRelocDir64 ? 8u : e.type == kRelocHighLow ? 4u : 2u;
        if (uint64_t(e.rva) + width > img.opt.SizeOfImage)
            return fail(r, kExitRelocError, atRva("relocation target past SizeOfImage", e.rva));
        applyRelocationInMemory(image, e.rva, e.type, delta);
    }
    return true;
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

// __try needs its own function: MSVC rejects it beside C++ object unwinding (C2712).
bool invokeTlsCallback(TlsCallback cb, void* base, uint32_t reason) noexcept {
    __try {
        cb(base, reason, nullptr);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool resolveImports(uint8_t* bptr, const ParsedImage& img, const HandoffProfile* profile, MapResult& r) {
    if (img.opt.NumberOfRvaAndSizes <= kDirEntryImport)
        return true;
    uint32_t impRva = img.opt.DataDirectories[kDirEntryImport].VirtualAddress;
    if (impRva == 0)
        return true;

    auto* desc = reinterpret_cast<ImportDescriptor*>(bptr + impRva);
    for (; desc->Name != 0; ++desc) {
        const char* dllName = reinterpret_cast<const char*>(bptr + desc->Name);
        const char* redirect = findRedirect(dllName, profile);
        const char* loadName = redirect ? redirect : dllName;

        HMODULE hMod = LoadLibraryA(loadName);
        if (!hMod)
            return fail(r, kExitImportDll, std::string("failed to load dependency: ") + loadName);

        uint32_t iltRva = (desc->OriginalFirstThunk != 0) ? desc->OriginalFirstThunk : desc->FirstThunk;
        auto* ilt = reinterpret_cast<uint64_t*>(bptr + iltRva);
        auto* iat = reinterpret_cast<uint64_t*>(bptr + desc->FirstThunk);

        for (; *ilt != 0; ++ilt, ++iat) {
            FARPROC proc;
            if (*ilt & kImportOrdinalFlag64) {
                uint16_t ordinal = static_cast<uint16_t>(*ilt & 0xFFFF);
                proc = GetProcAddress(hMod, MAKEINTRESOURCEA(ordinal));
            } else {
                uint32_t hintRva = static_cast<uint32_t>(*ilt);
                proc = GetProcAddress(hMod, reinterpret_cast<const char*>(bptr + hintRva + 2));
            }
            if (!proc)
                return fail(r, kExitImportFunc, std::string("unresolved import: ") + dllName);
            *iat = reinterpret_cast<uint64_t>(proc);
        }
    }
    return true;
}

void resolveDelayImports(uint8_t* bptr, const ParsedImage& img, const HandoffProfile* profile) {
    const DataDirectory* dir = directory(img, kDirEntryDelayImport);
    if (!dir)
        return;
    auto& log = globalLogger();

    auto* desc = reinterpret_cast<DelayLoadDescriptor*>(bptr + dir->VirtualAddress);
    for (; desc->DllNameRVA != 0; ++desc) {
        const char* dllName = reinterpret_cast<const char*>(bptr + desc->DllNameRVA);
        const char* redirect = findRedirect(dllName, profile);
        const char* loadName = redirect ? redirect : dllName;

        HMODULE hMod = LoadLibraryA(loadName);
        if (!hMod) {
            log.log(LogLevel::Warn, "delay-load DLL not found: %s", loadName);
            continue;
        }

        *reinterpret_cast<HMODULE*>(bptr + desc->ModuleHandleRVA) = hMod;

        auto* nameTable = reinterpret_cast<uint64_t*>(bptr + desc->ImportNameTableRVA);
        auto* iat = reinterpret_cast<uint64_t*>(bptr + desc->ImportAddressTableRVA);
        for (; *nameTable != 0; ++nameTable, ++iat) {
            FARPROC proc;
            if (*nameTable & kImportOrdinalFlag64) {
                uint16_t ordinal = static_cast<uint16_t>(*nameTable & 0xFFFF);
                proc = GetProcAddress(hMod, MAKEINTRESOURCEA(ordinal));
            } else {
                uint32_t hintRva = static_cast<uint32_t>(*nameTable);
                proc = GetProcAddress(hMod, reinterpret_cast<const char*>(bptr + hintRva + 2));
            }
            if (proc)
                *iat = reinterpret_cast<uint64_t>(proc);
            else
                log.log(LogLevel::Warn, "unresolved delay-load import: %s", dllName);
        }
    }
}

// Runs on a writable image that already carries its base relocations; leaves final protections and bound TLS.
bool finishMapping(uint8_t* bptr, const ParsedImage& img, const HandoffProfile* profile,
                   bool headersWritable, MapResult& r) {
    uint64_t actualBase = reinterpret_cast<uint64_t>(bptr);

    if (!resolveImports(bptr, img, profile, r))
        return false;
    resolveDelayImports(bptr, img, profile);

    if (const DataDirectory* exc = directory(img, kDirEntryException)) {
        auto* funcTable = reinterpret_cast<RUNTIME_FUNCTION*>(bptr + exc->VirtualAddress);
        DWORD count = exc->Size / sizeof(RUNTIME_FUNCTION);
        if (!RtlAddFunctionTable(funcTable, count, actualBase))
            return fail(r, kExitSectionMap, "RtlAddFunctionTable failed");
        r.image.functionTableAdded = true;
    }

    TlsLayout tls = resolveTlsLayout(bptr, img, actualBase);
    if (!tls.ok)
        return fail(r, kExitValidation, tls.diagnostic);
    if (tls.present) {
        auto st = installStaticTls(bptr, tls);
        if (!st.ok)
            return fail(r, kExitStaticTls, st.diagnostic);
    }

    for (uint16_t i = 0; i < img.numSections; ++i) {
        const auto& sec = img.sections[i];
        DWORD old;
        if (!VirtualProtect(bptr + sec.VirtualAddress, sectionCommitSize(img, sec),
                            sectionProtection(sec.Characteristics), &old))
            return fail(r, kExitSectionMap, withError("VirtualProtect section failed", GetLastError()));
    }
    if (headersWritable) {
        DWORD old;
        if (!VirtualProtect(bptr, img.opt.SizeOfHeaders, PAGE_READONLY, &old))
            return fail(r, kExitSectionMap, withError("VirtualProtect headers failed", GetLastError()));
    }
    FlushInstructionCache(GetCurrentProcess(), bptr, img.opt.SizeOfImage);

    if (tls.present) {
        LoaderLock lock;
        bindStaticTls(bptr, tls);
        r.image.tlsBound = true;
        for (uint64_t cb : tls.callbacks) {
            if (!invokeTlsCallback(reinterpret_cast<TlsCallback>(static_cast<uintptr_t>(cb)), bptr,
                                   DLL_PROCESS_ATTACH))
                globalLogger().log(LogLevel::Warn, "TLS callback raised exception");
        }
    }
    return true;
}

// First differing RVA in [begin, end), skipping [skipLo, skipHi); returns end when the range matches.
uint32_t firstMismatch(const uint8_t* view, const uint8_t* expected, uint32_t begin, uint32_t end,
                       uint32_t skipLo, uint32_t skipHi) {
    auto scan = [&](uint32_t lo, uint32_t hi) -> uint32_t {
        if (lo >= hi || std::memcmp(view + lo, expected + lo, hi - lo) == 0)
            return end;
        for (uint32_t i = lo; i < hi; ++i)
            if (view[i] != expected[i]) return i;
        return end;
    };
    uint32_t bad = scan(begin, std::min(end, skipLo));
    if (bad != end)
        return bad;
    return scan(std::max(begin, skipHi), end);
}

// Proves the loader's view holds the hashed file bytes, laid out and relocated as our parser expects.
bool verifyView(const uint8_t* view, const std::vector<uint8_t>& bytes, const ParsedImage& img,
                int64_t kernelDelta, uint64_t hdrBase, MapResult& r) {
    const uint32_t size = img.opt.SizeOfImage;
    if (img.opt.SizeOfHeaders > size || img.opt.SizeOfHeaders > bytes.size())
        return fail(r, kExitImageVerify, "headers extend past the image or file");

    std::vector<uint8_t> expected(size, 0);
    std::memcpy(expected.data(), bytes.data(), img.opt.SizeOfHeaders);
    for (uint16_t i = 0; i < img.numSections; ++i) {
        const auto& sec = img.sections[i];
        uint32_t copy = std::min(sec.SizeOfRawData, sec.VirtualSize);
        if (copy == 0)
            continue;
        if (uint64_t(sec.PointerToRawData) + copy > bytes.size() || uint64_t(sec.VirtualAddress) + copy > size)
            return fail(r, kExitImageVerify, atRva("section data outside the image or file", sec.VirtualAddress));
        std::memcpy(expected.data() + sec.VirtualAddress, bytes.data() + sec.PointerToRawData, copy);
    }

    if (kernelDelta != 0) {
        if (!relocate(expected.data(), img, kernelDelta, r))
            return false;
        writeU64(expected.data() + headerImageBaseOffset(img), hdrBase);
    }

    // The loader initializes the /GS stack guard slot before we see the view.
    uint32_t skipLo = 0, skipHi = 0;
    if (const DataDirectory* cfg = directory(img, kDirEntryLoadConfig)) {
        if (cfg->Size >= kLoadConfigStackGuardMinSize && uint64_t(cfg->VirtualAddress) + kLoadConfigStackGuardMinSize <= size) {
            uint32_t cfgSize;
            std::memcpy(&cfgSize, expected.data() + cfg->VirtualAddress, sizeof(cfgSize));
            uint64_t guardVa = readU64(expected.data() + cfg->VirtualAddress + kLoadConfigStackGuardOffset);
            if (cfgSize >= kLoadConfigStackGuardMinSize && guardVa >= hdrBase && guardVa - hdrBase <= size - 8u) {
                skipLo = static_cast<uint32_t>(guardVa - hdrBase);
                skipHi = skipLo + 8;
            }
        }
    }

    uint32_t bad = firstMismatch(view, expected.data(), 0, img.opt.SizeOfHeaders, skipLo, skipHi);
    if (bad != img.opt.SizeOfHeaders)
        return fail(r, kExitImageVerify, atRva("mapped view differs from the hashed file", bad));
    for (uint16_t i = 0; i < img.numSections; ++i) {
        const auto& sec = img.sections[i];
        uint32_t end = static_cast<uint32_t>(std::min<uint64_t>(uint64_t(sec.VirtualAddress) + sec.VirtualSize, size));
        bad = firstMismatch(view, expected.data(), sec.VirtualAddress, end, skipLo, skipHi);
        if (bad != end)
            return fail(r, kExitImageVerify, atRva("mapped view differs from the hashed file", bad));
    }
    return true;
}

bool setSectionsProtection(uint8_t* bptr, const ParsedImage& img, DWORD prot, MapResult& r) {
    for (uint16_t i = 0; i < img.numSections; ++i) {
        const auto& sec = img.sections[i];
        DWORD old;
        if (!VirtualProtect(bptr + sec.VirtualAddress, sectionCommitSize(img, sec), prot, &old))
            return fail(r, kExitSectionMap, withError("VirtualProtect fixup window failed", GetLastError()));
    }
    return true;
}

// Fills `r`; on failure `r.image` holds whatever was set up, for the caller to free.
bool mapImageView(ImageFile& file, const ParsedImage& img, const HandoffProfile* profile, MapResult& r) {
    if (file.handle == nullptr || file.handle == INVALID_HANDLE_VALUE || file.widePath.empty())
        return fail(r, kExitImageMap, "image file is not open");

    HMODULE existing = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, file.widePath.c_str(), &existing) &&
        existing != nullptr)
        return fail(r, kExitImageMap, "image file is already loaded in this process");

    const bool hasRelocs = directory(img, kDirEntryBaseReloc) != nullptr;

    // Maps the image as the OS loader would, with a real module record, but no imports, entry point or TLS callbacks.
    SetLastError(0);
    HMODULE mod = LoadLibraryExW(file.widePath.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
    if (!mod) {
        DWORD err = GetLastError();
        if (err == ERROR_INVALID_ADDRESS && !hasRelocs)
            return fail(r, kExitRelocError,
                        withError("preferred base taken and image has no relocation directory", err));
        return fail(r, kExitImageMap, withError("LoadLibraryExW(DONT_RESOLVE_DLL_REFERENCES) failed", err));
    }

    auto* bptr = reinterpret_cast<uint8_t*>(mod);
    r.image.base = bptr;
    r.image.sizeOfImage = img.opt.SizeOfImage;

    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(bptr, &mbi, sizeof(mbi)) != sizeof(mbi) || mbi.State != MEM_COMMIT ||
        mbi.Type != MEM_IMAGE || mbi.AllocationBase != bptr)
        return fail(r, kExitImageVerify, "loaded view is not a committed MEM_IMAGE allocation");
    if (mbi.RegionSize < headerImageBaseOffset(img) + sizeof(uint64_t))
        return fail(r, kExitImageVerify, "loaded view headers are not readable");

    uint64_t hdrBase = readU64(bptr + headerImageBaseOffset(img));
    int64_t kernelDelta = static_cast<int64_t>(hdrBase) - static_cast<int64_t>(img.opt.ImageBase);
    int64_t appliedDelta = static_cast<int64_t>(reinterpret_cast<uintptr_t>(bptr)) - static_cast<int64_t>(hdrBase);
    r.image.kernelDelta = kernelDelta;
    r.image.appliedDelta = appliedDelta;

    if (appliedDelta != 0 && !hasRelocs)
        return fail(r, kExitRelocError, "image mapped away from preferred base without relocation directory");

    // Readable before verification even for sections the image marks no-access; no byte changes yet.
    if (!setSectionsProtection(bptr, img, PAGE_WRITECOPY, r))
        return false;
    if (!verifyView(bptr, file.bytes, img, kernelDelta, hdrBase, r))
        return false;

    if (appliedDelta != 0) {
        DWORD old;
        if (!VirtualProtect(bptr, img.opt.SizeOfHeaders, PAGE_WRITECOPY, &old))
            return fail(r, kExitSectionMap, withError("VirtualProtect headers failed", GetLastError()));
        if (!relocate(bptr, img, appliedDelta, r))
            return false;
        writeU64(bptr + headerImageBaseOffset(img), reinterpret_cast<uint64_t>(bptr));
    }

    if (!finishMapping(bptr, img, profile, appliedDelta != 0, r))
        return false;

    r.image.file = file.handle;
    file.handle = nullptr;

    globalLogger().log(LogLevel::Info,
                       "OL-IMAGE-MAP backing=sec_image base=%p size=0x%x preferred=%d kernel_delta=%lld "
                       "applied_delta=%lld verified=1 type=MEM_IMAGE",
                       static_cast<void*>(bptr), img.opt.SizeOfImage,
                       reinterpret_cast<uint64_t>(bptr) == img.opt.ImageBase ? 1 : 0,
                       static_cast<long long>(kernelDelta), static_cast<long long>(appliedDelta));
    return true;
}

} // namespace

MapResult mapImageFile(ImageFile& file, const ParsedImage& img, const HandoffProfile* profile) {
    MapResult r;
    if (mapImageView(file, img, profile, r)) {
        r.ok = true;
        return r;
    }
    if (r.image.base)
        freeMappedImage(r.image, img);
    return r;
}

void freeMappedImage(MappedImage& mapped, const ParsedImage& img) {
    if (!mapped.base) return;

    // The host's static TLS index stays: blocks of live threads are owned by the loader.
    if (mapped.tlsBound) {
        auto* bptr = static_cast<uint8_t*>(mapped.base);
        TlsLayout tls = resolveTlsLayout(bptr, img, reinterpret_cast<uint64_t>(bptr));
        LoaderLock lock;
        unbindStaticTls();
        for (auto it = tls.callbacks.rbegin(); it != tls.callbacks.rend(); ++it) {
            if (!invokeTlsCallback(reinterpret_cast<TlsCallback>(static_cast<uintptr_t>(*it)),
                                   mapped.base, DLL_PROCESS_DETACH))
                globalLogger().log(LogLevel::Warn, "TLS callback raised exception on detach");
        }
        mapped.tlsBound = false;
    }

    // The process image base must never point at an unmapped view.
    if (mapped.identityAligned)
        restoreProcessIdentity(mapped);

    if (mapped.functionTableAdded) {
        if (const DataDirectory* exc = directory(img, kDirEntryException)) {
            auto* bptr = static_cast<uint8_t*>(mapped.base);
            RtlDeleteFunctionTable(reinterpret_cast<RUNTIME_FUNCTION*>(bptr + exc->VirtualAddress));
        }
    }

    if (!FreeLibrary(static_cast<HMODULE>(mapped.base)))
        globalLogger().log(LogLevel::Error, "FreeLibrary of the mapped image failed (error %lu)", GetLastError());

    if (mapped.file != nullptr)
        CloseHandle(mapped.file);

    mapped = MappedImage{};
}

} // namespace ol::mapper

#endif // _WIN32
