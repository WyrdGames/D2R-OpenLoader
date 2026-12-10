/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ol_parity/memmap.h"
#include "ol_parity/protocol.h"

#include <algorithm>
#include <cstdio>
#include <stdexcept>
#include <system_error>

#ifdef _WIN32
#include <psapi.h>
#endif

namespace ol::parity {

namespace {

std::string hex(uint64_t v) {
    char buf[24];
    std::snprintf(buf, sizeof buf, "0x%llx", static_cast<unsigned long long>(v));
    return buf;
}

void appendString(std::string& out, const std::string& s) {
    out += '"';
    for (const char c : s) {
        const auto u = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (u < 0x20) {
            char buf[8];
            std::snprintf(buf, sizeof buf, "\\u%04x", u);
            out += buf;
        } else {
            out += c;
        }
    }
    out += '"';
}

bool contains(uint64_t base, uint64_t size, uint64_t addr) { return addr >= base && addr - base < size; }

Space spaceOf(ModuleRole role) {
    switch (role) {
    case ModuleRole::Core: return Space::Core;
    case ModuleRole::Image: return Space::Image;
    case ModuleRole::TlsHost: return Space::TlsHost;
    case ModuleRole::Worker: return Space::Worker;
    case ModuleRole::Host: return Space::Host;
    case ModuleRole::System: return Space::System;
    }
    return Space::Other;
}

#ifdef _WIN32

[[noreturn]] void throwLastError(const char* what) {
    throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), what);
}

std::wstring lower(std::wstring s) {
    for (wchar_t& c : s) c = static_cast<wchar_t>(towlower(c));
    return s;
}

std::wstring modulePath(HMODULE h) {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(h, path.data(), static_cast<DWORD>(path.size()));
        if (n == 0) throwLastError("GetModuleFileNameW");
        if (n < path.size()) {
            path.resize(n);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

std::string utf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring dirWithSlash(UINT (*get)(LPWSTR, UINT)) {
    wchar_t buf[MAX_PATH];
    const UINT n = get(buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) throwLastError("system directory");
    std::wstring d = lower(std::wstring(buf, n));
    if (d.back() != L'\\') d += L'\\';
    return d;
}

// App-local CRT DLLs count as system: they are toolchain runtime, not loader code.
bool isRuntimeName(const std::wstring& leaf) {
    for (const wchar_t* prefix : {L"api-ms-win-", L"ext-ms-win-", L"vcruntime", L"msvcp", L"ucrtbase", L"concrt"})
        if (leaf.rfind(prefix, 0) == 0) return true;
    return false;
}

ModuleRole roleOf(HMODULE h, HMODULE core, const std::wstring& path, uint64_t base, const void* imageBase) {
    if (h == core) return ModuleRole::Core;
    if (imageBase != nullptr && base == reinterpret_cast<uint64_t>(imageBase)) return ModuleRole::Image;
    if (h == GetModuleHandleW(nullptr)) return ModuleRole::Worker;
    const std::wstring lp = lower(path);
    const std::wstring leaf = lp.substr(lp.find_last_of(L"\\/") + 1);
    if (leaf == L"ol_tls_host.dll") return ModuleRole::TlsHost;
    static const std::wstring sysDir = dirWithSlash(GetSystemDirectoryW);
    static const std::wstring winDir = dirWithSlash(GetWindowsDirectoryW);
    if (lp.rfind(sysDir, 0) == 0 || lp.rfind(winDir, 0) == 0 || isRuntimeName(leaf)) return ModuleRole::System;
    return ModuleRole::Host;
}

std::vector<ModuleInfo> listModules(HMODULE core, const void* imageBase) {
    const HANDLE self = GetCurrentProcess();
    std::vector<HMODULE> handles(256);
    for (;;) {
        DWORD needed = 0;
        if (!K32EnumProcessModules(self, handles.data(), static_cast<DWORD>(handles.size() * sizeof(HMODULE)), &needed))
            throwLastError("EnumProcessModules");
        const size_t count = needed / sizeof(HMODULE);
        if (count <= handles.size()) {
            handles.resize(count);
            break;
        }
        handles.resize(count + 16);
    }
    std::vector<ModuleInfo> out;
    out.reserve(handles.size());
    for (const HMODULE h : handles) {
        MODULEINFO mi{};
        if (!K32GetModuleInformation(self, h, &mi, sizeof mi)) throwLastError("GetModuleInformation");
        const std::wstring path = modulePath(h);
        ModuleInfo m;
        m.name = utf8(path.substr(path.find_last_of(L"\\/") + 1));
        m.base = reinterpret_cast<uint64_t>(mi.lpBaseOfDll);
        m.size = mi.SizeOfImage;
        m.role = roleOf(h, core, path, m.base, imageBase);
        out.push_back(std::move(m));
    }
    std::sort(out.begin(), out.end(), [](const ModuleInfo& a, const ModuleInfo& b) { return a.base < b.base; });
    return out;
}

constexpr DWORD kExecutable = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;

// A VirtualQuery walk: region metadata only, no region bytes are read.
std::vector<ExecRegion> listExecRegions(const MemMap& map) {
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    auto addr = reinterpret_cast<uint64_t>(si.lpMinimumApplicationAddress);
    const auto top = reinterpret_cast<uint64_t>(si.lpMaximumApplicationAddress);
    std::vector<ExecRegion> out;
    while (addr < top) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<const void*>(addr), &mbi, sizeof mbi) == 0) break;
        const auto base = reinterpret_cast<uint64_t>(mbi.BaseAddress);
        const uint64_t size = mbi.RegionSize;
        addr = base + size;
        if (mbi.State != MEM_COMMIT || mbi.Type == MEM_IMAGE || (mbi.Protect & kExecutable) == 0) continue;
        if (map.imageSize != 0 && base < map.imageBase + map.imageSize && map.imageBase < base + size) continue;
        const bool inModule = std::any_of(map.modules.begin(), map.modules.end(), [&](const ModuleInfo& m) {
            return base < m.base + m.size && m.base < base + size;
        });
        if (inModule) continue;
        out.push_back({base, size, mbi.Protect, reinterpret_cast<uint64_t>(mbi.AllocationBase)});
    }
    return out;
}

