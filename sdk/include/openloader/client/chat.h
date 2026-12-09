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
 * <openloader/client/chat.h> - Open API client v1.1: chat, the message log
 * and managed WebSocket connections.
 *
 * OL_SERVICE_CHAT (1300):
 *   - typed, coloured lines in the local message log [CH-01]
 *   - a host-side line to one player, in that player's language, queued
 *     around NPC speech [CH-02]
 *   - incoming and outgoing chat filters that observe, consume or rewrite [CH-03]
 *   - chat tabs and filtered history views [CH-04]
 *   - the chat input state [CH-05]
 *   - item links: insert, click and hover listeners, show the tooltip [CH-06]
 *   - stock slash command overrides [CH-07]
 *   - sending chat as the local player [CH-08]
 * OL_SERVICE_WEBSOCKET (1301): managed RFC 6455 client connections [NW-04].
 *
 * DC-1 (no registry, no browser, nothing sent unasked). A WebSocket may only
 * connect to an endpoint the USER set (a string value in the plugin's own
 * config table, named by configKey) or one the SERVER the user joined
 * announced (the ServerPolicy ENDPOINTS record, net.h), or to loopback. The
 * core refuses any other URL with OL_ERR_DENIED and logs one line. There is
 * no default endpoint, no game browser, no lobby list and no registration.
 * Chat text never leaves the machine except through the game's own chat
 * path when the player sends it (CH-08 included).
 *
 * Threads: CHAT is UI-thread only, except sendPlayerLine (game thread of a
 * process that runs the game: single player or host). WEBSOCKET functions
 * are ANY; callbacks run on the thread chosen in deliverOn (ANY = a core
 * network worker).
 */

#ifndef OPENLOADER_SDK_CLIENT_CHAT_H
#define OPENLOADER_SDK_CLIENT_CHAT_H

#include <openloader/client/ui_ext.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_CHAT_VERSION      OL_CLIENT_API_VERSION
#define OL_WEBSOCKET_VERSION OL_CLIENT_API_VERSION

OL_DEFINE_HANDLE(ol_chat_hook);    /* a filter, tab, link listener or command */
OL_DEFINE_HANDLE(ol_chat_tab);
OL_DEFINE_HANDLE(ol_websocket);

/* ---- Events (1300..1399) ------------------------------------------------- */

#define OL_EVENT_CHAT_INPUT 1300u /* ol_event_chat_input: the chat box opened or closed [CH-05] */
#define OL_EVENT_WEBSOCKET  1301u /* ol_event_websocket: a connection changed state */

typedef struct ol_event_chat_input {
    ol_event header;
    uint32_t open;           /* 1 while the player types */
    uint32_t channel;        /* OL_CHAT_CH_* of the input */
} ol_event_chat_input;

typedef enum ol_websocket_state {
    OL_WS_CONNECTING = 1,
    OL_WS_OPEN = 2,
    OL_WS_CLOSING = 3,
    OL_WS_CLOSED = 4,
    OL_WS_FAILED = 5
} ol_websocket_state_t;

typedef struct ol_event_websocket {
    ol_event header;
    ol_websocket socket;
    uint32_t state;          /* OL_WS_* */
    ol_result result;        /* FAILED: why */
} ol_event_websocket;

/* ---- Messages ------------------------------------------------------------ */

typedef enum ol_chat_channel {
    OL_CHAT_CH_SYSTEM = 0,   /* local system lines; never sent */
    OL_CHAT_CH_SAY = 1,      /* the game's normal chat */
    OL_CHAT_CH_WHISPER = 2,
    OL_CHAT_CH_PARTY = 3,
    OL_CHAT_CH_SERVER = 4,   /* lines the server sent */
    OL_CHAT_CH_PLUGIN = 5    /* lines plugins posted */
} ol_chat_channel_t;

typedef enum ol_chat_line_type {
    OL_CHAT_LINE_INFO = 0,
    OL_CHAT_LINE_WARNING = 1,
    OL_CHAT_LINE_ERROR = 2,
    OL_CHAT_LINE_SUCCESS = 3,
    OL_CHAT_LINE_LOOT = 4
} ol_chat_line_type_t;

#define OL_CHAT_DIR_INCOMING 0x1u
#define OL_CHAT_DIR_OUTGOING 0x2u

typedef struct ol_chat_message {
    uint32_t structSize;
    uint32_t direction;      /* OL_CHAT_DIR_* (one bit) */
    uint32_t channel;        /* OL_CHAT_CH_* */
    uint32_t lineType;       /* OL_CHAT_LINE_* */
    ol_color color;          /* 0 = by type */
    uint32_t reserved;
    ol_unit sender;          /* null when unknown or the system */
    char senderName[64];
    char target[64];         /* WHISPER: the other side; else "" */
    const char* text;        /* UTF-8, colour escapes and link markup kept; valid during the call */
} ol_chat_message;

