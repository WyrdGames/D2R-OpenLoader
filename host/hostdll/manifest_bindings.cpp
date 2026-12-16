// PRIVATE. Manifest index (name -> rva/length/mask/hash) and per-entry hash verification.

#include "host_internal.hpp"
#include "pinned_integrity.hpp"

#include "ol_mapper/sha256.h"

#include <toml++/toml.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace olp::host {
namespace {

namespace fs = std::filesystem;

bool parseMask(const std::string& text, uint32_t length, std::vector<uint8_t>& out) {
    out.assign(length, 0xFF);
    if (text.empty()) return true;
    if (text.size() != static_cast<size_t>(length) * 2) return false;
    for (uint32_t i = 0; i < length; ++i) {
        const std::string pair = text.substr(static_cast<size_t>(i) * 2, 2);
        if (pair == "ff" || pair == "FF") out[i] = 0xFF;
        else if (pair == "00") out[i] = 0x00;
        else return false;
    }
    return true;
}

// fileName is the section's file name (its stem names the section); text is the whole file.
bool loadManifestText(const std::string& fileName, const std::string& text, ManifestIndex& out, std::string& err) {
    toml::table doc;
    try {
        doc = toml::parse(text, fileName);
    } catch (const toml::parse_error& e) {
        err = fileName + ": " + std::string(e.description());
        return false;
    }
    const std::string section = fs::path(fileName).stem().string();
    const auto key = doc["image"]["key"].value<std::string>();
    if (!key) {
        err = section + ": missing [image] key";
        return false;
    }
    if (!out.imageKey.empty() && out.imageKey != *key) {
        err = section + ": [image] key '" + *key + "' differs from '" + out.imageKey + "'";
        return false;
    }
    out.imageKey = *key;
    const toml::array* entries = doc["entry"].as_array();
    if (!entries) return true;
    for (const toml::node& node : *entries) {
        const toml::table* t = node.as_table();
        if (!t) {
            err = section + ": [[entry]] is not a table";
            return false;
        }
        ManifestEntry e;
        e.section = section;
        const auto name = (*t)["name"].value<std::string>();
        // schema-v2.json: kind defaults to "function"
        const auto kind = t->contains("kind") ? (*t)["kind"].value<std::string>() : std::optional<std::string>{"function"};
        const auto rva = (*t)["rva"].value<int64_t>();
        const auto length = (*t)["length"].value<int64_t>();
        const auto sha = (*t)["sha256"].value<std::string>();
        if (!name || !kind || !rva || !length || !sha || *rva < 0 || *rva > 0xFFFFFFFFll || *length <= 0 ||
            *length > 4096) {
            err = section + ": malformed [[entry]]" + (name ? " " + *name : std::string());
            return false;
        }
        e.name = *name;
        e.kind = *kind;
        e.rva = static_cast<uint32_t>(*rva);
        e.length = static_cast<uint32_t>(*length);
        e.sha256 = *sha;
        if (!parseMask((*t)["mask"].value_or(std::string()), e.length, e.mask)) {
            err = section + ": bad mask on " + e.name;
            return false;
        }
        if (!out.entries.emplace(e.name, e).second) {
            err = section + ": duplicate manifest entry " + e.name;
            return false;
        }
    }
    return true;
}

bool loadManifestFile(const fs::path& file, ManifestIndex& out, std::string& err) {
    std::ifstream f(file, std::ios::binary);
    std::string text(std::istreambuf_iterator<char>(f), {});
    if (!f && !f.eof()) {
        err = "cannot read " + file.filename().string();
        return false;
    }
    return loadManifestText(file.filename().string(), text, out, err);
}

}  // namespace

bool loadManifestIndex(const std::vector<olp::integrity::VerifiedFile>& files, ManifestIndex& out, std::string& err) {
    out = {};
    if (files.empty()) {
        err = "manifest has no *.toml sections";
        return false;
    }
    for (const auto& f : files)
        if (!loadManifestText(f.name, f.bytes, out, err)) return false;
    return true;
}

bool loadManifestIndex(const std::string& path, ManifestIndex& out, std::string& err) {
    out = {};
    std::error_code ec;
    const fs::path root = utf8Path(path);
    if (fs::is_directory(root, ec)) {
        std::vector<fs::path> files;
        for (const auto& de : fs::directory_iterator(root, ec))
            if (de.is_regular_file() && de.path().extension() == ".toml") files.push_back(de.path());
        std::sort(files.begin(), files.end());
        if (files.empty()) {
            err = "manifest directory has no *.toml sections: " + path;
            return false;
        }
        for (const auto& f : files)
            if (!loadManifestFile(f, out, err)) return false;
        return true;
    }
    return loadManifestFile(root, out, err);
}

bool verifyManifestEntry(const ManifestEntry& e, const uint8_t* base, size_t size, std::string& err) {
    if (static_cast<uint64_t>(e.rva) + e.length > size) {
        err = "manifest entry " + e.name + " lies outside the image";
        return false;
    }
    std::vector<uint8_t> masked(e.length);
    for (uint32_t i = 0; i < e.length; ++i) masked[i] = static_cast<uint8_t>(base[e.rva + i] & e.mask[i]);
    if (ol::mapper::sha256Hex(masked.data(), masked.size()) != e.sha256) {
        err = "manifest hash mismatch for " + e.name;
        return false;
    }
    return true;
}

}  // namespace olp::host
