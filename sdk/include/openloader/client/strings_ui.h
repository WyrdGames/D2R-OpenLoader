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
 * <openloader/client/strings_ui.h> - Open API client v1.1: tooltips,
 * strings, text buffers and item display facts.
 *
 * OL_SERVICE_STRINGS_UI (1200).
 *   - stat description formatters: new description ids [TT-01]
 *   - skill tooltip line editing [TT-02]
 *   - stat roll ranges in tooltips: range data, range providers, the shared
 *     "always show ranges" vote [TT-03]
 *   - the game's own wording for one stat line, an item's properties or its
 *     description, for plugin panels [TT-04]
 *   - text out through ol_uix_text_sink: no fixed buffers [TT-05]
 *   - missing-string providers [TT-08]
 *   - the loader's one-range-line rule [TT-11]
 *   - the on-screen tooltip rectangle [TT-12]
 *   - character-sheet rows [UI-02], item art paths [UI-12], skill icons [UI-13]
 *   - a data-table row's HD asset name [DT-06]
 *   - final skill level and skill formula values [WU-09]
 *   - item stat sources, socket contents, affix eligibility [IT-16]
 *   - vendor prices [IT-17], collection state [IT-24]
 *
 * Thread rule: UI thread unless a function says ANY; callbacks run on the
 * UI thread. Item and unit arguments are client_world.h ol_unit handles;
 * tables are ol_table handles; stat, skill and affix ids are data-table row
 * ids. Values are what the client knows (DECLARED facts included).
 */

#ifndef OPENLOADER_SDK_CLIENT_STRINGS_UI_H
#define OPENLOADER_SDK_CLIENT_STRINGS_UI_H

#include <openloader/client/ui_ext.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_STRINGS_UI_VERSION OL_CLIENT_API_VERSION

OL_DEFINE_HANDLE(ol_text_hook); /* one formatter, listener or provider */

/* ---- Events (1200..1299) ------------------------------------------------- */

#define OL_EVENT_TOOLTIP_SHOWN  1200u /* ol_event_tooltip: a tooltip opened or moved */
#define OL_EVENT_TOOLTIP_HIDDEN 1201u /* ol_event_tooltip */

typedef enum ol_tooltip_kind {
    OL_TOOLTIP_ITEM = 1,
    OL_TOOLTIP_SKILL = 2,
    OL_TOOLTIP_WIDGET = 3,   /* hover text of a widget */
    OL_TOOLTIP_UNIT = 4      /* hover line over a unit */
} ol_tooltip_kind_t;

typedef struct ol_event_tooltip {
    ol_event header;
    uint32_t kind;           /* OL_TOOLTIP_* */
    uint32_t id;             /* SKILL: skill id; else 0 */
    ol_unit subject;         /* ITEM: the item; UNIT: the unit; else null */
    ol_rect bounds;          /* viewport pixels [TT-12] */
} ol_event_tooltip;

/* ---- Tooltip lines (item and skill tooltips) [TT-02, TT-03] -------------- */

#define OL_LINE_FLAG_STAT         0x1u /* a stat line (statId/layer/value valid) */
#define OL_LINE_FLAG_PLUGIN       0x2u /* added by a plugin */
#define OL_LINE_FLAG_RANGE        0x4u /* min/max valid */
#define OL_LINE_FLAG_LOADER_RANGE 0x8u /* the loader's own range line [TT-11] */
#define OL_LINE_FLAG_HIDDEN       0x10u

typedef struct ol_tooltip_line {
    uint32_t structSize;
    uint32_t flags;          /* OL_LINE_FLAG_* */
    uint32_t statId;
    uint32_t layer;
    int32_t value;
    int32_t rangeMin;        /* OL_LINE_FLAG_RANGE */
    int32_t rangeMax;
    ol_color color;          /* 0 = the game's colour for the line */
} ol_tooltip_line;

/* The lines of one tooltip being built; valid only during the callback.
 * Indices are 0-based, top to bottom; text is UTF-8 with colour escapes. */
