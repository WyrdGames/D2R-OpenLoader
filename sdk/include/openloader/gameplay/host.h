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
 * <openloader/gameplay/host.h> - Host gameplay functions (area 9)
 * [NW-02..03, NW-07, SG-04..05, SG-18, SG-20].
 *
 * Chat event and action (EV_CHAT, id 6), drop-player action, game creation
 * parameters, server settings queries, gameplay-context logging and backend
 * dispatch. The EV_CHAT payload is byte-exact with the aligned game server
 * SDK.
 */

#ifndef OPENLOADER_SDK_GAMEPLAY_HOST_H
#define OPENLOADER_SDK_GAMEPLAY_HOST_H

#include <openloader/gameplay.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_HOST_GAMEPLAY_VERSION OL_MAKE_VERSION(1, 0)
#define OL_SERVICE_HOST_GAMEPLAY (OL_SERVICE_GAMEPLAY + 9u) /* 509 */

/* ---- Chat text limit ----------------------------------------------------- */

#define OL_GAMEPLAY_TEXT_MAX 256u /* bytes of a text array, with its NUL */

/* ---- Event ids ----------------------------------------------------------- */

/* id 6 is the aligned-SDK slot reserved in gameplay.h (6..14). */
#define OL_GAMEPLAY_EV_CHAT 6u /* decision (modify, veto) [NW-02] */

/* Area 9 base = 2304. */
#define OL_GAMEPLAY_EV_GAME_SETTINGS 2304u /* notify [SG-04] */

/* ---- Action ids ---------------------------------------------------------- */

#define OL_GAMEPLAY_ACT_SEND_CHAT    2304u /* [NW-03] */
#define OL_GAMEPLAY_ACT_DROP_PLAYER  2305u /* [NW-07] */

/* ---- Chat event (id 6, byte-exact with d2rgs_ev_chat) -------------------- */

typedef struct ol_ev_chat {
    ol_gameplay_event header;
    uint32_t playerId;
    uint32_t kind;    /* the client message's chat type, as sent */
    uint32_t len;     /* bytes of text, 1..255 */
    uint32_t reserved;
    char text[OL_GAMEPLAY_TEXT_MAX]; /* NUL-terminated */
} ol_ev_chat;

typedef struct ol_chat_out {
    ol_gameplay_out out;
    uint32_t len;     /* 1..255 */
    uint32_t reserved;
    char text[OL_GAMEPLAY_TEXT_MAX]; /* NUL-terminated; no byte below 0x20 */
} ol_chat_out;

/* ---- Game creation settings (notify) ------------------------------------- */

typedef struct ol_ev_game_settings {
    ol_gameplay_event header;
    uint32_t maxPlayers;
    uint32_t reserved;
} ol_ev_game_settings;

/* ---- Action requests ----------------------------------------------------- */

typedef struct ol_act_send_chat {
    uint32_t structSize;
    uint32_t actionId;  /* OL_GAMEPLAY_ACT_SEND_CHAT */
    uint32_t playerId;  /* 0 = broadcast to all players */
    uint32_t len;       /* 1..255 */
    char text[OL_GAMEPLAY_TEXT_MAX];
} ol_act_send_chat;

typedef struct ol_act_drop_player {
    uint32_t structSize;
    uint32_t actionId;  /* OL_GAMEPLAY_ACT_DROP_PLAYER */
    uint32_t playerId;
    uint32_t reason;    /* OL_LEAVE_PLUGIN */
} ol_act_drop_player;

/* ---- Server settings view ------------------------------------------------ */

typedef struct ol_server_settings {
    uint32_t structSize;
    uint32_t maxPlayers;
    uint32_t gameFlags;   /* OL_GAME_* */
    uint32_t difficulty;  /* OL_DIFFICULTY_* */
    uint32_t reserved[2];
} ol_server_settings;

/* ---- The host gameplay table --------------------------------------------- */

typedef struct ol_host_gameplay_api {
    uint32_t structSize;
    uint32_t version; /* OL_HOST_GAMEPLAY_VERSION */

    /* The game's thread. [SG-05] */
    ol_result (OL_CALL *getServerSettings)(ol_plugin self, ol_game game,
                                           ol_server_settings* out) OL_NOEXCEPT_TYPE;

    /* The game's thread. Gameplay-context log. [SG-18] */
    void (OL_CALL *gameLog)(ol_plugin self, ol_game game, int32_t level,
                            const char* text) OL_NOEXCEPT_TYPE;

    /* The game's thread. The name of the gameplay backend. [SG-20] */
    ol_result (OL_CALL *getBackendName)(ol_plugin self, ol_game game,
                                        char* buffer, size_t capacity,
                                        size_t* outLength) OL_NOEXCEPT_TYPE;
} ol_host_gameplay_api;

#define OL_HOST_GAMEPLAY_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_host_gameplay_api, getBackendName) + sizeof(void (*)(void))))

/* ---- Layout checks (64-bit) ---------------------------------------------- */

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(sizeof(ol_ev_chat) == 296u && offsetof(ol_ev_chat, text) == 40u, "ol_ev_chat");
OL_STATIC_ASSERT(sizeof(ol_chat_out) == 272u && offsetof(ol_chat_out, text) == 16u, "ol_chat_out");
OL_STATIC_ASSERT(sizeof(ol_ev_game_settings) == 32u, "ol_ev_game_settings");
OL_STATIC_ASSERT(sizeof(ol_act_send_chat) == 272u, "ol_act_send_chat");
OL_STATIC_ASSERT(sizeof(ol_act_drop_player) == 16u, "ol_act_drop_player");
OL_STATIC_ASSERT(sizeof(ol_server_settings) == 24u, "ol_server_settings");
OL_STATIC_ASSERT(OL_HOST_GAMEPLAY_API_V1_SIZE == 32u, "ol_host_gameplay_api");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_GAMEPLAY_HOST_H */
