/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ol_mapper/static_tls.h"
#include "ol_mapper/tls_host_abi.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>
#include <cstring>
#include <string>

namespace ol::mapper {

namespace {

constexpr size_t kTebTlsPointerOffset = 0x58;
constexpr ULONG  kThreadBasicInformation = 0;

struct ThreadBasicInformation {
    LONG      ExitStatus;
    void*     TebBaseAddress;
    void*     UniqueProcess;
    void*     UniqueThread;
    ULONG_PTR AffinityMask;
    LONG      Priority;
    LONG      BasePriority;
};

using NtQueryInformationThreadFn = LONG (NTAPI*)(HANDLE, ULONG, void*, ULONG, ULONG*);

struct Host {
    OlTlsHostQueryFn query{nullptr};
    OlTlsHostBindFn  bind{nullptr};
};

Host     g_host;
uint8_t* g_boundImage = nullptr;

bool loadHost(std::string& diagnostic) {
    if (g_host.query) return true;

    wchar_t exePath[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    if (n == 0 || n == MAX_PATH) {
        diagnostic = "static TLS host: executable path unavailable";
        return false;
    }
    std::wstring path(exePath, n);
    path.resize(path.find_last_of(L"\\/") + 1);
    path += OL_TLS_HOST_DLL_NAME;

    HMODULE mod = LoadLibraryW(path.c_str());
    if (!mod) {
        diagnostic = "static TLS host: failed to load ol_tls_host.dll (error " +
                     std::to_string(GetLastError()) + ")";
        return false;
    }
    HMODULE pinned;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN, path.c_str(), &pinned)) {
        diagnostic = "static TLS host: failed to pin ol_tls_host.dll";
        return false;
    }

    auto query = reinterpret_cast<OlTlsHostQueryFn>(
        reinterpret_cast<void*>(GetProcAddress(mod, "ol_tls_host_query")));
    auto bind = reinterpret_cast<OlTlsHostBindFn>(
        reinterpret_cast<void*>(GetProcAddress(mod, "ol_tls_host_bind")));
    if (!query || !bind) {
        diagnostic = "static TLS host: ol_tls_host.dll lacks its exports";
        return false;
    }
    g_host.query = query;
    g_host.bind = bind;
    return true;
}

void* threadTlsBlock(uint8_t* teb, uint32_t index) {
    auto* slots = *reinterpret_cast<void***>(teb + kTebTlsPointerOffset);
    return slots ? slots[index] : nullptr;
}

bool copyIntoExistingThreads(const OlTlsHostInfo& info, std::string& diagnostic) {
    auto query = reinterpret_cast<NtQueryInformationThreadFn>(reinterpret_cast<void*>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread")));
    if (!query) {
        diagnostic = "static TLS host: NtQueryInformationThread unavailable";
        return false;
    }
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        diagnostic = "static TLS host: thread snapshot failed";
        return false;
    }
    const DWORD pid = GetCurrentProcessId();
    THREADENTRY32 te{};
    te.dwSize = sizeof(te);
    for (BOOL more = Thread32First(snap, &te); more; more = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != pid) continue;
        HANDLE th = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, te.th32ThreadID);
        if (!th) continue;
        ThreadBasicInformation tbi{};
        LONG status = query(th, kThreadBasicInformation, &tbi, sizeof(tbi), nullptr);
        CloseHandle(th);
        if (status < 0 || !tbi.TebBaseAddress) continue;
        // A thread without a block yet takes it from the rewritten template when the loader allocates it.
        if (void* block = threadTlsBlock(static_cast<uint8_t*>(tbi.TebBaseAddress), info.tlsIndex))
            std::memcpy(block, info.templateStart, info.capacity);
    }
    CloseHandle(snap);
    return true;
}

} // namespace

StaticTlsResult installStaticTls(uint8_t* imageBase, const TlsLayout& tls) {
    StaticTlsResult r;
    if (g_boundImage) {
        r.diagnostic = "static TLS host already serves another mapped image";
        return r;
    }
    if (!loadHost(r.diagnostic)) return r;

    OlTlsHostInfo info{};
    g_host.query(&info);
    if (info.abiVersion != OL_TLS_HOST_ABI_VERSION) {
        r.diagnostic = "static TLS host: ABI version " + std::to_string(info.abiVersion) +
                       ", expected " + std::to_string(OL_TLS_HOST_ABI_VERSION);
        return r;
    }
    r.diagnostic = checkStaticTlsFit(tls, info.capacity, info.alignment);
    if (!r.diagnostic.empty()) return r;

    auto* tmpl = static_cast<uint8_t*>(info.templateStart);
    std::memcpy(tmpl, imageBase + tls.rawDataRva, tls.rawDataSize);
    std::memset(tmpl + tls.rawDataSize, 0, info.capacity - tls.rawDataSize);

    if (!copyIntoExistingThreads(info, r.diagnostic)) return r;

    std::memcpy(imageBase + tls.indexRva, &info.tlsIndex, sizeof(uint32_t));
    r.ok = true;
    return r;
}

void bindStaticTls(uint8_t* imageBase, const TlsLayout& tls) {
    g_boundImage = imageBase;
    g_host.bind(imageBase, tls.callbacksRva
                               ? reinterpret_cast<const uint64_t*>(imageBase + tls.callbacksRva)
                               : nullptr);
}

void unbindStaticTls() {
    if (g_host.bind) g_host.bind(nullptr, nullptr);
    g_boundImage = nullptr;
}

} // namespace ol::mapper

#endif // _WIN32