typedef struct ol_tooltip_editor {
    uint32_t structSize;
    uint32_t reserved;
    void* context;
    uint32_t (OL_CALL *count)(void* context) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *getLine)(void* context, uint32_t index, ol_tooltip_line* outInfo,
                                 const ol_uix_text_sink* outText) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *setText)(void* context, uint32_t index, const char* text) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *setColor)(void* context, uint32_t index, ol_color color) OL_NOEXCEPT_TYPE;
    /* Insert before index (index == count appends). info may be NULL. */
    ol_result (OL_CALL *insertLine)(void* context, uint32_t index, const char* text,
                                    const ol_tooltip_line* info) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *removeLine)(void* context, uint32_t index) OL_NOEXCEPT_TYPE;
} ol_tooltip_editor;

typedef struct ol_skill_tooltip_query {
    uint32_t structSize;
    uint32_t skillId;
    uint32_t baseLevel;      /* hard points */
    uint32_t finalLevel;     /* with every bonus [WU-09] */
    uint32_t nextLevel;      /* 1 when the "next level" block is shown */
    uint32_t reserved;
    ol_unit unit;            /* the skill's owner */
} ol_skill_tooltip_query;

typedef uint32_t (OL_CALL *ol_skill_tooltip_fn)(const ol_skill_tooltip_query* query,
                                                const ol_tooltip_editor* lines, void* userData) OL_NOEXCEPT_TYPE;

/* A stat range request for one item stat line [TT-03]. */
typedef struct ol_stat_range_query {
    uint32_t structSize;
    uint32_t statId;
    uint32_t layer;
    int32_t value;           /* the rolled value */
    int32_t rangeMin;        /* what the loader found, or the previous provider's answer */
    int32_t rangeMax;
    uint32_t hasRange;       /* 1 when rangeMin/rangeMax are set */
    uint32_t reserved;
    ol_unit item;
} ol_stat_range_query;

/* Write outMin and outMax and return OL_DECIDE_HANDLED; CONSUME hides the range. */
typedef uint32_t (OL_CALL *ol_stat_range_fn)(const ol_stat_range_query* query, int32_t* outMin, int32_t* outMax,
                                             void* userData) OL_NOEXCEPT_TYPE;

#define OL_RANGE_VOTE_NONE 0u
#define OL_RANGE_VOTE_SHOW 1u /* ranges show without the modifier key while any plugin votes SHOW */
#define OL_RANGE_VOTE_HIDE 2u /* HIDE wins over SHOW */

/* ---- Stat descriptions [TT-01, TT-04] ------------------------------------ */

typedef struct ol_stat_format_query {
    uint32_t structSize;
    uint32_t descId;         /* the description function id being formatted */
    uint32_t statId;
    uint32_t layer;
    int32_t value;
    int32_t value2;          /* the paired value of a two-value stat; 0 otherwise */
    uint32_t context;        /* OL_STAT_CTX_* */
    uint32_t reserved;
    ol_unit item;            /* null outside an item */
} ol_stat_format_query;

#define OL_STAT_CTX_ITEM_TOOLTIP 1u
#define OL_STAT_CTX_CHAR_SHEET   2u
#define OL_STAT_CTX_PLUGIN       3u /* formatStatLine */

/* Write the line to text and return OL_DECIDE_HANDLED. */
typedef uint32_t (OL_CALL *ol_stat_format_fn)(const ol_stat_format_query* query, const ol_uix_text_sink* text,
                                              void* userData) OL_NOEXCEPT_TYPE;

#define OL_STAT_DESC_PLUGIN_FIRST 1000u /* plugin description ids start here */

/* ---- Missing strings [TT-08] --------------------------------------------- */

typedef struct ol_missing_string_query {
    uint32_t structSize;
    uint32_t id;             /* the string id asked for; 0 when looked up by key */
    char key[128];           /* "" when looked up by id */
    char locale[16];
} ol_missing_string_query;

typedef uint32_t (OL_CALL *ol_missing_string_fn)(const ol_missing_string_query* query, const ol_uix_text_sink* text,
                                                 void* userData) OL_NOEXCEPT_TYPE;