// Headers and the export directory only: the address table is read, never the code it points at.
std::vector<CoreExport> readCoreExports(HMODULE core) {
    const auto* base = reinterpret_cast<const uint8_t*>(core);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) throw std::runtime_error("core module has no MZ header");
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
        throw std::runtime_error("core module is not PE32+");
    if (nt->OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_EXPORT) return {};
    const IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (dir.VirtualAddress == 0 || dir.Size == 0) return {};
    const auto* exp = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(base + dir.VirtualAddress);
    const auto* funcs = reinterpret_cast<const DWORD*>(base + exp->AddressOfFunctions);
    std::vector<CoreExport> out;
    out.reserve(exp->NumberOfFunctions);
    for (DWORD i = 0; i < exp->NumberOfFunctions; ++i) {
        const DWORD rva = funcs[i];
        // Zero is an unused slot; an rva inside the export directory is a forwarder string, not an address.
        if (rva == 0 || (rva >= dir.VirtualAddress && rva - dir.VirtualAddress < dir.Size)) continue;
        out.push_back({exp->Base + i, rva});
    }
    return out;
}

#endif // _WIN32

} // namespace

const char* roleName(ModuleRole role) {
    switch (role) {
    case ModuleRole::Core: return "core";
    case ModuleRole::Image: return "image";
    case ModuleRole::TlsHost: return "tlshost";
    case ModuleRole::Worker: return "worker";
    case ModuleRole::Host: return "host";
    case ModuleRole::System: return "system";
    }
    return "system";
}

const char* spaceName(Space space) {
    switch (space) {
    case Space::Null: return "null";
    case Space::Image: return "image";
    case Space::Arena: return "arena";
    case Space::Core: return "core";
    case Space::Alloc: return "alloc";
    case Space::Host: return "host";
    case Space::TlsHost: return "tlshost";
    case Space::Worker: return "worker";
    case Space::System: return "system";
    case Space::Heap: return "heap";
    case Space::Other: return "other";
    }
    return "other";
}

