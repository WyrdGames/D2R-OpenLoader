// PRIVATE. Wine check that the compat core refuses stand-ins for any image but the public fakegame.

#include "olp/compat_api.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <string>

namespace {

int g_failures = 0;

void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

std::string writeTable(const char* key) {
    wchar_t tmp[MAX_PATH], path[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    GetTempFileNameW(tmp, L"olp", 0, path);
    const std::string text = std::string("schema = \"olp-bindings/1\"\n\n[image]\nkey = \"") + key +
                             "\"\ntime_date_stamp = 0x1\nsize_of_image = 0x1000\nimage_base = 0x140000000\n";
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"wb") != 0 || !f) return {};
    std::fwrite(text.data(), 1, text.size(), f);
    std::fclose(f);
    char utf8[MAX_PATH * 3];
    WideCharToMultiByte(CP_UTF8, 0, path, -1, utf8, sizeof utf8, nullptr, nullptr);
    return utf8;
}

}  // namespace

int main() {
    const HMODULE compat = LoadLibraryW(L"OpenLoaderCompatCore.dll");
    const auto setBindings =
        compat ? reinterpret_cast<olp_set_bindings_fn>(GetProcAddress(compat, "olp_set_bindings")) : nullptr;
    const auto standIn =
        compat ? reinterpret_cast<olp_compat_stand_in_name_fn>(GetProcAddress(compat, "olp_compat_stand_in_name")) : nullptr;
    if (!setBindings || !standIn) return 3;

    const uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    auto request = [&](const char* tablePath, uint32_t flags, char* err, size_t cap) {
        olp_bind_request req{sizeof req, flags, tablePath, base, nullptr, 0};
        olp_compat_report report{};
        report.structSize = sizeof report;
        return setBindings(&req, &report, err, cap);
    };

    char err[256] = {};
    const std::string other = writeTable("d2r-00000");
    check(request(other.c_str(), OLP_BIND_REQUEST_STAND_INS, err, sizeof err) == OLP_COMPAT_ERR_INVALID_ARG &&
              std::strstr(err, "stand-ins are only for image") != nullptr,
          "a table for another image is refused the stand-in flag");
    err[0] = 0;
    check(request(nullptr, OLP_BIND_REQUEST_STAND_INS, err, sizeof err) == OLP_COMPAT_ERR_INVALID_ARG &&
              std::strstr(err, "stand-ins are only for image") != nullptr,
          "a request without a table is refused the stand-in flag");
    check(standIn(0) == nullptr, "a refused request binds no stand-in");

    // A refusal must not consume the one-shot bind: the same table without the flag is then refused only for its unbound requirements.
    err[0] = 0;
    const int32_t plain = request(other.c_str(), 0, err, sizeof err);
    check(plain == OLP_COMPAT_ERR_REGISTRATION && std::strstr(err, "required binding") != nullptr,
          "without the flag the same table fails on its missing real bindings");
    check(standIn(0) == nullptr, "and still binds no stand-in");

    DeleteFileA(other.c_str());
    std::printf("%s stand-in guard (%d failure(s))\n", g_failures ? "FAIL" : "PASS", g_failures);
    return g_failures ? 1 : 0;
}
