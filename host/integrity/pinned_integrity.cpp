// PRIVATE. Pinned SHA-256 checks shared by ol_private_launch.exe, ol_private_host.dll and OpenLoaderCompatCore.dll.

#include "pinned_integrity.hpp"

#include "ol_mapper/sha256.h"

#include <toml++/toml.hpp>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <optional>
#include <system_error>

namespace olp::integrity {
namespace {

namespace fs = std::filesystem;

bool isTomlName(const fs::path& p) {
    const std::wstring ext = p.extension().wstring();
    return ext.size() == 5 && ext[0] == L'.' && (ext[1] | 0x20) == L't' && (ext[2] | 0x20) == L'o' &&
           (ext[3] | 0x20) == L'm' && (ext[4] | 0x20) == L'l';
}

std::string utf8Name(const fs::path& p) {
    const std::u8string s = p.filename().u8string();
    return std::string(s.begin(), s.end());
}

const PinnedFile* findPin(const PinSet& pins, const std::string& name) {
    for (size_t i = 0; i < pins.manifestFileCount; ++i)
        if (name == pins.manifestFiles[i].name) return &pins.manifestFiles[i];
    return nullptr;
}

std::string hashOf(std::string_view bytes) {
    return ol::mapper::sha256Hex(bytes.data(), bytes.size());
}

}  // namespace

bool isPinned(const PinSet& pins, std::string_view imageKey) noexcept {
    return pins.imageKey && imageKey == pins.imageKey;
}

bool readFileBytes(const fs::path& file, std::string& out) {
    std::ifstream f(file, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return !f.bad();
}

Result readVerifiedManifestDir(const PinSet& pins, const fs::path& dir, std::vector<VerifiedFile>& out) {
    out.clear();
    const std::string where = "owner manifest " + std::string(pins.imageKey) + ": ";
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return {Failure::ManifestSet, where + "pinned manifests must be a directory"};

    std::vector<VerifiedFile> verified;
    std::vector<std::string> extra;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (!isTomlName(it->path())) continue;
        const std::string name = utf8Name(it->path());
        const PinnedFile* pin = findPin(pins, name);
        std::error_code fec;
        if (!pin || !it->is_regular_file(fec)) {
            extra.push_back(name);
            continue;
        }
        VerifiedFile f{name, {}};
        if (!readFileBytes(it->path(), f.bytes)) return {Failure::ManifestBytes, where + "cannot read " + name};
        const std::string got = hashOf(f.bytes);
        if (got != pin->sha256)
            return {Failure::ManifestBytes, where + name + " sha256 " + got + " is not the pinned " + pin->sha256};
        verified.push_back(std::move(f));
    }
    if (ec) return {Failure::ManifestSet, where + "cannot list the directory: " + ec.message()};
    std::sort(extra.begin(), extra.end());
    std::sort(verified.begin(), verified.end(),
              [](const VerifiedFile& a, const VerifiedFile& b) { return a.name < b.name; });

    std::string missing;
    for (size_t i = 0; i < pins.manifestFileCount; ++i) {
        const bool found = std::any_of(verified.begin(), verified.end(),
                                       [&](const VerifiedFile& f) { return f.name == pins.manifestFiles[i].name; });
        if (!found) missing += std::string(missing.empty() ? "" : ", ") + pins.manifestFiles[i].name;
    }
    if (!extra.empty() || !missing.empty()) {
        std::string unexpected;
        for (const std::string& e : extra) unexpected += (unexpected.empty() ? "" : ", ") + e;
        return {Failure::ManifestSet, where + "file set differs from the pinned " +
                                          std::to_string(pins.manifestFileCount) + " files (missing: " +
                                          (missing.empty() ? "none" : missing) + "; unexpected: " +
                                          (unexpected.empty() ? "none" : unexpected) + ")"};
    }
    out = std::move(verified);
    return {};
}

Result verifyBindingsBytes(const PinSet& pins, std::string_view bytes) {
    const std::string got = hashOf(bytes);
    if (got == pins.bindingsSha256) return {};
    return {Failure::BindingsBytes, "binding table " + std::string(pins.imageKey) + ": sha256 " + got +
                                        " is not the pinned " + pins.bindingsSha256};
}

Result readVerifiedBindings(const PinSet& pins, const fs::path& file, std::string& out) {
    out.clear();
    if (!readFileBytes(file, out)) {
        out.clear();
        return {Failure::BindingsBytes, "binding table " + std::string(pins.imageKey) + ": cannot read " +
                                            utf8Name(file)};
    }
    Result r = verifyBindingsBytes(pins, out);
    if (!r.ok()) out.clear();
    return r;
}

ol::mapper::ManifestData manifestData(const std::vector<VerifiedFile>& files, std::string& err) {
    ol::mapper::ManifestData md;
    auto agree = [&](auto& dst, bool& has, const auto& value, const std::string& file, const char* field) {
        if (has && dst != value) {
            err = file + ": " + field + " differs from the other manifest files";
            return false;
        }
        dst = value;
        has = true;
        return true;
    };
    bool hasKey = false, hasSha = false;
    for (const VerifiedFile& f : files) {
        toml::table doc;
        try {
            doc = toml::parse(f.bytes, f.name);
        } catch (const toml::parse_error& e) {
            err = f.name + ": " + std::string(e.description());
            return {};
        }
        if (const auto key = doc["image"]["key"].value<std::string>(); key && !agree(md.imageKey, hasKey, *key, f.name, "[image] key"))
            return {};
        if (const auto sha = doc["image"]["sha256"].value<std::string>(); sha && !agree(md.sha256, hasSha, *sha, f.name, "[image] sha256"))
            return {};
        if (const auto ts = doc["build"]["time_date_stamp"].value<int64_t>();
            ts && !agree(md.timeDateStamp, md.hasTimeDateStamp, static_cast<uint32_t>(*ts), f.name, "[build] time_date_stamp"))
            return {};
        if (const auto si = doc["build"]["size_of_image"].value<int64_t>();
            si && !agree(md.sizeOfImage, md.hasSizeOfImage, static_cast<uint32_t>(*si), f.name, "[build] size_of_image"))
            return {};
    }
    return md;
}

}  // namespace olp::integrity
