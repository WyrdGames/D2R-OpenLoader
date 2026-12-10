/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "test_harness.h"
#include "pe_fixture.h"
#include "ol_mapper/pe_validate.h"
#include "ol_mapper/mapper.h"
#include "ol_mapper/relocations.h"
#include "ol_mapper/tls.h"
#include "ol_mapper/log.h"
#include <cstdio>
#include <cstring>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <intrin.h>
#endif

using namespace ol::mapper;

namespace {

constexpr uint32_t kTlsSection    = 0x2000;
constexpr uint32_t kTemplateOff   = 0x40;
constexpr uint32_t kTemplateSize  = 0x10;
constexpr uint32_t kZeroFill      = 0x08;
constexpr uint32_t kIndexOff      = 0x60;
constexpr uint32_t kCallbacksOff  = 0x70;
constexpr uint32_t kSectionSize   = 0x80;
constexpr uint32_t kCallbackSlot  = kTlsSection + kCallbacksOff;

using TlsCallback = void (*)(void*, uint32_t, void*);

void*    g_cbBase   = nullptr;
uint32_t g_cbReason = 0;
int      g_cbCalls  = 0;

void recordingCallback(void* base, uint32_t reason, void*) {
    g_cbBase = base;
    g_cbReason = reason;
    ++g_cbCalls;
}

void putU64(std::vector<uint8_t>& v, uint32_t off, uint64_t val) {
    std::memcpy(v.data() + off, &val, sizeof(val));
}

uint64_t getU64(const uint8_t* p) {
    uint64_t v;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

// .reloc carries a DIR64 fixup for every TLS directory VA and the callback entry, as a linker emits.
mt::Pe64Builder pe64WithTls(uint32_t indexRva) {
    mt::Pe64Builder b;
    b.addSection(".text", kScnMemExecute | kScnMemRead, {0xC3});

    const uint64_t secVa = b.imageBase + kTlsSection;
    std::vector<uint8_t> tls(kSectionSize, 0);
    putU64(tls, 0,  secVa + kTemplateOff);
    putU64(tls, 8,  secVa + kTemplateOff + kTemplateSize);
    putU64(tls, 16, b.imageBase + indexRva);
    putU64(tls, 24, secVa + kCallbacksOff);
    uint32_t zeroFill = kZeroFill;
    std::memcpy(tls.data() + 32, &zeroFill, sizeof(zeroFill));
    for (uint32_t i = 0; i < kTemplateSize; ++i)
        tls[kTemplateOff + i] = static_cast<uint8_t>(0xA0 + i);
    putU64(tls, kCallbacksOff, b.imageBase + 0x1000);
    b.addSection(".tls", kScnMemRead | kScnMemWrite, tls);

    const uint16_t fixups[] = {0, 8, 16, 24, kCallbacksOff};
    BaseRelocBlock block;
    block.VirtualAddress = kTlsSection;
    block.SizeOfBlock = 8 + 2 * 6;
    std::vector<uint8_t> reloc(block.SizeOfBlock, 0);
    std::memcpy(reloc.data(), &block, 8);
    for (size_t i = 0; i < 5; ++i) {
        uint16_t e = static_cast<uint16_t>((kRelocDir64 << 12) | fixups[i]);
        std::memcpy(reloc.data() + 8 + i * 2, &e, 2);
    }
    b.addSection(".reloc", kScnMemRead, reloc);

    b.setDataDir(kDirEntryTls, kTlsSection, sizeof(TlsDirectory64));
    b.setDataDir(kDirEntryBaseReloc, 0x3000, block.SizeOfBlock);
    return b;
}

bool parse(const std::vector<uint8_t>& file, ParsedImage& img) {
    return validatePe64(file.data(), file.size(), img).ok;
}

#ifdef _WIN32

constexpr uint32_t kCodeSectionOffset        = 0x1000;
constexpr uint32_t kCountCodeOff   = 0x00;
constexpr uint32_t kFaultCodeOff   = 0x20;
constexpr uint32_t kStlsSection    = 0x2000;
constexpr uint32_t kStlsIndexOff   = 0x30;
constexpr uint32_t kStlsCbOff      = 0x40;
constexpr uint32_t kStlsTmplOff    = 0x100;
constexpr uint32_t kAlign16        = 0x00500000u;
constexpr uint32_t kAlign32        = 0x00600000u;
constexpr DWORD    kProbeBytes     = 0x80;

volatile LONG g_reasons[4];

enum class Cb { Count, FaultOnAttach };

struct StaticTlsSpec {
    uint64_t        imageBase{mt::Pe64Builder{}.imageBase};
    uint32_t        templateSize{0x40};
    uint32_t        zeroFill{0x30};
    uint32_t        characteristics{kAlign16};
    std::vector<Cb> callbacks;
};

uint8_t templateByte(uint32_t i) { return static_cast<uint8_t>(0x11 + i); }

// Callbacks run in the mapped image: Count does ++g_reasons[reason]; FaultOnAttach reads address 0 on reasons 1 and 2.
mt::Pe64Builder staticTlsImage(const StaticTlsSpec& spec) {
    mt::Pe64Builder b;
    b.imageBase = spec.imageBase;
    std::vector<uint8_t> text(0x40, 0xCC);
    const uint64_t counters = reinterpret_cast<uint64_t>(&g_reasons[0]);
    const uint8_t count[] = {0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0x89, 0xD2, 0xFF, 0x04, 0x90, 0xC3};
    std::memcpy(text.data() + kCountCodeOff, count, sizeof(count));
    std::memcpy(text.data() + kCountCodeOff + 2, &counters, sizeof(counters));
    const uint8_t fault[] = {0x83, 0xFA, 0x01, 0x74, 0x05, 0x83, 0xFA, 0x02, 0x75, 0x04, 0x31, 0xC0, 0x8B, 0x00, 0xC3};
    std::memcpy(text.data() + kFaultCodeOff, fault, sizeof(fault));
    b.addSection(".text", kScnMemExecute | kScnMemRead, text);

    const uint64_t secVa = b.imageBase + kStlsSection;
    std::vector<uint8_t> tls(kStlsTmplOff + spec.templateSize, 0);
    putU64(tls, 0,  secVa + kStlsTmplOff);
    putU64(tls, 8,  secVa + kStlsTmplOff + spec.templateSize);
    putU64(tls, 16, secVa + kStlsIndexOff);
    putU64(tls, 24, spec.callbacks.empty() ? 0 : secVa + kStlsCbOff);
    std::memcpy(tls.data() + 32, &spec.zeroFill, sizeof(uint32_t));
    std::memcpy(tls.data() + 36, &spec.characteristics, sizeof(uint32_t));
    const uint32_t unset = 0xFFFFFFFFu;
    std::memcpy(tls.data() + kStlsIndexOff, &unset, sizeof(unset));
    for (size_t i = 0; i < spec.callbacks.size(); ++i) {
        uint32_t off = spec.callbacks[i] == Cb::Count ? kCountCodeOff : kFaultCodeOff;
        putU64(tls, kStlsCbOff + static_cast<uint32_t>(i) * 8, b.imageBase + kCodeSectionOffset + off);
    }
    for (uint32_t i = 0; i < spec.templateSize; ++i)
        tls[kStlsTmplOff + i] = templateByte(i);
    b.addSection(".tls", kScnMemRead | kScnMemWrite, tls);
    b.setDataDir(kDirEntryTls, kStlsSection, sizeof(TlsDirectory64));
    return b;
}

struct Probe {
    uint32_t  index{};
    HANDLE    go{nullptr};
    HANDLE    read{nullptr};
    HANDLE    hold{nullptr};
    uintptr_t block{};
    uint8_t   bytes[kProbeBytes]{};
};

void readOwnBlock(Probe& p) {
    auto** slots = reinterpret_cast<uint8_t**>(__readgsqword(0x58));
    uint8_t* block = slots ? slots[p.index] : nullptr;
    p.block = reinterpret_cast<uintptr_t>(block);
    if (block) std::memcpy(p.bytes, block, kProbeBytes);
}

DWORD WINAPI probeThread(void* arg) {
    auto* p = static_cast<Probe*>(arg);
    if (p->go) WaitForSingleObject(p->go, INFINITE);
    readOwnBlock(*p);
    if (p->read) SetEvent(p->read);
    if (p->hold) WaitForSingleObject(p->hold, INFINITE);
    return 0;
}

DWORD WINAPI idleThread(void*) { return 0; }

void runThread(LPTHREAD_START_ROUTINE fn, void* arg) {
    HANDLE t = CreateThread(nullptr, 0, fn, arg, 0, nullptr);
    MT_CHECK(t != nullptr);
    if (!t) return;
    WaitForSingleObject(t, INFINITE);
    CloseHandle(t);
}

void checkProbe(const Probe& p, uint32_t templateSize, uint32_t zeroFill) {
    MT_CHECK(p.block != 0);
    MT_CHECK_EQ(p.block % 16, uintptr_t{0});
    bool tmplOk = true, zeroOk = true;
    for (uint32_t i = 0; i < templateSize; ++i)
        tmplOk = tmplOk && p.bytes[i] == templateByte(i);
    for (uint32_t i = templateSize; i < templateSize + zeroFill; ++i)
        zeroOk = zeroOk && p.bytes[i] == 0;
    MT_CHECK(tmplOk);
    MT_CHECK(zeroOk);
}

struct Mapped {
    std::vector<uint8_t> file;
    ParsedImage          img;
    MapResult            mr;
};

Mapped mapSpec(const StaticTlsSpec& spec) {
    Mapped m;
    m.file = staticTlsImage(spec).build();
    MT_CHECK(parse(m.file, m.img));
    m.mr = mapPe64(m.file, m.img, nullptr);
    return m;
}

LONG reasonCount(int reason) { return InterlockedCompareExchange(&g_reasons[reason], 0, 0); }

std::string readAll(FILE* f) {
    std::string out;
    std::rewind(f);
    char buf[512];
    for (size_t n; (n = std::fread(buf, 1, sizeof(buf), f)) > 0;)
        out.append(buf, n);
    return out;
}

// Runs a copy of this executable from a directory without ol_tls_host.dll and returns its exit code.
DWORD exitCodeWithoutHost() {
    wchar_t self[MAX_PATH], tmp[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, self, MAX_PATH);
    if (n == 0 || n == MAX_PATH || !GetTempPathW(MAX_PATH, tmp)) return 0xFFFFFFFFu;
    std::wstring dir = std::wstring(tmp) + L"ol_mapper_nohost_" + std::to_wstring(GetCurrentProcessId());
    std::wstring exe = dir + L"\\ol_mapper_tests.exe";
    DWORD code = 0xFFFFFFFFu;
    if (CreateDirectoryW(dir.c_str(), nullptr) && CopyFileW(self, exe.c_str(), FALSE)) {
        std::wstring cmd = L"\"" + exe + L"\" --map-static-tls-fixture";
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr,
                           dir.c_str(), &si, &pi)) {
            WaitForSingleObject(pi.hProcess, INFINITE);
            GetExitCodeProcess(pi.hProcess, &code);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }
    DeleteFileW(exe.c_str());
    RemoveDirectoryW(dir.c_str());
    return code;
}

#endif // _WIN32

} // namespace

