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
 * <openloader/host/backend/strings_ui.h> - host backend: tooltips, text and
 * item display facts (client v1.1, optional).
 *
 * Serves <openloader/client/strings_ui.h> (OL_SERVICE_STRINGS_UI). The host
 * builds tooltips and formats text with the game's own rules; at each
 * decision point (stat description, skill tooltip, stat range, missing
 * string, character-sheet rows) it calls ol_strings_ui_core_hooks and the
 * core runs the plugins' chain. Text always travels through
 * ol_uix_text_sink, so no side has a fixed buffer [TT-05]. Units and items
 * are (type, id) pairs (ol_unit_ref); data tables are named.
 *
 * Threading: UI thread, except bindCore (attach thread) and getRowAssetName
 * (ANY). Not a plugin-facing header.
 */

#ifndef OPENLOADER_SDK_HOST_BACKEND_STRINGS_UI_H
#define OPENLOADER_SDK_HOST_BACKEND_STRINGS_UI_H

#include <openloader/client/strings_ui.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_STRINGS_UI_BACKEND_VERSION OL_CLIENT_API_VERSION

typedef struct ol_strings_ui_core_hooks {
    uint32_t structSize;
    uint32_t reserved;
    /* [TT-01] A stat line with description id descId: OL_DECIDE_HANDLED when
     * a plugin wrote text; PASS = the host's own wording. */
    uint32_t (OL_CALL *formatStat)(uint32_t descId, uint32_t statId, uint32_t layer, int32_t value, int32_t value2,
                                   uint32_t context, ol_unit_ref item, const ol_uix_text_sink* text,
                                   void* coreContext) OL_NOEXCEPT_TYPE;
    /* [TT-02] Before a skill tooltip shows; lines is the host's editor. */
    void (OL_CALL *skillTooltip)(uint32_t skillId, uint32_t baseLevel, uint32_t finalLevel, uint32_t nextLevel,
                                 ol_unit_ref owner, const ol_tooltip_editor* lines, void* coreContext) OL_NOEXCEPT_TYPE;
    /* [TT-03] A range for one item stat line; ioMin and ioMax hold the host's
     * answer (hasRange says whether there is one). Returns OL_DECIDE_*. */
    uint32_t (OL_CALL *statRange)(ol_unit_ref item, uint32_t statId, uint32_t layer, int32_t value, int32_t hasRange,
                                  int32_t* ioMin, int32_t* ioMax, void* coreContext) OL_NOEXCEPT_TYPE;
    /* [TT-08] A missing string (id 0 = by key). HANDLED: use text. */
    uint32_t (OL_CALL *missingString)(uint32_t id, const char* key, const char* locale, const ol_uix_text_sink* text,
                                      void* coreContext) OL_NOEXCEPT_TYPE;
    /* [UI-02] Rows for one section of the character sheet. */
    ol_result (OL_CALL *sheetRows)(uint32_t section, ol_unit_ref unit, ol_sheet_row* rows, uint32_t capacity,
                                   uint32_t* outCount, void* coreContext) OL_NOEXCEPT_TYPE;
    /* [TT-12] A tooltip opened (shown 1) or closed (0). */
    void (OL_CALL *tooltipShown)(uint32_t kind, uint32_t id, ol_unit_ref subject, ol_rect bounds, int32_t shown,
                                 void* coreContext) OL_NOEXCEPT_TYPE;
} ol_strings_ui_core_hooks;

typedef struct ol_strings_ui_backend {
    uint32_t structSize;
    uint32_t reserved; /* must be 0 */

    int32_t (OL_CALL *bindCore)(const ol_strings_ui_core_hooks* hooks, void* coreContext, void* userData) OL_NOEXCEPT_TYPE;
    /* Which decision points to call at all (bit 0 formatStat, 1 skillTooltip,
     * 2 statRange, 3 missingString, 4 sheetRows); the core sets bits as
     * plugins register. Range display: OL_RANGE_VOTE_* result of the votes. */
    int32_t (OL_CALL *setActiveHooks)(uint32_t hookMask, uint32_t rangeVote, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *getRangesShown)(int32_t* outShown, void* userData) OL_NOEXCEPT_TYPE;

    /* [TT-04, TT-05] */
    int32_t (OL_CALL *formatStatLine)(uint32_t statId, uint32_t layer, int32_t value, ol_unit_ref item,
                                      const ol_uix_text_sink* text, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *formatItemProperties)(ol_unit_ref item, const ol_uix_text_sink* text, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *formatItemDescription)(ol_unit_ref item, const ol_uix_text_sink* text, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *formatSkillDescription)(uint32_t skillId, ol_unit_ref unit, const ol_uix_text_sink* text,
                                              void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *setWidgetLongText)(uint64_t widget, int32_t tooltip, const char* text, size_t length,
                                         void* userData) OL_NOEXCEPT_TYPE;

    /* [TT-12] */
    int32_t (OL_CALL *getTooltipBounds)(uint32_t kind, ol_rect* outBounds, void* userData) OL_NOEXCEPT_TYPE;

    /* [UI-12, UI-13, DT-06] */
    int32_t (OL_CALL *getItemArtPath)(ol_unit_ref item, char* buffer, size_t capacity, size_t* outLength,
                                      void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *getSkillIcon)(uint32_t skillId, ol_skill_icon* out, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *getRowAssetName)(const char* table, uint32_t row, uint32_t assetKind, char* buffer,
                                       size_t capacity, size_t* outLength, void* userData) OL_NOEXCEPT_TYPE;

    /* [WU-09] */
    int32_t (OL_CALL *getSkillLevel)(ol_unit_ref unit, uint32_t skillId, ol_skill_level* out, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *evalSkillFormula)(ol_unit_ref unit, uint32_t skillId, uint32_t level, const char* column,
                                        int64_t* outValue, void* userData) OL_NOEXCEPT_TYPE;

    /* [IT-16, IT-17, IT-24] */
    int32_t (OL_CALL *enumItemStatSources)(ol_unit_ref item, ol_item_stat_source* out, uint32_t capacity,
                                           uint32_t* outCount, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *canAffixRoll)(ol_unit_ref item, uint32_t affixId, int32_t* outAllowed, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *getItemPrice)(ol_unit_ref item, uint32_t kind, ol_unit_ref vendor, int64_t* outGold,
                                    void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *getItemCollection)(ol_unit_ref item, ol_item_collection* out, void* userData) OL_NOEXCEPT_TYPE;
} ol_strings_ui_backend;

#define OL_STRINGS_UI_CORE_HOOKS_V1_SIZE \
    ((uint32_t)(offsetof(ol_strings_ui_core_hooks, tooltipShown) + sizeof(void (*)(void))))
#define OL_STRINGS_UI_BACKEND_V1_SIZE \
    ((uint32_t)(offsetof(ol_strings_ui_backend, getItemCollection) + sizeof(void (*)(void))))

/* ---- Layout checks (LP64 and LLP64 agree: no field is a long) --------- */

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(OL_STRINGS_UI_CORE_HOOKS_V1_SIZE == 56u, "ol_strings_ui_core_hooks v1.1 layout changed");
OL_STATIC_ASSERT(OL_STRINGS_UI_BACKEND_V1_SIZE == 152u, "ol_strings_ui_backend v1.1 layout changed");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_HOST_BACKEND_STRINGS_UI_H */
