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
 * <openloader/client/render_audio.h> - Open API client v1.1: rendering,
 * camera and audio.
 *
 * OL_SERVICE_RENDER (1400):
 *   - camera overrides (zoom, pitch, field of view, offset, follow),
 *     combined across plugins [RC-01]
 *   - visual effect and lighting overrides with restore on removal [RC-02]
 *   - wide-screen aspect override [RC-03]
 *   - the classic (SD) mode screen size: a loader setting and a query [RC-04]
 *   - client unit effects: attach, detach, list [RC-05]
 *   - per-unit model and portal effect decisions [RC-06]
 *   - item colour and palette decisions [RC-07]
 *   - render facts: mode, frame time, renderer memory [RC-08]
 *   - renderer capacities, preload skipping and classic fonts: per-mod
 *     loader settings with read-only queries [RC-10, RC-11, RC-12]
 *   - render frame phase events (RC-09's frame listener stays in
 *     presentation.h)
 * OL_SERVICE_AUDIO (1401):
 *   - play a game sound by id or name [AU-01], a sound file from the VFS
 *     [AU-02], at a unit's position, and stop it [AU-03]
 *   - sound decisions: mute, scale, keep, hide subtitle [AU-04]
 *   - channel volumes [AU-05]
 *   - the mod's sound table in every start path, checked at load [AU-07]
 *
 * Overrides are layered: each plugin's override is a record; the effective
 * value per field comes from the highest-priority record that sets it (ties:
 * the newest), and removing a record (or unloading) restores what is below
 * it, down to the user's settings. Threads: UI thread unless a function says
 * ANY; decision callbacks run on the UI (render) thread and must not block.
 */

#ifndef OPENLOADER_SDK_CLIENT_RENDER_AUDIO_H
#define OPENLOADER_SDK_CLIENT_RENDER_AUDIO_H

#include <openloader/client/ui_ext.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_RENDER_VERSION OL_CLIENT_API_VERSION
#define OL_AUDIO_VERSION  OL_CLIENT_API_VERSION

OL_DEFINE_HANDLE(ol_render_override); /* a camera, visual or aspect record */
OL_DEFINE_HANDLE(ol_unit_effect);
OL_DEFINE_HANDLE(ol_render_hook);
OL_DEFINE_HANDLE(ol_sound);
OL_DEFINE_HANDLE(ol_sound_hook);

/* ---- Events (1400..1499) ------------------------------------------------- */

#define OL_EVENT_RENDER_PHASE 1400u /* ol_event_render_phase, UI thread; subscribe sparingly */
#define OL_EVENT_RENDER_MODE  1401u /* ol_event: HD/classic, resolution or aspect changed */
#define OL_EVENT_SOUND_ENDED  1402u /* ol_event_sound: a plugin-started sound finished */

typedef enum ol_render_phase {
    OL_RENDER_PHASE_BEGIN = 1,
    OL_RENDER_PHASE_WORLD_DONE = 2, /* the world is drawn, the UI is not */
    OL_RENDER_PHASE_UI_DONE = 3,
    OL_RENDER_PHASE_PRESENT = 4
} ol_render_phase_t;

typedef struct ol_event_render_phase {
    ol_event header;
    uint32_t phase;          /* OL_RENDER_PHASE_* */
    uint32_t reserved;
    uint64_t frameIndex;
} ol_event_render_phase;

typedef struct ol_event_sound {
    ol_event header;
    ol_sound sound;
} ol_event_sound;

/* ---- Overrides [RC-01, RC-02, RC-03] ------------------------------------- */

#define OL_CAMERA_ZOOM   0x1u
#define OL_CAMERA_PITCH  0x2u
#define OL_CAMERA_FOV    0x4u
#define OL_CAMERA_OFFSET 0x8u
#define OL_CAMERA_FOLLOW 0x10u

typedef struct ol_camera_override {
    uint32_t structSize;
    uint32_t fields;         /* OL_CAMERA_* set by this record */
    int32_t priority;
    float zoom;              /* 1.0 = stock; multiplies the user's zoom */
    float pitchDegrees;
    float fovDegrees;
    float offsetX;           /* world units */
    float offsetY;
    ol_unit follow;          /* null = the local player */
} ol_camera_override;

