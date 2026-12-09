#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <openloader/host/attach.h>

// The fakehost builds against either attach header:
//  - the Wave 0 draft (core/attach/include) that the current core still uses;
//  - the frozen v1 header (sdk/include), recognised by OL_HOST_ATTACH_INFO_V1_SIZE.
// M-L1 retargets the build to the v1 header together with the v1 core; the
// draft branch below is deleted at M-MERGE. Both branches share the R9 marker
// check, the task queue and the VFS contract.
#if defined(OL_HOST_ATTACH_INFO_V1_SIZE)
#define OL_FAKEHOST_V1 1
#include <openloader/host/diagnostics.h>
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")
#else
#define OL_FAKEHOST_V1 0
#endif

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace {

// ol_status values the fakehost returns from its VFS (same numbers as the v1
// header; the draft header does not name them).
constexpr int32_t kErrNotFound = -7;
constexpr int32_t kErrBufferTooSmall = -8;
#if OL_FAKEHOST_V1
static_assert(kErrNotFound == OL_ERR_NOT_FOUND && kErrBufferTooSmall == OL_ERR_BUFFER_TOO_SMALL);
#endif

// R9: the fakehost maps only the open fakegame. tests/fakegame/core/fakegame.cpp
// places this text at the start of a section named ".olfake".
constexpr char kMarkerSection[IMAGE_SIZEOF_SHORT_NAME] = {'.', 'o', 'l', 'f', 'a', 'k', 'e', '\0'};
constexpr char kMarkerText[] = "OpenLoader fakegame marker v1";

constexpr int kExitNotFakegame = 11;

bool readFileBytes(const std::string& path, std::vector<uint8_t>& out, std::string& outErr) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in.is_open()) {
        outErr = "cannot open fakegame: " + path;
        return false;
    }
    const std::streamoff rawSize = in.tellg();
    if (rawSize <= static_cast<std::streamoff>(sizeof(IMAGE_DOS_HEADER))) {
        outErr = "fakegame file too small";
        return false;
    }
    out.assign(static_cast<size_t>(rawSize), 0);
    in.seekg(0, std::ios::beg);
    if (!in.read(reinterpret_cast<char*>(out.data()), rawSize)) {
        outErr = "failed to read fakegame bytes";
        return false;
    }
    return true;
}

// Reads only the file's headers and section table; nothing is mapped, loaded
// or executed. True when a ".olfake" section starts with kMarkerText.
bool hasFakegameMarker(const std::vector<uint8_t>& raw, std::string& outErr) {
    if (raw.size() < sizeof(IMAGE_DOS_HEADER)) {
        outErr = "file too small for a DOS header";
        return false;
    }
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(raw.data());
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 ||
        static_cast<size_t>(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS64) > raw.size()) {
        outErr = "invalid DOS/NT headers";
        return false;
    }
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(raw.data() + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        outErr = "not a PE64 image";
        return false;
    }
    const size_t tableOff = static_cast<size_t>(dos->e_lfanew) + offsetof(IMAGE_NT_HEADERS64, OptionalHeader) +
                            nt->FileHeader.SizeOfOptionalHeader;
    const size_t count = nt->FileHeader.NumberOfSections;
    if (tableOff > raw.size() || count > (raw.size() - tableOff) / sizeof(IMAGE_SECTION_HEADER)) {
        outErr = "section table out of bounds";
        return false;
    }
    const auto* sections = reinterpret_cast<const IMAGE_SECTION_HEADER*>(raw.data() + tableOff);
    for (size_t i = 0; i < count; ++i) {
        const IMAGE_SECTION_HEADER& sec = sections[i];
        if (std::memcmp(sec.Name, kMarkerSection, sizeof(kMarkerSection)) != 0) {
            continue;
        }
        const size_t need = sizeof(kMarkerText);
        if (sec.SizeOfRawData < need || sec.PointerToRawData > raw.size() ||
            raw.size() - sec.PointerToRawData < need) {
            outErr = "fakegame marker section truncated";
            return false;
        }
        if (std::memcmp(raw.data() + sec.PointerToRawData, kMarkerText, need) != 0) {
            outErr = "fakegame marker text mismatch";
            return false;
        }
        return true;
    }
    outErr = "no fakegame marker section";
    return false;
}