/* Return OL_DECIDE_PASS, OL_DECIDE_CONSUME (drop the line; outgoing: not
 * sent) or OL_DECIDE_HANDLED (the text written to rewrite replaces it; an
 * empty rewrite counts as CONSUME). */
typedef uint32_t (OL_CALL *ol_chat_filter_fn)(const ol_chat_message* message, const ol_uix_text_sink* rewrite,
                                              void* userData) OL_NOEXCEPT_TYPE;

/* ---- Tabs and history [CH-04] -------------------------------------------- */

typedef struct ol_chat_tab_desc {
    uint32_t structSize;
    uint32_t channelMask;    /* bit (1 << OL_CHAT_CH_*) of the lines it shows */
    const char* name;        /* unique per session; start with the plugin id */
    const char* label;       /* text or localization key */
    ol_chat_filter_fn match; /* optional: OL_DECIDE_HANDLED = show in this tab; NULL = by channelMask */
    void* userData;
    uint32_t historyLines;   /* kept per tab, 0 = the core's default (>= 200) */
    uint32_t reserved;
} ol_chat_tab_desc;

typedef struct ol_chat_history_entry {
    uint32_t structSize;
    uint32_t channel;
    uint32_t lineType;
    ol_color color;
    uint64_t timeMs;         /* since the session started */
    char senderName[64];
    char text[512];          /* cut with "..." when longer; read the rest with getHistoryText */
} ol_chat_history_entry;

/* ---- Input state, item links, commands [CH-05, CH-06, CH-07] ------------- */

typedef struct ol_chat_input_state {
    uint32_t structSize;
    uint32_t open;           /* 1 while the chat box has focus */
    uint32_t channel;        /* OL_CHAT_CH_* */
    uint32_t textLength;     /* bytes typed so far */
} ol_chat_input_state;

#define OL_LINK_EV_CLICK 1u
#define OL_LINK_EV_HOVER 2u

typedef struct ol_item_link_event {
    uint32_t structSize;
    uint32_t kind;           /* OL_LINK_EV_* */
    uint64_t linkId;         /* stable for the session */
    ol_unit item;            /* null when the item is not known to this client */
    uint32_t button;         /* CLICK: 1 left, 2 right, 3 middle */
    uint32_t reserved;
} ol_item_link_event;

/* OL_DECIDE_CONSUME stops the stock click or hover behaviour. */
typedef uint32_t (OL_CALL *ol_item_link_fn)(const ol_item_link_event* event, void* userData) OL_NOEXCEPT_TYPE;

#define OL_CHAT_CMD_OVERRIDE_STOCK 0x1u /* replace a stock slash command of the same name [CH-07] */

typedef uint32_t (OL_CALL *ol_chat_command_fn)(const char* args, const ol_uix_text_sink* reply,
                                               void* userData) OL_NOEXCEPT_TYPE;

typedef struct ol_chat_command_desc {
    uint32_t structSize;
    uint32_t flags;          /* OL_CHAT_CMD_* */
    const char* name;        /* without the slash; 1..32 of [a-z0-9_.-] */
    const char* help;        /* one line */
    ol_chat_command_fn handler; /* OL_DECIDE_PASS on an override runs the stock command too */
    void* userData;
} ol_chat_command_desc;

/* ---- The chat table ------------------------------------------------------ */

