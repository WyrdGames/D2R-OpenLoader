/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef OL_MAPPER_UTF8_PATH_H
#define OL_MAPPER_UTF8_PATH_H

#include <filesystem>
#include <string>
#include <string_view>

#ifdef _WIN32
#include <limits>
#include <optional>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace ol::mapper {

// The launcher keeps every path as UTF-8; a char8_t source makes Windows decode it as UTF-8, never as the ANSI code page.
inline std::filesystem::path pathFromUtf8(std::string_view utf8) {
    return std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

inline std::string pathToUtf8(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

#ifdef _WIN32

// Strict: invalid UTF-8 yields nullopt instead of U+FFFD.
inline std::optional<std::wstring> utf8ToWide(std::string_view utf8) {
    if (utf8.empty()) return std::wstring();
    if (utf8.size() > static_cast<size_t>((std::numeric_limits<int>::max)())) return std::nullopt;
    const int srcLen = static_cast<int>(utf8.size());
    const int len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), srcLen, nullptr, 0);
    if (len <= 0) return std::nullopt;
    std::wstring wide(static_cast<size_t>(len), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), srcLen, wide.data(), len) != len)
        return std::nullopt;
    return wide;
}

// Strict: an unpaired surrogate yields nullopt.
inline std::optional<std::string> wideToUtf8(std::wstring_view wide) {
    if (wide.empty()) return std::string();
    if (wide.size() > static_cast<size_t>((std::numeric_limits<int>::max)())) return std::nullopt;
    const int srcLen = static_cast<int>(wide.size());
    const int len = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), srcLen, nullptr, 0, nullptr, nullptr);
    if (len <= 0) return std::nullopt;
    std::string utf8(static_cast<size_t>(len), '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), srcLen, utf8.data(), len, nullptr, nullptr) != len)
        return std::nullopt;
    return utf8;
}

#endif // _WIN32

} // namespace ol::mapper

#endif