#if OL_FAKEHOST_V1
// SHA-256 of the fakegame file, as the host-supplied imageHash.
bool sha256Hex(const std::vector<uint8_t>& data, std::string& out) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    uint8_t digest[32]{};
    bool ok = BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0));
    ok = ok && BCRYPT_SUCCESS(BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0));
    ok = ok && BCRYPT_SUCCESS(BCryptHashData(hash, const_cast<PUCHAR>(data.data()), static_cast<ULONG>(data.size()), 0));
    ok = ok && BCRYPT_SUCCESS(BCryptFinishHash(hash, digest, sizeof(digest), 0));
    if (hash != nullptr) BCryptDestroyHash(hash);
    if (alg != nullptr) BCryptCloseAlgorithmProvider(alg, 0);
    if (!ok) return false;
    static constexpr char kHex[] = "0123456789abcdef";
    out.clear();
    for (const uint8_t b : digest) {
        out.push_back(kHex[b >> 4]);
        out.push_back(kHex[b & 0xF]);
    }
    return true;
}
#endif

using SiteFrameFn = uint64_t(__cdecl*)(uint64_t, uint64_t, uint64_t, uint64_t);
using SiteUiFn = uint64_t(__cdecl*)(uint64_t, uint64_t, uint64_t, uint64_t);
using SiteCreateFn = uint64_t(__cdecl*)(uint32_t, uint64_t, uint64_t, uint64_t);
using SiteDestroyFn = uint64_t(__cdecl*)(uint32_t, uint64_t, uint64_t, uint64_t);
using FakegameEntryFn = uint64_t(__cdecl*)(uint32_t);
using FakegameGetCountersFn = void(__cdecl*)(uint64_t*, uint64_t*, uint64_t*, uint64_t*, uint32_t*);

struct MappedPe {
    uint8_t* base = nullptr;
    size_t sizeOfImage = 0;
    std::vector<HMODULE> importedModules;
    std::vector<PIMAGE_TLS_CALLBACK> tlsCallbacks;
};

DWORD sectionProtection(DWORD characteristics) {
    const bool exec = (characteristics & IMAGE_SCN_MEM_EXECUTE) != 0;
    const bool read = (characteristics & IMAGE_SCN_MEM_READ) != 0;
    const bool write = (characteristics & IMAGE_SCN_MEM_WRITE) != 0;
    if (exec && write) return PAGE_EXECUTE_READWRITE;
    if (exec && read) return PAGE_EXECUTE_READ;
    if (exec) return PAGE_EXECUTE;
    if (write) return PAGE_READWRITE;
    if (read) return PAGE_READONLY;
    return PAGE_NOACCESS;
}

void unmapFakegame(MappedPe& pe) {
    if (pe.base != nullptr) {
        for (auto cb : pe.tlsCallbacks) {
            if (cb != nullptr) {
                cb(pe.base, DLL_PROCESS_DETACH, nullptr);
            }
        }
        pe.tlsCallbacks.clear();
        VirtualFree(pe.base, 0, MEM_RELEASE);
        pe.base = nullptr;
        pe.sizeOfImage = 0;
    }
    for (HMODULE mod : pe.importedModules) {
        if (mod != nullptr) {
            FreeLibrary(mod);
        }
    }
    pe.importedModules.clear();
}

