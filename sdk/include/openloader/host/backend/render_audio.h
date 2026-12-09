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
 * <openloader/host/backend/render_audio.h> - host backend: renderer, camera
 * and mixer (client v1.1, optional).
 *
 * Serves <openloader/client/render_audio.h> (OL_SERVICE_RENDER,
 * OL_SERVICE_AUDIO). The core keeps every plugin's override records, merges
 * them by priority and hands the host only the EFFECTIVE values (and the
 * user's values again when the last record goes). Decision points (unit
 * assets, item colours, sounds) call ol_render_audio_core_hooks. Units are
 * (type, id) pairs; images are the host's overlay image ids.
 *
 * Threading: render slots and hooks on the UI (render) thread, mixer slots
 * on the UI thread; bindCore on the attach thread; getStats, getSettings,
 * getVolumes, getSoundTableInfo ANY. Not a plugin-facing header.
 */

#ifndef OPENLOADER_SDK_HOST_BACKEND_RENDER_AUDIO_H
#define OPENLOADER_SDK_HOST_BACKEND_RENDER_AUDIO_H

#include <openloader/client/render_audio.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_RENDER_AUDIO_BACKEND_VERSION OL_CLIENT_API_VERSION

/* The effective camera: fields 0 = the user's camera. */
typedef struct ol_render_be_camera {
    uint32_t structSize;
    uint32_t fields;         /* OL_CAMERA_* */
    float zoom;
    float pitchDegrees;
    float fovDegrees;
    float offsetX;
    float offsetY;
    uint32_t reserved;
    ol_unit_ref follow;      /* {0, 0} = the local player */
} ol_render_be_camera;

typedef struct ol_render_be_unit_effect {
    uint32_t structSize;
    uint32_t flags;          /* OL_UNIT_EFFECT_* */
    ol_unit_ref unit;
    const char* effectPath;
    uint64_t imageId;        /* 0 with effectPath */
    float offsetX;
    float offsetY;
    float offsetZ;
    float scale;
    ol_color tint;
    uint32_t reserved;
} ol_render_be_unit_effect;

typedef struct ol_render_be_sound {
    uint32_t structSize;
    uint32_t flags;          /* OL_SOUND_FLAG_* */
    uint32_t soundId;
    uint32_t channel;
    const char* name;
    const char* path;        /* already resolved through the VFS rules */
    ol_unit_ref unit;        /* {0, 0} = not positional */
    float volume;
    float pitch;
} ol_render_be_sound;

typedef struct ol_render_audio_core_hooks {
    uint32_t structSize;
    uint32_t reserved;
    /* [RC-06] kind = OL_ASSET_DECIDE_*; asset holds the default. */
    uint32_t (OL_CALL *assetDecision)(uint32_t kind, uint32_t unitType, uint32_t unitId, uint32_t classId,
                                      const ol_uix_text_sink* asset, void* coreContext) OL_NOEXCEPT_TYPE;
    /* [RC-07] ioPalette / ioTint hold the defaults. */
    uint32_t (OL_CALL *itemColor)(ol_unit_ref item, uint32_t quality, uint32_t* ioPalette, ol_color* ioTint,
                                  void* coreContext) OL_NOEXCEPT_TYPE;
    /* [AU-04] The core fills outFlags (OL_SOUND_DECIDE_*) and outScale. */
    uint32_t (OL_CALL *soundDecision)(uint32_t soundId, uint32_t channel, int32_t hasSubtitle, ol_unit_ref unit,
                                      uint64_t pluginSound, float volume, uint32_t* outFlags, float* outScale,
                                      void* coreContext) OL_NOEXCEPT_TYPE;
    void (OL_CALL *renderPhase)(uint32_t phase, uint64_t frameIndex, void* coreContext) OL_NOEXCEPT_TYPE;
    void (OL_CALL *renderModeChanged)(void* coreContext) OL_NOEXCEPT_TYPE;
    void (OL_CALL *soundEnded)(uint64_t sound, void* coreContext) OL_NOEXCEPT_TYPE;
} ol_render_audio_core_hooks;

typedef struct ol_render_audio_backend {
    uint32_t structSize;
    uint32_t reserved; /* must be 0 */

    int32_t (OL_CALL *bindCore)(const ol_render_audio_core_hooks* hooks, void* coreContext, void* userData) OL_NOEXCEPT_TYPE;
    /* Which decision points to call (bit 0 asset, 1 itemColor, 2 sound,
     * 3 renderPhase). */
    int32_t (OL_CALL *setActiveHooks)(uint32_t hookMask, void* userData) OL_NOEXCEPT_TYPE;

    /* [RC-01..RC-03] Effective values; NULL = back to the user's settings. */
    int32_t (OL_CALL *setCamera)(const ol_render_be_camera* camera, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *setVisual)(const ol_visual_override* visual, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *setAspect)(const ol_aspect_override* aspect, void* userData) OL_NOEXCEPT_TYPE;

    /* [RC-05] */
    int32_t (OL_CALL *attachUnitEffect)(const ol_render_be_unit_effect* desc, uint64_t* outEffect,
                                        void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *detachUnitEffect)(uint64_t effect, void* userData) OL_NOEXCEPT_TYPE;

    /* [RC-08, RC-04, RC-10..RC-12] */
    int32_t (OL_CALL *getStats)(ol_render_stats* out, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *getSettings)(ol_render_settings* out, void* userData) OL_NOEXCEPT_TYPE;

    /* [AU-01..AU-03] */
    int32_t (OL_CALL *playSound)(const ol_render_be_sound* desc, uint64_t* outSound, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *stopSound)(uint64_t sound, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *lookupSound)(const char* name, uint32_t* outSoundId, void* userData) OL_NOEXCEPT_TYPE;
    /* [AU-05, AU-07] */
    int32_t (OL_CALL *getVolumes)(ol_sound_volumes* out, void* userData) OL_NOEXCEPT_TYPE;
    int32_t (OL_CALL *getSoundTableInfo)(ol_sound_table_info* out, void* userData) OL_NOEXCEPT_TYPE;
} ol_render_audio_backend;

#define OL_RENDER_AUDIO_CORE_HOOKS_V1_SIZE \
    ((uint32_t)(offsetof(ol_render_audio_core_hooks, soundEnded) + sizeof(void (*)(void))))
#define OL_RENDER_AUDIO_BACKEND_V1_SIZE \
    ((uint32_t)(offsetof(ol_render_audio_backend, getSoundTableInfo) + sizeof(void (*)(void))))

/* ---- Layout checks (LP64 and LLP64 agree: no field is a long) --------- */

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(OL_RENDER_AUDIO_CORE_HOOKS_V1_SIZE == 56u, "ol_render_audio_core_hooks v1.1 layout changed");
OL_STATIC_ASSERT(OL_RENDER_AUDIO_BACKEND_V1_SIZE == 120u, "ol_render_audio_backend v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_render_be_camera) == 40u, "ol_render_be_camera v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_render_be_unit_effect) == 56u, "ol_render_be_unit_effect v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_render_be_sound) == 48u, "ol_render_be_sound v1.1 layout changed");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_HOST_BACKEND_RENDER_AUDIO_H */
