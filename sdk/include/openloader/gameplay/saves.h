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
 * <openloader/gameplay/saves.h> - Save and load (area 12)
 * [SV-01..04].
 *
 * Character save and load events, per-character plugin data blobs, and
 * save/restore of plugin-specific state within the character file.
 */

#ifndef OPENLOADER_SDK_GAMEPLAY_SAVES_H
#define OPENLOADER_SDK_GAMEPLAY_SAVES_H

#include <openloader/gameplay.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_SAVES_VERSION OL_MAKE_VERSION(1, 0)
#define OL_SERVICE_SAVES (OL_SERVICE_GAMEPLAY + 12u) /* 512 */

/* ---- Event ids (area 12 base = 3072) ------------------------------------- */

#define OL_GAMEPLAY_EV_SAVE  3072u /* notify [SV-01] */
#define OL_GAMEPLAY_EV_LOAD  3073u /* notify [SV-02] */

/* ---- Max plugin data size ------------------------------------------------ */

#define OL_SAVE_DATA_MAX 65536u /* per plugin per character */

/* ---- Events -------------------------------------------------------------- */

typedef struct ol_ev_save {
    ol_gameplay_event header;
    uint32_t playerId;
    uint32_t reserved;
} ol_ev_save;

typedef struct ol_ev_load {
    ol_gameplay_event header;
    uint32_t playerId;
    uint32_t reserved;
} ol_ev_load;

/* ---- The saves table ----------------------------------------------------- */

typedef struct ol_saves_api {
    uint32_t structSize;
    uint32_t version; /* OL_SAVES_VERSION */

    /* The game's thread. Write a plugin data blob to be saved with this
     * character. The blob is keyed by the plugin's id: one blob per plugin
     * per character. [SV-03] */
    ol_result (OL_CALL *setPluginData)(ol_plugin self, ol_game game,
                                       uint32_t playerId,
                                       const void* data,
                                       uint32_t size) OL_NOEXCEPT_TYPE;

    /* The game's thread. Read the plugin's saved blob for this character.
     * size on call = capacity; on return = bytes written. OL_ERR_NOT_FOUND
     * when no data was saved. [SV-03] */
    ol_result (OL_CALL *getPluginData)(ol_plugin self, ol_game game,
                                       uint32_t playerId,
                                       void* buffer, uint32_t capacity,
                                       uint32_t* outSize) OL_NOEXCEPT_TYPE;

    /* The game's thread. Remove the plugin's saved blob. [SV-04] */
    ol_result (OL_CALL *clearPluginData)(ol_plugin self, ol_game game,
                                         uint32_t playerId) OL_NOEXCEPT_TYPE;

    /* The game's thread. Whether this character has saved plugin data. [SV-04] */
    ol_result (OL_CALL *hasPluginData)(ol_plugin self, ol_game game,
                                       uint32_t playerId,
                                       int32_t* outHas) OL_NOEXCEPT_TYPE;
} ol_saves_api;

#define OL_SAVES_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_saves_api, hasPluginData) + sizeof(void (*)(void))))

/* ---- Layout checks (64-bit) ---------------------------------------------- */

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(sizeof(ol_ev_save) == 32u, "ol_ev_save");
OL_STATIC_ASSERT(sizeof(ol_ev_load) == 32u, "ol_ev_load");
OL_STATIC_ASSERT(OL_SAVES_API_V1_SIZE == 40u, "ol_saves_api");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_GAMEPLAY_SAVES_H */
