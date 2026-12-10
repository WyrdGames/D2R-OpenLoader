/* SPDX-License-Identifier: LGPL-3.0-or-later */
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace ol::parity {

// Parity output is private: path with links followed, or nothing (and why) when that lies in a git work tree.
std::optional<std::filesystem::path> resolveOutput(const std::filesystem::path& path, std::string& why);

// Writes a new file and renames it over path, so an inode another name shares is never written.
bool replaceFile(const std::filesystem::path& path, std::string_view data, std::string& why);

} // namespace ol::parity
