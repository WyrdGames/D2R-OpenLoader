// Wine unit tests for clean91923 .olpatch loader, in-image .olovl two-stage patcher, and BSS probe.

#include "clean91923_bss_pe.hpp"
#include "clean91923_loader.hpp"
#include "clean91923_patches.hpp"
#include "ol_mapper/sha256.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace olp::clean91923;

int g_failures = 0;

void check(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

void appendBytes(std::vector<uint8_t>& dst, std::initializer_list<uint8_t> bytes) {
    dst.insert(dst.end(), bytes.begin(), bytes.end());
}

void appendLe32(std::vector<uint8_t>& dst, uint32_t value) {
    dst.push_back(static_cast<uint8_t>(value & 0xFFu));
    dst.push_back(static_cast<uint8_t>((value >> 8) & 0xFFu));
    dst.push_back(static_cast<uint8_t>((value >> 16) & 0xFFu));
    dst.push_back(static_cast<uint8_t>((value >> 24) & 0xFFu));
}

void appendFill(std::vector<uint8_t>& dst, size_t count, uint8_t value) {
    dst.insert(dst.end(), count, value);
}

void recomputeContentSha256(std::vector<uint8_t>& buf) {
    if (buf.size() < kOlPatchHeaderSize) return;
    ol::mapper::Sha256Context ctx{};
    ol::mapper::sha256Init(ctx);
    ol::mapper::sha256Update(ctx, buf.data(), 0x58u);
    if (buf.size() > kOlPatchHeaderSize) {
        ol::mapper::sha256Update(ctx, buf.data() + kOlPatchHeaderSize, buf.size() - kOlPatchHeaderSize);
    }
    ol::mapper::sha256Final(ctx, buf.data() + 0x58u);
}

struct TempFileGuard {
    std::wstring path;
    ~TempFileGuard() {
        if (!path.empty()) DeleteFileW(path.c_str());
    }
};

bool createTempFilePath(const wchar_t* prefix, std::wstring& outPath) {
    wchar_t tempDir[MAX_PATH] = {};
    wchar_t tempFile[MAX_PATH] = {};
    const DWORD dirLen = GetTempPathW(MAX_PATH, tempDir);
    if (dirLen == 0 || dirLen >= MAX_PATH) return false;
    if (GetTempFileNameW(tempDir, prefix, 0, tempFile) == 0) return false;
    outPath = tempFile;
    return true;
}

bool writeAllBytes(const std::wstring& path, const uint8_t* data, size_t size) {
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const BOOL ok = (size == 0)
                        ? TRUE
                        : WriteFile(hFile, data, static_cast<DWORD>(size), &written, nullptr);
    CloseHandle(hFile);
    return ok != 0 && written == size;
}

bool readAllBytes(const fs::path& path, std::vector<uint8_t>& out) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return false;
    const std::streamoff sz = f.tellg();
    if (sz < 0) return false;
    out.resize(static_cast<size_t>(sz));
    f.seekg(0, std::ios::beg);
    if (sz > 0 && !f.read(reinterpret_cast<char*>(out.data()), sz)) return false;
    return true;
}

uint64_t mockCompatThunk(uint64_t x) {
    return x + 0x1111ULL;
}

uint64_t mockCompatIat(uint64_t x) {
    return x + 0x2222ULL;
}

uint64_t mockCompatVtable(uint64_t x) {
    return x + 0x3333ULL;
}

uint64_t mockCompatVtableHooked(uint64_t x) {
    return x + 0x9999ULL;
}

uint64_t mockCompatDataFn(uint64_t x) {
    return x + 0x4444ULL;
}

uint64_t mockK32Override() {
    return 0xCAFEBABEULL;
}

struct MockResolverCtx {
    uint16_t failOrdinal = 0;
    const char* failName = nullptr;
};

void* mockResolveOrdinal(void* rawCtx, uint16_t ordinal) {
    const auto* ctx = static_cast<const MockResolverCtx*>(rawCtx);
    if (ctx && ctx->failOrdinal == ordinal) return nullptr;
    switch (ordinal) {
        case 10: return reinterpret_cast<void*>(&mockCompatThunk);
        case 20: return reinterpret_cast<void*>(&mockCompatIat);
        case 30: return reinterpret_cast<void*>(&mockCompatVtable);
        case 40: return reinterpret_cast<void*>(&mockCompatDataFn);
        default: return nullptr;
    }
}

void* mockResolveName(void* rawCtx, const char* name) {
    const auto* ctx = static_cast<const MockResolverCtx*>(rawCtx);
    if (ctx && ctx->failName && name && std::strcmp(ctx->failName, name) == 0) return nullptr;
    if (name && std::strcmp(name, "GetCommandLineW") == 0) {
        return reinterpret_cast<void*>(&mockK32Override);
    }
    return nullptr;
}

constexpr uint32_t kSynTimestamp = 0x12345678u;
constexpr uint32_t kSynCleanImageSize = 0x4000u;
constexpr uint32_t kSynOlovlRva = 0x4000u;
constexpr uint32_t kSynOlovlSize = 0x8000u;
constexpr uint32_t kSynExtImageSize = kSynCleanImageSize + kSynOlovlSize;
constexpr uint32_t kSynIatRva = 0x6000u;
constexpr uint32_t kSynAuxDataRva = 0x9000u;
constexpr uint32_t kSynCaveRva = 0xA000u;
constexpr uint32_t kTextRva = 0x1000u;
constexpr uint32_t kRdataRva = 0x2000u;
constexpr uint32_t kDataRva = 0x3000u;
constexpr uint32_t kSecSize = 0x1000u;
constexpr uint64_t kOrigK32Sentinel = 0x00007FF012345678ULL;

struct SyntheticFixture {
    uint8_t* image = nullptr;
    PatchTable table{};

    std::array<ThunkSlotMeta, 4> thunkSlots = {{
        {10u, 0x1000u, 0x1FF0u, 0u},
        {20u, 0x1008u, kNoThunk, 0u},
        {30u, 0x1010u, 0x1FF8u, 0u},
        {40u, 0x1018u, 0x2000u, 0u},
    }};
    std::vector<uint8_t> caveBytes;
    std::array<CaveReloc, 2> caveRelocs = {{
        {2, 6, 0x3000u},
        {7, 11, 0x1068u},
    }};
    std::vector<uint8_t> cleanBytes;
    std::vector<uint8_t> patchBytes;
    std::array<BytePatchEntry, 6> bytePatches = {{
        {0x1000u, 0u, 6u, 0u, 0u, 0u, 0u},
        {0x1020u, 6u, 14u, 0u, 1u, 0u, 0u},
        {0x1040u, 20u, 15u, 1u, 1u, 0u, 0u},
        {0x1060u, 35u, 5u, 2u, 1u, 0u, 0u},
        {0x10B0u, 40u, 4u, 3u, 1u, 0u, 0u},
        {0x3000u, 44u, 4u, 0u, 0u, 1u, 0u},
    }};
    std::array<RelocEntry, 4> textRelocs = {{
        {5u, static_cast<uint8_t>(RelocKind::Rip32ToThunk), 0u, 0x1029u, 0u},
        {6u, static_cast<uint8_t>(RelocKind::Rip32ToCompatIat), 0u, 0x104Au, 1u},
        {1u, static_cast<uint8_t>(RelocKind::Rip32ToCave), 0u, 0x1065u, 0u},
        {0u, static_cast<uint8_t>(RelocKind::ImageRel32ToCave), 0u, 0u, 16u},
    }};
    std::array<PtrSlotPatch, 3> ptrSlotPatches = {{
        {0x2000u, 0x10A0u, 2u, 0u, 0u},
        {0x3010u, 0u, 3u, 1u, 0u},
        {0x3018u, 0x1000u, 2u, 1u, 0u},
    }};
    std::array<Kernel32IatOverride, 1> k32Overrides = {{
        {0x2008u, 100u, "GetCommandLineW"},
    }};

    void buildSyntheticBlobs() {
        caveBytes.clear();
        appendBytes(caveBytes, {0x8Bu, 0x05u});
        appendLe32(caveBytes, 0u);
        caveBytes.push_back(0xE9u);
        appendLe32(caveBytes, 0u);
        appendFill(caveBytes, 5u, 0xCCu);
        caveBytes.push_back(0xB8u);
        appendLe32(caveBytes, 0x777u);
        caveBytes.push_back(0xC3u);

        cleanBytes.clear();
        cleanBytes.push_back(0xB8u);
        appendLe32(cleanBytes, 1u);
        cleanBytes.push_back(0xC3u);
        appendBytes(cleanBytes, {0x48u, 0x83u, 0xECu, 0x28u});
        cleanBytes.push_back(0xB8u);
        appendLe32(cleanBytes, 0u);
        appendBytes(cleanBytes, {0x48u, 0x83u, 0xC4u, 0x28u, 0xC3u});
        appendBytes(cleanBytes, {0x48u, 0x83u, 0xECu, 0x28u});
        appendFill(cleanBytes, 6u, 0x90u);
        appendBytes(cleanBytes, {0x48u, 0x83u, 0xC4u, 0x28u, 0xC3u});
        cleanBytes.push_back(0xB8u);
        appendLe32(cleanBytes, 7u);
        appendLe32(cleanBytes, 0x10A0u);
        appendLe32(cleanBytes, 0x1000u);

        patchBytes.clear();
        patchBytes.push_back(0xB8u);
        appendLe32(patchBytes, 42u);
        patchBytes.push_back(0xC3u);
        appendBytes(patchBytes, {0x48u, 0x83u, 0xECu, 0x28u});
        patchBytes.push_back(0xE8u);
        appendLe32(patchBytes, 0u);
        appendBytes(patchBytes, {0x48u, 0x83u, 0xC4u, 0x28u, 0xC3u});
        appendBytes(patchBytes, {0x48u, 0x83u, 0xECu, 0x28u});
        appendBytes(patchBytes, {0xFFu, 0x15u});
        appendLe32(patchBytes, 0u);
        appendBytes(patchBytes, {0x48u, 0x83u, 0xC4u, 0x28u, 0xC3u});
        patchBytes.push_back(0xE9u);
        appendLe32(patchBytes, 0u);
        appendLe32(patchBytes, 0u);
        appendLe32(patchBytes, 0x5000u);
    }