#ifdef _WIN32
int map_static_tls_fixture() {
    auto m = mapSpec(StaticTlsSpec{});
    if (m.mr.image.base) freeMappedImage(m.mr.image, m.img);
    return m.mr.ok ? kExitOk : m.mr.exitCode;
}
#endif

// TV-09: callbacks run after the image pages are protected, and thread attach and detach reach them through the host.
static void tv09_tls_callbacks() {
#ifdef _WIN32
    StaticTlsSpec spec;
    spec.callbacks = {Cb::Count, Cb::Count};
    const LONG attach0 = reasonCount(1);
    auto m = mapSpec(spec);
    MT_CHECK(m.mr.ok);
    if (!m.mr.ok) {
        std::fprintf(stderr, "  map: %s\n", m.mr.diagnostic.c_str());
        if (m.mr.image.base) freeMappedImage(m.mr.image, m.img);
        return;
    }
    MT_CHECK_EQ(reasonCount(1) - attach0, LONG{2});

    MEMORY_BASIC_INFORMATION mbi{};
    MT_CHECK(VirtualQuery(static_cast<uint8_t*>(m.mr.image.base) + kCodeSectionOffset, &mbi, sizeof(mbi)) != 0);
    MT_CHECK_EQ(mbi.Protect, DWORD{PAGE_EXECUTE_READ});

    const LONG thrAttach0 = reasonCount(2), thrDetach0 = reasonCount(3);
    runThread(idleThread, nullptr);
    MT_CHECK(reasonCount(2) - thrAttach0 >= 2);
    MT_CHECK(reasonCount(3) - thrDetach0 >= 2);

    const LONG detach0 = reasonCount(0);
    freeMappedImage(m.mr.image, m.img);
    MT_CHECK_EQ(reasonCount(0) - detach0, LONG{2});
    const LONG thrAttach1 = reasonCount(2), thrDetach1 = reasonCount(3);
    runThread(idleThread, nullptr);
    MT_CHECK_EQ(reasonCount(2), thrAttach1);
    MT_CHECK_EQ(reasonCount(3), thrDetach1);
#else
    MT_SKIP(tv09_tls_callbacks, "Windows-only");
#endif
}

