#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace openloader::runtime {

struct ManifestSite {
    std::string name;
    uint32_t rva = 0;
    uint32_t length = 0;
    std::string sha256;
    bool hook = false;
};

struct ImageManifest {
    uint32_t schemaVersion = 0;
    std::string imageKey;
    std::vector<ManifestSite> sites;
};

bool loadManifestFile(const std::string& path, ImageManifest& outManifest, std::string& outError);

}