/* ---- Character sheet rows [UI-02] ---------------------------------------- */

typedef struct ol_sheet_row {
    uint32_t structSize;
    ol_color labelColor;     /* 0 = default */
    ol_color valueColor;
    uint32_t reserved;
    char label[64];
    char value[64];
} ol_sheet_row;

/* Fill up to capacity rows for unit; set *outCount; return OL_OK. */
typedef ol_result (OL_CALL *ol_sheet_rows_fn)(ol_unit unit, ol_sheet_row* rows, uint32_t capacity, uint32_t* outCount,
                                              void* userData) OL_NOEXCEPT_TYPE;

#define OL_SHEET_SECTION_ATTRIBUTES  1u
#define OL_SHEET_SECTION_RESISTANCES 2u
#define OL_SHEET_SECTION_COMBAT      3u
#define OL_SHEET_SECTION_EXTRA       4u /* a scrollable section the loader adds */

typedef struct ol_sheet_rows_desc {
    uint32_t structSize;
    uint32_t section;        /* OL_SHEET_SECTION_* */
    int32_t priority;        /* lower rows first */
    uint32_t maxRows;        /* the capacity the callback gets (<= 32) */
    ol_sheet_rows_fn callback;
    void* userData;
} ol_sheet_rows_desc;

/* ---- Item display facts [UI-12, UI-13, DT-06, WU-09, IT-16, IT-17, IT-24] - */

typedef struct ol_skill_icon {
    uint32_t structSize;
    uint32_t frame;          /* sprite frame of the normal icon */
    uint32_t frameDisabled;  /* UINT32_MAX = none */
    uint32_t reserved;
    char spritePath[256];    /* VFS path of the sprite sheet */
} ol_skill_icon;

typedef struct ol_skill_level {
    uint32_t structSize;
    uint32_t skillId;
    uint32_t baseLevel;      /* hard points */
    uint32_t itemBonus;      /* from items */
    uint32_t otherBonus;     /* oskills, auras, states */
    uint32_t finalLevel;     /* what the game uses */
} ol_skill_level;

typedef enum ol_stat_source_kind {
    OL_STAT_SRC_BASE = 1,     /* the item type */
    OL_STAT_SRC_AFFIX = 2,    /* prefix or suffix; sourceId = affix row */
    OL_STAT_SRC_UNIQUE = 3,   /* sourceId = unique row */
    OL_STAT_SRC_SET = 4,      /* sourceId = set item row */
    OL_STAT_SRC_SOCKET = 5,   /* sourceId = socketed item's class id; socketIndex valid */
    OL_STAT_SRC_RUNEWORD = 6, /* sourceId = runeword row */
    OL_STAT_SRC_CRAFT = 7,
    OL_STAT_SRC_OTHER = 8
} ol_stat_source_kind_t;

typedef struct ol_item_stat_source {
    uint32_t structSize;
    uint32_t statId;
    uint32_t layer;
    int32_t value;
    uint32_t source;         /* OL_STAT_SRC_* */
    uint32_t sourceId;
    uint32_t socketIndex;    /* SOCKET only; else UINT32_MAX */
    uint32_t reserved;
} ol_item_stat_source;

#define OL_PRICE_SELL   1u /* what a vendor pays the player */
#define OL_PRICE_BUY    2u /* what the player pays */
#define OL_PRICE_REPAIR 3u

#define OL_COLLECTION_TRACKED   0x1u /* the game tracks this item kind */
#define OL_COLLECTION_COLLECTED 0x2u /* the player has it in the collection */
#define OL_COLLECTION_NEW       0x4u /* first find, not yet seen in the collection UI */

typedef struct ol_item_collection {
    uint32_t structSize;
    uint32_t flags;          /* OL_COLLECTION_* */
    uint32_t collectionId;   /* host-defined collection table row; 0 = none */
    uint32_t reserved;
} ol_item_collection;

#define OL_ASSET_ICON   1u /* the inventory art */
#define OL_ASSET_MODEL  2u /* the HD model or sprite asset */
#define OL_ASSET_SOUND  3u
#define OL_ASSET_EFFECT 4u

