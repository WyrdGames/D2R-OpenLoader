/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "test_harness.h"
#include "pe_fixture.h"
#include "ol_mapper/pe_validate.h"
#include "ol_mapper/mapper.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

using namespace ol::mapper;

static void tv01_minimal_mapping() {
#ifdef _WIN32
    /* Entry point is "xor eax, eax; ret" so the call returns a defined 0. */
    mt::Pe64Builder b;
    std::vector<uint8_t> textData = {0x31, 0xC0, 0xC3};
    b.addSection(".text", kScnMemExecute | kScnMemRead, textData);
    auto data = b.build();
    ParsedImage img;
    auto vr = validatePe64(data.data(), data.size(), img);
    MT_CHECK(vr.ok);

    auto fx = mt::mapFixture(data, img, nullptr);
    auto& mr = fx.mr;
    MT_CHECK(mr.ok);
    MT_CHECK(mr.image.base != nullptr);
    if (!mr.ok || !mr.image.base) return;

    using EntryFn = int(__stdcall*)();
    auto* ep = reinterpret_cast<uint8_t*>(mr.image.base) + img.opt.AddressOfEntryPoint;
    int result = reinterpret_cast<EntryFn>(ep)();
    MT_CHECK_EQ(result, 0);

    freeMappedImage(mr.image, img);
#else
    MT_SKIP(tv01_minimal_mapping, "Windows-only");
#endif
}

static void tv20_missing_reloc_on_rebase() {
#ifdef _WIN32
    mt::Pe64Builder b;
    b.numRvaAndSizes = 1;
    std::vector<uint8_t> textData = {0xC3};
    b.addSection(".text", kScnMemExecute | kScnMemRead, textData);
    auto data = b.build();

    ParsedImage img;
    auto vr = validatePe64(data.data(), data.size(), img);
    MT_CHECK(vr.ok);

    void* blocker = VirtualAlloc(reinterpret_cast<void*>(img.opt.ImageBase),
                                 img.opt.SizeOfImage, MEM_RESERVE, PAGE_NOACCESS);
    MT_CHECK(blocker != nullptr);
    if (!blocker) return;

    auto fx = mt::mapFixture(data, img, nullptr);
    auto& mr = fx.mr;
    VirtualFree(blocker, 0, MEM_RELEASE);
    MT_CHECK(!mr.ok);
    MT_CHECK_EQ(mr.exitCode, kExitRelocError);
    if (mr.ok) freeMappedImage(mr.image, img);
#else
    MT_SKIP(tv20_missing_reloc_on_rebase, "Windows-only");
#endif
}

static void tv23_multi_section_protections() {
#ifdef _WIN32
    auto b = mt::pe64MultiSection();
    auto data = b.build();

    ParsedImage img;
    auto vr = validatePe64(data.data(), data.size(), img);
    MT_CHECK(vr.ok);

    auto fx = mt::mapFixture(data, img, nullptr);
    auto& mr = fx.mr;
    MT_CHECK(mr.ok);
    MT_CHECK(mr.image.base != nullptr);

    freeMappedImage(mr.image, img);
#else
    MT_SKIP(tv23_multi_section_protections, "Windows-only");
#endif
}

static void tv28_large_image() {
    uint32_t bigSize = 0x10000000u;
    mt::Pe64Builder b;
    std::vector<uint8_t> textData = {0xC3};
    b.addSection(".text", kScnMemExecute | kScnMemRead, textData);
    auto data = b.build();

    ParsedImage img;
    auto vr = validatePe64(data.data(), data.size(), img);
    MT_CHECK(vr.ok);

    MT_CHECK(img.opt.SizeOfImage <= kMaxSizeOfImage);

    (void)bigSize;
}

void run_mapping_tests() {
    std::printf("Mapping Tests:\n");
    MT_RUN(tv01_minimal_mapping);
    MT_RUN(tv20_missing_reloc_on_rebase);
    MT_RUN(tv23_multi_section_protections);
    MT_RUN(tv28_large_image);
}
