/* SPDX-License-Identifier: MIT
 * Fakegame rendering, camera and audio sites (client v1.1, W2-L4).
 *
 * The "game" half: exported, non-inlined renderer and mixer routines (a
 * camera, visual and aspect state, unit effects, render stats, a small sound
 * table, voices and channel volumes) that sites/render_audio/sites.list
 * names for the render_audio manifest section. The state is in-memory and
 * deterministic, and the half needs no C runtime.
 *
 * The "host" half: when the SDK headers are on the include path (the
 * fakegame target and the render_audio contract suite both add sdk/include;
 * a bare site build for manifest hashing does not), an ol_render_audio_backend
 * wired to those routines, ol_fakegame_render_audio_backend, plus drivers
 * that run the game's decision points (frames, unit models, item colours,
 * game sounds, sounds ending) through the bound core hooks.
 */
#include <stdint.h>

#if defined(_WIN32)
#define FG_RA_SITE extern "C" __declspec(dllexport) __declspec(noinline)
#else
#define FG_RA_SITE extern "C" __attribute__((noinline, visibility("default")))
#endif

// The game's own render and mixer records (not SDK types).
struct FgCamera {
    uint32_t fields; // same bits as OL_CAMERA_*
    float zoom, pitch, fov, offsetX, offsetY;
    uint32_t followType, followId;
};

struct FgVisual {
    uint32_t fields; // same bits as OL_VISUAL_*
    float gamma, ambient, fog, opacity, bloom, shake;
    uint32_t particles;
};

struct FgRenderStats {
    uint32_t mode, flags, width, height, fpsX100;
    uint64_t frameMicros, gpuBytes, poolUsed, poolCapacity;
    float zoom, pitch;
};