typedef struct ol_chat_api {
    uint32_t structSize;
    uint32_t version; /* OL_CHAT_VERSION */

    /* [CH-01] A local line; never sent. */
    ol_result (OL_CALL *postLine)(ol_plugin self, uint32_t lineType, ol_color color, const char* text) OL_NOEXCEPT_TYPE;
    /* [CH-02] GAME thread, in a process that runs the game. A line to one
     * player: the text for key in that player's language (the peer language of
     * gameplay/host.h [NW-07]) with {0}..{7} replaced by args; queued until NPC speech of that
     * player ends. OL_ERR_UNSUPPORTED on a joined client. */
    ol_result (OL_CALL *sendPlayerLine)(ol_plugin self, uint32_t playerId, uint32_t lineType, const char* key,
                                        const char* const* args, uint32_t argCount) OL_NOEXCEPT_TYPE;
    /* [CH-08] Send as the local player, through the game's chat path.
     * channel SAY, WHISPER (target = name) or PARTY. Outgoing filters run. */
    ol_result (OL_CALL *send)(ol_plugin self, uint32_t channel, const char* target, const char* text) OL_NOEXCEPT_TYPE;

    /* [CH-03] directionMask = OL_CHAT_DIR_*. Lower priority runs first. */
    ol_result (OL_CALL *addFilter)(ol_plugin self, uint32_t directionMask, int32_t priority, ol_chat_filter_fn callback,
                                   void* userData, ol_chat_hook* outHook) OL_NOEXCEPT_TYPE;

    /* [CH-04] */
    ol_result (OL_CALL *addTab)(ol_plugin self, const ol_chat_tab_desc* desc, ol_chat_tab* outTab) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *removeTab)(ol_plugin self, ol_chat_tab tab) OL_NOEXCEPT_TYPE;
    /* Add a line to an own tab only (not the main log). */
    ol_result (OL_CALL *appendToTab)(ol_plugin self, ol_chat_tab tab, uint32_t lineType, ol_color color,
                                     const char* text) OL_NOEXCEPT_TYPE;
    /* Newest last; tab null = the main log. Array copy-out. */
    ol_result (OL_CALL *enumHistory)(ol_plugin self, ol_chat_tab tab, ol_chat_history_entry* out, uint32_t capacity,
                                     uint32_t* outCount) OL_NOEXCEPT_TYPE;
    /* The full text of history entry index (0 = oldest). */
    ol_result (OL_CALL *getHistoryText)(ol_plugin self, ol_chat_tab tab, uint32_t index,
                                        const ol_uix_text_sink* text) OL_NOEXCEPT_TYPE;

    /* [CH-05] */
    ol_result (OL_CALL *getInputState)(ol_plugin self, ol_chat_input_state* out) OL_NOEXCEPT_TYPE;

    /* [CH-06] Insert a link to item at the input cursor (opens the box). */
    ol_result (OL_CALL *insertItemLink)(ol_plugin self, ol_unit item) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *addItemLinkListener)(ol_plugin self, int32_t priority, ol_item_link_fn callback, void* userData,
                                             ol_chat_hook* outHook) OL_NOEXCEPT_TYPE;
    /* Show the linked item's tooltip at (x, y) until the pointer moves away. */
    ol_result (OL_CALL *showItemLinkTooltip)(ol_plugin self, uint64_t linkId, int32_t x, int32_t y) OL_NOEXCEPT_TYPE;

    /* [CH-07] Slash commands; without OVERRIDE_STOCK a stock name is OL_ERR_CONFLICT. */
    ol_result (OL_CALL *registerCommand)(ol_plugin self, const ol_chat_command_desc* desc,
                                         ol_chat_hook* outHook) OL_NOEXCEPT_TYPE;

    ol_result (OL_CALL *removeHook)(ol_plugin self, ol_chat_hook hook) OL_NOEXCEPT_TYPE;
} ol_chat_api;

/* ---- WebSocket [NW-04] --------------------------------------------------- */

/* Where the endpoint comes from (DC-1). */
typedef enum ol_ws_endpoint_source {
    OL_WS_ENDPOINT_USER_CONFIG = 1, /* the URL is the string at configKey in the plugin's own config table */
    OL_WS_ENDPOINT_SERVER = 2,      /* the joined server's ENDPOINTS record entry named endpointName */
    OL_WS_ENDPOINT_LOOPBACK = 3     /* url must name 127.0.0.0/8 or ::1 */
} ol_ws_endpoint_source_t;

#define OL_WS_FLAG_ALLOW_PLAINTEXT 0x1u /* allow ws:// for LOOPBACK only (OL_ERR_DENIED with any other
                                           source); remote endpoints always use wss:// */
#define OL_WS_FLAG_NO_AUTO_PING    0x2u

typedef void (OL_CALL *ol_ws_open_fn)(ol_websocket socket, const char* subprotocol, void* userData) OL_NOEXCEPT_TYPE;
/* isText 1: data is UTF-8 (validated). Fragments are joined first. */
typedef void (OL_CALL *ol_ws_message_fn)(ol_websocket socket, const void* data, size_t size, int32_t isText,
                                         void* userData) OL_NOEXCEPT_TYPE;
/* code 1006 (no close frame) also covers failures; result says why. */
typedef void (OL_CALL *ol_ws_close_fn)(ol_websocket socket, uint32_t code, const char* reason, ol_result result,
                                       void* userData) OL_NOEXCEPT_TYPE;

typedef struct ol_ws_header {
    const char* name;        /* not Host, Upgrade, Connection, Sec-WebSocket-* or a session-state header */
    const char* value;
} ol_ws_header;