/* ---- The strings UI table ------------------------------------------------ */

typedef struct ol_strings_ui_api {
    uint32_t structSize;
    uint32_t version; /* OL_STRINGS_UI_VERSION */

    /* -- formatters and providers [TT-01, TT-02, TT-03, TT-08] ------------ */

    /* ANY during OL_PHASE_ATTACH, else UI. descId >= OL_STAT_DESC_PLUGIN_FIRST
     * registers a new description id (data tables may name it); a stock id
     * overrides that id while registered (OL_ERR_CONFLICT when another
     * plugin overrides it). */
    ol_result (OL_CALL *registerStatFormatter)(ol_plugin self, uint32_t descId, ol_stat_format_fn callback,
                                               void* userData, ol_text_hook* outHook) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *addSkillTooltipListener)(ol_plugin self, int32_t priority, ol_skill_tooltip_fn callback,
                                                 void* userData, ol_text_hook* outHook) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *addStatRangeProvider)(ol_plugin self, int32_t priority, ol_stat_range_fn callback,
                                              void* userData, ol_text_hook* outHook) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *addMissingStringProvider)(ol_plugin self, int32_t priority, ol_missing_string_fn callback,
                                                  void* userData, ol_text_hook* outHook) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *addSheetRows)(ol_plugin self, const ol_sheet_rows_desc* desc, ol_text_hook* outHook) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *removeHook)(ol_plugin self, ol_text_hook hook) OL_NOEXCEPT_TYPE;
    /* OL_RANGE_VOTE_*; one vote per plugin, NONE withdraws it. */
    ol_result (OL_CALL *setRangeVote)(ol_plugin self, uint32_t vote) OL_NOEXCEPT_TYPE;
    /* 1 when ranges show now (votes, the loader setting and the modifier key). */
    ol_result (OL_CALL *getRangesShown)(ol_plugin self, int32_t* outShown) OL_NOEXCEPT_TYPE;

    /* -- formatting for plugin panels [TT-04] ----------------------------- */

    ol_result (OL_CALL *formatStatLine)(ol_plugin self, uint32_t statId, uint32_t layer, int32_t value,
                                        ol_unit item, const ol_uix_text_sink* text) OL_NOEXCEPT_TYPE;
    /* Every property line of the item, as its tooltip words them. */
    ol_result (OL_CALL *formatItemProperties)(ol_plugin self, ol_unit item, const ol_uix_text_sink* text) OL_NOEXCEPT_TYPE;
    /* The whole tooltip body. */
    ol_result (OL_CALL *formatItemDescription)(ol_plugin self, ol_unit item, const ol_uix_text_sink* text) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *formatSkillDescription)(ol_plugin self, uint32_t skillId, ol_unit unit,
                                                const ol_uix_text_sink* text) OL_NOEXCEPT_TYPE;
    /* ANY. A string by id or key (localization rules of presentation.h)
     * into a sink: for text longer than a caller buffer [TT-05]. */
    ol_result (OL_CALL *getStringToSink)(ol_plugin self, uint32_t id, const char* key, const char* locale,
                                         const ol_uix_text_sink* text) OL_NOEXCEPT_TYPE;
    /* Set a widget's text or tooltip without a length cap [TT-05]. */
    ol_result (OL_CALL *setWidgetLongText)(ol_plugin self, ol_widget widget, const char* text, size_t length) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *setWidgetLongTooltip)(ol_plugin self, ol_widget widget, const char* text,
                                              size_t length) OL_NOEXCEPT_TYPE;

    /* -- tooltip geometry [TT-12] ----------------------------------------- */

    /* The visible tooltip of kind (0 = any). OL_ERR_NOT_FOUND when none. */
    ol_result (OL_CALL *getTooltipBounds)(ol_plugin self, uint32_t kind, ol_rect* outBounds) OL_NOEXCEPT_TYPE;

    /* -- assets [UI-12, UI-13, DT-06] ------------------------------------- */

    /* The inventory art path the game uses for this item (set and unique
     * art included). Text copy-out. */
    ol_result (OL_CALL *getItemArtPath)(ol_plugin self, ol_unit item, char* buffer, size_t capacity,
                                        size_t* outLength) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *getSkillIcon)(ol_plugin self, uint32_t skillId, ol_skill_icon* out) OL_NOEXCEPT_TYPE;
    /* ANY. The HD asset name of a table row; assetKind = OL_ASSET_*. Text copy-out. */
    ol_result (OL_CALL *getRowAssetName)(ol_plugin self, ol_table table, uint32_t row, uint32_t assetKind,
                                         char* buffer, size_t capacity, size_t* outLength) OL_NOEXCEPT_TYPE;

    /* -- skills [WU-09] --------------------------------------------------- */

    ol_result (OL_CALL *getSkillLevel)(ol_plugin self, ol_unit unit, uint32_t skillId, ol_skill_level* out) OL_NOEXCEPT_TYPE;
    /* Evaluate one formula column of the skill's row ("EDmgMin", "Param3",
     * ...) for unit at level (0 = its final level). */
    ol_result (OL_CALL *evalSkillFormula)(ol_plugin self, ol_unit unit, uint32_t skillId, uint32_t level,
                                          const char* column, int64_t* outValue) OL_NOEXCEPT_TYPE;

    /* -- item facts [IT-16, IT-17, IT-24] --------------------------------- */

    /* Array copy-out; one entry per (stat, source) pair. */
    ol_result (OL_CALL *enumItemStatSources)(ol_plugin self, ol_unit item, ol_item_stat_source* out, uint32_t capacity,
                                             uint32_t* outCount) OL_NOEXCEPT_TYPE;
    /* 1 when the affix may roll on this item's type and level. */
    ol_result (OL_CALL *canAffixRoll)(ol_plugin self, ol_unit item, uint32_t affixId, int32_t* outAllowed) OL_NOEXCEPT_TYPE;
    /* kind = OL_PRICE_*; vendor = the vendor unit, or null for the game's
     * generic price. */
    ol_result (OL_CALL *getItemPrice)(ol_plugin self, ol_unit item, uint32_t kind, ol_unit vendor,
                                      int64_t* outGold) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *getItemCollection)(ol_plugin self, ol_unit item, ol_item_collection* out) OL_NOEXCEPT_TYPE;
} ol_strings_ui_api;