static void tv10_tls_callback_exception() {
#ifdef _WIN32
    StaticTlsSpec spec;
    spec.callbacks = {Cb::FaultOnAttach, Cb::Count};
    const LONG attach0 = reasonCount(1);
    FILE* logFile = std::tmpfile();
    MT_CHECK(logFile != nullptr);
    if (logFile) globalLogger().setOutput(logFile);
    auto m = mapSpec(spec);
    globalLogger().setOutput(stderr);
    MT_CHECK(m.mr.ok);
    MT_CHECK_EQ(reasonCount(1) - attach0, LONG{1});
    if (logFile) {
        MT_CHECK_STR_CONTAINS(readAll(logFile), "TLS callback raised exception");
        std::fclose(logFile);
    }
    const LONG thrAttach0 = reasonCount(2);
    runThread(idleThread, nullptr);
    MT_CHECK(reasonCount(2) - thrAttach0 >= 1);
    if (m.mr.image.base) freeMappedImage(m.mr.image, m.img);
#else
    MT_SKIP(tv10_tls_callback_exception, "Windows-only");
#endif
}

// Pre-existing and new threads both see the image template and zero fill at a 16-aligned block behind the image's index.
static void tv33_static_tls_threads() {
#ifdef _WIN32
    StaticTlsSpec spec;
    Probe early;
    early.go = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    early.read = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    early.hold = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE earlyThread = CreateThread(nullptr, 0, probeThread, &early, 0, nullptr);
    MT_CHECK(early.go != nullptr && earlyThread != nullptr);

    auto m = mapSpec(spec);
    MT_CHECK(m.mr.ok);
    if (m.mr.ok) {
        uint32_t idx;
        std::memcpy(&idx, static_cast<uint8_t*>(m.mr.image.base) + kStlsSection + kStlsIndexOff, sizeof(idx));
        MT_CHECK(idx != 0xFFFFFFFFu);

        Probe self, later;
        self.index = early.index = later.index = idx;
        readOwnBlock(self);
        SetEvent(early.go);
        WaitForSingleObject(early.read, INFINITE);
        runThread(probeThread, &later);
        SetEvent(early.hold);
        WaitForSingleObject(earlyThread, INFINITE);

        checkProbe(self, spec.templateSize, spec.zeroFill);
        checkProbe(early, spec.templateSize, spec.zeroFill);
        checkProbe(later, spec.templateSize, spec.zeroFill);
        MT_CHECK(self.block != early.block && early.block != later.block && self.block != later.block);
    } else {
        std::fprintf(stderr, "  map: %s\n", m.mr.diagnostic.c_str());
        SetEvent(early.go);
        SetEvent(early.hold);
        WaitForSingleObject(earlyThread, INFINITE);
    }
    if (earlyThread) CloseHandle(earlyThread);
    for (HANDLE h : {early.go, early.read, early.hold})
        if (h) CloseHandle(h);
    if (m.mr.image.base) freeMappedImage(m.mr.image, m.img);
#else
    MT_SKIP(tv33_static_tls_threads, "Windows-only");
#endif
}