    void bindTablePointers() {
        table.expectedTimeDateStamp = kSynTimestamp;
        table.expectedSizeOfImage = kSynCleanImageSize;
        table.expectedExtendedSizeOfImage = kSynExtImageSize;
        table.overlaySectionRva = kSynOlovlRva;
        table.overlaySectionSize = kSynOlovlSize;
        table.iatBaseRva = kSynIatRva;
        table.auxDataBaseRva = kSynAuxDataRva;
        table.caveBaseRva = kSynCaveRva;
        table.excludedSiteCount = 0;
        table.thunkSlots = thunkSlots.data();
        table.thunkSlotCount = thunkSlots.size();
        table.caveBytes = caveBytes.data();
        table.caveSize = caveBytes.size();
        table.caveRelocs = caveRelocs.data();
        table.caveRelocCount = caveRelocs.size();
        table.cleanBytes = cleanBytes.data();
        table.patchBytes = patchBytes.data();
        table.byteBlobSize = cleanBytes.size();
        table.bytePatches = bytePatches.data();
        table.bytePatchCount = bytePatches.size();
        table.textRelocs = textRelocs.data();
        table.textRelocCount = textRelocs.size();
        table.ptrSlotPatches = ptrSlotPatches.data();
        table.ptrSlotPatchCount = ptrSlotPatches.size();
        table.kernel32Overrides = k32Overrides.data();
        table.kernel32OverrideCount = k32Overrides.size();
    }

    bool init() {
        buildSyntheticBlobs();
        if (caveBytes.size() != 22u || cleanBytes.size() != 48u || patchBytes.size() != 48u) return false;

        image = static_cast<uint8_t*>(
            VirtualAlloc(nullptr, kSynExtImageSize, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        if (!image) return false;
        std::memset(image, 0, kSynExtImageSize);

        auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(image);
        dos->e_magic = IMAGE_DOS_SIGNATURE;
        dos->e_lfanew = 0x80;

        auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(image + dos->e_lfanew);
        nt->Signature = IMAGE_NT_SIGNATURE;
        nt->FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64;
        nt->FileHeader.NumberOfSections = 4;
        nt->FileHeader.TimeDateStamp = kSynTimestamp;
        nt->FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER64);
        nt->OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC;
        nt->OptionalHeader.SizeOfImage = kSynExtImageSize;
        nt->OptionalHeader.SectionAlignment = kSecSize;
        nt->OptionalHeader.FileAlignment = 0x200;

        auto* secs = IMAGE_FIRST_SECTION(nt);
        std::memcpy(secs[0].Name, ".text", 5);
        secs[0].Misc.VirtualSize = kSecSize;
        secs[0].VirtualAddress = kTextRva;
        secs[0].SizeOfRawData = kSecSize;

        std::memcpy(secs[1].Name, ".rdata", 6);
        secs[1].Misc.VirtualSize = kSecSize;
        secs[1].VirtualAddress = kRdataRva;
        secs[1].SizeOfRawData = kSecSize;

        std::memcpy(secs[2].Name, ".data", 5);
        secs[2].Misc.VirtualSize = kSecSize;
        secs[2].VirtualAddress = kDataRva;
        secs[2].SizeOfRawData = kSecSize;

        std::memcpy(secs[3].Name, ".olovl", 6);
        secs[3].Misc.VirtualSize = kSynOlovlSize;
        secs[3].VirtualAddress = kSynOlovlRva;
        secs[3].SizeOfRawData = 0;
        secs[3].Characteristics = kOlovlSectionChars;

        for (const BytePatchEntry& e : bytePatches) {
            std::memcpy(image + e.rva, cleanBytes.data() + e.blobOffset, e.length);
        }

        const uint8_t caveTail[] = {0x90, 0x90, 0x90, 0x83, 0xC0, 0x10, 0xC3};
        std::memcpy(image + 0x1065u, caveTail, sizeof(caveTail));

        const uint8_t switchDispatch[] = {
            0x8B, 0x05, 0x2A, 0x00, 0x00, 0x00,
            0x48, 0x01, 0xC8,
            0xFF, 0xE0,
        };
        std::memcpy(image + 0x1080u, switchDispatch, sizeof(switchDispatch));

        const uint8_t switchDefault[] = {0xB8, 0x09, 0x00, 0x00, 0x00, 0xC3};
        std::memcpy(image + 0x10A0u, switchDefault, sizeof(switchDefault));

        const uint64_t baseAddr = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(image));
        const uint64_t origVtable = baseAddr + 0x10A0u;
        const uint64_t origDataFn = baseAddr + 0x1000u;
        std::memcpy(image + 0x2000u, &origVtable, sizeof(origVtable));
        std::memcpy(image + 0x2008u, &kOrigK32Sentinel, sizeof(kOrigK32Sentinel));
        const uint64_t zero = 0ULL;
        std::memcpy(image + 0x3010u, &zero, sizeof(zero));
        std::memcpy(image + 0x3018u, &origDataFn, sizeof(origDataFn));

        DWORD oldProt = 0;
        if (!VirtualProtect(image, kSecSize, PAGE_READONLY, &oldProt)) return false;
        if (!VirtualProtect(image + kTextRva, kSecSize, PAGE_EXECUTE_READ, &oldProt)) return false;
        if (!VirtualProtect(image + kRdataRva, kSecSize, PAGE_READONLY, &oldProt)) return false;
        if (!VirtualProtect(image + kSynOlovlRva, kSynOlovlSize, PAGE_READWRITE, &oldProt)) return false;
        FlushInstructionCache(GetCurrentProcess(), image + kTextRva, kSecSize);

        bindTablePointers();
        return true;
    }

    ~SyntheticFixture() {
        if (image) {
            VirtualFree(image, 0, MEM_RELEASE);
            image = nullptr;
        }
    }
};

DWORD queryProtect(const void* addr) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(addr, &mbi, sizeof(mbi)) == 0) return 0;
    return mbi.Protect;
}

bool allBytesEqual(const uint8_t* ptr, size_t len, uint8_t val) {
    for (size_t i = 0; i < len; ++i) {
        if (ptr[i] != val) return false;
    }
    return true;
}

bool patchTablesEqual(const PatchTable& a, const PatchTable& b) {
    if (a.expectedTimeDateStamp != b.expectedTimeDateStamp ||
        a.expectedSizeOfImage != b.expectedSizeOfImage ||
        a.expectedExtendedSizeOfImage != b.expectedExtendedSizeOfImage ||
        a.overlaySectionRva != b.overlaySectionRva ||
        a.overlaySectionSize != b.overlaySectionSize ||
        a.iatBaseRva != b.iatBaseRva ||
        a.auxDataBaseRva != b.auxDataBaseRva ||
        a.caveBaseRva != b.caveBaseRva ||
        a.excludedSiteCount != b.excludedSiteCount) {
        return false;
    }
    if (a.thunkSlotCount != b.thunkSlotCount || a.caveSize != b.caveSize ||
        a.caveRelocCount != b.caveRelocCount || a.byteBlobSize != b.byteBlobSize ||
        a.bytePatchCount != b.bytePatchCount || a.textRelocCount != b.textRelocCount ||
        a.ptrSlotPatchCount != b.ptrSlotPatchCount ||
        a.kernel32OverrideCount != b.kernel32OverrideCount) {
        return false;
    }
    for (size_t i = 0; i < a.thunkSlotCount; ++i) {
        const ThunkSlotMeta& x = a.thunkSlots[i];
        const ThunkSlotMeta& y = b.thunkSlots[i];
        if (x.ordinal != y.ordinal || x.iatOffset != y.iatOffset ||
            x.thunkOffset != y.thunkOffset || x.reserved != y.reserved) {
            return false;
        }
    }
    if (a.caveSize > 0 && std::memcmp(a.caveBytes, b.caveBytes, a.caveSize) != 0) return false;
    for (size_t i = 0; i < a.caveRelocCount; ++i) {
        const CaveReloc& x = a.caveRelocs[i];
        const CaveReloc& y = b.caveRelocs[i];
        if (x.dispOffset != y.dispOffset || x.nextInsnOffset != y.nextInsnOffset ||
            x.targetImageRva != y.targetImageRva) {
            return false;
        }
    }
    if (a.byteBlobSize > 0) {
        if (std::memcmp(a.cleanBytes, b.cleanBytes, a.byteBlobSize) != 0) return false;
        if (std::memcmp(a.patchBytes, b.patchBytes, a.byteBlobSize) != 0) return false;
    }
    for (size_t i = 0; i < a.bytePatchCount; ++i) {
        const BytePatchEntry& x = a.bytePatches[i];
        const BytePatchEntry& y = b.bytePatches[i];
        if (x.rva != y.rva || x.blobOffset != y.blobOffset || x.length != y.length ||
            x.relocStart != y.relocStart || x.relocCount != y.relocCount ||
            x.sectionKind != y.sectionKind || x.reserved != y.reserved) {
            return false;
        }
    }
    for (size_t i = 0; i < a.textRelocCount; ++i) {
        const RelocEntry& x = a.textRelocs[i];
        const RelocEntry& y = b.textRelocs[i];
        if (x.offsetInPatch != y.offsetInPatch || x.kind != y.kind || x.reserved != y.reserved ||
            x.nextInsnRva != y.nextInsnRva || x.targetIndex != y.targetIndex) {
            return false;
        }
    }
    for (size_t i = 0; i < a.ptrSlotPatchCount; ++i) {
        const PtrSlotPatch& x = a.ptrSlotPatches[i];
        const PtrSlotPatch& y = b.ptrSlotPatches[i];
        if (x.slotRva != y.slotRva || x.expectedOrigRva != y.expectedOrigRva ||
            x.slotIndex != y.slotIndex || x.sectionKind != y.sectionKind || x.reserved != y.reserved) {
            return false;
        }
    }
    for (size_t i = 0; i < a.kernel32OverrideCount; ++i) {
        const Kernel32IatOverride& x = a.kernel32Overrides[i];
        const Kernel32IatOverride& y = b.kernel32Overrides[i];
        if (x.iatRva != y.iatRva || x.compatOrdinal != y.compatOrdinal ||
            x.exportName == nullptr || y.exportName == nullptr ||
            std::strcmp(x.exportName, y.exportName) != 0) {
            return false;
        }
    }
    return true;
}

