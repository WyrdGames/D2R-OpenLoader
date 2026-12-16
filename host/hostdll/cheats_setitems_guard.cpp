// Cheats menu SetItems null-record crash guard implementation.

#include "cheats_setitems_guard.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <mutex>
#include <string>

namespace olp::host {
namespace {

constexpr size_t kCaveSize = 0x1000u;
constexpr size_t kPtrTableOffset = 0x100u;
constexpr size_t kMaxSiteBytes = 19u;
constexpr size_t kAbsJumpSize = 14u;
constexpr size_t kSiteCount = 4u;

constexpr std::array<uint8_t, kCheatsSite1Size> kSite1Expected = {
    0x0Fu, 0xB6u, 0x8Fu, 0xD0u, 0x00u, 0x00u, 0x00u,
    0x48u, 0x8Bu, 0xD8u,
    0xE8u, 0xD1u, 0xEFu, 0x07u, 0x00u,
};

constexpr std::array<uint8_t, kCheatsSite2Size> kSite2Expected = {
    0x41u, 0x0Fu, 0xB6u, 0x8Fu, 0xD0u, 0x00u, 0x00u, 0x00u,
    0x48u, 0x8Bu, 0xD8u,
    0xE8u, 0x7Eu, 0xE8u, 0x07u, 0x00u,
};

constexpr std::array<uint8_t, kCheatsSite3Size> kSite3Expected = {
    0x49u, 0x8Bu, 0x1Eu,
    0x49u, 0x8Bu, 0xFEu,
    0x48u, 0x85u, 0xDBu,
    0x74u, 0x50u,
    0x0Fu, 0x1Fu, 0x84u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
};

constexpr std::array<uint8_t, kCheatsSite4Size> kSite4Expected = {
    0x48u, 0x8Du, 0x54u, 0x24u, 0x20u,
    0x48u, 0x8Bu, 0xCFu,
    0x48u, 0x8Bu, 0xD8u,
    0xE8u, 0x84u, 0xFAu, 0xFFu, 0xFFu,
};

enum PtrSlot : size_t {
    kSlotItemDataLookup = 0,
    kSlotSite1Resume = 1,
    kSlotSite1ResetEntry = 2,
    kSlotSite1Epilogue = 3,
    kSlotSite2Resume = 4,
    kSlotSite2LoopContinue = 5,
    kSlotSite3SkipEmpty = 6,
    kSlotSite3TreeEmpty = 7,
    kSlotSite3LoopBody = 8,
    kSlotSite4BuildSetCommand = 9,
    kSlotSite4Resume = 10,
    kSlotSite4EmptyReset = 11,
    kSlotCount = 12,
};

struct InstalledSite {
    uint8_t* addr = nullptr;
    size_t size = 0;
    std::array<uint8_t, kMaxSiteBytes> originalBytes{};
};

struct GuardState {
    std::mutex mutex;
    bool installed = false;
    uint8_t* cave = nullptr;
    std::array<InstalledSite, kSiteCount> sites{};
};

GuardState& guardState() {
    static GuardState state;
    return state;
}

class CaveEmitter {
public:
    CaveEmitter(uint8_t* base, size_t codeLimit) noexcept : base_(base), limit_(codeLimit) {}

    size_t pos() const noexcept { return pos_; }
    bool ok() const noexcept { return ok_; }

    void align(size_t alignment) noexcept {
        if (!ok_ || alignment == 0u) return;
        const size_t rem = pos_ % alignment;
        if (rem != 0u) {
            const size_t pad = alignment - rem;
            if (pad > limit_ - pos_) {
                ok_ = false;
                return;
            }
            pos_ += pad;
        }
    }

    void emitBytes(const uint8_t* data, size_t len) noexcept {
        if (!ok_) return;
        if (len > limit_ - pos_) {
            ok_ = false;
            return;
        }
        std::memcpy(base_ + pos_, data, len);
        pos_ += len;
    }

    template <size_t N>
    void emit(const uint8_t (&bytes)[N]) noexcept {
        emitBytes(bytes, N);
    }

    size_t emitJzRel8Placeholder() noexcept {
        const uint8_t insn[2] = {0x74u, 0x00u};
        emit(insn);
        return ok_ ? (pos_ - 1u) : 0u;
    }

