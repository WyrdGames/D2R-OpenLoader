/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "test_harness.h"
#include "pe_fixture.h"
#include "ol_mapper/pe_validate.h"
#include "ol_mapper/image_guard.h"
#include "ol_mapper/sha256.h"

using namespace ol::mapper;

static void tv17_sha256_mismatch() {
    auto data = mt::minimalPe64().build();
    ParsedImage img;
    auto vr = validatePe64(data.data(), data.size(), img);
    MT_CHECK(vr.ok);

    ManifestData manifest;
    manifest.imageKey = "test";
    manifest.sha256 = "0000000000000000000000000000000000000000000000000000000000000000";

    auto igr = validateImageGuard(data.data(), data.size(), img, manifest, "test");
    MT_CHECK(!igr.ok);
    MT_CHECK_EQ(igr.exitCode, 10);
    MT_CHECK_STR_CONTAINS(igr.diagnostic, "image hash mismatch");
}

static void tv18_build_identity_mismatch() {
    auto data = mt::minimalPe64().build();
    ParsedImage img;
    auto vr = validatePe64(data.data(), data.size(), img);
    MT_CHECK(vr.ok);

    std::string hash = sha256Hex(data.data(), data.size());

    ManifestData manifest;
    manifest.imageKey = "test";
    manifest.sha256 = hash;
    manifest.hasTimeDateStamp = true;
    manifest.timeDateStamp = img.coff.TimeDateStamp + 1;

    auto igr = validateImageGuard(data.data(), data.size(), img, manifest, "test");
    MT_CHECK(!igr.ok);
    MT_CHECK_EQ(igr.exitCode, 11);
}

static void tv19_key_mismatch() {
    auto data = mt::minimalPe64().build();
    ParsedImage img;
    auto vr = validatePe64(data.data(), data.size(), img);
    MT_CHECK(vr.ok);

    ManifestData manifest;
    manifest.imageKey = "wrong_key";

    auto igr = validateImageGuard(data.data(), data.size(), img, manifest, "correct_key");
    MT_CHECK(!igr.ok);
    MT_CHECK_EQ(igr.exitCode, 13);
}

static void test_sha256_known_vector() {
    std::string empty_hash = sha256Hex(nullptr, 0);
    MT_CHECK_EQ(empty_hash, std::string("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));

    const char* abc = "abc";
    std::string abc_hash = sha256Hex(abc, 3);
    MT_CHECK_EQ(abc_hash, std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
}

static void test_image_guard_pass() {
    auto data = mt::minimalPe64().build();
    ParsedImage img;
    auto vr = validatePe64(data.data(), data.size(), img);
    MT_CHECK(vr.ok);

    std::string hash = sha256Hex(data.data(), data.size());

    ManifestData manifest;
    manifest.imageKey = "test";
    manifest.sha256 = hash;
    manifest.hasTimeDateStamp = true;
    manifest.timeDateStamp = img.coff.TimeDateStamp;
    manifest.hasSizeOfImage = true;
    manifest.sizeOfImage = img.opt.SizeOfImage;

    auto igr = validateImageGuard(data.data(), data.size(), img, manifest, "test");
    MT_CHECK(igr.ok);
}

void run_image_guard_tests() {
    std::printf("Image Guard Tests:\n");
    MT_RUN(test_sha256_known_vector);
    MT_RUN(test_image_guard_pass);
    MT_RUN(tv17_sha256_mismatch);
    MT_RUN(tv18_build_identity_mismatch);
    MT_RUN(tv19_key_mismatch);
}
