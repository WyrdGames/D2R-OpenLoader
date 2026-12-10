/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ol_parity/output.h"

#include <atomic>
#include <system_error>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace ol::parity {
namespace {

namespace fs = std::filesystem;

std::string text(const fs::path& path) {
    const std::u8string u = path.u8string();
    return std::string(u.begin(), u.end());
}

} // namespace

std::optional<fs::path> resolveOutput(const fs::path& path, std::string& why) {
    std::error_code ec;
    fs::path real = fs::absolute(path, ec);
    if (!ec) real = fs::weakly_canonical(real, ec);
    if (ec) {
        why = "cannot resolve output " + text(path) + ": " + ec.message();
        return std::nullopt;
    }
    for (fs::path dir = real;; dir = dir.parent_path()) {
        const bool tree = fs::exists(dir / L".git", ec);
        if (tree || ec) {
            why = "output " + text(path) + (tree ? " lies inside the git work tree " : " cannot be checked at ") + text(dir);
            return std::nullopt;
        }
        if (dir == dir.parent_path()) return real;
    }
}

bool replaceFile(const fs::path& path, std::string_view data, std::string& why) {
    const std::optional<fs::path> real = resolveOutput(path, why);
    if (!real) return false;
    static std::atomic<unsigned> serial{0};
    const fs::path tmp = real->parent_path() / (L".olpar-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                                std::to_wstring(GetTickCount64()) + L"-" +
                                                std::to_wstring(++serial) + L".tmp");
    HANDLE file = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    bool ok = file != INVALID_HANDLE_VALUE;
    if (ok) {
        DWORD written = 0;
        ok = data.size() <= MAXDWORD &&
             WriteFile(file, data.data(), static_cast<DWORD>(data.size()), &written, nullptr) && written == data.size();
        ok = CloseHandle(file) && ok;
        ok = ok && MoveFileExW(tmp.c_str(), real->c_str(), MOVEFILE_REPLACE_EXISTING);
    }
    if (!ok) {
        why = "cannot write " + text(*real) + " (error " + std::to_string(GetLastError()) + ")";
        if (file != INVALID_HANDLE_VALUE) DeleteFileW(tmp.c_str());
    }
    return ok;
}

} // namespace ol::parity