void testSyntheticTwoStageEndToEnd() {
    SyntheticFixture fx;
    check(fx.init(), "synthetic PE fixture initialized with RX .text, RO .rdata, RW .data, RW zero .olovl");
    if (!fx.image) return;

    std::vector<uint8_t> snapText(fx.image + kTextRva, fx.image + kTextRva + kSecSize);
    std::vector<uint8_t> snapRdata(fx.image + kRdataRva, fx.image + kRdataRva + kSecSize);
    std::vector<uint8_t> snapData(fx.image + kDataRva, fx.image + kDataRva + kSecSize);
    std::vector<uint8_t> snapOlovl(fx.image + kSynOlovlRva, fx.image + kSynOlovlRva + kSynOlovlSize);

    using Fn0 = uint32_t (*)();
    using Fn1 = uint64_t (*)(uint64_t);
    using SwitchFn = uint32_t (*)(uintptr_t);

    const uintptr_t imgBase = reinterpret_cast<uintptr_t>(fx.image);
    auto inlineFn = reinterpret_cast<Fn0>(fx.image + 0x1000u);
    auto thunkCaller = reinterpret_cast<Fn1>(fx.image + 0x1020u);
    auto iatCaller = reinterpret_cast<Fn1>(fx.image + 0x1040u);
    auto caveCaller = reinterpret_cast<Fn0>(fx.image + 0x1060u);
    auto switchCaller = reinterpret_cast<SwitchFn>(fx.image + 0x1080u);

    check(inlineFn() == 1u, "clean .text inline function returns 1");
    check(caveCaller() == 0x17u, "clean .text cave site returns 0x17");
    check(switchCaller(imgBase) == 9u, "clean switch jump table returns 9");

    // Stage 1: preparePatchesWithResolver must resolve + verify with ZERO image writes.
    MockResolverCtx resolverCtx{};
    AppliedState state{};
    std::string err;
    const bool prepared = preparePatchesWithResolver(
        fx.image, kSynExtImageSize, &resolverCtx, &mockResolveOrdinal, &mockResolveName,
        fx.table, state, err);
    check(prepared && err.empty(), "Stage 1 preparePatchesWithResolver succeeds");
    check(state.prepared && !state.applied && state.resolvedCompatExports.size() == 4u,
          "Stage 1 sets prepared=true, applied=false, and stores resolved exports");
    const bool zeroMutatedAfterPrepare =
        std::memcmp(fx.image + kTextRva, snapText.data(), kSecSize) == 0 &&
        std::memcmp(fx.image + kRdataRva, snapRdata.data(), kSecSize) == 0 &&
        std::memcmp(fx.image + kDataRva, snapData.data(), kSecSize) == 0 &&
        std::memcmp(fx.image + kSynOlovlRva, snapOlovl.data(), kSynOlovlSize) == 0;
    check(zeroMutatedAfterPrepare, "Stage 1 mutates 0 bytes across .text/.rdata/.data/.olovl");
    check(inlineFn() == 1u && caveCaller() == 0x17u && switchCaller(imgBase) == 9u,
          "Stage 1 leaves clean .text executing original behavior");

    // Stage 2: commitPatches populates .olovl and writes .text/.rdata/.data.
    ApplyStats stats{};
    const bool committed = commitPatches(fx.table, state, stats, err);
    check(committed && err.empty(), "Stage 2 commitPatches succeeds");
    check(state.prepared && state.applied && state.savedKernel32Count == 1u &&
              state.savedKernel32Iat[0] == kOrigK32Sentinel,
          "Stage 2 records applied=true and saved KERNEL32 IAT slot");
    check(stats.compatExportsResolved == 4u && stats.thunksEmitted == 3u &&
              stats.textPatchesApplied == 5u && stats.dataBytePatchesApplied == 1u &&
              stats.rdataPtrSlotsWritten == 1u && stats.dataPtrSlotsWritten == 2u &&
              stats.kernel32IatOverrides == 1u && stats.caveRelocsApplied == 2u &&
              stats.textRelocsApplied == 4u,
          "Stage 2 ApplyStats matches exact counts (including thunksEmitted == 3)");

    check(queryProtect(fx.image + kTextRva) == PAGE_EXECUTE_READ, ".text remains PAGE_EXECUTE_READ after commit");
    check(queryProtect(fx.image + kRdataRva) == PAGE_READONLY, ".rdata remains PAGE_READONLY after commit");
    check(queryProtect(fx.image + kSynOlovlRva) == PAGE_NOACCESS &&
              queryProtect(fx.image + kSynOlovlRva + 0x1000u) == PAGE_NOACCESS,
          ".olovl gap [0x4000..0x5fff] locked PAGE_NOACCESS");
    check(queryProtect(fx.image + kSynIatRva) == PAGE_READONLY,
          "overlay IAT header [0x6000..0x6fff] locked PAGE_READONLY");
    check(queryProtect(fx.image + kSynIatRva + 0x1000u) == PAGE_EXECUTE_READ &&
              queryProtect(fx.image + kSynIatRva + 0x2000u) == PAGE_EXECUTE_READ,
          "overlay IAT + thunks [0x7000..0x8fff] locked PAGE_EXECUTE_READ");
    check(queryProtect(fx.image + kSynAuxDataRva) == PAGE_READONLY,
          "overlay auxData [0x9000..0x9fff] locked PAGE_READONLY");
    check(queryProtect(fx.image + kSynCaveRva) == PAGE_EXECUTE_READ &&
              queryProtect(fx.image + kSynCaveRva + 0x1000u) == PAGE_EXECUTE_READ,
          "overlay cave [0xa000..0xbfff] locked PAGE_EXECUTE_READ");

    check(allBytesEqual(fx.image + kSynIatRva, 0x1000u, 0x00u), "overlay IAT header page is all zero");
    check(allBytesEqual(fx.image + kSynAuxDataRva, 0x1000u, 0x00u), "overlay auxData page is all zero");
    uint64_t unusedIat = 1ULL;
    std::memcpy(&unusedIat, fx.image + kSynIatRva + 0x1020u, sizeof(unusedIat));
    check(unusedIat == 0ULL, "unused/excluded overlay IAT slot stays 0");
    check(allBytesEqual(fx.image + kSynIatRva + 0x2010u, 0x10u, 0xCCu),
          "unused/excluded overlay thunk area stays 0xCC");
    check(allBytesEqual(fx.image + kSynCaveRva + fx.caveBytes.size(), 0x20u, 0xCCu),
          "overlay cave tail padding is 0xCC");

    check(inlineFn() == 42u, "live exec: plain inline .text patch returns 42");
    check(thunkCaller(0x100ULL) == 0x1211ULL, "live exec: Rip32ToThunk call reaches mockCompatThunk");
    check(iatCaller(0x200ULL) == 0x2422ULL, "live exec: Rip32ToCompatIat call reaches mockCompatIat");
    check(caveCaller() == 0x5010u,
          "live exec: Rip32ToCave reads patched .data global via CaveReloc and returns to .text");
    check(switchCaller(imgBase) == 0x777u,
          "live exec: unsigned 32-bit ImageRel32ToCave switch table dispatches to in-image cave");

    uint64_t vtablePtr = 0;
    std::memcpy(&vtablePtr, fx.image + 0x2000u, sizeof(vtablePtr));
    const uint64_t expectedVtableThunk = static_cast<uint64_t>(imgBase) + kSynIatRva + 0x1FF8u;
    check(vtablePtr == expectedVtableThunk,
          "vtable equality: .rdata vtable slot equals imageBase + iatBaseRva + thunkOffset");
    check(reinterpret_cast<Fn1>(vtablePtr)(0x300ULL) == 0x3633ULL,
          "live exec: .rdata vtable PtrSlotPatch invokes mockCompatVtable via overlay thunk");

    // Verify plugin-style overlay IAT hook updates calls through the vtable thunk seamlessly.
    {
        uint8_t* iatSlotPtr = fx.image + kSynIatRva + 0x1010u;
        DWORD prevProt = 0;
        const bool vp1 = VirtualProtect(iatSlotPtr, sizeof(uint64_t), PAGE_EXECUTE_READWRITE, &prevProt) != 0;
        const uint64_t origSlot = reinterpret_cast<uint64_t>(&mockCompatVtable);
        const uint64_t hookSlot = reinterpret_cast<uint64_t>(&mockCompatVtableHooked);
        if (vp1) std::memcpy(iatSlotPtr, &hookSlot, sizeof(hookSlot));
        const uint64_t hookedResult = reinterpret_cast<Fn1>(vtablePtr)(0x300ULL);
        if (vp1) {
            std::memcpy(iatSlotPtr, &origSlot, sizeof(origSlot));
            DWORD tmp = 0;
            VirtualProtect(iatSlotPtr, sizeof(uint64_t), prevProt, &tmp);
        }
        check(vp1 && hookedResult == 0x9C99ULL,
              "live exec: hooking overlay IAT slot intercepts vtable thunk calls");
    }

    uint64_t k32Ptr = 0;
    std::memcpy(&k32Ptr, fx.image + 0x2008u, sizeof(k32Ptr));
    check(reinterpret_cast<uint64_t (*)()>(k32Ptr)() == 0xCAFEBABEULL,
          "live exec: .rdata KERNEL32 IAT override invokes mockK32Override");

    uint64_t dataNullSlot = 0;
    std::memcpy(&dataNullSlot, fx.image + 0x3010u, sizeof(dataNullSlot));
    check(dataNullSlot == static_cast<uint64_t>(imgBase) + kSynIatRva + 0x2000u &&
              reinterpret_cast<Fn1>(dataNullSlot)(0x400ULL) == 0x4844ULL,
          "live exec: .data NULL PtrSlotPatch equals overlay thunk and invokes mockCompatDataFn");

    uint64_t dataOrigSlot = 0;
    std::memcpy(&dataOrigSlot, fx.image + 0x3018u, sizeof(dataOrigSlot));
    check(dataOrigSlot == expectedVtableThunk &&
              reinterpret_cast<Fn1>(dataOrigSlot)(0x500ULL) == 0x3833ULL,
          "live exec: .data non-NULL PtrSlotPatch equals overlay thunk and invokes mockCompatVtable");

    const bool unapplied = unapplyPatches(fx.table, state, err);
    check(unapplied && err.empty(), "unapplyPatches succeeds");
    check(!state.applied && !state.prepared && state.resolvedCompatExports.empty(),
          "unapplyPatches clears applied, prepared, and resolved exports");
    check(std::memcmp(fx.image + kTextRva, snapText.data(), kSecSize) == 0,
          "unapplyPatches restores .text bit-for-bit");
    check(std::memcmp(fx.image + kRdataRva, snapRdata.data(), kSecSize) == 0,
          "unapplyPatches restores .rdata bit-for-bit");
    check(std::memcmp(fx.image + kDataRva, snapData.data(), kSecSize) == 0,
          "unapplyPatches restores .data bit-for-bit");
    check(queryProtect(fx.image + kSynOlovlRva) == PAGE_READONLY &&
              allBytesEqual(fx.image + kSynOlovlRva, kSynOlovlSize, 0x00u),
          "unapplyPatches zeroes .olovl and locks PAGE_READONLY");
    check(queryProtect(fx.image + kRdataRva) == PAGE_READONLY, "unapplyPatches keeps .rdata PAGE_READONLY");
    check(queryProtect(fx.image + kTextRva) == PAGE_EXECUTE_READ, "unapplyPatches keeps .text PAGE_EXECUTE_READ");
    check(inlineFn() == 1u && caveCaller() == 0x17u && switchCaller(imgBase) == 9u,
          "live exec: restored clean .text executes original behavior");

    // Convenience wrapper round-trip after unapplyPatches (starting from PAGE_READONLY zero .olovl).
    AppliedState wrapState{};
    ApplyStats wrapStats{};
    const bool wrapOk = applyPatchesWithResolver(
        fx.image, kSynExtImageSize, &resolverCtx, &mockResolveOrdinal, &mockResolveName,
        fx.table, wrapState, wrapStats, err);
    check(wrapOk && wrapState.applied && inlineFn() == 42u,
          "applyPatchesWithResolver wrapper succeeds after unapplyPatches");
    check(unapplyPatches(fx.table, wrapState, err), "wrapper state unapplyPatches succeeds");
}

