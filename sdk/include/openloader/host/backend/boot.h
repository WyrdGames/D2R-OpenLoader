/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2026 WyrdGames / D2R-OpenLoader contributors
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

/*
 * <openloader/host/backend/boot.h> - host backend: boot (optional).
 *
 * A host supplies this backend through ol_host_services (trailing field,
 * checked with OL_STRUCT_HAS_FIELD) to provide image-specific stage-1
 * initialisation that the core cannot do generically. When absent the core
 * skips the boot backend callbacks. No function here may throw, longjmp or
 * let an SEH unwind escape; userData is passed unchanged from ol_host_services.
 *
 * Threading: every function is called on the control thread during
 * ol_host_attach, before any frame callback runs.
 */

#ifndef OPENLOADER_SDK_HOST_BACKEND_BOOT_H
#define OPENLOADER_SDK_HOST_BACKEND_BOOT_H

#include <openloader/host/attach.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Called once during ol_host_attach, after the manifest is loaded and
 * attach-time hooks are installed, but before plugins load. The host may
 * perform image-specific initialisation that must happen before any plugin
 * code runs (e.g. TLS setup, exception-handler registration). Return OL_OK
 * to continue; any other value aborts the attach with OL_ERR_INTERNAL (the
 * host logs a reason through the log sink). */
typedef int32_t (OL_CALL *ol_boot_init_fn)(void* userData) OL_NOEXCEPT_TYPE;

/* Called once during ol_host_detach, after all plugins have unloaded and
 * hooks are removed, before the core releases its session state. The host
 * reverses what ol_boot_init_fn did. */
typedef void (OL_CALL *ol_boot_shutdown_fn)(void* userData) OL_NOEXCEPT_TYPE;

typedef struct ol_boot_backend {
    uint32_t structSize;
    uint32_t reserved; /* must be 0 */
    ol_boot_init_fn init;         /* NULL = no boot init */
    ol_boot_shutdown_fn shutdown;  /* NULL = no boot shutdown */
} ol_boot_backend;

#define OL_BOOT_BACKEND_V1_SIZE \
    ((uint32_t)(offsetof(ol_boot_backend, shutdown) + sizeof(ol_boot_shutdown_fn)))

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(OL_BOOT_BACKEND_V1_SIZE == 24u, "ol_boot_backend v1 layout changed");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_HOST_BACKEND_BOOT_H */
