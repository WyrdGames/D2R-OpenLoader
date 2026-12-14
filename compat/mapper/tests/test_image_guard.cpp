/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "test_harness.h"
#include "pe_fixture.h"
#include "ol_mapper/pe_validate.h"
#include "ol_mapper/image_guard.h"
#include "ol_mapper/sha256.h"
#include "ol_mapper/utf8_path.h"

#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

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

namespace {

struct ManifestDir {
    fs::path root;
    ManifestDir() {
        root = fs::temp_directory_path() / pathFromUtf8("ol_ig Diablo II Resurrected (\xE3\x83\x86\xE3\x82\xB9\xE3\x83\x88) caf\xC3\xA9");
        fs::remove_all(root);
        fs::create_directories(root / "manifest");
    }
    ~ManifestDir() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    void write(const fs::path& rel, const std::string& text) const {
        std::ofstream(root / rel, std::ios::binary) << text;
    }
};

const char* kHash = "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";

} // namespace

// A manifest file, or a folder of section files, at a path with spaces and non-ASCII characters parses; a missing
// path is reported with that exact path.
static void test_manifest_unicode_path() {
    ManifestDir d;
    d.write("manifest/image.toml", std::string("[image]\nkey = \"demo_image\"\nsha256 = \"") + kHash + "\"\n");
    d.write("manifest/build.toml", "[build]\ntime_date_stamp = 7\nsize_of_image = 4096\n");
    d.write("single file.toml", "[image]\nkey = \"single\"\n");

    std::string err;
    auto merged = parseManifest(pathToUtf8(d.root / "manifest"), err);
    MT_CHECK(err.empty());
    MT_CHECK_EQ(merged.imageKey, std::string("demo_image"));
    MT_CHECK_EQ(merged.sha256, std::string(kHash));
    MT_CHECK(merged.hasTimeDateStamp);
    MT_CHECK_EQ(merged.timeDateStamp, 7u);
    MT_CHECK_EQ(merged.sizeOfImage, 4096u);

    err.clear();
    auto single = parseManifest(pathToUtf8(d.root / "single file.toml"), err);
    MT_CHECK(err.empty());
    MT_CHECK_EQ(single.imageKey, std::string("single"));

    err.clear();
    const std::string missing = pathToUtf8(d.root / "no such manifest");
    parseManifest(missing, err);
    MT_CHECK_STR_CONTAINS(err, "no manifest file or folder at");
    MT_CHECK_STR_CONTAINS(err, missing.c_str());

    err.clear();
    d.write("broken.toml", "[image\n");
    parseManifest(pathToUtf8(d.root / "broken.toml"), err);
    MT_CHECK(!err.empty());
}

// Without a handoff profile the manifest's image name is adopted only when the manifest pins the image hash, and
// the hash is then still checked; a profile's name always wins.
static void test_host_image_key() {
    auto data = mt::minimalPe64().build();
    ParsedImage img;
    MT_CHECK(validatePe64(data.data(), data.size(), img).ok);

    HandoffProfile profile{"p", "profile_image", nullptr, nullptr, nullptr, nullptr};
    ManifestData pinned;
    pinned.imageKey = "manifest_image";
    pinned.sha256 = sha256Hex(data.data(), data.size());

    MT_CHECK_EQ(hostImageKey(pinned, &profile), std::string("profile_image"));
    MT_CHECK_EQ(hostImageKey(pinned, nullptr), std::string("manifest_image"));
    MT_CHECK(validateImageGuard(data.data(), data.size(), img, pinned, hostImageKey(pinned, nullptr)).ok);
    auto withProfile = validateImageGuard(data.data(), data.size(), img, pinned, hostImageKey(pinned, &profile));
    MT_CHECK_EQ(withProfile.exitCode, 13);

    ManifestData wrongHash = pinned;
    wrongHash.sha256 = std::string(64, '0');
    auto bad = validateImageGuard(data.data(), data.size(), img, wrongHash, hostImageKey(wrongHash, nullptr));
    MT_CHECK(!bad.ok);
    MT_CHECK_EQ(bad.exitCode, 10);

    ManifestData unpinned;
    unpinned.imageKey = "manifest_image";
    MT_CHECK_EQ(hostImageKey(unpinned, nullptr), std::string());
    auto refused = validateImageGuard(data.data(), data.size(), img, unpinned, hostImageKey(unpinned, nullptr));
    MT_CHECK(!refused.ok);
    MT_CHECK_EQ(refused.exitCode, 13);
    MT_CHECK_STR_CONTAINS(refused.diagnostic, "does not pin [image] sha256");
}

void run_image_guard_tests() {
    std::printf("Image Guard Tests:\n");
    MT_RUN(test_sha256_known_vector);
    MT_RUN(test_image_guard_pass);
    MT_RUN(tv17_sha256_mismatch);
    MT_RUN(tv18_build_identity_mismatch);
    MT_RUN(tv19_key_mismatch);
    MT_RUN(test_manifest_unicode_path);
    MT_RUN(test_host_image_key);
}
