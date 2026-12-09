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
 * <openloader/host/backend/net.h> - host backend: network transport (optional).
 *
 * Direct Join (net.h) asks the HOST to open a connection: the core never opens
 * a socket of its own for it. This backend is the host's side. It carries the
 * connection lifecycle, sends and receives 0xd0 envelopes over whatever
 * transport the host uses, and reports state changes via the callback the core
 * provides at registration.
 *
 * When absent the core reports OL_ERR_UNSUPPORTED for Direct Join and channel
 * operations, and no connection is ever established.
 *
 * Threading: the registration call (setReceiver) happens during attach. Send
 * is ANY. The host calls the receiver callback from any single thread of its
 * own (the core's receiver is thread-safe). State changes may arrive from any
 * thread.
 */

#ifndef OPENLOADER_SDK_HOST_BACKEND_NET_H
#define OPENLOADER_SDK_HOST_BACKEND_NET_H

#include <openloader/host/attach.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The core registers this callback so the host can deliver received envelopes
 * and state changes. `data` is the full 0xd0 envelope including its header;
 * it is valid only during the call. Called from any thread. */
typedef void (OL_CALL *ol_net_receive_fn)(
    const void* data, uint32_t size, void* coreContext) OL_NOEXCEPT_TYPE;

/* Join state values reported by the host. The core maps them to OL_JOIN_*. */
#define OL_NET_STATE_IDLE        0u
#define OL_NET_STATE_CONNECTING  1u
#define OL_NET_STATE_CONNECTED   2u /* TCP established; the core begins the handshake */
#define OL_NET_STATE_CLOSED      3u /* left normally */
#define OL_NET_STATE_FAILED      4u /* connect or transport failure */

typedef void (OL_CALL *ol_net_state_fn)(
    uint32_t state, int32_t result, void* coreContext) OL_NOEXCEPT_TYPE;

/* The core calls setReceiver once during attach. The host stores the callback
 * and coreContext and calls them when data arrives or state changes. The host
 * must not call the receiver after close returns. */
typedef int32_t (OL_CALL *ol_net_set_receiver_fn)(
    ol_net_receive_fn receiver, ol_net_state_fn stateCallback,
    void* coreContext, void* userData) OL_NOEXCEPT_TYPE;

/* Ask the host to connect to host:port. OL_ERR_BUSY when a connection is
 * already in progress. The host reports progress through stateCallback. */
typedef int32_t (OL_CALL *ol_net_connect_fn)(
    const char* host, uint32_t port, uint32_t timeoutMs,
    void* userData) OL_NOEXCEPT_TYPE;

/* Send a full 0xd0 envelope (header + body, already framed). `data` points
 * to the complete envelope; the host copies or sends it before returning.
 * OL_ERR_UNAVAILABLE when not connected. ANY thread. */
typedef int32_t (OL_CALL *ol_net_send_fn)(
    const void* data, uint32_t size, void* userData) OL_NOEXCEPT_TYPE;

/* Close the current connection. The host must not call the receiver or
 * stateCallback after this returns. */
typedef int32_t (OL_CALL *ol_net_close_fn)(void* userData) OL_NOEXCEPT_TYPE;

typedef struct ol_net_backend {
    uint32_t structSize;
    uint32_t reserved; /* must be 0 */
    ol_net_set_receiver_fn setReceiver; /* NULL = unavailable */
    ol_net_connect_fn connect;          /* NULL = unavailable */
    ol_net_send_fn send;                /* NULL = unavailable */
    ol_net_close_fn close;              /* NULL = unavailable */
} ol_net_backend;

#define OL_NET_BACKEND_V1_SIZE \
    ((uint32_t)(offsetof(ol_net_backend, close) + sizeof(ol_net_close_fn)))

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(OL_NET_BACKEND_V1_SIZE == 40u, "ol_net_backend v1 layout changed");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_HOST_BACKEND_NET_H */