void* resolveMappedExport(const MappedPe& pe, const char* symbolName) {
    if (pe.base == nullptr || symbolName == nullptr) {
        return nullptr;
    }
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(pe.base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(pe.base + dos->e_lfanew);
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (dir.VirtualAddress == 0 || dir.Size < sizeof(IMAGE_EXPORT_DIRECTORY) ||
        dir.VirtualAddress + sizeof(IMAGE_EXPORT_DIRECTORY) > pe.sizeOfImage) {
        return nullptr;
    }
    const auto* exp = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(pe.base + dir.VirtualAddress);
    const auto* names = reinterpret_cast<const uint32_t*>(pe.base + exp->AddressOfNames);
    const auto* ords = reinterpret_cast<const uint16_t*>(pe.base + exp->AddressOfNameOrdinals);
    const auto* funcs = reinterpret_cast<const uint32_t*>(pe.base + exp->AddressOfFunctions);
    for (uint32_t i = 0; i < exp->NumberOfNames; ++i) {
        const char* candidate = reinterpret_cast<const char*>(pe.base + names[i]);
        if (std::strcmp(candidate, symbolName) == 0) {
            const uint16_t ordIdx = ords[i];
            if (ordIdx >= exp->NumberOfFunctions) {
                return nullptr;
            }
            const uint32_t fnRva = funcs[ordIdx];
            if (fnRva == 0 || fnRva >= pe.sizeOfImage) {
                return nullptr;
            }
            return pe.base + fnRva;
        }
    }
    return nullptr;
}

// Maps a file that already passed hasFakegameMarker.
bool mapFakegamePe(const std::vector<uint8_t>& raw, MappedPe& outPe, std::string& outErr) {
    outPe = MappedPe{};
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(raw.data());
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 ||
        static_cast<size_t>(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS64) > raw.size()) {
        outErr = "invalid DOS/NT headers";
        return false;
    }
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(raw.data() + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE ||
        nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        outErr = "not a PE64 image";
        return false;
    }

    const size_t imageSize = nt->OptionalHeader.SizeOfImage;
    auto* mapped = static_cast<uint8_t*>(
        VirtualAlloc(nullptr, imageSize, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (mapped == nullptr) {
        outErr = "VirtualAlloc failed for fakegame image";
        return false;
    }
    outPe.base = mapped;
    outPe.sizeOfImage = imageSize;

    const size_t headerBytes = (nt->OptionalHeader.SizeOfHeaders < raw.size())
        ? nt->OptionalHeader.SizeOfHeaders
        : raw.size();
    std::memcpy(mapped, raw.data(), headerBytes);

    const auto* sections = IMAGE_FIRST_SECTION(nt);
    for (uint16_t i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        const auto& sec = sections[i];
        if (sec.SizeOfRawData == 0) {
            continue;
        }
        if (static_cast<size_t>(sec.PointerToRawData) + sec.SizeOfRawData > raw.size() ||
            static_cast<size_t>(sec.VirtualAddress) + sec.SizeOfRawData > imageSize) {
            outErr = "section out of bounds";
            unmapFakegame(outPe);
            return false;
        }
        std::memcpy(mapped + sec.VirtualAddress, raw.data() + sec.PointerToRawData, sec.SizeOfRawData);
    }

    // Apply base relocations before resolving imports or invoking TLS callbacks.
    const int64_t delta = reinterpret_cast<int64_t>(mapped) - static_cast<int64_t>(nt->OptionalHeader.ImageBase);
    const auto& relocDir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    if (delta != 0 && relocDir.VirtualAddress != 0 && relocDir.Size != 0) {
        size_t pos = 0;
        while (pos + sizeof(IMAGE_BASE_RELOCATION) <= relocDir.Size) {
            const auto* blk = reinterpret_cast<const IMAGE_BASE_RELOCATION*>(
                mapped + relocDir.VirtualAddress + pos);
            if (blk->SizeOfBlock < sizeof(IMAGE_BASE_RELOCATION) || pos + blk->SizeOfBlock > relocDir.Size) {
                break;
            }
            const size_t count = (blk->SizeOfBlock - sizeof(IMAGE_BASE_RELOCATION)) / sizeof(uint16_t);
            const auto* entries = reinterpret_cast<const uint16_t*>(
                mapped + relocDir.VirtualAddress + pos + sizeof(IMAGE_BASE_RELOCATION));
            for (size_t i = 0; i < count; ++i) {
                const uint16_t type = entries[i] >> 12;
                const uint16_t offset = entries[i] & 0x0FFFu;
                if (type == IMAGE_REL_BASED_DIR64) {
                    const size_t targetOff = static_cast<size_t>(blk->VirtualAddress) + offset;
                    if (targetOff + sizeof(uint64_t) <= imageSize) {
                        uint64_t val = 0;
                        std::memcpy(&val, mapped + targetOff, sizeof(val));
                        val = static_cast<uint64_t>(static_cast<int64_t>(val) + delta);
                        std::memcpy(mapped + targetOff, &val, sizeof(val));
                    }
                } else if (type != IMAGE_REL_BASED_ABSOLUTE) {
                    outErr = "unsupported base relocation type";
                    unmapFakegame(outPe);
                    return false;
                }
            }
            pos += blk->SizeOfBlock;
        }
    }

    const auto& impDir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (impDir.VirtualAddress != 0 && impDir.Size != 0) {
        const auto* desc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(mapped + impDir.VirtualAddress);
        while (desc->Name != 0) {
            const char* dllName = reinterpret_cast<const char*>(mapped + desc->Name);
            HMODULE dep = LoadLibraryA(dllName);
            if (dep == nullptr) {
                outErr = std::string("failed to load import DLL: ") + dllName;
                unmapFakegame(outPe);
                return false;
            }
            outPe.importedModules.push_back(dep);

            const uint32_t origRva = desc->OriginalFirstThunk ? desc->OriginalFirstThunk : desc->FirstThunk;
            const auto* origThunk = reinterpret_cast<const IMAGE_THUNK_DATA64*>(mapped + origRva);
            auto* iatThunk = reinterpret_cast<IMAGE_THUNK_DATA64*>(mapped + desc->FirstThunk);
            while (origThunk->u1.AddressOfData != 0) {
                FARPROC proc = nullptr;
                if (IMAGE_SNAP_BY_ORDINAL64(origThunk->u1.Ordinal)) {
                    proc = GetProcAddress(dep, MAKEINTRESOURCEA(IMAGE_ORDINAL64(origThunk->u1.Ordinal)));
                } else {
                    const auto* ibn = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(
                        mapped + origThunk->u1.AddressOfData);
                    proc = GetProcAddress(dep, ibn->Name);
                }
                if (proc == nullptr) {
                    outErr = std::string("failed to resolve import in ") + dllName;
                    unmapFakegame(outPe);
                    return false;
                }
                iatThunk->u1.Function = reinterpret_cast<ULONGLONG>(proc);
                ++origThunk;
                ++iatThunk;
            }
            ++desc;
        }
    }

    DWORD oldProt = 0;
    VirtualProtect(mapped, nt->OptionalHeader.SizeOfHeaders, PAGE_READONLY, &oldProt);
    for (uint16_t i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        const auto& sec = sections[i];
        const size_t span = (sec.Misc.VirtualSize > sec.SizeOfRawData) ? sec.Misc.VirtualSize : sec.SizeOfRawData;
        if (span > 0 && static_cast<size_t>(sec.VirtualAddress) + span <= imageSize) {
            VirtualProtect(mapped + sec.VirtualAddress, span, sectionProtection(sec.Characteristics), &oldProt);
        }
    }
    FlushInstructionCache(GetCurrentProcess(), mapped, imageSize);

    const auto& tlsDir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_TLS];
    if (tlsDir.VirtualAddress != 0 && tlsDir.Size >= sizeof(IMAGE_TLS_DIRECTORY64)) {
        const auto* tls = reinterpret_cast<const IMAGE_TLS_DIRECTORY64*>(mapped + tlsDir.VirtualAddress);
        if (tls->AddressOfCallBacks != 0) {
            const auto* cbList = reinterpret_cast<const PIMAGE_TLS_CALLBACK*>(tls->AddressOfCallBacks);
            while (*cbList != nullptr) {
                outPe.tlsCallbacks.push_back(*cbList);
                (*cbList)(mapped, DLL_PROCESS_ATTACH, nullptr);
                ++cbList;
            }
        }
    }

    return true;
}

// Host services may be called from any core thread, concurrently (attach.h):
// counters are atomic; the error list, the task queue and stdout are guarded.
struct HostContext {
    std::atomic<uint32_t> logLines{0};
    std::atomic<uint32_t> errorLines{0};
    std::atomic<uint32_t> postedTasks{0};
    std::atomic<uint32_t> vfsReads{0};
    std::mutex mutex; // errorMessages, pendingTasks, stdout
    std::vector<std::string> errorMessages;
    // Tasks accepted by postToGameThread. The fakehost's main thread is the
    // game thread; it runs queued tasks after each core callback returns
    // (never inside the post call).
    std::vector<std::pair<ol_task_fn, void*>> pendingTasks;
};

// Game thread only. Tasks posted while running go to the next batch.
void runPendingTasks(HostContext& ctx) {
    for (;;) {
        std::vector<std::pair<ol_task_fn, void*>> batch;
        {
            std::lock_guard<std::mutex> lock(ctx.mutex);
            batch.swap(ctx.pendingTasks);
        }
        if (batch.empty()) {
            return;
        }
        for (const auto& [task, taskContext] : batch) {
            task(taskContext);
        }
    }
}

void OL_CALL hostLogSink(int32_t level, const char* subsystem, const char* message, void* userData) {
    auto* ctx = static_cast<HostContext*>(userData);
    const char* tag = "INFO";
    if (level == OL_LOG_WARN) tag = "WARN";
    else if (level >= OL_LOG_ERROR || level < OL_LOG_TRACE) tag = "ERROR";
    else if (level <= OL_LOG_DEBUG) tag = "DEBUG";
    if (ctx == nullptr) {
        return;
    }
    ctx->logLines.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(ctx->mutex);
    if (std::strcmp(tag, "ERROR") == 0) {
        ctx->errorLines.fetch_add(1, std::memory_order_relaxed);
        ctx->errorMessages.push_back(message ? message : "");
    }
    std::printf("[host-log][%s][%s] %s\n", tag, subsystem ? subsystem : "core", message ? message : "");
}

int32_t OL_CALL hostPostToGameThread(ol_task_fn task, void* taskContext, void* userData) {
    auto* ctx = static_cast<HostContext*>(userData);
    if (ctx == nullptr || task == nullptr) {
        return OL_ERR_INVALID_ARG;
    }
    ctx->postedTasks.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(ctx->mutex);
    ctx->pendingTasks.emplace_back(task, taskContext);
    return OL_OK;
}

int32_t OL_CALL hostVfsRead(
    const char* virtualPath,
    void* buffer,
    size_t bufferCapacity,
    size_t* outBytesRead,
    void* userData) {
    auto* ctx = static_cast<HostContext*>(userData);
    if (ctx != nullptr) {
        ctx->vfsReads.fetch_add(1, std::memory_order_relaxed);
    }
    // The test VFS holds one file. Contract (attach.h ol_vfs_read_fn): whole
    // file or OL_ERR_BUFFER_TOO_SMALL with the size; unknown path -> NOT_FOUND.
    if (virtualPath == nullptr || outBytesRead == nullptr || (buffer == nullptr && bufferCapacity != 0)) {
        return OL_ERR_INVALID_ARG;
    }
    if (std::strcmp(virtualPath, "virtual/probe.txt") != 0) {
        return kErrNotFound;
    }
    static constexpr const char kPayload[] = "fakehost-vfs-ok";
    constexpr size_t kSize = sizeof(kPayload) - 1;
    *outBytesRead = kSize;
    if (bufferCapacity < kSize) {
        return kErrBufferTooSmall;
    }
    std::memcpy(buffer, kPayload, kSize);
    return OL_OK;
}

bool bytesEqual(const uint8_t* a, const uint8_t* b, size_t n) {
    return std::memcmp(a, b, n) == 0;
}

}