#define OL_VISUAL_GAMMA          0x1u
#define OL_VISUAL_AMBIENT        0x2u
#define OL_VISUAL_FOG            0x4u
#define OL_VISUAL_EFFECT_OPACITY 0x8u
#define OL_VISUAL_BLOOM          0x10u
#define OL_VISUAL_SCREEN_SHAKE   0x20u
#define OL_VISUAL_PARTICLES      0x40u

typedef struct ol_visual_override {
    uint32_t structSize;
    uint32_t fields;         /* OL_VISUAL_* set by this record */
    int32_t priority;
    float gamma;             /* 1.0 = stock */
    float ambientBoost;      /* 0.0 = stock, added light 0..1 */
    float fogDensity;        /* 1.0 = stock */
    float effectOpacity;     /* 0..1 */
    float bloom;             /* 0..1 */
    float screenShake;       /* 0 = off, 1 = stock */
    uint32_t particles;      /* 0 = off, 1 = on */
} ol_visual_override;

typedef struct ol_aspect_override {
    uint32_t structSize;
    int32_t priority;
    uint32_t numerator;      /* e.g. 21 */
    uint32_t denominator;    /* e.g. 9; 0/0 = stock handling */
    uint32_t flags;          /* OL_ASPECT_* */
    uint32_t reserved;
} ol_aspect_override;

#define OL_ASPECT_PILLARBOX 0x1u /* keep the UI inside the stock aspect */

/* ---- Unit effects and decisions [RC-05, RC-06, RC-07] -------------------- */

typedef struct ol_unit_effect_desc {
    uint32_t structSize;
    uint32_t flags;          /* OL_UNIT_EFFECT_* */
    ol_unit unit;
    const char* effectPath;  /* a VFS effect or sprite asset; NULL with image */
    ol_image image;          /* presentation.h image drawn as a billboard; null with effectPath */
    float offsetX;           /* world units from the unit's position */
    float offsetY;
    float offsetZ;           /* height */
    float scale;             /* 1.0 = the asset's size */
    ol_color tint;           /* 0xFFFFFFFF = unchanged */
    uint32_t reserved;
} ol_unit_effect_desc;

#define OL_UNIT_EFFECT_UNDER    0x1u /* drawn under the unit (ground decal) */
#define OL_UNIT_EFFECT_PULSE    0x2u

typedef enum ol_asset_decision_kind {
    OL_ASSET_DECIDE_MODEL = 1,  /* the unit's model or sprite */
    OL_ASSET_DECIDE_PORTAL = 2, /* a portal's effect variant */
    OL_ASSET_DECIDE_EFFECT = 3  /* a skill or state effect on the unit */
} ol_asset_decision_kind_t;

typedef struct ol_asset_query {
    uint32_t structSize;
    uint32_t kind;           /* OL_ASSET_DECIDE_* */
    uint32_t unitType;       /* OL_UNIT_* */
    uint32_t classId;
    ol_unit unit;
    char defaultAsset[256];  /* what the game would use */
} ol_asset_query;

/* Write the replacement asset path to asset and return OL_DECIDE_HANDLED;
 * CONSUME hides the asset (EFFECT only). The path must name an asset the
 * renderer can load; else the stock asset is used and one line logged. */
typedef uint32_t (OL_CALL *ol_asset_decide_fn)(const ol_asset_query* query, const ol_uix_text_sink* asset,
                                               void* userData) OL_NOEXCEPT_TYPE;

typedef struct ol_item_color_query {
    uint32_t structSize;
    uint32_t quality;        /* OL_QUALITY_* */
    ol_unit item;
    uint32_t defaultPalette; /* the game's colour (palette) index */
    ol_color defaultTint;    /* HD tint, 0xFFFFFFFF = none */
} ol_item_color_query;

/* Write *outPalette / *outTint (both start at the defaults) and return HANDLED. */
typedef uint32_t (OL_CALL *ol_item_color_fn)(const ol_item_color_query* query, uint32_t* outPalette,
                                             ol_color* outTint, void* userData) OL_NOEXCEPT_TYPE;

