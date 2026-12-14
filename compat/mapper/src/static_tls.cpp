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
using LdrLockLoaderLockFn        = LONG (NTAPI*)(ULONG, ULONG*, ULONG_PTR*);
using LdrUnlockLoaderLockFn      = LONG (NTAPI*)(ULONG, ULONG_PTR);

struct Host {
    OlTlsHostQueryFn      query{nullptr};
    OlTlsHostBindFn       bind{nullptr};
    LdrLockLoaderLockFn   lockLoader{nullptr};
    LdrUnlockLoaderLockFn unlockLoader{nullptr};
};

Host     g_host;
uint8_t* g_boundImage = nullptr;

bool loadHost(std::string& diagnostic) {
    if (g_host.query) return true;

    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    auto lockLoader = reinterpret_cast<LdrLockLoaderLockFn>(
        reinterpret_cast<void*>(GetProcAddress(ntdll, "LdrLockLoaderLock")));
    auto unlockLoader = reinterpret_cast<LdrUnlockLoaderLockFn>(
        reinterpret_cast<void*>(GetProcAddress(ntdll, "LdrUnlockLoaderLock")));
    if (!lockLoader || !unlockLoader) {
        diagnostic = "static TLS host: ntdll lacks the loader lock exports";
        return false;
    }

    // The module holding this code, not the process image: PEB->ImageBaseAddress may name the mapped view.
    HMODULE selfMod = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&loadHost), &selfMod) ||
        !selfMod) {
        diagnostic = "static TLS host: own module not found (error " + std::to_string(GetLastError()) + ")";
        return false;
    }
    wchar_t selfPath[MAX_PATH];
    DWORD n = GetModuleFileNameW(selfMod, selfPath, MAX_PATH);
    if (n == 0 || n == MAX_PATH) {
        diagnostic = "static TLS host: own module path unavailable";
        return false;
    }
    std::wstring path(selfPath, n);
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
    g_host.lockLoader = lockLoader;
    g_host.unlockLoader = unlockLoader;
    g_host.query = query;
    g_host.bind = bind;
    return true;
}

// Plain function without C++ objects: __try cannot share a frame with unwinding.
bool copyBlockGuarded(uint8_t* teb, uint32_t index, const void* src, size_t size) noexcept {
    __try {
        auto* slots = *reinterpret_cast<void***>(teb + kTebTlsPointerOffset);
        // A thread without a block yet takes it from the rewritten template when the loader allocates it.
        if (slots && slots[index])
            std::memcpy(slots[index], src, size);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool copyIntoSuspendedThread(DWORD tid, const OlTlsHostInfo& info,
                             NtQueryInformationThreadFn query, std::string& diagnostic) {
    HANDLE th = OpenThread(THREAD_SUSPEND_RESUME | THREAD_QUERY_LIMITED_INFORMATION, FALSE, tid);
    if (!th) return true;
    bool ok = true;
    if (SuspendThread(th) != static_cast<DWORD>(-1)) {
        DWORD code = 0;
        ThreadBasicInformation tbi{};
        if (GetExitCodeThread(th, &code) && code == STILL_ACTIVE &&
            query(th, kThreadBasicInformation, &tbi, sizeof(tbi), nullptr) >= 0 &&
            tbi.TebBaseAddress) {
            ok = copyBlockGuarded(static_cast<uint8_t*>(tbi.TebBaseAddress), info.tlsIndex,
                                  info.templateStart, info.capacity);
        }
        ResumeThread(th);
    }
    CloseHandle(th);
    // Built after ResumeThread: the suspended thread may hold the heap lock.
    if (!ok)
        diagnostic = "static TLS host: faulted copying the template into thread " + std::to_string(tid);
    return ok;
}

bool copyIntoExistingThreads(const OlTlsHostInfo& info, std::string& diagnostic) {
    auto query = reinterpret_cast<NtQueryInformationThreadFn>(reinterpret_cast<void*>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread")));
    if (!query) {
        diagnostic = "static TLS host: NtQueryInformationThread unavailable";
        return false;
    }
    if (!copyBlockGuarded(reinterpret_cast<uint8_t*>(NtCurrentTeb()), info.tlsIndex,
                          info.templateStart, info.capacity)) {
        diagnostic = "static TLS host: faulted copying the template into the mapping thread";
        return false;
    }
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        diagnostic = "static TLS host: thread snapshot failed";
        return false;
    }
    const DWORD pid = GetCurrentProcessId();
    const DWORD self = GetCurrentThreadId();
    bool ok = true;
    THREADENTRY32 te{};
    te.dwSize = sizeof(te);
    for (BOOL more = Thread32First(snap, &te); ok && more; more = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID == pid && te.th32ThreadID != self)
            ok = copyIntoSuspendedThread(te.th32ThreadID, info, query, diagnostic);
    }
    CloseHandle(snap);
    return ok;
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

    composeStaticTlsTemplate(imageBase, tls, static_cast<uint8_t*>(info.templateStart), info.capacity);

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

LoaderLock::LoaderLock() {
    g_host.lockLoader(0, nullptr, &lockToken_);
}

LoaderLock::~LoaderLock() {
    g_host.unlockLoader(0, lockToken_);
}

void unbindStaticTls() {
    if (g_host.bind) g_host.bind(nullptr, nullptr);
    g_boundImage = nullptr;
}

} // namespace ol::mapper

#endif // _WIN32
