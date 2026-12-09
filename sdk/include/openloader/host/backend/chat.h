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
 * <openloader/host/backend/chat.h> - host backend: chat, message log and an
 * optional WebSocket transport (client v1.1, optional).
 *
 * Serves <openloader/client/chat.h> (OL_SERVICE_CHAT, OL_SERVICE_WEBSOCKET).
 * The host owns the game's chat path and message log; the core runs the
 * plugins' filters, tabs, link listeners and commands at the decision
 * points the host reports through ol_chat_core_hooks.
 *
 * WebSocket: the transport slots are optional. When they are NULL the core
 * uses its own RFC 6455 client (system TLS on Windows). Either way the CORE
 * applies the DC-1 endpoint rule (user-configured, server-announced or
 * loopback only) BEFORE a transport is asked to connect; a host transport
 * must verify TLS certificates and must not add endpoints, session state or
 * headers of its own. Nothing here registers with a browser or registry.
 *
 * Threading: chat slots are UI thread (sendPlayerLine: game thread);
 * bindCore on the attach thread; WebSocket slots ANY, and the host calls
 * the transport callbacks from any one thread per connection.
 * Not a plugin-facing header.
 */

#ifndef OPENLOADER_SDK_HOST_BACKEND_CHAT_H
#define OPENLOADER_SDK_HOST_BACKEND_CHAT_H

#include <openloader/client/chat.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_CHAT_BACKEND_VERSION OL_CLIENT_API_VERSION

/* A chat line as the host reports it. */
typedef struct ol_chat_be_message {
    uint32_t structSize;
    uint32_t direction;      /* OL_CHAT_DIR_* */
    uint32_t channel;        /* OL_CHAT_CH_* */
    uint32_t lineType;       /* OL_CHAT_LINE_* */
    ol_color color;
    uint32_t reserved;
    ol_unit_ref sender;      /* {0, 0} when unknown */
    const char* senderName;  /* valid during the call */
    const char* target;
    const char* text;
} ol_chat_be_message;

typedef struct ol_chat_core_hooks {
    uint32_t structSize;
    uint32_t reserved;
    /* [CH-03, CH-04] Every line before it is shown (incoming) or sent
     * (outgoing). OL_DECIDE_CONSUME drops it; HANDLED: rewrite holds the new
     * text. The core also files the line into plugin tabs. */
    uint32_t (OL_CALL *message)(const ol_chat_be_message* message, const ol_uix_text_sink* rewrite,
                                void* coreContext) OL_NOEXCEPT_TYPE;
    /* [CH-05] The chat box opened (1) or closed (0). */
    void (OL_CALL *inputState)(uint32_t open, uint32_t channel, void* coreContext) OL_NOEXCEPT_TYPE;
    /* [CH-06] OL_DECIDE_CONSUME stops the stock behaviour. */
    uint32_t (OL_CALL *itemLink)(uint32_t kind, uint64_t linkId, ol_unit_ref item, uint32_t button,
                                 void* coreContext) OL_NOEXCEPT_TYPE;
    /* [CH-07] A slash command the core registered with registerCommand:
     * OL_DECIDE_PASS on an override lets the stock command run too. */
    uint32_t (OL_CALL *command)(const char* name, const char* args, const ol_uix_text_sink* reply,
                                void* coreContext) OL_NOEXCEPT_TYPE;
} ol_chat_core_hooks;

/* WebSocket transport callbacks the core hands to connect. */
typedef struct ol_chat_ws_events {
    uint32_t structSize;
    uint32_t reserved;
    void* coreContext;
    void (OL_CALL *opened)(uint64_t connection, const char* subprotocol, void* coreContext) OL_NOEXCEPT_TYPE;
    void (OL_CALL *message)(uint64_t connection, const void* data, size_t size, int32_t isText,
                            void* coreContext) OL_NOEXCEPT_TYPE;
    void (OL_CALL *closed)(uint64_t connection, uint32_t code, const char* reason, int32_t result,
                           void* coreContext) OL_NOEXCEPT_TYPE;
} ol_chat_ws_events;

