/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "test_harness.h"
#include "pe_fixture.h"
#include "ol_mapper/pe_validate.h"
#include "ol_mapper/image_guard.h"
#include "ol_mapper/sha256.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <vector>

using namespace ol::mapper;
namespace fs = std::filesystem;

namespace {

struct TempDir {
    fs::path path;

    TempDir() {
        static int serial = 0;
        const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::temp_directory_path() / ("ol_guard_" + std::to_string(tick) + "_" + std::to_string(serial++));
        fs::create_directory(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    void write(const char* name, const std::string& text) const {
        std::ofstream out(path / name, std::ios::binary | std::ios::trunc);
        out << text;
    }
};

// A pinned fixture image and the identity header every section of its manifest carries.
struct Pinned {
    std::vector<uint8_t> data = mt::minimalPe64().build();
    ParsedImage img;
    std::string hash = sha256Hex(data.data(), data.size());

    Pinned() { MT_CHECK(validatePe64(data.data(), data.size(), img).ok); }

    std::string header() const {
        return "schema_version = 2\n"
               "[image]\n"
               "key = \"test\"\n"
               "sha256 = \"" + hash + "\"\n"
               "[build]\n"
               "time_date_stamp = " + std::to_string(img.coff.TimeDateStamp) + "\n"
               "size_of_image = " + std::to_string(img.opt.SizeOfImage) + "\n";
    }
};

std::string entry(const char* name) {
    return std::string("\n[[entry]]\nname = \"") + name + "\"\n";
}

std::string replaced(std::string text, const std::string& from, const std::string& to) {
    const size_t at = text.find(from);
    MT_CHECK(at != std::string::npos);
    if (at != std::string::npos) text.replace(at, from.size(), to);
    return text;
}

// True when the manifest at `path` lets the fixture image through, as --dry-run does.
bool accepts(const Pinned& p, const fs::path& path) {
    std::string err;
    const ManifestData manifest = parseManifest(path.string(), err);
    return err.empty() && validateImageGuard(p.data.data(), p.data.size(), p.img, manifest, "test").ok;
}

std::string parseError(const fs::path& path) {
    std::string err;
    parseManifest(path.string(), err);
    return err;
}

} // namespace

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

static void manifest_identical_sections_pass() {
    const Pinned p;
    const TempDir dir;
    dir.write("a.toml", p.header() + entry("one"));
    dir.write("b.toml", p.header() + entry("two"));
    dir.write("notes.txt", "ignored");
    MT_CHECK_EQ(parseError(dir.path), std::string());
    MT_CHECK(accepts(p, dir.path));
    MT_CHECK(accepts(p, dir.path / "a.toml"));
}

// Both positions are tampered in turn, so no file order can hide the difference.
static void manifest_tampered_identity_refused() {
    const Pinned p;
    const std::string wrongDigit = p.hash.substr(0, 63) + (p.hash.back() == '0' ? "1" : "0");
    const struct {
        std::string from;
        std::string to;
        const char* expect;
    } cases[] = {
        {p.hash, wrongDigit, "disagree on [image] sha256"},
        {"\"test\"", "\"tesu\"", "disagree on [image] key"},
        {"size_of_image = " + std::to_string(p.img.opt.SizeOfImage),
         "size_of_image = " + std::to_string(p.img.opt.SizeOfImage + 1), "disagree on [build]"},
    };
    for (const auto& c : cases) {
        for (const char* victim : {"a.toml", "b.toml"}) {
            const TempDir dir;
            dir.write("a.toml", p.header());
            dir.write("b.toml", p.header());
            dir.write(victim, replaced(p.header(), c.from, c.to));
            MT_CHECK_STR_CONTAINS(parseError(dir.path), c.expect);
            MT_CHECK(!accepts(p, dir.path));
        }
    }
}

static void manifest_any_header_bit_flip_refused() {
    const Pinned p;
    const std::string good = p.header();
    int survivors = 0;
    for (const char* victim : {"a.toml", "b.toml"}) {
        const TempDir dir;
        dir.write("a.toml", good);
        dir.write("b.toml", good);
        for (size_t i = 0; i < good.size(); ++i) {
            for (int bit = 0; bit < 8; ++bit) {
                std::string bad = good;
                bad[i] = static_cast<char>(static_cast<unsigned char>(bad[i]) ^ (1u << bit));
                dir.write(victim, bad);
                if (accepts(p, dir.path)) {
                    ++survivors;
                    std::fprintf(stderr, "  survivor %s offset %zu bit %d\n", victim, i, bit);
                }
            }
        }
    }
    MT_CHECK_EQ(survivors, 0);
}

static void manifest_malformed_refused() {
    const Pinned p;
    const std::string good = p.header();
    std::string upper = p.hash;
    for (char& ch : upper)
        if (ch >= 'a' && ch <= 'f') ch = static_cast<char>(ch - 'a' + 'A');
    const std::string pin = "\"" + p.hash + "\"";
    const std::string stamp = "time_date_stamp = " + std::to_string(p.img.coff.TimeDateStamp);
    const struct {
        std::string text;
        const char* expect;
    } cases[] = {
        {replaced(good, p.hash, upper), "64 lowercase hex"},
        {replaced(good, p.hash, p.hash.substr(1)), "64 lowercase hex"},
        {replaced(good, pin, "\"\""), "64 lowercase hex"},
        {replaced(good, pin, "5"), "64 lowercase hex"},
        {replaced(good, "sha256 =", "sha257 ="), "unknown [image] key"},
        {replaced(good, "[image]", "[imagf]"), "unknown top-level key"},
        {replaced(good, "[build]", "[buile]"), "unknown top-level key"},
        {replaced(good, "schema_version = 2", "schema_version = 3"), "schema_version must be 2"},
        {replaced(good, "\"test\"", "\"\""), "[image] key"},
        {"schema_version = 2\n", "[image] table"},
        {replaced(good, stamp, "time_date_stamp = -1"), "[build] needs"},
        {replaced(good, stamp, "time_date_stamp = 4294967296"), "[build] needs"},
        {replaced(good, stamp + "\n", ""), "[build] needs"},
        {good + "extra = 1\n", "[build] needs"},
        {replaced(good, "[image]", "entry = 1\n[image]"), "array of tables"},
        {good + "\n[[entry]]\nside = \"fakegame\"\n", "string name"},
        {good + entry("one") + entry("one"), "duplicate entry name"},
    };
    for (const auto& c : cases) {
        const TempDir dir;
        dir.write("a.toml", c.text);
        MT_CHECK_STR_CONTAINS(parseError(dir.path), c.expect);
        MT_CHECK_STR_CONTAINS(parseError(dir.path / "a.toml"), c.expect);
    }
}

static void manifest_directory_refusals() {
    const Pinned p;
    const TempDir empty;
    empty.write("notes.txt", "not a section");
    MT_CHECK_STR_CONTAINS(parseError(empty.path), "no *.toml section files");

    const TempDir shared;
    shared.write("a.toml", p.header() + entry("one"));
    shared.write("b.toml", p.header() + entry("one"));
    MT_CHECK_STR_CONTAINS(parseError(shared.path), "duplicate entry name");

    const TempDir nested;
    nested.write("a.toml", p.header());
    fs::create_directory(nested.path / "b.toml");
    MT_CHECK_STR_CONTAINS(parseError(nested.path), "not a regular file");

    MT_CHECK(!parseError(empty.path / "missing.toml").empty());
}

static void image_one_byte_tamper_refused() {
    const Pinned p;
    const TempDir dir;
    dir.write("a.toml", p.header());
    MT_CHECK(accepts(p, dir.path));
    std::string err;
    const ManifestData manifest = parseManifest(dir.path.string(), err);

    const size_t body = p.img.sections[0].PointerToRawData;
    const size_t stampAt = static_cast<size_t>(p.img.dos.e_lfanew) + 8;
    for (const size_t at : {body, stampAt}) {
        std::vector<uint8_t> bad = p.data;
        bad[at] ^= 0x01;
        ParsedImage img;
        MT_CHECK(validatePe64(bad.data(), bad.size(), img).ok);
        const auto result = validateImageGuard(bad.data(), bad.size(), img, manifest, "test");
        MT_CHECK(!result.ok);
        MT_CHECK_EQ(result.exitCode, 10);
    }

    int survivors = 0;
    for (size_t i = 0; i < p.data.size(); ++i) {
        std::vector<uint8_t> bad = p.data;
        bad[i] ^= 0x01;
        ParsedImage img;
        if (validatePe64(bad.data(), bad.size(), img).ok &&
            validateImageGuard(bad.data(), bad.size(), img, manifest, "test").ok)
            ++survivors;
    }
    MT_CHECK_EQ(survivors, 0);
}

void run_image_guard_tests() {
    std::printf("Image Guard Tests:\n");
    MT_RUN(test_sha256_known_vector);
    MT_RUN(test_image_guard_pass);
    MT_RUN(tv17_sha256_mismatch);
    MT_RUN(tv18_build_identity_mismatch);
    MT_RUN(tv19_key_mismatch);
    MT_RUN(manifest_identical_sections_pass);
    MT_RUN(manifest_tampered_identity_refused);
    MT_RUN(manifest_any_header_bit_flip_refused);
    MT_RUN(manifest_malformed_refused);
    MT_RUN(manifest_directory_refusals);
    MT_RUN(image_one_byte_tamper_refused);
}