void testFailClosedPreVerification() {
    auto runFailCase = [](const std::string& label, auto mutateFn, MockResolverCtx resolverCtx) {
        SyntheticFixture fx;
        if (!fx.init()) {
            check(false, label + " (fixture init failed)");
            return;
        }
        mutateFn(fx);

        std::vector<uint8_t> snapText(fx.image + kTextRva, fx.image + kTextRva + kSecSize);
        std::vector<uint8_t> snapRdata(fx.image + kRdataRva, fx.image + kRdataRva + kSecSize);
        std::vector<uint8_t> snapData(fx.image + kDataRva, fx.image + kDataRva + kSecSize);
        std::vector<uint8_t> snapOlovl(fx.image + kSynOlovlRva, fx.image + kSynOlovlRva + kSynOlovlSize);

        AppliedState state{};
        std::string err;
        const bool ok = preparePatchesWithResolver(
            fx.image, kSynExtImageSize, &resolverCtx, &mockResolveOrdinal, &mockResolveName,
            fx.table, state, err);
        const bool zeroMutated =
            std::memcmp(fx.image + kTextRva, snapText.data(), kSecSize) == 0 &&
            std::memcmp(fx.image + kRdataRva, snapRdata.data(), kSecSize) == 0 &&
            std::memcmp(fx.image + kDataRva, snapData.data(), kSecSize) == 0 &&
            std::memcmp(fx.image + kSynOlovlRva, snapOlovl.data(), kSynOlovlSize) == 0;
        check(!ok && !err.empty() && !state.prepared && !state.applied && zeroMutated,
              "fail-closed (" + label + "): returns false with 0 bytes mutated");
    };

    runFailCase(
        "1-byte .text mismatch",
        [](SyntheticFixture& fx) {
            DWORD old = 0;
            VirtualProtect(fx.image + kTextRva, kSecSize, PAGE_EXECUTE_READWRITE, &old);
            fx.image[0x1022u] ^= 0x01u;
            VirtualProtect(fx.image + kTextRva, kSecSize, old, &old);
        },
        MockResolverCtx{});

    runFailCase(
        "1-qword .rdata vtable mismatch",
        [](SyntheticFixture& fx) {
            DWORD old = 0;
            VirtualProtect(fx.image + kRdataRva, kSecSize, PAGE_READWRITE, &old);
            uint64_t val = 0;
            std::memcpy(&val, fx.image + 0x2000u, sizeof(val));
            val += 1ULL;
            std::memcpy(fx.image + 0x2000u, &val, sizeof(val));
            VirtualProtect(fx.image + kRdataRva, kSecSize, old, &old);
        },
        MockResolverCtx{});

    runFailCase(
        "1-qword non-NULL in expected-NULL .data slot",
        [](SyntheticFixture& fx) {
            const uint64_t junk = 0x1234ULL;
            std::memcpy(fx.image + 0x3010u, &junk, sizeof(junk));
        },
        MockResolverCtx{});

    runFailCase(
        "non-zero byte in .olovl",
        [](SyntheticFixture& fx) {
            fx.image[kSynOlovlRva + 0x2000u] = 0xAAu;
        },
        MockResolverCtx{});

    runFailCase(
        "PtrSlotPatch targeting kNoThunk slot",
        [](SyntheticFixture& fx) {
            fx.ptrSlotPatches[0].slotIndex = 1u;
        },
        MockResolverCtx{});

    runFailCase(
        "missing compat ordinal export",
        [](SyntheticFixture&) {},
        MockResolverCtx{20u, nullptr});

    runFailCase(
        "missing kernel32 override export",
        [](SyntheticFixture&) {},
        MockResolverCtx{0u, "GetCommandLineW"});

    runFailCase(
        "non-zero excludedSiteCount",
        [](SyntheticFixture& fx) { fx.table.excludedSiteCount = 1u; },
        MockResolverCtx{});

    runFailCase(
        "mismatched TimeDateStamp",
        [](SyntheticFixture& fx) { fx.table.expectedTimeDateStamp ^= 1u; },
        MockResolverCtx{});

    runFailCase(
        "mismatched SizeOfImage",
        [](SyntheticFixture& fx) { fx.table.expectedExtendedSizeOfImage += 0x1000u; },
        MockResolverCtx{});

    {
        SyntheticFixture fx;
        if (fx.init()) {
            AppliedState unprepared{};
            ApplyStats stats{};
            std::string err;
            const bool ok = commitPatches(fx.table, unprepared, stats, err);
            check(!ok && !err.empty() && !unprepared.applied,
                  "fail-closed (commitPatches without preparePatches): rejected cleanly");
        }
    }
}

