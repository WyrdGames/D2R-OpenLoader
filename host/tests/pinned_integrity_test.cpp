// Pinned d2r-91923-clean manifests and table: any 1-byte change, missing or extra *.toml fails closed.

#include "pinned_integrity.hpp"

#include "ol_mapper/sha256.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#ifndef OLP_PINNED_MANIFEST_DIR
#define OLP_PINNED_MANIFEST_DIR ""
#endif
#ifndef OLP_PINNED_BINDINGS
#define OLP_PINNED_BINDINGS ""
#endif

namespace {

namespace fs = std::filesystem;
using olp::integrity::Failure;

int g_failures = 0;

void check(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

std::string readFile(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), {});
}

void writeFile(const fs::path& p, const std::string& bytes) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

bool isHex64(const char* s) {
    if (!s || std::strlen(s) != 64) return false;
    for (const char* c = s; *c; ++c)
        if (!((*c >= '0' && *c <= '9') || (*c >= 'a' && *c <= 'f'))) return false;
    return true;
}

// Flips one bit of the byte at offset past the first needle that follows the first anchor (empty: file start).
void flipAt(const fs::path& file, const std::string& needle, size_t offset, const std::string& anchor = {}) {
    std::string bytes = readFile(file);
    const size_t from = anchor.empty() ? 0 : bytes.find(anchor);
    const size_t at = from == std::string::npos ? from : bytes.find(needle, from);
    if (at == std::string::npos || at + offset >= bytes.size()) {
        check(false, "test setup: '" + needle + "' not found in " + file.filename().string());
        return;
    }
    bytes[at + offset] = static_cast<char>(bytes[at + offset] ^ 0x01);
    writeFile(file, bytes);
}

struct Scratch {
    fs::path root;
    fs::path manifests;
    fs::path bindings;
};

Scratch makeCase(const fs::path& base, const std::string& name, const fs::path& srcManifests, const fs::path& srcBindings) {
    Scratch s{base / name, base / name / "owner-manifests" / "d2r-91923-clean", base / name / "d2r-91923-clean.toml"};
    fs::remove_all(s.root);
    fs::create_directories(s.manifests);
    for (const auto& de : fs::directory_iterator(srcManifests))
        writeFile(s.manifests / de.path().filename(), readFile(de.path()));  // Wine 9 lacks CopyFile2
    writeFile(s.bindings, readFile(srcBindings));
    return s;
}

Failure manifestFailure(const fs::path& dir, std::string* diag = nullptr) {
    std::vector<olp::integrity::VerifiedFile> files;
    const olp::integrity::Result r = olp::integrity::readVerifiedManifestDir(olp::integrity::builtinPins(), dir, files);
    if (diag) *diag = r.diagnostic;
    if (!r.ok() && !files.empty()) check(false, "a refused manifest set hands back no bytes");
    return r.failure;
}

Failure bindingsFailure(const fs::path& file) {
    std::string bytes;
    const olp::integrity::Result r = olp::integrity::readVerifiedBindings(olp::integrity::builtinPins(), file, bytes);
    if (!r.ok() && !bytes.empty()) check(false, "a refused binding table hands back no bytes");
    return r.failure;
}

void testBuiltinPins(const fs::path& srcManifests) {
    const olp::integrity::PinSet& pins = olp::integrity::builtinPins();
    size_t onDisk = 0;
    for (const auto& de : fs::directory_iterator(srcManifests)) onDisk += de.path().extension() == ".toml" ? 1 : 0;
    check(std::strcmp(pins.imageKey, "d2r-91923-clean") == 0, "built-in pins are for image key d2r-91923-clean");
    check(isHex64(pins.bindingsSha256), "built-in binding table pin is 64 lowercase hex");
    check(pins.manifestFileCount == onDisk && onDisk > 0, "built-in pins list every d2r-91923-clean/*.toml");
    bool sorted = true, hex = true;
    for (size_t i = 0; i < pins.manifestFileCount; ++i) {
        hex = hex && isHex64(pins.manifestFiles[i].sha256);
        if (i) sorted = sorted && std::strcmp(pins.manifestFiles[i - 1].name, pins.manifestFiles[i].name) < 0;
    }
    check(sorted && hex, "manifest pins are sorted by name with 64-hex hashes");
    check(olp::integrity::isPinned(pins, "d2r-91923-clean"), "d2r-91923-clean is pinned");
    check(!olp::integrity::isPinned(pins, "fakegame-phase0-x64"), "synthetic fakegame key is not pinned");
    check(!olp::integrity::isPinned(pins, "") && !olp::integrity::isPinned(pins, "d2r-91923-clean ") &&
              !olp::integrity::isPinned(pins, "D2R-91923-CLEAN"),
          "near-miss keys are not pinned");
    check(olp::integrity::findBuiltinPins("d2r-91923-clean") == &pins, "findBuiltinPins(d2r-91923-clean) matches builtinPins");
    check(olp::integrity::findBuiltinPins("fakegame-phase0-x64") == nullptr, "findBuiltinPins returns null for unpinned key");
    check(olp::integrity::findBuiltinPins("") == nullptr && olp::integrity::findBuiltinPins("D2R-91923-CLEAN") == nullptr,
          "findBuiltinPins rejects empty and near-miss keys");
}

