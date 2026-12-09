/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ol_mapper/image_guard.h"
#include "ol_mapper/sha256.h"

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

#if OL_HAS_TOML

static ManifestData parseTomlFile(const std::string& path, std::string& errOut) {
    ManifestData md;
    try {
        auto tbl = toml::parse_file(path);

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

static ManifestData mergeTomlDir(const std::string& dirPath, std::string& errOut) {
    ManifestData merged;
    namespace fs = std::filesystem;
    for (const auto& entry : fs::directory_iterator(dirPath)) {
        if (entry.path().extension() == ".toml") {
            std::string fileErr;
            auto md = parseTomlFile(entry.path().string(), fileErr);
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
    return merged;
}

ManifestData parseManifest(const std::string& path, std::string& errOut) {
    namespace fs = std::filesystem;
    if (fs::is_directory(path))
        return mergeTomlDir(path, errOut);
    return parseTomlFile(path, errOut);
}

#else

ManifestData parseManifest(const std::string&, std::string& errOut) {
    errOut = "TOML parser not available";
    return {};
}

#endif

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