/* A connection request after the core applied the DC-1 rule: url is final. */
typedef struct ol_chat_ws_request {
    uint32_t structSize;
    uint32_t flags;          /* OL_WS_FLAG_* */
    const char* url;
    const char* const* subprotocols;
    uint32_t subprotocolCount;
    uint32_t headerCount;
    const ol_ws_header* headers;
    uint32_t pingIntervalMs;
    uint32_t maxMessageBytes;
    uint32_t connectTimeoutMs;
    uint32_t reserved;
} ol_chat_ws_request;

typedef struct ol_chat_backend {
    uint32_t structSize;
    uint32_t reserved; /* must be 0 */

    int32_t (OL_CALL *bindCore)(const ol_chat_core_hooks* hooks, void* coreContext, void* userData) OL_NOEXCEPT_TYPE;
    /* Which decision points to call (bit 0 message, 1 itemLink, 2 command). */
    int32_t (OL_CALL *setActiveHooks)(uint32_t hookMask, void* userData) OL_NOEXCEPT_TYPE;

    /* [CH-01] */
    int32_t (OL_CALL *postLine)(uint32_t lineType, ol_color color, const char* text, void* userData) OL_NOEXCEPT_TYPE;
    /* [CH-02] game thread of a process that runs the game. text is already
     * in the player's language. */
    int32_t (OL_CALL *sendPlayerLine)(uint32_t playerId, uint32_t lineType, const char* text, void* userData) OL_NOEXCEPT_TYPE;
    /* [CH-08] through the game's chat path. */
    int32_t (OL_CALL *send)(uint32_t channel, const char* target, const char* text, void* userData) OL_NOEXCEPT_TYPE;

    /* [CH-04] The host shows the tab; lines arrive with appendToTab. */
    int32_t (OL_CALL *addTab)(const char* name, const char* label, uint64_t* outTabId, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *removeTab)(uint64_t tabId, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *appendToTab)(uint64_t tabId, uint32_t lineType, ol_color color, const char* text,
                                   void* userData) OL_NOEXCEPT_TYPE;

    /* [CH-05] */
    int32_t (OL_CALL *getInputState)(ol_chat_input_state* out, void* userData) OL_NOEXCEPT_TYPE;
    /* [CH-06] */
    int32_t (OL_CALL *insertItemLink)(ol_unit_ref item, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *showItemLinkTooltip)(uint64_t linkId, int32_t x, int32_t y, void* userData) OL_NOEXCEPT_TYPE;
    /* [CH-07] The host routes /name to the command hook (override = replace
     * a stock command). */
    int32_t (OL_CALL *addCommand)(const char* name, int32_t overrideStock, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *removeCommand)(const char* name, void* userData) OL_NOEXCEPT_TYPE;

    /* [NW-04] Optional transport; all four NULL = the core's own. */
    int32_t (OL_CALL *wsConnect)(const ol_chat_ws_request* request, const ol_chat_ws_events* events,
                                 uint64_t* outConnection, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *wsSend)(uint64_t connection, const void* data, size_t size, int32_t isText,
                              void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *wsClose)(uint64_t connection, uint32_t code, const char* reason, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *wsGetTlsVerified)(uint64_t connection, int32_t* outVerified, void* userData) OL_NOEXCEPT_TYPE;
} ol_chat_backend;

#define OL_CHAT_CORE_HOOKS_V1_SIZE \
    ((uint32_t)(offsetof(ol_chat_core_hooks, command) + sizeof(void (*)(void))))
#define OL_CHAT_WS_REQUEST_V1_SIZE \
    ((uint32_t)(offsetof(ol_chat_ws_request, reserved) + sizeof(uint32_t)))
#define OL_CHAT_BACKEND_V1_SIZE \
    ((uint32_t)(offsetof(ol_chat_backend, wsGetTlsVerified) + sizeof(void (*)(void))))

/* ---- Layout checks (LP64 and LLP64 agree: no field is a long) --------- */

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(OL_CHAT_CORE_HOOKS_V1_SIZE == 40u, "ol_chat_core_hooks v1.1 layout changed");
OL_STATIC_ASSERT(OL_CHAT_WS_REQUEST_V1_SIZE == 56u, "ol_chat_ws_request v1.1 layout changed");
OL_STATIC_ASSERT(OL_CHAT_BACKEND_V1_SIZE == 144u, "ol_chat_backend v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_chat_be_message) == 56u, "ol_chat_be_message v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_chat_ws_events) == 40u, "ol_chat_ws_events v1.1 layout changed");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_HOST_BACKEND_CHAT_H */