void testValidSet(const Scratch& good) {
    std::vector<olp::integrity::VerifiedFile> files;
    const auto r = olp::integrity::readVerifiedManifestDir(olp::integrity::builtinPins(), good.manifests, files);
    check(r.ok() && files.size() == olp::integrity::builtinPins().manifestFileCount, "untouched manifest set passes");
    bool bytesMatch = !files.empty();
    for (const auto& f : files) bytesMatch = bytesMatch && f.bytes == readFile(good.manifests / f.name);
    check(bytesMatch, "verified manifest bytes are the file bytes");
    std::string bytes;
    check(olp::integrity::readVerifiedBindings(olp::integrity::builtinPins(), good.bindings, bytes).ok() &&
              bytes == readFile(good.bindings),
          "untouched binding table passes and hands back its bytes");

    std::string err;
    const ol::mapper::ManifestData md = olp::integrity::manifestData(files, err);
    check(err.empty() && md.imageKey == "d2r-91923-clean" && isHex64(md.sha256.c_str()) && md.hasTimeDateStamp &&
              md.timeDateStamp == 0x69a774a9u && md.hasSizeOfImage && md.sizeOfImage == 0x03e27000u,
          "manifestData reads [image] key/sha256 and [build] from the verified bytes");

    writeFile(good.manifests / "README.md", "not a section\n");
    check(manifestFailure(good.manifests) == Failure::None, "a non-.toml file in the manifest directory is ignored");
    fs::remove(good.manifests / "README.md");
}

void testTamper(const fs::path& base, const fs::path& srcManifests, const fs::path& srcBindings) {
    struct BindCase {
        const char* label;
        const char* needle;
        size_t offset;
    };
    const BindCase bindCases[] = {
        {"binding value digit", "value = 0x", 10},
        {"binding [image] image_base digit", "image_base = 0x", 16},
        {"binding [image] key", "key = \"d2r-91923-clean\"", 15},
        {"binding comment byte", "# ", 3},
        {"binding rva digit", "rva = 0x", 9},
    };
    for (const BindCase& c : bindCases) {
        const Scratch s = makeCase(base, "bind", srcManifests, srcBindings);
        flipAt(s.bindings, c.needle, c.offset);
        check(bindingsFailure(s.bindings) == Failure::BindingsBytes, std::string("1-byte flip fails closed: ") + c.label);
    }
    {
        const Scratch s = makeCase(base, "bind", srcManifests, srcBindings);
        writeFile(s.bindings, readFile(s.bindings) + "\n");
        check(bindingsFailure(s.bindings) == Failure::BindingsBytes, "one appended byte in the binding table fails closed");
        std::string b = readFile(s.bindings);
        b.resize(b.size() - 2);
        writeFile(s.bindings, b);
        check(bindingsFailure(s.bindings) == Failure::BindingsBytes, "a truncated binding table fails closed");
        fs::remove(s.bindings);
        check(bindingsFailure(s.bindings) == Failure::BindingsBytes, "a missing binding table fails closed");
    }

    struct ManCase {
        const char* label;
        const char* file;
        const char* needle;
        size_t offset;
        const char* anchor;
    };
    const ManCase manCases[] = {
        {"entry sha256 hex digit", "netguard.toml", "sha256 = \"", 20, "[[entry]]"},
        {"entry rva digit", "netguard.toml", "rva = 0x", 9, "[[entry]]"},
        {"entry name", "netguard.toml", "name = \"netguard.", 12, "[[entry]]"},
        {"entry mask", "netguard.toml", "mask = \"", 9, "[[entry]]"},
        {"comment byte", "boot.toml", "# ", 3, ""},
        {"[image] key in the first (non-last) file", "automap.toml", "key = \"d2r-91923-clean\"", 15, "[image]"},
        {"[image] sha256 in the first (non-last) file", "automap.toml", "sha256 = \"", 12, "[image]"},
        {"[build] size_of_image", "world.toml", "size_of_image = 0x", 20, "[build]"},
    };
    for (const ManCase& c : manCases) {
        const Scratch s = makeCase(base, "man", srcManifests, srcBindings);
        flipAt(s.manifests / c.file, c.needle, c.offset, c.anchor);
        check(manifestFailure(s.manifests) == Failure::ManifestBytes,
              std::string("1-byte flip fails closed: ") + c.file + " " + c.label);
    }
    {
        const Scratch s = makeCase(base, "man", srcManifests, srcBindings);
        writeFile(s.manifests / "zz_extra.toml", readFile(s.manifests / "automap.toml"));
        std::string diag;
        check(manifestFailure(s.manifests, &diag) == Failure::ManifestSet && diag.find("zz_extra.toml") != std::string::npos,
              "an extra .toml (copy of a pinned file) fails closed and is named");
        fs::remove(s.manifests / "zz_extra.toml");
        writeFile(s.manifests / "EXTRA.TOML", "[image]\nkey = \"d2r-91923-clean\"\n");
        check(manifestFailure(s.manifests) == Failure::ManifestSet, "an extra upper-case .TOML fails closed");
        fs::remove(s.manifests / "EXTRA.TOML");
        fs::create_directory(s.manifests / "sub.toml");
        check(manifestFailure(s.manifests) == Failure::ManifestSet, "a directory named *.toml fails closed");
        fs::remove(s.manifests / "sub.toml");
        fs::remove(s.manifests / "world.toml");
        check(manifestFailure(s.manifests, &diag) == Failure::ManifestSet && diag.find("world.toml") != std::string::npos,
              "a missing pinned .toml fails closed and is named");
        check(manifestFailure(s.manifests / "automap.toml") == Failure::ManifestSet,
              "a single manifest file in place of the pinned directory fails closed");
        check(manifestFailure(s.root / "no-such-dir") == Failure::ManifestSet, "a missing manifest directory fails closed");
    }
}

