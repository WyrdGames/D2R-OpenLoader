/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ol_mapper/image_guard.h"
#include "ol_mapper/sha256.h"
#include "ol_mapper/utf8_path.h"

#include <fstream>
#include <sstream>
#include <filesystem>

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

static ManifestData parseTomlFile(const fs::path& path, std::string& errOut) {
    ManifestData md;
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        errOut = "cannot open manifest file " + pathToUtf8(path);
        return md;
    }
    std::ostringstream text;
    text << in.rdbuf();
    try {
        auto tbl = toml::parse(text.str(), pathToUtf8(path));

        if (auto img = tbl["image"].as_table()) {
            if (auto k = (*img)["key"].value<std::string>())
                md.imageKey = *k;
            if (auto h = (*img)["sha256"].value<std::string>())
                md.sha256 = *h;
        }

        if (auto build = tbl["build"].as_table()) {
            if (auto ts = (*build)["time_date_stamp"].value<int64_t>()) {
                md.timeDateStamp = static_cast<uint32_t>(*ts);
                md.hasTimeDateStamp = true;
            }
            if (auto si = (*build)["size_of_image"].value<int64_t>()) {
                md.sizeOfImage = static_cast<uint32_t>(*si);
                md.hasSizeOfImage = true;
            }
        }
    } catch (const toml::parse_error& e) {
        errOut = e.what();
    }
    return md;
}

static ManifestData mergeTomlDir(const fs::path& dirPath, std::string& errOut) {
    ManifestData merged;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(dirPath, ec)) {
        if (entry.path().extension() == ".toml") {
            std::string fileErr;
            auto md = parseTomlFile(entry.path(), fileErr);
            if (!fileErr.empty()) {
                errOut = fileErr;
                return {};
            }
            if (!md.imageKey.empty()) merged.imageKey = md.imageKey;
            if (!md.sha256.empty())   merged.sha256 = md.sha256;
            if (md.hasTimeDateStamp) {
                merged.timeDateStamp = md.timeDateStamp;
                merged.hasTimeDateStamp = true;
            }
            if (md.hasSizeOfImage) {
                merged.sizeOfImage = md.sizeOfImage;
                merged.hasSizeOfImage = true;
            }
        }
    }
    if (ec) errOut = "cannot list manifest folder " + pathToUtf8(dirPath) + ": " + ec.message();
    return merged;
}

ManifestData parseManifest(const std::string& path, std::string& errOut) {
    const fs::path p = pathFromUtf8(path);
    std::error_code ec;
    if (!fs::exists(p, ec)) {
        errOut = "no manifest file or folder at " + path;
        return {};
    }
    if (fs::is_directory(p, ec))
        return mergeTomlDir(p, errOut);
    return parseTomlFile(p, errOut);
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