int main(int argc, char** argv) {
    std::string fakegamePath = "fakegame.exe";
    std::string corePath = "OpenLoaderCore.dll";
    std::string manifestPath = "fakegame.toml";
    std::string configPath = "OpenLoader.toml";
    std::string pluginDir = "plugins";
    std::string imageKey = "fakegame-phase0-x64";
    std::string mode = "normal";

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--fakegame") == 0 && i + 1 < argc) {
            fakegamePath = argv[++i];
        } else if (std::strcmp(argv[i], "--core") == 0 && i + 1 < argc) {
            corePath = argv[++i];
        } else if (std::strcmp(argv[i], "--manifest") == 0 && i + 1 < argc) {
            manifestPath = argv[++i];
        } else if (std::strcmp(argv[i], "--config") == 0 && i + 1 < argc) {
            configPath = argv[++i];
        } else if (std::strcmp(argv[i], "--plugin-dir") == 0 && i + 1 < argc) {
            pluginDir = argv[++i];
        } else if (std::strcmp(argv[i], "--image-key") == 0 && i + 1 < argc) {
            imageKey = argv[++i];
        } else if (std::strcmp(argv[i], "--mode") == 0 && i + 1 < argc) {
            mode = argv[++i];
        } else {
            std::fprintf(stderr, "Unknown argument: %s\n", argv[i]);
            return 2;
        }
    }

    std::vector<uint8_t> fakegameBytes;
    std::string mapErr;
    if (!readFileBytes(fakegamePath, fakegameBytes, mapErr)) {
        std::fprintf(stderr, "read(%s) failed: %s\n", fakegamePath.c_str(), mapErr.c_str());
        return 10;
    }
    // R9: verify the marker before anything is mapped, loaded or run.
    if (!hasFakegameMarker(fakegameBytes, mapErr)) {
        std::fprintf(stderr, "REFUSED %s: not the OpenLoader fakegame (%s); nothing mapped\n",
            fakegamePath.c_str(), mapErr.c_str());
        return kExitNotFakegame;
    }

    MappedPe fakePe{};
    if (!mapFakegamePe(fakegameBytes, fakePe, mapErr)) {
        std::fprintf(stderr, "mapFakegamePe(%s) failed: %s\n", fakegamePath.c_str(), mapErr.c_str());
        return 10;
    }

    auto siteFrame = reinterpret_cast<SiteFrameFn>(resolveMappedExport(fakePe, "site_frame"));
    auto siteUi = reinterpret_cast<SiteUiFn>(resolveMappedExport(fakePe, "site_ui"));
    auto siteCreate = reinterpret_cast<SiteCreateFn>(resolveMappedExport(fakePe, "site_create"));
    auto siteDestroy = reinterpret_cast<SiteDestroyFn>(resolveMappedExport(fakePe, "site_destroy"));
    auto fakeEntry = reinterpret_cast<FakegameEntryFn>(resolveMappedExport(fakePe, "fakegame_entry"));
    auto getCounters = reinterpret_cast<FakegameGetCountersFn>(resolveMappedExport(fakePe, "fakegame_get_counters"));
    if (!siteFrame || !siteUi || !siteCreate || !siteDestroy || !fakeEntry || !getCounters) {
        std::fprintf(stderr, "Missing expected fakegame exports in %s\n", fakegamePath.c_str());
        unmapFakegame(fakePe);
        return 12;
    }

    HMODULE coreMod = LoadLibraryA(corePath.c_str());
    if (coreMod == nullptr) {
        std::fprintf(stderr, "LoadLibrary(%s) failed: err=%lu\n", corePath.c_str(), GetLastError());
        unmapFakegame(fakePe);
        return 13;
    }

    auto fnAttach = reinterpret_cast<ol_host_attach_fn>(GetProcAddress(coreMod, "ol_host_attach"));
    auto fnDetach = reinterpret_cast<ol_host_detach_fn>(GetProcAddress(coreMod, "ol_host_detach"));
    auto fnStats = reinterpret_cast<ol_host_get_stats_fn>(GetProcAddress(coreMod, "ol_host_get_stats"));
    if (!fnAttach || !fnDetach || !fnStats) {
        std::fprintf(stderr, "Missing attach exports in %s\n", corePath.c_str());
        FreeLibrary(coreMod);
        unmapFakegame(fakePe);
        return 14;
    }

    const auto* siteFramePtr = reinterpret_cast<const uint8_t*>(siteFrame);
    uint8_t preAttachBytes[32]{};
    std::memcpy(preAttachBytes, siteFramePtr, sizeof(preAttachBytes));

