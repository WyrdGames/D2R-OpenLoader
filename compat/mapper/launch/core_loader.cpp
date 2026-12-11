/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "core_loader.h"

#include <cstdint>
#include <limits>
#include <string>
#include <string_view>

#ifdef _WIN32
#include "ol_mapper/mapper.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace ol::mapper {

namespace {

bool widenUtf8ToUtf16(std::string_view utf8, std::u16string& out) {
    out.clear();
    if (utf8.empty())
        return true;

#ifdef _WIN32
    if (utf8.size() > static_cast<size_t>(std::numeric_limits<int>::max()))
        return false;

    const int needed = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS,
        utf8.data(), static_cast<int>(utf8.size()),
        nullptr, 0);
    if (needed <= 0)
        return false;

    std::wstring wide(static_cast<size_t>(needed), L'\0');
    const int written = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS,
        utf8.data(), static_cast<int>(utf8.size()),
        wide.data(), needed);
    if (written != needed)
        return false;

    out.assign(wide.begin(), wide.end());
    return true;
#else
    out.reserve(utf8.size());
    size_t i = 0;
    while (i < utf8.size()) {
        const auto b0 = static_cast<uint8_t>(utf8[i]);
        uint32_t cp = 0;
        if (b0 < 0x80u) {
            cp = b0;
            i += 1;
        } else if (b0 >= 0xC2u && b0 <= 0xDFu) {
            if (i + 1 >= utf8.size()) {
                out.clear();
                return false;
            }
            const auto b1 = static_cast<uint8_t>(utf8[i + 1]);
            if ((b1 & 0xC0u) != 0x80u) {
                out.clear();
                return false;
            }
            cp = ((static_cast<uint32_t>(b0 & 0x1Fu)) << 6) | (b1 & 0x3Fu);
            i += 2;
        } else if (b0 >= 0xE0u && b0 <= 0xEFu) {
            if (i + 2 >= utf8.size()) {
                out.clear();
                return false;
            }
            const auto b1 = static_cast<uint8_t>(utf8[i + 1]);
            const auto b2 = static_cast<uint8_t>(utf8[i + 2]);
            if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u) {
                out.clear();
                return false;
            }
            if ((b0 == 0xE0u && b1 < 0xA0u) || (b0 == 0xEDu && b1 >= 0xA0u)) {
                out.clear();
                return false;
            }
            cp = ((static_cast<uint32_t>(b0 & 0x0Fu)) << 12) |
                 ((static_cast<uint32_t>(b1 & 0x3Fu)) << 6) |
                 (b2 & 0x3Fu);
            i += 3;
        } else if (b0 >= 0xF0u && b0 <= 0xF4u) {
            if (i + 3 >= utf8.size()) {
                out.clear();
                return false;
            }
            const auto b1 = static_cast<uint8_t>(utf8[i + 1]);
            const auto b2 = static_cast<uint8_t>(utf8[i + 2]);
            const auto b3 = static_cast<uint8_t>(utf8[i + 3]);
            if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u) {
                out.clear();
                return false;
            }
            if ((b0 == 0xF0u && b1 < 0x90u) || (b0 == 0xF4u && b1 > 0x8Fu)) {
                out.clear();
                return false;
            }
            cp = ((static_cast<uint32_t>(b0 & 0x07u)) << 18) |
                 ((static_cast<uint32_t>(b1 & 0x3Fu)) << 12) |
                 ((static_cast<uint32_t>(b2 & 0x3Fu)) << 6) |
                 (b3 & 0x3Fu);
            i += 4;
        } else {
            out.clear();
            return false;
        }

        if (cp <= 0xFFFFu) {
            out.push_back(static_cast<char16_t>(cp));
        } else {
            cp -= 0x10000u;
            out.push_back(static_cast<char16_t>(0xD800u + (cp >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00u + (cp & 0x3FFu)));
        }
    }
    return true;
#endif
}

} // namespace

bool buildCoreDllPath(std::string_view dir, std::u16string& out) {
    out.clear();
    if (dir.find('\0') != std::string_view::npos)
        return false;

    if (!widenUtf8ToUtf16(dir, out))
        return false;

    if (!out.empty() && out.back() != u'\\' && out.back() != u'/')
        out.push_back(u'\\');
    out.append(u"OpenLoaderCore.dll");
    return true;
}

#ifdef _WIN32

CoreLoadResult loadCore(const std::string& dir) {
    CoreLoadResult r;

    std::u16string u16path;
    if (!buildCoreDllPath(dir, u16path)) {
        r.exitCode = kExitCoreLoad;
        r.diagnostic = "invalid UTF-8 in core loader directory path";
        return r;
    }

    std::wstring path(u16path.begin(), u16path.end());
    HMODULE hMod = LoadLibraryW(path.c_str());
    if (!hMod) {
        r.exitCode = kExitCoreLoad;
        r.diagnostic = "failed to load OpenLoaderCore.dll";
        return r;
    }

    r.module.handle = hMod;
    r.module.getVersion = reinterpret_cast<ol_host_get_interface_version_fn>(
        GetProcAddress(hMod, "ol_host_get_interface_version"));
    r.module.attach = reinterpret_cast<ol_host_attach_fn>(
        GetProcAddress(hMod, "ol_host_attach"));
    r.module.detach = reinterpret_cast<ol_host_detach_fn>(
        GetProcAddress(hMod, "ol_host_detach"));

    if (!r.module.getVersion || !r.module.attach || !r.module.detach) {
        FreeLibrary(hMod);
        r.module = {};
        r.exitCode = kExitCoreMissing;
        r.diagnostic = "missing export in OpenLoaderCore.dll";
        return r;
    }

    r.ok = true;
    return r;
}

void unloadCore(CoreModule& m) {
    if (m.handle) {
        FreeLibrary(static_cast<HMODULE>(m.handle));
        m = {};
    }
}

#endif // _WIN32

} // namespace ol::mapper
