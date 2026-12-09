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
 * <openloader/host/backend/controller.h> - host backend: controller and
 * extended mouse and keyboard input (client v1.1, optional).
 *
 * Serves <openloader/client/controller.h> (OL_SERVICE_CONTROLLER). The host
 * owns the game's input path; at each decision point (world action, key
 * with text focus, chord, navigation, interact, aim) it calls
 * ol_controller_core_hooks and applies the answer through the game's own
 * input handling. The core keeps the rules (remaps, hints, chords) merged
 * by priority and hands the host the effective tables. Widgets are host ids;
 * units are (type, id) pairs.
 *
 * Threading: UI thread; bindCore on the attach thread. Hooks are called
 * inline with input processing and return quickly. Not a plugin-facing
 * header.
 */

#ifndef OPENLOADER_SDK_HOST_BACKEND_CONTROLLER_H
#define OPENLOADER_SDK_HOST_BACKEND_CONTROLLER_H

#include <openloader/client/controller.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_CONTROLLER_BACKEND_VERSION OL_CLIENT_API_VERSION

typedef struct ol_controller_be_action {
    uint32_t structSize;
    uint32_t kind;           /* OL_WORLD_ACTION_* */
    uint32_t flags;
    uint32_t skillId;
    int32_t worldX;
    int32_t worldY;
    ol_unit_ref target;      /* {0, 0} = a position */
} ol_controller_be_action;

typedef struct ol_controller_be_state {
    uint32_t structSize;
    uint32_t inputMode;      /* OL_INPUT_MODE_* */
    uint32_t padType;
    uint32_t buttons;
    float leftX;
    float leftY;
    float rightX;
    float rightY;
    float leftTrigger;
    float rightTrigger;
    uint64_t focusedWidget;  /* 0 = none */
    ol_unit_ref hovered;
} ol_controller_be_state;

/* One effective remap or hint (the core merged every plugin's rules). */
typedef struct ol_controller_be_rule {
    uint32_t structSize;
    uint32_t from;           /* OL_PAD_* bit */
    uint32_t to;             /* remap: OL_PAD_* bit, 0 = suppress; hint: 0 */
    uint32_t contexts;       /* OL_PAD_CTX_* */
    const char* hintLabel;   /* hint: the resolved label; NULL for a remap */
} ol_controller_be_rule;

typedef struct ol_controller_core_hooks {
    uint32_t structSize;
    uint32_t reserved;
    /* [IN-03] rewrite starts as a copy; returns OL_DECIDE_*. */
    uint32_t (OL_CALL *worldAction)(const ol_controller_be_action* action, ol_controller_be_action* rewrite,
                                    void* coreContext) OL_NOEXCEPT_TYPE;
    /* [IN-02] A key the host would hold back because a text field has
     * focus: OL_INPUT_CONSUME when a plugin took it. */
    uint32_t (OL_CALL *keyInText)(const ol_key_event* event, void* coreContext) OL_NOEXCEPT_TYPE;
    /* [IN-05] */
    void (OL_CALL *inputModeChanged)(uint32_t mode, uint32_t previous, void* coreContext) OL_NOEXCEPT_TYPE;
    void (OL_CALL *padButton)(uint32_t button, uint32_t down, void* coreContext) OL_NOEXCEPT_TYPE;
    /* [IN-06] A chord the core registered with setChords fired. */
    void (OL_CALL *chordFired)(uint32_t chordIndex, void* coreContext) OL_NOEXCEPT_TYPE;
    /* [IN-07] HANDLED: focus goes to *outTarget. */
    uint32_t (OL_CALL *navigate)(uint32_t direction, uint64_t panel, uint64_t from, uint64_t proposed,
                                 uint64_t* outTarget, void* coreContext) OL_NOEXCEPT_TYPE;
    /* [IN-08] */
    uint32_t (OL_CALL *interactScore)(ol_unit_ref candidate, int32_t score, int32_t* outScore,
                                      void* coreContext) OL_NOEXCEPT_TYPE;
    uint32_t (OL_CALL *aim)(uint32_t skillId, float stickX, float stickY, ol_unit_ref proposed, int32_t worldX,
                            int32_t worldY, ol_unit_ref* outTarget, int32_t* outX, int32_t* outY,
                            void* coreContext) OL_NOEXCEPT_TYPE;
    /* [UI-05] */
    void (OL_CALL *stockUiChanged)(const ol_stock_ui_state* state, void* coreContext) OL_NOEXCEPT_TYPE;
    /* [IN-04] */
    void (OL_CALL *skillBindingChanged)(void* coreContext) OL_NOEXCEPT_TYPE;
} ol_controller_core_hooks;