void testSyntheticPins(const fs::path& base) {
    const fs::path dir = base / "synthetic";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const std::string a = "[image]\nkey = \"fakegame-phase0-x64\"\n", b = "# b\n[image]\nkey = \"fakegame-phase0-x64\"\n";
    const std::string table = "schema = \"olp-bindings/1\"\n";
    writeFile(dir / "a.toml", a);
    writeFile(dir / "b.toml", b);
    writeFile(dir / "t.toml.bin", table);
    const std::string ha = ol::mapper::sha256Hex(a.data(), a.size()), hb = ol::mapper::sha256Hex(b.data(), b.size());
    const std::string ht = ol::mapper::sha256Hex(table.data(), table.size());
    const olp::integrity::PinnedFile files[] = {{"a.toml", ha.c_str()}, {"b.toml", hb.c_str()}};
    const olp::integrity::PinSet pins{"fakegame-phase0-x64", ht.c_str(), files, 2};
    std::vector<olp::integrity::VerifiedFile> out;
    check(olp::integrity::readVerifiedManifestDir(pins, dir, out).ok() && out.size() == 2 && out[0].name == "a.toml",
          "synthetic pin set: valid files pass, sorted by name");
    std::string bytes;
    check(olp::integrity::readVerifiedBindings(pins, dir / "t.toml.bin", bytes).ok(), "synthetic pin set: table passes");
    writeFile(dir / "b.toml", "# B\n[image]\nkey = \"fakegame-phase0-x64\"\n");
    check(olp::integrity::readVerifiedManifestDir(pins, dir, out).failure == Failure::ManifestBytes,
          "synthetic pin set: 1-byte flip fails closed");
    writeFile(dir / "b.toml", b);
    writeFile(dir / "README.md", "not a section\n");
    check(olp::integrity::readVerifiedManifestDir(pins, dir, out).ok(),
          "synthetic pin set: non-.toml file is ignored");
    fs::remove(dir / "README.md");
    writeFile(dir / "zz_extra.toml", a);
    check(olp::integrity::readVerifiedManifestDir(pins, dir, out).failure == Failure::ManifestSet,
          "synthetic pin set: extra .toml fails closed");
    fs::remove(dir / "zz_extra.toml");
    writeFile(dir / "EXTRA.TOML", a);
    check(olp::integrity::readVerifiedManifestDir(pins, dir, out).failure == Failure::ManifestSet,
          "synthetic pin set: upper-case .TOML fails closed");
    fs::remove(dir / "EXTRA.TOML");
    fs::create_directory(dir / "sub.toml");
    check(olp::integrity::readVerifiedManifestDir(pins, dir, out).failure == Failure::ManifestSet,
          "synthetic pin set: directory named *.toml fails closed");
    fs::remove(dir / "sub.toml");
    fs::remove(dir / "b.toml");
    check(olp::integrity::readVerifiedManifestDir(pins, dir, out).failure == Failure::ManifestSet,
          "synthetic pin set: missing pinned .toml fails closed");
    check(olp::integrity::readVerifiedManifestDir(pins, dir / "a.toml", out).failure == Failure::ManifestSet,
          "synthetic pin set: single file in place of dir fails closed");
    check(olp::integrity::readVerifiedManifestDir(pins, dir / "no-such-dir", out).failure == Failure::ManifestSet,
          "synthetic pin set: missing dir fails closed");
    writeFile(dir / "t.toml.bin", table + "\n");
    check(olp::integrity::readVerifiedBindings(pins, dir / "t.toml.bin", bytes).failure == Failure::BindingsBytes,
          "synthetic pin set: appended binding byte fails closed");
    fs::remove(dir / "t.toml.bin");
    check(olp::integrity::readVerifiedBindings(pins, dir / "t.toml.bin", bytes).failure == Failure::BindingsBytes,
          "synthetic pin set: missing binding table fails closed");

    std::string err;
    std::vector<olp::integrity::VerifiedFile> mixed = {{"a.toml", "[image]\nkey = \"one\"\n"},
                                                       {"b.toml", "[image]\nkey = \"two\"\n"}};
    olp::integrity::manifestData(mixed, err);
    check(err.find("[image] key differs") != std::string::npos, "manifestData refuses files that disagree on [image] key");
}