#if OL_FAKEHOST_V1
    // v1: ask the core's version first, and supply the image hash [LH-22].
    auto fnVersion = reinterpret_cast<ol_host_get_interface_version_fn>(
        GetProcAddress(coreMod, "ol_host_get_interface_version"));
    if (fnVersion == nullptr || fnVersion() < OL_HOST_ATTACH_INTERFACE_VERSION) {
        std::fprintf(stderr, "core does not implement host-attach v1\n");
        FreeLibrary(coreMod);
        unmapFakegame(fakePe);
        return 15;
    }
    std::string imageHash;
    if (!sha256Hex(fakegameBytes, imageHash)) {
        std::fprintf(stderr, "SHA-256 of the fakegame failed\n");
        FreeLibrary(coreMod);
        unmapFakegame(fakePe);
        return 16;
    }
    if (mode == "pe-header-cleared") {
        // Freeze item 3: the core must not need PE headers at moduleBase.
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(fakegameBytes.data());
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(fakegameBytes.data() + dos->e_lfanew);
        const size_t headerBytes = nt->OptionalHeader.SizeOfHeaders;
        DWORD oldProt = 0;
        VirtualProtect(fakePe.base, headerBytes, PAGE_READWRITE, &oldProt);
        std::memset(fakePe.base, 0, headerBytes);
        VirtualProtect(fakePe.base, headerBytes, PAGE_READONLY, &oldProt);
    }