typedef struct ol_ws_connect_desc {
    uint32_t structSize;
    uint32_t endpointSource; /* OL_WS_ENDPOINT_* */
    const char* configKey;   /* USER_CONFIG */
    const char* endpointName;/* SERVER */
    const char* url;         /* LOOPBACK */
    uint32_t flags;          /* OL_WS_FLAG_* */
    uint32_t deliverOn;      /* OL_THREAD_* for the callbacks */
    const char* const* subprotocols;
    uint32_t subprotocolCount;
    uint32_t headerCount;
    const ol_ws_header* headers;
    uint32_t pingIntervalMs; /* 0 = 30000 */
    uint32_t maxMessageBytes;/* 0 = 1 MiB; at most 16 MiB; larger messages close with 1009 */
    uint32_t connectTimeoutMs; /* 0 = 10000 */
    uint32_t reserved;
    ol_ws_open_fn onOpen;
    ol_ws_message_fn onMessage;
    ol_ws_close_fn onClose;
    void* userData;
} ol_ws_connect_desc;

typedef struct ol_ws_status {
    uint32_t structSize;
    uint32_t state;          /* OL_WS_* */
    uint64_t bytesSent;
    uint64_t bytesReceived;
    uint32_t endpointSource;
    uint32_t tlsVerified;    /* 1 when wss:// with a verified certificate chain */
    char host[256];          /* the endpoint's host, for display */
} ol_ws_status;

typedef struct ol_websocket_api {
    uint32_t structSize;
    uint32_t version; /* OL_WEBSOCKET_VERSION */

    /* Start a connection (returns at once). TLS certificates are always
     * verified with the system's trust store; there is no switch to turn it
     * off. OL_ERR_DENIED when the endpoint rule above refuses. Connections
     * close when the plugin unloads; SERVER endpoints also close when the
     * join ends. */
    ol_result (OL_CALL *connect)(ol_plugin self, const ol_ws_connect_desc* desc, ol_websocket* outSocket) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *sendText)(ol_plugin self, ol_websocket socket, const char* text, size_t length) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *sendBinary)(ol_plugin self, ol_websocket socket, const void* data, size_t size) OL_NOEXCEPT_TYPE;
    /* code 1000..4999; reason <= 123 bytes. */
    ol_result (OL_CALL *close)(ol_plugin self, ol_websocket socket, uint32_t code, const char* reason) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *getStatus)(ol_plugin self, ol_websocket socket, ol_ws_status* out) OL_NOEXCEPT_TYPE;
} ol_websocket_api;

#define OL_CHAT_TAB_DESC_V1_SIZE \
    ((uint32_t)(offsetof(ol_chat_tab_desc, reserved) + sizeof(uint32_t)))
#define OL_CHAT_COMMAND_DESC_V1_SIZE \
    ((uint32_t)(offsetof(ol_chat_command_desc, userData) + sizeof(void*)))
#define OL_WS_CONNECT_DESC_V1_SIZE \
    ((uint32_t)(offsetof(ol_ws_connect_desc, userData) + sizeof(void*)))
#define OL_CHAT_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_chat_api, removeHook) + sizeof(void (*)(void))))
#define OL_WEBSOCKET_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_websocket_api, getStatus) + sizeof(void (*)(void))))

/* ---- Layout checks (LP64 and LLP64 agree: no field is a long) --------- */

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(OL_CHAT_TAB_DESC_V1_SIZE == 48u, "ol_chat_tab_desc v1.1 layout changed");
OL_STATIC_ASSERT(OL_CHAT_COMMAND_DESC_V1_SIZE == 40u, "ol_chat_command_desc v1.1 layout changed");
OL_STATIC_ASSERT(OL_WS_CONNECT_DESC_V1_SIZE == 112u, "ol_ws_connect_desc v1.1 layout changed");
OL_STATIC_ASSERT(OL_CHAT_API_V1_SIZE == 128u, "ol_chat_api v1.1 layout changed");
OL_STATIC_ASSERT(OL_WEBSOCKET_API_V1_SIZE == 48u, "ol_websocket_api v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_event_chat_input) == 32u, "ol_event_chat_input v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_event_websocket) == 40u, "ol_event_websocket v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_chat_message) == 168u, "ol_chat_message v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_chat_history_entry) == 600u, "ol_chat_history_entry v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_chat_input_state) == 16u, "ol_chat_input_state v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_item_link_event) == 32u, "ol_item_link_event v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_ws_header) == 16u, "ol_ws_header v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_ws_status) == 288u, "ol_ws_status v1.1 layout changed");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_CLIENT_CHAT_H */