void testPatchTableBinaryRoundTripAndApply() {
    SyntheticFixture fx;
    check(fx.init(), "binary round-trip: synthetic PE fixture initialized");
    if (!fx.image) return;

    std::vector<uint8_t> blob;
    std::string err;
    const bool serialized = serializePatchTableToBytes(fx.table, blob, err);
    check(serialized && err.empty() && blob.size() > kOlPatchHeaderSize,
          "binary round-trip: serializePatchTableToBytes succeeds");
    if (!serialized) return;

    const bool headerOk = std::memcmp(blob.data(), kOlPatchMagic, 4u) == 0 &&
                          readLe32(blob.data() + 0x04u) == kOlPatchVersion &&
                          readLe32(blob.data() + 0x08u) == 0u &&
                          readLe32(blob.data() + 0x0Cu) == kOlPatchHeaderSize;
    check(headerOk, "binary round-trip: serialized header magic/version/flags/headerSize valid");

    std::vector<uint8_t> checkHashBuf = blob;
    recomputeContentSha256(checkHashBuf);
    check(checkHashBuf == blob, "binary round-trip: contentSha256 matches SHA-256(header[0..0x58) || payload)");

    LoadedPatchTable loaded;
    const bool ok = loadPatchTableFromBytes(blob.data(), blob.size(), loaded, err);
    check(ok && err.empty() && loaded.loaded(), "binary round-trip: loadPatchTableFromBytes succeeds");
    if (!ok) return;

    const std::string expectedSha = ol::mapper::sha256Hex(blob);
    check(loaded.fileSha256Hex() == expectedSha, "binary round-trip: fileSha256Hex matches blob SHA-256");

    const PatchTable view = loaded.view();
    check(patchTablesEqual(fx.table, view), "binary round-trip: loaded PatchTable matches all header and 7 sections");

    std::vector<uint8_t> reserialized;
    const bool reserOk = serializePatchTableToBytes(view, reserialized, err);
    check(reserOk && err.empty() && reserialized == blob,
          "binary round-trip: re-serialization is bit-for-bit identical");

    LoadedPatchTable moved(std::move(loaded));
    check(!loaded.loaded() && moved.loaded() && patchTablesEqual(fx.table, moved.view()),
          "binary round-trip: move constructor preserves view and clears source");

    LoadedPatchTable moveAssigned;
    moveAssigned = std::move(moved);
    check(!moved.loaded() && moveAssigned.loaded() && patchTablesEqual(fx.table, moveAssigned.view()),
          "binary round-trip: move assignment preserves view and clears source");

    std::vector<uint8_t> snapText(fx.image + kTextRva, fx.image + kTextRva + kSecSize);
    std::vector<uint8_t> snapRdata(fx.image + kRdataRva, fx.image + kRdataRva + kSecSize);
    std::vector<uint8_t> snapData(fx.image + kDataRva, fx.image + kDataRva + kSecSize);

    using Fn0 = uint32_t (*)();
    using Fn1 = uint64_t (*)(uint64_t);
    using SwitchFn = uint32_t (*)(uintptr_t);
    const uintptr_t imgBase = reinterpret_cast<uintptr_t>(fx.image);
    auto inlineFn = reinterpret_cast<Fn0>(fx.image + 0x1000u);
    auto thunkCaller = reinterpret_cast<Fn1>(fx.image + 0x1020u);
    auto iatCaller = reinterpret_cast<Fn1>(fx.image + 0x1040u);
    auto caveCaller = reinterpret_cast<Fn0>(fx.image + 0x1060u);
    auto switchCaller = reinterpret_cast<SwitchFn>(fx.image + 0x1080u);

    MockResolverCtx resolverCtx{};
    AppliedState state{};
    ApplyStats stats{};
    const PatchTable loadedView = moveAssigned.view();
    const bool applied = applyPatchesWithResolver(
        fx.image, kSynExtImageSize, &resolverCtx, &mockResolveOrdinal, &mockResolveName,
        loadedView, state, stats, err);
    check(applied && err.empty() && state.applied &&
              stats.compatExportsResolved == 4u && stats.thunksEmitted == 3u &&
              stats.caveRelocsApplied == 2u && stats.textRelocsApplied == 4u,
          "binary round-trip: applyPatchesWithResolver succeeds on deserialized PatchTable");
    check(inlineFn() == 42u && thunkCaller(0x100ULL) == 0x1211ULL &&
              iatCaller(0x200ULL) == 0x2422ULL && caveCaller() == 0x5010u &&
              switchCaller(imgBase) == 0x777u,
          "binary round-trip: live execution matches expected patched behavior");

    const bool unapplied = unapplyPatches(loadedView, state, err);
    check(unapplied && err.empty() &&
              std::memcmp(fx.image + kTextRva, snapText.data(), kSecSize) == 0 &&
              std::memcmp(fx.image + kRdataRva, snapRdata.data(), kSecSize) == 0 &&
              std::memcmp(fx.image + kDataRva, snapData.data(), kSecSize) == 0 &&
              inlineFn() == 1u && caveCaller() == 0x17u && switchCaller(imgBase) == 9u,
          "binary round-trip: unapplyPatches restores synthetic PE bit-for-bit");
}

void testPatchTableFileRoundTripAndSha256Pin() {
    SyntheticFixture fx;
    fx.buildSyntheticBlobs();
    fx.bindTablePointers();

    std::vector<uint8_t> blob;
    std::string err;
    const bool serOk = serializePatchTableToBytes(fx.table, blob, err);
    check(serOk && err.empty(), "file round-trip: serialized synthetic PatchTable");
    if (!serOk) return;

    TempFileGuard tmp;
    check(createTempFilePath(L"olp", tmp.path), "file round-trip: created unique temp file path");
    if (tmp.path.empty()) return;

    check(writeAllBytes(tmp.path, blob.data(), blob.size()), "file round-trip: wrote temp .olpatch file");

    const fs::path filePath(tmp.path);
    const std::string lowerSha = ol::mapper::sha256Hex(blob);
    std::string upperSha = lowerSha;
    for (char& c : upperSha) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));

    LoadedPatchTable loaded;
    const bool okEmptyPin = loadPatchTableFromFile(filePath, loaded, err);
    check(okEmptyPin && err.empty() && loaded.loaded() && loaded.fileSha256Hex() == lowerSha &&
              patchTablesEqual(fx.table, loaded.view()),
          "file round-trip: loadPatchTableFromFile succeeds with empty pin");

    LoadedPatchTable loadedLower;
    const bool okLowerPin = loadPatchTableFromFile(filePath, loadedLower, err, lowerSha);
    check(okLowerPin && err.empty() && loadedLower.loaded() && patchTablesEqual(fx.table, loadedLower.view()),
          "file round-trip: loadPatchTableFromFile succeeds with exact lowercase SHA-256 pin");

    LoadedPatchTable loadedUpper;
    const bool okUpperPin = loadPatchTableFromFile(filePath, loadedUpper, err, upperSha);
    check(okUpperPin && err.empty() && loadedUpper.loaded() && patchTablesEqual(fx.table, loadedUpper.view()),
          "file round-trip: loadPatchTableFromFile succeeds with exact uppercase SHA-256 pin");

    std::string wrongSha = lowerSha;
    wrongSha.back() = (wrongSha.back() == '0') ? '1' : '0';
    const bool okWrongPin = loadPatchTableFromFile(filePath, loaded, err, wrongSha);
    check(!okWrongPin && !err.empty() && !loaded.loaded(),
          "file round-trip: mismatched 64-hex SHA-256 pin fails closed and clears out");

    const std::string shortPin = lowerSha.substr(0, 63);
    const bool okShortPin = loadPatchTableFromFile(filePath, loaded, err, shortPin);
    check(!okShortPin && !err.empty() && !loaded.loaded(),
          "file round-trip: short SHA-256 pin (63 chars) fails closed");

    const std::string longPin = lowerSha + "0";
    const bool okLongPin = loadPatchTableFromFile(filePath, loaded, err, longPin);
    check(!okLongPin && !err.empty() && !loaded.loaded(),
          "file round-trip: oversized SHA-256 pin (65 chars) fails closed");

    std::string nonHexPin = lowerSha;
    nonHexPin[10] = 'g';
    const bool okNonHexPin = loadPatchTableFromFile(filePath, loaded, err, nonHexPin);
    check(!okNonHexPin && !err.empty() && !loaded.loaded(),
          "file round-trip: non-hex SHA-256 pin fails closed");

    const fs::path missingPath(tmp.path + L".does_not_exist");
    const bool okMissing = loadPatchTableFromFile(missingPath, loadedLower, err);
    check(!okMissing && !err.empty() && !loadedLower.loaded(),
          "file round-trip: missing file fails closed and leaves loaded()==false");
}