static void tv34_static_tls_refusals() {
#ifdef _WIN32
    StaticTlsSpec tooBig;
    tooBig.zeroFill = 0x10000;
    auto big = mapSpec(tooBig);
    MT_CHECK(!big.mr.ok);
    MT_CHECK_EQ(big.mr.exitCode, kExitStaticTls);
    MT_CHECK_STR_CONTAINS(big.mr.diagnostic, "capacity");
    if (big.mr.image.base) freeMappedImage(big.mr.image, big.img);

    StaticTlsSpec wide;
    wide.characteristics = kAlign32;
    auto al = mapSpec(wide);
    MT_CHECK(!al.mr.ok);
    MT_CHECK_EQ(al.mr.exitCode, kExitStaticTls);
    MT_CHECK_STR_CONTAINS(al.mr.diagnostic, "alignment");
    if (al.mr.image.base) freeMappedImage(al.mr.image, al.img);

    auto first = mapSpec(StaticTlsSpec{});
    MT_CHECK(first.mr.ok);
    StaticTlsSpec other;
    other.imageBase = 0x0000000570000000ULL;
    auto second = mapSpec(other);
    MT_CHECK(!second.mr.ok);
    MT_CHECK_EQ(second.mr.exitCode, kExitStaticTls);
    MT_CHECK_STR_CONTAINS(second.mr.diagnostic, "already serves");
    if (second.mr.image.base) freeMappedImage(second.mr.image, second.img);
    if (first.mr.image.base) freeMappedImage(first.mr.image, first.img);

    MT_CHECK_EQ(exitCodeWithoutHost(), static_cast<DWORD>(kExitStaticTls));
#else
    MT_SKIP(tv34_static_tls_refusals, "Windows-only");
#endif
}