    void patchRel8(size_t dispPos, size_t targetPos) noexcept {
        if (!ok_) return;
        if (dispPos >= limit_ || targetPos > limit_) {
            ok_ = false;
            return;
        }
        const intptr_t delta = static_cast<intptr_t>(targetPos) - static_cast<intptr_t>(dispPos + 1u);
        if (delta < -128 || delta > 127) {
            ok_ = false;
            return;
        }
        base_[dispPos] = static_cast<uint8_t>(static_cast<int8_t>(delta));
    }

    void emitPushSlot(PtrSlot slot) noexcept { emitRipIndirect(0x35u, slot); }
    void emitJmpSlot(PtrSlot slot) noexcept { emitRipIndirect(0x25u, slot); }

private:
    void emitRipIndirect(uint8_t modrm, PtrSlot slot) noexcept {
        if (!ok_) return;
        if (6u > limit_ - pos_) {
            ok_ = false;
            return;
        }
        const size_t slotOffset = kPtrTableOffset + static_cast<size_t>(slot) * sizeof(uint64_t);
        const size_t nextRipOffset = pos_ + 6u;
        const intptr_t delta = static_cast<intptr_t>(slotOffset) - static_cast<intptr_t>(nextRipOffset);
        if (delta < std::numeric_limits<int32_t>::min() || delta > std::numeric_limits<int32_t>::max()) {
            ok_ = false;
            return;
        }
        const int32_t disp32 = static_cast<int32_t>(delta);
        base_[pos_] = 0xFFu;
        base_[pos_ + 1u] = modrm;
        std::memcpy(base_ + pos_ + 2u, &disp32, sizeof(disp32));
        pos_ += 6u;
    }