void testPatchTableNegativeCases() {
    SyntheticFixture fx;
    fx.buildSyntheticBlobs();
    fx.bindTablePointers();

    std::vector<uint8_t> validBlob;
    std::string err;
    const bool serOk = serializePatchTableToBytes(fx.table, validBlob, err);
    check(serOk && err.empty(), "negative tests: built baseline valid .olpatch blob");
    if (!serOk) return;

    auto expectRejectBytes = [&](const std::string& label, const uint8_t* ptr, size_t len) {
        LoadedPatchTable out;
        std::string loadErr;
        const bool ok = loadPatchTableFromBytes(ptr, len, out, loadErr);
        check(!ok && !loadErr.empty() && !out.loaded(),
              "negative (" + label + "): rejected cleanly with loaded()==false");
    };

    auto expectRejectMutated = [&](const std::string& label, auto mutateFn, bool recomputeSha) {
        std::vector<uint8_t> buf = validBlob;
        mutateFn(buf);
        if (recomputeSha) recomputeContentSha256(buf);
        expectRejectBytes(label, buf.data(), buf.size());
    };

    expectRejectMutated(
        "bad magic 'XLPT'",
        [](std::vector<uint8_t>& b) { b[0] = static_cast<uint8_t>('X'); },
        true);

    expectRejectMutated(
        "bad version 0",
        [](std::vector<uint8_t>& b) { writeLe32(b.data() + 0x04u, 0u); },
        true);

    expectRejectMutated(
        "bad version 2",
        [](std::vector<uint8_t>& b) { writeLe32(b.data() + 0x04u, 2u); },
        true);

    expectRejectMutated(
        "non-zero flags",
        [](std::vector<uint8_t>& b) { writeLe32(b.data() + 0x08u, 1u); },
        true);

    expectRejectMutated(
        "bad headerSize 116",
        [](std::vector<uint8_t>& b) { writeLe32(b.data() + 0x0Cu, 116u); },
        true);

    expectRejectMutated(
        "bad headerSize 124",
        [](std::vector<uint8_t>& b) { writeLe32(b.data() + 0x0Cu, 124u); },
        true);

    expectRejectMutated(
        "non-zero excludedSiteCount",
        [](std::vector<uint8_t>& b) { writeLe32(b.data() + 0x30u, 1u); },
        true);

    expectRejectMutated(
        "non-zero reserved",
        [](std::vector<uint8_t>& b) { writeLe32(b.data() + 0x54u, 1u); },
        true);

    expectRejectMutated(
        "contentSha256 mismatch via 1-bit header flip",
        [](std::vector<uint8_t>& b) { b[0x10u] ^= 0x01u; },
        false);

    expectRejectMutated(
        "contentSha256 mismatch via 1-bit digest flip",
        [](std::vector<uint8_t>& b) { b[0x58u] ^= 0x01u; },
        false);

    expectRejectMutated(
        "contentSha256 mismatch via 1-bit payload flip",
        [](std::vector<uint8_t>& b) { b[kOlPatchHeaderSize] ^= 0x01u; },
        false);

    expectRejectBytes("empty input (nullptr, 0)", nullptr, 0u);
    expectRejectBytes("truncated header (4 bytes)", validBlob.data(), 4u);
    expectRejectBytes("truncated header (119 bytes)", validBlob.data(), kOlPatchHeaderSize - 1u);

    expectRejectMutated(
        "truncated payload (header only, valid SHA-256)",
        [](std::vector<uint8_t>& b) { b.resize(kOlPatchHeaderSize); },
        true);

    expectRejectMutated(
        "truncated mid-Section 1 (valid SHA-256)",
        [](std::vector<uint8_t>& b) { b.resize(kOlPatchHeaderSize + 4u); },
        true);

    expectRejectMutated(
        "truncated Section 7 by 1 byte (valid SHA-256)",
        [](std::vector<uint8_t>& b) { b.pop_back(); },
        true);

    expectRejectMutated(
        "integer overflow thunkSlotCount=0xFFFFFFFF (valid SHA-256)",
        [](std::vector<uint8_t>& b) { writeLe32(b.data() + 0x34u, 0xFFFFFFFFu); },
        true);

    expectRejectMutated(
        "integer overflow byteBlobSize=0xFFFFFFFF (valid SHA-256)",
        [](std::vector<uint8_t>& b) { writeLe32(b.data() + 0x44u, 0xFFFFFFFFu); },
        true);

    expectRejectMutated(
        "huge bytePatchCount=0x20000000 (valid SHA-256)",
        [](std::vector<uint8_t>& b) { writeLe32(b.data() + 0x40u, 0x20000000u); },
        true);

    expectRejectMutated(
        "trailing extra byte after Section 7 (valid SHA-256)",
        [](std::vector<uint8_t>& b) { b.push_back(0x00u); },
        true);

    expectRejectBytes("oversized file (> kOlPatchMaxFileSize)", validBlob.data(), kOlPatchMaxFileSize + 1u);

    expectRejectMutated(
        "invalid k32 override count > 64 (valid SHA-256)",
        [](std::vector<uint8_t>& b) { writeLe32(b.data() + 0x50u, kOlPatchMaxKernel32Overrides + 1u); },
        true);

    // Section 7 holds 1 record at the tail: <IHH + 15-byte "GetCommandLineW" = 23 bytes.
    const size_t k32NameLen = std::strlen("GetCommandLineW");
    const size_t k32RecOff = validBlob.size() - (8u + k32NameLen);

    expectRejectMutated(
        "invalid k32 override empty nameLen=0 (valid SHA-256)",
        [&](std::vector<uint8_t>& b) { writeLe16(b.data() + k32RecOff + 6u, 0u); },
        true);

    expectRejectMutated(
        "invalid k32 override control byte 0x01 in name (valid SHA-256)",
        [&](std::vector<uint8_t>& b) { b[k32RecOff + 8u] = 0x01u; },
        true);

    expectRejectMutated(
        "invalid k32 override DEL byte 0x7F in name (valid SHA-256)",
        [&](std::vector<uint8_t>& b) { b[k32RecOff + 8u] = 0x7Fu; },
        true);

    auto expectRejectMutatedWithErr = [&](const std::string& label, auto mutateFn, std::string_view expectedSubstr) {
        std::vector<uint8_t> buf = validBlob;
        mutateFn(buf);
        recomputeContentSha256(buf);
        LoadedPatchTable out;
        std::string loadErr;
        const bool ok = loadPatchTableFromBytes(buf.data(), buf.size(), out, loadErr);
        check(!ok && !out.loaded() && loadErr.find(expectedSubstr) != std::string::npos,
              "negative (" + label + "): rejected by record validator (" + loadErr + ")");
    };

    const size_t sec1Off = kOlPatchHeaderSize;
    const size_t sec2Off = sec1Off + fx.thunkSlots.size() * 8u;
    const size_t sec3Off = sec2Off + fx.caveBytes.size();
    const size_t sec4aOff = sec3Off + fx.caveRelocs.size() * 8u;
    const size_t sec5Off = sec4aOff + fx.bytePatches.size() * 16u + fx.cleanBytes.size() * 2u;
    const size_t sec6Off = sec5Off + fx.textRelocs.size() * 12u;
    const size_t sec7Off = sec6Off + fx.ptrSlotPatches.size() * 12u;
    check(sec7Off == k32RecOff, "negative tests: computed section offsets match serialized layout");

    expectRejectMutatedWithErr(
        "Section 1 thunkSlot non-zero reserved",
        [&](std::vector<uint8_t>& b) { writeLe16(b.data() + sec1Off + 6u, 1u); },
        "reserved");

    expectRejectMutatedWithErr(
        "Section 4a bytePatch non-zero reserved",
        [&](std::vector<uint8_t>& b) { b[sec4aOff + 15u] = 1u; },
        "reserved");

    expectRejectMutatedWithErr(
        "Section 5 textReloc non-zero reserved",
        [&](std::vector<uint8_t>& b) { b[sec5Off + 3u] = 1u; },
        "reserved");

    expectRejectMutatedWithErr(
        "Section 6 ptrSlotPatch non-zero reserved",
        [&](std::vector<uint8_t>& b) { b[sec6Off + 11u] = 1u; },
        "reserved");

    expectRejectMutatedWithErr(
        "Section 4a bytePatch invalid sectionKind=2",
        [&](std::vector<uint8_t>& b) { b[sec4aOff + 14u] = 2u; },
        "sectionKind");

    expectRejectMutatedWithErr(
        "Section 6 ptrSlotPatch invalid sectionKind=2",
        [&](std::vector<uint8_t>& b) { b[sec6Off + 10u] = 2u; },
        "sectionKind");

    expectRejectMutatedWithErr(
        "Section 5 textReloc invalid kind=4",
        [&](std::vector<uint8_t>& b) { b[sec5Off + 2u] = 4u; },
        "invalid kind");

    expectRejectMutatedWithErr(
        "Section 5 ImageRel32ToCave non-zero nextInsnRva",
        [&](std::vector<uint8_t>& b) { writeLe32(b.data() + sec5Off + 3u * 12u + 4u, 0x10B4u); },
        "ImageRel32ToCave");

    expectRejectMutatedWithErr(
        "Section 5 textReloc offsetInPatch + 4 > bytePatch.length",
        [&](std::vector<uint8_t>& b) { writeLe16(b.data() + sec5Off + 0u, 11u); },
        "offsetInPatch");

    expectRejectMutatedWithErr(
        "Section 1 thunkSlot zero ordinal",
        [&](std::vector<uint8_t>& b) { writeLe16(b.data() + sec1Off + 0u, 0u); },
        "zero ordinal");

    expectRejectMutatedWithErr(
        "Section 1 thunkSlot duplicate ordinal",
        [&](std::vector<uint8_t>& b) { writeLe16(b.data() + sec1Off + 8u, 10u); },
        "not strictly increasing");

    expectRejectMutatedWithErr(
        "Section 1 thunkSlot out-of-order ordinal",
        [&](std::vector<uint8_t>& b) { writeLe16(b.data() + sec1Off + 8u, 5u); },
        "not strictly increasing");

    expectRejectMutatedWithErr(
        "Section 6 ptrSlotPatch targeting kNoThunk slot",
        [&](std::vector<uint8_t>& b) { writeLe16(b.data() + sec6Off + 8u, 1u); },
        "without thunk");

    expectRejectMutatedWithErr(
        "Section 5 Rip32ToThunk targeting kNoThunk slot",
        [&](std::vector<uint8_t>& b) { writeLe32(b.data() + sec5Off + 8u, 1u); },
        "without thunk");

    {
        std::vector<uint8_t> serBuf;
        std::string serErr;
        auto badRelocs = fx.textRelocs;
        badRelocs[3].nextInsnRva = 0x10B4u;
        PatchTable badTable = fx.table;
        badTable.textRelocs = badRelocs.data();
        const bool okSer = serializePatchTableToBytes(badTable, serBuf, serErr);
        check(!okSer && serErr.find("ImageRel32ToCave") != std::string::npos,
              "negative (serialize ImageRel32ToCave non-zero nextInsnRva): rejected cleanly");

        badRelocs = fx.textRelocs;
        badRelocs[0].offsetInPatch = 11u;
        const bool okOff = serializePatchTableToBytes(badTable, serBuf, serErr);
        check(!okOff && serErr.find("offsetInPatch") != std::string::npos,
              "negative (serialize textReloc offsetInPatch + 4 > length): rejected cleanly");
    }

    // Also verify loadPatchTableFromFile fails closed on a corrupt on-disk file.
    {
        TempFileGuard tmp;
        if (createTempFilePath(L"olb", tmp.path)) {
            std::vector<uint8_t> corrupt = validBlob;
            corrupt[0] = static_cast<uint8_t>('X');
            writeAllBytes(tmp.path, corrupt.data(), corrupt.size());
            LoadedPatchTable out;
            std::string fileErr;
            const bool ok = loadPatchTableFromFile(fs::path(tmp.path), out, fileErr);
            check(!ok && !fileErr.empty() && !out.loaded(),
                  "negative (loadPatchTableFromFile corrupt magic): rejected cleanly");
        }
    }
}

