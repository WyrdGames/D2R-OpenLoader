// PRIVATE. Save-folder naming for the active mod: the modinfo.json "savepath" the game itself uses, as a folder name.
#pragma once

#include <string>
#include <string_view>

namespace olp::host {

// Value of the top-level "savepath" string in modinfo.json text; empty when absent or not a plain string.
inline std::string modinfoSavePath(std::string_view json) {
    const size_t key = json.find("\"savepath\"");
    if (key == std::string_view::npos) return {};
    size_t i = key + 10;
    while (i < json.size() && (json[i] == ' ' || json[i] == '\t' || json[i] == '\r' || json[i] == '\n')) ++i;
    if (i >= json.size() || json[i] != ':') return {};
    ++i;
    while (i < json.size() && (json[i] == ' ' || json[i] == '\t' || json[i] == '\r' || json[i] == '\n')) ++i;
    if (i >= json.size() || json[i] != '"') return {};
    const size_t close = json.find('"', i + 1);
    if (close == std::string_view::npos) return {};
    const std::string_view value = json.substr(i + 1, close - i - 1);
    if (value.find('\\') != std::string_view::npos) return {};
    return std::string(value);
}

// The mods\<name> folder under Saved Games: the savepath with '/' as '\' and no trailing separator, else the mod name.
inline std::string modSaveFolder(std::string_view savePath, std::string_view modName) {
    std::string out(savePath);
    for (char& c : out) c = c == '/' ? '\\' : c;
    while (!out.empty() && out.back() == '\\') out.pop_back();
    return out.empty() ? std::string(modName) : out;
}

}  // namespace olp::host
