// Standalone Wine x64 execution unit tests for cheats_setitems_guard.

#include "cheats_setitems_guard.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace olp::host;

int g_failures = 0;

void check(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

constexpr size_t kSynImageSize = 0x1000u;
constexpr size_t kSynSite1Off = 0x100u;
constexpr size_t kSynSite2Off = 0x200u;
constexpr size_t kSynSite3Off = 0x300u;
constexpr size_t kSynSite4Off = 0x400u;

constexpr std::array<uint8_t, kCheatsSite1Size> kSite1Clean = {
    0x0Fu, 0xB6u, 0x8Fu, 0xD0u, 0x00u, 0x00u, 0x00u,
    0x48u, 0x8Bu, 0xD8u,
    0xE8u, 0xD1u, 0xEFu, 0x07u, 0x00u,
};

constexpr std::array<uint8_t, kCheatsSite2Size> kSite2Clean = {
    0x41u, 0x0Fu, 0xB6u, 0x8Fu, 0xD0u, 0x00u, 0x00u, 0x00u,
    0x48u, 0x8Bu, 0xD8u,
    0xE8u, 0x7Eu, 0xE8u, 0x07u, 0x00u,
};

constexpr std::array<uint8_t, kCheatsSite3Size> kSite3Clean = {
    0x49u, 0x8Bu, 0x1Eu,
    0x49u, 0x8Bu, 0xFEu,
    0x48u, 0x85u, 0xDBu,
    0x74u, 0x50u,
    0x0Fu, 0x1Fu, 0x84u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
};

constexpr std::array<uint8_t, kCheatsSite4Size> kSite4Clean = {
    0x48u, 0x8Du, 0x54u, 0x24u, 0x20u,
    0x48u, 0x8Bu, 0xCFu,
    0x48u, 0x8Bu, 0xD8u,
    0xE8u, 0x84u, 0xFAu, 0xFFu, 0xFFu,
};

enum LandingId : uint64_t {
    kLandNone = 0,
    kLandSite1Resume = 1,
    kLandSite1Epilogue = 2,
    kLandSite2Resume = 3,
    kLandSite2Continue = 4,
    kLandSite3SkipEmpty = 5,
    kLandSite3TreeEmpty = 6,
    kLandSite3LoopBody = 7,
    kLandSite4Resume = 8,
    kLandSite4EmptyReset = 9,
};

struct ExecInput {
    uint64_t siteAddr = 0;
    uint64_t initRax = 0;
    uint64_t initRbx = 0;
    uint64_t initRdi = 0;
    uint64_t initRbp = 0;
    uint64_t initR12 = 0;
    uint64_t initR13 = 0;
    uint64_t initR14 = 0;
    uint64_t initR15 = 0;
};

struct ExecOutput {
    uint64_t landingId = 0;
    uint64_t outRax = 0;
    uint64_t outRbx = 0;
    uint64_t outRdi = 0;
    uint64_t outRbp = 0;
    uint64_t outR12 = 0;
    uint64_t outR13 = 0;
    uint64_t outR14 = 0;
    uint64_t outR15 = 0;
    uint64_t outRsp = 0;
    uint64_t outRcx = 0;
    uint64_t origRsp = 0;
};

static_assert(offsetof(ExecInput, siteAddr) == 0x00);
static_assert(offsetof(ExecInput, initRax) == 0x08);
static_assert(offsetof(ExecInput, initRbx) == 0x10);
static_assert(offsetof(ExecInput, initRdi) == 0x18);
static_assert(offsetof(ExecInput, initRbp) == 0x20);
static_assert(offsetof(ExecInput, initR12) == 0x28);
static_assert(offsetof(ExecInput, initR13) == 0x30);
static_assert(offsetof(ExecInput, initR14) == 0x38);
static_assert(offsetof(ExecInput, initR15) == 0x40);

static_assert(offsetof(ExecOutput, landingId) == 0x00);
static_assert(offsetof(ExecOutput, outRax) == 0x08);
static_assert(offsetof(ExecOutput, outRbx) == 0x10);
static_assert(offsetof(ExecOutput, outRdi) == 0x18);
static_assert(offsetof(ExecOutput, outRbp) == 0x20);
static_assert(offsetof(ExecOutput, outR12) == 0x28);
static_assert(offsetof(ExecOutput, outR13) == 0x30);
static_assert(offsetof(ExecOutput, outR14) == 0x38);
static_assert(offsetof(ExecOutput, outR15) == 0x40);
static_assert(offsetof(ExecOutput, outRsp) == 0x48);
static_assert(offsetof(ExecOutput, outRcx) == 0x50);
static_assert(offsetof(ExecOutput, origRsp) == 0x58);

constexpr uint64_t kMock314180Return = 0x55AA314180BEEFULL;

struct MockCalls {
    int count314180 = 0;
    uint64_t rcx314180 = 0;
    uint64_t rbx314180 = 0;
    uint64_t rsp314180 = 0;
    uint64_t retAddr314180 = 0;

    int count293630 = 0;
    uint64_t rcx293630 = 0;
    uint64_t rsp293630 = 0;
    uint64_t retAddr293630 = 0;

    int count293710 = 0;
    uint64_t rcx293710 = 0;
    uint64_t rdx293710 = 0;
    uint64_t rbx293710 = 0;
    uint64_t rsp293710 = 0;
    uint64_t retAddr293710 = 0;
};

MockCalls g_mocks{};

uint64_t mock314180Impl(uint64_t rcxVal, uint64_t rbxVal, uint64_t entryRsp) {
    ++g_mocks.count314180;
    g_mocks.rcx314180 = rcxVal;
    g_mocks.rbx314180 = rbxVal;
    g_mocks.rsp314180 = entryRsp;
    std::memcpy(&g_mocks.retAddr314180, reinterpret_cast<const void*>(entryRsp), sizeof(uint64_t));
    return kMock314180Return;
}

void mock293630Impl(uint64_t rcxVal, uint64_t entryRsp) {
    ++g_mocks.count293630;
    g_mocks.rcx293630 = rcxVal;
    g_mocks.rsp293630 = entryRsp;
    std::memcpy(&g_mocks.retAddr293630, reinterpret_cast<const void*>(entryRsp), sizeof(uint64_t));
}

void mock293710Impl(uint64_t rcxVal, uint64_t rdxVal, uint64_t rbxVal, uint64_t entryRsp) {
    ++g_mocks.count293710;
    g_mocks.rcx293710 = rcxVal;
    g_mocks.rdx293710 = rdxVal;
    g_mocks.rbx293710 = rbxVal;
    g_mocks.rsp293710 = entryRsp;
    std::memcpy(&g_mocks.retAddr293710, reinterpret_cast<const void*>(entryRsp), sizeof(uint64_t));
}

using RunSiteFn = void (*)(const ExecInput* in, ExecOutput* out);

struct ExecHarness {
    uint8_t* page = nullptr;
    RunSiteFn runSite = nullptr;
    uint64_t mock314180Addr = 0;
    uint64_t mock293630Addr = 0;
    uint64_t mock293710Addr = 0;
    std::array<uint64_t, 10> landingAddrs{};

    bool init() {
        page = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x1000u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        if (!page) return false;
        std::memset(page, 0xCC, 0x1000u);

        size_t pos = 0;
        auto emit = [&](const uint8_t* data, size_t n) {
            std::memcpy(page + pos, data, n);
            pos += n;
        };
        auto emitU32 = [&](uint32_t v) {
            std::memcpy(page + pos, &v, sizeof(v));
            pos += sizeof(v);
        };
        auto emitI32 = [&](int32_t v) {
            std::memcpy(page + pos, &v, sizeof(v));
            pos += sizeof(v);
        };
        auto emitU64 = [&](uint64_t v) {
            std::memcpy(page + pos, &v, sizeof(v));
            pos += sizeof(v);
        };
        auto align16 = [&]() {
            pos = (pos + 15u) & ~size_t{15u};
        };

        // Runner trampoline preserves all Win64 non-volatile GPRs, provides 16-byte aligned rsp + shadow space, and jumps to siteAddr.
        runSite = reinterpret_cast<RunSiteFn>(page + pos);
        const uint8_t runnerBytes[] = {
            0x53u, 0x55u, 0x56u, 0x57u,
            0x41u, 0x54u, 0x41u, 0x55u, 0x41u, 0x56u, 0x41u, 0x57u,
            0x52u,
            0x48u, 0x83u, 0xECu, 0x30u,
            0x48u, 0x89u, 0x62u, 0x58u,
            0x4Cu, 0x8Bu, 0xD9u,
            0x49u, 0x8Bu, 0x43u, 0x08u,
            0x49u, 0x8Bu, 0x5Bu, 0x10u,
            0x49u, 0x8Bu, 0x7Bu, 0x18u,
            0x49u, 0x8Bu, 0x6Bu, 0x20u,
            0x4Du, 0x8Bu, 0x63u, 0x28u,
            0x4Du, 0x8Bu, 0x6Bu, 0x30u,
            0x4Du, 0x8Bu, 0x73u, 0x38u,
            0x4Du, 0x8Bu, 0x7Bu, 0x40u,
            0x48u, 0xB9u, 0xBEu, 0xBAu, 0xFEu, 0xCAu, 0xEFu, 0xBEu, 0xADu, 0xDEu,
            0x48u, 0xBAu, 0xEFu, 0xBEu, 0xADu, 0xDEu, 0xBEu, 0xBAu, 0xFEu, 0xCAu,
            0x41u, 0xFFu, 0x23u,
        };
        emit(runnerBytes, sizeof(runnerBytes));

        align16();
        const size_t commonLandingOff = pos;
        const uint8_t commonLandingBytes[] = {
            0x4Cu, 0x8Bu, 0x5Cu, 0x24u, 0x30u,
            0x4Du, 0x89u, 0x13u,
            0x49u, 0x89u, 0x43u, 0x08u,
            0x49u, 0x89u, 0x5Bu, 0x10u,
            0x49u, 0x89u, 0x7Bu, 0x18u,
            0x49u, 0x89u, 0x6Bu, 0x20u,
            0x4Du, 0x89u, 0x63u, 0x28u,
            0x4Du, 0x89u, 0x6Bu, 0x30u,
            0x4Du, 0x89u, 0x73u, 0x38u,
            0x4Du, 0x89u, 0x7Bu, 0x40u,
            0x49u, 0x89u, 0x63u, 0x48u,
            0x49u, 0x89u, 0x4Bu, 0x50u,
            0x48u, 0x83u, 0xC4u, 0x30u,
            0x5Au,
            0x41u, 0x5Fu, 0x41u, 0x5Eu, 0x41u, 0x5Du, 0x41u, 0x5Cu,
            0x5Fu, 0x5Eu, 0x5Du, 0x5Bu,
            0xC3u,
        };
        emit(commonLandingBytes, sizeof(commonLandingBytes));

        for (uint32_t id = 1u; id <= 9u; ++id) {
            align16();
            landingAddrs[id] = reinterpret_cast<uint64_t>(page + pos);
            const uint8_t movR10d[2] = {0x41u, 0xBAu};
            emit(movR10d, sizeof(movR10d));
            emitU32(id);
            const uint8_t jmpOp[1] = {0xE9u};
            emit(jmpOp, sizeof(jmpOp));
            const intptr_t rel = static_cast<intptr_t>(commonLandingOff) - static_cast<intptr_t>(pos + 4u);
            emitI32(static_cast<int32_t>(rel));
        }

        // Tail-jump shims capture raw callee-entry rsp (must be 8 mod 16) and rbx without shifting the stack.
        align16();
        mock314180Addr = reinterpret_cast<uint64_t>(page + pos);
        const uint8_t shim314180[] = {
            0x48u, 0x8Bu, 0xD3u,
            0x4Cu, 0x8Bu, 0xC4u,
            0xFFu, 0x25u, 0x00u, 0x00u, 0x00u, 0x00u,
        };
        emit(shim314180, sizeof(shim314180));
        emitU64(reinterpret_cast<uint64_t>(&mock314180Impl));

        align16();
        mock293630Addr = reinterpret_cast<uint64_t>(page + pos);
        const uint8_t shim293630[] = {
            0x48u, 0x8Bu, 0xD4u,
            0xFFu, 0x25u, 0x00u, 0x00u, 0x00u, 0x00u,
        };
        emit(shim293630, sizeof(shim293630));
        emitU64(reinterpret_cast<uint64_t>(&mock293630Impl));

        align16();
        mock293710Addr = reinterpret_cast<uint64_t>(page + pos);
        const uint8_t shim293710[] = {
            0x4Cu, 0x8Bu, 0xC3u,
            0x4Cu, 0x8Bu, 0xCCu,
            0xFFu, 0x25u, 0x00u, 0x00u, 0x00u, 0x00u,
        };
        emit(shim293710, sizeof(shim293710));
        emitU64(reinterpret_cast<uint64_t>(&mock293710Impl));

        DWORD oldProt = 0;
        if (!VirtualProtect(page, 0x1000u, PAGE_EXECUTE_READ, &oldProt)) return false;
        FlushInstructionCache(GetCurrentProcess(), page, 0x1000u);
        return true;
    }

    CheatsSetItemsGuardTargets makeTargets() const noexcept {
        CheatsSetItemsGuardTargets t{};
        t.site1Rva = kSynSite1Off;
        t.site2Rva = kSynSite2Off;
        t.site3Rva = kSynSite3Off;
        t.site4Rva = kSynSite4Off;
        t.itemDataLookup = mock314180Addr;
        t.site1Resume = landingAddrs[kLandSite1Resume];
        t.site1ResetEntry = mock293630Addr;
        t.site1Epilogue = landingAddrs[kLandSite1Epilogue];
        t.site2Resume = landingAddrs[kLandSite2Resume];
        t.site2LoopContinue = landingAddrs[kLandSite2Continue];
        t.site3SkipEmpty = landingAddrs[kLandSite3SkipEmpty];
        t.site3TreeEmpty = landingAddrs[kLandSite3TreeEmpty];
        t.site3LoopBody = landingAddrs[kLandSite3LoopBody];
        t.site4BuildSetCommand = mock293710Addr;
        t.site4Resume = landingAddrs[kLandSite4Resume];
        t.site4EmptyReset = landingAddrs[kLandSite4EmptyReset];
        return t;
    }

    ~ExecHarness() {
        if (page) VirtualFree(page, 0, MEM_RELEASE);
    }
};

uint8_t* allocSyntheticImage() {
    auto* buf = static_cast<uint8_t*>(VirtualAlloc(nullptr, kSynImageSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!buf) return nullptr;
    std::memset(buf, 0xCC, kSynImageSize);
    std::memcpy(buf + kSynSite1Off, kSite1Clean.data(), kSite1Clean.size());
    std::memcpy(buf + kSynSite2Off, kSite2Clean.data(), kSite2Clean.size());
    std::memcpy(buf + kSynSite3Off, kSite3Clean.data(), kSite3Clean.size());
    std::memcpy(buf + kSynSite4Off, kSite4Clean.data(), kSite4Clean.size());
    DWORD oldProt = 0;
    if (!VirtualProtect(buf, kSynImageSize, PAGE_EXECUTE_READ, &oldProt)) {
        VirtualFree(buf, 0, MEM_RELEASE);
        return nullptr;
    }
    FlushInstructionCache(GetCurrentProcess(), buf, kSynImageSize);
    return buf;
}

bool setByteInRxBuffer(uint8_t* buf, size_t offset, uint8_t value) {
    DWORD oldProt = 0;
    if (!VirtualProtect(buf, kSynImageSize, PAGE_EXECUTE_READWRITE, &oldProt)) return false;
    buf[offset] = value;
    DWORD dummy = 0;
    const bool restored = VirtualProtect(buf, kSynImageSize, oldProt, &dummy) != 0;
    FlushInstructionCache(GetCurrentProcess(), buf, kSynImageSize);
    return restored;
}

void testDefaultTargets() {
    auto* fakeBase = reinterpret_cast<uint8_t*>(0x140000000ULL);
    const CheatsSetItemsGuardTargets t = makeDefaultCheatsSetItemsGuardTargets(fakeBase);
    check(t.site1Rva == 0x2951A0u && t.site2Rva == 0x2958F2u && t.site3Rva == 0x297D7Du && t.site4Rva == 0x293C7Cu,
          "default target site RVAs match 0x2951a0 / 0x2958f2 / 0x297d7d / 0x293c7c");
    check(t.itemDataLookup == 0x140314180ULL && t.site1Resume == 0x1402951AFULL &&
              t.site1ResetEntry == 0x140293630ULL && t.site1Epilogue == 0x14029548CULL &&
              t.site2Resume == 0x140295902ULL && t.site2LoopContinue == 0x140295A9AULL &&
              t.site3SkipEmpty == 0x140298378ULL && t.site3TreeEmpty == 0x140297DD8ULL &&
              t.site3LoopBody == 0x140297D90ULL && t.site4BuildSetCommand == 0x140293710ULL &&
              t.site4Resume == 0x140293C8CULL && t.site4EmptyReset == 0x140293CA0ULL,
          "default target addresses match imageBase + verified RVAs");
}

void testExecutionAndLifecycle(ExecHarness& harness) {
    uint8_t* image = allocSyntheticImage();
    check(image != nullptr, "allocated synthetic PAGE_EXECUTE_READ image buffer");
    if (!image) return;

    const CheatsSetItemsGuardTargets targets = harness.makeTargets();
    std::string diag;
    const bool installed = installCheatsSetItemsGuard(image, kSynImageSize, &targets, diag);
    check(installed && diag.find("installed 4 sites") != std::string::npos,
          "installCheatsSetItemsGuard succeeds on clean bytes (" + diag + ")");

    MEMORY_BASIC_INFORMATION mbi{};
    check(VirtualQuery(image, &mbi, sizeof(mbi)) == sizeof(mbi) && mbi.Protect == PAGE_EXECUTE_READ,
          "synthetic image page protection restored to PAGE_EXECUTE_READ after install");

    // 1. Site 1 rax != 0
    {
        g_mocks = {};
        alignas(16) std::array<uint8_t, 0x100> rdiObj{};
        rdiObj[0xD0] = 0x5Au;

        ExecInput in{};
        in.siteAddr = reinterpret_cast<uint64_t>(image + kSynSite1Off);
        in.initRax = 0x1122334455667788ULL;
        in.initRbx = 0xAAAAAAAAAAAAAAAAULL;
        in.initRdi = reinterpret_cast<uint64_t>(rdiObj.data());
        ExecOutput out{};
        harness.runSite(&in, &out);

        check(out.landingId == kLandSite1Resume && out.outRax == kMock314180Return &&
                  out.outRbx == in.initRax && (out.outRsp & 0xFu) == 0u,
              "site1 rax!=0 reaches resume2951af with rbx==rax, lookup return in rax, aligned rsp");
        check(g_mocks.count314180 == 1 && g_mocks.rcx314180 == 0x5Au && g_mocks.rbx314180 == in.initRax &&
                  (g_mocks.rsp314180 & 0xFu) == 8u && g_mocks.retAddr314180 == targets.site1Resume &&
                  g_mocks.count293630 == 0,
              "site1 rax!=0 calls mock314180 once with ecx==[rdi+0xd0], rbx==rax, Win64-aligned rsp, direct .text return, no ResetEntry");
    }

    // 2. Site 1 rax == 0
    {
        g_mocks = {};
        alignas(16) std::array<uint8_t, 0x100> rdiObj{};
        rdiObj[0xD0] = 0x7Fu;

        ExecInput in{};
        in.siteAddr = reinterpret_cast<uint64_t>(image + kSynSite1Off);
        in.initRax = 0u;
        in.initRdi = reinterpret_cast<uint64_t>(rdiObj.data());
        ExecOutput out{};
        harness.runSite(&in, &out);

        check(out.landingId == kLandSite1Epilogue && (out.outRsp & 0xFu) == 0u,
              "site1 rax==0 reaches epilogue29548c with aligned rsp");
        check(g_mocks.count314180 == 0 && g_mocks.count293630 == 1 && g_mocks.rcx293630 == in.initRdi &&
                  (g_mocks.rsp293630 & 0xFu) == 8u && g_mocks.retAddr293630 == targets.site1Epilogue,
              "site1 rax==0 skips mock314180 and calls mock293630(rdi) once with Win64-aligned rsp and direct .text return");
    }

    // 3. Site 2 rax != 0
    {
        g_mocks = {};
        alignas(16) std::array<uint8_t, 0x100> r15Obj{};
        r15Obj[0xD0] = 0xA7u;

        ExecInput in{};
        in.siteAddr = reinterpret_cast<uint64_t>(image + kSynSite2Off);
        in.initRax = 0x0102030405060708ULL;
        in.initRbx = 0xBBBBBBBBBBBBBBBBULL;
        in.initR15 = reinterpret_cast<uint64_t>(r15Obj.data());
        ExecOutput out{};
        harness.runSite(&in, &out);

        check(out.landingId == kLandSite2Resume && out.outRax == kMock314180Return &&
                  out.outRbx == in.initRax && (out.outRsp & 0xFu) == 0u,
              "site2 rax!=0 reaches resume295902 with rbx==rax, lookup return in rax, aligned rsp");
        check(g_mocks.count314180 == 1 && g_mocks.rcx314180 == 0xA7u && g_mocks.rbx314180 == in.initRax &&
                  (g_mocks.rsp314180 & 0xFu) == 8u && g_mocks.retAddr314180 == targets.site2Resume &&
                  g_mocks.count293630 == 0,
              "site2 rax!=0 calls mock314180 once with ecx==[r15+0xd0], rbx==rax, Win64-aligned rsp and direct .text return");
    }

    // 4. Site 2 rax == 0
    {
        g_mocks = {};
        ExecInput in{};
        in.siteAddr = reinterpret_cast<uint64_t>(image + kSynSite2Off);
        in.initRax = 0u;
        in.initR12 = 0x1212121212121212ULL;
        in.initR13 = 0x1313131313131313ULL;
        in.initR14 = 0x1414141414141414ULL;
        in.initR15 = 0x1515151515151515ULL;
        ExecOutput out{};
        harness.runSite(&in, &out);

        check(out.landingId == kLandSite2Continue && (out.outRsp & 0xFu) == 0u &&
                  out.outR12 == in.initR12 && out.outR13 == in.initR13 && out.outR14 == in.initR14 &&
                  out.outR15 == in.initR15 && g_mocks.count314180 == 0 && g_mocks.count293630 == 0,
              "site2 rax==0 skips mock314180 and reaches continue295a9a with r12..r15 intact");
    }

    // 5. Site 3 [rbp+0x128] == 0
    {
        g_mocks = {};
        alignas(16) std::array<uint8_t, 0x200> rbpObj{};
        uint64_t nodePtr = 0xABCDEF0123456789ULL;

        ExecInput in{};
        in.siteAddr = reinterpret_cast<uint64_t>(image + kSynSite3Off);
        in.initRbp = reinterpret_cast<uint64_t>(rbpObj.data());
        in.initR14 = reinterpret_cast<uint64_t>(&nodePtr);
        ExecOutput out{};
        harness.runSite(&in, &out);

        check(out.landingId == kLandSite3SkipEmpty && (out.outRsp & 0xFu) == 0u,
              "site3 [rbp+0x128]==0 reaches skip298378");
    }

    // 6. Site 3 [rbp+0x128] != 0 with *[r14] == 0
    {
        g_mocks = {};
        alignas(16) std::array<uint8_t, 0x200> rbpObj{};
        const uint64_t nonZeroLen = 5u;
        std::memcpy(rbpObj.data() + 0x128u, &nonZeroLen, sizeof(nonZeroLen));
        uint64_t nodePtr = 0u;

        ExecInput in{};
        in.siteAddr = reinterpret_cast<uint64_t>(image + kSynSite3Off);
        in.initRbx = 0x9999999999999999ULL;
        in.initRdi = 0x8888888888888888ULL;
        in.initRbp = reinterpret_cast<uint64_t>(rbpObj.data());
        in.initR14 = reinterpret_cast<uint64_t>(&nodePtr);
        ExecOutput out{};
        harness.runSite(&in, &out);

        check(out.landingId == kLandSite3TreeEmpty && out.outRbx == 0u && out.outRdi == in.initR14 &&
                  (out.outRsp & 0xFu) == 0u,
              "site3 [rbp+0x128]!=0 and *[r14]==0 sets rbx=0, rdi=r14 and reaches treeEmpty297dd8");
    }

    // 7. Site 3 [rbp+0x128] != 0 with *[r14] != 0
    {
        g_mocks = {};
        alignas(16) std::array<uint8_t, 0x200> rbpObj{};
        const uint64_t nonZeroLen = 12u;
        std::memcpy(rbpObj.data() + 0x128u, &nonZeroLen, sizeof(nonZeroLen));
        uint64_t nodePtr = 0xFEDCBA9876543210ULL;

        ExecInput in{};
        in.siteAddr = reinterpret_cast<uint64_t>(image + kSynSite3Off);
        in.initRbx = 0u;
        in.initRdi = 0u;
        in.initRbp = reinterpret_cast<uint64_t>(rbpObj.data());
        in.initR14 = reinterpret_cast<uint64_t>(&nodePtr);
        ExecOutput out{};
        harness.runSite(&in, &out);

        check(out.landingId == kLandSite3LoopBody && out.outRbx == nodePtr && out.outRdi == in.initR14 &&
                  (out.outRsp & 0xFu) == 0u,
              "site3 [rbp+0x128]!=0 and *[r14]!=0 sets rbx=*[r14], rdi=r14 and reaches loop297d90");
    }

    // 8. Site 4 [rdi+0x68] != 0
    {
        g_mocks = {};
        alignas(16) std::array<uint8_t, 0x100> rdiObj{};
        const uint64_t nonZeroItems = 3u;
        std::memcpy(rdiObj.data() + 0x68u, &nonZeroItems, sizeof(nonZeroItems));

        ExecInput in{};
        in.siteAddr = reinterpret_cast<uint64_t>(image + kSynSite4Off);
        in.initRax = 0x11223344AABBCCDDULL;
        in.initRbx = 0xCCCCCCCCCCCCCCCCULL;
        in.initRdi = reinterpret_cast<uint64_t>(rdiObj.data());
        ExecOutput out{};
        harness.runSite(&in, &out);

        check(out.landingId == kLandSite4Resume && out.outRbx == in.initRax && out.outRsp == out.origRsp &&
                  (out.outRsp & 0xFu) == 0u,
              "site4 [rdi+0x68]!=0 reaches resume293c8c with rbx==rax and rsp restored");
        check(g_mocks.count293710 == 1 && g_mocks.rcx293710 == in.initRdi &&
                  g_mocks.rdx293710 == out.origRsp + 0x20u && g_mocks.rbx293710 == in.initRax &&
                  (g_mocks.rsp293710 & 0xFu) == 8u && g_mocks.rsp293710 == out.origRsp - 8u &&
                  g_mocks.retAddr293710 == targets.site4Resume && g_mocks.count314180 == 0 &&
                  g_mocks.count293630 == 0,
              "site4 [rdi+0x68]!=0 calls mock293710 once with rcx==rdi, rdx==origRsp+0x20, rbx==rax, Win64-aligned rsp, direct .text return");
    }

    // 9. Site 4 [rdi+0x68] == 0
    {
        g_mocks = {};
        alignas(16) std::array<uint8_t, 0x100> rdiObj{};

        ExecInput in{};
        in.siteAddr = reinterpret_cast<uint64_t>(image + kSynSite4Off);
        in.initRax = 0x9988776655443322ULL;
        in.initRbx = 0xDDDDDDDDDDDDDDDDULL;
        in.initRdi = reinterpret_cast<uint64_t>(rdiObj.data());
        ExecOutput out{};
        harness.runSite(&in, &out);

        check(out.landingId == kLandSite4EmptyReset && out.outRcx == in.initRdi && out.outRsp == out.origRsp &&
                  (out.outRsp & 0xFu) == 0u && g_mocks.count293710 == 0 && g_mocks.count314180 == 0 &&
                  g_mocks.count293630 == 0,
              "site4 [rdi+0x68]==0 skips mock293710 and reaches emptyReset293ca0 with rcx==rdi and rsp untouched");
    }

    // Double-install fails closed without mutating anything.
    {
        std::vector<uint8_t> before(image, image + kSynImageSize);
        std::string dupDiag;
        const bool dupOk = installCheatsSetItemsGuard(image, kSynImageSize, &targets, dupDiag);
        check(!dupOk && !dupDiag.empty() && std::memcmp(image, before.data(), kSynImageSize) == 0,
              "double install fails closed with zero mutations");
    }

    // 10. Uninstall restores all 4 sites bit-for-bit to original clean bytes.
    uninstallCheatsSetItemsGuard(false);
    check(std::memcmp(image + kSynSite1Off, kSite1Clean.data(), kSite1Clean.size()) == 0 &&
              std::memcmp(image + kSynSite2Off, kSite2Clean.data(), kSite2Clean.size()) == 0 &&
              std::memcmp(image + kSynSite3Off, kSite3Clean.data(), kSite3Clean.size()) == 0 &&
              std::memcmp(image + kSynSite4Off, kSite4Clean.data(), kSite4Clean.size()) == 0,
          "uninstall(false) restores all 4 sites bit-for-bit to original clean bytes");
    check(VirtualQuery(image, &mbi, sizeof(mbi)) == sizeof(mbi) && mbi.Protect == PAGE_EXECUTE_READ,
          "uninstall(false) preserves PAGE_EXECUTE_READ protection");

    // 11. Fail-closed mismatch on each site individually.
    const std::array<std::pair<const char*, size_t>, 4> mismatchCases = {{
        {"site1", kSynSite1Off + 7u},
        {"site2", kSynSite2Off + 11u},
        {"site3", kSynSite3Off + 10u},
        {"site4", kSynSite4Off + 11u},
    }};
    for (const auto& [name, flipOff] : mismatchCases) {
        const uint8_t orig = image[flipOff];
        check(setByteInRxBuffer(image, flipOff, static_cast<uint8_t>(orig ^ 0xFFu)),
              std::string("flipped 1 byte at ") + name);
        std::vector<uint8_t> snapshot(image, image + kSynImageSize);

        std::string errDiag;
        const bool ok = installCheatsSetItemsGuard(image, kSynImageSize, &targets, errDiag);
        check(!ok && !errDiag.empty() && std::memcmp(image, snapshot.data(), kSynImageSize) == 0,
              std::string("fail-closed on ") + name + " mismatch mutates 0 bytes (" + errDiag + ")");

        check(setByteInRxBuffer(image, flipOff, orig), std::string("restored flipped byte at ") + name);
    }

    // Bounds & null-arg fail-closed checks.
    {
        std::string errDiag;
        check(!installCheatsSetItemsGuard(nullptr, kSynImageSize, &targets, errDiag),
              "null imageBase fails closed");
        check(!installCheatsSetItemsGuard(image, kSynSite4Off + kCheatsSite4Size - 1u, &targets, errDiag),
              "undersized imageSize fails closed");
        CheatsSetItemsGuardTargets zeroTarget = targets;
        zeroTarget.site4EmptyReset = 0u;
        check(!installCheatsSetItemsGuard(image, kSynImageSize, &zeroTarget, errDiag),
              "zero target address fails closed");
    }

    // Uninstall with skipRestoreOnExit=true leaves patches and cave live for dying threads.
    {
        std::string reDiag;
        check(installCheatsSetItemsGuard(image, kSynImageSize, &targets, reDiag),
              "re-install after uninstall succeeds");
        uninstallCheatsSetItemsGuard(true);

        g_mocks = {};
        alignas(16) std::array<uint8_t, 0x100> rdiObj{};
        ExecInput in{};
        in.siteAddr = reinterpret_cast<uint64_t>(image + kSynSite1Off);
        in.initRax = 0u;
        in.initRdi = reinterpret_cast<uint64_t>(rdiObj.data());
        ExecOutput out{};
        harness.runSite(&in, &out);
        check(out.landingId == kLandSite1Epilogue && g_mocks.count293630 == 1 &&
                  g_mocks.rcx293630 == in.initRdi,
              "uninstall(true) leaves patched bytes and cave intact for late-running threads");
    }

    VirtualFree(image, 0, MEM_RELEASE);
}

void testRollbackOnVirtualProtectFailure(ExecHarness& harness) {
    constexpr size_t kGran = 0x10000u;
    HANDLE mapping =
        CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_EXECUTE_READWRITE, 0, static_cast<DWORD>(2u * kGran), nullptr);
    if (!mapping) {
        check(false, "CreateFileMappingA succeeded for mid-install rollback test");
        return;
    }

    auto* initView = static_cast<uint8_t*>(MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, 2u * kGran));
    if (!initView) {
        CloseHandle(mapping);
        check(false, "MapViewOfFile(init) succeeded for mid-install rollback test");
        return;
    }
    std::memset(initView, 0xCC, 2u * kGran);
    std::memcpy(initView + 0x100u, kSite1Clean.data(), kSite1Clean.size());
    std::memcpy(initView + kGran + 0x100u, kSite2Clean.data(), kSite2Clean.size());
    std::memcpy(initView + kGran + 0x200u, kSite3Clean.data(), kSite3Clean.size());
    std::memcpy(initView + kGran + 0x300u, kSite4Clean.data(), kSite4Clean.size());
    UnmapViewOfFile(initView);

    // Reserve a contiguous 2*64KiB range, release it, and map RWX view at +0 and RO view at +64KiB so site 1 patches and site 2 fails VirtualProtect.
    uint8_t* rwView = nullptr;
    uint8_t* roView = nullptr;
    for (int attempt = 0; attempt < 8; ++attempt) {
        void* hole = VirtualAlloc(nullptr, 2u * kGran, MEM_RESERVE, PAGE_NOACCESS);
        if (!hole) break;
        VirtualFree(hole, 0, MEM_RELEASE);
        auto* base = static_cast<uint8_t*>(hole);
        rwView = static_cast<uint8_t*>(
            MapViewOfFileEx(mapping, FILE_MAP_WRITE | FILE_MAP_EXECUTE, 0, 0, kGran, base));
        if (!rwView) continue;
        roView = static_cast<uint8_t*>(
            MapViewOfFileEx(mapping, FILE_MAP_READ, 0, static_cast<DWORD>(kGran), kGran, base + kGran));
        if (roView) break;
        UnmapViewOfFile(rwView);
        rwView = nullptr;
    }

    if (rwView && roView) {
        DWORD probeProt = 0;
        const bool rwxBlocked =
            (VirtualProtect(roView + 0x100u, kSite2Clean.size(), PAGE_EXECUTE_READWRITE, &probeProt) == 0);
        if (rwxBlocked) {
            CheatsSetItemsGuardTargets t = harness.makeTargets();
            t.site1Rva = 0x100u;
            t.site2Rva = kGran + 0x100u;
            t.site3Rva = kGran + 0x200u;
            t.site4Rva = kGran + 0x300u;

            std::string diag;
            const bool ok = installCheatsSetItemsGuard(rwView, 2u * kGran, &t, diag);
            check(!ok && diag.find("site2") != std::string::npos && diag.find("rollback=ok") != std::string::npos,
                  "mid-install VirtualProtect failure on site2 rolls back cleanly (" + diag + ")");
            check(std::memcmp(rwView + 0x100u, kSite1Clean.data(), kSite1Clean.size()) == 0 &&
                      std::memcmp(roView + 0x100u, kSite2Clean.data(), kSite2Clean.size()) == 0 &&
                      std::memcmp(roView + 0x200u, kSite3Clean.data(), kSite3Clean.size()) == 0 &&
                      std::memcmp(roView + 0x300u, kSite4Clean.data(), kSite4Clean.size()) == 0,
                  "mid-install rollback restores site1 bit-for-bit and leaves site2/site3/site4 untouched");
        } else {
            std::printf("skip VirtualProtect(RWX) on FILE_MAP_READ succeeded under this Wine version\n");
        }
    } else {
        check(false, "mapped contiguous RWX+RO views for mid-install rollback test");
    }

    if (roView) UnmapViewOfFile(roView);
    if (rwView) UnmapViewOfFile(rwView);
    CloseHandle(mapping);
}

}  // namespace

int main() {
    testDefaultTargets();

    ExecHarness harness;
    check(harness.init(), "initialized x64 execution harness");
    if (harness.page) {
        testExecutionAndLifecycle(harness);
        testRollbackOnVirtualProtectFailure(harness);
    }

    std::printf("summary: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
