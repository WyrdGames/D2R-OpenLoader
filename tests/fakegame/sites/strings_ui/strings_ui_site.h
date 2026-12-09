/* SPDX-License-Identifier: MIT
 * Fakegame strings UI sites: the host half's driver functions, for tests.
 *
 * strings_ui_site.cpp holds the "game" half (exported, non-inlined routines
 * that sites/strings_ui/sites.list names) and, when the SDK headers are on
 * the include path, the "host" half: ol_fakegame_strings_ui_backend and the
 * drivers below, which play the game's decision points (build an item or a
 * skill tooltip, look up a missing string, fill character-sheet rows, show
 * or hide a tooltip) through the core hooks the backend was bound to.
 *
 * Game data (deterministic):
 *   items (type 4): 40 has a stock base-roll line for stat 0; 41 has none;
 *                   42 carries stat 500 with plugin description id 1000
 *   skill 36 (Fire Bolt), player (0, 1): base 5, items 2, other 1, final 8
 *   tables: "weapons" row 0, "skills" row 36
 */
#ifndef OL_FAKEGAME_STRINGS_UI_SITE_H
#define OL_FAKEGAME_STRINGS_UI_SITE_H

#include <openloader/host/backend/strings_ui.h>

#ifdef __cplusplus
extern "C" {
#endif

extern const ol_strings_ui_backend ol_fakegame_strings_ui_backend;

#define OL_FAKEGAME_ITEM_STOCK_RANGE 40u
#define OL_FAKEGAME_ITEM_NO_STOCK    41u
#define OL_FAKEGAME_ITEM_PLUGIN_DESC 42u
#define OL_FAKEGAME_SKILL_FIRE_BOLT  36u
#define OL_FAKEGAME_PLUGIN_DESC_ID   1000u

/* Forget the bound hooks, the mask, the modifier key and the widget record. */
void ol_fakegame_strings_ui_reset(void);
/* The modifier key that shows ranges when no plugin votes. */
void ol_fakegame_strings_ui_set_modifier(int32_t down);
uint32_t ol_fakegame_strings_ui_active_mask(void);
uint32_t ol_fakegame_strings_ui_range_vote(void);
int32_t ol_fakegame_strings_ui_bound(void);

/* Build the item tooltip (stat lines worded through formatStat) and return
 * the editor over it; NULL for an unknown item. Valid until the next build. */
const ol_tooltip_editor* ol_fakegame_strings_ui_item_tooltip(uint32_t itemId);
/* Build a skill tooltip and run the skillTooltip decision point on it. */
const ol_tooltip_editor* ol_fakegame_strings_ui_skill_tooltip(uint32_t skillId, ol_unit_ref owner);
/* Text of line index of the last built tooltip ("" past the end). */
const char* ol_fakegame_strings_ui_line_text(uint32_t index);

/* The missingString decision point: OL_DECIDE_* and the text written. */
uint32_t ol_fakegame_strings_ui_missing_string(uint32_t id, const char* key, const char* locale, char* buffer,
                                               size_t capacity);
/* The sheetRows decision point (count 0 when no plugin added rows). */
int32_t ol_fakegame_strings_ui_sheet_rows(uint32_t section, ol_unit_ref unit, ol_sheet_row* rows,
                                          uint32_t capacity, uint32_t* outCount);
/* Open (shown 1) or close a tooltip: the game's rectangle and tooltipShown. */
void ol_fakegame_strings_ui_show_tooltip(uint32_t kind, uint32_t id, ol_unit_ref subject, ol_rect bounds,
                                         int32_t shown);
/* The last setWidgetLongText the host received. */
void ol_fakegame_strings_ui_last_widget(uint64_t* widget, int32_t* tooltip, size_t* length, char* head,
                                        size_t headCapacity);

#ifdef __cplusplus
}
#endif

#endif /* OL_FAKEGAME_STRINGS_UI_SITE_H */