void testRealOlPatchAuditAndBitParity(const char* pathArg) {
    const fs::path olpatchPath(pathArg);
    LoadedPatchTable loaded;
    std::string err;
    const bool ok = loadPatchTableFromFile(olpatchPath, loaded, err);
    check(ok && err.empty() && loaded.loaded(),
          std::string("real .olpatch audit: loadPatchTableFromFile succeeded on ") + pathArg);
    if (!ok) return;

    const PatchTable t = loaded.view();
    check(t.excludedSiteCount == 0u, "real .olpatch: excludedSiteCount == 0");
    check(t.expectedTimeDateStamp == 0x69a774a9u, "real .olpatch: expectedTimeDateStamp == 0x69a774a9");
    check(t.expectedSizeOfImage == 0x03e27000u, "real .olpatch: expectedSizeOfImage == 0x03e27000");
    check(t.expectedExtendedSizeOfImage == 0x03e2f000u, "real .olpatch: expectedExtendedSizeOfImage == 0x03e2f000");
    check(t.overlaySectionRva == 0x03e27000u && t.overlaySectionSize == 0x00008000u &&
              t.iatBaseRva == 0x03e29000u && t.auxDataBaseRva == 0x03e2c000u &&
              t.caveBaseRva == 0x03e2d000u,
          "real .olpatch: overlay layout RVAs match clean-91923 spec");

    constexpr std::array<uint16_t, 7> kExcludedOrdinals = {114, 118, 119, 120, 125, 195, 1001};
    bool sortedUnique = (t.thunkSlotCount == 463u && t.thunkSlots != nullptr);
    bool noExcluded = true;
    bool slotOffsetsOk = true;
    uint32_t thunkCount = 0;
    std::vector<uint16_t> iatOffsets;
    std::vector<uint16_t> thunkOffsets;
    for (size_t i = 0; i < t.thunkSlotCount; ++i) {
        const ThunkSlotMeta& slot = t.thunkSlots[i];
        if (i > 0 && t.thunkSlots[i - 1].ordinal >= slot.ordinal) sortedUnique = false;
        if (std::find(kExcludedOrdinals.begin(), kExcludedOrdinals.end(), slot.ordinal) != kExcludedOrdinals.end()) {
            noExcluded = false;
        }
        if (slot.iatOffset < 0x1000u || slot.iatOffset >= 0x1FF0u || (slot.iatOffset % 8u) != 0) {
            slotOffsetsOk = false;
        }
        iatOffsets.push_back(slot.iatOffset);
        if (slot.thunkOffset != kNoThunk) {
            if (slot.thunkOffset < 0x1FF0u || slot.thunkOffset > 0x3000u - 6u) {
                slotOffsetsOk = false;
            }
            thunkOffsets.push_back(slot.thunkOffset);
            ++thunkCount;
        }
    }
    std::sort(iatOffsets.begin(), iatOffsets.end());
    for (size_t i = 1; i < iatOffsets.size(); ++i) {
        if (iatOffsets[i - 1] + 8u > iatOffsets[i]) slotOffsetsOk = false;
    }
    std::sort(thunkOffsets.begin(), thunkOffsets.end());
    for (size_t i = 1; i < thunkOffsets.size(); ++i) {
        if (thunkOffsets[i - 1] + 6u > thunkOffsets[i]) slotOffsetsOk = false;
    }
    check(sortedUnique, "real .olpatch: thunkSlots has 463 strictly sorted unique ordinals");
    check(noExcluded, "real .olpatch: thunkSlots contains zero excluded ordinals");
    check(slotOffsetsOk && thunkCount == 345u,
          "real .olpatch: thunkSlots IAT/thunk offsets aligned, non-overlapping, with 345 thunks");

    check(t.caveSize == 4263u && t.caveBytes != nullptr, "real .olpatch: caveSize == 4263");
    check(t.caveRelocCount == 207u && t.caveRelocs != nullptr, "real .olpatch: caveRelocCount == 207");
    check(t.bytePatchCount == 4446u && t.bytePatches != nullptr, "real .olpatch: bytePatchCount == 4446");
    check(t.byteBlobSize == 18975u && t.cleanBytes != nullptr && t.patchBytes != nullptr,
          "real .olpatch: byteBlobSize == 18975");
    check(t.textRelocCount == 3477u && t.textRelocs != nullptr, "real .olpatch: textRelocCount == 3477");

    std::array<std::vector<std::pair<uint32_t, uint32_t>>, 2> spans;
    bool patchMetaOk = (t.bytePatchCount == 0 || t.bytePatches != nullptr);
    bool relocsInRange = true;
    for (size_t i = 0; i < t.bytePatchCount; ++i) {
        const BytePatchEntry& e = t.bytePatches[i];
        if (e.sectionKind > 1 || e.length == 0 ||
            static_cast<uint64_t>(e.rva) + e.length > t.expectedSizeOfImage ||
            static_cast<size_t>(e.blobOffset) + e.length > t.byteBlobSize) {
            patchMetaOk = false;
            continue;
        }
        spans[e.sectionKind].emplace_back(e.rva, e.rva + e.length);
        if (static_cast<size_t>(e.relocStart) + static_cast<size_t>(e.relocCount) > t.textRelocCount) {
            relocsInRange = false;
            continue;
        }
        for (size_t j = 0; j < e.relocCount; ++j) {
            const RelocEntry& r = t.textRelocs[static_cast<size_t>(e.relocStart) + j];
            if (static_cast<size_t>(r.offsetInPatch) + 4 > e.length) relocsInRange = false;
            const auto kind = static_cast<RelocKind>(r.kind);
            if (kind == RelocKind::Rip32ToCompatIat) {
                if (r.targetIndex >= t.thunkSlotCount) relocsInRange = false;
            } else if (kind == RelocKind::Rip32ToThunk) {
                if (r.targetIndex >= t.thunkSlotCount ||
                    t.thunkSlots[r.targetIndex].thunkOffset == kNoThunk) {
                    relocsInRange = false;
                }
            } else if (kind == RelocKind::Rip32ToCave || kind == RelocKind::ImageRel32ToCave) {
                if (r.targetIndex >= t.caveSize) relocsInRange = false;
            } else {
                relocsInRange = false;
            }
        }
    }
    bool noOverlap = true;
    for (auto& secSpans : spans) {
        std::sort(secSpans.begin(), secSpans.end());
        for (size_t i = 1; i < secSpans.size(); ++i) {
            if (secSpans[i - 1].second > secSpans[i].first) noOverlap = false;
        }
    }
    check(patchMetaOk, "real .olpatch: bytePatches metadata and blob bounds valid");
    check(noOverlap, "real .olpatch: bytePatches have zero overlapping RVAs per section");
    check(relocsInRange, "real .olpatch: all bytePatch relocs within textRelocCount and valid targets");

    bool caveRelocsOk = (t.caveRelocCount == 0 || t.caveRelocs != nullptr);
    for (size_t i = 0; i < t.caveRelocCount; ++i) {
        const CaveReloc& cr = t.caveRelocs[i];
        if (static_cast<size_t>(cr.dispOffset) + 4 > t.caveSize ||
            static_cast<size_t>(cr.nextInsnOffset) > t.caveSize ||
            cr.targetImageRva >= t.expectedSizeOfImage) {
            caveRelocsOk = false;
        }
    }
    check(caveRelocsOk, "real .olpatch: all caveRelocs within caveSize and image bounds");

    bool ptrSlotsOk = (t.ptrSlotPatchCount == 128u && t.ptrSlotPatches != nullptr);
    std::vector<uint32_t> slotRvas;
    slotRvas.reserve(t.ptrSlotPatchCount);
    for (size_t i = 0; i < t.ptrSlotPatchCount; ++i) {
        const PtrSlotPatch& p = t.ptrSlotPatches[i];
        if (p.sectionKind > 1 || (p.slotRva % 8u) != 0 ||
            p.slotRva + 8u > t.expectedSizeOfImage || p.slotIndex >= t.thunkSlotCount ||
            t.thunkSlots[p.slotIndex].thunkOffset == kNoThunk) {
            ptrSlotsOk = false;
        }
        slotRvas.push_back(p.slotRva);
    }
    std::sort(slotRvas.begin(), slotRvas.end());
    for (size_t i = 1; i < slotRvas.size(); ++i) {
        if (slotRvas[i - 1] == slotRvas[i]) ptrSlotsOk = false;
    }
    check(ptrSlotsOk, "real .olpatch: all 128 ptrSlotPatches aligned, unique, and target valid thunks");

    bool k32Ok = (t.kernel32OverrideCount == 4u && t.kernel32Overrides != nullptr);
    for (size_t i = 0; i < t.kernel32OverrideCount && t.kernel32Overrides != nullptr; ++i) {
        const Kernel32IatOverride& k = t.kernel32Overrides[i];
        if ((k.iatRva % 8u) != 0 || k.iatRva + 8u > t.expectedSizeOfImage ||
            k.exportName == nullptr || k.exportName[0] == '\0') {
            k32Ok = false;
        }
    }
    check(k32Ok, "real .olpatch: kernel32OverrideCount == 4 with valid RVAs and export names");

    std::vector<uint8_t> rawDiskBytes;
    const bool readOk = readAllBytes(olpatchPath, rawDiskBytes);
    std::vector<uint8_t> reserialized;
    const bool reserOk = serializePatchTableToBytes(t, reserialized, err);
    check(readOk && reserOk && err.empty() && reserialized == rawDiskBytes,
          "real .olpatch: re-serialized bytes match raw disk file bit-for-bit");
}

