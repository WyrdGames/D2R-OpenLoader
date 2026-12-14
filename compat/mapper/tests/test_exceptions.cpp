/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "test_harness.h"
#include "pe_fixture.h"
#include "ol_mapper/pe_validate.h"
#include "ol_mapper/mapper.h"
#include <cstring>

using namespace ol::mapper;

static void tv08_exception_directory() {
#ifdef _WIN32
    mt::Pe64Builder b;

    std::vector<uint8_t> textData(0x100, 0xCC);
    textData[0] = 0xC3;
    b.addSection(".text", kScnMemExecute | kScnMemRead, textData);

    uint32_t pdataRva = 0x2000;
    RuntimeFunction rf;
    rf.BeginAddress = 0x1000;
    rf.EndAddress   = 0x1010;
    rf.UnwindInfoAddress = 0;

    std::vector<uint8_t> pdataData(sizeof(rf), 0);
    std::memcpy(pdataData.data(), &rf, sizeof(rf));
    b.addSection(".pdata", kScnMemRead, pdataData);
    b.setDataDir(kDirEntryException, pdataRva, sizeof(rf));

    auto data = b.build();
    ParsedImage img;
    auto vr = validatePe64(data.data(), data.size(), img);
    MT_CHECK(vr.ok);

    auto fx = mt::mapFixture(data, img, nullptr);
    auto& mr = fx.mr;
    MT_CHECK(mr.ok);
    MT_CHECK(mr.image.functionTableAdded);

    freeMappedImage(mr.image, img);
#else
    MT_SKIP(tv08_exception_directory, "Windows-only");
#endif
}

void run_exception_tests() {
    std::printf("Exception Tests:\n");
    MT_RUN(tv08_exception_directory);
}
