/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ol_mapper/mapper.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <string>
#include <utility>

namespace ol::mapper {

namespace {

constexpr int64_t kMaxImageFileSize = int64_t(1) << 30;

ImageFileResult usageError(std::string diagnostic) {
    ImageFileResult r;
    r.exitCode = kExitUsage;
    r.diagnostic = std::move(diagnostic);
    return r;
}

std::string win32Error(DWORD err) {
    std::string s = "error " + std::to_string(err);
    if (err == ERROR_SHARING_VIOLATION)
        s += " ERROR_SHARING_VIOLATION: another handle has the file open for writing";
    return s;
}

} // namespace

ImageFile::ImageFile(ImageFile&& other) noexcept
    : handle(std::exchange(other.handle, nullptr)),
      widePath(std::move(other.widePath)),
      bytes(std::move(other.bytes)) {}

ImageFile& ImageFile::operator=(ImageFile&& other) noexcept {
    if (this != &other) {
        if (handle) CloseHandle(handle);
        handle = std::exchange(other.handle, nullptr);
        widePath = std::move(other.widePath);
        bytes = std::move(other.bytes);
    }
    return *this;
}

ImageFile::~ImageFile() {
    if (handle) CloseHandle(handle);
}

ImageFileResult openImageFile(const std::string& utf8Path) {
    if (utf8Path.empty())
        return usageError("image path is empty");
    if (utf8Path.find('\0') != std::string::npos || utf8Path.size() > 0x7FFFFFFF)
        return usageError("image path is not a valid path string");

    int srcLen = static_cast<int>(utf8Path.size());
    int wideLen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8Path.data(), srcLen, nullptr, 0);
    if (wideLen <= 0)
        return usageError("image path is not valid UTF-8");
    std::wstring wide(static_cast<size_t>(wideLen), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8Path.data(), srcLen, wide.data(), wideLen) != wideLen)
        return usageError("image path is not valid UTF-8");

    // A full path keeps LoadLibraryExW from ever falling back to the DLL search order.
    DWORD fullLen = GetFullPathNameW(wide.c_str(), 0, nullptr, nullptr);
    if (fullLen == 0)
        return usageError("cannot resolve image path " + utf8Path + " (" + win32Error(GetLastError()) + ")");
    std::wstring full(fullLen, L'\0');
    DWORD written = GetFullPathNameW(wide.c_str(), fullLen, full.data(), nullptr);
    if (written == 0 || written >= fullLen)
        return usageError("cannot resolve image path " + utf8Path + " (" + win32Error(GetLastError()) + ")");
    full.resize(written);

    ImageFile f;
    HANDLE h = CreateFileW(full.c_str(), GENERIC_READ | GENERIC_EXECUTE, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return usageError("cannot open image file " + utf8Path + " (" + win32Error(GetLastError()) + ")");
    f.handle = h;
    f.widePath = std::move(full);

    LARGE_INTEGER size{};
    if (!GetFileSizeEx(h, &size))
        return usageError("cannot query image file size " + utf8Path + " (" + win32Error(GetLastError()) + ")");
    if (size.QuadPart <= 0)
        return usageError("image file is empty: " + utf8Path);
    if (size.QuadPart > kMaxImageFileSize)
        return usageError("image file is larger than 1 GiB: " + utf8Path);

    f.bytes.resize(static_cast<size_t>(size.QuadPart));
    size_t done = 0;
    while (done < f.bytes.size()) {
        DWORD want = static_cast<DWORD>(std::min<size_t>(f.bytes.size() - done, 0x1000000));
        DWORD got = 0;
        if (!ReadFile(h, f.bytes.data() + done, want, &got, nullptr))
            return usageError("cannot read image file " + utf8Path + " (" + win32Error(GetLastError()) + ")");
        if (got == 0)
            return usageError("image file shrank while reading: " + utf8Path);
        done += got;
    }

    ImageFileResult r;
    r.ok = true;
    r.exitCode = kExitOk;
    r.file = std::move(f);
    return r;
}

} // namespace ol::mapper

#endif // _WIN32
