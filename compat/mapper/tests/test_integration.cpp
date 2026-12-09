/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "test_harness.h"
#include "pe_fixture.h"
#include "ol_mapper/pe_validate.h"
#include "ol_mapper/mapper.h"
#include "ol_mapper/handoff.h"

using namespace ol::mapper;

static void tv26_attach_failure() {
#ifdef _WIN32
    MT_SKIP(tv26_attach_failure, "requires mock core DLL");
#else
    MT_SKIP(tv26_attach_failure, "Windows-only");
#endif
}

static void test_handoff_profile_registration() {
    static ImportRedirect redirects[] = {
        {"TestRedirect.dll", "MockRedirect.dll"},
        {nullptr, nullptr}
    };

    static HandoffProfile testProfile{
        "test_profile",
        "test.image.key",
        redirects,
        nullptr,
        nullptr,
        nullptr
    };

    registerProfile(&testProfile);
    MT_CHECK(findProfile("test_profile") == &testProfile);
    MT_CHECK(findProfile("nonexistent") == nullptr);
}

static void test_valid_pe_roundtrip() {
    auto b = mt::minimalPe64();
    auto data = b.build();

    ParsedImage img;
    auto vr = validatePe64(data.data(), data.size(), img);
    MT_CHECK(vr.ok);
    MT_CHECK_EQ(img.opt.Magic, kPe64Magic);
    MT_CHECK_EQ(img.coff.Machine, kMachineAmd64);
    MT_CHECK(img.numSections >= 1);
}

void run_integration_tests() {
    std::printf("Integration Tests:\n");
    MT_RUN(test_handoff_profile_registration);
    MT_RUN(test_valid_pe_roundtrip);
    MT_RUN(tv26_attach_failure);
}