#endif

    HostContext hostCtx{};
    ol_host_attach_info info{};
    info.structSize = sizeof(ol_host_attach_info);
#if OL_FAKEHOST_V1
    info.imageHash = mode == "bad-image-hash" ? "NOT-A-SHA256" : imageHash.c_str();
#endif
    info.interfaceVersion = OL_HOST_ATTACH_INTERFACE_VERSION;
    info.moduleBase = fakePe.base;
    info.moduleSize = fakePe.sizeOfImage;
    info.imageKey = imageKey.c_str();
    info.manifestPath = manifestPath.c_str();
    info.configPath = configPath.c_str();
    info.pluginDir = pluginDir.c_str();

    ol_host_services services{};
    services.structSize = sizeof(ol_host_services);
    services.userData = &hostCtx;
    if (mode != "null-services") {
        services.logSink = &hostLogSink;
        services.postToGameThread = &hostPostToGameThread;
        services.vfsRead = &hostVfsRead;
    }

    ol_core_callbacks callbacks{};
    callbacks.structSize = sizeof(ol_core_callbacks);

    int exitCode = 0;

    if (mode == "bad-struct-size") {
        ol_host_attach_info badInfo = info;
        badInfo.structSize = sizeof(ol_host_attach_info) - 4u;
        const int32_t rc1 = fnAttach(&badInfo, &services, &callbacks);

        ol_host_services badSvc = services;
        badSvc.structSize = 4u;
        const int32_t rc2 = fnAttach(&info, &badSvc, &callbacks);

        ol_core_callbacks badCb = callbacks;
        badCb.structSize = 0u;
        const int32_t rc3 = fnAttach(&info, &services, &badCb);

        ol_host_stats st{};
        st.structSize = sizeof(st);
        fnStats(&st);

        std::printf("mode=bad-struct-size rc1=%d rc2=%d rc3=%d attached=%u hooks=%u\n",
            rc1, rc2, rc3, st.attached, st.hooksInstalled);
        if (rc1 != OL_ERR_BAD_STRUCT_SIZE ||
            rc2 != OL_ERR_BAD_STRUCT_SIZE ||
            rc3 != OL_ERR_BAD_STRUCT_SIZE ||
            st.attached != 0 ||
            st.hooksInstalled != 0 ||
            !bytesEqual(preAttachBytes, siteFramePtr, sizeof(preAttachBytes))) {
            exitCode = 20;
        }
    } else if (mode == "bad-version") {
        ol_host_attach_info badVer = info;
        badVer.interfaceVersion = 999u;
        const int32_t rc = fnAttach(&badVer, &services, &callbacks);
        ol_host_stats st{};
        st.structSize = sizeof(st);
        fnStats(&st);
        std::printf("mode=bad-version rc=%d attached=%u hooks=%u\n", rc, st.attached, st.hooksInstalled);
        if (rc != OL_ERR_UNSUPPORTED_VERSION || st.attached != 0 || st.hooksInstalled != 0) {
            exitCode = 21;
        }
#if OL_FAKEHOST_V1
    } else if (mode == "bad-image-hash") {
        const int32_t rc = fnAttach(&info, &services, &callbacks);
        ol_host_stats st{};
        st.structSize = sizeof(st);
        fnStats(&st);
        std::printf("mode=bad-image-hash rc=%d attached=%u hooks=%u\n", rc, st.attached, st.hooksInstalled);
        if (rc != OL_ERR_INVALID_ARG || st.attached != 0 || st.hooksInstalled != 0 || callbacks.onFrame != nullptr) {
            exitCode = 22;
        }
#endif
    } else {
#if OL_FAKEHOST_V1
        // Freeze item 1: a newer host passes larger structs; the core reads v1.
        struct GrownInfo { ol_host_attach_info v1; const char* future; } grownInfo{info, "future-field"};
        struct GrownServices { ol_host_services v1; void* future; } grownServices{services, &hostCtx};
        struct GrownCallbacks { ol_core_callbacks v1; void* future; } grownCallbacks{callbacks, &hostCtx};
        const bool grown = mode == "grown-structs";
        if (grown) {
            grownInfo.v1.structSize = sizeof(GrownInfo);
            grownServices.v1.structSize = sizeof(GrownServices);
            grownCallbacks.v1.structSize = sizeof(GrownCallbacks);
        }
        const int32_t attachRc = grown ? fnAttach(&grownInfo.v1, &grownServices.v1, &grownCallbacks.v1)
                                       : fnAttach(&info, &services, &callbacks);
        if (grown) {
            callbacks = grownCallbacks.v1;
            if (grownCallbacks.future != &hostCtx || grownCallbacks.v1.structSize != sizeof(ol_core_callbacks)) {
                std::fprintf(stderr, "core wrote past ol_core_callbacks v1 or reported a wrong structSize\n");
                exitCode = 36;
            }
        }
#else
        const int32_t attachRc = fnAttach(&info, &services, &callbacks);
#endif
        if (attachRc != OL_OK) {
            std::fprintf(stderr, "ol_host_attach failed unexpectedly: rc=%d\n", attachRc);
            exitCode = 30;
        } else {
            if (callbacks.onGameCreate) callbacks.onGameCreate(7u);
            runPendingTasks(hostCtx);
            const uint64_t entryVal = fakeEntry(2u);
            const uint64_t directFrameVal = siteFrame(42u, 16667u, 1u, 0x99u);
            if (callbacks.onFrame) {
                callbacks.onFrame(0u);
                runPendingTasks(hostCtx);
                callbacks.onFrame(1u);
                runPendingTasks(hostCtx);
            }
            if (callbacks.onUiFrame) {
                callbacks.onUiFrame(0u);
                runPendingTasks(hostCtx);
            }
            if (callbacks.onGameDestroy) callbacks.onGameDestroy(7u);
            runPendingTasks(hostCtx);
            if (callbacks.onShutdown) callbacks.onShutdown();
            // Contract: run or discard every accepted task before detach.
            runPendingTasks(hostCtx);

            ol_host_stats beforeDetach{};
            beforeDetach.structSize = sizeof(beforeDetach);
            fnStats(&beforeDetach);

            const int32_t detachRc = fnDetach();
            const bool restoredOk = bytesEqual(preAttachBytes, siteFramePtr, sizeof(preAttachBytes));

            // Call site_frame once after detach to confirm the hook no longer increments.
            const uint64_t postDetachFrameVal = siteFrame(43u, 16667u, 1u, 0x99u);

            ol_host_stats afterDetach{};
            afterDetach.structSize = sizeof(afterDetach);
            fnStats(&afterDetach);

            uint64_t fgFrame = 0, fgUi = 0, fgCreate = 0, fgDestroy = 0;
            uint32_t fgTls = 0;
            getCounters(&fgFrame, &fgUi, &fgCreate, &fgDestroy, &fgTls);

            std::printf(
                "mode=%s attachRc=%d detachRc=%d verified=%u sites=%u/%u hooksBefore=%u hooksAfter=%u "
                "hookHitsBefore=%llu hookHitsAfter=%llu fgFrame=%llu fgUi=%llu fgCreate=%llu fgDestroy=%llu fgTls=%u "
                "cbFrame=%llu cbUi=%llu cbCreate=%llu cbDestroy=%llu cbShutdown=%llu "
                "posted=%u vfs=%u errors=%u restored=%d vals=0x%llx/0x%llx/0x%llx\n",
                mode.c_str(),
                attachRc,
                detachRc,
                beforeDetach.manifestVerified,
                beforeDetach.sitesMatched,
                beforeDetach.sitesChecked,
                beforeDetach.hooksInstalled,
                afterDetach.hooksInstalled,
                static_cast<unsigned long long>(beforeDetach.hookHitCount),
                static_cast<unsigned long long>(afterDetach.hookHitCount),
                static_cast<unsigned long long>(fgFrame),
                static_cast<unsigned long long>(fgUi),
                static_cast<unsigned long long>(fgCreate),
                static_cast<unsigned long long>(fgDestroy),
                fgTls,
                static_cast<unsigned long long>(afterDetach.frameCount),
                static_cast<unsigned long long>(afterDetach.uiFrameCount),
                static_cast<unsigned long long>(afterDetach.gameCreateCount),
                static_cast<unsigned long long>(afterDetach.gameDestroyCount),
                static_cast<unsigned long long>(afterDetach.shutdownCount),
                afterDetach.postedTasks,
                afterDetach.vfsProbes,
                hostCtx.errorLines.load(),
                restoredOk ? 1 : 0,
                static_cast<unsigned long long>(entryVal),
                static_cast<unsigned long long>(directFrameVal),
                static_cast<unsigned long long>(postDetachFrameVal));

            if (detachRc != OL_OK || !restoredOk || afterDetach.attached != 0 || afterDetach.hooksInstalled != 0) {
                exitCode = 31;
            } else if (mode == "normal" || mode == "grown-structs" || mode == "pe-header-cleared") {
                if (beforeDetach.manifestVerified != 1u ||
                    beforeDetach.hooksInstalled != 1u ||
                    beforeDetach.hookHitCount != 3u ||
                    afterDetach.hookHitCount != 3u ||
                    fgFrame != 4u ||
                    fgTls != 1u ||
                    afterDetach.frameCount != 2u ||
                    afterDetach.uiFrameCount != 1u ||
                    afterDetach.gameCreateCount != 1u ||
                    afterDetach.gameDestroyCount != 1u ||
                    afterDetach.shutdownCount != 1u ||
                    afterDetach.postedTasks != 1u ||
                    afterDetach.vfsProbes != 1u ||
                    hostCtx.errorLines != 0u) {
                    exitCode = 32;
                }
            } else if (mode == "null-services") {
                if (beforeDetach.manifestVerified != 1u ||
                    beforeDetach.hooksInstalled != 1u ||
                    beforeDetach.hookHitCount != 3u ||
                    afterDetach.hookHitCount != 3u ||
                    afterDetach.postedTasks != 0u ||
                    afterDetach.vfsProbes != 0u) {
                    exitCode = 33;
                }
            } else if (mode == "bad-hash" || mode == "bad-key") {
                if (beforeDetach.manifestVerified != 0u ||
                    beforeDetach.hooksInstalled != 0u ||
                    beforeDetach.hookHitCount != 0u ||
                    afterDetach.hookHitCount != 0u ||
                    hostCtx.errorLines == 0u) {
                    exitCode = 34;
                }
            } else {
                std::fprintf(stderr, "Unknown mode: %s\n", mode.c_str());
                exitCode = 35;
            }
        }
    }

    const BOOL unloadedCore = FreeLibrary(coreMod);
    unmapFakegame(fakePe);
    if (!unloadedCore) {
        std::fprintf(stderr, "FreeLibrary(OpenLoaderCore.dll) failed\n");
        if (exitCode == 0) {
            exitCode = 40;
        }
    }
    return exitCode;
}
