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
 * <openloader/host/backend/input.h> - host backend: input (optional).
 *
 * The host supplies this backend to give the core access to key, pointer
 * and controller state. When absent the core answers OL_ERR_UNSUPPORTED for
 * presentation.h input hooks and hotkey registration.
 *
 * Threading: all input backend calls are on the UI thread only.
 */

#ifndef OPENLOADER_SDK_HOST_BACKEND_INPUT_H
#define OPENLOADER_SDK_HOST_BACKEND_INPUT_H

#include <openloader/host/attach.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Key-state query: returns nonzero when the key is currently held. */
typedef int32_t (OL_CALL *ol_input_is_key_down_fn)(
    uint32_t virtualKey, void* userData) OL_NOEXCEPT_TYPE;

/* Pointer position in client coordinates. Returns OL_OK on success. */
typedef int32_t (OL_CALL *ol_input_get_pointer_fn)(
    int32_t* outX, int32_t* outY, void* userData) OL_NOEXCEPT_TYPE;

/* Register a hotkey callback. The host calls `callback` on the UI thread
 * when the key combination fires. Returns OL_OK and a registration id in
 * *outId. OL_ERR_CONFLICT when already registered. */
typedef void (OL_CALL *ol_input_hotkey_cb)(
    uint32_t hotkeyId, void* callbackData) OL_NOEXCEPT_TYPE;

typedef int32_t (OL_CALL *ol_input_register_hotkey_fn)(
    uint32_t virtualKey, uint32_t modifiers,
    ol_input_hotkey_cb callback, void* callbackData,
    uint32_t* outId, void* userData) OL_NOEXCEPT_TYPE;

typedef int32_t (OL_CALL *ol_input_unregister_hotkey_fn)(
    uint32_t hotkeyId, void* userData) OL_NOEXCEPT_TYPE;

typedef struct ol_input_backend {
    uint32_t structSize;
    uint32_t reserved; /* must be 0 */
    ol_input_is_key_down_fn isKeyDown;         /* NULL = unavailable */
    ol_input_get_pointer_fn getPointer;         /* NULL = unavailable */
    ol_input_register_hotkey_fn registerHotkey; /* NULL = unavailable */
    ol_input_unregister_hotkey_fn unregisterHotkey; /* NULL = unavailable */
} ol_input_backend;

#define OL_INPUT_BACKEND_V1_SIZE \
    ((uint32_t)(offsetof(ol_input_backend, unregisterHotkey) + sizeof(ol_input_unregister_hotkey_fn)))

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(OL_INPUT_BACKEND_V1_SIZE == 40u, "ol_input_backend v1 layout changed");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_HOST_BACKEND_INPUT_H */
