#include <openloader_boot/fs_utf8.hpp>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <limits>

namespace openloader::boot {

namespace {

struct HandleCloser {
    HANDLE handle;
    ~HandleCloser() {
        if (handle != INVALID_HANDLE_VALUE) {
            CloseHandle(handle);
        }
    }
};

std::string narrowUtf8(const std::wstring& wide) {
    if (wide.empty()) {
        return {};
    }
    const int size = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (size <= 0) {
        return {};
    }
    std::string out(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), size, nullptr, nullptr);
    return out;
}

} // namespace

bool widenUtf8(std::string_view utf8, std::wstring& out) {
    out.clear();
    if (utf8.empty()) {
        return true;
    }
    if (utf8.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
        return false;
    }
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (size <= 0) {
        return false;
    }
    out.assign(static_cast<size_t>(size), L'\0');
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()), out.data(), size) == size;
}

FileStatus readFileUtf8(std::string_view utf8Path, std::string& out, uint64_t maxBytes) {
    out.clear();
    std::wstring path;
    if (!widenUtf8(utf8Path, path) || path.empty()) {
        return FileStatus::Error;
    }
    HandleCloser file{CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                  FILE_ATTRIBUTE_NORMAL, nullptr)};
    if (file.handle == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? FileStatus::Missing : FileStatus::Error;
    }
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file.handle, &size) || size.QuadPart < 0 || static_cast<uint64_t>(size.QuadPart) > maxBytes) {
        return FileStatus::Error;
    }
    out.resize(static_cast<size_t>(size.QuadPart));
    size_t done = 0;
    while (done < out.size()) {
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(out.size() - done, 1u << 20));
        DWORD got = 0;
        if (!ReadFile(file.handle, out.data() + done, chunk, &got, nullptr) || got == 0) {
            out.clear();
            return FileStatus::Error;
        }
        done += got;
    }
    return FileStatus::Ok;
}

bool writeFileUtf8(std::string_view utf8Path, std::string_view data) {
    std::wstring path;
    if (!widenUtf8(utf8Path, path) || path.empty()) {
        return false;
    }
    HandleCloser file{CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr)};
    if (file.handle == INVALID_HANDLE_VALUE) {
        return false;
    }
    size_t done = 0;
    while (done < data.size()) {
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(data.size() - done, 1u << 20));
        DWORD wrote = 0;
        if (!WriteFile(file.handle, data.data() + done, chunk, &wrote, nullptr) || wrote == 0) {
            return false;
        }
        done += wrote;
    }
    return true;
}

void removeFileUtf8(std::string_view utf8Path) {
    std::wstring path;
    if (widenUtf8(utf8Path, path) && !path.empty()) {
        DeleteFileW(path.c_str());
    }
}

bool isDirectoryUtf8(std::string_view utf8Path) {
    std::wstring path;
    if (!widenUtf8(utf8Path, path) || path.empty()) {
        return false;
    }
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool listDirectoryUtf8(std::string_view utf8Path, std::string_view suffix, std::vector<std::string>& names) {
    names.clear();
    std::wstring dir;
    if (!widenUtf8(utf8Path, dir) || dir.empty()) {
        return false;
    }
    if (dir.back() != L'\\' && dir.back() != L'/') {
        dir.push_back(L'\\');
    }
    dir.push_back(L'*');
    WIN32_FIND_DATAW data{};
    const HANDLE find = FindFirstFileW(dir.c_str(), &data);
    if (find == INVALID_HANDLE_VALUE) {
        return GetLastError() == ERROR_FILE_NOT_FOUND;
    }
    do {
        if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            continue;
        }
        std::string name = narrowUtf8(data.cFileName);
        if (name.size() >= suffix.size() && std::string_view(name).substr(name.size() - suffix.size()) == suffix) {
            names.push_back(std::move(name));
        }
    } while (FindNextFileW(find, &data));
    FindClose(find);
    std::sort(names.begin(), names.end());
    return true;
}

} // namespace openloader::boot
