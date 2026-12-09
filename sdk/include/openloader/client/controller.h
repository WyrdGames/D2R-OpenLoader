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
 * <openloader/client/controller.h> - Open API client v1.1: controller and
 * extended mouse and keyboard input.
 *
 * OL_SERVICE_CONTROLLER (1500). Additive to presentation.h's
 * OL_SERVICE_INPUT (key and pointer hooks, hotkeys):
 *   - full pointer state: buttons 1..5, wheel, position [IN-01]
 *   - key hooks that also receive keys while a text box has focus [IN-02]
 *   - world-action decisions: continue, consume or rewrite move, attack,
 *     interact and cast clicks [IN-03]
 *   - skill bindings: left and right skill, hotkey and controller slots [IN-04]
 *   - controller state, focused element, input mode and mode events [IN-05]
 *   - controller chords, button remaps and suppression, button hints [IN-06]
 *   - controller panel navigation decisions [IN-07]
 *   - controller interact priority and aim decisions [IN-08]
 *   - test input for automated tests, off unless the loader settings allow
 *     it [IN-09]
 *   - whether the UI blocks world input now [IN-10]
 *   - which stock UI mode is open and the UI scale [UI-05]
 *
 * Threads: UI thread. Callbacks run on the UI thread, inline with input
 * processing: they must be quick and must not block. Rewrites and
 * synthetic input go through the game's own input path; nothing here
 * writes game memory.
 */

#ifndef OPENLOADER_SDK_CLIENT_CONTROLLER_H
#define OPENLOADER_SDK_CLIENT_CONTROLLER_H

#include <openloader/client/ui_ext.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_CONTROLLER_VERSION OL_CLIENT_API_VERSION

OL_DEFINE_HANDLE(ol_input_rule); /* a chord, remap, suppression, hint or decision hook */

/* ---- Events (1500..1599) ------------------------------------------------- */

#define OL_EVENT_INPUT_MODE        1500u /* ol_event_input_mode [IN-05] */
#define OL_EVENT_CONTROLLER_BUTTON 1501u /* ol_event_pad_button: observe only */
#define OL_EVENT_STOCK_UI_MODE     1502u /* ol_event_stock_ui: the open stock UI changed [UI-05] */
#define OL_EVENT_SKILL_BINDING     1503u /* ol_event: a skill binding changed [IN-04] */

typedef enum ol_input_mode {
    OL_INPUT_MODE_KBM = 1,
    OL_INPUT_MODE_CONTROLLER = 2
} ol_input_mode_t;

typedef struct ol_event_input_mode {
    ol_event header;
    uint32_t mode;           /* OL_INPUT_MODE_* now */
    uint32_t previous;
} ol_event_input_mode;

/* Controller buttons as bits (a stable, layout-neutral numbering). */
#define OL_PAD_A          (1u << 0) /* bottom face button */
#define OL_PAD_B          (1u << 1) /* right */
#define OL_PAD_X          (1u << 2) /* left */
#define OL_PAD_Y          (1u << 3) /* top */
#define OL_PAD_LB         (1u << 4)
#define OL_PAD_RB         (1u << 5)
#define OL_PAD_LT         (1u << 6) /* past the trigger threshold */
#define OL_PAD_RT         (1u << 7)
#define OL_PAD_BACK       (1u << 8)
#define OL_PAD_START      (1u << 9)
#define OL_PAD_LS         (1u << 10) /* stick click */
#define OL_PAD_RS         (1u << 11)
#define OL_PAD_DPAD_UP    (1u << 12)
#define OL_PAD_DPAD_DOWN  (1u << 13)
#define OL_PAD_DPAD_LEFT  (1u << 14)
#define OL_PAD_DPAD_RIGHT (1u << 15)

typedef struct ol_event_pad_button {
    ol_event header;
    uint32_t button;         /* one OL_PAD_* bit */
    uint32_t down;           /* 1 pressed, 0 released */
} ol_event_pad_button;

/* ---- Stock UI mode and scale [UI-05], blocking [IN-10] ------------------- */

