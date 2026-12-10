/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef OL_MAPPER_TLS_HOST_ABI_H
#define OL_MAPPER_TLS_HOST_ABI_H

#include <stdint.h>

#define OL_TLS_HOST_DLL_NAME     L"ol_tls_host.dll"
#define OL_TLS_HOST_ABI_VERSION  1u
#define OL_TLS_HOST_CAPACITY     0x10000u
#define OL_TLS_HOST_ALIGNMENT    16u

#ifdef __cplusplus
extern "C" {
#endif

typedef struct OlTlsHostInfo {
    uint32_t abiVersion;
    uint32_t tlsIndex;
    void*    templateStart;
    uint32_t capacity;
    uint32_t alignment;
} OlTlsHostInfo;

/* Exported by ol_tls_host.dll. Bind with a null-terminated callback array, or nulls to unbind. */
typedef void (*OlTlsHostQueryFn)(OlTlsHostInfo* out);
typedef void (*OlTlsHostBindFn)(void* imageBase, const uint64_t* callbacks);

#ifdef __cplusplus
}
#endif

#endif
