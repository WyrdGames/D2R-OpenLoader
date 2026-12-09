/* SPDX-License-Identifier: MIT */
#include "fake_backend.h"

#include <cstring>

namespace ra_test {

namespace {

FakeBackend* fb(void* userData) noexcept { return static_cast<FakeBackend*>(userData); }

int32_t OL_CALL bindCore(const ol_render_audio_core_hooks* hooks, void* ctx, void* ud) noexcept {
    FakeBackend* b = fb(ud);
    ++b->bindCoreCalls;
    if (b->bindCoreRc < 0) return b->bindCoreRc;
    b->hooks = hooks;
    b->coreContext = ctx;
    return OL_OK;
}

int32_t OL_CALL setActiveHooks(uint32_t mask, void* ud) noexcept {
    fb(ud)->activeMask = mask;
    ++fb(ud)->activeCalls;
    return OL_OK;
}

int32_t OL_CALL setCamera(const ol_render_be_camera* camera, void* ud) noexcept {
    FakeBackend* b = fb(ud);
    ++b->cameraCalls;
    if (b->onSetCamera) {
        auto fn = std::move(b->onSetCamera);
        b->onSetCamera = nullptr;
        fn();
    }
    if (b->cameraRc < 0) return b->cameraRc;
    b->hasCamera = camera != nullptr;
    if (camera != nullptr) b->camera = *camera;
    return OL_OK;
}

int32_t OL_CALL setVisual(const ol_visual_override* visual, void* ud) noexcept {
    FakeBackend* b = fb(ud);
    ++b->visualCalls;
    if (b->visualRc < 0) return b->visualRc;
    b->hasVisual = visual != nullptr;
    if (visual != nullptr) b->visual = *visual;
    return OL_OK;
}

int32_t OL_CALL setAspect(const ol_aspect_override* aspect, void* ud) noexcept {
    FakeBackend* b = fb(ud);
    ++b->aspectCalls;
    if (b->aspectRc < 0) return b->aspectRc;
    b->hasAspect = aspect != nullptr;
    if (aspect != nullptr) b->aspect = *aspect;
    return OL_OK;
}

int32_t OL_CALL attachUnitEffect(const ol_render_be_unit_effect* desc, uint64_t* out, void* ud) noexcept {
    FakeBackend* b = fb(ud);
    if (b->attachRc < 0) return b->attachRc;
    FakeBackend::Effect e{b->nextId++, *desc, desc->effectPath ? desc->effectPath : ""};
    e.desc.effectPath = nullptr; // not kept past the call
    b->effects.push_back(e);
    *out = e.id;
    return OL_OK;
}

int32_t OL_CALL detachUnitEffect(uint64_t effect, void* ud) noexcept {
    FakeBackend* b = fb(ud);
    b->detached.push_back(effect);
    for (auto it = b->effects.begin(); it != b->effects.end(); ++it)
        if (it->id == effect) {
            b->effects.erase(it);
            return OL_OK;
        }
    return OL_ERR_NOT_FOUND;
}

int32_t OL_CALL getStats(ol_render_stats* out, void* ud) noexcept {
    FakeBackend* b = fb(ud);
    if (b->statsRc < 0) return b->statsRc;
    const uint32_t size = out->structSize;
    *out = b->stats;
    out->structSize = size;
    return OL_OK;
}

int32_t OL_CALL getSettings(ol_render_settings* out, void* ud) noexcept {
    const uint32_t size = out->structSize;
    *out = fb(ud)->settings;
    out->structSize = size;
    return OL_OK;
}

int32_t OL_CALL playSound(const ol_render_be_sound* desc, uint64_t* out, void* ud) noexcept {
    FakeBackend* b = fb(ud);
    if (b->onPlay) {
        auto fn = std::move(b->onPlay);
        b->onPlay = nullptr;
        fn();
    }
    if (b->playRc < 0) return b->playRc;
    FakeBackend::Voice v{b->nextId++, *desc, desc->name ? desc->name : "", desc->path ? desc->path : ""};
    v.desc.name = nullptr;
    v.desc.path = nullptr;
    b->voices.push_back(v);
    *out = v.id;
    return OL_OK;
}

int32_t OL_CALL stopSound(uint64_t sound, void* ud) noexcept {
    FakeBackend* b = fb(ud);
    b->stopped.push_back(sound);
    for (auto it = b->voices.begin(); it != b->voices.end(); ++it)
        if (it->id == sound) {
            b->voices.erase(it);
            return OL_OK;
        }
    return OL_ERR_NOT_FOUND;
}

int32_t OL_CALL lookupSound(const char* name, uint32_t* out, void*) noexcept {
    if (std::strcmp(name, "item_drop") == 0) {
        *out = 11;
        return OL_OK;
    }
    if (std::strcmp(name, "quest_done") == 0) {
        *out = 12;
        return OL_OK;
    }
    return OL_ERR_NOT_FOUND;
}

int32_t OL_CALL getVolumes(ol_sound_volumes* out, void* ud) noexcept {
    const uint32_t size = out->structSize;
    *out = fb(ud)->volumes;
    out->structSize = size;
    return OL_OK;
}

int32_t OL_CALL getSoundTableInfo(ol_sound_table_info* out, void* ud) noexcept {
    const uint32_t size = out->structSize;
    *out = fb(ud)->tableInfo;
    out->structSize = size;
    return OL_OK;
}

} // namespace

FakeBackend::FakeBackend() {
    stats.mode = OL_RENDER_MODE_HD;
    stats.flags = OL_RENDER_FLAG_VSYNC;
    stats.width = 2560;
    stats.height = 1080;
    stats.fpsX100 = 14400;
    stats.frameTimeMicros = 6944;
    stats.gpuMemoryBytes = 1u << 30;
    stats.poolUsedBytes = 4096;
    stats.poolCapacityBytes = 65536;
    stats.cameraZoom = 1.0f;
    stats.cameraPitchDegrees = 30.0f;
    settings.classicWidth = 1024;
    settings.classicHeight = 768;
    std::strcpy(settings.classicFontPath, "fonts/host_font");
    for (uint32_t i = 0; i < OL_SOUND_CHANNEL_COUNT; ++i) volumes.volume[i] = 0.5f + 0.05f * static_cast<float>(i);
    volumes.mutedMask = 1u << OL_SOUND_CH_MUSIC;
    tableInfo.flags = OL_SOUND_TABLE_FROM_MOD;
    tableInfo.rowCount = 4711;
    for (uint32_t i = 0; i < 32; ++i) tableInfo.sha256[i] = static_cast<uint8_t>(i);
}

ol_render_audio_backend FakeBackend::table() const {
    ol_render_audio_backend t{};
    t.structSize = OL_RENDER_AUDIO_BACKEND_V1_SIZE;
    t.reserved = 0;
    t.bindCore = bindCore;
    t.setActiveHooks = setActiveHooks;
    t.setCamera = setCamera;
    t.setVisual = setVisual;
    t.setAspect = setAspect;
    t.attachUnitEffect = attachUnitEffect;
    t.detachUnitEffect = detachUnitEffect;
    t.getStats = getStats;
    t.getSettings = getSettings;
    t.playSound = playSound;
    t.stopSound = stopSound;
    t.lookupSound = lookupSound;
    t.getVolumes = getVolumes;
    t.getSoundTableInfo = getSoundTableInfo;
    return t;
}

} // namespace ra_test