/* ---- Render facts and settings [RC-04, RC-08, RC-10, RC-11, RC-12] -------- */

#define OL_RENDER_MODE_HD      1u
#define OL_RENDER_MODE_CLASSIC 2u

#define OL_RENDER_FLAG_LOADING   0x1u
#define OL_RENDER_FLAG_ULTRAWIDE 0x2u
#define OL_RENDER_FLAG_VSYNC     0x4u

typedef struct ol_render_stats {
    uint32_t structSize;
    uint32_t mode;           /* OL_RENDER_MODE_* */
    uint32_t flags;          /* OL_RENDER_FLAG_* */
    uint32_t width;          /* back buffer pixels */
    uint32_t height;
    uint32_t fpsX100;        /* frames per second * 100, smoothed */
    uint64_t frameTimeMicros;/* the last frame */
    uint64_t gpuMemoryBytes; /* the renderer's own allocations; 0 = unknown */
    uint64_t poolUsedBytes;  /* the renderer's small-object pool */
    uint64_t poolCapacityBytes;
    float cameraZoom;        /* in effect now */
    float cameraPitchDegrees;
} ol_render_stats;

/* Per-mod loader settings ([render] in the mod's OpenLoader settings);
 * read-only here. 0 = the stock value. */
typedef struct ol_render_settings {
    uint32_t structSize;
    uint32_t classicWidth;          /* [RC-04] classic mode screen size */
    uint32_t classicHeight;
    uint32_t modelCacheEntries;     /* [RC-10] */
    uint64_t poolBytes;             /* [RC-10] renderer pool size */
    uint32_t poolFallbackToHeap;    /* [RC-10] 1 = use the heap when the pool is full */
    uint32_t classicDrawListSize;   /* [RC-10] */
    uint32_t skipMonsterPreload;    /* [RC-11] */
    uint32_t skipHdGroundPlane;     /* [RC-11] for the levels listed in the settings */
    char classicFontPath[256];      /* [RC-12] VFS path of the replacement font set; "" = stock */
} ol_render_settings;

/* ---- The render table ---------------------------------------------------- */

typedef struct ol_render_api {
    uint32_t structSize;
    uint32_t version; /* OL_RENDER_VERSION */

    ol_result (OL_CALL *pushCamera)(ol_plugin self, const ol_camera_override* desc,
                                    ol_render_override* outOverride) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *pushVisual)(ol_plugin self, const ol_visual_override* desc,
                                    ol_render_override* outOverride) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *pushAspect)(ol_plugin self, const ol_aspect_override* desc,
                                    ol_render_override* outOverride) OL_NOEXCEPT_TYPE;
    /* Replace an own record's values; the record must be of the same kind
     * (OL_ERR_TYPE_MISMATCH otherwise). */
    ol_result (OL_CALL *updateCamera)(ol_plugin self, ol_render_override record,
                                      const ol_camera_override* desc) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *updateVisual)(ol_plugin self, ol_render_override record,
                                      const ol_visual_override* desc) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *updateAspect)(ol_plugin self, ol_render_override record,
                                      const ol_aspect_override* desc) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *removeOverride)(ol_plugin self, ol_render_override record) OL_NOEXCEPT_TYPE;

    ol_result (OL_CALL *attachUnitEffect)(ol_plugin self, const ol_unit_effect_desc* desc,
                                          ol_unit_effect* outEffect) OL_NOEXCEPT_TYPE;
    /* Effects end by themselves when their unit goes stale. */
    ol_result (OL_CALL *detachUnitEffect)(ol_plugin self, ol_unit_effect effect) OL_NOEXCEPT_TYPE;
    /* Own effects on unit (null = all units). Array copy-out. */
    ol_result (OL_CALL *enumUnitEffects)(ol_plugin self, ol_unit unit, ol_unit_effect* out, uint32_t capacity,
                                         uint32_t* outCount) OL_NOEXCEPT_TYPE;

    ol_result (OL_CALL *addAssetHook)(ol_plugin self, uint32_t kind, int32_t priority, ol_asset_decide_fn callback,
                                      void* userData, ol_render_hook* outHook) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *addItemColorHook)(ol_plugin self, int32_t priority, ol_item_color_fn callback, void* userData,
                                          ol_render_hook* outHook) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *removeHook)(ol_plugin self, ol_render_hook hook) OL_NOEXCEPT_TYPE;

    /* ANY. */
    ol_result (OL_CALL *getStats)(ol_plugin self, ol_render_stats* out) OL_NOEXCEPT_TYPE;
    /* ANY. */
    ol_result (OL_CALL *getSettings)(ol_plugin self, ol_render_settings* out) OL_NOEXCEPT_TYPE;
} ol_render_api;

