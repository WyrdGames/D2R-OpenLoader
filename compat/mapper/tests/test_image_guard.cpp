/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "test_harness.h"
#include "pe_fixture.h"
#include "ol_mapper/pe_validate.h"
#include "ol_mapper/image_guard.h"
#include "ol_mapper/mapper.h"
#include "ol_mapper/sha256.h"
#include "ol_mapper/utf8_path.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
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
    d.write("manifest/image.toml",
            std::string("schema_version = 2\n[image]\nkey = \"demo_image\"\nsha256 = \"") + kHash + "\"\n");
    d.write("manifest/build.toml",
            "schema_version = 2\n[image]\nkey = \"demo_image\"\n[build]\ntime_date_stamp = 7\nsize_of_image = 4096\n");
    d.write("single file.toml", "schema_version = 2\n[image]\nkey = \"single\"\n");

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

namespace {

struct FixtureImage {
    std::vector<uint8_t> data;
    ParsedImage img;
    std::string hash;
    std::string key;

    explicit FixtureImage(uint32_t stamp) {
        auto builder = mt::minimalPe64();
        builder.timeDateStamp = stamp;
        data = builder.build();
        MT_CHECK(validatePe64(data.data(), data.size(), img).ok);
        hash = sha256Hex(data.data(), data.size());
        key = deriveLocalImageKey(img);
    }
};

std::string readTextFile(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

void writeTextFile(const fs::path& p, const std::string& text) {
    std::error_code ec;
    if (!p.parent_path().empty()) fs::create_directories(p.parent_path(), ec);
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

size_t countTempFiles(const fs::path& dir) {
    size_t count = 0;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (pathToUtf8(it->path().filename()).find(".tmp.") != std::string::npos) ++count;
    }
    return count;
}

} // namespace

static void test_parse_manifest_entry_count_and_autogen_marker() {
    const FixtureImage fx(0x12345678u);
    MT_CHECK_EQ(fx.key, std::string("local-12345678-00002000"));

    const std::string formatted = formatAutoGeneratedManifest(fx.img, fx.hash);
    MT_CHECK(formatted.rfind(std::string(kAutoGeneratedManifestMarker) + "\n", 0) == 0);
    MT_CHECK_STR_CONTAINS(formatted, "schema_version = 2\n");
    MT_CHECK_STR_CONTAINS(formatted, ("key = \"" + fx.key + "\"").c_str());
    MT_CHECK_STR_CONTAINS(formatted, ("sha256 = \"" + fx.hash + "\"").c_str());
    MT_CHECK(formatted.find("[[entry]]") == std::string::npos);

    const TempDir multi;
    multi.write("a.toml", formatted + entry("site_a"));
    multi.write("b.toml", formatted + entry("site_b") + entry("site_c"));
    std::string err;
    const ManifestData multiMd = parseManifest(pathToUtf8(multi.path), err);
    MT_CHECK(err.empty());
    MT_CHECK_EQ(multiMd.entryCount, static_cast<size_t>(3));
    MT_CHECK(!multiMd.autoGenerated);

    const TempDir singleAuto;
    singleAuto.write("image.toml", formatted);
    const ManifestData dirAuto = parseManifest(pathToUtf8(singleAuto.path), err);
    MT_CHECK(err.empty());
    MT_CHECK_EQ(dirAuto.entryCount, static_cast<size_t>(0));
    MT_CHECK(dirAuto.autoGenerated);
    const ManifestData fileAuto = parseManifest(pathToUtf8(singleAuto.path / "image.toml"), err);
    MT_CHECK(err.empty());
    MT_CHECK_EQ(fileAuto.entryCount, static_cast<size_t>(0));
    MT_CHECK(fileAuto.autoGenerated);

    const TempDir bomCrlf;
    std::string crlfText;
    crlfText.reserve(formatted.size() + 16);
    crlfText += "\xEF\xBB\xBF";
    for (char ch : formatted) {
        if (ch == '\n') crlfText += "\r\n";
        else crlfText += ch;
    }
    bomCrlf.write("image.toml", crlfText);
    const ManifestData bomMd = parseManifest(pathToUtf8(bomCrlf.path), err);
    MT_CHECK(err.empty());
    MT_CHECK(bomMd.autoGenerated);

    const TempDir wrongName;
    wrongName.write("other.toml", formatted);
    const ManifestData wrongNameMd = parseManifest(pathToUtf8(wrongName.path), err);
    MT_CHECK(err.empty());
    MT_CHECK(!wrongNameMd.autoGenerated);
    const ManifestData wrongNameFile = parseManifest(pathToUtf8(wrongName.path / "other.toml"), err);
    MT_CHECK(err.empty());
    MT_CHECK(!wrongNameFile.autoGenerated);

    const TempDir twoFiles;
    twoFiles.write("image.toml", formatted);
    twoFiles.write("extra.toml", formatted);
    const ManifestData twoFilesMd = parseManifest(pathToUtf8(twoFiles.path), err);
    MT_CHECK(err.empty());
    MT_CHECK(!twoFilesMd.autoGenerated);

    const TempDir withEntry;
    withEntry.write("image.toml", formatted + entry("pinned_one"));
    const ManifestData withEntryMd = parseManifest(pathToUtf8(withEntry.path), err);
    MT_CHECK(err.empty());
    MT_CHECK_EQ(withEntryMd.entryCount, static_cast<size_t>(1));
    MT_CHECK(!withEntryMd.autoGenerated);

    const TempDir alteredMarker;
    alteredMarker.write("image.toml", replaced(formatted, kAutoGeneratedManifestMarker,
                                               std::string(kAutoGeneratedManifestMarker) + " modified"));
    const ManifestData alteredMd = parseManifest(pathToUtf8(alteredMarker.path), err);
    MT_CHECK(err.empty());
    MT_CHECK(!alteredMd.autoGenerated);

    const TempDir bucketRoot;
    const std::string p1 = pathToUtf8(bucketRoot.path / "sub" / ".." / "host_app.exe");
    const std::string p2 = pathToUtf8(bucketRoot.path / "host_app.exe");
    const std::string b1 = manifestCacheBucket(p1);
    const std::string b2 = manifestCacheBucket(p2);
    MT_CHECK_EQ(b1.size(), static_cast<size_t>(16));
    MT_CHECK_EQ(b1, b2);
    MT_CHECK(b1.find_first_not_of("0123456789abcdef") == std::string::npos);
#ifdef _WIN32
    std::string upperSlash = p2;
    for (char& ch : upperSlash) {
        if (ch == '\\') ch = '/';
        else if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
    }
    MT_CHECK_EQ(manifestCacheBucket(upperSlash), b2);
#endif

    const std::string userCache = defaultUserManifestCacheDir();
    if (!userCache.empty()) {
        MT_CHECK_STR_CONTAINS(userCache, "manifest");
    }

    std::string atomicErr;
    MT_CHECK(!writeIdentityManifestAtomic("", fx.img, fx.hash, atomicErr));
    MT_CHECK(!atomicErr.empty());
}

static void test_first_run_auto_generation_and_reuse() {
    const FixtureImage fx(0x11223344u);
    const TempDir root;
    const fs::path imageDir = root.path / "app";
    const fs::path imageFile = imageDir / "host_app.exe";
    const fs::path launcherDir = root.path / "launcher";
    const fs::path userCache = root.path / "user_cache";
    fs::create_directories(imageDir);
    fs::create_directories(launcherDir);
    fs::create_directories(userCache);

    ManifestResolveOptions opts;
    opts.imagePathUtf8 = pathToUtf8(imageFile);
    opts.launcherDirUtf8 = pathToUtf8(launcherDir);
    opts.userCacheBaseUtf8 = pathToUtf8(userCache);

    const std::string bucket = manifestCacheBucket(opts.imagePathUtf8);
    const fs::path expectedDir = launcherDir / "cache" / "manifest" / bucket;

    const ResolvedManifest first = resolveAndValidateManifest(fx.data.data(), fx.data.size(), fx.img, opts);
    MT_CHECK(first.ok);
    MT_CHECK_EQ(first.exitCode, kExitOk);
    MT_CHECK(!first.isImageMismatch);
    MT_CHECK(first.generated);
    MT_CHECK(!first.regenerated);
    MT_CHECK(first.manifest.autoGenerated);
    MT_CHECK_EQ(first.manifest.entryCount, static_cast<size_t>(0));
    MT_CHECK_EQ(first.manifest.imageKey, fx.key);
    MT_CHECK_EQ(first.manifest.sha256, fx.hash);
    MT_CHECK_EQ(first.manifestPath, pathToUtf8(expectedDir));
    MT_CHECK(!fs::exists(imageDir / "manifest"));
    MT_CHECK(fs::is_regular_file(expectedDir / "image.toml"));
    MT_CHECK_EQ(countTempFiles(expectedDir), static_cast<size_t>(0));

    const std::string raw = readTextFile(expectedDir / "image.toml");
    MT_CHECK(raw.rfind(std::string(kAutoGeneratedManifestMarker) + "\n", 0) == 0);
    MT_CHECK_STR_CONTAINS(raw, "schema_version = 2\n");
    MT_CHECK_STR_CONTAINS(raw, ("key = \"" + fx.key + "\"").c_str());
    MT_CHECK_STR_CONTAINS(raw, ("sha256 = \"" + fx.hash + "\"").c_str());
    MT_CHECK_STR_CONTAINS(raw, ("time_date_stamp = " + std::to_string(fx.img.coff.TimeDateStamp)).c_str());
    MT_CHECK_STR_CONTAINS(raw, ("size_of_image = " + std::to_string(fx.img.opt.SizeOfImage)).c_str());
    MT_CHECK(raw.find("[[entry]]") == std::string::npos);

    const ResolvedManifest second = resolveAndValidateManifest(fx.data.data(), fx.data.size(), fx.img, opts);
    MT_CHECK(second.ok);
    MT_CHECK_EQ(second.exitCode, kExitOk);
    MT_CHECK(!second.generated);
    MT_CHECK(!second.regenerated);
    MT_CHECK(second.manifest.autoGenerated);
    MT_CHECK_EQ(second.manifest.entryCount, static_cast<size_t>(0));
    MT_CHECK_EQ(second.manifestPath, first.manifestPath);
}

static void test_auto_regeneration_on_image_update() {
    const FixtureImage v1(0x11112222u);
    const FixtureImage v2(0x33334444u);
    MT_CHECK(v1.hash != v2.hash);
    MT_CHECK(v1.key != v2.key);

    const TempDir root;
    const fs::path imageFile = root.path / "app" / "host_app.exe";
    const fs::path launcherDir = root.path / "launcher";
    const fs::path userCache = root.path / "user_cache";
    fs::create_directories(imageFile.parent_path());
    fs::create_directories(launcherDir);
    fs::create_directories(userCache);

    ManifestResolveOptions opts;
    opts.imagePathUtf8 = pathToUtf8(imageFile);
    opts.launcherDirUtf8 = pathToUtf8(launcherDir);
    opts.userCacheBaseUtf8 = pathToUtf8(userCache);

    const ResolvedManifest first = resolveAndValidateManifest(v1.data.data(), v1.data.size(), v1.img, opts);
    MT_CHECK(first.ok);
    MT_CHECK(first.generated);

    const ResolvedManifest updated = resolveAndValidateManifest(v2.data.data(), v2.data.size(), v2.img, opts);
    MT_CHECK(updated.ok);
    MT_CHECK_EQ(updated.exitCode, kExitOk);
    MT_CHECK(!updated.generated);
    MT_CHECK(updated.regenerated);
    MT_CHECK_EQ(updated.previousSha256, v1.hash);
    MT_CHECK_EQ(updated.previousImageKey, v1.key);
    MT_CHECK_EQ(updated.manifest.sha256, v2.hash);
    MT_CHECK_EQ(updated.manifest.imageKey, v2.key);
    MT_CHECK(updated.manifest.autoGenerated);
    MT_CHECK_EQ(updated.manifest.entryCount, static_cast<size_t>(0));
    MT_CHECK_EQ(updated.manifestPath, first.manifestPath);
    MT_CHECK_EQ(countTempFiles(pathFromUtf8(updated.manifestPath)), static_cast<size_t>(0));

    const ResolvedManifest third = resolveAndValidateManifest(v2.data.data(), v2.data.size(), v2.img, opts);
    MT_CHECK(third.ok);
    MT_CHECK(!third.generated);
    MT_CHECK(!third.regenerated);
    MT_CHECK_EQ(third.manifest.sha256, v2.hash);
}

static void test_unwritable_launcher_dir_falls_back_to_user_cache() {
    const FixtureImage fx(0x22334455u);
    const TempDir root;
    const fs::path imageDir = root.path / "app";
    const fs::path imageFile = imageDir / "host_app.exe";
    const fs::path launcherBlocker = root.path / "launcher_file_blocker";
    const fs::path userCache = root.path / "user_cache";
    fs::create_directories(imageDir);
    fs::create_directories(userCache);
    writeTextFile(launcherBlocker, "regular file prevents directory creation");

    ManifestResolveOptions opts;
    opts.imagePathUtf8 = pathToUtf8(imageFile);
    opts.launcherDirUtf8 = pathToUtf8(launcherBlocker);
    opts.userCacheBaseUtf8 = pathToUtf8(userCache);

    const std::string bucket = manifestCacheBucket(opts.imagePathUtf8);
    const fs::path expectedDir = userCache / bucket;

    const ResolvedManifest first = resolveAndValidateManifest(fx.data.data(), fx.data.size(), fx.img, opts);
    MT_CHECK(first.ok);
    MT_CHECK(first.generated);
    MT_CHECK(!first.regenerated);
    MT_CHECK_EQ(first.manifestPath, pathToUtf8(expectedDir));
    MT_CHECK(fs::is_regular_file(expectedDir / "image.toml"));
    MT_CHECK(!fs::exists(imageDir / "manifest"));

    const ResolvedManifest second = resolveAndValidateManifest(fx.data.data(), fx.data.size(), fx.img, opts);
    MT_CHECK(second.ok);
    MT_CHECK(!second.generated);
    MT_CHECK(!second.regenerated);
    MT_CHECK_EQ(second.manifestPath, first.manifestPath);
}

static void test_image_dir_manifest_takes_read_precedence() {
    const FixtureImage fx(0x33445566u);
    const TempDir root;
    const fs::path imageDir = root.path / "app";
    const fs::path imageFile = imageDir / "host_app.exe";
    const fs::path launcherDir = root.path / "launcher";
    const fs::path userCache = root.path / "user_cache";
    fs::create_directories(imageDir);
    fs::create_directories(launcherDir);
    fs::create_directories(userCache);

    ManifestResolveOptions opts;
    opts.imagePathUtf8 = pathToUtf8(imageFile);
    opts.launcherDirUtf8 = pathToUtf8(launcherDir);
    opts.userCacheBaseUtf8 = pathToUtf8(userCache);

    const std::string bucket = manifestCacheBucket(opts.imagePathUtf8);
    writeTextFile(launcherDir / "cache" / "manifest" / bucket / "image.toml",
                  formatAutoGeneratedManifest(fx.img, fx.hash));

    const std::string sideManifest =
        "schema_version = 2\n[image]\nkey = \"side_by_side\"\nsha256 = \"" + fx.hash + "\"\n";
    writeTextFile(imageDir / "manifest" / "custom.toml", sideManifest);

    const ResolvedManifest res = resolveAndValidateManifest(fx.data.data(), fx.data.size(), fx.img, opts);
    MT_CHECK(res.ok);
    MT_CHECK(!res.generated);
    MT_CHECK(!res.regenerated);
    MT_CHECK_EQ(res.manifestPath, pathToUtf8(imageDir / "manifest"));
    MT_CHECK_EQ(res.manifest.imageKey, std::string("side_by_side"));
    MT_CHECK(!res.manifest.autoGenerated);
}

static void test_explicit_manifest_never_generates_or_regenerates() {
    const FixtureImage v1(0x44556677u);
    const FixtureImage v2(0x55667788u);
    const TempDir root;
    const fs::path imageFile = root.path / "app" / "host_app.exe";
    const fs::path launcherDir = root.path / "launcher";
    const fs::path userCache = root.path / "user_cache";
    fs::create_directories(imageFile.parent_path());
    fs::create_directories(launcherDir);
    fs::create_directories(userCache);

    const fs::path missingExplicit = root.path / "missing_manifest";
    ManifestResolveOptions missingOpts;
    missingOpts.imagePathUtf8 = pathToUtf8(imageFile);
    missingOpts.explicitManifestPathUtf8 = pathToUtf8(missingExplicit);
    missingOpts.launcherDirUtf8 = pathToUtf8(launcherDir);
    missingOpts.userCacheBaseUtf8 = pathToUtf8(userCache);

    const ResolvedManifest missingRes =
        resolveAndValidateManifest(v1.data.data(), v1.data.size(), v1.img, missingOpts);
    MT_CHECK(!missingRes.ok);
    MT_CHECK_EQ(missingRes.exitCode, kExitManifestParse);
    MT_CHECK(!missingRes.isImageMismatch);
    MT_CHECK(!missingRes.generated);
    MT_CHECK(!missingRes.regenerated);
    MT_CHECK(!fs::exists(missingExplicit));

    const fs::path explicitDir = root.path / "explicit_auto";
    const std::string v1Toml = formatAutoGeneratedManifest(v1.img, v1.hash);
    writeTextFile(explicitDir / "image.toml", v1Toml);

    ManifestResolveOptions mismatchOpts = missingOpts;
    mismatchOpts.explicitManifestPathUtf8 = pathToUtf8(explicitDir);

    const ResolvedManifest mismatchRes =
        resolveAndValidateManifest(v2.data.data(), v2.data.size(), v2.img, mismatchOpts);
    MT_CHECK(!mismatchRes.ok);
    MT_CHECK_EQ(mismatchRes.exitCode, kExitHashMismatch);
    MT_CHECK(mismatchRes.isImageMismatch);
    MT_CHECK(!mismatchRes.regenerated);
    MT_CHECK_EQ(readTextFile(explicitDir / "image.toml"), v1Toml);
}

static void test_pinned_manifest_with_entry_fails_closed() {
    const FixtureImage v1(0x66778899u);
    const FixtureImage v2(0x778899AAu);
    const TempDir root;
    const fs::path imageFile = root.path / "app" / "host_app.exe";
    const fs::path launcherDir = root.path / "launcher";
    fs::create_directories(imageFile.parent_path());
    fs::create_directories(launcherDir);

    ManifestResolveOptions opts;
    opts.imagePathUtf8 = pathToUtf8(imageFile);
    opts.launcherDirUtf8 = pathToUtf8(launcherDir);

    const std::string bucket = manifestCacheBucket(opts.imagePathUtf8);
    const fs::path manifestFile = launcherDir / "cache" / "manifest" / bucket / "image.toml";
    const std::string pinnedText = formatAutoGeneratedManifest(v1.img, v1.hash) + entry("pinned_site");
    writeTextFile(manifestFile, pinnedText);

    const ResolvedManifest res = resolveAndValidateManifest(v2.data.data(), v2.data.size(), v2.img, opts);
    MT_CHECK(!res.ok);
    MT_CHECK_EQ(res.exitCode, kExitHashMismatch);
    MT_CHECK(res.isImageMismatch);
    MT_CHECK(!res.regenerated);
    MT_CHECK_EQ(res.manifest.entryCount, static_cast<size_t>(1));
    MT_CHECK(!res.manifest.autoGenerated);
    MT_CHECK_EQ(readTextFile(manifestFile), pinnedText);
}

static void test_hand_authored_zero_entry_manifest_fails_closed() {
    const FixtureImage v1(0x8899AABBu);
    const FixtureImage v2(0x99AABBCCu);
    const TempDir root;
    const fs::path imageFile = root.path / "app" / "host_app.exe";
    const fs::path launcherDir = root.path / "launcher";
    fs::create_directories(imageFile.parent_path());
    fs::create_directories(launcherDir);

    ManifestResolveOptions opts;
    opts.imagePathUtf8 = pathToUtf8(imageFile);
    opts.launcherDirUtf8 = pathToUtf8(launcherDir);

    const std::string bucket = manifestCacheBucket(opts.imagePathUtf8);
    const fs::path manifestFile = launcherDir / "cache" / "manifest" / bucket / "image.toml";
    const std::string manualText =
        "schema_version = 2\n[image]\nkey = \"manual_key\"\nsha256 = \"" + v1.hash + "\"\n";
    writeTextFile(manifestFile, manualText);

    const ResolvedManifest res = resolveAndValidateManifest(v2.data.data(), v2.data.size(), v2.img, opts);
    MT_CHECK(!res.ok);
    MT_CHECK_EQ(res.exitCode, kExitHashMismatch);
    MT_CHECK(res.isImageMismatch);
    MT_CHECK(!res.regenerated);
    MT_CHECK_EQ(res.manifest.entryCount, static_cast<size_t>(0));
    MT_CHECK(!res.manifest.autoGenerated);
    MT_CHECK_EQ(readTextFile(manifestFile), manualText);
}

static void test_autogen_tampered_build_fields_fails_closed() {
    const FixtureImage fx(0x10203040u);
    const TempDir root;
    const fs::path imageFile = root.path / "app" / "host_app.exe";
    const fs::path launcherDir = root.path / "launcher";
    fs::create_directories(imageFile.parent_path());
    fs::create_directories(launcherDir);

    ManifestResolveOptions opts;
    opts.imagePathUtf8 = pathToUtf8(imageFile);
    opts.launcherDirUtf8 = pathToUtf8(launcherDir);

    const std::string bucket = manifestCacheBucket(opts.imagePathUtf8);
    const fs::path manifestFile = launcherDir / "cache" / "manifest" / bucket / "image.toml";
    const std::string goodText = formatAutoGeneratedManifest(fx.img, fx.hash);
    const std::string tamperedText = replaced(
        goodText,
        "time_date_stamp = " + std::to_string(fx.img.coff.TimeDateStamp),
        "time_date_stamp = " + std::to_string(fx.img.coff.TimeDateStamp + 1));
    writeTextFile(manifestFile, tamperedText);

    const ResolvedManifest res = resolveAndValidateManifest(fx.data.data(), fx.data.size(), fx.img, opts);
    MT_CHECK(!res.ok);
    MT_CHECK_EQ(res.exitCode, kExitBuildMismatch);
    MT_CHECK(res.isImageMismatch);
    MT_CHECK(!res.regenerated);
    MT_CHECK(res.manifest.autoGenerated);
    MT_CHECK_EQ(res.manifest.entryCount, static_cast<size_t>(0));
    MT_CHECK_EQ(readTextFile(manifestFile), tamperedText);
}

static void test_corrupt_toml_fails_closed_without_overwrite() {
    const FixtureImage fx(0x20304050u);
    const std::string corruptText = "[image\nbroken_toml = ";

    {
        const TempDir root;
        const fs::path imageDir = root.path / "app";
        const fs::path imageFile = imageDir / "host_app.exe";
        const fs::path launcherDir = root.path / "launcher";
        fs::create_directories(imageDir);
        fs::create_directories(launcherDir);

        const fs::path sideFile = imageDir / "manifest" / "image.toml";
        writeTextFile(sideFile, corruptText);

        ManifestResolveOptions opts;
        opts.imagePathUtf8 = pathToUtf8(imageFile);
        opts.launcherDirUtf8 = pathToUtf8(launcherDir);

        const ResolvedManifest res = resolveAndValidateManifest(fx.data.data(), fx.data.size(), fx.img, opts);
        MT_CHECK(!res.ok);
        MT_CHECK_EQ(res.exitCode, kExitManifestParse);
        MT_CHECK(!res.isImageMismatch);
        MT_CHECK(!res.generated);
        MT_CHECK(!res.regenerated);
        MT_CHECK_EQ(readTextFile(sideFile), corruptText);
    }

    {
        const TempDir root;
        const fs::path imageFile = root.path / "app" / "host_app.exe";
        const fs::path launcherDir = root.path / "launcher";
        fs::create_directories(imageFile.parent_path());
        fs::create_directories(launcherDir);

        ManifestResolveOptions opts;
        opts.imagePathUtf8 = pathToUtf8(imageFile);
        opts.launcherDirUtf8 = pathToUtf8(launcherDir);

        const std::string bucket = manifestCacheBucket(opts.imagePathUtf8);
        const fs::path cacheFile = launcherDir / "cache" / "manifest" / bucket / "image.toml";
        writeTextFile(cacheFile, corruptText);

        const ResolvedManifest res = resolveAndValidateManifest(fx.data.data(), fx.data.size(), fx.img, opts);
        MT_CHECK(!res.ok);
        MT_CHECK_EQ(res.exitCode, kExitManifestParse);
        MT_CHECK(!res.isImageMismatch);
        MT_CHECK(!res.generated);
        MT_CHECK(!res.regenerated);
        MT_CHECK_EQ(readTextFile(cacheFile), corruptText);
    }

    {
        const TempDir root;
        const fs::path imageDir = root.path / "app";
        const fs::path imageFile = imageDir / "host_app.exe";
        const fs::path launcherDir = root.path / "launcher";
        fs::create_directories(imageDir / "manifest");
        fs::create_directories(launcherDir);

        ManifestResolveOptions opts;
        opts.imagePathUtf8 = pathToUtf8(imageFile);
        opts.launcherDirUtf8 = pathToUtf8(launcherDir);

        const ResolvedManifest res = resolveAndValidateManifest(fx.data.data(), fx.data.size(), fx.img, opts);
        MT_CHECK(!res.ok);
        MT_CHECK_EQ(res.exitCode, kExitManifestParse);
        MT_CHECK(!res.isImageMismatch);
        MT_CHECK(!res.generated);
    }
}

static void test_active_profile_never_generates_or_regenerates() {
    const FixtureImage v1(0x30405060u);
    const FixtureImage v2(0x40506070u);

    const TempDir root;
    const fs::path imageFile = root.path / "app" / "host_app.exe";
    const fs::path launcherDir = root.path / "launcher";
    const fs::path userCache = root.path / "user_cache";
    fs::create_directories(imageFile.parent_path());
    fs::create_directories(launcherDir);
    fs::create_directories(userCache);

    HandoffProfile profile{"sample_profile", v1.key.c_str(), nullptr, nullptr, nullptr, nullptr};

    ManifestResolveOptions opts;
    opts.imagePathUtf8 = pathToUtf8(imageFile);
    opts.launcherDirUtf8 = pathToUtf8(launcherDir);
    opts.userCacheBaseUtf8 = pathToUtf8(userCache);
    opts.profile = &profile;

    const std::string bucket = manifestCacheBucket(opts.imagePathUtf8);
    const fs::path cacheFile = launcherDir / "cache" / "manifest" / bucket / "image.toml";

    const ResolvedManifest missing = resolveAndValidateManifest(v1.data.data(), v1.data.size(), v1.img, opts);
    MT_CHECK(!missing.ok);
    MT_CHECK_EQ(missing.exitCode, kExitManifestParse);
    MT_CHECK(!missing.isImageMismatch);
    MT_CHECK(!missing.generated);
    MT_CHECK(!fs::exists(cacheFile));

    const std::string v1Text = formatAutoGeneratedManifest(v1.img, v1.hash);
    writeTextFile(cacheFile, v1Text);

    const ResolvedManifest stale = resolveAndValidateManifest(v2.data.data(), v2.data.size(), v2.img, opts);
    MT_CHECK(!stale.ok);
    MT_CHECK_EQ(stale.exitCode, kExitHashMismatch);
    MT_CHECK(stale.isImageMismatch);
    MT_CHECK(!stale.regenerated);
    MT_CHECK_EQ(readTextFile(cacheFile), v1Text);
}

static void test_unwritable_caches_never_write_into_image_dir() {
    const FixtureImage fx(0x50607080u);
    const TempDir root;
    const fs::path imageDir = root.path / "retail";
    const fs::path imageFile = imageDir / "host_app.exe";
    const fs::path blockingLauncher = root.path / "launcher_as_file";
    const fs::path blockingUserCache = root.path / "user_cache_as_file";
    fs::create_directories(imageDir);
    writeTextFile(blockingLauncher, "not a directory");
    writeTextFile(blockingUserCache, "not a directory");

    ManifestResolveOptions opts;
    opts.imagePathUtf8 = pathToUtf8(imageFile);
    opts.launcherDirUtf8 = pathToUtf8(blockingLauncher);
    opts.userCacheBaseUtf8 = pathToUtf8(blockingUserCache);

    const ResolvedManifest res = resolveAndValidateManifest(fx.data.data(), fx.data.size(), fx.img, opts);
    MT_CHECK(!res.ok);
    MT_CHECK_EQ(res.exitCode, kExitManifestParse);
    MT_CHECK(!res.isImageMismatch);
    MT_CHECK(!res.generated);
    MT_CHECK(!fs::exists(imageDir / "manifest"));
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
    MT_RUN(test_manifest_unicode_path);
    MT_RUN(test_host_image_key);
    MT_RUN(test_parse_manifest_entry_count_and_autogen_marker);
    MT_RUN(test_first_run_auto_generation_and_reuse);
    MT_RUN(test_auto_regeneration_on_image_update);
    MT_RUN(test_unwritable_launcher_dir_falls_back_to_user_cache);
    MT_RUN(test_image_dir_manifest_takes_read_precedence);
    MT_RUN(test_explicit_manifest_never_generates_or_regenerates);
    MT_RUN(test_pinned_manifest_with_entry_fails_closed);
    MT_RUN(test_hand_authored_zero_entry_manifest_fails_closed);
    MT_RUN(test_autogen_tampered_build_fields_fails_closed);
    MT_RUN(test_corrupt_toml_fails_closed_without_overwrite);
    MT_RUN(test_active_profile_never_generates_or_regenerates);
    MT_RUN(test_unwritable_caches_never_write_into_image_dir);
}
