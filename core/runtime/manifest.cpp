#include "manifest.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace openloader::runtime {

namespace {

std::string trim(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
        --end;
    }
    return s.substr(start, end - start);
}

std::string stripComment(const std::string& line) {
    bool inQuotes = false;
    for (size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '"' && (i == 0 || line[i - 1] != '\\')) {
            inQuotes = !inQuotes;
        } else if (line[i] == '#' && !inQuotes) {
            return line.substr(0, i);
        }
    }
    return line;
}

bool parseQuotedString(const std::string& raw, std::string& out) {
    if (raw.size() < 2 || raw.front() != '"' || raw.back() != '"') {
        return false;
    }
    out = raw.substr(1, raw.size() - 2);
    return true;
}

bool parseUint32(const std::string& raw, uint32_t& out) {
    if (raw.empty()) {
        return false;
    }
    char* end = nullptr;
    unsigned long long val = std::strtoull(raw.c_str(), &end, 0);
    if (end == raw.c_str() || *end != '\0' || val > 0xFFFFFFFFull) {
        return false;
    }
    out = static_cast<uint32_t>(val);
    return true;
}

bool parseBool(const std::string& raw, bool& out) {
    if (raw == "true") {
        out = true;
        return true;
    }
    if (raw == "false") {
        out = false;
        return true;
    }
    return false;
}

bool isValidSha256Hex(const std::string& hex) {
    if (hex.size() != 64) {
        return false;
    }
    for (char c : hex) {
        if (!std::isxdigit(static_cast<unsigned char>(c))) {
            return false;
        }
    }
    return true;
}

std::string toLowerHex(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

}

bool loadManifestFile(const std::string& path, ImageManifest& outManifest, std::string& outError) {
    outManifest = ImageManifest{};
    outError.clear();

    std::ifstream in(path);
    if (!in.is_open()) {
        outError = "unable to open manifest file: " + path;
        return false;
    }

    bool inSitesTable = false;
    bool inOtherTable = false;
    ManifestSite currentSite{};
    bool hasCurrentSite = false;

    auto flushSite = [&]() -> bool {
        if (!hasCurrentSite) {
            return true;
        }
        if (currentSite.name.empty() || currentSite.rva == 0 || currentSite.length == 0 ||
            !isValidSha256Hex(currentSite.sha256)) {
            outError = "incomplete or invalid [[sites]] entry: " +
                       (currentSite.name.empty() ? "<unnamed>" : currentSite.name);
            return false;
        }
        currentSite.sha256 = toLowerHex(currentSite.sha256);
        outManifest.sites.push_back(currentSite);
        currentSite = ManifestSite{};
        hasCurrentSite = false;
        return true;
    };

    std::string rawLine;
    size_t lineNumber = 0;
    while (std::getline(in, rawLine)) {
        ++lineNumber;
        std::string line = trim(stripComment(rawLine));
        if (line.empty()) {
            continue;
        }

        if (line.size() >= 4 && line.substr(0, 2) == "[[" && line.substr(line.size() - 2) == "]]") {
            const std::string tableName = trim(line.substr(2, line.size() - 4));
            if (!flushSite()) {
                return false;
            }
            if (tableName == "sites") {
                inSitesTable = true;
                inOtherTable = false;
                hasCurrentSite = true;
                currentSite = ManifestSite{};
            } else {
                inSitesTable = false;
                inOtherTable = true;
            }
            continue;
        }

        if (line.front() == '[' && line.back() == ']') {
            if (!flushSite()) {
                return false;
            }
            inSitesTable = false;
            inOtherTable = true;
            continue;
        }

        const size_t eq = line.find('=');
        if (eq == std::string::npos) {
            std::ostringstream oss;
            oss << "malformed manifest line " << lineNumber;
            outError = oss.str();
            return false;
        }

        const std::string key = trim(line.substr(0, eq));
        const std::string val = trim(line.substr(eq + 1));

        if (inSitesTable) {
            if (key == "name") {
                if (!parseQuotedString(val, currentSite.name)) {
                    outError = "invalid site name on line " + std::to_string(lineNumber);
                    return false;
                }
            } else if (key == "rva") {
                if (!parseUint32(val, currentSite.rva)) {
                    outError = "invalid site rva on line " + std::to_string(lineNumber);
                    return false;
                }
            } else if (key == "length") {
                if (!parseUint32(val, currentSite.length)) {
                    outError = "invalid site length on line " + std::to_string(lineNumber);
                    return false;
                }
            } else if (key == "sha256") {
                if (!parseQuotedString(val, currentSite.sha256)) {
                    outError = "invalid site sha256 on line " + std::to_string(lineNumber);
                    return false;
                }
            } else if (key == "hook") {
                if (!parseBool(val, currentSite.hook)) {
                    outError = "invalid site hook bool on line " + std::to_string(lineNumber);
                    return false;
                }
            }
        } else if (!inOtherTable) {
            if (key == "schema_version") {
                if (!parseUint32(val, outManifest.schemaVersion)) {
                    outError = "invalid schema_version on line " + std::to_string(lineNumber);
                    return false;
                }
            } else if (key == "image_key") {
                if (!parseQuotedString(val, outManifest.imageKey)) {
                    outError = "invalid image_key on line " + std::to_string(lineNumber);
                    return false;
                }
            }
        }
    }

    if (!flushSite()) {
        return false;
    }

    if (outManifest.schemaVersion != 1u) {
        outError = "unsupported manifest schema_version";
        return false;
    }
    if (outManifest.imageKey.empty()) {
        outError = "manifest missing image_key";
        return false;
    }
    if (outManifest.sites.empty()) {
        outError = "manifest defines zero sites";
        return false;
    }

    return true;
}

}