    uint8_t* base_ = nullptr;
    size_t limit_ = 0;
    size_t pos_ = 0;
    bool ok_ = true;
};

struct SiteSpec {
    const char* name;
    size_t rva;
    const uint8_t* expected;
    size_t size;
};

bool rangesOverlap(size_t aStart, size_t aLen, size_t bStart, size_t bLen) noexcept {
    return aStart < bStart + bLen && bStart < aStart + aLen;
}

bool writeProtectedBytes(uint8_t* dst, const uint8_t* src, size_t len, DWORD& failedErr,
                         const char*& failedStep) noexcept {
    DWORD oldProt = 0;
    if (!VirtualProtect(dst, len, PAGE_EXECUTE_READWRITE, &oldProt)) {
        failedErr = GetLastError();
        failedStep = "VirtualProtect(RWX)";
        return false;
    }
    std::memcpy(dst, src, len);
    DWORD dummy = 0;
    if (!VirtualProtect(dst, len, oldProt, &dummy)) {
        failedErr = GetLastError();
        failedStep = "VirtualProtect(restore)";
        FlushInstructionCache(GetCurrentProcess(), dst, len);
        return false;
    }
    FlushInstructionCache(GetCurrentProcess(), dst, len);
    return true;
}

void buildAbsJumpPatch(uint8_t (&buf)[kMaxSiteBytes], size_t siteSize, uint64_t stubAddr) noexcept {
    buf[0] = 0xFFu;
    buf[1] = 0x25u;
    buf[2] = 0x00u;
    buf[3] = 0x00u;
    buf[4] = 0x00u;
    buf[5] = 0x00u;
    std::memcpy(buf + 6u, &stubAddr, sizeof(stubAddr));
    for (size_t i = kAbsJumpSize; i < siteSize; ++i) {
        buf[i] = 0x90u;
    }
}

bool buildCavePage(uint8_t* cave, const CheatsSetItemsGuardTargets& t,
                   std::array<uint64_t, kSiteCount>& stubAddrs) noexcept {
    std::memset(cave, 0xCC, kCaveSize);

    const std::array<uint64_t, kSlotCount> slots = {
        t.itemDataLookup,
        t.site1Resume,
        t.site1ResetEntry,
        t.site1Epilogue,
        t.site2Resume,
        t.site2LoopContinue,
        t.site3SkipEmpty,
        t.site3TreeEmpty,
        t.site3LoopBody,
        t.site4BuildSetCommand,
        t.site4Resume,
        t.site4EmptyReset,
    };
    static_assert(kPtrTableOffset + sizeof(slots) <= kCaveSize);
    std::memcpy(cave + kPtrTableOffset, slots.data(), sizeof(slots));

    CaveEmitter e(cave, kPtrTableOffset);
    const uint64_t caveBase = reinterpret_cast<uint64_t>(cave);

    // Site 1 stub: guard rax==0 by calling ResetEntry(rdi) and jumping to the normal epilogue.
    stubAddrs[0] = caveBase + e.pos();
    {
        const uint8_t testRax[3] = {0x48u, 0x85u, 0xC0u};
        e.emit(testRax);
        const size_t jzNull = e.emitJzRel8Placeholder();

        const uint8_t movzxEcxRdiD0[7] = {0x0Fu, 0xB6u, 0x8Fu, 0xD0u, 0x00u, 0x00u, 0x00u};
        const uint8_t movRbxRax[3] = {0x48u, 0x8Bu, 0xD8u};
        e.emit(movzxEcxRdiD0);
        e.emit(movRbxRax);
        e.emitPushSlot(kSlotSite1Resume);
        e.emitJmpSlot(kSlotItemDataLookup);

        e.patchRel8(jzNull, e.pos());
        const uint8_t movRcxRdi[3] = {0x48u, 0x8Bu, 0xCFu};
        e.emit(movRcxRdi);
        e.emitPushSlot(kSlotSite1Epilogue);
        e.emitJmpSlot(kSlotSite1ResetEntry);
    }

    // Site 2 stub: guard rax==0 by skipping directly to the SpawnWholeSet loop continuation.
    e.align(16u);
    stubAddrs[1] = caveBase + e.pos();
    {
        const uint8_t testRax[3] = {0x48u, 0x85u, 0xC0u};
        e.emit(testRax);
        const size_t jzNull = e.emitJzRel8Placeholder();

        const uint8_t movzxEcxR15D0[8] = {0x41u, 0x0Fu, 0xB6u, 0x8Fu, 0xD0u, 0x00u, 0x00u, 0x00u};
        const uint8_t movRbxRax[3] = {0x48u, 0x8Bu, 0xD8u};
        e.emit(movzxEcxR15D0);
        e.emit(movRbxRax);
        e.emitPushSlot(kSlotSite2Resume);
        e.emitJmpSlot(kSlotItemDataLookup);

        e.patchRel8(jzNull, e.pos());
        e.emitJmpSlot(kSlotSite2LoopContinue);
    }

    // Site 3 stub: discard reset empty SetItem entries ([rbp+0x128]==0) before red-black tree insertion.
    e.align(16u);
    stubAddrs[2] = caveBase + e.pos();
    {
        const uint8_t cmpRbp128Zero[8] = {0x48u, 0x83u, 0xBDu, 0x28u, 0x01u, 0x00u, 0x00u, 0x00u};
        e.emit(cmpRbp128Zero);
        const size_t jzSkipEmpty = e.emitJzRel8Placeholder();

        const uint8_t movRbxR14[3] = {0x49u, 0x8Bu, 0x1Eu};
        const uint8_t movRdiR14[3] = {0x49u, 0x8Bu, 0xFEu};
        const uint8_t testRbx[3] = {0x48u, 0x85u, 0xDBu};
        e.emit(movRbxR14);
        e.emit(movRdiR14);
        e.emit(testRbx);
        const size_t jzTreeEmpty = e.emitJzRel8Placeholder();

        e.emitJmpSlot(kSlotSite3LoopBody);

        e.patchRel8(jzTreeEmpty, e.pos());
        e.emitJmpSlot(kSlotSite3TreeEmpty);

        e.patchRel8(jzSkipEmpty, e.pos());
        e.emitJmpSlot(kSlotSite3SkipEmpty);
    }

    // Site 4 stub: skip 0x293710 when Site 2 filtered out every item ([rdi+0x68]==0), branching to the empty reset path.
    e.align(16u);
    stubAddrs[3] = caveBase + e.pos();
    {
        const uint8_t cmpRdi68Zero[5] = {0x48u, 0x83u, 0x7Fu, 0x68u, 0x00u};
        e.emit(cmpRdi68Zero);
        const size_t jzEmptySet = e.emitJzRel8Placeholder();

        const uint8_t leaRdxRsp20[5] = {0x48u, 0x8Du, 0x54u, 0x24u, 0x20u};
        const uint8_t movRcxRdi[3] = {0x48u, 0x8Bu, 0xCFu};
        const uint8_t movRbxRax[3] = {0x48u, 0x8Bu, 0xD8u};
        e.emit(leaRdxRsp20);
        e.emit(movRcxRdi);
        e.emit(movRbxRax);
        e.emitPushSlot(kSlotSite4Resume);
        e.emitJmpSlot(kSlotSite4BuildSetCommand);

        e.patchRel8(jzEmptySet, e.pos());
        e.emit(movRcxRdi);
        e.emitJmpSlot(kSlotSite4EmptyReset);
    }

    return e.ok();
}

std::string formatMismatch(const SiteSpec& spec, size_t offset, uint8_t actual) {
    char buf[160];
    std::snprintf(buf, sizeof(buf),
                  "cheats_setitems_guard: %s (rva=0x%zx) byte mismatch at +%zu (expected=0x%02x actual=0x%02x)",
                  spec.name, spec.rva, offset, static_cast<unsigned>(spec.expected[offset]),
                  static_cast<unsigned>(actual));
    return std::string(buf);
}

}  // namespace

CheatsSetItemsGuardTargets makeDefaultCheatsSetItemsGuardTargets(uint8_t* imageBase) noexcept {
    CheatsSetItemsGuardTargets t{};
    if (!imageBase) return t;
    const uint64_t base = reinterpret_cast<uint64_t>(imageBase);
    t.itemDataLookup = base + kCheatsItemDataLookupRva;
    t.site1Resume = base + kCheatsSite1ResumeRva;
    t.site1ResetEntry = base + kCheatsSite1ResetEntryRva;
    t.site1Epilogue = base + kCheatsSite1EpilogueRva;
    t.site2Resume = base + kCheatsSite2ResumeRva;
    t.site2LoopContinue = base + kCheatsSite2LoopContinueRva;
    t.site3SkipEmpty = base + kCheatsSite3SkipEmptyRva;
    t.site3TreeEmpty = base + kCheatsSite3TreeEmptyRva;
    t.site3LoopBody = base + kCheatsSite3LoopBodyRva;
    t.site4BuildSetCommand = base + kCheatsSite4BuildSetCommandRva;
    t.site4Resume = base + kCheatsSite4ResumeRva;
    t.site4EmptyReset = base + kCheatsSite4EmptyResetRva;
    return t;
}

bool installCheatsSetItemsGuard(uint8_t* imageBase, size_t imageSize,
                                const CheatsSetItemsGuardTargets* customTargets, std::string& diag) {
    diag.clear();
    if (!imageBase || imageSize == 0u) {
        diag = "cheats_setitems_guard: null imageBase or zero imageSize";
        return false;
    }

    GuardState& state = guardState();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (state.installed) {
        diag = "cheats_setitems_guard: already installed";
        return false;
    }

    const CheatsSetItemsGuardTargets targets =
        customTargets ? *customTargets : makeDefaultCheatsSetItemsGuardTargets(imageBase);

    if (targets.itemDataLookup == 0u || targets.site1Resume == 0u || targets.site1ResetEntry == 0u ||
        targets.site1Epilogue == 0u || targets.site2Resume == 0u || targets.site2LoopContinue == 0u ||
        targets.site3SkipEmpty == 0u || targets.site3TreeEmpty == 0u || targets.site3LoopBody == 0u ||
        targets.site4BuildSetCommand == 0u || targets.site4Resume == 0u || targets.site4EmptyReset == 0u) {
        diag = "cheats_setitems_guard: one or more target addresses are zero";
        return false;
    }

    const std::array<SiteSpec, kSiteCount> specs = {{
        {"site1", targets.site1Rva, kSite1Expected.data(), kSite1Expected.size()},
        {"site2", targets.site2Rva, kSite2Expected.data(), kSite2Expected.size()},
        {"site3", targets.site3Rva, kSite3Expected.data(), kSite3Expected.size()},
        {"site4", targets.site4Rva, kSite4Expected.data(), kSite4Expected.size()},
    }};

    for (const SiteSpec& spec : specs) {
        if (spec.rva > imageSize || spec.size > imageSize - spec.rva) {
            char buf[128];
            std::snprintf(buf, sizeof(buf),
                          "cheats_setitems_guard: %s (rva=0x%zx size=%zu) out of image bounds (imageSize=0x%zx)",
                          spec.name, spec.rva, spec.size, imageSize);
            diag = buf;
            return false;
        }
    }

    for (size_t i = 0; i < kSiteCount; ++i) {
        for (size_t j = i + 1u; j < kSiteCount; ++j) {
            if (rangesOverlap(specs[i].rva, specs[i].size, specs[j].rva, specs[j].size)) {
                diag = "cheats_setitems_guard: site ranges overlap";
                return false;
            }
        }
    }

    for (const SiteSpec& spec : specs) {
        const uint8_t* addr = imageBase + spec.rva;
        for (size_t i = 0; i < spec.size; ++i) {
            if (addr[i] != spec.expected[i]) {
                diag = formatMismatch(spec, i, addr[i]);
                return false;
            }
        }
    }

    auto* cave = static_cast<uint8_t*>(VirtualAlloc(nullptr, kCaveSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!cave) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "cheats_setitems_guard: VirtualAlloc failed (err=%lu)", GetLastError());
        diag = buf;
        return false;
    }

