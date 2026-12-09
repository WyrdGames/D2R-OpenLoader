/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifdef _WIN32

#include "core_loader.h"
#include "ol_mapper/mapper.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <string>

namespace ol::mapper {

CoreLoadResult loadCore(const std::string& dir) {
    CoreLoadResult r;

    std::wstring path(dir.begin(), dir.end());
    if (!path.empty() && path.back() != L'\\' && path.back() != L'/')
        path += L'\\';
    path += L"OpenLoaderCore.dll";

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

} // namespace ol::mapper

#endif // _WIN32
