/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "ol_mapper/tls_host_abi.h"

// No CRT, so this file supplies the TLS directory that tlssup would; the template is the reservation.
#pragma section(".tls", read, write)
#pragma comment(linker, "/INCLUDE:_tls_used")

extern "C" {

ULONG _tls_index = 0;

__declspec(allocate(".tls")) alignas(OL_TLS_HOST_ALIGNMENT)
unsigned char _tls_start[OL_TLS_HOST_CAPACITY] = {1};

extern const IMAGE_TLS_DIRECTORY64 _tls_used = {
    reinterpret_cast<ULONGLONG>(_tls_start),
    reinterpret_cast<ULONGLONG>(_tls_start + OL_TLS_HOST_CAPACITY),
    reinterpret_cast<ULONGLONG>(&_tls_index),
    0,
    0,
    IMAGE_SCN_ALIGN_16BYTES,
};

} // extern "C"

namespace {

void* volatile                g_imageBase = nullptr;
const uint64_t* volatile      g_callbacks = nullptr;

using ImageTlsCallback = void (NTAPI*)(void*, DWORD, void*);

} // namespace

extern "C" __declspec(dllexport) void ol_tls_host_query(OlTlsHostInfo* out) {
    out->abiVersion    = OL_TLS_HOST_ABI_VERSION;
    out->tlsIndex      = _tls_index;
    out->templateStart = _tls_start;
    out->capacity      = OL_TLS_HOST_CAPACITY;
    out->alignment     = OL_TLS_HOST_ALIGNMENT;
}

extern "C" __declspec(dllexport) void ol_tls_host_bind(void* imageBase, const uint64_t* callbacks) {
    g_callbacks = nullptr;
    g_imageBase = imageBase;
    g_callbacks = callbacks;
}

extern "C" BOOL WINAPI ol_tls_host_entry(HINSTANCE, DWORD reason, LPVOID) {
    if (reason != DLL_THREAD_ATTACH && reason != DLL_THREAD_DETACH)
        return TRUE;
    const uint64_t* cb = g_callbacks;
    void* base = g_imageBase;
    for (; cb && *cb; ++cb) {
        __try {
            reinterpret_cast<ImageTlsCallback>(static_cast<uintptr_t>(*cb))(base, reason, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
    return TRUE;
}