    std::array<uint64_t, kSiteCount> stubAddrs{};
    if (!buildCavePage(cave, targets, stubAddrs)) {
        VirtualFree(cave, 0, MEM_RELEASE);
        diag = "cheats_setitems_guard: cave emission failed";
        return false;
    }

    DWORD oldCaveProt = 0;
    if (!VirtualProtect(cave, kCaveSize, PAGE_EXECUTE_READ, &oldCaveProt)) {
        const DWORD err = GetLastError();
        VirtualFree(cave, 0, MEM_RELEASE);
        char buf[112];
        std::snprintf(buf, sizeof(buf), "cheats_setitems_guard: VirtualProtect(cave, RX) failed (err=%lu)", err);
        diag = buf;
        return false;
    }
    FlushInstructionCache(GetCurrentProcess(), cave, kCaveSize);

    std::array<InstalledSite, kSiteCount> patched{};
    size_t patchedCount = 0;
    for (size_t i = 0; i < kSiteCount; ++i) {
        uint8_t* addr = imageBase + specs[i].rva;
        const size_t size = specs[i].size;
        patched[i].addr = addr;
        patched[i].size = size;
        std::memcpy(patched[i].originalBytes.data(), addr, size);

        uint8_t jumpPatch[kMaxSiteBytes]{};
        buildAbsJumpPatch(jumpPatch, size, stubAddrs[i]);

        DWORD err = 0;
        const char* step = nullptr;
        if (!writeProtectedBytes(addr, jumpPatch, size, err, step)) {
            const size_t rollbackCount =
                (step && std::strcmp(step, "VirtualProtect(restore)") == 0) ? (patchedCount + 1u) : patchedCount;
            bool rollbackOk = true;
            for (size_t r = rollbackCount; r > 0u; --r) {
                DWORD rbErr = 0;
                const char* rbStep = nullptr;
                if (!writeProtectedBytes(patched[r - 1u].addr, patched[r - 1u].originalBytes.data(),
                                         patched[r - 1u].size, rbErr, rbStep)) {
                    rollbackOk = false;
                }
            }
            if (rollbackOk) {
                VirtualFree(cave, 0, MEM_RELEASE);
            }
            char buf[160];
            std::snprintf(buf, sizeof(buf),
                          "cheats_setitems_guard: %s failed on %s (err=%lu rollback=%s)",
                          step ? step : "write", specs[i].name, err, rollbackOk ? "ok" : "partial");
            diag = buf;
            return false;
        }
        ++patchedCount;
    }

    state.installed = true;
    state.cave = cave;
    state.sites = patched;

    char buf[128];
    std::snprintf(buf, sizeof(buf), "cheats_setitems_guard: installed 4 sites (cave=0x%llx)",
                  static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(cave)));
    diag = buf;
    return true;
}

void uninstallCheatsSetItemsGuard(bool skipRestoreOnExit) noexcept {
    GuardState& state = guardState();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (!state.installed) return;

    if (skipRestoreOnExit) {
        state.installed = false;
        state.cave = nullptr;
        state.sites = {};
        return;
    }

    bool allRestored = true;
    for (const InstalledSite& site : state.sites) {
        if (!site.addr || site.size == 0u) continue;
        DWORD err = 0;
        const char* step = nullptr;
        if (!writeProtectedBytes(site.addr, site.originalBytes.data(), site.size, err, step)) {
            allRestored = false;
        }
    }

    if (allRestored && state.cave) {
        VirtualFree(state.cave, 0, MEM_RELEASE);
    }
    state.installed = false;
    state.cave = nullptr;
    state.sites = {};
}

}  // namespace olp::host
