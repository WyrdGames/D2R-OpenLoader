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
 * <openloader/gameplay/registries.h> - Custom registries (area 3)
 * [CB-04..06, IT-01..02].
 *
 * Registration of plugin-defined skill functions, calc codes, states, item
 * types and item properties. Each entry is named; the host resolves names to
 * runtime ids at table load. Registrations happen during ol_plugin_load and
 * are removed when the plugin unloads.
 */

#ifndef OPENLOADER_SDK_GAMEPLAY_REGISTRIES_H
#define OPENLOADER_SDK_GAMEPLAY_REGISTRIES_H

#include <openloader/gameplay.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_REGISTRIES_VERSION OL_MAKE_VERSION(1, 0)
#define OL_SERVICE_REGISTRIES (OL_SERVICE_GAMEPLAY + 3u) /* 503 */

/* ---- Skill function kinds [CB-04] ---------------------------------------- */

#define OL_SKILL_FN_SERVER_DO    0u
#define OL_SKILL_FN_SERVER_START 1u
#define OL_SKILL_FN_CLIENT_DO    2u
#define OL_SKILL_FN_CLIENT_START 3u

typedef int32_t (OL_CALL *ol_skill_function)(
    void* userData, ol_game game, ol_unit_ref caster,
    uint32_t skillId, uint32_t level,
    ol_unit_ref target, int32_t x, int32_t y) OL_NOEXCEPT_TYPE;

/* ---- Missile function kinds [CB-04] -------------------------------------- */

#define OL_MISSILE_FN_SERVER_HIT 0u
#define OL_MISSILE_FN_SERVER_DO  1u
#define OL_MISSILE_FN_CLIENT_HIT 2u
#define OL_MISSILE_FN_CLIENT_DO  3u

typedef int32_t (OL_CALL *ol_missile_function)(
    void* userData, ol_game game, ol_unit_ref missile) OL_NOEXCEPT_TYPE;

/* ---- Calc code callback [CB-05] ------------------------------------------ */

typedef int32_t (OL_CALL *ol_calc_function)(
    void* userData, ol_game game, ol_unit_ref unit,
    uint32_t skillId, uint32_t level) OL_NOEXCEPT_TYPE;

/* ---- Item event callbacks [IT-01] ---------------------------------------- */

#define OL_ITEM_EVENT_ON_HIT   0u
#define OL_ITEM_EVENT_ON_KILL  1u
#define OL_ITEM_EVENT_ON_DEATH 2u

typedef int32_t (OL_CALL *ol_item_event_function)(
    void* userData, ol_game game, ol_unit_ref owner,
    ol_unit_ref other, uint32_t itemId) OL_NOEXCEPT_TYPE;

/* ---- Item property callback [IT-02] -------------------------------------- */

typedef int32_t (OL_CALL *ol_item_property_function)(
    void* userData, ol_game game, uint32_t itemId,
    int32_t param, int32_t* outValue) OL_NOEXCEPT_TYPE;

/* ---- Handles ------------------------------------------------------------- */

OL_DEFINE_HANDLE(ol_registration); /* one registered entry */

/* ---- The registries table ------------------------------------------------ */

typedef struct ol_registries_api {
    uint32_t structSize;
    uint32_t version; /* OL_REGISTRIES_VERSION */

    /* During ol_plugin_load. name: 1..63 of [A-Za-z0-9_.-], unique per kind.
     * outId: the runtime id the data tables may reference by
     * "plugin:<name>". OL_ERR_CONFLICT when the name is taken.
     * OL_ERR_WRONG_PHASE outside load. */

    /* [CB-04] */
    ol_result (OL_CALL *registerSkillFunction)(
        ol_plugin self, uint32_t kind, const char* name,
        ol_skill_function fn, void* userData,
        uint32_t* outId, ol_registration* outReg) OL_NOEXCEPT_TYPE;

    /* [CB-04] */
    ol_result (OL_CALL *registerMissileFunction)(
        ol_plugin self, uint32_t kind, const char* name,
        ol_missile_function fn, void* userData,
        uint32_t* outId, ol_registration* outReg) OL_NOEXCEPT_TYPE;

    /* [CB-05] */
    ol_result (OL_CALL *registerCalcCode)(
        ol_plugin self, const char* name,
        ol_calc_function fn, void* userData,
        uint32_t* outId, ol_registration* outReg) OL_NOEXCEPT_TYPE;

    /* [CB-06] */
    ol_result (OL_CALL *registerState)(
        ol_plugin self, const char* name,
        uint32_t* outId, ol_registration* outReg) OL_NOEXCEPT_TYPE;

    /* [IT-01] */
    ol_result (OL_CALL *registerItemType)(
        ol_plugin self, const char* name, uint32_t code,
        uint32_t* outClassId, ol_registration* outReg) OL_NOEXCEPT_TYPE;

    /* [IT-02] */
    ol_result (OL_CALL *registerItemProperty)(
        ol_plugin self, const char* name,
        ol_item_property_function fn, void* userData,
        uint32_t* outPropertyId, ol_registration* outReg) OL_NOEXCEPT_TYPE;

    /* [IT-01] */
    ol_result (OL_CALL *registerItemEventFunction)(
        ol_plugin self, uint32_t kind, const char* name,
        ol_item_event_function fn, void* userData,
        ol_registration* outReg) OL_NOEXCEPT_TYPE;

    /* ANY. Look up a name registered by any plugin. */
    ol_result (OL_CALL *resolveByName)(ol_plugin self, const char* name,
                                       uint32_t* outId) OL_NOEXCEPT_TYPE;
} ol_registries_api;

#define OL_REGISTRIES_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_registries_api, resolveByName) + sizeof(void (*)(void))))

/* ---- Layout checks (64-bit) ---------------------------------------------- */

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(sizeof(ol_registration) == 8u, "ol_registration");
OL_STATIC_ASSERT(OL_REGISTRIES_API_V1_SIZE == 72u, "ol_registries_api");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_GAMEPLAY_REGISTRIES_H */
