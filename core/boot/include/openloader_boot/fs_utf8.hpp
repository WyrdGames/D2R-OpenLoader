#pragma once

// UTF-8 path file access for the core: paths are converted to UTF-16 for the Windows file APIs and
// never interpreted in the ANSI code page (attach.h, "Strings are UTF-8").

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::boot {

enum class FileStatus : uint8_t { Ok = 0, Missing = 1, Error = 2 };

// False when the text is not valid UTF-8 or is too long to convert.
[[nodiscard]] bool widenUtf8(std::string_view utf8, std::wstring& out);

// Reads the whole file. Error covers unreadable files and files above maxBytes.
[[nodiscard]] FileStatus readFileUtf8(std::string_view utf8Path, std::string& out, uint64_t maxBytes);

[[nodiscard]] bool writeFileUtf8(std::string_view utf8Path, std::string_view data);
void removeFileUtf8(std::string_view utf8Path);

[[nodiscard]] bool isDirectoryUtf8(std::string_view utf8Path);

// File names (not paths) directly inside the directory whose name ends with `suffix`, in
// byte order of the UTF-8 name. False when the directory cannot be listed.
[[nodiscard]] bool listDirectoryUtf8(std::string_view utf8Path, std::string_view suffix, std::vector<std::string>& names);

} // namespace openloader::boot