#define OL_TOOLTIP_LINE_V1_SIZE ((uint32_t)sizeof(ol_tooltip_line))
#define OL_SHEET_ROWS_DESC_V1_SIZE \
    ((uint32_t)(offsetof(ol_sheet_rows_desc, userData) + sizeof(void*)))
#define OL_STRINGS_UI_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_strings_ui_api, getItemCollection) + sizeof(void (*)(void))))

/* ---- Layout checks (LP64 and LLP64 agree: no field is a long) --------- */

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(OL_TOOLTIP_LINE_V1_SIZE == 32u, "ol_tooltip_line v1.1 layout changed");
OL_STATIC_ASSERT(OL_SHEET_ROWS_DESC_V1_SIZE == 32u, "ol_sheet_rows_desc v1.1 layout changed");
OL_STATIC_ASSERT(OL_STRINGS_UI_API_V1_SIZE == 208u, "ol_strings_ui_api v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_event_tooltip) == 56u, "ol_event_tooltip v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_tooltip_line) == 32u, "ol_tooltip_line v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_tooltip_editor) == 64u, "ol_tooltip_editor v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_skill_tooltip_query) == 32u, "ol_skill_tooltip_query v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_stat_range_query) == 40u, "ol_stat_range_query v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_stat_format_query) == 40u, "ol_stat_format_query v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_missing_string_query) == 152u, "ol_missing_string_query v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_sheet_row) == 144u, "ol_sheet_row v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_skill_icon) == 272u, "ol_skill_icon v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_skill_level) == 24u, "ol_skill_level v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_item_stat_source) == 32u, "ol_item_stat_source v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_item_collection) == 16u, "ol_item_collection v1.1 layout changed");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_CLIENT_STRINGS_UI_H */