void testUnpinnedMode() {
    const olp::integrity::PinSet& pins = olp::integrity::builtinPins();
    check(pins.imageKey == nullptr && pins.manifestFileCount == 0, "unpinned build has empty builtin pin set");
    check(!olp::integrity::isPinned(pins, "d2r-91923-clean"), "unpinned build reports d2r-91923-clean as unpinned");
    check(olp::integrity::findBuiltinPins("d2r-91923-clean") == nullptr &&
              olp::integrity::findBuiltinPins("fakegame-phase0-x64") == nullptr,
          "unpinned build findBuiltinPins returns null for all keys");
}

}  // namespace

int main(int argc, char** argv) {
    const fs::path base = fs::temp_directory_path() / ("olp-pinned-integrity-" + std::to_string(GetCurrentProcessId()));
    fs::create_directories(base);

    const bool hasBuiltinPins = olp::integrity::findBuiltinPins("d2r-91923-clean") != nullptr;
    if (!hasBuiltinPins) {
        testUnpinnedMode();
        std::printf("SKIP real-manifest pin checks (unpinned build)\n");
    } else {
        const std::string_view pinnedManifestDir = OLP_PINNED_MANIFEST_DIR;
        const std::string_view pinnedBindings = OLP_PINNED_BINDINGS;
        fs::path srcManifests;
        fs::path srcBindings;
        if (!pinnedManifestDir.empty()) {
            srcManifests = fs::path(reinterpret_cast<const char8_t*>(OLP_PINNED_MANIFEST_DIR));
        } else if (argc >= 2) {
            srcManifests = fs::path(argv[1]) / "owner-manifests" / "d2r-91923-clean";
        }
        if (!pinnedBindings.empty()) {
            srcBindings = fs::path(reinterpret_cast<const char8_t*>(OLP_PINNED_BINDINGS));
        } else if (argc >= 2) {
            srcBindings = fs::path(argv[1]) / "bindings" / "d2r-91923-clean.toml";
        }
        std::error_code ec;
        if (fs::is_directory(srcManifests, ec) && fs::is_regular_file(srcBindings, ec)) {
            testBuiltinPins(srcManifests);
            const Scratch good = makeCase(base, "good", srcManifests, srcBindings);
            testValidSet(good);
            testTamper(base, srcManifests, srcBindings);
        } else {
            check(false, "pinned build requires OLP_PINNED_MANIFEST_DIR and OLP_PINNED_BINDINGS on disk");
        }
    }
    testSyntheticPins(base);

    std::error_code ec;
    fs::remove_all(base, ec);
    std::printf("%s pinned_integrity_test (%d failures)\n", g_failures ? "FAIL" : "PASS", g_failures);
    return g_failures ? 1 : 0;
}