/* ---- Audio [AU-01..AU-05, AU-07] ----------------------------------------- */

typedef enum ol_sound_channel {
    OL_SOUND_CH_MASTER = 0,
    OL_SOUND_CH_EFFECTS = 1,
    OL_SOUND_CH_MUSIC = 2,
    OL_SOUND_CH_VOICE = 3,
    OL_SOUND_CH_AMBIENT = 4,
    OL_SOUND_CH_UI = 5
} ol_sound_channel_t;

#define OL_SOUND_CHANNEL_COUNT 6u

#define OL_SOUND_FLAG_LOOP      0x1u

typedef struct ol_sound_desc {
    uint32_t structSize;
    uint32_t flags;          /* OL_SOUND_FLAG_* */
    uint32_t soundId;        /* a sound table row; used when name and path are NULL */
    uint32_t channel;        /* OL_SOUND_CH_*; the user's channel volume applies */
    const char* name;        /* a sound table name ("item_drop", ...); NULL = by id */
    const char* path;        /* a VFS sound file (formats the host's mixer reads); NULL = table */
    ol_unit unit;            /* play at this unit's position, following it; null = not positional */
    float volume;            /* 0..1, times the channel volume */
    float pitch;             /* 1.0 = stock */
} ol_sound_desc;

typedef struct ol_sound_query {
    uint32_t structSize;
    uint32_t soundId;
    uint32_t channel;
    uint32_t hasSubtitle;    /* 1 for voiced lines */
    ol_unit unit;            /* the emitter; null when not positional */
    ol_plugin source;        /* the plugin that started it; null for the game */
    float volume;            /* what it would play at */
    uint32_t reserved;
    char name[64];
} ol_sound_query;

#define OL_SOUND_DECIDE_SCALE 0x1u /* *outScale is applied */
#define OL_SOUND_DECIDE_HIDE_SUBTITLE 0x2u
#define OL_SOUND_DECIDE_KEEP  0x4u /* never muted by a later hook or the game's limiter */

/* Return OL_DECIDE_CONSUME to mute it, OL_DECIDE_HANDLED with *outFlags
 * (OL_SOUND_DECIDE_*) and *outScale (0..4) to change it, OL_DECIDE_PASS to
 * leave it. */
typedef uint32_t (OL_CALL *ol_sound_decide_fn)(const ol_sound_query* query, uint32_t* outFlags, float* outScale,
                                               void* userData) OL_NOEXCEPT_TYPE;

typedef struct ol_sound_volumes {
    uint32_t structSize;
    uint32_t mutedMask;      /* bit (1 << OL_SOUND_CH_*) muted by the user */
    float volume[OL_SOUND_CHANNEL_COUNT]; /* 0..1 by OL_SOUND_CH_* */
} ol_sound_volumes;

#define OL_SOUND_TABLE_FROM_MOD   0x1u /* the active mod's table was loaded */
#define OL_SOUND_TABLE_STOCK_COPY 0x2u /* a stock snapshot was found in a start path: a load error [AU-07] */

typedef struct ol_sound_table_info {
    uint32_t structSize;
    uint32_t flags;          /* OL_SOUND_TABLE_* */
    uint32_t rowCount;
    uint32_t reserved;
    uint8_t sha256[32];      /* of the table rows as loaded */
} ol_sound_table_info;