typedef struct ol_controller_backend {
    uint32_t structSize;
    uint32_t reserved; /* must be 0 */

    int32_t (OL_CALL *bindCore)(const ol_controller_core_hooks* hooks, void* coreContext, void* userData) OL_NOEXCEPT_TYPE;
    /* Which decision points to call (bit 0 worldAction, 1 keyInText,
     * 2 navigate, 3 interactScore, 4 aim). */
    int32_t (OL_CALL *setActiveHooks)(uint32_t hookMask, void* userData) OL_NOEXCEPT_TYPE;

    /* [IN-01] */
    int32_t (OL_CALL *getPointerState)(ol_pointer_state* out, void* userData) OL_NOEXCEPT_TYPE;
    /* [IN-04] */
    int32_t (OL_CALL *getSkillBinding)(uint32_t slotKind, uint32_t index, ol_skill_binding* out, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *setSkillBinding)(uint32_t slotKind, uint32_t index, uint32_t skillId, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *enumSkillBindings)(ol_skill_binding* out, uint32_t capacity, uint32_t* outCount,
                                         void* userData) OL_NOEXCEPT_TYPE;
    /* [IN-05] */
    int32_t (OL_CALL *getControllerState)(ol_controller_be_state* out, void* userData) OL_NOEXCEPT_TYPE;
    /* [IN-06] The effective tables, replaced whole on every change. chords:
     * buttons, holdMs and contexts of each chord, by index. */
    int32_t (OL_CALL *setChords)(const ol_chord_desc* chords, uint32_t count, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *setRemaps)(const ol_controller_be_rule* rules, uint32_t count, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *setHints)(const ol_controller_be_rule* rules, uint32_t count, void* userData) OL_NOEXCEPT_TYPE;
    /* [IN-09] Only called when the loader settings allow test input. */
    int32_t (OL_CALL *injectTestInput)(const ol_test_input* input, const ol_controller_be_action* action,
                                       void* userData) OL_NOEXCEPT_TYPE;
    /* [IN-10] OL_BLOCK_* */
    int32_t (OL_CALL *getInputBlock)(uint32_t* outReasons, void* userData) OL_NOEXCEPT_TYPE;
    /* [UI-05] */
    int32_t (OL_CALL *getStockUiState)(ol_stock_ui_state* out, void* userData) OL_NOEXCEPT_TYPE;
} ol_controller_backend;

#define OL_CONTROLLER_CORE_HOOKS_V1_SIZE \
    ((uint32_t)(offsetof(ol_controller_core_hooks, skillBindingChanged) + sizeof(void (*)(void))))
#define OL_CONTROLLER_BACKEND_V1_SIZE \
    ((uint32_t)(offsetof(ol_controller_backend, getStockUiState) + sizeof(void (*)(void))))

/* ---- Layout checks (LP64 and LLP64 agree: no field is a long) --------- */

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(OL_CONTROLLER_CORE_HOOKS_V1_SIZE == 88u, "ol_controller_core_hooks v1.1 layout changed");
OL_STATIC_ASSERT(OL_CONTROLLER_BACKEND_V1_SIZE == 112u, "ol_controller_backend v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_controller_be_action) == 32u, "ol_controller_be_action v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_controller_be_state) == 56u, "ol_controller_be_state v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_controller_be_rule) == 24u, "ol_controller_be_rule v1.1 layout changed");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_HOST_BACKEND_CONTROLLER_H */