// Regression: .reloc already rebases the TLS directory VAs, so the delta must not be added twice.
static void tv29_tls_relocated_single_delta() {
    auto b = pe64WithTls(kTlsSection + kIndexOff);
    auto file = b.build();
    ParsedImage img;
    MT_CHECK(parse(file, img));

    auto mapped = mt::mapFlat(file, img);
    const uint64_t actualBase = reinterpret_cast<uint64_t>(mapped.data());
    const int64_t delta = static_cast<int64_t>(actualBase - img.opt.ImageBase);
    MT_CHECK(delta != 0);

    // Seed the callback entry so that exactly one relocation lands it on a host function.
    const uint64_t hostCb = reinterpret_cast<uint64_t>(&recordingCallback);
    const uint64_t seeded = hostCb - static_cast<uint64_t>(delta);
    std::memcpy(mapped.data() + kCallbackSlot, &seeded, sizeof(seeded));

    auto relocs = parseRelocations(mapped.data(), img);
    MT_CHECK(relocs.ok);
    MT_CHECK_EQ(relocs.entries.size(), size_t{5});
    for (const auto& e : relocs.entries)
        applyRelocationInMemory(mapped.data(), e.rva, e.type, delta);

    auto tls = resolveTlsLayout(mapped.data(), img, actualBase);
    MT_CHECK(tls.ok);
    MT_CHECK(tls.present);
    MT_CHECK_EQ(tls.indexRva, kTlsSection + kIndexOff);
    MT_CHECK_EQ(tls.rawDataRva, kTlsSection + kTemplateOff);
    MT_CHECK_EQ(tls.rawDataSize, kTemplateSize);
    MT_CHECK_EQ(tls.sizeOfZeroFill, kZeroFill);
    MT_CHECK_EQ(mapped[tls.rawDataRva], uint8_t{0xA0});
    if (!tls.ok) return;

    const uint32_t idx = 0x2A;
    std::memcpy(mapped.data() + tls.indexRva, &idx, sizeof(idx));
    const uint64_t indexVa = getU64(mapped.data() + kTlsSection + 16);
    MT_CHECK_EQ(*reinterpret_cast<const uint32_t*>(indexVa), idx);

    MT_CHECK_EQ(tls.callbacks.size(), size_t{1});
    if (tls.callbacks.size() != 1) return;
    MT_CHECK_EQ(tls.callbacks[0], hostCb);
    g_cbCalls = 0;
    reinterpret_cast<TlsCallback>(tls.callbacks[0])(mapped.data(), 1, nullptr);
    MT_CHECK_EQ(g_cbCalls, 1);
    MT_CHECK(g_cbBase == mapped.data());
    MT_CHECK_EQ(g_cbReason, uint32_t{1});
}

static void tv30_tls_preferred_base() {
    auto b = pe64WithTls(kTlsSection + kIndexOff);
    auto file = b.build();
    ParsedImage img;
    MT_CHECK(parse(file, img));

    auto mapped = mt::mapFlat(file, img);
    auto tls = resolveTlsLayout(mapped.data(), img, img.opt.ImageBase);
    MT_CHECK(tls.ok);
    MT_CHECK_EQ(tls.indexRva, kTlsSection + kIndexOff);
    MT_CHECK_EQ(tls.rawDataRva, kTlsSection + kTemplateOff);
    MT_CHECK_EQ(tls.callbacks.size(), size_t{1});
    if (tls.callbacks.size() == 1)
        MT_CHECK_EQ(tls.callbacks[0], img.opt.ImageBase + 0x1000);
}