typedef enum ol_stock_ui_mode {
    OL_STOCK_UI_NONE = 0,
    OL_STOCK_UI_NPC_MENU = 1,
    OL_STOCK_UI_VENDOR = 2,
    OL_STOCK_UI_TRADE = 3,
    OL_STOCK_UI_STASH = 4,
    OL_STOCK_UI_CUBE = 5,
    OL_STOCK_UI_WAYPOINT = 6,
    OL_STOCK_UI_INVENTORY = 7,
    OL_STOCK_UI_CHARACTER = 8,
    OL_STOCK_UI_SKILL_TREE = 9,
    OL_STOCK_UI_QUEST_LOG = 10,
    OL_STOCK_UI_MERCENARY = 11,
    OL_STOCK_UI_OPTIONS = 12,
    OL_STOCK_UI_DIALOG = 13,  /* NPC speech or a message box */
    OL_STOCK_UI_AUTOMAP = 14
} ol_stock_ui_mode_t;

typedef struct ol_stock_ui_state {
    uint32_t structSize;
    uint32_t primary;        /* OL_STOCK_UI_* in front */
    uint64_t openMask;       /* bit (1 << OL_STOCK_UI_*) of everything open */
    float uiScale;           /* the user's UI scale, 1.0 = 100% */
    uint32_t reserved;
} ol_stock_ui_state;

typedef struct ol_event_stock_ui {
    ol_event header;
    ol_stock_ui_state state;
} ol_event_stock_ui;

#define OL_BLOCK_MENU       0x1u /* a full-screen or modal menu is open */
#define OL_BLOCK_TEXT_INPUT 0x2u /* chat or another text field has focus */
#define OL_BLOCK_PANEL      0x4u /* the pointer is over a panel */
#define OL_BLOCK_LOADING    0x8u
#define OL_BLOCK_CURSOR_ITEM 0x10u

/* ---- Pointer, keys [IN-01, IN-02] ---------------------------------------- */

typedef struct ol_pointer_state {
    uint32_t structSize;
    uint32_t buttons;        /* bit n-1 = button n held, n = 1..5 */
    int32_t x;               /* viewport pixels */
    int32_t y;
    int32_t wheelTotal;      /* accumulated wheel delta this session */
    uint32_t inside;         /* 1 when over the game's client area */
} ol_pointer_state;

#define OL_KEY_HOOK_IN_TEXT 0x1u /* also receive keys while a text field has focus */

typedef struct ol_key_hook_desc {
    uint32_t structSize;
    uint32_t flags;          /* OL_KEY_HOOK_* */
    int32_t priority;        /* lower first; shared order with presentation.h key hooks */
    uint32_t reserved;
    ol_key_fn callback;      /* presentation.h: returns OL_INPUT_PASS or OL_INPUT_CONSUME */
    void* userData;
} ol_key_hook_desc;

/* ---- World actions [IN-03] ----------------------------------------------- */

typedef enum ol_world_action_kind {
    OL_WORLD_ACTION_MOVE = 1,
    OL_WORLD_ACTION_ATTACK = 2,
    OL_WORLD_ACTION_INTERACT = 3, /* NPCs, objects, portals, waypoints */
    OL_WORLD_ACTION_PICKUP = 4,
    OL_WORLD_ACTION_CAST_LEFT = 5,
    OL_WORLD_ACTION_CAST_RIGHT = 6
} ol_world_action_kind_t;

#define OL_WORLD_ACTION_FROM_CONTROLLER 0x1u
#define OL_WORLD_ACTION_HELD            0x2u /* button held, repeated action */
#define OL_WORLD_ACTION_FORCE_STAND     0x4u /* shift-style stand still */

typedef struct ol_world_action {
    uint32_t structSize;
    uint32_t kind;           /* OL_WORLD_ACTION_* */
    uint32_t flags;          /* OL_WORLD_ACTION_* flags */
    uint32_t skillId;        /* CAST_*: the skill; else 0 */
    int32_t worldX;          /* target position, world coordinates as in ol_unit_info.x and .y */
    int32_t worldY;
    ol_unit target;          /* null for a position */
} ol_world_action;

/* PASS: unchanged; CONSUME: dropped; HANDLED: *rewrite (starts as a copy)
 * goes on instead. */
