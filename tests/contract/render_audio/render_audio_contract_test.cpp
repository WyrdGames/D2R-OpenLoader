/* SPDX-License-Identifier: MIT
 * Contract tests for the client v1.1 rendering, camera and audio service
 * (ol_render_api, OL_SERVICE_RENDER; ol_audio_api, OL_SERVICE_AUDIO).
 *
 * Gap IDs: RC-01 camera, RC-02 visuals, RC-03 aspect, RC-04 classic size,
 * RC-05 unit effects, RC-06 asset decisions, RC-07 item colours, RC-08 render
 * facts, RC-10..RC-12 renderer settings; AU-01..AU-03 sounds, AU-04 sound
 * decisions, AU-05 volumes, AU-07 the sound table. Also: structSize
 * truncation (inputs and outputs), graceful degradation without a backend
 * or with NULL slots, re-entrant callbacks, ownership and unload, thread
 * tags, and the fakegame site end to end.
 *
 * main(argc, argv): no argument runs every case; argv[1] names one case.
 * CHECK is always active (no assert), so -O2 -DNDEBUG builds test the same.
 */
#include <openloader/render_audio/render_audio_service.h>

#include "fake_backend.h"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <thread>
#include <vector>

// The fakegame site (tests/fakegame/sites/render_audio): backend and drivers.
extern "C" const ol_render_audio_backend ol_fakegame_render_audio_backend;
extern "C" void ol_fakegame_render_audio_reset(void);
extern "C" void ol_fakegame_render_audio_set_stock_copy(uint32_t on);
extern "C" uint32_t ol_fakegame_render_audio_active_mask(void);
extern "C" void ol_fakegame_render_audio_camera(uint32_t* outFields, float* outZoom, uint32_t* outFollowId);
extern "C" uint32_t ol_fakegame_render_audio_live_voices(void);
extern "C" uint32_t ol_fakegame_render_audio_live_effects(void);
extern "C" void ol_fakegame_render_audio_frame(uint64_t frameIndex);
extern "C" uint32_t ol_fakegame_render_audio_pick_model(uint32_t kind, uint32_t unitType, uint32_t unitId,
                                                        uint32_t classId, const char* defaultAsset, char* out,
                                                        size_t capacity);
extern "C" uint32_t ol_fakegame_render_audio_item_color(uint32_t itemId, uint32_t quality, uint32_t* ioPalette,
                                                        ol_color* ioTint);
extern "C" uint64_t ol_fakegame_render_audio_game_sound(uint32_t soundId, uint32_t channel, int32_t hasSubtitle,
                                                        uint32_t* outFlags, float* outScale);
extern "C" void ol_fakegame_render_audio_finish_sounds(void);

namespace {

using openloader::render_audio::CoreBindings;
using openloader::render_audio::RenderAudioService;
using ra_test::FakeBackend;

int g_passed = 0;
int g_failed = 0;

void check(bool cond, const char* msg, int line) {
    if (cond) {
        ++g_passed;
    } else {
        ++g_failed;
        std::fprintf(stderr, "FAIL line %d: %s\n", line, msg);
    }
}
#define CHECK(cond) check((cond), #cond, __LINE__)

constexpr ol_plugin P1{1};
constexpr ol_plugin P2{2};
constexpr ol_plugin P3{3};

// Unit handles of the test core: (type + 1) << 32 | id.
ol_unit unitOf(uint32_t type, uint32_t id) { return ol_unit{(static_cast<uint64_t>(type) + 1u) << 32 | id}; }

struct EventRecord {
    uint32_t id;
    uint32_t phase;
    uint64_t frame;
    uint64_t sound;
};

// One service, one fake backend and a test core around them.
struct Env {
    FakeBackend fake;
    ol_render_audio_backend table{};
    RenderAudioService svc;
    std::vector<uint64_t> staleUnits;
    std::vector<std::string> logs;
    std::vector<EventRecord> events;
    std::function<void(const ol_event*)> onEvent;
    std::vector<ol_result> details;
    uint64_t now = 10000;
    bool ui = true;

    explicit Env(bool bind = true) {
        table = fake.table();
        svc.setCoreBindings(bindings());
        if (bind) CHECK(svc.bindBackend(&table, &fake) == OL_OK);
    }

    const ol_render_api* r() const { return svc.renderTable(); }
    const ol_audio_api* a() const { return svc.audioTable(); }

    bool logged(const char* needle) const {
        for (const std::string& l : logs)
            if (l.find(needle) != std::string::npos) return true;
        return false;
    }
    size_t count(uint32_t eventId) const {
        size_t n = 0;
        for (const EventRecord& e : events) n += e.id == eventId ? 1u : 0u;
        return n;
    }

