/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "test_harness.h"
#include "pe_fixture.h"
#include "ol_mapper/pe_validate.h"
#include "ol_mapper/mapper.h"
#include "ol_mapper/relocations.h"
#include "ol_mapper/tls.h"
#include <cstring>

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

} // namespace

static void tv09_tls_callbacks() {
#ifdef _WIN32
    MT_SKIP(tv09_tls_callbacks, "requires dynamic TLS fixture");
#else
    MT_SKIP(tv09_tls_callbacks, "Windows-only");
#endif
}

static void tv10_tls_callback_exception() {
#ifdef _WIN32
    MT_SKIP(tv10_tls_callback_exception, "requires dynamic TLS fixture");
#else
    MT_SKIP(tv10_tls_callback_exception, "Windows-only");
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
}