typedef uint32_t (OL_CALL *ol_world_action_fn)(const ol_world_action* action, ol_world_action* rewrite,
                                               void* userData) OL_NOEXCEPT_TYPE;

/* ---- Skill bindings [IN-04] ---------------------------------------------- */

typedef enum ol_skill_slot_kind {
    OL_SKILL_SLOT_LEFT = 1,
    OL_SKILL_SLOT_RIGHT = 2,
    OL_SKILL_SLOT_HOTKEY = 3,     /* index 0..15 */
    OL_SKILL_SLOT_CONTROLLER = 4, /* index = the host's controller slot order */
    OL_SKILL_SLOT_SWAP_LEFT = 5,  /* the other weapon set */
    OL_SKILL_SLOT_SWAP_RIGHT = 6
} ol_skill_slot_kind_t;

typedef struct ol_skill_binding {
    uint32_t structSize;
    uint32_t slotKind;       /* OL_SKILL_SLOT_* */
    uint32_t index;
    uint32_t skillId;        /* 0 = empty */
    uint32_t charges;        /* from an item; 0 = not a charged skill */
    uint32_t reserved;
} ol_skill_binding;

/* ---- Controller [IN-05..IN-08] ------------------------------------------- */

typedef enum ol_pad_type {
    OL_PAD_TYPE_NONE = 0,
    OL_PAD_TYPE_GENERIC = 1,
    OL_PAD_TYPE_XBOX = 2,
    OL_PAD_TYPE_PLAYSTATION = 3,
    OL_PAD_TYPE_SWITCH = 4
} ol_pad_type_t;

typedef struct ol_controller_state {
    uint32_t structSize;
    uint32_t inputMode;      /* OL_INPUT_MODE_* */
    uint32_t padType;        /* OL_PAD_TYPE_* */
    uint32_t buttons;        /* OL_PAD_* held */
    float leftX;             /* -1..1, deadzone applied */
    float leftY;
    float rightX;
    float rightY;
    float leftTrigger;       /* 0..1 */
    float rightTrigger;
    ol_widget focused;       /* the focused UI element; null in the world */
    ol_unit hovered;         /* the unit the controller targets now; null = none */
} ol_controller_state;

/* Contexts a rule applies in (bits). */
#define OL_PAD_CTX_WORLD  0x1u
#define OL_PAD_CTX_PANELS 0x2u
#define OL_PAD_CTX_MENUS  0x4u
#define OL_PAD_CTX_ALL    0x7u

typedef void (OL_CALL *ol_chord_fn)(void* userData) OL_NOEXCEPT_TYPE;

typedef struct ol_chord_desc {
    uint32_t structSize;
    uint32_t buttons;        /* OL_PAD_* that must all be held */
    uint32_t holdMs;         /* 0 = on press */
    uint32_t contexts;       /* OL_PAD_CTX_* */
    const char* name;        /* stable id; the user may rebind it in the settings */
    const char* label;       /* text or key */
    ol_chord_fn callback;
    void* userData;
} ol_chord_desc;

typedef struct ol_pad_remap_desc {
    uint32_t structSize;
    uint32_t from;           /* one OL_PAD_* bit */
    uint32_t to;             /* one OL_PAD_* bit; 0 = suppress */
    uint32_t contexts;       /* OL_PAD_CTX_* */
    int32_t priority;
    uint32_t reserved;
} ol_pad_remap_desc;

typedef struct ol_pad_hint_desc {
    uint32_t structSize;
    uint32_t button;         /* one OL_PAD_* bit */
    uint32_t contexts;       /* OL_PAD_CTX_* */
    int32_t priority;
    const char* label;       /* text or key shown next to the glyph; "" hides the hint */
} ol_pad_hint_desc;

typedef enum ol_nav_direction {
    OL_NAV_UP = 1,
    OL_NAV_DOWN = 2,
    OL_NAV_LEFT = 3,
    OL_NAV_RIGHT = 4,
    OL_NAV_NEXT_TAB = 5,
    OL_NAV_PREV_TAB = 6
} ol_nav_direction_t;

typedef struct ol_nav_query {
    uint32_t structSize;
    uint32_t direction;      /* OL_NAV_* */
    ol_panel panel;
    ol_widget from;
    ol_widget proposed;      /* where the game would go; null = nowhere */
} ol_nav_query;