std::string protectName(uint32_t protect) {
    std::string s;
    switch (protect & 0xffu) {
    case 0x02: s = "R"; break;
    case 0x04: s = "RW"; break;
    case 0x08: s = "WC"; break;
    case 0x10: s = "X"; break;
    case 0x20: s = "RX"; break;
    case 0x40: s = "RWX"; break;
    case 0x80: s = "WCX"; break;
    default: s = "NA"; break;
    }
    if (protect & 0x100u) s += "+G";
    if (protect & 0x200u) s += "+NC";
    return s;
}

#ifdef _WIN32
MemMap capture(const void* imageBase, size_t imageSize, HMODULE core) {
    MemMap map;
    if (imageBase != nullptr) {
        map.imageBase = reinterpret_cast<uint64_t>(imageBase);
        map.imageSize = imageSize;
    }
    map.modules = listModules(core, imageBase);
    map.execRegions = listExecRegions(map);
    if (core != nullptr) map.coreExports = readCoreExports(core);
    return map;
}
#endif

std::string toJson(const MemMap& map, const char* phase) {
    std::string out = "{\"phase\":";
    appendString(out, phase);
    out += ",\"image\":";
    if (map.imageSize != 0)
        out += "{\"base\":\"" + hex(map.imageBase) + "\",\"size\":\"" + hex(map.imageSize) + "\"}";
    else
        out += "null";
    out += ",\"modules\":[";
    for (size_t i = 0; i < map.modules.size(); ++i) {
        const ModuleInfo& m = map.modules[i];
        if (i) out += ',';
        out += "{\"name\":";
        appendString(out, m.name);
        out += ",\"role\":\"";
        out += roleName(m.role);
        out += "\",\"base\":\"" + hex(m.base) + "\",\"size\":\"" + hex(m.size) + "\"}";
    }
    out += "],\"exec_regions\":[";
    for (size_t i = 0; i < map.execRegions.size(); ++i) {
        const ExecRegion& r = map.execRegions[i];
        if (i) out += ',';
        out += "{\"base\":\"" + hex(r.base) + "\",\"size\":\"" + hex(r.size) + "\",\"protect\":\"" +
               protectName(r.protect) + "\",\"alloc_base\":\"" + hex(r.allocBase) + "\"}";
    }
    out += "],\"core_exports\":[";
    for (size_t i = 0; i < map.coreExports.size(); ++i) {
        if (i) out += ',';
        out += "{\"ord\":" + std::to_string(map.coreExports[i].ord) + ",\"rva\":\"" + hex(map.coreExports[i].rva) +
               "\"}";
    }
    out += "]}";
    return out;
}

AddrRef classify(const MemMap& map, uint64_t addr) {
    if (addr == 0) return {Space::Null, 0, -1, -1};
    if (map.imageSize != 0 && contains(map.imageBase, map.imageSize, addr))
        return {Space::Image, addr - map.imageBase, -1, -1};
    if (contains(OLPAR_ARENA_BASE, OLPAR_ARENA_SIZE, addr)) return {Space::Arena, addr - OLPAR_ARENA_BASE, -1, -1};
    for (size_t i = 0; i < map.modules.size(); ++i) {
        const ModuleInfo& m = map.modules[i];
        if (!contains(m.base, m.size, addr)) continue;
        AddrRef ref{spaceOf(m.role), addr - m.base, -1, static_cast<int32_t>(i)};
        if (m.role == ModuleRole::Core)
            for (const CoreExport& e : map.coreExports)
                if (e.rva == ref.offset) {
                    ref.ord = static_cast<int32_t>(e.ord);
                    break;
                }
        return ref;
    }
    // An exec-region target stays region + offset: nothing inside the region is read.
    for (size_t i = 0; i < map.execRegions.size(); ++i) {
        const ExecRegion& r = map.execRegions[i];
        if (contains(r.base, r.size, addr)) return {Space::Alloc, addr - r.base, -1, static_cast<int32_t>(i)};
    }
#ifdef _WIN32
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<const void*>(addr), &mbi, sizeof mbi) != 0 && mbi.State == MEM_COMMIT &&
        mbi.Type == MEM_PRIVATE) {
        if ((mbi.Protect & kExecutable) != 0)
            return {Space::Alloc, addr - reinterpret_cast<uint64_t>(mbi.BaseAddress), -1, -1};
        return {Space::Heap, 0, -1, -1};
    }
#endif
    return {Space::Other, 0, -1, -1};
}

} // namespace ol::parity