std::vector<uint8_t> buildMinimalValidX64Pe() {
    constexpr uint32_t kHdrSize = 0x400u;
    constexpr uint32_t kRawSecSize = 0x200u;
    std::vector<uint8_t> pe(kHdrSize + 3u * kRawSecSize, 0u);

    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(pe.data());
    dos->e_magic = IMAGE_DOS_SIGNATURE;
    dos->e_lfanew = 0x80;

    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(pe.data() + dos->e_lfanew);
    nt->Signature = IMAGE_NT_SIGNATURE;
    nt->FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64;
    nt->FileHeader.NumberOfSections = 3;
    nt->FileHeader.TimeDateStamp = kSynTimestamp;
    nt->FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER64);
    nt->FileHeader.Characteristics =
        IMAGE_FILE_EXECUTABLE_IMAGE | IMAGE_FILE_LARGE_ADDRESS_AWARE;

    nt->OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC;
    nt->OptionalHeader.MajorLinkerVersion = 14;
    nt->OptionalHeader.SizeOfCode = kRawSecSize;
    nt->OptionalHeader.AddressOfEntryPoint = kTextRva;
    nt->OptionalHeader.BaseOfCode = kTextRva;
    nt->OptionalHeader.ImageBase = 0x0000000180000000ULL;
    nt->OptionalHeader.SectionAlignment = kSecSize;
    nt->OptionalHeader.FileAlignment = kRawSecSize;
    nt->OptionalHeader.MajorOperatingSystemVersion = 6;
    nt->OptionalHeader.MajorSubsystemVersion = 6;
    nt->OptionalHeader.SizeOfImage = kSynCleanImageSize;
    nt->OptionalHeader.SizeOfHeaders = kHdrSize;
    nt->OptionalHeader.Subsystem = IMAGE_SUBSYSTEM_WINDOWS_CUI;
    nt->OptionalHeader.DllCharacteristics =
        IMAGE_DLLCHARACTERISTICS_DYNAMIC_BASE | IMAGE_DLLCHARACTERISTICS_NX_COMPAT |
        IMAGE_DLLCHARACTERISTICS_HIGH_ENTROPY_VA;
    nt->OptionalHeader.SizeOfStackReserve = 0x100000ULL;
    nt->OptionalHeader.SizeOfStackCommit = 0x1000ULL;
    nt->OptionalHeader.SizeOfHeapReserve = 0x100000ULL;
    nt->OptionalHeader.SizeOfHeapCommit = 0x1000ULL;
    nt->OptionalHeader.NumberOfRvaAndSizes = IMAGE_NUMBEROF_DIRECTORY_ENTRIES;

    auto* secs = IMAGE_FIRST_SECTION(nt);
    std::memcpy(secs[0].Name, ".text", 5);
    secs[0].Misc.VirtualSize = kSecSize;
    secs[0].VirtualAddress = kTextRva;
    secs[0].SizeOfRawData = kRawSecSize;
    secs[0].PointerToRawData = kHdrSize;
    secs[0].Characteristics = IMAGE_SCN_CNT_CODE | IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_READ;

    std::memcpy(secs[1].Name, ".rdata", 6);
    secs[1].Misc.VirtualSize = kSecSize;
    secs[1].VirtualAddress = kRdataRva;
    secs[1].SizeOfRawData = kRawSecSize;
    secs[1].PointerToRawData = kHdrSize + kRawSecSize;
    secs[1].Characteristics = IMAGE_SCN_CNT_INITIALIZED_DATA | IMAGE_SCN_MEM_READ;

    std::memcpy(secs[2].Name, ".data", 5);
    secs[2].Misc.VirtualSize = kSecSize;
    secs[2].VirtualAddress = kDataRva;
    secs[2].SizeOfRawData = kRawSecSize;
    secs[2].PointerToRawData = kHdrSize + 2u * kRawSecSize;
    secs[2].Characteristics =
        IMAGE_SCN_CNT_INITIALIZED_DATA | IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_WRITE;

    pe[kHdrSize] = 0xC3u;
    return pe;
}

void testWineLoadLibraryBssOlovlProbe() {
    const std::vector<uint8_t> cleanPe = buildMinimalValidX64Pe();
    std::vector<uint8_t> extendedPe;
    std::string err;
    const bool built = buildExtendedBssPe(
        cleanPe, kSynCleanImageSize, kSynOlovlRva, kSynOlovlSize, extendedPe, err);
    check(built && err.empty() && extendedPe.size() == cleanPe.size(),
          "Wine BSS probe: buildExtendedBssPe succeeds with 0 extra disk bytes");
    if (!built) return;

    TempFileGuard tmp;
    check(createTempFilePath(L"olv", tmp.path), "Wine BSS probe: created temp PE path");
    if (tmp.path.empty()) return;

    const bool wrote = writeAllBytes(tmp.path, extendedPe.data(), extendedPe.size());
    check(wrote, "Wine BSS probe: wrote extended BSS PE to disk");
    if (!wrote) return;

    HMODULE hMod = LoadLibraryExW(tmp.path.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
    const DWORD loadErr = GetLastError();
    if (!hMod) {
        std::printf("Wine BSS probe: LoadLibraryExW failed with GetLastError=%lu\n",
                    static_cast<unsigned long>(loadErr));
    }
    check(hMod != nullptr, "Wine BSS probe: LoadLibraryExW(DONT_RESOLVE_DLL_REFERENCES) loads BSS .olovl PE");
    if (!hMod) return;

    auto* base = reinterpret_cast<uint8_t*>(hMod);
    MEMORY_BASIC_INFORMATION mbi{};
    const SIZE_T vqLen = VirtualQuery(base + kSynOlovlRva, &mbi, sizeof(mbi));
    std::printf("Wine BSS probe: VirtualQuery(.olovl) State=0x%lx Type=0x%lx Protect=0x%lx RegionSize=0x%zx\n",
                static_cast<unsigned long>(mbi.State), static_cast<unsigned long>(mbi.Type),
                static_cast<unsigned long>(mbi.Protect), static_cast<size_t>(mbi.RegionSize));
    check(vqLen != 0 && mbi.State == MEM_COMMIT && mbi.Type == MEM_IMAGE && mbi.RegionSize >= kSynOlovlSize &&
              (mbi.Protect == PAGE_READWRITE || mbi.Protect == PAGE_WRITECOPY),
          "Wine BSS probe: VirtualQuery(base + overlayRva) reports MEM_COMMIT + MEM_IMAGE + non-RWX covering 0x8000");

    std::array<uint8_t, 256> rpmBuf{};
    rpmBuf.fill(0xAAu);
    SIZE_T bytesRead = 0;
    const bool rpmOk = ReadProcessMemory(
        GetCurrentProcess(), base + kSynOlovlRva + 0x2000u, rpmBuf.data(), rpmBuf.size(), &bytesRead) != 0;
    check(rpmOk && bytesRead == rpmBuf.size() && allBytesEqual(rpmBuf.data(), rpmBuf.size(), 0x00u),
          "Wine BSS probe: ReadProcessMemory(base + overlayRva + 0x2000) succeeds and reads all zeros");

    DWORD oldProt = 0;
    const bool vpRw = VirtualProtect(base + kSynOlovlRva, kSynOlovlSize, PAGE_READWRITE, &oldProt) != 0;
    if (vpRw) {
        base[kSynIatRva + 0x1000u] = 0x5Au;
        base[kSynCaveRva] = 0xC3u;
    }
    const bool vpGap = VirtualProtect(base + kSynOlovlRva, 0x2000u, PAGE_NOACCESS, &oldProt) != 0;
    const bool vpIatHdr = VirtualProtect(base + kSynIatRva, 0x1000u, PAGE_READONLY, &oldProt) != 0;
    const bool vpIatExec = VirtualProtect(base + kSynIatRva + 0x1000u, 0x2000u, PAGE_EXECUTE_READ, &oldProt) != 0;
    const bool vpAuxData = VirtualProtect(base + kSynAuxDataRva, 0x1000u, PAGE_READONLY, &oldProt) != 0;
    const bool vpCave = VirtualProtect(base + kSynCaveRva, 0x2000u, PAGE_EXECUTE_READ, &oldProt) != 0;
    const bool subProtsOk =
        queryProtect(base + kSynOlovlRva) == PAGE_NOACCESS &&
        queryProtect(base + kSynIatRva) == PAGE_READONLY &&
        queryProtect(base + kSynIatRva + 0x1000u) == PAGE_EXECUTE_READ &&
        queryProtect(base + kSynAuxDataRva) == PAGE_READONLY &&
        queryProtect(base + kSynCaveRva) == PAGE_EXECUTE_READ;
    check(vpRw && vpGap && vpIatHdr && vpIatExec && vpAuxData && vpCave && subProtsOk,
          "Wine BSS probe: VirtualProtect transitions succeed across all .olovl sub-pages");

    const bool vpReHook = VirtualProtect(base + kSynIatRva + 0x1000u, 0x1000u, PAGE_EXECUTE_READWRITE, &oldProt) != 0;
    const bool vpReRestore = VirtualProtect(base + kSynIatRva + 0x1000u, 0x1000u, PAGE_EXECUTE_READ, &oldProt) != 0;
    const bool vpFullClear = VirtualProtect(base + kSynOlovlRva, kSynOlovlSize, PAGE_READWRITE, &oldProt) != 0;
    const bool vpFullRo = VirtualProtect(base + kSynOlovlRva, kSynOlovlSize, PAGE_READONLY, &oldProt) != 0;
    check(vpReHook && vpReRestore && vpFullClear && vpFullRo,
          "Wine BSS probe: overlay IAT re-protect (RWX/RX) and full .olovl unapply re-protect succeed");

    FreeLibrary(hMod);
}

}  // namespace

int main(int argc, char** argv) {
    testSyntheticTwoStageEndToEnd();
    testFailClosedPreVerification();
    testPatchTableBinaryRoundTripAndApply();
    testPatchTableFileRoundTripAndSha256Pin();
    testPatchTableNegativeCases();
    testWineLoadLibraryBssOlovlProbe();
    if (argc >= 2 && argv[1] && argv[1][0] != '\0') {
        testRealOlPatchAuditAndBitParity(argv[1]);
    }
    std::printf("%s clean91923_patches_test (%d failures)\n", g_failures ? "FAIL" : "PASS", g_failures);
    return g_failures ? 1 : 0;
}