/* HANDLED: focus goes to *outTarget (a visible, enabled widget). */
typedef uint32_t (OL_CALL *ol_nav_fn)(const ol_nav_query* query, ol_widget* outTarget, void* userData) OL_NOEXCEPT_TYPE;

typedef struct ol_interact_query {
    uint32_t structSize;
    int32_t score;           /* the game's score; higher wins */
    ol_unit candidate;
} ol_interact_query;

/* HANDLED: *outScore replaces the score; CONSUME: never pick the candidate. */
typedef uint32_t (OL_CALL *ol_interact_fn)(const ol_interact_query* query, int32_t* outScore,
                                           void* userData) OL_NOEXCEPT_TYPE;

typedef struct ol_aim_query {
    uint32_t structSize;
    uint32_t skillId;        /* the skill being aimed; 0 = basic attack */
    float stickX;            /* -1..1 */
    float stickY;
    uint32_t reserved;
    ol_unit proposed;        /* the game's target; null = a position */
    int32_t worldX;          /* the game's target position */
    int32_t worldY;
} ol_aim_query;

/* HANDLED: aim at *outTarget (null = keep the position in *outX and *outY). */
typedef uint32_t (OL_CALL *ol_aim_fn)(const ol_aim_query* query, ol_unit* outTarget, int32_t* outX, int32_t* outY,
                                      void* userData) OL_NOEXCEPT_TYPE;

/* ---- Test input [IN-09] -------------------------------------------------- */

typedef enum ol_test_input_kind {
    OL_TEST_INPUT_KEY = 1,     /* key, down */
    OL_TEST_INPUT_POINTER = 2, /* x, y, button, down (button 0 = move) */
    OL_TEST_INPUT_WHEEL = 3,   /* x, y, wheel */
    OL_TEST_INPUT_PAD = 4,     /* button, down */
    OL_TEST_INPUT_ACTION = 5   /* a world action (action) */
} ol_test_input_kind_t;

typedef struct ol_test_input {
    uint32_t structSize;
    uint32_t kind;           /* OL_TEST_INPUT_* */
    uint32_t key;            /* virtual key */
    uint32_t button;
    uint32_t down;
    int32_t x;
    int32_t y;
    int32_t wheel;
    ol_world_action action;
} ol_test_input;

/* ---- The controller table ------------------------------------------------ */

typedef struct ol_controller_api {
    uint32_t structSize;
    uint32_t version; /* OL_CONTROLLER_VERSION */

    /* [IN-01] */
    ol_result (OL_CALL *getPointerState)(ol_plugin self, ol_pointer_state* out) OL_NOEXCEPT_TYPE;
    /* [IN-02] Removed with presentation.h's ol_input_api.removeHook. */
    ol_result (OL_CALL *addKeyHookEx)(ol_plugin self, const ol_key_hook_desc* desc, ol_input_hook* outHook) OL_NOEXCEPT_TYPE;

    /* [IN-03] */
    ol_result (OL_CALL *addWorldActionHook)(ol_plugin self, int32_t priority, ol_world_action_fn callback,
                                            void* userData, ol_input_rule* outRule) OL_NOEXCEPT_TYPE;

    /* [IN-04] Reads are instant; a set goes through the game's own binding
     * request (the server may refuse it). */
    ol_result (OL_CALL *getSkillBinding)(ol_plugin self, uint32_t slotKind, uint32_t index,
                                         ol_skill_binding* out) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *setSkillBinding)(ol_plugin self, uint32_t slotKind, uint32_t index, uint32_t skillId) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *enumSkillBindings)(ol_plugin self, ol_skill_binding* out, uint32_t capacity,
                                           uint32_t* outCount) OL_NOEXCEPT_TYPE;

    /* [IN-05] */
    ol_result (OL_CALL *getControllerState)(ol_plugin self, ol_controller_state* out) OL_NOEXCEPT_TYPE;

    /* [IN-06] */
    ol_result (OL_CALL *registerChord)(ol_plugin self, const ol_chord_desc* desc, ol_input_rule* outRule) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *addRemap)(ol_plugin self, const ol_pad_remap_desc* desc, ol_input_rule* outRule) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *setHint)(ol_plugin self, const ol_pad_hint_desc* desc, ol_input_rule* outRule) OL_NOEXCEPT_TYPE;

    /* [IN-07, IN-08] */
    ol_result (OL_CALL *addNavigationHook)(ol_plugin self, int32_t priority, ol_nav_fn callback, void* userData,
                                           ol_input_rule* outRule) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *addInteractHook)(ol_plugin self, int32_t priority, ol_interact_fn callback, void* userData,
                                         ol_input_rule* outRule) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *addAimHook)(ol_plugin self, int32_t priority, ol_aim_fn callback, void* userData,
                                    ol_input_rule* outRule) OL_NOEXCEPT_TYPE;

    ol_result (OL_CALL *removeRule)(ol_plugin self, ol_input_rule rule) OL_NOEXCEPT_TYPE;

    /* [IN-09] OL_ERR_DENIED unless the loader setting
     * [testing] allow_test_input = true. Queued to the next input frame. */
    ol_result (OL_CALL *injectTestInput)(ol_plugin self, const ol_test_input* input) OL_NOEXCEPT_TYPE;

    /* [IN-10] OL_BLOCK_* now; 0 = world input reaches the game. */
    ol_result (OL_CALL *getInputBlock)(ol_plugin self, uint32_t* outReasons) OL_NOEXCEPT_TYPE;

    /* [UI-05] */
    ol_result (OL_CALL *getStockUiState)(ol_plugin self, ol_stock_ui_state* out) OL_NOEXCEPT_TYPE;
} ol_controller_api;