    CoreBindings bindings() {
        CoreBindings b;
        b.userData = this;
        b.unitToRef = [](uint64_t unit, ol_unit_ref* out, void* ud) noexcept -> int32_t {
            Env* e = static_cast<Env*>(ud);
            for (uint64_t s : e->staleUnits)
                if (s == unit) return OL_ERR_STALE_HANDLE;
            if ((unit >> 32) == 0) return OL_ERR_STALE_HANDLE;
            out->type = static_cast<uint32_t>((unit >> 32) - 1u);
            out->id = static_cast<uint32_t>(unit & 0xFFFFFFFFu);
            return OL_OK;
        };
        b.refToUnit = [](ol_unit_ref ref, void*) noexcept -> uint64_t { return unitOf(ref.type, ref.id).value; };
        b.imageToHost = [](uint64_t image, uint64_t* out, void*) noexcept -> int32_t {
            if (image == 99) return OL_ERR_STALE_HANDLE;
            *out = image + 5000;
            return OL_OK;
        };
        b.resolveSoundPath = [](const char* path, char* out, size_t cap, void*) noexcept -> int32_t {
            if (std::strcmp(path, "sounds/missing.flac") == 0) return OL_ERR_NOT_FOUND;
            std::snprintf(out, cap, "/vfs/mod/%s", path);
            return OL_OK;
        };
        b.postEvent = [](const ol_event* ev, void* ud) noexcept {
            Env* e = static_cast<Env*>(ud);
            EventRecord rec{ev->eventId, 0, 0, 0};
            if (ev->eventId == OL_EVENT_RENDER_PHASE) {
                const auto* p = reinterpret_cast<const ol_event_render_phase*>(ev);
                rec.phase = p->phase;
                rec.frame = p->frameIndex;
            } else if (ev->eventId == OL_EVENT_SOUND_ENDED) {
                rec.sound = reinterpret_cast<const ol_event_sound*>(ev)->sound.value;
            }
            e->events.push_back(rec);
            if (e->onEvent) e->onEvent(ev);
        };
        b.log = [](uint32_t, const char* line, void* ud) noexcept { static_cast<Env*>(ud)->logs.emplace_back(line); };
        b.detail = [](ol_plugin, ol_result rc, const char*, void* ud) noexcept {
            static_cast<Env*>(ud)->details.push_back(rc);
        };
        b.isUiThread = [](void* ud) noexcept -> int32_t { return static_cast<Env*>(ud)->ui ? 1 : 0; };
        b.nowMillis = [](void* ud) noexcept -> uint64_t { return static_cast<Env*>(ud)->now; };
        return b;
    }
};

ol_camera_override camera(uint32_t fields, int32_t priority, float zoom) {
    ol_camera_override c{};
    c.structSize = sizeof(c);
    c.fields = fields;
    c.priority = priority;
    c.zoom = zoom;
    c.pitchDegrees = 45.0f;
    c.fovDegrees = 60.0f;
    c.offsetX = 1.5f;
    c.offsetY = -2.5f;
    return c;
}

ol_visual_override visual(uint32_t fields, int32_t priority, float gamma) {
    ol_visual_override v{};
    v.structSize = sizeof(v);
    v.fields = fields;
    v.priority = priority;
    v.gamma = gamma;
    v.ambientBoost = 0.25f;
    v.fogDensity = 0.5f;
    v.effectOpacity = 0.75f;
    v.bloom = 0.1f;
    v.screenShake = 0.0f;
    v.particles = 0;
    return v;
}

ol_aspect_override aspect(int32_t priority, uint32_t num, uint32_t den) {
    ol_aspect_override a{};
    a.structSize = sizeof(a);
    a.priority = priority;
    a.numerator = num;
    a.denominator = den;
    return a;
}

ol_unit_effect_desc effectDesc(ol_unit unit, const char* path) {
    ol_unit_effect_desc d{};
    d.structSize = sizeof(d);
    d.unit = unit;
    d.effectPath = path;
    d.scale = 1.0f;
    d.tint = 0xFFFFFFFFu;
    return d;
}

ol_sound_desc soundDesc(uint32_t id, const char* name, const char* path) {
    ol_sound_desc d{};
    d.structSize = sizeof(d);
    d.soundId = id;
    d.channel = OL_SOUND_CH_EFFECTS;
    d.name = name;
    d.path = path;
    d.volume = 1.0f;
    d.pitch = 1.0f;
    return d;
}

// ---- Asset, colour and sound callbacks -------------------------------------------

struct AssetProbe {
    uint32_t decision = OL_DECIDE_PASS;
    const char* write = nullptr;
    std::vector<std::string>* order = nullptr;
    const char* tag = "";
    ol_asset_query seen{};
    int calls = 0;
    std::function<void()> inside;
};

uint32_t OL_CALL assetCb(const ol_asset_query* q, const ol_uix_text_sink* asset, void* ud) OL_NOEXCEPT_TYPE {
    auto* p = static_cast<AssetProbe*>(ud);
    ++p->calls;
    p->seen = *q;
    if (p->order) p->order->push_back(p->tag);
    if (p->inside) p->inside();
    if (p->write) asset->append(asset->context, p->write, OL_TEXT_NUL_TERMINATED);
    return p->decision;
}

struct ColorProbe {
    uint32_t decision = OL_DECIDE_PASS;
    uint32_t palette = 0;
    ol_color tint = 0;
    ol_item_color_query seen{};
    int calls = 0;
};

uint32_t OL_CALL colorCb(const ol_item_color_query* q, uint32_t* pal, ol_color* tint, void* ud) OL_NOEXCEPT_TYPE {
    auto* p = static_cast<ColorProbe*>(ud);
    ++p->calls;
    p->seen = *q;
    if (p->decision != OL_DECIDE_PASS) {
        *pal = p->palette;
        *tint = p->tint;
    }
    return p->decision;
}

struct SoundProbe {
    uint32_t decision = OL_DECIDE_PASS;
    uint32_t flags = 0;
    float scale = 1.0f;
    ol_sound_query seen{};
    int calls = 0;
    std::function<void()> inside;
};

uint32_t OL_CALL soundCb(const ol_sound_query* q, uint32_t* flags, float* scale, void* ud) OL_NOEXCEPT_TYPE {
    auto* p = static_cast<SoundProbe*>(ud);
    ++p->calls;
    p->seen = *q;
    if (p->inside) p->inside();
    *flags = p->flags;
    *scale = p->scale;
    return p->decision;
}

// A core-side text sink the tests hand to decideAsset (as a host would).
struct HostSink {
    std::string text;
    ol_uix_text_sink sink{};
    explicit HostSink(const char* initial) : text(initial) {
        sink.structSize = OL_UIX_TEXT_SINK_V1_SIZE;
        sink.maxBytes = 65536;
        sink.context = this;
        sink.append = [](void* c, const char* t, size_t n) noexcept -> ol_result {
            auto* s = static_cast<HostSink*>(c);
            s->text.append(t, n == OL_TEXT_NUL_TERMINATED ? std::strlen(t) : n);
            return OL_OK;
        };
        sink.clear = [](void* c) noexcept -> ol_result {
            static_cast<HostSink*>(c)->text.clear();
            return OL_OK;
        };
        sink.length = [](void* c) noexcept -> size_t { return static_cast<HostSink*>(c)->text.size(); };
        sink.read = [](void* c, char* buf, size_t cap, size_t* len) noexcept -> ol_result {
            auto* s = static_cast<HostSink*>(c);
            *len = s->text.size();
            if (buf == nullptr) return OL_OK;
            if (cap <= s->text.size()) return OL_ERR_BUFFER_TOO_SMALL;
            std::memcpy(buf, s->text.c_str(), s->text.size() + 1);
            return OL_OK;
        };
    }
};

// =====================================================================================
// Tables, binding and graceful degradation
// =====================================================================================

void test_tables() {
    Env env;
    const ol_render_api* r = env.r();
    const ol_audio_api* a = env.a();
    CHECK(r->structSize == OL_RENDER_API_V1_SIZE);
    CHECK(r->version == OL_RENDER_VERSION);
    CHECK(a->structSize == OL_AUDIO_API_V1_SIZE);
    CHECK(a->version == OL_AUDIO_VERSION);
    CHECK(OL_STRUCT_HAS_FIELD(r, ol_render_api, getSettings));
    CHECK(OL_STRUCT_HAS_FIELD(a, ol_audio_api, getSoundTableInfo));
    CHECK(r->pushCamera && r->pushVisual && r->pushAspect && r->updateCamera && r->updateVisual &&
          r->updateAspect && r->removeOverride && r->attachUnitEffect && r->detachUnitEffect &&
          r->enumUnitEffects && r->addAssetHook && r->addItemColorHook && r->removeHook && r->getStats &&
          r->getSettings);
    CHECK(a->play && a->stop && a->lookupSound && a->addSoundHook && a->removeSoundHook && a->getVolumes &&
          a->getSoundTableInfo);
    CHECK(env.fake.bindCoreCalls == 1);
    CHECK(env.fake.hooks != nullptr && env.fake.hooks->structSize == OL_RENDER_AUDIO_CORE_HOOKS_V1_SIZE);
    CHECK(env.fake.coreContext == &env.svc);
    CHECK(env.fake.activeCalls == 1 && env.fake.activeMask == 0);
    // A null plugin is refused.
    ol_render_stats st{};
    st.structSize = sizeof(st);
    CHECK(r->getStats(ol_plugin{0}, &st) == OL_ERR_INVALID_ARG);
}

void test_unbound_degrades() {
    Env env(false);
    CHECK(!env.svc.backendBound());
    const ol_render_api* r = env.r();
    const ol_audio_api* a = env.a();
    ol_render_override o{};
    ol_camera_override c = camera(OL_CAMERA_ZOOM, 0, 2.0f);
    CHECK(r->pushCamera(P1, &c, &o) == OL_ERR_UNSUPPORTED);
    CHECK(OL_HANDLE_IS_NULL(o));
    ol_visual_override v = visual(OL_VISUAL_GAMMA, 0, 1.2f);
    CHECK(r->pushVisual(P1, &v, &o) == OL_ERR_UNSUPPORTED);
    ol_aspect_override as = aspect(0, 21, 9);
    CHECK(r->pushAspect(P1, &as, &o) == OL_ERR_UNSUPPORTED);
    CHECK(r->removeOverride(P1, ol_render_override{1}) == OL_ERR_UNSUPPORTED);
    ol_unit_effect fx{};
    ol_unit_effect_desc d = effectDesc(unitOf(OL_UNIT_MONSTER, 5), "fx/glow");
    CHECK(r->attachUnitEffect(P1, &d, &fx) == OL_ERR_UNSUPPORTED);
    uint32_t n = 7;
    CHECK(r->enumUnitEffects(P1, ol_unit{0}, nullptr, 0, &n) == OL_ERR_UNSUPPORTED);
    AssetProbe ap;
    ol_render_hook h{};
    CHECK(r->addAssetHook(P1, OL_ASSET_DECIDE_MODEL, 0, assetCb, &ap, &h) == OL_ERR_UNSUPPORTED);
    ol_render_stats st{};
    st.structSize = sizeof(st);
    CHECK(r->getStats(P1, &st) == OL_ERR_UNSUPPORTED);
    ol_render_settings set{};
    set.structSize = sizeof(set);
    CHECK(r->getSettings(P1, &set) == OL_ERR_UNSUPPORTED);
    ol_sound s{};
    ol_sound_desc sd = soundDesc(3, nullptr, nullptr);
    CHECK(a->play(P1, &sd, &s) == OL_ERR_UNSUPPORTED);
    uint32_t id = 0;
    CHECK(a->lookupSound(P1, "item_drop", &id) == OL_ERR_UNSUPPORTED);
    ol_sound_volumes vol{};
    vol.structSize = sizeof(vol);
    CHECK(a->getVolumes(P1, &vol) == OL_ERR_UNSUPPORTED);
    ol_sound_table_info ti{};
    ti.structSize = sizeof(ti);
    CHECK(a->getSoundTableInfo(P1, &ti) == OL_ERR_UNSUPPORTED);
    SoundProbe sp;
    ol_sound_hook sh{};
    CHECK(a->addSoundHook(P1, 0, soundCb, &sp, &sh) == OL_ERR_UNSUPPORTED);
    // Every failure left a detail line.
    CHECK(env.details.size() >= 10);
    // [render] settings are core values: they answer even without a backend.
    CHECK(env.svc.applyRenderSetting("classic_width", "1280") == OL_OK);
    CHECK(r->getSettings(P1, &set) == OL_OK && set.classicWidth == 1280);
    // Decision points without a backend are harmless.
    uint32_t flags = 9;
    float scale = 9.0f;
    CHECK(env.svc.decideSound(1, 0, 0, ol_unit_ref{0, 0}, 0, 1.0f, &flags, &scale) == OL_DECIDE_PASS);
    CHECK(flags == 0 && scale == 1.0f);
}

void test_bind_validation() {
    Env env(false);
    CHECK(env.svc.bindBackend(nullptr, nullptr) == OL_ERR_INVALID_ARG);
    ol_render_audio_backend t = env.fake.table();
    t.structSize = OL_RENDER_AUDIO_BACKEND_V1_SIZE - 8; // truncated: getSoundTableInfo missing
    CHECK(env.svc.bindBackend(&t, &env.fake) == OL_ERR_BAD_STRUCT_SIZE);
    CHECK(!env.svc.backendBound());
    t = env.fake.table();
    t.reserved = 1;
    CHECK(env.svc.bindBackend(&t, &env.fake) == OL_ERR_INVALID_ARG);
    CHECK(!env.svc.backendBound());
    CHECK(env.fake.bindCoreCalls == 0);
    // A newer host (larger structSize) binds.
    struct Bigger {
        ol_render_audio_backend v1;
        void* extra;
    } big{env.fake.table(), nullptr};
    big.v1.structSize = sizeof(big);
    CHECK(env.svc.bindBackend(&big.v1, &env.fake) == OL_OK);
    CHECK(env.svc.backendBound());
    env.svc.unbindBackend();
    CHECK(!env.svc.backendBound());
    ol_sound_volumes vol{};
    vol.structSize = sizeof(vol);
    CHECK(env.a()->getVolumes(P1, &vol) == OL_ERR_UNSUPPORTED);
}

void test_null_slots() {
    Env env(false);
    ol_render_audio_backend t = env.fake.table();
    t.setCamera = nullptr;
    t.attachUnitEffect = nullptr;
    t.playSound = nullptr;
    t.getStats = nullptr;
    t.getVolumes = nullptr;
    t.lookupSound = nullptr;
    t.getSoundTableInfo = nullptr;
    t.setActiveHooks = nullptr;
    CHECK(env.svc.bindBackend(&t, &env.fake) == OL_OK);
    ol_render_override o{};
    ol_camera_override c = camera(OL_CAMERA_ZOOM, 0, 2.0f);
    CHECK(env.r()->pushCamera(P1, &c, &o) == OL_ERR_UNSUPPORTED);
    ol_visual_override v = visual(OL_VISUAL_GAMMA, 0, 1.2f);
    CHECK(env.r()->pushVisual(P1, &v, &o) == OL_OK); // other slots still work
    ol_unit_effect fx{};
    ol_unit_effect_desc d = effectDesc(unitOf(OL_UNIT_MONSTER, 5), "fx/glow");
    CHECK(env.r()->attachUnitEffect(P1, &d, &fx) == OL_ERR_UNSUPPORTED);
    ol_sound s{};
    ol_sound_desc sd = soundDesc(3, nullptr, nullptr);
    CHECK(env.a()->play(P1, &sd, &s) == OL_ERR_UNSUPPORTED);
    ol_render_stats st{};
    st.structSize = sizeof(st);
    CHECK(env.r()->getStats(P1, &st) == OL_ERR_UNSUPPORTED);
    ol_sound_volumes vol{};
    vol.structSize = sizeof(vol);
    CHECK(env.a()->getVolumes(P1, &vol) == OL_ERR_UNSUPPORTED);
    uint32_t id = 0;
    CHECK(env.a()->lookupSound(P1, "item_drop", &id) == OL_ERR_UNSUPPORTED);
    ol_sound_table_info ti{};
    ti.structSize = sizeof(ti);
    CHECK(env.a()->getSoundTableInfo(P1, &ti) == OL_ERR_UNSUPPORTED);
    // No setActiveHooks: hooks still register (the host calls every decision point).
    AssetProbe ap;
    ol_render_hook h{};
    CHECK(env.r()->addAssetHook(P1, OL_ASSET_DECIDE_MODEL, 0, assetCb, &ap, &h) == OL_OK);
    // Looping needs stopSound.
    ol_render_audio_backend t2 = env.fake.table();
    t2.stopSound = nullptr;
    CHECK(env.svc.bindBackend(&t2, &env.fake) == OL_OK);
    sd.flags = OL_SOUND_FLAG_LOOP;
    CHECK(env.a()->play(P1, &sd, &s) == OL_ERR_UNSUPPORTED);
    sd.flags = 0;
    CHECK(env.a()->play(P1, &sd, &s) == OL_OK);
    CHECK(env.a()->stop(P1, s) == OL_ERR_UNSUPPORTED);
}

void test_bindcore_failure() {
    Env env(false);
    env.fake.bindCoreRc = OL_ERR_INTERNAL;
    CHECK(env.svc.bindBackend(&env.table, &env.fake) == OL_OK);
    CHECK(env.logged("bindCore failed"));
    AssetProbe ap;
    ColorProbe cp;
    SoundProbe sp;
    ol_render_hook h{};
    ol_sound_hook sh{};
    CHECK(env.r()->addAssetHook(P1, OL_ASSET_DECIDE_MODEL, 0, assetCb, &ap, &h) == OL_ERR_UNSUPPORTED);
    CHECK(env.r()->addItemColorHook(P1, 0, colorCb, &cp, &h) == OL_ERR_UNSUPPORTED);
    CHECK(env.a()->addSoundHook(P1, 0, soundCb, &sp, &sh) == OL_ERR_UNSUPPORTED);
    // Overrides do not need the core hooks.
    ol_render_override o{};
    ol_camera_override c = camera(OL_CAMERA_ZOOM, 0, 2.0f);
    CHECK(env.r()->pushCamera(P1, &c, &o) == OL_OK);
    // A NULL bindCore behaves the same.
    ol_render_audio_backend t = env.fake.table();
    t.bindCore = nullptr;
    CHECK(env.svc.bindBackend(&t, &env.fake) == OL_OK);
    CHECK(env.r()->addAssetHook(P1, OL_ASSET_DECIDE_MODEL, 0, assetCb, &ap, &h) == OL_ERR_UNSUPPORTED);
}

// =====================================================================================
// Overrides [RC-01, RC-02, RC-03]
// =====================================================================================

void test_camera_layering() { // RC-01
    Env env;
    const ol_render_api* r = env.r();
    ol_render_override low{}, high{}, tie{};
    ol_camera_override c1 = camera(OL_CAMERA_ZOOM | OL_CAMERA_PITCH, 0, 1.5f);
    CHECK(r->pushCamera(P1, &c1, &low) == OL_OK);
    CHECK(!OL_HANDLE_IS_NULL(low));
    CHECK(env.fake.hasCamera && env.fake.camera.fields == (OL_CAMERA_ZOOM | OL_CAMERA_PITCH));
    CHECK(env.fake.camera.zoom == 1.5f && env.fake.camera.pitchDegrees == 45.0f);
    CHECK(env.fake.camera.structSize == sizeof(ol_render_be_camera));

    // A higher priority record sets zoom and offset; pitch still comes from below.
    ol_camera_override c2 = camera(OL_CAMERA_ZOOM | OL_CAMERA_OFFSET, 10, 3.0f);
    CHECK(r->pushCamera(P2, &c2, &high) == OL_OK);
    CHECK(env.fake.camera.fields == (OL_CAMERA_ZOOM | OL_CAMERA_PITCH | OL_CAMERA_OFFSET));
    CHECK(env.fake.camera.zoom == 3.0f && env.fake.camera.pitchDegrees == 45.0f);
    CHECK(env.fake.camera.offsetX == 1.5f && env.fake.camera.offsetY == -2.5f);

    // Ties go to the newest record.
    ol_camera_override c3 = camera(OL_CAMERA_ZOOM, 10, 4.0f);
    CHECK(r->pushCamera(P1, &c3, &tie) == OL_OK);
    CHECK(env.fake.camera.zoom == 4.0f);

    // Removing restores what lies below.
    CHECK(r->removeOverride(P1, tie) == OL_OK);
    CHECK(env.fake.camera.zoom == 3.0f);
    CHECK(r->removeOverride(P2, high) == OL_OK);
    CHECK(env.fake.camera.zoom == 1.5f && env.fake.camera.fields == (OL_CAMERA_ZOOM | OL_CAMERA_PITCH));
    // ... down to the user's settings (NULL).
    CHECK(r->removeOverride(P1, low) == OL_OK);
    CHECK(!env.fake.hasCamera);
    CHECK(r->removeOverride(P1, low) == OL_ERR_STALE_HANDLE);
}

void test_camera_follow_and_fov() { // RC-01
    Env env;
    const ol_render_api* r = env.r();
    ol_render_override o{};
    ol_camera_override c = camera(OL_CAMERA_FOLLOW | OL_CAMERA_FOV, 0, 1.0f);
    c.follow = unitOf(OL_UNIT_MONSTER, 77);
    CHECK(r->pushCamera(P1, &c, &o) == OL_OK);
    CHECK(env.fake.camera.follow.type == OL_UNIT_MONSTER && env.fake.camera.follow.id == 77);
    CHECK(env.fake.camera.fovDegrees == 60.0f);
    // Null follow = the local player.
    c.follow = ol_unit{0};
    CHECK(r->updateCamera(P1, o, &c) == OL_OK);
    CHECK(env.fake.camera.follow.type == 0 && env.fake.camera.follow.id == 0);
    // A stale unit is refused and the record keeps its values.
    env.staleUnits.push_back(unitOf(OL_UNIT_MONSTER, 78).value);
    c.follow = unitOf(OL_UNIT_MONSTER, 78);
    CHECK(r->updateCamera(P1, o, &c) == OL_ERR_STALE_HANDLE);
    ol_render_override o2{};
    CHECK(r->pushCamera(P1, &c, &o2) == OL_ERR_STALE_HANDLE);
    CHECK(OL_HANDLE_IS_NULL(o2));
}

void test_camera_validation() {
    Env env;
    const ol_render_api* r = env.r();
    ol_render_override o{};
    ol_camera_override c = camera(0x20u, 0, 1.0f); // unknown field bit
    CHECK(r->pushCamera(P1, &c, &o) == OL_ERR_INVALID_ARG);
    c = camera(OL_CAMERA_ZOOM, 0, 0.0f);
    CHECK(r->pushCamera(P1, &c, &o) == OL_ERR_INVALID_ARG);
    c = camera(OL_CAMERA_ZOOM, 0, NAN);
    CHECK(r->pushCamera(P1, &c, &o) == OL_ERR_INVALID_ARG);
    c = camera(OL_CAMERA_FOV, 0, 1.0f);
    c.fovDegrees = 180.0f;
    CHECK(r->pushCamera(P1, &c, &o) == OL_ERR_INVALID_ARG);
    c = camera(OL_CAMERA_PITCH, 0, 1.0f);
    c.pitchDegrees = 91.0f;
    CHECK(r->pushCamera(P1, &c, &o) == OL_ERR_INVALID_ARG);
    c = camera(OL_CAMERA_OFFSET, 0, 1.0f);
    c.offsetX = INFINITY;
    CHECK(r->pushCamera(P1, &c, &o) == OL_ERR_INVALID_ARG);
    // Values of fields not set are not checked.
    c = camera(OL_CAMERA_PITCH, 0, NAN);
    CHECK(r->pushCamera(P1, &c, &o) == OL_OK);
    CHECK(r->pushCamera(P1, nullptr, &o) == OL_ERR_INVALID_ARG);
    CHECK(r->pushCamera(P1, &c, nullptr) == OL_ERR_INVALID_ARG);
    CHECK(env.fake.cameraCalls == 1);
}

void test_override_ownership() {
    Env env;
    const ol_render_api* r = env.r();
    ol_render_override cam{}, vis{};
    ol_camera_override c = camera(OL_CAMERA_ZOOM, 0, 2.0f);
    ol_visual_override v = visual(OL_VISUAL_GAMMA, 0, 1.2f);
    CHECK(r->pushCamera(P1, &c, &cam) == OL_OK);
    CHECK(r->pushVisual(P1, &v, &vis) == OL_OK);
    CHECK(cam.value != vis.value);
    // Another plugin's record.
    CHECK(r->updateCamera(P2, cam, &c) == OL_ERR_DENIED);
    CHECK(r->removeOverride(P2, cam) == OL_ERR_DENIED);
    // A record of another kind.
    CHECK(r->updateVisual(P1, cam, &v) == OL_ERR_TYPE_MISMATCH);
    CHECK(r->updateCamera(P1, vis, &c) == OL_ERR_TYPE_MISMATCH);
    ol_aspect_override as = aspect(0, 21, 9);
    CHECK(r->updateAspect(P1, cam, &as) == OL_ERR_TYPE_MISMATCH);
    // An unknown handle.
    CHECK(r->updateCamera(P1, ol_render_override{424242}, &c) == OL_ERR_STALE_HANDLE);
    // update replaces the values.
    c.zoom = 2.5f;
    CHECK(r->updateCamera(P1, cam, &c) == OL_OK);
    CHECK(env.fake.camera.zoom == 2.5f);
    v.gamma = 2.0f;
    CHECK(r->updateVisual(P1, vis, &v) == OL_OK);
    CHECK(env.fake.visual.gamma == 2.0f);
}

void test_visual_layering() { // RC-02
    Env env;
    const ol_render_api* r = env.r();
    ol_render_override a{}, b{};
    ol_visual_override v1 = visual(OL_VISUAL_GAMMA | OL_VISUAL_FOG | OL_VISUAL_PARTICLES, 5, 1.2f);
    CHECK(r->pushVisual(P1, &v1, &a) == OL_OK);
    CHECK(env.fake.hasVisual && env.fake.visual.fields == (OL_VISUAL_GAMMA | OL_VISUAL_FOG | OL_VISUAL_PARTICLES));
    CHECK(env.fake.visual.structSize == OL_VISUAL_OVERRIDE_V1_SIZE);
    CHECK(env.fake.visual.gamma == 1.2f && env.fake.visual.fogDensity == 0.5f && env.fake.visual.particles == 0);
    ol_visual_override v2 = visual(OL_VISUAL_GAMMA | OL_VISUAL_BLOOM | OL_VISUAL_SCREEN_SHAKE |
                                       OL_VISUAL_AMBIENT | OL_VISUAL_EFFECT_OPACITY,
                                   1, 2.0f);
    CHECK(r->pushVisual(P2, &v2, &b) == OL_OK);
    // P1 (priority 5) keeps gamma; P2 adds the others.
    CHECK(env.fake.visual.gamma == 1.2f);
    CHECK(env.fake.visual.bloom == 0.1f && env.fake.visual.ambientBoost == 0.25f);
    CHECK(env.fake.visual.effectOpacity == 0.75f && env.fake.visual.screenShake == 0.0f);
    CHECK(r->removeOverride(P1, a) == OL_OK);
    CHECK(env.fake.visual.gamma == 2.0f && (env.fake.visual.fields & OL_VISUAL_FOG) == 0);
    CHECK(r->removeOverride(P2, b) == OL_OK);
    CHECK(!env.fake.hasVisual);
    // Validation.
    ol_visual_override bad = visual(OL_VISUAL_PARTICLES, 0, 1.0f);
    bad.particles = 2;
    CHECK(r->pushVisual(P1, &bad, &a) == OL_ERR_INVALID_ARG);
    bad = visual(OL_VISUAL_BLOOM, 0, 1.0f);
    bad.bloom = 1.5f;
    CHECK(r->pushVisual(P1, &bad, &a) == OL_ERR_INVALID_ARG);
    bad = visual(0x80u, 0, 1.0f);
    CHECK(r->pushVisual(P1, &bad, &a) == OL_ERR_INVALID_ARG);
    bad = visual(OL_VISUAL_GAMMA, 0, -1.0f);
    CHECK(r->pushVisual(P1, &bad, &a) == OL_ERR_INVALID_ARG);
}

void test_aspect_override() { // RC-03
    Env env;
    const ol_render_api* r = env.r();
    ol_render_override a{}, b{};
    ol_aspect_override wide = aspect(0, 21, 9);
    wide.flags = OL_ASPECT_PILLARBOX;
    wide.reserved = 77; // ignored
    CHECK(r->pushAspect(P1, &wide, &a) == OL_OK);
    CHECK(env.fake.hasAspect && env.fake.aspect.numerator == 21 && env.fake.aspect.denominator == 9);
    CHECK(env.fake.aspect.flags == OL_ASPECT_PILLARBOX && env.fake.aspect.reserved == 0);
    ol_aspect_override stock = aspect(3, 0, 0); // 0/0 = stock handling, at a higher priority
    CHECK(r->pushAspect(P2, &stock, &b) == OL_OK);
    CHECK(env.fake.hasAspect && env.fake.aspect.numerator == 0 && env.fake.aspect.denominator == 0);
    CHECK(r->removeOverride(P2, b) == OL_OK);
    CHECK(env.fake.aspect.numerator == 21);
    ol_aspect_override bad = aspect(0, 21, 0);
    CHECK(r->pushAspect(P1, &bad, &b) == OL_ERR_INVALID_ARG);
    bad = aspect(0, 100, 1);
    CHECK(r->pushAspect(P1, &bad, &b) == OL_ERR_INVALID_ARG);
    bad = aspect(0, 32, 9);
    bad.flags = 0x2u;
    CHECK(r->pushAspect(P1, &bad, &b) == OL_ERR_INVALID_ARG);
    ol_aspect_override w2 = aspect(0, 32, 9);
    CHECK(r->updateAspect(P1, a, &w2) == OL_OK);
    CHECK(env.fake.aspect.numerator == 32);
    CHECK(r->removeOverride(P1, a) == OL_OK);
    CHECK(!env.fake.hasAspect);
}

// The host shows num:den, or stock when num is 0 and no record was sent.
bool shows(const Env& env, uint32_t num, uint32_t den) {
    return env.fake.hasAspect && env.fake.aspect.numerator == num && env.fake.aspect.denominator == den &&
           env.fake.aspect.structSize == OL_ASPECT_OVERRIDE_V1_SIZE;
}

void test_aspect_stacking() { // RC-03
    Env env;
    const ol_render_api* r = env.r();
    ol_render_override low{}, high{}, tie{};
    ol_aspect_override a = aspect(5, 21, 9);
    CHECK(r->pushAspect(P1, &a, &high) == OL_OK && shows(env, 21, 9));
    a = aspect(-5, 4, 3);
    CHECK(r->pushAspect(P2, &a, &low) == OL_OK && shows(env, 21, 9));
    a = aspect(5, 32, 9);
    CHECK(r->pushAspect(P3, &a, &tie) == OL_OK && shows(env, 32, 9)); // same priority: newest wins
    a = aspect(5, 16, 10);
    CHECK(r->updateAspect(P1, high, &a) == OL_OK && shows(env, 32, 9)); // an update is not newer
    a = aspect(6, 16, 10);
    CHECK(r->updateAspect(P1, high, &a) == OL_OK && shows(env, 16, 10));
    a = aspect(-9, 16, 10);
    CHECK(r->updateAspect(P1, high, &a) == OL_OK && shows(env, 32, 9));
    CHECK(r->removeOverride(P3, tie) == OL_OK && shows(env, 4, 3));
    CHECK(r->removeOverride(P2, low) == OL_OK && shows(env, 16, 10));
    CHECK(r->removeOverride(P1, high) == OL_OK && !env.fake.hasAspect);
}

void test_aspect_pillarbox() { // RC-03
    Env env;
    const ol_render_api* r = env.r();
    ol_aspect_override base = aspect(0, 21, 9);
    base.flags = OL_ASPECT_PILLARBOX;
    CHECK(env.svc.setUserAspect(&base) == OL_OK);
    CHECK(shows(env, 21, 9) && env.fake.aspect.flags == OL_ASPECT_PILLARBOX);
    ol_render_override o{};
    ol_aspect_override over = aspect(0, 32, 9);
    CHECK(r->pushAspect(P1, &over, &o) == OL_OK && env.fake.aspect.flags == 0);
    over.flags = OL_ASPECT_PILLARBOX;
    CHECK(r->updateAspect(P1, o, &over) == OL_OK && env.fake.aspect.flags == OL_ASPECT_PILLARBOX);
    over.flags = 0;
    CHECK(r->updateAspect(P1, o, &over) == OL_OK && env.fake.aspect.flags == 0);
    CHECK(r->removeOverride(P1, o) == OL_OK);
    CHECK(shows(env, 21, 9) && env.fake.aspect.flags == OL_ASPECT_PILLARBOX);
    base.flags = 0;
    CHECK(env.svc.setUserAspect(&base) == OL_OK && shows(env, 21, 9) && env.fake.aspect.flags == 0);
}

void test_aspect_validation() { // RC-03
    Env env;
    const ol_render_api* r = env.r();
    ol_aspect_override base = aspect(0, 21, 9);
    CHECK(env.svc.setUserAspect(&base) == OL_OK);
    ol_render_override o{}, none{};
    ol_aspect_override good = aspect(0, 32, 9);
    CHECK(r->pushAspect(P1, &good, &o) == OL_OK);

    std::vector<ol_aspect_override> bad = {aspect(0, 0, 1), aspect(0, 1, 0), aspect(0, 1, 5), aspect(0, 9, 1),
                                           aspect(0, 17, 2)};
    ol_aspect_override b = aspect(0, 16, 9);
    b.flags = 0x2u;
    bad.push_back(b);
    b = aspect(0, 0, 0);
    b.flags = 0x2u;
    bad.push_back(b);

    const int calls = env.fake.aspectCalls;
    for (const ol_aspect_override& v : bad) {
        CHECK(r->pushAspect(P1, &v, &none) == OL_ERR_INVALID_ARG);
        CHECK(r->updateAspect(P1, o, &v) == OL_ERR_INVALID_ARG);
        CHECK(env.svc.setUserAspect(&v) == OL_ERR_INVALID_ARG);
    }
    for (ol_aspect_override v : {aspect(0, 16, 9), aspect(0, 0, 0)}) {
        v.structSize = OL_ASPECT_OVERRIDE_V1_SIZE - 4;
        CHECK(r->pushAspect(P1, &v, &none) == OL_ERR_BAD_STRUCT_SIZE);
        CHECK(r->updateAspect(P1, o, &v) == OL_ERR_BAD_STRUCT_SIZE);
        CHECK(env.svc.setUserAspect(&v) == OL_ERR_INVALID_ARG);
    }
    CHECK(OL_HANDLE_IS_NULL(none));
    CHECK(env.fake.aspectCalls == calls && shows(env, 32, 9));
    CHECK(r->removeOverride(P1, o) == OL_OK && shows(env, 21, 9)); // the user base never moved

    // A nonzero reserved is ignored on every input and reaches the host as 0.
    ol_aspect_override odd = aspect(0, 16, 9);
    odd.reserved = 77;
    CHECK(env.svc.setUserAspect(&odd) == OL_OK && shows(env, 16, 9) && env.fake.aspect.reserved == 0);
    odd = aspect(0, 32, 9);
    odd.reserved = 1;
    CHECK(r->pushAspect(P1, &odd, &o) == OL_OK && shows(env, 32, 9) && env.fake.aspect.reserved == 0);
    odd = aspect(0, 0, 0);
    odd.reserved = 5;
    CHECK(r->updateAspect(P1, o, &odd) == OL_OK && shows(env, 0, 0) && env.fake.aspect.reserved == 0);
    CHECK(r->removeOverride(P1, o) == OL_OK && shows(env, 16, 9) && env.fake.aspect.reserved == 0);
    CHECK(env.svc.setUserAspect(&base) == OL_OK && shows(env, 21, 9));

    for (const ol_aspect_override& v : {aspect(0, 1, 4), aspect(0, 8, 1)}) {
        CHECK(r->pushAspect(P1, &v, &o) == OL_OK && shows(env, v.numerator, v.denominator));
        CHECK(r->removeOverride(P1, o) == OL_OK);
        CHECK(env.svc.setUserAspect(&v) == OL_OK && shows(env, v.numerator, v.denominator));
    }
}

void test_user_aspect() { // RC-03
    Env env(false);
    ol_aspect_override base = aspect(100, 21, 9); // its priority never outranks a plugin
    CHECK(env.svc.setUserAspect(&base) == OL_OK);
    CHECK(env.fake.aspectCalls == 0);
    CHECK(env.svc.bindBackend(&env.table, &env.fake) == OL_OK);
    CHECK(shows(env, 21, 9));
    const ol_render_api* r = env.r();

    ol_render_override o{};
    ol_aspect_override over = aspect(-100, 4, 3);
    CHECK(r->pushAspect(P1, &over, &o) == OL_OK && shows(env, 4, 3));
    base = aspect(0, 16, 10);
    CHECK(env.svc.setUserAspect(&base) == OL_OK && shows(env, 4, 3));
    CHECK(r->removeOverride(P1, o) == OL_OK && shows(env, 16, 10));

    ol_aspect_override stock = aspect(0, 0, 0);
    CHECK(r->pushAspect(P1, &stock, &o) == OL_OK && shows(env, 0, 0));
    CHECK(r->removeOverride(P1, o) == OL_OK && shows(env, 16, 10));
    CHECK(r->pushAspect(P2, &stock, &o) == OL_OK && shows(env, 0, 0));
    env.svc.onPluginUnload(P2);
    CHECK(shows(env, 16, 10));

    CHECK(env.svc.setUserAspect(nullptr) == OL_OK && !env.fake.hasAspect);
    CHECK(env.svc.setUserAspect(&base) == OL_OK && shows(env, 16, 10));
    CHECK(env.svc.setUserAspect(&stock) == OL_OK && !env.fake.hasAspect);
}

void test_user_aspect_unload() { // RC-03
    Env env;
    const ol_render_api* r = env.r();
    ol_aspect_override base = aspect(0, 21, 9);
    CHECK(env.svc.setUserAspect(&base) == OL_OK);
    ol_render_override o{};
    ol_aspect_override a = aspect(0, 4, 3);
    CHECK(r->pushAspect(P1, &a, &o) == OL_OK);
    a = aspect(1, 32, 9);
    CHECK(r->pushAspect(P2, &a, &o) == OL_OK && shows(env, 32, 9));
    env.svc.onPluginUnload(P2);
    CHECK(shows(env, 4, 3));
    env.svc.onPluginUnload(P1);
    CHECK(shows(env, 21, 9));
    CHECK(env.svc.setUserAspect(nullptr) == OL_OK && !env.fake.hasAspect);
}

// A record dropped while unbound must not stay on the host after the next bind.
void test_aspect_rebind_restores_stock() {
    Env env;
    ol_aspect_override base = aspect(0, 21, 9);
    CHECK(env.svc.setUserAspect(&base) == OL_OK);
    env.svc.unbindBackend();
    CHECK(env.svc.setUserAspect(nullptr) == OL_OK && shows(env, 21, 9));
    CHECK(env.svc.bindBackend(&env.table, &env.fake) == OL_OK && !env.fake.hasAspect);

    ol_render_override o{};
    CHECK(env.r()->pushAspect(P1, &base, &o) == OL_OK && shows(env, 21, 9));
    env.svc.unbindBackend();
    env.svc.onPluginUnload(P1);
    CHECK(env.svc.bindBackend(&env.table, &env.fake) == OL_OK && !env.fake.hasAspect);
}

void test_aspect_host_refusal() { // RC-03
    Env env;
    const ol_render_api* r = env.r();
    ol_render_override probe{}, none{};
    ol_aspect_override stock = aspect(-1, 0, 0), a = aspect(0, 21, 9), b = aspect(0, 32, 9);
    // Stock override on top, then removed: reveals what the service holds below.
    const auto below = [&] {
        CHECK(r->pushAspect(P3, &stock, &probe) == OL_OK);
        CHECK(r->removeOverride(P3, probe) == OL_OK);
    };

    env.fake.aspectRc = OL_ERR_UNSUPPORTED;
    CHECK(r->pushAspect(P1, &a, &none) == OL_ERR_UNSUPPORTED && OL_HANDLE_IS_NULL(none));
    CHECK(env.svc.setUserAspect(&a) == OL_ERR_UNSUPPORTED);
    env.fake.aspectRc = OL_OK;
    below();
    CHECK(!env.fake.hasAspect);

    CHECK(env.svc.setUserAspect(&a) == OL_OK);
    env.fake.aspectRc = OL_ERR_UNSUPPORTED;
    CHECK(env.svc.setUserAspect(&b) == OL_ERR_UNSUPPORTED);
    CHECK(r->pushAspect(P1, &b, &none) == OL_ERR_UNSUPPORTED && OL_HANDLE_IS_NULL(none));
    env.fake.aspectRc = OL_OK;
    below();
    CHECK(shows(env, 21, 9));

    ol_render_override o{};
    CHECK(r->pushAspect(P1, &b, &o) == OL_OK);
    env.fake.aspectRc = OL_ERR_UNSUPPORTED;
    ol_aspect_override c = aspect(0, 4, 3);
    CHECK(r->updateAspect(P1, o, &c) == OL_ERR_UNSUPPORTED);
    CHECK(env.svc.setUserAspect(nullptr) == OL_OK); // a clear always takes effect
    CHECK(env.logged("refused the restored aspect"));
    env.fake.aspectRc = OL_OK;
    CHECK(r->pushAspect(P2, &stock, &probe) == OL_OK && shows(env, 32, 9));
    CHECK(r->removeOverride(P1, o) == OL_OK && shows(env, 0, 0));
    CHECK(r->removeOverride(P2, probe) == OL_OK && !env.fake.hasAspect);

    Env noSlot(false);
    noSlot.table.setAspect = nullptr;
    CHECK(noSlot.svc.bindBackend(&noSlot.table, &noSlot.fake) == OL_OK);
    CHECK(noSlot.svc.setUserAspect(&a) == OL_ERR_UNSUPPORTED);
    CHECK(noSlot.svc.setUserAspect(nullptr) == OL_OK);
    noSlot.table = noSlot.fake.table();
    CHECK(noSlot.svc.bindBackend(&noSlot.table, &noSlot.fake) == OL_OK && noSlot.fake.aspectCalls == 0);
}

void test_capabilities() {
    Env env(false);
    CHECK(!env.svc.hasRenderCapability() && !env.svc.hasAudioCapability());
    const ol_render_audio_backend full = env.fake.table();
    ol_render_audio_backend t{};
    t.structSize = full.structSize;
    const auto bound = [&](bool render, bool audio) {
        CHECK(env.svc.bindBackend(&t, &env.fake) == OL_OK);
        CHECK(env.svc.hasRenderCapability() == render && env.svc.hasAudioCapability() == audio);
    };
    bound(false, false);
    t.bindCore = full.bindCore;
    t.setActiveHooks = full.setActiveHooks;
    bound(false, false);

    const auto only = [&](auto slot, bool render, bool audio) {
        t = ol_render_audio_backend{};
        t.structSize = full.structSize;
        t.*slot = full.*slot;
        bound(render, audio);
    };
    only(&ol_render_audio_backend::setCamera, true, false);
    only(&ol_render_audio_backend::setVisual, true, false);
    only(&ol_render_audio_backend::setAspect, true, false);
    only(&ol_render_audio_backend::attachUnitEffect, true, false);
    only(&ol_render_audio_backend::detachUnitEffect, true, false);
    only(&ol_render_audio_backend::getStats, true, false);
    only(&ol_render_audio_backend::getSettings, true, false);
    only(&ol_render_audio_backend::playSound, false, true);
    only(&ol_render_audio_backend::stopSound, false, true);
    only(&ol_render_audio_backend::lookupSound, false, true);
    only(&ol_render_audio_backend::getVolumes, false, true);
    only(&ol_render_audio_backend::getSoundTableInfo, false, true);

    t = full;
    bound(true, true);
    env.svc.unbindBackend();
    CHECK(!env.svc.hasRenderCapability() && !env.svc.hasAudioCapability());
}

void test_override_host_refusal() {
    Env env;
    const ol_render_api* r = env.r();
    ol_render_override a{}, b{};
    ol_camera_override c1 = camera(OL_CAMERA_ZOOM, 0, 1.5f);
    CHECK(r->pushCamera(P1, &c1, &a) == OL_OK);
    env.fake.cameraRc = OL_ERR_UNAVAILABLE;
    ol_camera_override c2 = camera(OL_CAMERA_ZOOM, 9, 5.0f);
    CHECK(r->pushCamera(P2, &c2, &b) == OL_ERR_UNAVAILABLE);
    CHECK(OL_HANDLE_IS_NULL(b));
    env.fake.cameraRc = OL_OK;
    // The refused record is gone: an update of it fails and the next push sees only a.
    CHECK(r->removeOverride(P1, a) == OL_OK);
    CHECK(!env.fake.hasCamera);
    // An update the host refuses rolls back to the old values.
    CHECK(r->pushCamera(P1, &c1, &a) == OL_OK);
    env.fake.cameraRc = OL_ERR_UNAVAILABLE;
    CHECK(r->updateCamera(P1, a, &c2) == OL_ERR_UNAVAILABLE);
    env.fake.cameraRc = OL_OK;
    ol_camera_override pitch = camera(OL_CAMERA_PITCH, 0, 1.0f);
    CHECK(r->pushCamera(P2, &pitch, &b) == OL_OK);
    CHECK(env.fake.camera.zoom == 1.5f); // a still has its first values
}

// =====================================================================================
// Unit effects [RC-05]
// =====================================================================================

void test_unit_effects() {
    Env env;
    const ol_render_api* r = env.r();
    const ol_unit zombie = unitOf(OL_UNIT_MONSTER, 10);
    const ol_unit hero = unitOf(OL_UNIT_PLAYER, 1);
    ol_unit_effect e1{}, e2{}, e3{};
    ol_unit_effect_desc d = effectDesc(zombie, "data/fx/aura_glow");
    d.flags = OL_UNIT_EFFECT_UNDER | OL_UNIT_EFFECT_PULSE;
    d.offsetZ = 2.0f;
    d.scale = 1.5f;
    d.tint = 0xFF00FF00u;
    CHECK(r->attachUnitEffect(P1, &d, &e1) == OL_OK);
    CHECK(env.fake.effects.size() == 1);
    const auto& fx = env.fake.effects[0];
    CHECK(fx.path == "data/fx/aura_glow" && fx.desc.imageId == 0);
    CHECK(fx.desc.unit.type == OL_UNIT_MONSTER && fx.desc.unit.id == 10);
    CHECK(fx.desc.flags == (OL_UNIT_EFFECT_UNDER | OL_UNIT_EFFECT_PULSE));
    CHECK(fx.desc.scale == 1.5f && fx.desc.offsetZ == 2.0f && fx.desc.tint == 0xFF00FF00u);
    // An image billboard.
    ol_unit_effect_desc img = effectDesc(hero, nullptr);
    img.image = ol_image{7};
    CHECK(r->attachUnitEffect(P1, &img, &e2) == OL_OK);
    CHECK(env.fake.effects.back().desc.imageId == 5007);
    img.image = ol_image{99}; // unknown image
    CHECK(r->attachUnitEffect(P1, &img, &e3) == OL_ERR_STALE_HANDLE);
    CHECK(r->attachUnitEffect(P2, &d, &e3) == OL_OK);

    // enum: own effects only; all units or one unit; array copy-out.
    ol_unit_effect list[4] = {};
    uint32_t n = 0;
    CHECK(r->enumUnitEffects(P1, ol_unit{0}, list, 4, &n) == OL_OK && n == 2);
    CHECK(list[0].value == e1.value && list[1].value == e2.value);
    CHECK(r->enumUnitEffects(P1, zombie, list, 4, &n) == OL_OK && n == 1 && list[0].value == e1.value);
    CHECK(r->enumUnitEffects(P1, ol_unit{0}, list, 1, &n) == OL_ERR_BUFFER_TOO_SMALL && n == 2);
    CHECK(r->enumUnitEffects(P1, ol_unit{0}, nullptr, 0, &n) == OL_ERR_BUFFER_TOO_SMALL && n == 2);
    CHECK(r->enumUnitEffects(P1, ol_unit{0}, nullptr, 3, &n) == OL_ERR_INVALID_ARG);
    CHECK(r->enumUnitEffects(P1, ol_unit{0}, list, 4, nullptr) == OL_ERR_INVALID_ARG);

    // detach: own only.
    CHECK(r->detachUnitEffect(P2, e1) == OL_ERR_DENIED);
    CHECK(r->detachUnitEffect(P1, e1) == OL_OK);
    CHECK(env.fake.detached.size() == 1);
    CHECK(r->detachUnitEffect(P1, e1) == OL_ERR_STALE_HANDLE);

    // Validation.
    ol_unit_effect bad{};
    ol_unit_effect_desc both = effectDesc(zombie, "fx/a");
    both.image = ol_image{3};
    CHECK(r->attachUnitEffect(P1, &both, &bad) == OL_ERR_INVALID_ARG);
    ol_unit_effect_desc neither = effectDesc(zombie, nullptr);
    CHECK(r->attachUnitEffect(P1, &neither, &bad) == OL_ERR_INVALID_ARG);
    ol_unit_effect_desc noUnit = effectDesc(ol_unit{0}, "fx/a");
    CHECK(r->attachUnitEffect(P1, &noUnit, &bad) == OL_ERR_INVALID_ARG);
    ol_unit_effect_desc escape = effectDesc(zombie, "../../secret");
    CHECK(r->attachUnitEffect(P1, &escape, &bad) == OL_ERR_INVALID_ARG);
    ol_unit_effect_desc absolute = effectDesc(zombie, "C:/x");
    CHECK(r->attachUnitEffect(P1, &absolute, &bad) == OL_ERR_INVALID_ARG);
    ol_unit_effect_desc zeroScale = effectDesc(zombie, "fx/a");
    zeroScale.scale = 0.0f;
    CHECK(r->attachUnitEffect(P1, &zeroScale, &bad) == OL_ERR_INVALID_ARG);
    ol_unit_effect_desc flags = effectDesc(zombie, "fx/a");
    flags.flags = 0x4u;
    CHECK(r->attachUnitEffect(P1, &flags, &bad) == OL_ERR_INVALID_ARG);
    // The host refuses.
    env.fake.attachRc = OL_ERR_LIMIT;
    ol_unit_effect_desc ok = effectDesc(zombie, "fx/a");
    CHECK(r->attachUnitEffect(P1, &ok, &bad) == OL_ERR_LIMIT && OL_HANDLE_IS_NULL(bad));
}

void test_unit_effects_end_with_unit() { // RC-05
    Env env;
    const ol_render_api* r = env.r();
    const ol_unit a = unitOf(OL_UNIT_MONSTER, 20);
    const ol_unit b = unitOf(OL_UNIT_MONSTER, 21);
    const ol_unit c = unitOf(OL_UNIT_MONSTER, 22);
    ol_unit_effect ea{}, eb{}, ec{};
    ol_unit_effect_desc d = effectDesc(a, "fx/x");
    CHECK(r->attachUnitEffect(P1, &d, &ea) == OL_OK);
    d.unit = b;
    CHECK(r->attachUnitEffect(P1, &d, &eb) == OL_OK);
    d.unit = c;
    CHECK(r->attachUnitEffect(P1, &d, &ec) == OL_OK);
    // a goes stale: its effect leaves the list.
    env.staleUnits.push_back(a.value);
    uint32_t n = 0;
    ol_unit_effect list[4] = {};
    CHECK(r->enumUnitEffects(P1, ol_unit{0}, list, 4, &n) == OL_OK && n == 2);
    CHECK(r->detachUnitEffect(P1, ea) == OL_ERR_STALE_HANDLE);
    CHECK(r->enumUnitEffects(P1, a, list, 4, &n) == OL_ERR_STALE_HANDLE);
    // The core reports b removed.
    env.svc.onUnitRemoved(ol_unit_ref{OL_UNIT_MONSTER, 21});
    CHECK(r->enumUnitEffects(P1, ol_unit{0}, list, 4, &n) == OL_OK && n == 1 && list[0].value == ec.value);
    CHECK(r->detachUnitEffect(P1, eb) == OL_ERR_STALE_HANDLE);
    // detach of an effect whose unit went stale after enum: the host already ended it.
    env.staleUnits.push_back(c.value);
    const size_t before = env.fake.detached.size();
    CHECK(r->detachUnitEffect(P1, ec) == OL_ERR_STALE_HANDLE);
    CHECK(env.fake.detached.size() == before);
}

// =====================================================================================
// Decisions [RC-06, RC-07]
// =====================================================================================

void test_asset_hooks() { // RC-06
    Env env;
    const ol_render_api* r = env.r();
    std::vector<std::string> order;
    AssetProbe late, early, effect;
    late.order = &order;
    late.tag = "late";
    late.decision = OL_DECIDE_HANDLED;
    late.write = "data/global/monsters/zombie_red";
    early.order = &order;
    early.tag = "early";
    ol_render_hook hl{}, he{}, hx{};
    CHECK(r->addAssetHook(P1, OL_ASSET_DECIDE_MODEL, 10, assetCb, &late, &hl) == OL_OK);
    CHECK(r->addAssetHook(P2, OL_ASSET_DECIDE_MODEL, -5, assetCb, &early, &he) == OL_OK);
    CHECK(r->addAssetHook(P2, OL_ASSET_DECIDE_EFFECT, 0, assetCb, &effect, &hx) == OL_OK);
    CHECK(env.fake.activeMask == RenderAudioService::kHookAsset);
    CHECK(r->addAssetHook(P1, 0, 0, assetCb, &late, &hl) == OL_ERR_INVALID_ARG);
    CHECK(r->addAssetHook(P1, 4, 0, assetCb, &late, &hl) == OL_ERR_INVALID_ARG);
    CHECK(r->addAssetHook(P1, 1, 0, nullptr, &late, &hl) == OL_ERR_INVALID_ARG);

    HostSink sink("data/global/monsters/zombie");
    const uint32_t d = env.svc.decideAsset(OL_ASSET_DECIDE_MODEL, OL_UNIT_MONSTER, 33, 7, &sink.sink);
    CHECK(d == OL_DECIDE_HANDLED);
    CHECK(sink.text == "data/global/monsters/zombie_red");
    CHECK(order.size() == 2 && order[0] == "early" && order[1] == "late");
    CHECK(std::strcmp(late.seen.defaultAsset, "data/global/monsters/zombie") == 0);
    CHECK(late.seen.structSize == sizeof(ol_asset_query));
    CHECK(late.seen.kind == OL_ASSET_DECIDE_MODEL && late.seen.unitType == OL_UNIT_MONSTER);
    CHECK(late.seen.classId == 7 && late.seen.unit.value == unitOf(OL_UNIT_MONSTER, 33).value);
    CHECK(effect.calls == 0);

    // A PASS callback's writes are discarded.
    early.write = "garbage";
    late.decision = OL_DECIDE_PASS;
    late.write = nullptr;
    HostSink keep("stock");
    CHECK(env.svc.decideAsset(OL_ASSET_DECIDE_MODEL, OL_UNIT_MONSTER, 1, 1, &keep.sink) == OL_DECIDE_PASS);
    CHECK(keep.text == "stock");

    // HANDLED without an asset counts as PASS.
    late.decision = OL_DECIDE_HANDLED;
    early.write = nullptr;
    CHECK(env.svc.decideAsset(OL_ASSET_DECIDE_MODEL, OL_UNIT_MONSTER, 1, 1, &keep.sink) == OL_DECIDE_PASS);
    CHECK(env.logged("without an asset"));

    // CONSUME hides an effect; elsewhere it counts as PASS (one line).
    effect.decision = OL_DECIDE_CONSUME;
    HostSink fx("fx/stock_glow");
    CHECK(env.svc.decideAsset(OL_ASSET_DECIDE_EFFECT, OL_UNIT_PLAYER, 1, 1, &fx.sink) == OL_DECIDE_CONSUME);
    late.decision = OL_DECIDE_CONSUME;
    CHECK(env.svc.decideAsset(OL_ASSET_DECIDE_MODEL, OL_UNIT_MONSTER, 1, 1, &keep.sink) == OL_DECIDE_PASS);
    CHECK(env.logged("effects only"));
    // An unknown decision counts as PASS.
    late.decision = 7;
    CHECK(env.svc.decideAsset(OL_ASSET_DECIDE_MODEL, OL_UNIT_MONSTER, 1, 1, &keep.sink) == OL_DECIDE_PASS);
    // A bad sink or kind is ignored.
    CHECK(env.svc.decideAsset(OL_ASSET_DECIDE_MODEL, 1, 1, 1, nullptr) == OL_DECIDE_PASS);
    CHECK(env.svc.decideAsset(9, 1, 1, 1, &keep.sink) == OL_DECIDE_PASS);
    HostSink small("x");
    small.sink.structSize = 8;
    CHECK(env.svc.decideAsset(OL_ASSET_DECIDE_MODEL, 1, 1, 1, &small.sink) == OL_DECIDE_PASS);

    // removeHook: own, render hooks only; the mask follows.
    CHECK(r->removeHook(P2, hl) == OL_ERR_DENIED);
    CHECK(r->removeHook(P1, hl) == OL_OK);
    CHECK(r->removeHook(P1, hl) == OL_ERR_STALE_HANDLE);
    CHECK(r->removeHook(P2, he) == OL_OK);
    CHECK(r->removeHook(P2, hx) == OL_OK);
    CHECK(env.fake.activeMask == 0);
}

void test_asset_sink_limit() { // TT-05 sink rule inside RC-06
    Env env;
    struct Big {
        static uint32_t OL_CALL cb(const ol_asset_query*, const ol_uix_text_sink* s, void* ud) OL_NOEXCEPT_TYPE {
            auto* rc = static_cast<ol_result*>(ud);
            std::string chunk(40000, 'a');
            s->append(s->context, chunk.c_str(), chunk.size());
            *rc = s->append(s->context, chunk.c_str(), chunk.size()); // past maxBytes
            size_t len = 0;
            s->read(s->context, nullptr, 0, &len);
            rc[1] = static_cast<ol_result>(len);
            rc[2] = static_cast<ol_result>(s->maxBytes);
            return OL_DECIDE_HANDLED;
        }
    };
    ol_result seen[3] = {0, 0, 0};
    ol_render_hook h{};
    CHECK(env.r()->addAssetHook(P1, OL_ASSET_DECIDE_MODEL, 0, Big::cb, seen, &h) == OL_OK);
    HostSink sink("stock");
    CHECK(env.svc.decideAsset(OL_ASSET_DECIDE_MODEL, 1, 1, 1, &sink.sink) == OL_DECIDE_HANDLED);
    CHECK(seen[0] == OL_ERR_LIMIT);
    CHECK(seen[1] == 65536 && seen[2] == 65536);
    CHECK(sink.text.size() == 65536);
}

void test_item_color_hooks() { // RC-07
    Env env;
    const ol_render_api* r = env.r();
    ColorProbe pass, handled;
    handled.decision = OL_DECIDE_HANDLED;
    handled.palette = 12;
    handled.tint = 0xFF3366FFu;
    ol_render_hook h1{}, h2{};
    CHECK(r->addItemColorHook(P1, 0, colorCb, &pass, &h1) == OL_OK);
    CHECK(r->addItemColorHook(P2, 1, colorCb, &handled, &h2) == OL_OK);
    CHECK(env.fake.activeMask == RenderAudioService::kHookItemColor);
    uint32_t palette = 3;
    ol_color tint = 0xFFFFFFFFu;
    CHECK(env.svc.decideItemColor(ol_unit_ref{OL_UNIT_ITEM, 44}, OL_QUALITY_UNIQUE, &palette, &tint) ==
          OL_DECIDE_HANDLED);
    CHECK(palette == 12 && tint == 0xFF3366FFu);
    CHECK(pass.calls == 1 && handled.calls == 1);
    CHECK(handled.seen.quality == OL_QUALITY_UNIQUE && handled.seen.defaultPalette == 3);
    CHECK(handled.seen.defaultTint == 0xFFFFFFFFu);
    CHECK(handled.seen.item.value == unitOf(OL_UNIT_ITEM, 44).value);
    // CONSUME is not allowed here: PASS, defaults kept.
    handled.decision = OL_DECIDE_CONSUME;
    palette = 3;
    tint = 0xFFFFFFFFu;
    CHECK(env.svc.decideItemColor(ol_unit_ref{OL_UNIT_ITEM, 44}, OL_QUALITY_SET, &palette, &tint) == OL_DECIDE_PASS);
    CHECK(palette == 3 && tint == 0xFFFFFFFFu);
    CHECK(env.logged("CONSUME is not allowed"));
    CHECK(env.svc.decideItemColor(ol_unit_ref{OL_UNIT_ITEM, 44}, 0, nullptr, &tint) == OL_DECIDE_PASS);
    // A sound hook handle is not a render hook.
    SoundProbe sp;
    ol_sound_hook sh{};
    CHECK(env.a()->addSoundHook(P1, 0, soundCb, &sp, &sh) == OL_OK);
    CHECK(r->removeHook(P1, ol_render_hook{sh.value}) == OL_ERR_TYPE_MISMATCH);
    CHECK(env.a()->removeSoundHook(P1, ol_sound_hook{h1.value}) == OL_ERR_TYPE_MISMATCH);
    CHECK(env.fake.activeMask == (RenderAudioService::kHookItemColor | RenderAudioService::kHookSound));
}

// =====================================================================================
// Render facts, events and settings [RC-04, RC-08, RC-10..RC-12]
// =====================================================================================

void test_render_stats() { // RC-08
    Env env;
    const ol_render_api* r = env.r();
    ol_render_stats st{};
    st.structSize = sizeof(st);
    CHECK(r->getStats(P1, &st) == OL_OK);
    CHECK(st.structSize == sizeof(ol_render_stats));
    CHECK(st.mode == OL_RENDER_MODE_HD && st.flags == OL_RENDER_FLAG_VSYNC);
    CHECK(st.width == 2560 && st.height == 1080 && st.fpsX100 == 14400);
    CHECK(st.frameTimeMicros == 6944 && st.gpuMemoryBytes == (1u << 30));
    CHECK(st.poolUsedBytes == 4096 && st.poolCapacityBytes == 65536);
    CHECK(st.cameraPitchDegrees == 30.0f);
    env.fake.statsRc = OL_ERR_UNAVAILABLE;
    CHECK(r->getStats(P1, &st) == OL_ERR_UNAVAILABLE);
    CHECK(r->getStats(P1, nullptr) == OL_ERR_INVALID_ARG);
}

void test_render_events() {
    Env env;
    // Phases only when someone subscribes (bit 3).
    CHECK((env.fake.activeMask & RenderAudioService::kHookRenderPhase) == 0);
    env.svc.setRenderPhaseSubscribers(2);
    CHECK((env.fake.activeMask & RenderAudioService::kHookRenderPhase) != 0);
    const ol_render_audio_core_hooks* h = env.fake.hooks;
    for (uint32_t p = OL_RENDER_PHASE_BEGIN; p <= OL_RENDER_PHASE_PRESENT; ++p) h->renderPhase(p, 42, env.fake.coreContext);
    h->renderPhase(0, 42, env.fake.coreContext); // unknown phase: ignored
    h->renderPhase(5, 42, env.fake.coreContext);
    CHECK(env.count(OL_EVENT_RENDER_PHASE) == 4);
    CHECK(env.events[0].phase == OL_RENDER_PHASE_BEGIN && env.events[3].phase == OL_RENDER_PHASE_PRESENT);
    CHECK(env.events[1].frame == 42);
    h->renderModeChanged(env.fake.coreContext);
    CHECK(env.count(OL_EVENT_RENDER_MODE) == 1);
    env.svc.setRenderPhaseSubscribers(0);
    CHECK((env.fake.activeMask & RenderAudioService::kHookRenderPhase) == 0);
    // A null context is ignored by every hook.
    h->renderModeChanged(nullptr);
    h->soundEnded(1, nullptr);
    CHECK(env.count(OL_EVENT_RENDER_MODE) == 1);
}

void test_render_settings() { // RC-04, RC-10, RC-11, RC-12
    Env env;
    const ol_render_api* r = env.r();
    ol_render_settings s{};
    s.structSize = sizeof(s);
    // Without core values the host's are reported.
    CHECK(r->getSettings(P1, &s) == OL_OK);
    CHECK(s.classicWidth == 1024 && s.classicHeight == 768 && std::strcmp(s.classicFontPath, "fonts/host_font") == 0);
    // The per-mod [render] keys.
    RenderAudioService& svc = env.svc;
    CHECK(svc.applyRenderSetting("classic_width", "1280") == OL_OK);
    CHECK(svc.applyRenderSetting("classic_height", " 720 ") == OL_OK);
    CHECK(svc.applyRenderSetting("model_cache_entries", "8_192") == OL_OK);
    CHECK(svc.applyRenderSetting("pool_bytes", "0x4000000") == OL_OK);
    CHECK(svc.applyRenderSetting("pool_fallback_to_heap", "true") == OL_OK);
    CHECK(svc.applyRenderSetting("classic_draw_list_size", "65536") == OL_OK);
    CHECK(svc.applyRenderSetting("skip_monster_preload", "1") == OL_OK);
    CHECK(svc.applyRenderSetting("skip_hd_ground_plane", "false") == OL_OK);
    CHECK(svc.applyRenderSetting("classic_font_path", "\"data/fonts/classic\"") == OL_OK);
    CHECK(r->getSettings(P1, &s) == OL_OK);
    CHECK(s.structSize == sizeof(ol_render_settings));
    CHECK(s.classicWidth == 1280 && s.classicHeight == 720);
    CHECK(s.modelCacheEntries == 8192 && s.poolBytes == 0x4000000u && s.poolFallbackToHeap == 1);
    CHECK(s.classicDrawListSize == 65536 && s.skipMonsterPreload == 1 && s.skipHdGroundPlane == 0);
    CHECK(std::strcmp(s.classicFontPath, "data/fonts/classic") == 0);
    // Bad values leave the old value; unknown keys are NOT_FOUND.
    CHECK(svc.applyRenderSetting("classic_width", "320") == OL_ERR_INVALID_ARG);
    CHECK(svc.applyRenderSetting("classic_width", "99999") == OL_ERR_INVALID_ARG);
    CHECK(svc.applyRenderSetting("classic_width", "-5") == OL_ERR_INVALID_ARG);
    CHECK(svc.applyRenderSetting("classic_width", "") == OL_ERR_INVALID_ARG);
    CHECK(svc.applyRenderSetting("pool_bytes", "99999999999999999999999") == OL_ERR_INVALID_ARG);
    CHECK(svc.applyRenderSetting("skip_monster_preload", "maybe") == OL_ERR_INVALID_ARG);
    CHECK(svc.applyRenderSetting("classic_font_path", "../outside") == OL_ERR_INVALID_ARG);
    CHECK(svc.applyRenderSetting("classic_font_path", "/abs/font") == OL_ERR_INVALID_ARG);
    CHECK(svc.applyRenderSetting("telemetry", "1") == OL_ERR_NOT_FOUND);
    CHECK(svc.applyRenderSetting(nullptr, "1") == OL_ERR_INVALID_ARG);
    CHECK(r->getSettings(P1, &s) == OL_OK && s.classicWidth == 1280);
    // "" = the stock font.
    CHECK(svc.applyRenderSetting("classic_font_path", "\"\"") == OL_OK);
    CHECK(r->getSettings(P1, &s) == OL_OK && s.classicFontPath[0] == '\0');
    svc.clearRenderSettings();
    CHECK(r->getSettings(P1, &s) == OL_OK && s.classicWidth == 1024);
    CHECK(r->getSettings(P1, nullptr) == OL_ERR_INVALID_ARG);
}

// =====================================================================================
// structSize truncation (api.h rule 1)
// =====================================================================================

void test_struct_size_inputs() {
    Env env;
    const ol_render_api* r = env.r();
    const ol_audio_api* a = env.a();
    ol_render_override o{};
    ol_camera_override c = camera(OL_CAMERA_ZOOM, 0, 2.0f);
    c.structSize = OL_CAMERA_OVERRIDE_V1_SIZE - 4;
    CHECK(r->pushCamera(P1, &c, &o) == OL_ERR_BAD_STRUCT_SIZE);
    c.structSize = 0;
    CHECK(r->pushCamera(P1, &c, &o) == OL_ERR_BAD_STRUCT_SIZE);
    ol_visual_override v = visual(OL_VISUAL_GAMMA, 0, 1.0f);
    v.structSize = OL_VISUAL_OVERRIDE_V1_SIZE - 4;
    CHECK(r->pushVisual(P1, &v, &o) == OL_ERR_BAD_STRUCT_SIZE);
    ol_aspect_override as = aspect(0, 21, 9);
    as.structSize = OL_ASPECT_OVERRIDE_V1_SIZE - 4;
    CHECK(r->pushAspect(P1, &as, &o) == OL_ERR_BAD_STRUCT_SIZE);
    ol_unit_effect fx{};
    ol_unit_effect_desc d = effectDesc(unitOf(OL_UNIT_MONSTER, 1), "fx/a");
    d.structSize = OL_UNIT_EFFECT_DESC_V1_SIZE - 8;
    CHECK(r->attachUnitEffect(P1, &d, &fx) == OL_ERR_BAD_STRUCT_SIZE);
    ol_sound s{};
    ol_sound_desc sd = soundDesc(1, nullptr, nullptr);
    sd.structSize = OL_SOUND_DESC_V1_SIZE - 4;
    CHECK(a->play(P1, &sd, &s) == OL_ERR_BAD_STRUCT_SIZE);
    CHECK(env.fake.cameraCalls == 0 && env.fake.effects.empty() && env.fake.voices.empty());

    // Update paths check too.
    c = camera(OL_CAMERA_ZOOM, 0, 2.0f);
    CHECK(r->pushCamera(P1, &c, &o) == OL_OK);
    c.structSize = 8;
    CHECK(r->updateCamera(P1, o, &c) == OL_ERR_BAD_STRUCT_SIZE);

    // A newer plugin (larger struct): the tail is ignored.
    struct BigCamera {
        ol_camera_override v1;
        uint32_t futureField;
    } big{camera(OL_CAMERA_ZOOM, 0, 3.0f), 0xDEADBEEFu};
    big.v1.structSize = sizeof(big);
    ol_render_override o2{};
    CHECK(r->pushCamera(P2, &big.v1, &o2) == OL_OK);
    CHECK(env.fake.camera.zoom == 3.0f);
    struct BigSound {
        ol_sound_desc v1;
        uint64_t futureField;
    } bigSound{soundDesc(5, nullptr, nullptr), 1};
    bigSound.v1.structSize = sizeof(bigSound);
    CHECK(a->play(P1, &bigSound.v1, &s) == OL_OK);
}

void test_struct_size_outputs() {
    Env env;
    const ol_render_api* r = env.r();
    const ol_audio_api* a = env.a();
    // Too small to hold structSize.
    ol_render_stats st{};
    st.structSize = 2;
    CHECK(r->getStats(P1, &st) == OL_ERR_BAD_STRUCT_SIZE);
    ol_sound_volumes vol{};
    vol.structSize = 0;
    CHECK(a->getVolumes(P1, &vol) == OL_ERR_BAD_STRUCT_SIZE);
    ol_sound_table_info ti{};
    ti.structSize = 3;
    CHECK(a->getSoundTableInfo(P1, &ti) == OL_ERR_BAD_STRUCT_SIZE);
    ol_render_settings set{};
    set.structSize = 1;
    CHECK(r->getSettings(P1, &set) == OL_ERR_BAD_STRUCT_SIZE);

    // An older plugin's smaller buffer: only the whole fields that fit are
    // written; the rest of the caller's buffer is zero-filled, nothing past it.
    unsigned char buf[sizeof(ol_render_stats) + 16];
    std::memset(buf, 0xCC, sizeof(buf));
    const uint32_t partial = static_cast<uint32_t>(offsetof(ol_render_stats, fpsX100));
    std::memcpy(buf, &partial, sizeof(partial));
    CHECK(r->getStats(P1, reinterpret_cast<ol_render_stats*>(buf)) == OL_OK);
    uint32_t written = 0;
    std::memcpy(&written, buf, sizeof(written));
    CHECK(written == partial);
    uint32_t width = 0;
    std::memcpy(&width, buf + offsetof(ol_render_stats, width), sizeof(width));
    CHECK(width == 2560);
    CHECK(buf[partial] == 0xCC && buf[sizeof(ol_render_stats)] == 0xCC);

    // structSize ending mid-field: the cut field is not written, its bytes are zeroed.
    std::memset(buf, 0xCC, sizeof(buf));
    const uint32_t midField = 6; // inside ol_render_stats.mode (4..8)
    std::memcpy(buf, &midField, sizeof(midField));
    CHECK(r->getStats(P1, reinterpret_cast<ol_render_stats*>(buf)) == OL_OK);
    std::memcpy(&written, buf, sizeof(written));
    CHECK(written == 4);
    CHECK(buf[4] == 0 && buf[5] == 0 && buf[6] == 0xCC);
    // A stats cut inside the padding before frameTimeMicros and inside it.
    std::memset(buf, 0xCC, sizeof(buf));
    const uint32_t midWide = static_cast<uint32_t>(offsetof(ol_render_stats, frameTimeMicros) + 4);
    std::memcpy(buf, &midWide, sizeof(midWide));
    CHECK(r->getStats(P1, reinterpret_cast<ol_render_stats*>(buf)) == OL_OK);
    std::memcpy(&written, buf, sizeof(written));
    CHECK(written == offsetof(ol_render_stats, fpsX100) + sizeof(uint32_t));
    for (uint32_t i = written; i < midWide; ++i) CHECK(buf[i] == 0);
    CHECK(buf[midWide] == 0xCC);

    unsigned char vbuf[sizeof(ol_sound_volumes) + 8];
    std::memset(vbuf, 0xCC, sizeof(vbuf));
    const uint32_t vpartial = static_cast<uint32_t>(offsetof(ol_sound_volumes, volume) + 2 * sizeof(float) + 2);
    std::memcpy(vbuf, &vpartial, sizeof(vpartial));
    CHECK(a->getVolumes(P1, reinterpret_cast<ol_sound_volumes*>(vbuf)) == OL_OK);
    std::memcpy(&written, vbuf, sizeof(written));
    CHECK(written == vpartial - 2); // two whole volumes
    CHECK(vbuf[vpartial - 2] == 0 && vbuf[vpartial - 1] == 0 && vbuf[vpartial] == 0xCC);

    // A newer plugin's larger buffer: structSize reports what was written and
    // the declared bytes past sizeof(T) are zero-filled.
    unsigned char tbuf[sizeof(ol_sound_table_info) + 32];
    std::memset(tbuf, 0xCC, sizeof(tbuf));
    const uint32_t bigger = static_cast<uint32_t>(sizeof(ol_sound_table_info) + 16);
    std::memcpy(tbuf, &bigger, sizeof(bigger));
    CHECK(a->getSoundTableInfo(P1, reinterpret_cast<ol_sound_table_info*>(tbuf)) == OL_OK);
    std::memcpy(&written, tbuf, sizeof(written));
    CHECK(written == sizeof(ol_sound_table_info));
    for (uint32_t i = static_cast<uint32_t>(sizeof(ol_sound_table_info)); i < bigger; ++i) CHECK(tbuf[i] == 0);
    CHECK(tbuf[bigger] == 0xCC);
    unsigned char bigStats[sizeof(ol_render_stats) + 24];
    std::memset(bigStats, 0xCC, sizeof(bigStats));
    const uint32_t bigStatsSize = static_cast<uint32_t>(sizeof(bigStats));
    std::memcpy(bigStats, &bigStatsSize, sizeof(bigStatsSize));
    CHECK(r->getStats(P1, reinterpret_cast<ol_render_stats*>(bigStats)) == OL_OK);
    std::memcpy(&written, bigStats, sizeof(written));
    CHECK(written == sizeof(ol_render_stats));
    for (size_t i = sizeof(ol_render_stats); i < sizeof(bigStats); ++i) CHECK(bigStats[i] == 0);

    // The font path is one field: a buffer that cuts it gets none of it.
    unsigned char sbuf[sizeof(ol_render_settings)];
    std::memset(sbuf, 0xCC, sizeof(sbuf));
    const uint32_t spartial = static_cast<uint32_t>(offsetof(ol_render_settings, classicFontPath) + 4);
    std::memcpy(sbuf, &spartial, sizeof(spartial));
    CHECK(r->getSettings(P1, reinterpret_cast<ol_render_settings*>(sbuf)) == OL_OK);
    std::memcpy(&written, sbuf, sizeof(written));
    CHECK(written == offsetof(ol_render_settings, classicFontPath));
    CHECK(std::memcmp(sbuf + written, "\0\0\0\0", 4) == 0 && sbuf[spartial] == 0xCC);
    uint32_t classicWidth = 0;
    std::memcpy(&classicWidth, sbuf + offsetof(ol_render_settings, classicWidth), sizeof(classicWidth));
    CHECK(classicWidth == 1024);
}

// =====================================================================================
// Audio [AU-01..AU-03, AU-05, AU-07]
// =====================================================================================

void test_play_sounds() { // AU-01, AU-02, AU-03
    Env env;
    const ol_audio_api* a = env.a();
    ol_sound s1{}, s2{}, s3{}, s4{};
    // [AU-01] by id and by name.
    ol_sound_desc byId = soundDesc(17, nullptr, nullptr);
    byId.channel = OL_SOUND_CH_UI;
    byId.volume = 0.5f;
    byId.pitch = 1.25f;
    CHECK(a->play(P1, &byId, &s1) == OL_OK);
    CHECK(env.fake.voices.size() == 1 && env.fake.voices[0].desc.soundId == 17);
    CHECK(env.fake.voices[0].desc.channel == OL_SOUND_CH_UI && env.fake.voices[0].desc.volume == 0.5f);
    CHECK(env.fake.voices[0].desc.pitch == 1.25f && env.fake.voices[0].desc.structSize == sizeof(ol_render_be_sound));
    ol_sound_desc byName = soundDesc(0, "item_drop", nullptr);
    CHECK(a->play(P1, &byName, &s2) == OL_OK);
    CHECK(env.fake.voices[1].name == "item_drop" && env.fake.voices[1].path.empty());
    // [AU-02] a VFS file, resolved through the core's VFS rules.
    ol_sound_desc byPath = soundDesc(0, nullptr, "sounds/custom/ping.flac");
    byPath.flags = OL_SOUND_FLAG_LOOP;
    CHECK(a->play(P1, &byPath, &s3) == OL_OK);
    CHECK(env.fake.voices[2].path == "/vfs/mod/sounds/custom/ping.flac");
    CHECK(env.fake.voices[2].desc.flags == OL_SOUND_FLAG_LOOP);
    ol_sound_desc missing = soundDesc(0, nullptr, "sounds/missing.flac");
    CHECK(a->play(P1, &missing, &s4) == OL_ERR_NOT_FOUND);
    // [AU-03] at a unit's position.
    ol_sound_desc positional = soundDesc(9, nullptr, nullptr);
    positional.unit = unitOf(OL_UNIT_MONSTER, 55);
    CHECK(a->play(P1, &positional, &s4) == OL_OK);
    CHECK(env.fake.voices[3].desc.unit.type == OL_UNIT_MONSTER && env.fake.voices[3].desc.unit.id == 55);
    env.staleUnits.push_back(unitOf(OL_UNIT_MONSTER, 56).value);
    positional.unit = unitOf(OL_UNIT_MONSTER, 56);
    ol_sound dead{};
    CHECK(a->play(P1, &positional, &dead) == OL_ERR_STALE_HANDLE);
    // Handles are distinct and never reused.
    CHECK(s1.value != s2.value && s2.value != s3.value && s3.value != s4.value);

    // stop: own only.
    CHECK(a->stop(P2, s3) == OL_ERR_DENIED);
    CHECK(a->stop(P1, s3) == OL_OK);
    CHECK(env.fake.stopped.size() == 1 && env.fake.voices.size() == 3);
    CHECK(a->stop(P1, s3) == OL_ERR_STALE_HANDLE);

    // Validation.
    ol_sound bad{};
    ol_sound_desc d = soundDesc(1, nullptr, nullptr);
    d.channel = OL_SOUND_CHANNEL_COUNT;
    CHECK(a->play(P1, &d, &bad) == OL_ERR_INVALID_ARG);
    d = soundDesc(1, nullptr, nullptr);
    d.volume = 1.5f;
    CHECK(a->play(P1, &d, &bad) == OL_ERR_INVALID_ARG);
    d = soundDesc(1, nullptr, nullptr);
    d.pitch = 0.0f;
    CHECK(a->play(P1, &d, &bad) == OL_ERR_INVALID_ARG);
    d = soundDesc(1, nullptr, nullptr);
    d.flags = 0x2u;
    CHECK(a->play(P1, &d, &bad) == OL_ERR_INVALID_ARG);
    d = soundDesc(1, "item_drop", "sounds/a.flac");
    CHECK(a->play(P1, &d, &bad) == OL_ERR_INVALID_ARG);
    d = soundDesc(1, "", nullptr);
    CHECK(a->play(P1, &d, &bad) == OL_ERR_INVALID_ARG);
    const std::string longName(64, 'n');
    d = soundDesc(1, longName.c_str(), nullptr);
    CHECK(a->play(P1, &d, &bad) == OL_ERR_INVALID_ARG);
    d = soundDesc(1, nullptr, "../x.flac");
    CHECK(a->play(P1, &d, &bad) == OL_ERR_INVALID_ARG);
    d = soundDesc(1, nullptr, "\\\\server\\x.flac");
    CHECK(a->play(P1, &d, &bad) == OL_ERR_INVALID_ARG);
    CHECK(a->play(P1, nullptr, &bad) == OL_ERR_INVALID_ARG);
    // The host refuses.
    env.fake.playRc = OL_ERR_UNAVAILABLE;
    d = soundDesc(1, nullptr, nullptr);
    CHECK(a->play(P1, &d, &bad) == OL_ERR_UNAVAILABLE && OL_HANDLE_IS_NULL(bad));

    // lookupSound (ANY).
    uint32_t id = 0;
    CHECK(a->lookupSound(P1, "quest_done", &id) == OL_OK && id == 12);
    CHECK(a->lookupSound(P1, "nope", &id) == OL_ERR_NOT_FOUND);
    CHECK(a->lookupSound(P1, "", &id) == OL_ERR_INVALID_ARG);
    CHECK(a->lookupSound(P1, nullptr, &id) == OL_ERR_INVALID_ARG);
}

void test_play_without_path_resolver() { // AU-02
    Env env;
    CoreBindings b = env.bindings();
    b.resolveSoundPath = nullptr;
    env.svc.setCoreBindings(b);
    ol_sound s{};
    ol_sound_desc d = soundDesc(0, nullptr, "sounds/raw.ogg");
    CHECK(env.a()->play(P1, &d, &s) == OL_OK);
    CHECK(env.fake.voices.back().path == "sounds/raw.ogg");
}

void test_sound_ended_event() { // AU-03
    Env env;
    ol_sound s1{}, s2{};
    ol_sound_desc d = soundDesc(1, "item_drop", nullptr);
    CHECK(env.a()->play(P1, &d, &s1) == OL_OK);
    CHECK(env.a()->play(P1, &d, &s2) == OL_OK);
    const uint64_t host1 = env.fake.voices[0].id;
    env.fake.hooks->soundEnded(host1, env.fake.coreContext);
    CHECK(env.count(OL_EVENT_SOUND_ENDED) == 1);
    CHECK(env.events.back().sound == s1.value);
    CHECK(env.a()->stop(P1, s1) == OL_ERR_STALE_HANDLE);
    // A game sound (unknown host id) raises nothing.
    env.fake.hooks->soundEnded(999999, env.fake.coreContext);
    CHECK(env.count(OL_EVENT_SOUND_ENDED) == 1);
    CHECK(env.a()->stop(P1, s2) == OL_OK);
}

void test_sound_rate_limit() { // AU-01..AU-03 per-plugin cap
    Env env;
    ol_sound_desc d = soundDesc(1, nullptr, nullptr);
    ol_sound s{};
    for (uint32_t i = 0; i < RenderAudioService::kSoundsPerWindow; ++i) CHECK(env.a()->play(P1, &d, &s) == OL_OK);
    CHECK(env.a()->play(P1, &d, &s) == OL_ERR_LIMIT);
    CHECK(env.a()->play(P2, &d, &s) == OL_OK); // per plugin
    env.now += RenderAudioService::kSoundWindowMillis;
    CHECK(env.a()->play(P1, &d, &s) == OL_OK);
    // A refused play does not use up the window.
    env.now += RenderAudioService::kSoundWindowMillis;
    env.fake.playRc = OL_ERR_UNAVAILABLE;
    for (int i = 0; i < 40; ++i) CHECK(env.a()->play(P3, &d, &s) == OL_ERR_UNAVAILABLE);
    env.fake.playRc = OL_OK;
    CHECK(env.a()->play(P3, &d, &s) == OL_OK);
    // The live-sound cap.
    Env env2;
    uint32_t ok = 0;
    for (uint32_t i = 0; i < RenderAudioService::kMaxActiveSounds; ++i) {
        env2.now += RenderAudioService::kSoundWindowMillis;
        ok += env2.a()->play(P1, &d, &s) == OL_OK ? 1u : 0u;
    }
    CHECK(ok == RenderAudioService::kMaxActiveSounds);
    env2.now += RenderAudioService::kSoundWindowMillis;
    CHECK(env2.a()->play(P1, &d, &s) == OL_ERR_LIMIT);
    CHECK(env2.a()->stop(P1, s) == OL_OK);
    CHECK(env2.a()->play(P1, &d, &s) == OL_OK);
}

void test_sound_cap_without_core_hooks() { // AU-01..AU-03 without bindCore
    // Without bindCore the host can never report a one-shot's end: one-shots
    // must not pile up against kMaxActiveSounds.
    Env env(false);
    env.fake.bindCoreRc = OL_ERR_UNAVAILABLE;
    CHECK(env.svc.bindBackend(&env.table, &env.fake) == OL_OK);
    const ol_audio_api* a = env.a();
    ol_sound_desc d = soundDesc(1, nullptr, nullptr);
    const uint32_t total = RenderAudioService::kMaxActiveSounds * 3 + 7;
    std::vector<ol_sound> played;
    uint32_t ok = 0;
    for (uint32_t i = 0; i < total; ++i) {
        if (i % RenderAudioService::kSoundsPerWindow == 0) env.now += RenderAudioService::kSoundWindowMillis;
        ol_sound s{};
        if (a->play(P1, &d, &s) == OL_OK) {
            ++ok;
            played.push_back(s);
        }
    }
    CHECK(ok == total);
    // The rate limit still applies.
    ol_sound extra{};
    for (uint32_t i = total % RenderAudioService::kSoundsPerWindow; i < RenderAudioService::kSoundsPerWindow; ++i)
        CHECK(a->play(P1, &d, &extra) == OL_OK);
    CHECK(a->play(P1, &d, &extra) == OL_ERR_LIMIT);
    // Only the newest kMaxActiveSounds one-shots stay stoppable.
    env.now += RenderAudioService::kSoundWindowMillis;
    CHECK(a->stop(P1, played.front()) == OL_ERR_STALE_HANDLE);
    CHECK(a->stop(P1, extra) == OL_OK);
    // Looping sounds can be stopped, so they still count against the cap.
    ol_sound_desc loop = soundDesc(2, nullptr, nullptr);
    loop.flags = OL_SOUND_FLAG_LOOP;
    std::vector<ol_sound> loops;
    for (uint32_t i = 0; i < RenderAudioService::kMaxActiveSounds; ++i) {
        if (i % RenderAudioService::kSoundsPerWindow == 0) env.now += RenderAudioService::kSoundWindowMillis;
        ol_sound s{};
        CHECK(a->play(P1, &loop, &s) == OL_OK);
        loops.push_back(s);
    }
    env.now += RenderAudioService::kSoundWindowMillis;
    ol_sound s{};
    CHECK(a->play(P1, &loop, &s) == OL_ERR_LIMIT);
    CHECK(a->play(P1, &d, &s) == OL_OK); // one-shots are not blocked by the loops
    CHECK(a->stop(P1, loops.back()) == OL_OK);
    CHECK(a->play(P1, &loop, &s) == OL_OK);
    // Unload stops what is still tracked.
    env.svc.onPluginUnload(P1);
    CHECK(a->stop(P1, s) == OL_ERR_STALE_HANDLE);
}

void test_sound_hooks() { // AU-04
    Env env;
    const ol_audio_api* a = env.a();
    SoundProbe first, second;
    ol_sound_hook h1{}, h2{};
    CHECK(a->addSoundHook(P1, 5, soundCb, &second, &h2) == OL_OK);
    CHECK(a->addSoundHook(P2, -1, soundCb, &first, &h1) == OL_OK);
    CHECK(env.fake.activeMask == RenderAudioService::kHookSound);
    CHECK(a->addSoundHook(P1, 0, nullptr, &first, &h1) == OL_ERR_INVALID_ARG);

    // PASS everywhere.
    uint32_t flags = 77;
    float scale = 7.0f;
    CHECK(env.svc.decideSound(4, OL_SOUND_CH_VOICE, 1, ol_unit_ref{OL_UNIT_MONSTER, 3}, 0, 0.8f, &flags, &scale) ==
          OL_DECIDE_PASS);
    CHECK(flags == 0 && scale == 1.0f);
    CHECK(first.calls == 1 && second.calls == 1);
    CHECK(first.seen.soundId == 4 && first.seen.channel == OL_SOUND_CH_VOICE && first.seen.hasSubtitle == 1);
    CHECK(first.seen.unit.value == unitOf(OL_UNIT_MONSTER, 3).value && first.seen.volume == 0.8f);
    CHECK(OL_HANDLE_IS_NULL(first.seen.source) && first.seen.name[0] == '\0');

    // CONSUME mutes; later hooks do not run.
    first.decision = OL_DECIDE_CONSUME;
    CHECK(env.svc.decideSound(4, 0, 0, ol_unit_ref{0, 0}, 0, 1.0f, &flags, &scale) == OL_DECIDE_CONSUME);
    CHECK(second.calls == 1);

    // HANDLED: scale (clamped 0..4), hide subtitle, keep; unknown flag bits dropped.
    first.decision = OL_DECIDE_PASS;
    second.decision = OL_DECIDE_HANDLED;
    second.flags = OL_SOUND_DECIDE_SCALE | OL_SOUND_DECIDE_HIDE_SUBTITLE | OL_SOUND_DECIDE_KEEP | 0x100u;
    second.scale = 9.0f;
    CHECK(env.svc.decideSound(4, 0, 1, ol_unit_ref{0, 0}, 0, 1.0f, &flags, &scale) == OL_DECIDE_HANDLED);
    CHECK(flags == (OL_SOUND_DECIDE_SCALE | OL_SOUND_DECIDE_HIDE_SUBTITLE | OL_SOUND_DECIDE_KEEP));
    CHECK(scale == 4.0f);
    second.scale = -1.0f;
    CHECK(env.svc.decideSound(4, 0, 1, ol_unit_ref{0, 0}, 0, 1.0f, &flags, &scale) == OL_DECIDE_HANDLED);
    CHECK(scale == 0.0f);
    second.scale = NAN;
    CHECK(env.svc.decideSound(4, 0, 1, ol_unit_ref{0, 0}, 0, 1.0f, &flags, &scale) == OL_DECIDE_HANDLED);
    CHECK((flags & OL_SOUND_DECIDE_SCALE) == 0 && scale == 1.0f);
    // Without SCALE the scale is not applied.
    second.flags = OL_SOUND_DECIDE_KEEP;
    second.scale = 2.0f;
    CHECK(env.svc.decideSound(4, 0, 1, ol_unit_ref{0, 0}, 0, 1.0f, &flags, &scale) == OL_DECIDE_HANDLED);
    CHECK(flags == OL_SOUND_DECIDE_KEEP && scale == 1.0f);

    // A plugin sound carries its source plugin and name.
    ol_sound mine{};
    ol_sound_desc d = soundDesc(0, "item_drop", nullptr);
    CHECK(a->play(P3, &d, &mine) == OL_OK);
    const uint64_t hostId = env.fake.voices.back().id;
    CHECK(env.svc.decideSound(11, 1, 0, ol_unit_ref{0, 0}, hostId, 1.0f, &flags, &scale) == OL_DECIDE_HANDLED);
    CHECK(first.seen.source.value == P3.value && std::strcmp(first.seen.name, "item_drop") == 0);

    CHECK(a->removeSoundHook(P2, h2) == OL_ERR_DENIED);
    CHECK(a->removeSoundHook(P1, h2) == OL_OK);
    CHECK(a->removeSoundHook(P2, h1) == OL_OK);
    CHECK(a->removeSoundHook(P2, h1) == OL_ERR_STALE_HANDLE);
    CHECK(env.fake.activeMask == 0);
    CHECK(env.svc.decideSound(4, 0, 0, ol_unit_ref{0, 0}, 0, 1.0f, nullptr, &scale) == OL_DECIDE_PASS);
}

void test_volumes() { // AU-05
    Env env;
    ol_sound_volumes v{};
    v.structSize = sizeof(v);
    CHECK(env.a()->getVolumes(P1, &v) == OL_OK);
    CHECK(v.structSize == sizeof(ol_sound_volumes));
    CHECK(v.mutedMask == (1u << OL_SOUND_CH_MUSIC));
    CHECK(std::fabs(v.volume[OL_SOUND_CH_MASTER] - 0.5f) < 1e-6f);
    CHECK(std::fabs(v.volume[OL_SOUND_CH_UI] - 0.75f) < 1e-6f);
    // Out-of-range host values are clamped; unknown mute bits dropped.
    env.fake.volumes.volume[OL_SOUND_CH_VOICE] = 3.0f;
    env.fake.volumes.volume[OL_SOUND_CH_AMBIENT] = NAN;
    env.fake.volumes.mutedMask = 0xFFFFFFFFu;
    CHECK(env.a()->getVolumes(P1, &v) == OL_OK);
    CHECK(v.volume[OL_SOUND_CH_VOICE] == 1.0f && v.volume[OL_SOUND_CH_AMBIENT] == 0.0f);
    CHECK(v.mutedMask == 0x3Fu);
    // ANY: callable off the UI thread.
    env.ui = false;
    CHECK(env.a()->getVolumes(P1, &v) == OL_OK);
}

void test_sound_table() { // AU-07
    Env env;
    CHECK(!env.svc.soundTableLoadError());
    ol_sound_table_info ti{};
    ti.structSize = sizeof(ti);
    CHECK(env.a()->getSoundTableInfo(P1, &ti) == OL_OK);
    CHECK(ti.flags == OL_SOUND_TABLE_FROM_MOD && ti.rowCount == 4711 && ti.sha256[31] == 31 && ti.reserved == 0);
    // A stock snapshot in a start path is a load error with a log line.
    Env bad(false);
    bad.fake.tableInfo.flags = OL_SOUND_TABLE_STOCK_COPY | 0x80u;
    CHECK(bad.svc.bindBackend(&bad.table, &bad.fake) == OL_OK);
    CHECK(bad.svc.soundTableLoadError());
    CHECK(bad.logged("[AU-07]"));
    CHECK(bad.a()->getSoundTableInfo(P1, &ti) == OL_OK);
    CHECK(ti.flags == OL_SOUND_TABLE_STOCK_COPY);
}

// =====================================================================================
// Threads, re-entrancy, unload
// =====================================================================================

void test_thread_tags() {
    Env env;
    env.ui = false;
    ol_render_override o{};
    ol_camera_override c = camera(OL_CAMERA_ZOOM, 0, 2.0f);
    CHECK(env.r()->pushCamera(P1, &c, &o) == OL_ERR_WRONG_THREAD);
    CHECK(env.fake.cameraCalls == 0);
    ol_sound s{};
    ol_sound_desc d = soundDesc(1, nullptr, nullptr);
    CHECK(env.a()->play(P1, &d, &s) == OL_ERR_WRONG_THREAD);
    AssetProbe ap;
    ol_render_hook h{};
    CHECK(env.r()->addAssetHook(P1, 1, 0, assetCb, &ap, &h) == OL_ERR_WRONG_THREAD);
    // ANY functions.
    ol_render_stats st{};
    st.structSize = sizeof(st);
    CHECK(env.r()->getStats(P1, &st) == OL_OK);
    ol_render_settings set{};
    set.structSize = sizeof(set);
    CHECK(env.r()->getSettings(P1, &set) == OL_OK);
    uint32_t id = 0;
    CHECK(env.a()->lookupSound(P1, "item_drop", &id) == OL_OK);
    ol_sound_table_info ti{};
    ti.structSize = sizeof(ti);
    CHECK(env.a()->getSoundTableInfo(P1, &ti) == OL_OK);
}

void test_reentrant_hooks() {
    Env env;
    const ol_render_api* r = env.r();
    const ol_audio_api* a = env.a();
    // A hook that removes itself, removes a later hook, adds a new hook and
    // calls other table functions from inside the decision.
    AssetProbe self, victim, added;
    ol_render_hook hs{}, hv{}, ha{};
    CHECK(r->addAssetHook(P1, OL_ASSET_DECIDE_MODEL, 0, assetCb, &self, &hs) == OL_OK);
    CHECK(r->addAssetHook(P2, OL_ASSET_DECIDE_MODEL, 1, assetCb, &victim, &hv) == OL_OK);
    ol_result inner[6] = {1, 1, 1, 1, 1, 1};
    self.inside = [&] {
        inner[0] = r->removeHook(P1, hs);
        inner[1] = r->removeHook(P2, hv);
        inner[2] = r->addAssetHook(P1, OL_ASSET_DECIDE_MODEL, 2, assetCb, &added, &ha);
        ol_render_stats st{};
        st.structSize = sizeof(st);
        inner[3] = r->getStats(P1, &st);
        ol_render_override o{};
        ol_camera_override c = camera(OL_CAMERA_ZOOM, 0, 2.0f);
        inner[4] = r->pushCamera(P1, &c, &o);
        ol_sound s{};
        ol_sound_desc d = soundDesc(1, nullptr, nullptr);
        inner[5] = a->play(P1, &d, &s);
    };
    HostSink sink("stock");
    CHECK(env.svc.decideAsset(OL_ASSET_DECIDE_MODEL, 1, 1, 1, &sink.sink) == OL_DECIDE_PASS);
    for (ol_result rc : inner) CHECK(rc == OL_OK);
    CHECK(self.calls == 1);
    CHECK(victim.calls == 0); // removed before its turn
    CHECK(added.calls == 0);  // the chain was taken when the decision started
    CHECK(env.fake.hasCamera && env.fake.voices.size() == 1);
    self.inside = nullptr;
    CHECK(env.svc.decideAsset(OL_ASSET_DECIDE_MODEL, 1, 1, 1, &sink.sink) == OL_DECIDE_PASS);
    CHECK(self.calls == 1 && added.calls == 1);

    // A sound hook that plays and stops sounds and removes itself.
    SoundProbe sp;
    ol_sound_hook sh{};
    CHECK(a->addSoundHook(P1, 0, soundCb, &sp, &sh) == OL_OK);
    ol_result sinner[3] = {1, 1, 1};
    sp.inside = [&] {
        ol_sound s{};
        ol_sound_desc d = soundDesc(2, nullptr, nullptr);
        sinner[0] = a->play(P1, &d, &s);
        sinner[1] = a->stop(P1, s);
        sinner[2] = a->removeSoundHook(P1, sh);
    };
    uint32_t flags = 0;
    float scale = 0.0f;
    CHECK(env.svc.decideSound(3, 0, 0, ol_unit_ref{0, 0}, 0, 1.0f, &flags, &scale) == OL_DECIDE_PASS);
    for (ol_result rc : sinner) CHECK(rc == OL_OK);

    // An event handler that calls back in (phase -> push/remove camera).
    env.svc.setRenderPhaseSubscribers(1);
    ol_render_override fromEvent{};
    env.onEvent = [&](const ol_event* ev) {
        if (ev->eventId != OL_EVENT_RENDER_PHASE) return;
        if (OL_HANDLE_IS_NULL(fromEvent)) {
            ol_camera_override c = camera(OL_CAMERA_PITCH, 50, 1.0f);
            CHECK(r->pushCamera(P2, &c, &fromEvent) == OL_OK);
        } else {
            CHECK(r->removeOverride(P2, fromEvent) == OL_OK);
            fromEvent = ol_render_override{0};
        }
    };
    env.fake.hooks->renderPhase(OL_RENDER_PHASE_BEGIN, 1, env.fake.coreContext);
    CHECK(!OL_HANDLE_IS_NULL(fromEvent) && (env.fake.camera.fields & OL_CAMERA_PITCH) != 0);
    env.fake.hooks->renderPhase(OL_RENDER_PHASE_PRESENT, 1, env.fake.coreContext);
    CHECK(OL_HANDLE_IS_NULL(fromEvent) && (env.fake.camera.fields & OL_CAMERA_PITCH) == 0);
}

void test_reentrant_backend() {
    Env env;
    const ol_render_api* r = env.r();
    // setCamera re-enters the service (a host that raises a mode change
    // synchronously, whose handler pushes another camera record).
    ol_render_override outer{}, nested{};
    ol_result nestedRc = 1;
    env.fake.onSetCamera = [&] {
        ol_camera_override c = camera(OL_CAMERA_ZOOM, 100, 7.0f);
        nestedRc = r->pushCamera(P2, &c, &nested);
    };
    ol_camera_override c = camera(OL_CAMERA_ZOOM, 0, 2.0f);
    CHECK(r->pushCamera(P1, &c, &outer) == OL_OK);
    CHECK(nestedRc == OL_OK);
    // The host ends with the newest effective value (the nested record wins).
    CHECK(env.fake.camera.zoom == 7.0f);
    CHECK(r->removeOverride(P2, nested) == OL_OK);
    CHECK(env.fake.camera.zoom == 2.0f);
    // A play whose backend slot re-enters lookupSound / getVolumes.
    ol_result inner[2] = {1, 1};
    env.fake.onPlay = [&] {
        uint32_t id = 0;
        inner[0] = env.a()->lookupSound(P1, "item_drop", &id);
        ol_sound_volumes v{};
        v.structSize = sizeof(v);
        inner[1] = env.a()->getVolumes(P1, &v);
    };
    ol_sound s{};
    ol_sound_desc d = soundDesc(1, nullptr, nullptr);
    CHECK(env.a()->play(P1, &d, &s) == OL_OK);
    CHECK(inner[0] == OL_OK && inner[1] == OL_OK);
}

void test_any_thread_reads() {
    Env env;
    std::atomic<bool> stopFlag{false};
    std::atomic<int> failures{0};
    std::thread reader([&] {
        while (!stopFlag.load()) {
            ol_render_stats st{};
            st.structSize = sizeof(st);
            if (env.r()->getStats(P2, &st) != OL_OK) ++failures;
            ol_sound_table_info ti{};
            ti.structSize = sizeof(ti);
            if (env.a()->getSoundTableInfo(P2, &ti) != OL_OK) ++failures;
            ol_render_settings set{};
            set.structSize = sizeof(set);
            if (env.r()->getSettings(P2, &set) != OL_OK) ++failures;
        }
    });
    for (int i = 0; i < 200; ++i) {
        ol_render_override o{};
        ol_camera_override c = camera(OL_CAMERA_ZOOM, i % 3, 1.0f + static_cast<float>(i % 5));
        CHECK(env.r()->pushCamera(P1, &c, &o) == OL_OK);
        CHECK(env.r()->removeOverride(P1, o) == OL_OK);
        env.svc.applyRenderSetting("classic_width", (i % 2) ? "800" : "1024");
    }
    stopFlag.store(true);
    reader.join();
    CHECK(failures.load() == 0);
}

void test_plugin_unload() {
    Env env;
    const ol_render_api* r = env.r();
    const ol_audio_api* a = env.a();
    // P2 owns a low camera record; P1 owns everything else.
    ol_render_override base{}, top{}, vis{};
    ol_camera_override c2 = camera(OL_CAMERA_ZOOM, 0, 1.25f);
    CHECK(r->pushCamera(P2, &c2, &base) == OL_OK);
    ol_camera_override c1 = camera(OL_CAMERA_ZOOM, 5, 3.0f);
    CHECK(r->pushCamera(P1, &c1, &top) == OL_OK);
    ol_visual_override v = visual(OL_VISUAL_GAMMA, 0, 1.5f);
    CHECK(r->pushVisual(P1, &v, &vis) == OL_OK);
    ol_unit_effect e1{}, e2{};
    ol_unit_effect_desc d = effectDesc(unitOf(OL_UNIT_MONSTER, 1), "fx/a");
    CHECK(r->attachUnitEffect(P1, &d, &e1) == OL_OK);
    ol_sound s1{};
    ol_sound_desc sd = soundDesc(1, nullptr, nullptr);
    sd.flags = OL_SOUND_FLAG_LOOP;
    CHECK(a->play(P1, &sd, &s1) == OL_OK);
    CHECK(r->attachUnitEffect(P1, &d, &e2) == OL_OK);
    AssetProbe ap;
    SoundProbe sp;
    ol_render_hook h{};
    ol_sound_hook sh{};
    CHECK(r->addAssetHook(P1, 1, 0, assetCb, &ap, &h) == OL_OK);
    CHECK(a->addSoundHook(P1, 0, soundCb, &sp, &sh) == OL_OK);
    CHECK(env.fake.activeMask == (RenderAudioService::kHookAsset | RenderAudioService::kHookSound));
    const uint64_t hostE1 = env.fake.effects[0].id;
    const uint64_t hostE2 = env.fake.effects[1].id;
    const uint64_t hostS1 = env.fake.voices[0].id;

    env.svc.onPluginUnload(P1);
    // Newest first: e2, then the sound, then e1.
    CHECK(env.fake.detached.size() == 2 && env.fake.detached[0] == hostE2 && env.fake.detached[1] == hostE1);
    CHECK(env.fake.stopped.size() == 1 && env.fake.stopped[0] == hostS1);
    // What lies below is restored.
    CHECK(env.fake.hasCamera && env.fake.camera.zoom == 1.25f);
    CHECK(!env.fake.hasVisual);
    CHECK(env.fake.activeMask == 0);
    CHECK(r->removeOverride(P1, top) == OL_ERR_STALE_HANDLE);
    CHECK(a->stop(P1, s1) == OL_ERR_STALE_HANDLE);
    CHECK(r->removeHook(P1, h) == OL_ERR_STALE_HANDLE);
    HostSink sink("stock");
    CHECK(env.svc.decideAsset(1, 1, 1, 1, &sink.sink) == OL_DECIDE_PASS && ap.calls == 0);
    // P2 is untouched; a second unload is harmless.
    env.svc.onPluginUnload(P1);
    env.svc.onPluginUnload(ol_plugin{0});
    CHECK(r->removeOverride(P2, base) == OL_OK);
    CHECK(!env.fake.hasCamera);
}

// An unloaded plugin is closed for good: a table it kept records nothing and reaches no host slot.
void test_closed_plugin_fenced() {
    Env env;
    const ol_render_api* r = env.r();
    const ol_audio_api* a = env.a();
    ol_render_override kept{};
    ol_aspect_override wide = aspect(0, 21, 9);
    CHECK(r->pushAspect(P1, &wide, &kept) == OL_OK);
    env.svc.onPluginUnload(P1);
    CHECK(!env.fake.hasAspect);

    const int cameraCalls = env.fake.cameraCalls, visualCalls = env.fake.visualCalls;
    const int aspectCalls = env.fake.aspectCalls, activeCalls = env.fake.activeCalls;
    ol_render_override o{};
    ol_camera_override c = camera(OL_CAMERA_ZOOM, 0, 2.0f);
    ol_visual_override v = visual(OL_VISUAL_GAMMA, 0, 1.5f);
    CHECK(r->pushCamera(P1, &c, &o) == OL_ERR_STALE_HANDLE);
    CHECK(r->pushVisual(P1, &v, &o) == OL_ERR_STALE_HANDLE);
    CHECK(r->pushAspect(P1, &wide, &o) == OL_ERR_STALE_HANDLE);
    CHECK(r->updateAspect(P1, kept, &wide) == OL_ERR_STALE_HANDLE);
    CHECK(OL_HANDLE_IS_NULL(o));
    ol_unit_effect e{};
    ol_unit_effect_desc d = effectDesc(unitOf(OL_UNIT_MONSTER, 1), "fx/a");
    CHECK(r->attachUnitEffect(P1, &d, &e) == OL_ERR_STALE_HANDLE && OL_HANDLE_IS_NULL(e));
    AssetProbe ap;
    ColorProbe cp;
    SoundProbe sp;
    ol_render_hook h{};
    ol_sound_hook sh{};
    CHECK(r->addAssetHook(P1, OL_ASSET_DECIDE_MODEL, 0, assetCb, &ap, &h) == OL_ERR_STALE_HANDLE);
    CHECK(r->addItemColorHook(P1, 0, colorCb, &cp, &h) == OL_ERR_STALE_HANDLE && OL_HANDLE_IS_NULL(h));
    CHECK(a->addSoundHook(P1, 0, soundCb, &sp, &sh) == OL_ERR_STALE_HANDLE && OL_HANDLE_IS_NULL(sh));
    ol_sound s{};
    ol_sound_desc sd = soundDesc(1, nullptr, nullptr);
    CHECK(a->play(P1, &sd, &s) == OL_ERR_STALE_HANDLE && OL_HANDLE_IS_NULL(s));
    CHECK(env.fake.cameraCalls == cameraCalls && env.fake.visualCalls == visualCalls);
    CHECK(env.fake.aspectCalls == aspectCalls && env.fake.activeCalls == activeCalls);
    CHECK(env.fake.effects.empty() && env.fake.voices.empty() && !env.fake.hasAspect);

    // Another plugin is untouched.
    CHECK(r->pushAspect(P2, &wide, &o) == OL_OK && shows(env, 21, 9));
    CHECK(r->removeOverride(P2, o) == OL_OK);

    // Closed while the host was starting its sound: the sound is stopped and nothing is recorded.
    env.fake.onPlay = [&] { env.svc.onPluginUnload(P3); };
    CHECK(a->play(P3, &sd, &s) == OL_ERR_STALE_HANDLE && OL_HANDLE_IS_NULL(s));
    CHECK(env.fake.voices.empty() && env.fake.stopped.size() == 1);
    CHECK(a->play(P3, &sd, &s) == OL_ERR_STALE_HANDLE && env.fake.voices.empty());
}

void test_rebind_reapplies() {
    Env env;
    ol_render_override o{};
    ol_camera_override c = camera(OL_CAMERA_ZOOM, 0, 2.0f);
    CHECK(env.r()->pushCamera(P1, &c, &o) == OL_OK);
    AssetProbe ap;
    ol_render_hook h{};
    CHECK(env.r()->addAssetHook(P1, 1, 0, assetCb, &ap, &h) == OL_OK);
    env.svc.unbindBackend();
    CHECK(env.r()->removeOverride(P1, o) == OL_ERR_UNSUPPORTED);
    FakeBackend second;
    ol_render_audio_backend t2 = second.table();
    CHECK(env.svc.bindBackend(&t2, &second) == OL_OK);
    // The new host receives the effective values and the hook mask.
    CHECK(second.hasCamera && second.camera.zoom == 2.0f);
    CHECK(second.activeMask == RenderAudioService::kHookAsset);
    CHECK(env.r()->removeOverride(P1, o) == OL_OK);
    CHECK(!second.hasCamera);
}

void test_register_entry_points() {
    using namespace openloader::render_audio;
    FakeBackend fake;
    ol_render_audio_backend t = fake.table();
    const ol_render_api* r = register_render_audio_service(&t, &fake);
    CHECK(r != nullptr && r == render_audio_service_instance().renderTable());
    CHECK(audio_api() == render_audio_service_instance().audioTable());
    ol_render_stats st{};
    st.structSize = sizeof(st);
    CHECK(r->getStats(P1, &st) == OL_OK && st.width == 2560);
    unregister_render_audio_service();
    CHECK(r->getStats(P1, &st) == OL_ERR_UNSUPPORTED);
    CHECK(register_render_audio_service(nullptr, nullptr) == r);
    CHECK(audio_api()->getVolumes(P1, nullptr) == OL_ERR_UNSUPPORTED);
}

// =====================================================================================
// The fakegame site end to end
// =====================================================================================

void test_fakegame_site() {
    ol_fakegame_render_audio_reset();
    Env env(false);
    CHECK(env.svc.bindBackend(&ol_fakegame_render_audio_backend, nullptr) == OL_OK);
    CHECK(!env.svc.soundTableLoadError());
    const ol_render_api* r = env.r();
    const ol_audio_api* a = env.a();

    // RC-01 reaches the game's camera; removal restores the user's camera.
    ol_render_override o{};
    ol_camera_override c = camera(OL_CAMERA_ZOOM | OL_CAMERA_FOLLOW, 0, 2.5f);
    c.follow = unitOf(OL_UNIT_MONSTER, 2);
    CHECK(r->pushCamera(P1, &c, &o) == OL_OK);
    uint32_t fields = 0, followId = 0;
    float zoom = 0.0f;
    ol_fakegame_render_audio_camera(&fields, &zoom, &followId);
    CHECK(fields == (OL_CAMERA_ZOOM | OL_CAMERA_FOLLOW) && zoom == 2.5f && followId == 2);
    ol_render_stats st{};
    st.structSize = sizeof(st);
    CHECK(r->getStats(P1, &st) == OL_OK && st.cameraZoom == 2.5f && st.width == 1920);
    ol_aspect_override as = aspect(0, 21, 9);
    ol_render_override ao{};
    CHECK(r->pushAspect(P1, &as, &ao) == OL_OK);
    CHECK(r->getStats(P1, &st) == OL_OK && (st.flags & OL_RENDER_FLAG_ULTRAWIDE) != 0);
    CHECK(r->removeOverride(P1, o) == OL_OK);
    ol_fakegame_render_audio_camera(&fields, &zoom, &followId);
    CHECK(fields == 0 && zoom == 1.0f);

    // RC-05 effects live in the game.
    ol_unit_effect e{};
    ol_unit_effect_desc d = effectDesc(unitOf(OL_UNIT_MONSTER, 3), "fx/ring");
    CHECK(r->attachUnitEffect(P1, &d, &e) == OL_OK);
    CHECK(ol_fakegame_render_audio_live_effects() == 1);

    // RC-04: the host's settings.
    ol_render_settings set{};
    set.structSize = sizeof(set);
    CHECK(r->getSettings(P1, &set) == OL_OK && set.classicWidth == 800 && set.classicHeight == 600);

    // RC-06 / RC-07 through the game's decision points.
    char model[128] = {};
    CHECK(ol_fakegame_render_audio_pick_model(OL_ASSET_DECIDE_MODEL, OL_UNIT_MONSTER, 2, 7, "monsters/fallen", model,
                                              sizeof(model)) == OL_DECIDE_PASS);
    CHECK(std::strcmp(model, "monsters/fallen") == 0);
    AssetProbe ap;
    ap.decision = OL_DECIDE_HANDLED;
    ap.write = "monsters/fallen_shaman";
    ol_render_hook h{};
    CHECK(r->addAssetHook(P1, OL_ASSET_DECIDE_MODEL, 0, assetCb, &ap, &h) == OL_OK);
    CHECK(ol_fakegame_render_audio_active_mask() == RenderAudioService::kHookAsset);
    CHECK(ol_fakegame_render_audio_pick_model(OL_ASSET_DECIDE_MODEL, OL_UNIT_MONSTER, 2, 7, "monsters/fallen", model,
                                              sizeof(model)) == OL_DECIDE_HANDLED);
    CHECK(std::strcmp(model, "monsters/fallen_shaman") == 0);
    CHECK(std::strcmp(ap.seen.defaultAsset, "monsters/fallen") == 0 && ap.seen.classId == 7);
    ColorProbe cp;
    cp.decision = OL_DECIDE_HANDLED;
    cp.palette = 4;
    cp.tint = 0xFF00FFFFu;
    CHECK(r->addItemColorHook(P1, 0, colorCb, &cp, &h) == OL_OK);
    uint32_t palette = 1;
    ol_color tint = 0xFFFFFFFFu;
    CHECK(ol_fakegame_render_audio_item_color(4, OL_QUALITY_RARE, &palette, &tint) == OL_DECIDE_HANDLED);
    CHECK(palette == 4 && tint == 0xFF00FFFFu && cp.seen.item.value == unitOf(OL_UNIT_ITEM, 4).value);

    // Render phases.
    env.svc.setRenderPhaseSubscribers(1);
    ol_fakegame_render_audio_frame(9);
    CHECK(env.count(OL_EVENT_RENDER_PHASE) == 4);

    // AU-01..AU-05 against the game's mixer.
    uint32_t id = 0;
    CHECK(a->lookupSound(P1, "portal_open", &id) == OL_OK && id == 5);
    CHECK(a->lookupSound(P1, "nope", &id) == OL_ERR_NOT_FOUND);
    ol_sound s1{}, s2{};
    ol_sound_desc byName = soundDesc(0, "gold_pickup", nullptr);
    CHECK(a->play(P1, &byName, &s1) == OL_OK);
    ol_sound_desc loop = soundDesc(3, nullptr, nullptr);
    loop.flags = OL_SOUND_FLAG_LOOP;
    CHECK(a->play(P1, &loop, &s2) == OL_OK);
    CHECK(ol_fakegame_render_audio_live_voices() == 2);
    ol_sound_desc unknown = soundDesc(0, "no_such_row", nullptr);
    ol_sound bad{};
    CHECK(a->play(P1, &unknown, &bad) == OL_ERR_NOT_FOUND);
    ol_sound_volumes vol{};
    vol.structSize = sizeof(vol);
    CHECK(a->getVolumes(P1, &vol) == OL_OK && std::fabs(vol.volume[OL_SOUND_CH_MUSIC] - 0.5f) < 1e-6f);
    // A sound hook mutes the game's voiced line 4 and scales others.
    SoundProbe sp;
    sp.decision = OL_DECIDE_HANDLED;
    sp.flags = OL_SOUND_DECIDE_SCALE;
    sp.scale = 0.5f;
    ol_sound_hook sh{};
    CHECK(a->addSoundHook(P1, 0, soundCb, &sp, &sh) == OL_OK);
    uint32_t flags = 0;
    float scale = 0.0f;
    CHECK(ol_fakegame_render_audio_game_sound(2, OL_SOUND_CH_EFFECTS, 0, &flags, &scale) != 0);
    CHECK(flags == OL_SOUND_DECIDE_SCALE && scale == 0.5f);
    sp.decision = OL_DECIDE_CONSUME;
    CHECK(ol_fakegame_render_audio_game_sound(4, OL_SOUND_CH_VOICE, 1, &flags, &scale) == 0);
    CHECK(sp.seen.hasSubtitle == 1 && sp.seen.channel == OL_SOUND_CH_VOICE);
    CHECK(ol_fakegame_render_audio_live_voices() == 3);
    // Non-looping voices end: the plugin hears about its own.
    ol_fakegame_render_audio_finish_sounds();
    CHECK(env.count(OL_EVENT_SOUND_ENDED) == 1 && env.events.back().sound == s1.value);
    CHECK(ol_fakegame_render_audio_live_voices() == 1);
    // AU-07
    ol_sound_table_info ti{};
    ti.structSize = sizeof(ti);
    CHECK(a->getSoundTableInfo(P1, &ti) == OL_OK && ti.rowCount == 5 && ti.flags == OL_SOUND_TABLE_FROM_MOD);

    // Unload cleans the game up.
    env.svc.onPluginUnload(P1);
    CHECK(ol_fakegame_render_audio_live_voices() == 0);
    CHECK(ol_fakegame_render_audio_live_effects() == 0);
    CHECK(ol_fakegame_render_audio_active_mask() == RenderAudioService::kHookRenderPhase);

    // A stock sound table copy at load is reported.
    ol_fakegame_render_audio_reset();
    ol_fakegame_render_audio_set_stock_copy(1);
    Env stock(false);
    CHECK(stock.svc.bindBackend(&ol_fakegame_render_audio_backend, nullptr) == OL_OK);
    CHECK(stock.svc.soundTableLoadError() && stock.logged("[AU-07]"));
    ol_fakegame_render_audio_reset();
}

struct Case {
    const char* name;
    void (*fn)();
};

const Case kCases[] = {
    {"tables", test_tables},
    {"unbound_degrades", test_unbound_degrades},
    {"bind_validation", test_bind_validation},
    {"null_slots", test_null_slots},
    {"bindcore_failure", test_bindcore_failure},
    {"camera_layering", test_camera_layering},
    {"camera_follow_and_fov", test_camera_follow_and_fov},
    {"camera_validation", test_camera_validation},
    {"override_ownership", test_override_ownership},
    {"visual_layering", test_visual_layering},
    {"aspect_override", test_aspect_override},
    {"aspect_stacking", test_aspect_stacking},
    {"aspect_pillarbox", test_aspect_pillarbox},
    {"aspect_validation", test_aspect_validation},
    {"user_aspect", test_user_aspect},
    {"user_aspect_unload", test_user_aspect_unload},
    {"aspect_rebind_restores_stock", test_aspect_rebind_restores_stock},
    {"aspect_host_refusal", test_aspect_host_refusal},
    {"capabilities", test_capabilities},
    {"override_host_refusal", test_override_host_refusal},
    {"unit_effects", test_unit_effects},
    {"unit_effects_end_with_unit", test_unit_effects_end_with_unit},
    {"asset_hooks", test_asset_hooks},
    {"asset_sink_limit", test_asset_sink_limit},
    {"item_color_hooks", test_item_color_hooks},
    {"render_stats", test_render_stats},
    {"render_events", test_render_events},
    {"render_settings", test_render_settings},
    {"struct_size_inputs", test_struct_size_inputs},
    {"struct_size_outputs", test_struct_size_outputs},
    {"play_sounds", test_play_sounds},
    {"play_without_path_resolver", test_play_without_path_resolver},
    {"sound_ended_event", test_sound_ended_event},
    {"sound_rate_limit", test_sound_rate_limit},
    {"sound_cap_without_core_hooks", test_sound_cap_without_core_hooks},
    {"sound_hooks", test_sound_hooks},
    {"volumes", test_volumes},
    {"sound_table", test_sound_table},
    {"thread_tags", test_thread_tags},
    {"reentrant_hooks", test_reentrant_hooks},
    {"reentrant_backend", test_reentrant_backend},
    {"any_thread_reads", test_any_thread_reads},
    {"plugin_unload", test_plugin_unload},
    {"closed_plugin_fenced", test_closed_plugin_fenced},
    {"rebind_reapplies", test_rebind_reapplies},
    {"register_entry_points", test_register_entry_points},
    {"fakegame_site", test_fakegame_site},
};

} // namespace

int main(int argc, char** argv) {
    int ran = 0;
    for (const Case& c : kCases) {
        if (argc > 1 && std::strcmp(argv[1], c.name) != 0) continue;
        const int failedBefore = g_failed;
        c.fn();
        ++ran;
        if (g_failed != failedBefore) std::fprintf(stderr, "case %s failed\n", c.name);
    }
    if (ran == 0) {
        std::fprintf(stderr, "render_audio contract: unknown case %s\n", argc > 1 ? argv[1] : "");
        return 2;
    }
    std::fprintf(stderr, "render_audio contract: %d cases, %d checks passed, %d failed\n", ran, g_passed, g_failed);
    return g_failed > 0 ? 1 : 0;
}