static void tv31_tls_index_outside_image() {
    auto b = pe64WithTls(0x10000);
    auto file = b.build();
    ParsedImage img;
    MT_CHECK(parse(file, img));

    auto mapped = mt::mapFlat(file, img);
    auto tls = resolveTlsLayout(mapped.data(), img, img.opt.ImageBase);
    MT_CHECK(!tls.ok);
    MT_CHECK_STR_CONTAINS(tls.diagnostic, "index slot");
}

static void tv35_tls_alignment_and_fit() {
    auto b = pe64WithTls(kTlsSection + kIndexOff);
    auto file = b.build();
    ParsedImage img;
    MT_CHECK(parse(file, img));
    auto mapped = mt::mapFlat(file, img);

    const uint32_t align32 = 0x00600000u;
    std::memcpy(mapped.data() + kTlsSection + 36, &align32, sizeof(align32));
    auto tls = resolveTlsLayout(mapped.data(), img, img.opt.ImageBase);
    MT_CHECK(tls.ok);
    MT_CHECK_EQ(tls.alignment, uint32_t{32});
    MT_CHECK_EQ(tls.callbacksRva, kCallbackSlot);
    MT_CHECK_STR_CONTAINS(checkStaticTlsFit(tls, 0x10000, 16), "alignment");
    MT_CHECK(checkStaticTlsFit(tls, 0x10000, 32).empty());
    MT_CHECK_STR_CONTAINS(checkStaticTlsFit(tls, kTemplateSize + kZeroFill - 1, 32), "capacity");
    MT_CHECK(checkStaticTlsFit(tls, kTemplateSize + kZeroFill, 32).empty());

    const uint32_t badCode = 0x00F00000u;
    std::memcpy(mapped.data() + kTlsSection + 36, &badCode, sizeof(badCode));
    auto bad = resolveTlsLayout(mapped.data(), img, img.opt.ImageBase);
    MT_CHECK(!bad.ok);
    MT_CHECK_STR_CONTAINS(bad.diagnostic, "alignment");
}

// The host template starts with the image's non-zero template bytes and is zero everywhere behind them, stale contents included.
static void tv36_static_tls_template_composition() {
    auto b = pe64WithTls(kTlsSection + kIndexOff);
    auto file = b.build();
    ParsedImage img;
    MT_CHECK(parse(file, img));
    auto mapped = mt::mapFlat(file, img);
    auto tls = resolveTlsLayout(mapped.data(), img, img.opt.ImageBase);
    MT_CHECK(tls.ok);
    if (!tls.ok) return;

    constexpr uint32_t kCapacity = 0x40;
    std::vector<uint8_t> host(kCapacity, 0xFF);
    composeStaticTlsTemplate(mapped.data(), tls, host.data(), kCapacity);

    bool tmplOk = true, zeroOk = true;
    for (uint32_t i = 0; i < kTemplateSize; ++i)
        tmplOk = tmplOk && host[i] == static_cast<uint8_t>(0xA0 + i);
    for (uint32_t i = kTemplateSize; i < kCapacity; ++i)
        zeroOk = zeroOk && host[i] == 0;
    MT_CHECK(tmplOk);
    MT_CHECK(zeroOk);
}

static void tv32_no_tls_directory() {
    auto file = mt::minimalPe64().build();
    ParsedImage img;
    MT_CHECK(parse(file, img));

    auto mapped = mt::mapFlat(file, img);
    auto tls = resolveTlsLayout(mapped.data(), img, img.opt.ImageBase);
    MT_CHECK(tls.ok);
    MT_CHECK(!tls.present);
}

void run_tls_tests() {
    std::printf("TLS Tests:\n");
    MT_RUN(tv09_tls_callbacks);
    MT_RUN(tv10_tls_callback_exception);
    MT_RUN(tv29_tls_relocated_single_delta);
    MT_RUN(tv30_tls_preferred_base);
    MT_RUN(tv31_tls_index_outside_image);
    MT_RUN(tv32_no_tls_directory);
    MT_RUN(tv33_static_tls_threads);
    MT_RUN(tv34_static_tls_refusals);
    MT_RUN(tv35_tls_alignment_and_fit);
    MT_RUN(tv36_static_tls_template_composition);
}