#define OL_KEY_HOOK_DESC_V1_SIZE \
    ((uint32_t)(offsetof(ol_key_hook_desc, userData) + sizeof(void*)))
#define OL_CHORD_DESC_V1_SIZE \
    ((uint32_t)(offsetof(ol_chord_desc, userData) + sizeof(void*)))
#define OL_PAD_REMAP_DESC_V1_SIZE ((uint32_t)sizeof(ol_pad_remap_desc))
#define OL_PAD_HINT_DESC_V1_SIZE \
    ((uint32_t)(offsetof(ol_pad_hint_desc, label) + sizeof(void*)))
#define OL_TEST_INPUT_V1_SIZE ((uint32_t)sizeof(ol_test_input))
#define OL_CONTROLLER_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_controller_api, getStockUiState) + sizeof(void (*)(void))))

/* ---- Layout checks (LP64 and LLP64 agree: no field is a long) --------- */

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(OL_KEY_HOOK_DESC_V1_SIZE == 32u, "ol_key_hook_desc v1.1 layout changed");
OL_STATIC_ASSERT(OL_CHORD_DESC_V1_SIZE == 48u, "ol_chord_desc v1.1 layout changed");
OL_STATIC_ASSERT(OL_PAD_REMAP_DESC_V1_SIZE == 24u, "ol_pad_remap_desc v1.1 layout changed");
OL_STATIC_ASSERT(OL_PAD_HINT_DESC_V1_SIZE == 24u, "ol_pad_hint_desc v1.1 layout changed");
OL_STATIC_ASSERT(OL_TEST_INPUT_V1_SIZE == 64u, "ol_test_input v1.1 layout changed");
OL_STATIC_ASSERT(OL_CONTROLLER_API_V1_SIZE == 144u, "ol_controller_api v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_event_input_mode) == 32u, "ol_event_input_mode v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_event_pad_button) == 32u, "ol_event_pad_button v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_stock_ui_state) == 24u, "ol_stock_ui_state v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_event_stock_ui) == 48u, "ol_event_stock_ui v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_pointer_state) == 24u, "ol_pointer_state v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_world_action) == 32u, "ol_world_action v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_skill_binding) == 24u, "ol_skill_binding v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_controller_state) == 56u, "ol_controller_state v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_pad_remap_desc) == 24u, "ol_pad_remap_desc v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_nav_query) == 32u, "ol_nav_query v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_interact_query) == 16u, "ol_interact_query v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_aim_query) == 40u, "ol_aim_query v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_test_input) == 64u, "ol_test_input v1.1 layout changed");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_CLIENT_CONTROLLER_H */