namespace {

// Same values as OL_OK / OL_ERR_INVALID_ARG / OL_ERR_NOT_FOUND / OL_ERR_UNAVAILABLE.
constexpr int32_t kSiteOk = 0;
constexpr int32_t kSiteInvalid = -1;
constexpr int32_t kSiteNotFound = -7;
constexpr int32_t kSiteUnavailable = -9;

constexpr uint32_t kMaxEffects = 16;
constexpr uint32_t kMaxVoices = 16;
constexpr uint32_t kChannels = 6;

struct FgEffect {
    uint32_t used;
    uint32_t unitType, unitId, flags;
    float scale;
    uint32_t tint;
    uint64_t id;
};

struct FgVoice {
    uint32_t used;
    uint32_t soundId, channel, loop;
    float volume;
    uint64_t id;
};

struct FgSoundRow {
    const char* name;
    uint32_t id;
};

const FgSoundRow g_soundTable[] = {
    {"item_drop", 1}, {"gold_pickup", 2}, {"quest_done", 3}, {"npc_greet", 4}, {"portal_open", 5},
};

FgCamera g_camera = {0, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0, 0};
FgVisual g_visual = {0, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f, 1};
uint32_t g_aspectNum = 0, g_aspectDen = 0, g_aspectFlags = 0;
FgEffect g_effects[kMaxEffects] = {};
FgVoice g_voices[kMaxVoices] = {};
uint64_t g_nextId = 100;
float g_volume[kChannels] = {1.0f, 0.8f, 0.5f, 0.9f, 0.7f, 1.0f};
uint32_t g_muted = 0;

bool sameName(const char* a, const char* b) {
    while (*a != '\0' && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

} // namespace

// Apply the effective camera; NULL returns to the user's camera.
FG_RA_SITE int32_t render_set_camera(const FgCamera* camera) {
    if (camera == nullptr) {
        g_camera = FgCamera{0, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0, 0};
        return kSiteOk;
    }
    if (camera->fields > 0x1Fu) return kSiteInvalid;
    g_camera = *camera;
    if ((g_camera.fields & 0x1u) == 0) g_camera.zoom = 1.0f;
    return kSiteOk;
}

FG_RA_SITE int32_t render_set_visual(const FgVisual* visual) {
    if (visual == nullptr) {
        g_visual = FgVisual{0, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f, 1};
        return kSiteOk;
    }
    if (visual->fields > 0x7Fu) return kSiteInvalid;
    g_visual = *visual;
    return kSiteOk;
}

FG_RA_SITE int32_t render_set_aspect(uint32_t numerator, uint32_t denominator, uint32_t flags) {
    if ((numerator == 0) != (denominator == 0)) return kSiteInvalid;
    g_aspectNum = numerator;
    g_aspectDen = denominator;
    g_aspectFlags = flags;
    return kSiteOk;
}

FG_RA_SITE int32_t render_attach_effect(uint32_t unitType, uint32_t unitId, uint32_t flags, float scale,
                                        uint32_t tint, uint64_t* outId) {
    if (outId == nullptr) return kSiteInvalid;
    for (FgEffect& e : g_effects) {
        if (e.used != 0) continue;
        e = FgEffect{1, unitType, unitId, flags, scale, tint, g_nextId++};
        *outId = e.id;
        return kSiteOk;
    }
    return kSiteUnavailable;
}

FG_RA_SITE int32_t render_detach_effect(uint64_t id) {
    for (FgEffect& e : g_effects) {
        if (e.used == 0 || e.id != id) continue;
        e.used = 0;
        return kSiteOk;
    }
    return kSiteNotFound;
}

FG_RA_SITE int32_t render_get_stats(FgRenderStats* out) {
    if (out == nullptr) return kSiteInvalid;
    out->mode = 1; // HD
    out->flags = (g_aspectNum * 9u > g_aspectDen * 16u) ? 0x2u : 0x0u;
    out->width = 1920;
    out->height = 1080;
    out->fpsX100 = 6000;
    out->frameMicros = 16667;
    out->gpuBytes = UINT64_C(536870912);
    out->poolUsed = UINT64_C(1048576);
    out->poolCapacity = UINT64_C(8388608);
    out->zoom = g_camera.zoom;
    out->pitch = g_camera.pitch;
    return kSiteOk;
}

FG_RA_SITE int32_t audio_play_sound(uint32_t soundId, uint32_t channel, uint32_t loop, float volume,
                                    uint64_t* outId) {
    if (outId == nullptr || channel >= kChannels) return kSiteInvalid;
    for (FgVoice& v : g_voices) {
        if (v.used != 0) continue;
        v = FgVoice{1, soundId, channel, loop, volume, g_nextId++};
        *outId = v.id;
        return kSiteOk;
    }
    return kSiteUnavailable;
}

FG_RA_SITE int32_t audio_stop_sound(uint64_t id) {
    for (FgVoice& v : g_voices) {
        if (v.used == 0 || v.id != id) continue;
        v.used = 0;
        return kSiteOk;
    }
    return kSiteNotFound;
}

FG_RA_SITE int32_t audio_lookup_sound(const char* name, uint32_t* outId) {
    if (name == nullptr || outId == nullptr) return kSiteInvalid;
    for (const FgSoundRow& row : g_soundTable) {
        if (!sameName(row.name, name)) continue;
        *outId = row.id;
        return kSiteOk;
    }
    return kSiteNotFound;
}

FG_RA_SITE int32_t audio_get_volumes(float* outVolumes, uint32_t* outMuted) {
    if (outVolumes == nullptr || outMuted == nullptr) return kSiteInvalid;
    for (uint32_t i = 0; i < kChannels; ++i) outVolumes[i] = g_volume[i];
    *outMuted = g_muted;
    return kSiteOk;
}

#if defined(__has_include)
#if __has_include(<openloader/host/backend/render_audio.h>)
#include <openloader/host/backend/render_audio.h>

#include <cstring>

static_assert(kSiteOk == OL_OK && kSiteInvalid == OL_ERR_INVALID_ARG && kSiteNotFound == OL_ERR_NOT_FOUND &&
                  kSiteUnavailable == OL_ERR_UNAVAILABLE,
              "fakegame site codes follow the host-attach codes");

namespace {

const ol_render_audio_core_hooks* g_hooks = nullptr;
void* g_coreContext = nullptr;
uint32_t g_activeMask = 0;
uint32_t g_stockCopy = 0;

// A fixed-buffer text sink for the asset decision point.
struct FgSink {
    char text[65536];
    size_t length;
};
FgSink g_sink;

ol_result OL_CALL sinkAppend(void* ctx, const char* text, size_t length) noexcept {
    auto* s = static_cast<FgSink*>(ctx);
    if (s == nullptr || text == nullptr) return OL_ERR_INVALID_ARG;
    if (length == OL_TEXT_NUL_TERMINATED) length = std::strlen(text);
    const size_t room = sizeof(s->text) - 1 - s->length;
    const size_t n = length < room ? length : room;
    std::memcpy(s->text + s->length, text, n);
    s->length += n;
    s->text[s->length] = '\0';
    return n < length ? static_cast<ol_result>(OL_ERR_LIMIT) : static_cast<ol_result>(OL_OK);
}
ol_result OL_CALL sinkClear(void* ctx) noexcept {
    auto* s = static_cast<FgSink*>(ctx);
    if (s == nullptr) return OL_ERR_INVALID_ARG;
    s->length = 0;
    s->text[0] = '\0';
    return OL_OK;
}
size_t OL_CALL sinkLength(void* ctx) noexcept { return ctx ? static_cast<FgSink*>(ctx)->length : 0; }
ol_result OL_CALL sinkRead(void* ctx, char* buffer, size_t capacity, size_t* outLength) noexcept {
    auto* s = static_cast<FgSink*>(ctx);
    if (s == nullptr || outLength == nullptr) return OL_ERR_INVALID_ARG;
    *outLength = s->length;
    if (buffer == nullptr) return capacity == 0 ? static_cast<ol_result>(OL_OK) : static_cast<ol_result>(OL_ERR_INVALID_ARG);
    if (capacity <= s->length) return OL_ERR_BUFFER_TOO_SMALL;
    std::memcpy(buffer, s->text, s->length + 1);
    return OL_OK;
}

int32_t OL_CALL beBindCore(const ol_render_audio_core_hooks* hooks, void* coreContext, void*) noexcept {
    if (hooks == nullptr || hooks->structSize < OL_RENDER_AUDIO_CORE_HOOKS_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
    g_hooks = hooks;
    g_coreContext = coreContext;
    return OL_OK;
}

int32_t OL_CALL beSetActiveHooks(uint32_t mask, void*) noexcept {
    g_activeMask = mask;
    return OL_OK;
}

int32_t OL_CALL beSetCamera(const ol_render_be_camera* camera, void*) noexcept {
    if (camera == nullptr) return render_set_camera(nullptr);
    FgCamera c{camera->fields, camera->zoom, camera->pitchDegrees, camera->fovDegrees, camera->offsetX,
               camera->offsetY, camera->follow.type, camera->follow.id};
    return render_set_camera(&c);
}

int32_t OL_CALL beSetVisual(const ol_visual_override* visual, void*) noexcept {
    if (visual == nullptr) return render_set_visual(nullptr);
    FgVisual v{visual->fields, visual->gamma, visual->ambientBoost, visual->fogDensity, visual->effectOpacity,
               visual->bloom, visual->screenShake, visual->particles};
    return render_set_visual(&v);
}

int32_t OL_CALL beSetAspect(const ol_aspect_override* aspect, void*) noexcept {
    if (aspect == nullptr) return render_set_aspect(0, 0, 0);
    return render_set_aspect(aspect->numerator, aspect->denominator, aspect->flags);
}

int32_t OL_CALL beAttachEffect(const ol_render_be_unit_effect* desc, uint64_t* outEffect, void*) noexcept {
    if (desc == nullptr || outEffect == nullptr) return OL_ERR_INVALID_ARG;
    return render_attach_effect(desc->unit.type, desc->unit.id, desc->flags, desc->scale, desc->tint, outEffect);
}

int32_t OL_CALL beDetachEffect(uint64_t effect, void*) noexcept { return render_detach_effect(effect); }

int32_t OL_CALL beGetStats(ol_render_stats* out, void*) noexcept {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    FgRenderStats s{};
    const int32_t rc = render_get_stats(&s);
    if (rc != OL_OK) return rc;
    out->mode = s.mode;
    out->flags = s.flags;
    out->width = s.width;
    out->height = s.height;
    out->fpsX100 = s.fpsX100;
    out->frameTimeMicros = s.frameMicros;
    out->gpuMemoryBytes = s.gpuBytes;
    out->poolUsedBytes = s.poolUsed;
    out->poolCapacityBytes = s.poolCapacity;
    out->cameraZoom = s.zoom;
    out->cameraPitchDegrees = s.pitch;
    return OL_OK;
}

int32_t OL_CALL beGetSettings(ol_render_settings* out, void*) noexcept {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    out->classicWidth = 800;
    out->classicHeight = 600;
    out->modelCacheEntries = 4096;
    return OL_OK;
}

int32_t OL_CALL bePlaySound(const ol_render_be_sound* desc, uint64_t* outSound, void*) noexcept {
    if (desc == nullptr || outSound == nullptr) return OL_ERR_INVALID_ARG;
    uint32_t id = desc->soundId;
    if (desc->name != nullptr && audio_lookup_sound(desc->name, &id) != OL_OK) return OL_ERR_NOT_FOUND;
    if (desc->path != nullptr) id = 0x8000u; // a VFS file voice
    return audio_play_sound(id, desc->channel, desc->flags & OL_SOUND_FLAG_LOOP, desc->volume, outSound);
}

int32_t OL_CALL beStopSound(uint64_t sound, void*) noexcept { return audio_stop_sound(sound); }

int32_t OL_CALL beLookupSound(const char* name, uint32_t* outSoundId, void*) noexcept {
    return audio_lookup_sound(name, outSoundId);
}

int32_t OL_CALL beGetVolumes(ol_sound_volumes* out, void*) noexcept {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    return audio_get_volumes(out->volume, &out->mutedMask);
}

int32_t OL_CALL beGetSoundTableInfo(ol_sound_table_info* out, void*) noexcept {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    out->flags = OL_SOUND_TABLE_FROM_MOD | (g_stockCopy ? OL_SOUND_TABLE_STOCK_COPY : 0u);
    out->rowCount = static_cast<uint32_t>(sizeof(g_soundTable) / sizeof(g_soundTable[0]));
    for (uint32_t i = 0; i < 32; ++i) out->sha256[i] = static_cast<uint8_t>(0xA0u + i);
    return OL_OK;
}

} // namespace

extern "C" const ol_render_audio_backend ol_fakegame_render_audio_backend = {
    OL_RENDER_AUDIO_BACKEND_V1_SIZE,
    0,
    beBindCore,
    beSetActiveHooks,
    beSetCamera,
    beSetVisual,
    beSetAspect,
    beAttachEffect,
    beDetachEffect,
    beGetStats,
    beGetSettings,
    bePlaySound,
    beStopSound,
    beLookupSound,
    beGetVolumes,
    beGetSoundTableInfo,
};

// ---- Drivers: the game's decision points ------------------------------------------

// Reset the game state and forget the bound core.
extern "C" void ol_fakegame_render_audio_reset(void) {
    render_set_camera(nullptr);
    render_set_visual(nullptr);
    render_set_aspect(0, 0, 0);
    for (FgEffect& e : g_effects) e.used = 0;
    for (FgVoice& v : g_voices) v.used = 0;
    g_hooks = nullptr;
    g_coreContext = nullptr;
    g_activeMask = 0;
    g_stockCopy = 0;
}

extern "C" void ol_fakegame_render_audio_set_stock_copy(uint32_t on) { g_stockCopy = on; }
extern "C" uint32_t ol_fakegame_render_audio_active_mask(void) { return g_activeMask; }

extern "C" void ol_fakegame_render_audio_camera(uint32_t* outFields, float* outZoom, uint32_t* outFollowId) {
    *outFields = g_camera.fields;
    *outZoom = g_camera.zoom;
    *outFollowId = g_camera.followId;
}

extern "C" uint32_t ol_fakegame_render_audio_live_voices(void) {
    uint32_t n = 0;
    for (const FgVoice& v : g_voices) n += v.used;
    return n;
}

extern "C" uint32_t ol_fakegame_render_audio_live_effects(void) {
    uint32_t n = 0;
    for (const FgEffect& e : g_effects) n += e.used;
    return n;
}

// Draw one frame: the four render phases (only when the core asked for them).
extern "C" void ol_fakegame_render_audio_frame(uint64_t frameIndex) {
    if (g_hooks == nullptr || (g_activeMask & 0x8u) == 0) return;
    for (uint32_t phase = OL_RENDER_PHASE_BEGIN; phase <= OL_RENDER_PHASE_PRESENT; ++phase)
        g_hooks->renderPhase(phase, frameIndex, g_coreContext);
}

// Pick a unit's model: the default is "<defaultAsset>"; the decision is
// returned and the chosen asset copied to out.
extern "C" uint32_t ol_fakegame_render_audio_pick_model(uint32_t kind, uint32_t unitType, uint32_t unitId,
                                                        uint32_t classId, const char* defaultAsset, char* out,
                                                        size_t capacity) {
    sinkClear(&g_sink);
    sinkAppend(&g_sink, defaultAsset, OL_TEXT_NUL_TERMINATED);
    uint32_t decision = OL_DECIDE_PASS;
    if (g_hooks != nullptr && (g_activeMask & 0x1u) != 0) {
        ol_uix_text_sink sink{};
        sink.structSize = OL_UIX_TEXT_SINK_V1_SIZE;
        sink.maxBytes = 65536;
        sink.context = &g_sink;
        sink.append = sinkAppend;
        sink.clear = sinkClear;
        sink.length = sinkLength;
        sink.read = sinkRead;
        decision = g_hooks->assetDecision(kind, unitType, unitId, classId, &sink, g_coreContext);
    }
    size_t len = 0;
    if (sinkRead(&g_sink, out, capacity, &len) != OL_OK && capacity > 0) out[0] = '\0';
    return decision;
}

extern "C" uint32_t ol_fakegame_render_audio_item_color(uint32_t itemId, uint32_t quality, uint32_t* ioPalette,
                                                        ol_color* ioTint) {
    if (g_hooks == nullptr || (g_activeMask & 0x2u) == 0) return OL_DECIDE_PASS;
    return g_hooks->itemColor(ol_unit_ref{OL_UNIT_ITEM, itemId}, quality, ioPalette, ioTint, g_coreContext);
}

// The game plays one of its own sounds: the sound decision runs first; a
// muted sound is not started. Returns the voice id (0 when muted).
extern "C" uint64_t ol_fakegame_render_audio_game_sound(uint32_t soundId, uint32_t channel, int32_t hasSubtitle,
                                                        uint32_t* outFlags, float* outScale) {
    *outFlags = 0;
    *outScale = 1.0f;
    if (g_hooks != nullptr && (g_activeMask & 0x4u) != 0) {
        const uint32_t d = g_hooks->soundDecision(soundId, channel, hasSubtitle, ol_unit_ref{0, 0}, 0,
                                                  g_volume[channel % kChannels], outFlags, outScale, g_coreContext);
        if (d == OL_DECIDE_CONSUME) return 0;
    }
    uint64_t id = 0;
    if (audio_play_sound(soundId, channel, 0, g_volume[channel % kChannels] * *outScale, &id) != OL_OK) return 0;
    return id;
}

// Every non-looping voice finishes; the core hears soundEnded for each.
extern "C" void ol_fakegame_render_audio_finish_sounds(void) {
    for (FgVoice& v : g_voices) {
        if (v.used == 0 || v.loop != 0) continue;
        v.used = 0;
        if (g_hooks != nullptr) g_hooks->soundEnded(v.id, g_coreContext);
    }
}

#endif
#endif