typedef struct ol_audio_api {
    uint32_t structSize;
    uint32_t version; /* OL_AUDIO_VERSION */

    /* [AU-01..AU-03] Plugin sounds are rate-limited per plugin (the core's
     * documented cap; OL_ERR_LIMIT past it). */
    ol_result (OL_CALL *play)(ol_plugin self, const ol_sound_desc* desc, ol_sound* outSound) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *stop)(ol_plugin self, ol_sound sound) OL_NOEXCEPT_TYPE;
    /* ANY. The sound table row of name; OL_ERR_NOT_FOUND when unknown. */
    ol_result (OL_CALL *lookupSound)(ol_plugin self, const char* name, uint32_t* outSoundId) OL_NOEXCEPT_TYPE;
    /* [AU-04] */
    ol_result (OL_CALL *addSoundHook)(ol_plugin self, int32_t priority, ol_sound_decide_fn callback, void* userData,
                                      ol_sound_hook* outHook) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *removeSoundHook)(ol_plugin self, ol_sound_hook hook) OL_NOEXCEPT_TYPE;
    /* ANY [AU-05]. */
    ol_result (OL_CALL *getVolumes)(ol_plugin self, ol_sound_volumes* out) OL_NOEXCEPT_TYPE;
    /* ANY [AU-07]. */
    ol_result (OL_CALL *getSoundTableInfo)(ol_plugin self, ol_sound_table_info* out) OL_NOEXCEPT_TYPE;
} ol_audio_api;

#define OL_CAMERA_OVERRIDE_V1_SIZE ((uint32_t)sizeof(ol_camera_override))
#define OL_VISUAL_OVERRIDE_V1_SIZE ((uint32_t)sizeof(ol_visual_override))
#define OL_ASPECT_OVERRIDE_V1_SIZE ((uint32_t)sizeof(ol_aspect_override))
#define OL_UNIT_EFFECT_DESC_V1_SIZE ((uint32_t)sizeof(ol_unit_effect_desc))
#define OL_SOUND_DESC_V1_SIZE ((uint32_t)sizeof(ol_sound_desc))
#define OL_RENDER_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_render_api, getSettings) + sizeof(void (*)(void))))
#define OL_AUDIO_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_audio_api, getSoundTableInfo) + sizeof(void (*)(void))))

/* ---- Layout checks (LP64 and LLP64 agree: no field is a long) --------- */

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(OL_CAMERA_OVERRIDE_V1_SIZE == 40u, "ol_camera_override v1.1 layout changed");
OL_STATIC_ASSERT(OL_VISUAL_OVERRIDE_V1_SIZE == 40u, "ol_visual_override v1.1 layout changed");
OL_STATIC_ASSERT(OL_ASPECT_OVERRIDE_V1_SIZE == 24u, "ol_aspect_override v1.1 layout changed");
OL_STATIC_ASSERT(OL_UNIT_EFFECT_DESC_V1_SIZE == 56u, "ol_unit_effect_desc v1.1 layout changed");
OL_STATIC_ASSERT(OL_SOUND_DESC_V1_SIZE == 48u, "ol_sound_desc v1.1 layout changed");
OL_STATIC_ASSERT(OL_RENDER_API_V1_SIZE == 128u, "ol_render_api v1.1 layout changed");
OL_STATIC_ASSERT(OL_AUDIO_API_V1_SIZE == 64u, "ol_audio_api v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_event_render_phase) == 40u, "ol_event_render_phase v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_event_sound) == 32u, "ol_event_sound v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_camera_override) == 40u, "ol_camera_override v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_visual_override) == 40u, "ol_visual_override v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_aspect_override) == 24u, "ol_aspect_override v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_unit_effect_desc) == 56u, "ol_unit_effect_desc v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_asset_query) == 280u, "ol_asset_query v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_item_color_query) == 24u, "ol_item_color_query v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_render_stats) == 64u, "ol_render_stats v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_render_settings) == 296u, "ol_render_settings v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_sound_desc) == 48u, "ol_sound_desc v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_sound_query) == 104u, "ol_sound_query v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_sound_volumes) == 32u, "ol_sound_volumes v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_sound_table_info) == 48u, "ol_sound_table_info v1.1 layout changed");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_CLIENT_RENDER_AUDIO_H */
