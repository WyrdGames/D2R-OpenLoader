/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ol_mapper/image_guard.h"
#include "ol_mapper/sha256.h"
#include "ol_mapper/utf8_path.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string_view>
#include <system_error>
#include <vector>

#ifdef __has_include
#  if __has_include(<toml++/toml.hpp>)
#    include <toml++/toml.hpp>
#    define OL_HAS_TOML 1
#  elif __has_include(<toml.hpp>)
#    include <toml.hpp>
#    define OL_HAS_TOML 1
#  else
#    define OL_HAS_TOML 0
#  endif
#else
#  include <toml++/toml.hpp>
#  define OL_HAS_TOML 1
#endif

namespace ol::mapper {

namespace fs = std::filesystem;

#if OL_HAS_TOML

static bool isLowerHex64(std::string_view text) {
    return text.size() == 64 && text.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

static bool isImageKey(std::string_view text) {
    constexpr std::string_view kAllowed = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-";
    return !text.empty() && text.size() <= 64 && text.find_first_not_of(kAllowed) == std::string_view::npos;
}

static bool readU32(const toml::table& table, std::string_view name, uint32_t& out) {
    const auto value = table[name].value<int64_t>();
    if (!value || *value < 0 || *value > 0xFFFFFFFFll) return false;
    out = static_cast<uint32_t>(*value);
    return true;
}

// Unknown keys are refused so that a damaged field name cannot silently drop a pin.
static std::string readIdentity(const toml::table& doc, ManifestData& md) {
    for (const auto& [key, node] : doc) {
        const std::string_view k = key.str();
        if (k != "schema_version" && k != "image" && k != "build" && k != "entry")
            return "unknown top-level key '" + std::string(k) + "'";
    }
    if (doc["schema_version"].value<int64_t>().value_or(0) != 2) return "schema_version must be 2";

    const toml::table* image = doc["image"].as_table();
    if (!image) return "[image] table with key is required";
    for (const auto& [key, node] : *image) {
        if (key.str() != "key" && key.str() != "sha256")
            return "unknown [image] key '" + std::string(key.str()) + "'";
    }
    const auto imageKey = (*image)["key"].value<std::string>();
    if (!imageKey || !isImageKey(*imageKey)) return "[image] key must be 1..64 of [A-Za-z0-9_.-]";
    md.imageKey = *imageKey;
    if (image->contains("sha256")) {
        const auto hash = (*image)["sha256"].value<std::string>();
        if (!hash || !isLowerHex64(*hash)) return "[image] sha256 must be 64 lowercase hex digits";
        md.sha256 = *hash;
    }

    if (doc.contains("build")) {
        const toml::table* build = doc["build"].as_table();
        if (!build || build->size() != 2 || !readU32(*build, "time_date_stamp", md.timeDateStamp) ||
            !readU32(*build, "size_of_image", md.sizeOfImage))
            return "[build] needs exactly time_date_stamp and size_of_image (u32)";
        md.hasTimeDateStamp = true;
        md.hasSizeOfImage = true;
    }
    return {};
}

static std::string readEntryNames(const toml::table& doc, std::set<std::string>& names) {
    if (!doc.contains("entry")) return {};
    const toml::array* entries = doc["entry"].as_array();
    if (!entries || !entries->is_array_of_tables()) return "entry must be an array of tables ([[entry]])";
    for (const auto& node : *entries) {
        const auto name = (*node.as_table())["name"].value<std::string>();
        if (!name) return "every [[entry]] needs a string name";
        if (!names.insert(*name).second) return "duplicate entry name '" + *name + "'";
    }
    return {};
}

static ManifestData parseSection(const fs::path& file, std::set<std::string>& names, std::string& errOut) {
    ManifestData md;
    std::string why;
    std::error_code ec;
    if (!fs::is_regular_file(file, ec)) {
        why = "not a regular file";
    } else {
        std::ifstream in(file, std::ios::binary);
        if (!in) {
            why = "cannot open manifest file";
        } else {
            std::ostringstream text;
            text << in.rdbuf();
            try {
                const toml::table doc = toml::parse(text.str(), pathToUtf8(file));
                why = readIdentity(doc, md);
                if (why.empty()) why = readEntryNames(doc, names);
            } catch (const toml::parse_error& e) {
                why = e.what();
            }
        }
    }
    if (!why.empty()) errOut = pathToUtf8(file.filename()) + ": " + why;
    return md;
}

// Every section that states an identity field must state the same value.
static ManifestData mergeSections(const std::vector<fs::path>& files, std::string& errOut) {
    ManifestData merged;
    std::set<std::string> names;
    std::string keyFrom, hashFrom, buildFrom;
    for (const auto& file : files) {
        const ManifestData md = parseSection(file, names, errOut);
        if (!errOut.empty()) return {};
        const std::string name = pathToUtf8(file.filename());
        const char* field = nullptr;
        const std::string* other = nullptr;
        if (!keyFrom.empty() && md.imageKey != merged.imageKey) {
            field = "[image] key";
            other = &keyFrom;
        } else if (!hashFrom.empty() && !md.sha256.empty() && md.sha256 != merged.sha256) {
            field = "[image] sha256";
            other = &hashFrom;
        } else if (!buildFrom.empty() && md.hasTimeDateStamp &&
                   (md.timeDateStamp != merged.timeDateStamp || md.sizeOfImage != merged.sizeOfImage)) {
            field = "[build]";
            other = &buildFrom;
        }
        if (field) {
            errOut = std::string("manifest sections disagree on ") + field + ": " + *other + " and " + name;
            return {};
        }
        merged.imageKey = md.imageKey;
        keyFrom = name;
        if (!md.sha256.empty()) {
            merged.sha256 = md.sha256;
            hashFrom = name;
        }
        if (md.hasTimeDateStamp) {
            merged.timeDateStamp = md.timeDateStamp;
            merged.hasTimeDateStamp = true;
            merged.sizeOfImage = md.sizeOfImage;
            merged.hasSizeOfImage = true;
            buildFrom = name;
        }
    }
    return merged;
}

ManifestData parseManifest(const std::string& path, std::string& errOut) {
    const fs::path p = pathFromUtf8(path);
    std::error_code ec;
    if (!fs::exists(p, ec)) {
        errOut = "no manifest file or folder at " + path;
        return {};
    }
    if (!fs::is_directory(p, ec))
        return mergeSections({p}, errOut);

    std::vector<fs::path> files;
    for (fs::directory_iterator it(p, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().extension() == ".toml") files.push_back(it->path());
    }
    if (ec) {
        errOut = "cannot list manifest folder " + pathToUtf8(p) + ": " + ec.message();
        return {};
    }
    if (files.empty()) {
        errOut = "no *.toml section files in manifest directory";
        return {};
    }
    std::sort(files.begin(), files.end());
    return mergeSections(files, errOut);
}

#else

ManifestData parseManifest(const std::string&, std::string& errOut) {
    errOut = "TOML parser not available";
    return {};
}

#endif

std::string hostImageKey(const ManifestData& manifest, const HandoffProfile* profile) {
    if (profile) return profile->imageKey ? profile->imageKey : "";
    return manifest.sha256.empty() ? std::string() : manifest.imageKey;
}

ImageGuardResult validateImageGuard(const uint8_t* data, size_t size,
                                    const ParsedImage& img,
                                    const ManifestData& manifest,
                                    const std::string& profileImageKey) {
    ImageGuardResult r;
    r.computedHash = sha256Hex(data, size);

    if (manifest.imageKey != profileImageKey) {
        r.exitCode = 13;
        r.diagnostic = "image key mismatch: manifest key '" + manifest.imageKey +
                       "' != profile key '" + profileImageKey + "'";
        if (profileImageKey.empty())
            r.diagnostic += " (no handoff profile, and the manifest does not pin [image] sha256 to prove the image)";
        return r;
    }

    if (!manifest.sha256.empty()) {
        if (manifest.sha256.size() != 64) {
            r.exitCode = 10;
            r.diagnostic = "manifest sha256 is not 64 hex characters";
            return r;
        }
        if (manifest.sha256 != r.computedHash) {
            r.exitCode = 10;
            r.diagnostic = "image hash mismatch: manifest expects " +
                           manifest.sha256 + ", got " + r.computedHash;
            return r;
        }
    }

    if (manifest.hasTimeDateStamp) {
        if (manifest.timeDateStamp != img.coff.TimeDateStamp) {
            r.exitCode = 11;
            r.diagnostic = "build identity mismatch: TimeDateStamp";
            return r;
        }
    }

    if (manifest.hasSizeOfImage) {
        if (manifest.sizeOfImage != img.opt.SizeOfImage) {
            r.exitCode = 11;
            r.diagnostic = "build identity mismatch: SizeOfImage";
            return r;
        }
    }

    r.ok = true;
    return r;
}

} // namespace ol::mapper
