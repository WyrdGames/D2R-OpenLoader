/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include <openloader/render_audio/render_audio_service.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace openloader::render_audio {

namespace {

std::atomic<RenderAudioService*> g_current{nullptr};

// A failure found while mutex_ is held: reported (detail line) only after
// the lock is released, since fail() reads the bindings under mutex_.
struct Failure {
    ol_result rc = OL_OK;
    const char* why = nullptr;
};

constexpr uint32_t kCameraFields =
    OL_CAMERA_ZOOM | OL_CAMERA_PITCH | OL_CAMERA_FOV | OL_CAMERA_OFFSET | OL_CAMERA_FOLLOW;
constexpr uint32_t kVisualFields = OL_VISUAL_GAMMA | OL_VISUAL_AMBIENT | OL_VISUAL_FOG | OL_VISUAL_EFFECT_OPACITY |
                                   OL_VISUAL_BLOOM | OL_VISUAL_SCREEN_SHAKE | OL_VISUAL_PARTICLES;
constexpr uint32_t kSoundDecideFlags = OL_SOUND_DECIDE_SCALE | OL_SOUND_DECIDE_HIDE_SUBTITLE | OL_SOUND_DECIDE_KEEP;
constexpr size_t kMaxPathBytes = 260;
constexpr size_t kSoundNameBytes = 64; // ol_sound_query.name
constexpr uint32_t kChannelMask = (1u << OL_SOUND_CHANNEL_COUNT) - 1u;

// ---- Struct conventions (api.h rule 1) ----------------------------------------

// Output structs: the caller's structSize is its buffer; it must hold structSize.
template <class T>
bool outSizeOk(const T* out) noexcept {
    uint32_t callerSize = 0;
    std::memcpy(&callerSize, out, sizeof(callerSize));
    return callerSize >= sizeof(uint32_t);
}

// The end offset of each field of an output struct, in order: copyOut never
// writes part of a field.
#define OL_RA_END(T, f) static_cast<uint32_t>(offsetof(T, f) + sizeof(T::f))
#define OL_RA_ELEM_END(T, f, i) static_cast<uint32_t>(offsetof(T, f) + sizeof(T::f[0]) * ((i) + 1u))

template <class T>
struct OutFields;

template <>
struct OutFields<ol_render_stats> {
    using T = ol_render_stats;
    static constexpr uint32_t ends[] = {
        OL_RA_END(T, structSize), OL_RA_END(T, mode),           OL_RA_END(T, flags),
        OL_RA_END(T, width),      OL_RA_END(T, height),         OL_RA_END(T, fpsX100),
        OL_RA_END(T, frameTimeMicros), OL_RA_END(T, gpuMemoryBytes), OL_RA_END(T, poolUsedBytes),
        OL_RA_END(T, poolCapacityBytes), OL_RA_END(T, cameraZoom), OL_RA_END(T, cameraPitchDegrees),
    };
};

template <>
struct OutFields<ol_render_settings> {
    using T = ol_render_settings;
    static constexpr uint32_t ends[] = {
        OL_RA_END(T, structSize),          OL_RA_END(T, classicWidth),       OL_RA_END(T, classicHeight),
        OL_RA_END(T, modelCacheEntries),   OL_RA_END(T, poolBytes),          OL_RA_END(T, poolFallbackToHeap),
        OL_RA_END(T, classicDrawListSize), OL_RA_END(T, skipMonsterPreload), OL_RA_END(T, skipHdGroundPlane),
        OL_RA_END(T, classicFontPath),
    };
};

template <>
struct OutFields<ol_sound_volumes> {
    using T = ol_sound_volumes;
    static constexpr uint32_t ends[] = {
        OL_RA_END(T, structSize),         OL_RA_END(T, mutedMask),          OL_RA_ELEM_END(T, volume, 0),
        OL_RA_ELEM_END(T, volume, 1),     OL_RA_ELEM_END(T, volume, 2),     OL_RA_ELEM_END(T, volume, 3),
        OL_RA_ELEM_END(T, volume, 4),     OL_RA_ELEM_END(T, volume, 5),
    };
};

template <>
struct OutFields<ol_sound_table_info> {
    using T = ol_sound_table_info;
    static constexpr uint32_t ends[] = {
        OL_RA_END(T, structSize), OL_RA_END(T, flags), OL_RA_END(T, rowCount),
        OL_RA_END(T, reserved),   OL_RA_END(T, sha256),
    };
};

#undef OL_RA_ELEM_END
#undef OL_RA_END

// api.h rule 1 for output structs: zero-fill the caller's structSize bytes
// (including any bytes past sizeof(T) a newer caller declared), write the
// whole fields that fit, and store the bytes written in structSize.
template <class T>
void copyOut(T* out, const T& full) noexcept {
    uint32_t callerSize = 0;
    std::memcpy(&callerSize, out, sizeof(callerSize));
    uint32_t n = 0;
    for (uint32_t end : OutFields<T>::ends)
        if (end <= callerSize && end > n) n = end;
    std::memset(static_cast<void*>(out), 0, callerSize);
    std::memcpy(static_cast<void*>(out), &full, n);
    std::memcpy(static_cast<void*>(out), &n, sizeof(n));
}

// A zero-filled output struct (padding included) with structSize = sizeof(T).
template <class T>
T zeroed() noexcept {
    T v;
    std::memset(static_cast<void*>(&v), 0, sizeof(v));
    v.structSize = static_cast<uint32_t>(sizeof(T));
    return v;
}

// Input structs: structSize >= V1 (all v1.1 V1 sizes are the full struct);
// fields past what this core knows are ignored.
template <class T>
bool readIn(const T* in, uint32_t v1Size, T& out) noexcept {
    if (in->structSize < v1Size) return false;
    std::memcpy(&out, in, sizeof(T));
    return true;
}

bool inRange(float v, float lo, float hi) noexcept { return std::isfinite(v) && v >= lo && v <= hi; }

// A relative VFS path: non-empty, bounded, no drive, root or parent step.
bool vfsPathOk(const char* path) noexcept {
    if (path == nullptr || path[0] == '\0') return false;
    const size_t n = std::strlen(path);
    if (n >= kMaxPathBytes) return false;
    if (path[0] == '/' || path[0] == '\\' || std::strchr(path, ':') != nullptr) return false;
    const char* p = path;
    while (*p != '\0') {
        const char* end = p;
        while (*end != '\0' && *end != '/' && *end != '\\') ++end;
        if (end - p == 2 && p[0] == '.' && p[1] == '.') return false;
        p = (*end == '\0') ? end : end + 1;
    }
    return true;
}

ol_unit_ref nullRef() noexcept { return ol_unit_ref{0, 0}; }
bool sameRef(ol_unit_ref a, ol_unit_ref b) noexcept { return a.type == b.type && a.id == b.id; }

// ---- A core-owned text sink [TT-05] ----------------------------------------------

struct StringSink {
    ol_uix_text_sink sink{};
    std::string text;

    StringSink() noexcept {
        sink.structSize = OL_UIX_TEXT_SINK_V1_SIZE;
        sink.maxBytes = RenderAudioService::kTextSinkBytes;
        sink.context = this;
        sink.append = &append;
        sink.clear = &clear;
        sink.length = &length;
        sink.read = &read;
    }
    StringSink(const StringSink&) = delete;
    StringSink& operator=(const StringSink&) = delete;

    static ol_result OL_CALL append(void* ctx, const char* t, size_t len) OL_NOEXCEPT_TYPE {
        auto* self = static_cast<StringSink*>(ctx);
        if (self == nullptr || t == nullptr) return OL_ERR_INVALID_ARG;
        if (len == OL_TEXT_NUL_TERMINATED) len = std::strlen(t);
        const size_t room = RenderAudioService::kTextSinkBytes - self->text.size();
        try {
            self->text.append(t, std::min(len, room));
        } catch (...) {
            return OL_ERR_INTERNAL;
        }
        return len > room ? static_cast<ol_result>(OL_ERR_LIMIT) : static_cast<ol_result>(OL_OK);
    }
    static ol_result OL_CALL clear(void* ctx) OL_NOEXCEPT_TYPE {
        auto* self = static_cast<StringSink*>(ctx);
        if (self == nullptr) return OL_ERR_INVALID_ARG;
        self->text.clear();
        return OL_OK;
    }
    static size_t OL_CALL length(void* ctx) OL_NOEXCEPT_TYPE {
        auto* self = static_cast<StringSink*>(ctx);
        return self == nullptr ? 0 : self->text.size();
    }
    static ol_result OL_CALL read(void* ctx, char* buffer, size_t capacity, size_t* outLength) OL_NOEXCEPT_TYPE {
        auto* self = static_cast<StringSink*>(ctx);
        if (self == nullptr || outLength == nullptr) return OL_ERR_INVALID_ARG;
        *outLength = self->text.size();
        if (buffer == nullptr && capacity == 0) return OL_OK;
        if (buffer == nullptr) return OL_ERR_INVALID_ARG;
        if (capacity <= self->text.size()) return OL_ERR_BUFFER_TOO_SMALL;
        std::memcpy(buffer, self->text.c_str(), self->text.size() + 1);
        return OL_OK;
    }
};

bool sinkUsable(const ol_uix_text_sink* s) noexcept {
    return s != nullptr && s->structSize >= OL_UIX_TEXT_SINK_V1_SIZE && s->append != nullptr &&
           s->clear != nullptr && s->length != nullptr && s->read != nullptr;
}

// ---- Core hook thunks (coreContext = the service) -----------------------------

uint32_t OL_CALL hookAsset(uint32_t kind, uint32_t unitType, uint32_t unitId, uint32_t classId,
                           const ol_uix_text_sink* asset, void* ctx) OL_NOEXCEPT_TYPE {
    return ctx ? static_cast<RenderAudioService*>(ctx)->decideAsset(kind, unitType, unitId, classId, asset)
               : OL_DECIDE_PASS;
}
uint32_t OL_CALL hookItemColor(ol_unit_ref item, uint32_t quality, uint32_t* ioPalette, ol_color* ioTint,
                               void* ctx) OL_NOEXCEPT_TYPE {
    return ctx ? static_cast<RenderAudioService*>(ctx)->decideItemColor(item, quality, ioPalette, ioTint)
               : OL_DECIDE_PASS;
}
uint32_t OL_CALL hookSound(uint32_t soundId, uint32_t channel, int32_t hasSubtitle, ol_unit_ref unit,
                           uint64_t pluginSound, float volume, uint32_t* outFlags, float* outScale,
                           void* ctx) OL_NOEXCEPT_TYPE {
    return ctx ? static_cast<RenderAudioService*>(ctx)->decideSound(soundId, channel, hasSubtitle, unit, pluginSound,
                                                                     volume, outFlags, outScale)
               : OL_DECIDE_PASS;
}
void OL_CALL hookPhase(uint32_t phase, uint64_t frameIndex, void* ctx) OL_NOEXCEPT_TYPE {
    if (ctx) static_cast<RenderAudioService*>(ctx)->renderPhase(phase, frameIndex);
}
void OL_CALL hookMode(void* ctx) OL_NOEXCEPT_TYPE {
    if (ctx) static_cast<RenderAudioService*>(ctx)->renderModeChanged();
}
void OL_CALL hookSoundEnded(uint64_t sound, void* ctx) OL_NOEXCEPT_TYPE {
    if (ctx) static_cast<RenderAudioService*>(ctx)->soundEnded(sound);
}

// ---- Table thunks (the registered instance) -----------------------------------

#define OL_RA_CALL(expr)                                \
    do {                                                \
        RenderAudioService* s_ = g_current.load();      \
        return s_ ? s_->expr : OL_ERR_UNSUPPORTED;      \
    } while (0)

ol_result OL_CALL tPushCamera(ol_plugin p, const ol_camera_override* d, ol_render_override* o) OL_NOEXCEPT_TYPE {
    OL_RA_CALL(pushCamera(p, d, o));
}
ol_result OL_CALL tPushVisual(ol_plugin p, const ol_visual_override* d, ol_render_override* o) OL_NOEXCEPT_TYPE {
    OL_RA_CALL(pushVisual(p, d, o));
}
ol_result OL_CALL tPushAspect(ol_plugin p, const ol_aspect_override* d, ol_render_override* o) OL_NOEXCEPT_TYPE {
    OL_RA_CALL(pushAspect(p, d, o));
}
ol_result OL_CALL tUpdateCamera(ol_plugin p, ol_render_override r, const ol_camera_override* d) OL_NOEXCEPT_TYPE {
    OL_RA_CALL(updateCamera(p, r, d));
}
ol_result OL_CALL tUpdateVisual(ol_plugin p, ol_render_override r, const ol_visual_override* d) OL_NOEXCEPT_TYPE {
    OL_RA_CALL(updateVisual(p, r, d));
}
ol_result OL_CALL tUpdateAspect(ol_plugin p, ol_render_override r, const ol_aspect_override* d) OL_NOEXCEPT_TYPE {
    OL_RA_CALL(updateAspect(p, r, d));
}
ol_result OL_CALL tRemoveOverride(ol_plugin p, ol_render_override r) OL_NOEXCEPT_TYPE {
    OL_RA_CALL(removeOverride(p, r));
}
ol_result OL_CALL tAttachEffect(ol_plugin p, const ol_unit_effect_desc* d, ol_unit_effect* o) OL_NOEXCEPT_TYPE {
    OL_RA_CALL(attachUnitEffect(p, d, o));
}
ol_result OL_CALL tDetachEffect(ol_plugin p, ol_unit_effect e) OL_NOEXCEPT_TYPE {
    OL_RA_CALL(detachUnitEffect(p, e));
}
ol_result OL_CALL tEnumEffects(ol_plugin p, ol_unit u, ol_unit_effect* o, uint32_t c, uint32_t* n) OL_NOEXCEPT_TYPE {
    OL_RA_CALL(enumUnitEffects(p, u, o, c, n));
}
ol_result OL_CALL tAddAssetHook(ol_plugin p, uint32_t k, int32_t pr, ol_asset_decide_fn f, void* ud,
                                ol_render_hook* o) OL_NOEXCEPT_TYPE {
    OL_RA_CALL(addAssetHook(p, k, pr, f, ud, o));
}
ol_result OL_CALL tAddItemColorHook(ol_plugin p, int32_t pr, ol_item_color_fn f, void* ud,
                                    ol_render_hook* o) OL_NOEXCEPT_TYPE {
    OL_RA_CALL(addItemColorHook(p, pr, f, ud, o));
}
ol_result OL_CALL tRemoveHook(ol_plugin p, ol_render_hook h) OL_NOEXCEPT_TYPE { OL_RA_CALL(removeHook(p, h)); }
ol_result OL_CALL tGetStats(ol_plugin p, ol_render_stats* o) OL_NOEXCEPT_TYPE { OL_RA_CALL(getStats(p, o)); }
ol_result OL_CALL tGetSettings(ol_plugin p, ol_render_settings* o) OL_NOEXCEPT_TYPE {
    OL_RA_CALL(getSettings(p, o));
}
ol_result OL_CALL tPlay(ol_plugin p, const ol_sound_desc* d, ol_sound* o) OL_NOEXCEPT_TYPE { OL_RA_CALL(play(p, d, o)); }
ol_result OL_CALL tStop(ol_plugin p, ol_sound s) OL_NOEXCEPT_TYPE { OL_RA_CALL(stop(p, s)); }
ol_result OL_CALL tLookup(ol_plugin p, const char* n, uint32_t* o) OL_NOEXCEPT_TYPE { OL_RA_CALL(lookupSound(p, n, o)); }
ol_result OL_CALL tAddSoundHook(ol_plugin p, int32_t pr, ol_sound_decide_fn f, void* ud,
                                ol_sound_hook* o) OL_NOEXCEPT_TYPE {
    OL_RA_CALL(addSoundHook(p, pr, f, ud, o));
}
ol_result OL_CALL tRemoveSoundHook(ol_plugin p, ol_sound_hook h) OL_NOEXCEPT_TYPE { OL_RA_CALL(removeSoundHook(p, h)); }
ol_result OL_CALL tGetVolumes(ol_plugin p, ol_sound_volumes* o) OL_NOEXCEPT_TYPE { OL_RA_CALL(getVolumes(p, o)); }
ol_result OL_CALL tGetTableInfo(ol_plugin p, ol_sound_table_info* o) OL_NOEXCEPT_TYPE {
    OL_RA_CALL(getSoundTableInfo(p, o));
}

#undef OL_RA_CALL

// ---- [render] setting values --------------------------------------------------------

std::string trimmed(const char* v) {
    std::string s(v);
    const auto notSpace = [](unsigned char c) { return c != ' ' && c != '\t' && c != '\r' && c != '\n'; };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), notSpace));
    s.erase(std::find_if(s.rbegin(), s.rend(), notSpace).base(), s.end());
    return s;
}

bool parseU64(const std::string& s, uint64_t maxValue, uint64_t& out) {
    if (s.empty()) return false;
    uint64_t v = 0;
    size_t i = 0;
    unsigned base = 10;
    if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        base = 16;
        i = 2;
    }
    for (; i < s.size(); ++i) {
        const char c = s[i];
        unsigned d = 0;
        if (c == '_') continue; // TOML digit separator
        if (c >= '0' && c <= '9') d = static_cast<unsigned>(c - '0');
        else if (base == 16 && c >= 'a' && c <= 'f') d = static_cast<unsigned>(c - 'a' + 10);
        else if (base == 16 && c >= 'A' && c <= 'F') d = static_cast<unsigned>(c - 'A' + 10);
        else return false;
        if (v > (maxValue - d) / base) return false;
        v = v * base + d;
    }
    out = v;
    return true;
}

bool parseBool(const std::string& s, uint32_t& out) {
    if (s == "true" || s == "1") { out = 1; return true; }
    if (s == "false" || s == "0") { out = 0; return true; }
    return false;
}

} // namespace

// =====================================================================================
// Construction and composition
// =====================================================================================

RenderAudioService::RenderAudioService() noexcept {
    coreHooks_.structSize = OL_RENDER_AUDIO_CORE_HOOKS_V1_SIZE;
    coreHooks_.reserved = 0;
    coreHooks_.assetDecision = hookAsset;
    coreHooks_.itemColor = hookItemColor;
    coreHooks_.soundDecision = hookSound;
    coreHooks_.renderPhase = hookPhase;
    coreHooks_.renderModeChanged = hookMode;
    coreHooks_.soundEnded = hookSoundEnded;

    renderTable_.structSize = OL_RENDER_API_V1_SIZE;
    renderTable_.version = OL_RENDER_VERSION;
    renderTable_.pushCamera = tPushCamera;
    renderTable_.pushVisual = tPushVisual;
    renderTable_.pushAspect = tPushAspect;
    renderTable_.updateCamera = tUpdateCamera;
    renderTable_.updateVisual = tUpdateVisual;
    renderTable_.updateAspect = tUpdateAspect;
    renderTable_.removeOverride = tRemoveOverride;
    renderTable_.attachUnitEffect = tAttachEffect;
    renderTable_.detachUnitEffect = tDetachEffect;
    renderTable_.enumUnitEffects = tEnumEffects;
    renderTable_.addAssetHook = tAddAssetHook;
    renderTable_.addItemColorHook = tAddItemColorHook;
    renderTable_.removeHook = tRemoveHook;
    renderTable_.getStats = tGetStats;
    renderTable_.getSettings = tGetSettings;

    audioTable_.structSize = OL_AUDIO_API_V1_SIZE;
    audioTable_.version = OL_AUDIO_VERSION;
    audioTable_.play = tPlay;
    audioTable_.stop = tStop;
    audioTable_.lookupSound = tLookup;
    audioTable_.addSoundHook = tAddSoundHook;
    audioTable_.removeSoundHook = tRemoveSoundHook;
    audioTable_.getVolumes = tGetVolumes;
    audioTable_.getSoundTableInfo = tGetTableInfo;

    // The newest instance serves the tables (one per process in the core;
    // the contract tests build one at a time).
    g_current.store(this);
}

RenderAudioService::~RenderAudioService() {
    RenderAudioService* self = this;
    g_current.compare_exchange_strong(self, nullptr);
}

RenderAudioService::Backend RenderAudioService::backend() const {
    std::lock_guard lock(mutex_);
    return backend_;
}

CoreBindings RenderAudioService::bindings() const {
    std::lock_guard lock(mutex_);
    return bindings_;
}

bool RenderAudioService::backendBound() const noexcept {
    std::lock_guard lock(mutex_);
    return backend_.table != nullptr;
}

bool RenderAudioService::hasRenderCapability() const noexcept {
    const ol_render_audio_backend* t = backend().table;
    // bindCore and setActiveHooks serve both sides, so they count for neither.
    return t != nullptr && (t->setCamera || t->setVisual || t->setAspect || t->attachUnitEffect ||
                            t->detachUnitEffect || t->getStats || t->getSettings);
}

bool RenderAudioService::hasAudioCapability() const noexcept {
    const ol_render_audio_backend* t = backend().table;
    return t != nullptr &&
           (t->playSound || t->stopSound || t->lookupSound || t->getVolumes || t->getSoundTableInfo);
}

void RenderAudioService::setCoreBindings(const CoreBindings& b) noexcept {
    std::lock_guard lock(mutex_);
    bindings_ = b;
}

bool RenderAudioService::onUiThread() const noexcept {
    const CoreBindings b = bindings();
    return b.isUiThread == nullptr || b.isUiThread(b.userData) != 0;
}

uint64_t RenderAudioService::nowMillis() const noexcept {
    const CoreBindings b = bindings();
    if (b.nowMillis != nullptr) return b.nowMillis(b.userData);
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now().time_since_epoch())
                                     .count());
}

void RenderAudioService::logLine(uint32_t level, const std::string& line) const noexcept {
    const CoreBindings b = bindings();
    if (b.log == nullptr) return;
    try {
        const std::string text = "render_audio: " + line;
        b.log(level, text.c_str(), b.userData);
    } catch (...) {
    }
}

ol_result RenderAudioService::fail(ol_plugin self, ol_result rc, const char* line) const noexcept {
    const CoreBindings b = bindings();
    if (b.detail != nullptr) b.detail(self, rc, line, b.userData);
    return rc;
}

uint64_t RenderAudioService::nextHandle() noexcept { return nextHandle_++; }

uint64_t& RenderAudioService::generation(Kind kind) noexcept {
    switch (kind) {
    case Kind::Camera: return genCamera_;
    case Kind::Visual: return genVisual_;
    case Kind::Aspect: break;
    }
    return genAspect_;
}

bool RenderAudioService::closedLocked(ol_plugin self) const noexcept { return closedPlugins_.count(self.value) != 0; }

ol_result RenderAudioService::checkCall(ol_plugin self, bool uiOnly) const noexcept {
    if (OL_HANDLE_IS_NULL(self)) return fail(self, OL_ERR_INVALID_ARG, "render_audio: null plugin");
    bool closed = false;
    {
        std::lock_guard lock(mutex_);
        closed = closedLocked(self);
    }
    if (closed) return fail(self, OL_ERR_STALE_HANDLE, "render_audio: the plugin is closed");
    if (!backendBound()) return fail(self, OL_ERR_UNSUPPORTED, "render_audio: no renderer/mixer backend on this host");
    if (uiOnly && !onUiThread()) return fail(self, OL_ERR_WRONG_THREAD, "render_audio: UI thread only");
    return OL_OK;
}

ol_result RenderAudioService::resolveUnit(uint64_t unit, ol_unit_ref* out) const noexcept {
    const CoreBindings b = bindings();
    if (b.unitToRef == nullptr) return OL_ERR_UNSUPPORTED;
    ol_unit_ref ref = nullRef();
    if (b.unitToRef(unit, &ref, b.userData) < 0) return OL_ERR_STALE_HANDLE;
    *out = ref;
    return OL_OK;
}

uint64_t RenderAudioService::unitHandle(ol_unit_ref ref) const noexcept {
    const CoreBindings b = bindings();
    if (b.refToUnit == nullptr) return 0;
    return b.refToUnit(ref, b.userData);
}

void RenderAudioService::post(const ol_event* event) const noexcept {
    const CoreBindings b = bindings();
    if (b.postEvent != nullptr) b.postEvent(event, b.userData);
}

ol_result RenderAudioService::bindBackend(const ol_render_audio_backend* table, void* userData) noexcept {
    if (table == nullptr) return OL_ERR_INVALID_ARG;
    if (table->structSize < OL_RENDER_AUDIO_BACKEND_V1_SIZE) {
        logLine(OL_LOG_ERROR, "backend refused: structSize below OL_RENDER_AUDIO_BACKEND_V1_SIZE");
        return OL_ERR_BAD_STRUCT_SIZE;
    }
    if (table->reserved != 0) {
        logLine(OL_LOG_ERROR, "backend refused: reserved is not 0");
        return OL_ERR_INVALID_ARG;
    }
    {
        std::lock_guard lock(mutex_);
        backend_ = Backend{table, userData, false};
        activeMask_ = 0xFFFFFFFFu; // force the next refresh
        effects_.clear();          // host ids of another backend mean nothing here
        sounds_.clear();
    }
    bool coreBound = false;
    if (table->bindCore != nullptr) {
        coreBound = table->bindCore(&coreHooks_, this, userData) >= 0;
        if (!coreBound) logLine(OL_LOG_WARN, "bindCore failed: asset, item colour and sound hooks unavailable");
    }
    {
        std::lock_guard lock(mutex_);
        if (backend_.table == table) backend_.coreBound = coreBound;
    }
    reapplyAll();
    refreshActiveHooks();

    // [AU-07] the mod's sound table must load on every start path.
    if (table->getSoundTableInfo != nullptr) {
        ol_sound_table_info info{};
        info.structSize = sizeof(info);
        if (table->getSoundTableInfo(&info, userData) >= 0) {
            const bool stockCopy = (info.flags & OL_SOUND_TABLE_STOCK_COPY) != 0;
            {
                std::lock_guard lock(mutex_);
                soundTableError_ = stockCopy;
            }
            if (stockCopy)
                logLine(OL_LOG_ERROR,
                        "load error: a stock sound table snapshot was found in a start path; the mod's sound "
                        "table must load on every start path [AU-07]");
        }
    }
    return OL_OK;
}

void RenderAudioService::unbindBackend() noexcept {
    std::lock_guard lock(mutex_);
    backend_ = Backend{};
    activeMask_ = 0xFFFFFFFFu;
    effects_.clear();
    sounds_.clear();
}

bool RenderAudioService::soundTableLoadError() const noexcept {
    std::lock_guard lock(mutex_);
    return soundTableError_;
}

void RenderAudioService::setRenderPhaseSubscribers(uint32_t count) noexcept {
    {
        std::lock_guard lock(mutex_);
        phaseSubscribers_ = count;
    }
    refreshActiveHooks();
}

void RenderAudioService::refreshActiveHooks() noexcept {
    Backend b;
    uint32_t mask = 0;
    {
        std::lock_guard lock(mutex_);
        b = backend_;
        for (const Hook& h : hooks_) {
            if (h.kind == HookKind::Asset) mask |= kHookAsset;
            if (h.kind == HookKind::ItemColor) mask |= kHookItemColor;
            if (h.kind == HookKind::Sound) mask |= kHookSound;
        }
        if (phaseSubscribers_ > 0) mask |= kHookRenderPhase;
        if (b.table == nullptr || mask == activeMask_) return;
        activeMask_ = mask;
    }
    if (b.table->setActiveHooks != nullptr) b.table->setActiveHooks(mask, b.userData);
}

void RenderAudioService::reapplyAll() noexcept {
    bool camera = false, visual = false, aspect = false;
    {
        std::lock_guard lock(mutex_);
        for (const Override& o : overrides_) {
            camera |= o.kind == Kind::Camera;
            visual |= o.kind == Kind::Visual;
            aspect |= o.kind == Kind::Aspect;
        }
        aspect |= hasUserAspect_ || hostHoldsAspect_;
    }
    if (camera) applyEffective(Kind::Camera);
    if (visual) applyEffective(Kind::Visual);
    if (aspect) applyEffective(Kind::Aspect);
}

// =====================================================================================
// Overrides [RC-01, RC-02, RC-03]
// =====================================================================================

namespace {
// Higher priority wins; ties go to the newer record.
template <class O>
bool beats(const O& a, const O* best) noexcept {
    return best == nullptr || a.priority > best->priority || (a.priority == best->priority && a.seq > best->seq);
}
} // namespace

void RenderAudioService::computeCamera(bool& any, ol_render_be_camera& out) const {
    out = ol_render_be_camera{};
    out.structSize = sizeof(out);
    any = false;
    static constexpr uint32_t kBits[] = {OL_CAMERA_ZOOM, OL_CAMERA_PITCH, OL_CAMERA_FOV, OL_CAMERA_OFFSET,
                                         OL_CAMERA_FOLLOW};
    for (const Override& o : overrides_) any |= o.kind == Kind::Camera;
    for (uint32_t bit : kBits) {
        const Override* best = nullptr;
        for (const Override& o : overrides_)
            if (o.kind == Kind::Camera && (o.camera.fields & bit) && beats(o, best)) best = &o;
        if (best == nullptr) continue;
        out.fields |= bit;
        switch (bit) {
        case OL_CAMERA_ZOOM: out.zoom = best->camera.zoom; break;
        case OL_CAMERA_PITCH: out.pitchDegrees = best->camera.pitchDegrees; break;
        case OL_CAMERA_FOV: out.fovDegrees = best->camera.fovDegrees; break;
        case OL_CAMERA_OFFSET:
            out.offsetX = best->camera.offsetX;
            out.offsetY = best->camera.offsetY;
            break;
        default: out.follow = best->follow; break;
        }
    }
}

void RenderAudioService::computeVisual(bool& any, ol_visual_override& out) const {
    out = ol_visual_override{};
    out.structSize = OL_VISUAL_OVERRIDE_V1_SIZE;
    any = false;
    static constexpr uint32_t kBits[] = {OL_VISUAL_GAMMA, OL_VISUAL_AMBIENT,      OL_VISUAL_FOG,      OL_VISUAL_EFFECT_OPACITY,
                                         OL_VISUAL_BLOOM, OL_VISUAL_SCREEN_SHAKE, OL_VISUAL_PARTICLES};
    for (const Override& o : overrides_) any |= o.kind == Kind::Visual;
    for (uint32_t bit : kBits) {
        const Override* best = nullptr;
        for (const Override& o : overrides_)
            if (o.kind == Kind::Visual && (o.visual.fields & bit) && beats(o, best)) best = &o;
        if (best == nullptr) continue;
        out.fields |= bit;
        out.priority = std::max(out.priority, best->priority);
        const ol_visual_override& v = best->visual;
        switch (bit) {
        case OL_VISUAL_GAMMA: out.gamma = v.gamma; break;
        case OL_VISUAL_AMBIENT: out.ambientBoost = v.ambientBoost; break;
        case OL_VISUAL_FOG: out.fogDensity = v.fogDensity; break;
        case OL_VISUAL_EFFECT_OPACITY: out.effectOpacity = v.effectOpacity; break;
        case OL_VISUAL_BLOOM: out.bloom = v.bloom; break;
        case OL_VISUAL_SCREEN_SHAKE: out.screenShake = v.screenShake; break;
        default: out.particles = v.particles; break;
        }
    }
}

void RenderAudioService::computeAspect(bool& any, ol_aspect_override& out) const {
    const Override* best = nullptr;
    for (const Override& o : overrides_)
        if (o.kind == Kind::Aspect && beats(o, best)) best = &o;
    any = best != nullptr || hasUserAspect_;
    out = best != nullptr ? best->aspect : userAspect_;
    out.structSize = OL_ASPECT_OVERRIDE_V1_SIZE;
}

ol_result RenderAudioService::applyEffective(Kind kind) noexcept {
    ol_result rc = OL_OK;
    // A nested call (a backend slot that re-enters the service) bumps the
    // generation; the loop then hands the host the newest value.
    for (int attempt = 0; attempt < 8; ++attempt) {
        Backend b;
        uint64_t gen = 0;
        bool any = false;
        ol_render_be_camera camera{};
        ol_visual_override visual{};
        ol_aspect_override aspect{};
        {
            std::lock_guard lock(mutex_);
            b = backend_;
            gen = generation(kind);
            if (kind == Kind::Camera) computeCamera(any, camera);
            else if (kind == Kind::Visual) computeVisual(any, visual);
            else computeAspect(any, aspect);
        }
        if (b.table == nullptr) return OL_ERR_UNSUPPORTED;
        if (kind == Kind::Camera) {
            if (b.table->setCamera == nullptr) return OL_ERR_UNSUPPORTED;
            rc = b.table->setCamera(any ? &camera : nullptr, b.userData);
        } else if (kind == Kind::Visual) {
            if (b.table->setVisual == nullptr) return OL_ERR_UNSUPPORTED;
            rc = b.table->setVisual(any ? &visual : nullptr, b.userData);
        } else {
            if (b.table->setAspect == nullptr) return OL_ERR_UNSUPPORTED;
            rc = b.table->setAspect(any ? &aspect : nullptr, b.userData);
        }
        std::lock_guard lock(mutex_);
        if (kind == Kind::Aspect && rc >= 0) hostHoldsAspect_ = any;
        if (generation(kind) == gen) return rc;
    }
    return rc;
}

ol_result RenderAudioService::pushOverride(ol_plugin self, Override record, ol_render_override* out) noexcept {
    const Backend b = backend();
    if (b.table == nullptr) return fail(self, OL_ERR_UNSUPPORTED, "render_audio: the backend was unbound");
    const bool slot = record.kind == Kind::Camera   ? b.table->setCamera != nullptr
                      : record.kind == Kind::Visual ? b.table->setVisual != nullptr
                                                    : b.table->setAspect != nullptr;
    if (!slot) return fail(self, OL_ERR_UNSUPPORTED, "render_audio: the host cannot apply this override");
    uint64_t handle = 0;
    try {
        std::lock_guard lock(mutex_);
        if (!closedLocked(self)) {
            handle = nextHandle();
            record.handle = handle;
            record.plugin = self.value;
            record.seq = nextSeq_++;
            overrides_.push_back(record);
            ++generation(record.kind);
        }
    } catch (...) {
        return fail(self, OL_ERR_INTERNAL, "render_audio: out of memory");
    }
    if (handle == 0) return fail(self, OL_ERR_STALE_HANDLE, "render_audio: the plugin is closed");
    const ol_result rc = applyEffective(record.kind);
    if (OL_FAILED(rc)) {
        {
            std::lock_guard lock(mutex_);
            overrides_.erase(std::remove_if(overrides_.begin(), overrides_.end(),
                                            [&](const Override& o) { return o.handle == handle; }),
                             overrides_.end());
            ++generation(record.kind);
        }
        applyEffective(record.kind); // restore what lies below
        return fail(self, rc, "render_audio: the host refused the override");
    }
    out->value = handle;
    return OL_OK;
}

ol_result RenderAudioService::updateOverride(ol_plugin self, uint64_t handle, const Override& values) noexcept {
    Override previous;
    const Failure failed_ = [&]() -> Failure {
        std::lock_guard lock(mutex_);
        auto it = std::find_if(overrides_.begin(), overrides_.end(),
                               [&](const Override& o) { return o.handle == handle; });
        if (it == overrides_.end()) return Failure{OL_ERR_STALE_HANDLE, "render_audio: no such override"};
        if (it->plugin != self.value) return Failure{OL_ERR_DENIED, "render_audio: not this plugin's override"};
        if (it->kind != values.kind) return Failure{OL_ERR_TYPE_MISMATCH, "render_audio: override of another kind"};
        previous = *it;
        it->priority = values.priority;
        it->camera = values.camera;
        it->follow = values.follow;
        it->visual = values.visual;
        it->aspect = values.aspect;
        ++generation(values.kind);
        return Failure{};
    }();
    if (OL_FAILED(failed_.rc)) return fail(self, failed_.rc, failed_.why);
    const ol_result rc = applyEffective(values.kind);
    if (OL_FAILED(rc)) {
        {
            std::lock_guard lock(mutex_);
            for (Override& o : overrides_)
                if (o.handle == handle) o = previous;
            ++generation(values.kind);
        }
        applyEffective(values.kind);
        return fail(self, rc, "render_audio: the host refused the override");
    }
    return OL_OK;
}

namespace {
ol_result validateCamera(const ol_camera_override& c) noexcept {
    if ((c.fields & ~kCameraFields) != 0) return OL_ERR_INVALID_ARG;
    if ((c.fields & OL_CAMERA_ZOOM) && !(inRange(c.zoom, 0.05f, 16.0f))) return OL_ERR_INVALID_ARG;
    if ((c.fields & OL_CAMERA_PITCH) && !inRange(c.pitchDegrees, -90.0f, 90.0f)) return OL_ERR_INVALID_ARG;
    if ((c.fields & OL_CAMERA_FOV) && (!inRange(c.fovDegrees, 1.0f, 179.0f))) return OL_ERR_INVALID_ARG;
    if ((c.fields & OL_CAMERA_OFFSET) && (!std::isfinite(c.offsetX) || !std::isfinite(c.offsetY)))
        return OL_ERR_INVALID_ARG;
    return OL_OK;
}

ol_result validateVisual(const ol_visual_override& v) noexcept {
    if ((v.fields & ~kVisualFields) != 0) return OL_ERR_INVALID_ARG;
    if ((v.fields & OL_VISUAL_GAMMA) && !inRange(v.gamma, 0.1f, 4.0f)) return OL_ERR_INVALID_ARG;
    if ((v.fields & OL_VISUAL_AMBIENT) && !inRange(v.ambientBoost, 0.0f, 1.0f)) return OL_ERR_INVALID_ARG;
    if ((v.fields & OL_VISUAL_FOG) && !inRange(v.fogDensity, 0.0f, 16.0f)) return OL_ERR_INVALID_ARG;
    if ((v.fields & OL_VISUAL_EFFECT_OPACITY) && !inRange(v.effectOpacity, 0.0f, 1.0f)) return OL_ERR_INVALID_ARG;
    if ((v.fields & OL_VISUAL_BLOOM) && !inRange(v.bloom, 0.0f, 1.0f)) return OL_ERR_INVALID_ARG;
    if ((v.fields & OL_VISUAL_SCREEN_SHAKE) && !inRange(v.screenShake, 0.0f, 4.0f)) return OL_ERR_INVALID_ARG;
    if ((v.fields & OL_VISUAL_PARTICLES) && v.particles > 1u) return OL_ERR_INVALID_ARG;
    return OL_OK;
}

// reserved is ignored on input; readAspect stores and forwards it as 0.
ol_result validateAspect(const ol_aspect_override& a) noexcept {
    if ((a.flags & ~OL_ASPECT_PILLARBOX) != 0) return OL_ERR_INVALID_ARG;
    if ((a.numerator == 0) != (a.denominator == 0)) return OL_ERR_INVALID_ARG;
    if (a.numerator != 0) {
        const double ratio = static_cast<double>(a.numerator) / static_cast<double>(a.denominator);
        if (ratio < 0.25 || ratio > 8.0) return OL_ERR_INVALID_ARG;
    }
    return OL_OK;
}
bool readAspect(const ol_aspect_override* in, ol_aspect_override& out) noexcept {
    if (!readIn(in, OL_ASPECT_OVERRIDE_V1_SIZE, out)) return false;
    out.reserved = 0;
    return true;
}
} // namespace

ol_result RenderAudioService::pushCamera(ol_plugin self, const ol_camera_override* desc,
                                         ol_render_override* out) noexcept {
    if (const ol_result rc = checkCall(self, true); OL_FAILED(rc)) return rc;
    if (desc == nullptr || out == nullptr) return fail(self, OL_ERR_INVALID_ARG, "render_audio: null argument");
    Override r;
    r.kind = Kind::Camera;
    if (!readIn(desc, OL_CAMERA_OVERRIDE_V1_SIZE, r.camera))
        return fail(self, OL_ERR_BAD_STRUCT_SIZE, "render_audio: ol_camera_override.structSize too small");
    if (OL_FAILED(validateCamera(r.camera))) return fail(self, OL_ERR_INVALID_ARG, "render_audio: bad camera values");
    if ((r.camera.fields & OL_CAMERA_FOLLOW) && !OL_HANDLE_IS_NULL(r.camera.follow)) {
        if (const ol_result rc = resolveUnit(r.camera.follow.value, &r.follow); OL_FAILED(rc))
            return fail(self, rc, "render_audio: camera follow unit cannot be resolved");
    }
    r.priority = r.camera.priority;
    return pushOverride(self, r, out);
}

ol_result RenderAudioService::pushVisual(ol_plugin self, const ol_visual_override* desc,
                                         ol_render_override* out) noexcept {
    if (const ol_result rc = checkCall(self, true); OL_FAILED(rc)) return rc;
    if (desc == nullptr || out == nullptr) return fail(self, OL_ERR_INVALID_ARG, "render_audio: null argument");
    Override r;
    r.kind = Kind::Visual;
    if (!readIn(desc, OL_VISUAL_OVERRIDE_V1_SIZE, r.visual))
        return fail(self, OL_ERR_BAD_STRUCT_SIZE, "render_audio: ol_visual_override.structSize too small");
    if (OL_FAILED(validateVisual(r.visual))) return fail(self, OL_ERR_INVALID_ARG, "render_audio: bad visual values");
    r.priority = r.visual.priority;
    return pushOverride(self, r, out);
}

ol_result RenderAudioService::pushAspect(ol_plugin self, const ol_aspect_override* desc,
                                         ol_render_override* out) noexcept {
    if (const ol_result rc = checkCall(self, true); OL_FAILED(rc)) return rc;
    if (desc == nullptr || out == nullptr) return fail(self, OL_ERR_INVALID_ARG, "render_audio: null argument");
    Override r;
    r.kind = Kind::Aspect;
    if (!readAspect(desc, r.aspect))
        return fail(self, OL_ERR_BAD_STRUCT_SIZE, "render_audio: ol_aspect_override.structSize too small");
    if (OL_FAILED(validateAspect(r.aspect))) return fail(self, OL_ERR_INVALID_ARG, "render_audio: bad aspect values");
    r.priority = r.aspect.priority;
    return pushOverride(self, r, out);
}

ol_result RenderAudioService::updateCamera(ol_plugin self, ol_render_override record,
                                           const ol_camera_override* desc) noexcept {
    if (const ol_result rc = checkCall(self, true); OL_FAILED(rc)) return rc;
    if (desc == nullptr) return fail(self, OL_ERR_INVALID_ARG, "render_audio: null argument");
    Override r;
    r.kind = Kind::Camera;
    if (!readIn(desc, OL_CAMERA_OVERRIDE_V1_SIZE, r.camera))
        return fail(self, OL_ERR_BAD_STRUCT_SIZE, "render_audio: ol_camera_override.structSize too small");
    if (OL_FAILED(validateCamera(r.camera))) return fail(self, OL_ERR_INVALID_ARG, "render_audio: bad camera values");
    if ((r.camera.fields & OL_CAMERA_FOLLOW) && !OL_HANDLE_IS_NULL(r.camera.follow)) {
        if (const ol_result rc = resolveUnit(r.camera.follow.value, &r.follow); OL_FAILED(rc))
            return fail(self, rc, "render_audio: camera follow unit cannot be resolved");
    }
    r.priority = r.camera.priority;
    return updateOverride(self, record.value, r);
}

ol_result RenderAudioService::updateVisual(ol_plugin self, ol_render_override record,
                                           const ol_visual_override* desc) noexcept {
    if (const ol_result rc = checkCall(self, true); OL_FAILED(rc)) return rc;
    if (desc == nullptr) return fail(self, OL_ERR_INVALID_ARG, "render_audio: null argument");
    Override r;
    r.kind = Kind::Visual;
    if (!readIn(desc, OL_VISUAL_OVERRIDE_V1_SIZE, r.visual))
        return fail(self, OL_ERR_BAD_STRUCT_SIZE, "render_audio: ol_visual_override.structSize too small");
    if (OL_FAILED(validateVisual(r.visual))) return fail(self, OL_ERR_INVALID_ARG, "render_audio: bad visual values");
    r.priority = r.visual.priority;
    return updateOverride(self, record.value, r);
}

ol_result RenderAudioService::updateAspect(ol_plugin self, ol_render_override record,
                                           const ol_aspect_override* desc) noexcept {
    if (const ol_result rc = checkCall(self, true); OL_FAILED(rc)) return rc;
    if (desc == nullptr) return fail(self, OL_ERR_INVALID_ARG, "render_audio: null argument");
    Override r;
    r.kind = Kind::Aspect;
    if (!readAspect(desc, r.aspect))
        return fail(self, OL_ERR_BAD_STRUCT_SIZE, "render_audio: ol_aspect_override.structSize too small");
    if (OL_FAILED(validateAspect(r.aspect))) return fail(self, OL_ERR_INVALID_ARG, "render_audio: bad aspect values");
    r.priority = r.aspect.priority;
    return updateOverride(self, record.value, r);
}

ol_result RenderAudioService::removeOverride(ol_plugin self, ol_render_override record) noexcept {
    if (const ol_result rc = checkCall(self, true); OL_FAILED(rc)) return rc;
    Kind kind = Kind::Camera;
    const Failure failed_ = [&]() -> Failure {
        std::lock_guard lock(mutex_);
        auto it = std::find_if(overrides_.begin(), overrides_.end(),
                               [&](const Override& o) { return o.handle == record.value; });
        if (it == overrides_.end()) return Failure{OL_ERR_STALE_HANDLE, "render_audio: no such override"};
        if (it->plugin != self.value) return Failure{OL_ERR_DENIED, "render_audio: not this plugin's override"};
        kind = it->kind;
        overrides_.erase(it);
        ++generation(kind);
        return Failure{};
    }();
    if (OL_FAILED(failed_.rc)) return fail(self, failed_.rc, failed_.why);
    if (OL_FAILED(applyEffective(kind))) logLine(OL_LOG_WARN, "the host refused the restored override values");
    return OL_OK;
}

ol_result RenderAudioService::setUserAspect(const ol_aspect_override* desc) noexcept {
    ol_aspect_override value{};
    if (desc != nullptr) {
        if (!readAspect(desc, value) || OL_FAILED(validateAspect(value)))
            return OL_ERR_INVALID_ARG;
    }
    const bool has = value.numerator != 0;
    bool hadPrevious = false;
    ol_aspect_override previous{};
    bool bound = false;
    {
        std::lock_guard lock(mutex_);
        hadPrevious = hasUserAspect_;
        previous = userAspect_;
        hasUserAspect_ = has;
        userAspect_ = value;
        bound = backend_.table != nullptr;
        ++generation(Kind::Aspect);
    }
    if (!bound) return OL_OK;
    const ol_result rc = applyEffective(Kind::Aspect);
    if (OL_SUCCEEDED(rc)) return OL_OK;
    if (!has) { // like removeOverride, a clear always takes effect
        logLine(OL_LOG_WARN, "the host refused the restored aspect");
        return OL_OK;
    }
    {
        std::lock_guard lock(mutex_);
        hasUserAspect_ = hadPrevious;
        userAspect_ = previous;
        ++generation(Kind::Aspect);
    }
    applyEffective(Kind::Aspect);
    return rc;
}

// =====================================================================================
// Unit effects [RC-05]
// =====================================================================================

ol_result RenderAudioService::attachUnitEffect(ol_plugin self, const ol_unit_effect_desc* desc,
                                               ol_unit_effect* out) noexcept {
    if (const ol_result rc = checkCall(self, true); OL_FAILED(rc)) return rc;
    if (desc == nullptr || out == nullptr) return fail(self, OL_ERR_INVALID_ARG, "render_audio: null argument");
    ol_unit_effect_desc d{};
    if (!readIn(desc, OL_UNIT_EFFECT_DESC_V1_SIZE, d))
        return fail(self, OL_ERR_BAD_STRUCT_SIZE, "render_audio: ol_unit_effect_desc.structSize too small");
    const bool hasPath = d.effectPath != nullptr;
    const bool hasImage = !OL_HANDLE_IS_NULL(d.image);
    if ((d.flags & ~(OL_UNIT_EFFECT_UNDER | OL_UNIT_EFFECT_PULSE)) != 0 || OL_HANDLE_IS_NULL(d.unit) ||
        hasPath == hasImage || (hasPath && !vfsPathOk(d.effectPath)) || !std::isfinite(d.offsetX) ||
        !std::isfinite(d.offsetY) || !std::isfinite(d.offsetZ) || !inRange(d.scale, 0.01f, 64.0f))
        return fail(self, OL_ERR_INVALID_ARG, "render_audio: bad unit effect");
    const Backend b = backend();
    if (b.table == nullptr) return fail(self, OL_ERR_UNSUPPORTED, "render_audio: the backend was unbound");
    if (b.table->attachUnitEffect == nullptr || b.table->detachUnitEffect == nullptr)
        return fail(self, OL_ERR_UNSUPPORTED, "render_audio: the host has no unit effects");

    ol_render_be_unit_effect be{};
    be.structSize = sizeof(be);
    be.flags = d.flags;
    if (const ol_result rc = resolveUnit(d.unit.value, &be.unit); OL_FAILED(rc))
        return fail(self, rc, "render_audio: effect unit cannot be resolved");
    if (hasImage) {
        const CoreBindings cb = bindings();
        if (cb.imageToHost == nullptr)
            return fail(self, OL_ERR_UNSUPPORTED, "render_audio: image billboards need the overlay service");
        if (cb.imageToHost(d.image.value, &be.imageId, cb.userData) < 0 || be.imageId == 0)
            return fail(self, OL_ERR_STALE_HANDLE, "render_audio: no such image");
    }
    be.effectPath = hasPath ? d.effectPath : nullptr;
    be.offsetX = d.offsetX;
    be.offsetY = d.offsetY;
    be.offsetZ = d.offsetZ;
    be.scale = d.scale;
    be.tint = d.tint;

    uint64_t hostId = 0;
    const int32_t rc = b.table->attachUnitEffect(&be, &hostId, b.userData);
    if (rc < 0) return fail(self, rc, "render_audio: the host refused the unit effect");
    bool closed = false;
    try {
        std::lock_guard lock(mutex_);
        closed = closedLocked(self);
        if (!closed) {
            Effect e;
            e.handle = nextHandle();
            e.plugin = self.value;
            e.unit = d.unit.value;
            e.ref = be.unit;
            e.hostId = hostId;
            effects_.push_back(e);
            out->value = e.handle;
        }
    } catch (...) {
        b.table->detachUnitEffect(hostId, b.userData);
        return fail(self, OL_ERR_INTERNAL, "render_audio: out of memory");
    }
    if (closed) { // closed while the host attached it
        b.table->detachUnitEffect(hostId, b.userData);
        return fail(self, OL_ERR_STALE_HANDLE, "render_audio: the plugin is closed");
    }
    return OL_OK;
}

ol_result RenderAudioService::detachUnitEffect(ol_plugin self, ol_unit_effect effect) noexcept {
    if (const ol_result rc = checkCall(self, true); OL_FAILED(rc)) return rc;
    const Backend b = backend();
    if (b.table == nullptr) return fail(self, OL_ERR_UNSUPPORTED, "render_audio: the backend was unbound");
    if (b.table->detachUnitEffect == nullptr)
        return fail(self, OL_ERR_UNSUPPORTED, "render_audio: the host has no unit effects");
    uint64_t hostId = 0;
    uint64_t unit = 0;
    const Failure failed_ = [&]() -> Failure {
        std::lock_guard lock(mutex_);
        auto it = std::find_if(effects_.begin(), effects_.end(), [&](const Effect& e) { return e.handle == effect.value; });
        if (it == effects_.end()) return Failure{OL_ERR_STALE_HANDLE, "render_audio: no such unit effect"};
        if (it->plugin != self.value) return Failure{OL_ERR_DENIED, "render_audio: not this plugin's unit effect"};
        hostId = it->hostId;
        unit = it->unit;
        effects_.erase(it);
        return Failure{};
    }();
    if (OL_FAILED(failed_.rc)) return fail(self, failed_.rc, failed_.why);
    // An effect whose unit went stale has already ended on the host.
    ol_unit_ref ref = nullRef();
    if (resolveUnit(unit, &ref) == OL_ERR_STALE_HANDLE)
        return fail(self, OL_ERR_STALE_HANDLE, "render_audio: the effect ended with its unit");
    if (b.table->detachUnitEffect(hostId, b.userData) < 0) logLine(OL_LOG_DEBUG, "detach of an ended unit effect");
    return OL_OK;
}

ol_result RenderAudioService::enumUnitEffects(ol_plugin self, ol_unit unit, ol_unit_effect* out, uint32_t capacity,
                                              uint32_t* outCount) noexcept {
    if (const ol_result rc = checkCall(self, true); OL_FAILED(rc)) return rc;
    if (outCount == nullptr || (out == nullptr && capacity != 0))
        return fail(self, OL_ERR_INVALID_ARG, "render_audio: null argument");
    ol_unit_ref filter = nullRef();
    const bool filtered = !OL_HANDLE_IS_NULL(unit);
    if (filtered) {
        if (const ol_result rc = resolveUnit(unit.value, &filter); OL_FAILED(rc))
            return fail(self, rc, "render_audio: unit cannot be resolved");
    }
    // Effects end by themselves when their unit goes stale: prune those first.
    std::vector<Effect> own;
    try {
        std::lock_guard lock(mutex_);
        for (const Effect& e : effects_)
            if (e.plugin == self.value) own.push_back(e);
    } catch (...) {
        return fail(self, OL_ERR_INTERNAL, "render_audio: out of memory");
    }
    std::vector<uint64_t> stale;
    std::vector<uint64_t> match;
    try {
        for (const Effect& e : own) {
            ol_unit_ref ref = nullRef();
            if (OL_FAILED(resolveUnit(e.unit, &ref))) {
                stale.push_back(e.handle);
                continue;
            }
            if (!filtered || sameRef(e.ref, filter)) match.push_back(e.handle);
        }
    } catch (...) {
        return fail(self, OL_ERR_INTERNAL, "render_audio: out of memory");
    }
    if (!stale.empty()) {
        std::lock_guard lock(mutex_);
        effects_.erase(std::remove_if(effects_.begin(), effects_.end(),
                                      [&](const Effect& e) {
                                          return std::find(stale.begin(), stale.end(), e.handle) != stale.end();
                                      }),
                       effects_.end());
    }
    const uint32_t total = static_cast<uint32_t>(match.size());
    const uint32_t n = std::min(total, capacity);
    for (uint32_t i = 0; i < n; ++i) out[i].value = match[i];
    *outCount = total;
    return total > capacity ? fail(self, OL_ERR_BUFFER_TOO_SMALL, "render_audio: more unit effects than capacity")
                            : static_cast<ol_result>(OL_OK);
}

void RenderAudioService::onUnitRemoved(ol_unit_ref unit) noexcept {
    std::lock_guard lock(mutex_);
    effects_.erase(std::remove_if(effects_.begin(), effects_.end(),
                                  [&](const Effect& e) { return sameRef(e.ref, unit); }),
                   effects_.end());
}

// =====================================================================================
// Decision hooks [RC-06, RC-07, AU-04]
// =====================================================================================

ol_result RenderAudioService::addHook(ol_plugin self, HookKind kind, uint32_t assetKind, int32_t priority, void* fn,
                                      void* userData, uint64_t* outHandle) noexcept {
    if (!backend().coreBound)
        return fail(self, OL_ERR_UNSUPPORTED, "render_audio: the host has no decision points (bindCore)");
    bool closed = false;
    try {
        std::lock_guard lock(mutex_);
        closed = closedLocked(self);
        if (!closed) {
            Hook h;
            h.handle = nextHandle();
            h.plugin = self.value;
            h.kind = kind;
            h.assetKind = assetKind;
            h.priority = priority;
            h.seq = nextSeq_++;
            h.fn = fn;
            h.userData = userData;
            hooks_.push_back(h);
            *outHandle = h.handle;
        }
    } catch (...) {
        return fail(self, OL_ERR_INTERNAL, "render_audio: out of memory");
    }
    if (closed) return fail(self, OL_ERR_STALE_HANDLE, "render_audio: the plugin is closed");
    refreshActiveHooks();
    return OL_OK;
}

ol_result RenderAudioService::addAssetHook(ol_plugin self, uint32_t kind, int32_t priority,
                                           ol_asset_decide_fn callback, void* userData, ol_render_hook* out) noexcept {
    if (const ol_result rc = checkCall(self, true); OL_FAILED(rc)) return rc;
    if (callback == nullptr || out == nullptr) return fail(self, OL_ERR_INVALID_ARG, "render_audio: null argument");
    if (kind < OL_ASSET_DECIDE_MODEL || kind > OL_ASSET_DECIDE_EFFECT)
        return fail(self, OL_ERR_INVALID_ARG, "render_audio: unknown asset decision kind");
    uint64_t h = 0;
    const ol_result rc = addHook(self, HookKind::Asset, kind, priority, reinterpret_cast<void*>(callback), userData, &h);
    if (OL_SUCCEEDED(rc)) out->value = h;
    return rc;
}

ol_result RenderAudioService::addItemColorHook(ol_plugin self, int32_t priority, ol_item_color_fn callback,
                                               void* userData, ol_render_hook* out) noexcept {
    if (const ol_result rc = checkCall(self, true); OL_FAILED(rc)) return rc;
    if (callback == nullptr || out == nullptr) return fail(self, OL_ERR_INVALID_ARG, "render_audio: null argument");
    uint64_t h = 0;
    const ol_result rc =
        addHook(self, HookKind::ItemColor, 0, priority, reinterpret_cast<void*>(callback), userData, &h);
    if (OL_SUCCEEDED(rc)) out->value = h;
    return rc;
}

ol_result RenderAudioService::addSoundHook(ol_plugin self, int32_t priority, ol_sound_decide_fn callback,
                                           void* userData, ol_sound_hook* out) noexcept {
    if (const ol_result rc = checkCall(self, true); OL_FAILED(rc)) return rc;
    if (callback == nullptr || out == nullptr) return fail(self, OL_ERR_INVALID_ARG, "render_audio: null argument");
    uint64_t h = 0;
    const ol_result rc = addHook(self, HookKind::Sound, 0, priority, reinterpret_cast<void*>(callback), userData, &h);
    if (OL_SUCCEEDED(rc)) out->value = h;
    return rc;
}

ol_result RenderAudioService::removeHook(ol_plugin self, ol_render_hook hook) noexcept {
    if (const ol_result rc = checkCall(self, true); OL_FAILED(rc)) return rc;
    const Failure failed_ = [&]() -> Failure {
        std::lock_guard lock(mutex_);
        auto it = std::find_if(hooks_.begin(), hooks_.end(), [&](const Hook& h) { return h.handle == hook.value; });
        if (it == hooks_.end()) return Failure{OL_ERR_STALE_HANDLE, "render_audio: no such hook"};
        if (it->plugin != self.value) return Failure{OL_ERR_DENIED, "render_audio: not this plugin's hook"};
        if (it->kind == HookKind::Sound) return Failure{OL_ERR_TYPE_MISMATCH, "render_audio: a sound hook"};
        hooks_.erase(it);
        return Failure{};
    }();
    if (OL_FAILED(failed_.rc)) return fail(self, failed_.rc, failed_.why);
    refreshActiveHooks();
    return OL_OK;
}

ol_result RenderAudioService::removeSoundHook(ol_plugin self, ol_sound_hook hook) noexcept {
    if (const ol_result rc = checkCall(self, true); OL_FAILED(rc)) return rc;
    const Failure failed_ = [&]() -> Failure {
        std::lock_guard lock(mutex_);
        auto it = std::find_if(hooks_.begin(), hooks_.end(), [&](const Hook& h) { return h.handle == hook.value; });
        if (it == hooks_.end()) return Failure{OL_ERR_STALE_HANDLE, "render_audio: no such hook"};
        if (it->plugin != self.value) return Failure{OL_ERR_DENIED, "render_audio: not this plugin's hook"};
        if (it->kind != HookKind::Sound) return Failure{OL_ERR_TYPE_MISMATCH, "render_audio: a render hook"};
        hooks_.erase(it);
        return Failure{};
    }();
    if (OL_FAILED(failed_.rc)) return fail(self, failed_.rc, failed_.why);
    refreshActiveHooks();
    return OL_OK;
}

std::vector<RenderAudioService::Hook> RenderAudioService::chain(HookKind kind, uint32_t assetKind) const {
    std::vector<Hook> out;
    {
        std::lock_guard lock(mutex_);
        for (const Hook& h : hooks_)
            if (h.kind == kind && (kind != HookKind::Asset || h.assetKind == assetKind)) out.push_back(h);
    }
    // Lower priority first, ties in registration order.
    std::stable_sort(out.begin(), out.end(), [](const Hook& a, const Hook& b) {
        return a.priority != b.priority ? a.priority < b.priority : a.seq < b.seq;
    });
    return out;
}

bool RenderAudioService::hookAlive(uint64_t handle) const {
    std::lock_guard lock(mutex_);
    return std::any_of(hooks_.begin(), hooks_.end(), [&](const Hook& h) { return h.handle == handle; });
}

uint32_t RenderAudioService::decideAsset(uint32_t kind, uint32_t unitType, uint32_t unitId, uint32_t classId,
                                         const ol_uix_text_sink* asset) noexcept {
    if (!sinkUsable(asset) || kind < OL_ASSET_DECIDE_MODEL || kind > OL_ASSET_DECIDE_EFFECT) return OL_DECIDE_PASS;
    try {
        const std::vector<Hook> hooks = chain(HookKind::Asset, kind);
        if (hooks.empty()) return OL_DECIDE_PASS;

        ol_asset_query q{};
        q.structSize = sizeof(q);
        q.kind = kind;
        q.unitType = unitType;
        q.classId = classId;
        q.unit.value = unitHandle(ol_unit_ref{unitType, unitId});
        const size_t defLen = asset->length(asset->context);
        std::string def(defLen + 1, '\0');
        size_t got = 0;
        if (asset->read(asset->context, def.data(), def.size(), &got) >= 0) {
            const size_t n = std::min(got, sizeof(q.defaultAsset) - 1);
            std::memcpy(q.defaultAsset, def.data(), n);
        }

        for (const Hook& h : hooks) {
            if (!hookAlive(h.handle)) continue; // removed by an earlier callback
            StringSink scratch;
            const auto fn = reinterpret_cast<ol_asset_decide_fn>(h.fn);
            const uint32_t d = fn(&q, &scratch.sink, h.userData);
            if (d == OL_DECIDE_HANDLED) {
                if (scratch.text.empty()) {
                    logLine(OL_LOG_WARN, "asset hook returned HANDLED without an asset; counted as PASS");
                    continue;
                }
                asset->clear(asset->context);
                asset->append(asset->context, scratch.text.data(), scratch.text.size());
                return OL_DECIDE_HANDLED;
            }
            if (d == OL_DECIDE_CONSUME) {
                if (kind == OL_ASSET_DECIDE_EFFECT) return OL_DECIDE_CONSUME;
                logLine(OL_LOG_WARN, "asset hook CONSUME is allowed for effects only; counted as PASS");
                continue;
            }
            if (d != OL_DECIDE_PASS) logLine(OL_LOG_WARN, "asset hook returned an unknown decision; counted as PASS");
        }
    } catch (...) {
    }
    return OL_DECIDE_PASS;
}

uint32_t RenderAudioService::decideItemColor(ol_unit_ref item, uint32_t quality, uint32_t* ioPalette,
                                             ol_color* ioTint) noexcept {
    if (ioPalette == nullptr || ioTint == nullptr) return OL_DECIDE_PASS;
    try {
        const std::vector<Hook> hooks = chain(HookKind::ItemColor, 0);
        if (hooks.empty()) return OL_DECIDE_PASS;
        ol_item_color_query q{};
        q.structSize = sizeof(q);
        q.quality = quality;
        q.item.value = unitHandle(item);
        q.defaultPalette = *ioPalette;
        q.defaultTint = *ioTint;
        for (const Hook& h : hooks) {
            if (!hookAlive(h.handle)) continue;
            uint32_t palette = q.defaultPalette;
            ol_color tint = q.defaultTint;
            const auto fn = reinterpret_cast<ol_item_color_fn>(h.fn);
            const uint32_t d = fn(&q, &palette, &tint, h.userData);
            if (d == OL_DECIDE_HANDLED) {
                *ioPalette = palette;
                *ioTint = tint;
                return OL_DECIDE_HANDLED;
            }
            if (d == OL_DECIDE_CONSUME) logLine(OL_LOG_WARN, "item colour hook CONSUME is not allowed; counted as PASS");
            else if (d != OL_DECIDE_PASS) logLine(OL_LOG_WARN, "item colour hook returned an unknown decision");
        }
    } catch (...) {
    }
    return OL_DECIDE_PASS;
}

uint32_t RenderAudioService::decideSound(uint32_t soundId, uint32_t channel, int32_t hasSubtitle, ol_unit_ref unit,
                                         uint64_t pluginSound, float volume, uint32_t* outFlags,
                                         float* outScale) noexcept {
    if (outFlags == nullptr || outScale == nullptr) return OL_DECIDE_PASS;
    *outFlags = 0;
    *outScale = 1.0f;
    try {
        const std::vector<Hook> hooks = chain(HookKind::Sound, 0);
        if (hooks.empty()) return OL_DECIDE_PASS;
        ol_sound_query q{};
        q.structSize = sizeof(q);
        q.soundId = soundId;
        q.channel = channel;
        q.hasSubtitle = hasSubtitle != 0 ? 1u : 0u;
        if (unit.type != 0 || unit.id != 0) q.unit.value = unitHandle(unit);
        q.volume = volume;
        if (pluginSound != 0) {
            std::lock_guard lock(mutex_);
            for (const Sound& s : sounds_) {
                if (s.hostId != pluginSound) continue;
                q.source.value = s.plugin;
                std::memcpy(q.name, s.name.c_str(), std::min(s.name.size(), sizeof(q.name) - 1));
                break;
            }
        }
        for (const Hook& h : hooks) {
            if (!hookAlive(h.handle)) continue;
            uint32_t flags = 0;
            float scale = 1.0f;
            const auto fn = reinterpret_cast<ol_sound_decide_fn>(h.fn);
            const uint32_t d = fn(&q, &flags, &scale, h.userData);
            if (d == OL_DECIDE_CONSUME) return OL_DECIDE_CONSUME; // muted
            if (d == OL_DECIDE_HANDLED) {
                flags &= kSoundDecideFlags;
                if (flags & OL_SOUND_DECIDE_SCALE) {
                    if (std::isfinite(scale)) {
                        *outScale = std::clamp(scale, 0.0f, 4.0f);
                    } else {
                        flags &= ~OL_SOUND_DECIDE_SCALE;
                        logLine(OL_LOG_WARN, "sound hook scale is not a number; ignored");
                    }
                }
                *outFlags = flags;
                return OL_DECIDE_HANDLED;
            }
            if (d != OL_DECIDE_PASS) logLine(OL_LOG_WARN, "sound hook returned an unknown decision; counted as PASS");
        }
    } catch (...) {
    }
    return OL_DECIDE_PASS;
}

void RenderAudioService::renderPhase(uint32_t phase, uint64_t frameIndex) noexcept {
    if (phase < OL_RENDER_PHASE_BEGIN || phase > OL_RENDER_PHASE_PRESENT) return;
    ol_event_render_phase ev{};
    ev.header.structSize = sizeof(ev);
    ev.header.eventId = OL_EVENT_RENDER_PHASE;
    ev.phase = phase;
    ev.frameIndex = frameIndex;
    post(&ev.header);
}

void RenderAudioService::renderModeChanged() noexcept {
    ol_event ev{};
    ev.structSize = sizeof(ev);
    ev.eventId = OL_EVENT_RENDER_MODE;
    post(&ev);
}

void RenderAudioService::soundEnded(uint64_t hostSound) noexcept {
    uint64_t handle = 0;
    {
        std::lock_guard lock(mutex_);
        auto it = std::find_if(sounds_.begin(), sounds_.end(), [&](const Sound& s) { return s.hostId == hostSound; });
        if (it == sounds_.end()) return; // a game sound
        handle = it->handle;
        sounds_.erase(it);
    }
    ol_event_sound ev{};
    ev.header.structSize = sizeof(ev);
    ev.header.eventId = OL_EVENT_SOUND_ENDED;
    ev.sound.value = handle;
    post(&ev.header);
}

// =====================================================================================
// Render facts and settings [RC-04, RC-08, RC-10..RC-12]
// =====================================================================================

ol_result RenderAudioService::getStats(ol_plugin self, ol_render_stats* out) noexcept {
    if (const ol_result rc = checkCall(self, false); OL_FAILED(rc)) return rc;
    if (out == nullptr) return fail(self, OL_ERR_INVALID_ARG, "render_audio: null argument");
    if (!outSizeOk(out)) return fail(self, OL_ERR_BAD_STRUCT_SIZE, "render_audio: ol_render_stats.structSize too small");
    const Backend b = backend();
    if (b.table == nullptr) return fail(self, OL_ERR_UNSUPPORTED, "render_audio: the backend was unbound");
    if (b.table->getStats == nullptr) return fail(self, OL_ERR_UNSUPPORTED, "render_audio: the host has no stats");
    ol_render_stats full = zeroed<ol_render_stats>();
    const int32_t rc = b.table->getStats(&full, b.userData);
    if (rc < 0) return fail(self, rc, "render_audio: the host failed to report stats");
    full.structSize = sizeof(full);
    copyOut(out, full);
    return OL_OK;
}

ol_result RenderAudioService::getSettings(ol_plugin self, ol_render_settings* out) noexcept {
    if (OL_HANDLE_IS_NULL(self)) return fail(self, OL_ERR_INVALID_ARG, "render_audio: null plugin");
    if (out == nullptr) return fail(self, OL_ERR_INVALID_ARG, "render_audio: null argument");
    if (!outSizeOk(out))
        return fail(self, OL_ERR_BAD_STRUCT_SIZE, "render_audio: ol_render_settings.structSize too small");
    // The core's [render] values come first; a host that keeps its own reports them otherwise.
    ol_render_settings full = zeroed<ol_render_settings>();
    bool fromCore = false;
    {
        std::lock_guard lock(mutex_);
        fromCore = haveSettings_;
        if (fromCore) full = settings_;
    }
    if (!fromCore) {
        const Backend b = backend();
        if (b.table == nullptr || b.table->getSettings == nullptr)
            return fail(self, OL_ERR_UNSUPPORTED, "render_audio: no [render] settings on this host");
        full.structSize = sizeof(full);
        const int32_t rc = b.table->getSettings(&full, b.userData);
        if (rc < 0) return fail(self, rc, "render_audio: the host failed to report settings");
    }
    full.structSize = sizeof(full);
    full.classicFontPath[sizeof(full.classicFontPath) - 1] = '\0';
    copyOut(out, full);
    return OL_OK;
}

ol_result RenderAudioService::applyRenderSetting(const char* key, const char* value) noexcept {
    if (key == nullptr || value == nullptr) return OL_ERR_INVALID_ARG;
    try {
        const std::string k(key);
        const std::string v = trimmed(value);
        std::lock_guard lock(mutex_);
        ol_render_settings s = settings_;
        uint64_t n = 0;
        uint32_t flag = 0;
        if (k == "classic_width") {
            if (!parseU64(v, 7680, n) || (n != 0 && n < 640)) return OL_ERR_INVALID_ARG;
            s.classicWidth = static_cast<uint32_t>(n);
        } else if (k == "classic_height") {
            if (!parseU64(v, 4320, n) || (n != 0 && n < 480)) return OL_ERR_INVALID_ARG;
            s.classicHeight = static_cast<uint32_t>(n);
        } else if (k == "model_cache_entries") {
            if (!parseU64(v, 1u << 20, n)) return OL_ERR_INVALID_ARG;
            s.modelCacheEntries = static_cast<uint32_t>(n);
        } else if (k == "pool_bytes") {
            if (!parseU64(v, UINT64_C(1) << 36, n)) return OL_ERR_INVALID_ARG;
            s.poolBytes = n;
        } else if (k == "pool_fallback_to_heap") {
            if (!parseBool(v, flag)) return OL_ERR_INVALID_ARG;
            s.poolFallbackToHeap = flag;
        } else if (k == "classic_draw_list_size") {
            if (!parseU64(v, 1u << 20, n)) return OL_ERR_INVALID_ARG;
            s.classicDrawListSize = static_cast<uint32_t>(n);
        } else if (k == "skip_monster_preload") {
            if (!parseBool(v, flag)) return OL_ERR_INVALID_ARG;
            s.skipMonsterPreload = flag;
        } else if (k == "skip_hd_ground_plane") {
            if (!parseBool(v, flag)) return OL_ERR_INVALID_ARG;
            s.skipHdGroundPlane = flag;
        } else if (k == "classic_font_path") {
            std::string path = v;
            if (path.size() >= 2 && (path.front() == '"' || path.front() == '\'') && path.back() == path.front())
                path = path.substr(1, path.size() - 2);
            if (!path.empty() && (!vfsPathOk(path.c_str()) || path.size() >= sizeof(s.classicFontPath)))
                return OL_ERR_INVALID_ARG;
            std::memset(s.classicFontPath, 0, sizeof(s.classicFontPath));
            std::memcpy(s.classicFontPath, path.data(), path.size());
        } else {
            return OL_ERR_NOT_FOUND;
        }
        s.structSize = sizeof(s);
        settings_ = s;
        haveSettings_ = true;
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
    return OL_OK;
}

void RenderAudioService::clearRenderSettings() noexcept {
    std::lock_guard lock(mutex_);
    settings_ = ol_render_settings{};
    haveSettings_ = false;
}

// =====================================================================================
// Audio [AU-01..AU-03, AU-05, AU-07]
// =====================================================================================

ol_result RenderAudioService::play(ol_plugin self, const ol_sound_desc* desc, ol_sound* out) noexcept {
    if (const ol_result rc = checkCall(self, true); OL_FAILED(rc)) return rc;
    if (desc == nullptr || out == nullptr) return fail(self, OL_ERR_INVALID_ARG, "render_audio: null argument");
    ol_sound_desc d{};
    if (!readIn(desc, OL_SOUND_DESC_V1_SIZE, d))
        return fail(self, OL_ERR_BAD_STRUCT_SIZE, "render_audio: ol_sound_desc.structSize too small");
    if ((d.flags & ~OL_SOUND_FLAG_LOOP) != 0 || d.channel >= OL_SOUND_CHANNEL_COUNT || !inRange(d.volume, 0.0f, 1.0f) ||
        !inRange(d.pitch, 0.125f, 4.0f) || (d.name != nullptr && d.path != nullptr))
        return fail(self, OL_ERR_INVALID_ARG, "render_audio: bad sound description");
    if (d.name != nullptr && (d.name[0] == '\0' || std::strlen(d.name) >= kSoundNameBytes))
        return fail(self, OL_ERR_INVALID_ARG, "render_audio: bad sound name");
    if (d.path != nullptr && !vfsPathOk(d.path)) return fail(self, OL_ERR_INVALID_ARG, "render_audio: bad sound path");

    const Backend b = backend();
    if (b.table == nullptr) return fail(self, OL_ERR_UNSUPPORTED, "render_audio: the backend was unbound");
    if (b.table->playSound == nullptr) return fail(self, OL_ERR_UNSUPPORTED, "render_audio: the host has no mixer");
    if ((d.flags & OL_SOUND_FLAG_LOOP) && b.table->stopSound == nullptr)
        return fail(self, OL_ERR_UNSUPPORTED, "render_audio: looping needs a host that can stop sounds");

    ol_render_be_sound be{};
    be.structSize = sizeof(be);
    be.flags = d.flags;
    be.soundId = d.soundId;
    be.channel = d.channel;
    be.name = d.name;
    be.volume = d.volume;
    be.pitch = d.pitch;
    char resolved[512] = {};
    if (d.path != nullptr) {
        const CoreBindings cb = bindings();
        if (cb.resolveSoundPath != nullptr) {
            if (cb.resolveSoundPath(d.path, resolved, sizeof(resolved), cb.userData) < 0 || resolved[0] == '\0')
                return fail(self, OL_ERR_NOT_FOUND, "render_audio: sound file not found in the VFS");
            resolved[sizeof(resolved) - 1] = '\0';
            be.path = resolved;
        } else {
            be.path = d.path;
        }
    }
    if (!OL_HANDLE_IS_NULL(d.unit)) {
        if (const ol_result rc = resolveUnit(d.unit.value, &be.unit); OL_FAILED(rc))
            return fail(self, rc, "render_audio: sound unit cannot be resolved");
    }

    // Without bindCore the host cannot report a one-shot sound's end.
    const bool notifiable = b.coreBound || (d.flags & OL_SOUND_FLAG_LOOP) != 0;

    // Per-plugin rate limit: reserve a slot, give it back when the host refuses.
    const uint64_t now = nowMillis();
    const Failure failed_ = [&]() -> Failure {
        std::lock_guard lock(mutex_);
        if (closedLocked(self)) return Failure{OL_ERR_STALE_HANDLE, "render_audio: the plugin is closed"};
        // Only sounds whose end the service can learn count as live: every
        // sound while the host has the core hooks (soundEnded), and looping
        // sounds always (they end only by stop or unload).
        if (notifiable) {
            uint32_t live = 0;
            for (const Sound& s : sounds_) live += (s.plugin == self.value && s.notifiable) ? 1u : 0u;
            if (live >= kMaxActiveSounds) return Failure{OL_ERR_LIMIT, "render_audio: too many live sounds"};
        }
        auto it = std::find_if(rates_.begin(), rates_.end(), [&](const RateWindow& r) { return r.plugin == self.value; });
        if (it == rates_.end()) {
            try {
                rates_.push_back(RateWindow{self.value, now, 0});
            } catch (...) {
                return Failure{OL_ERR_INTERNAL, "render_audio: out of memory"};
            }
            it = rates_.end() - 1;
        }
        if (now - it->windowStart >= kSoundWindowMillis || now < it->windowStart) {
            it->windowStart = now;
            it->count = 0;
        }
        if (it->count >= kSoundsPerWindow) return Failure{OL_ERR_LIMIT, "render_audio: sound rate limit reached"};
        ++it->count;
        return Failure{};
    }();
    if (OL_FAILED(failed_.rc)) return fail(self, failed_.rc, failed_.why);
    const auto release = [&] {
        std::lock_guard lock(mutex_);
        for (RateWindow& r : rates_)
            if (r.plugin == self.value && r.count > 0) --r.count;
    };

    uint64_t hostId = 0;
    const int32_t rc = b.table->playSound(&be, &hostId, b.userData);
    if (rc < 0) {
        release();
        return fail(self, rc, "render_audio: the host could not play the sound");
    }
    bool closed = false;
    try {
        std::lock_guard lock(mutex_);
        closed = closedLocked(self);
        if (!closed) {
            Sound s;
            s.handle = nextHandle();
            s.plugin = self.value;
            s.hostId = hostId;
            s.soundId = d.soundId;
            s.channel = d.channel;
            if (d.name != nullptr) s.name = d.name;
            s.notifiable = notifiable;
            if (!notifiable) {
                // Keep only the newest kMaxActiveSounds un-notifiable one-shots of
                // this plugin (so stop() can still reach a recent one); an older
                // record is dropped and its handle answers OL_ERR_STALE_HANDLE.
                uint32_t kept = 0;
                for (const Sound& o : sounds_) kept += (o.plugin == self.value && !o.notifiable) ? 1u : 0u;
                if (kept >= kMaxActiveSounds) {
                    auto oldest = std::find_if(sounds_.begin(), sounds_.end(), [&](const Sound& o) {
                        return o.plugin == self.value && !o.notifiable;
                    });
                    if (oldest != sounds_.end()) sounds_.erase(oldest);
                }
            }
            sounds_.push_back(s);
            out->value = s.handle;
        }
    } catch (...) {
        if (b.table->stopSound != nullptr) b.table->stopSound(hostId, b.userData);
        return fail(self, OL_ERR_INTERNAL, "render_audio: out of memory");
    }
    if (closed) { // closed while the host started it
        if (b.table->stopSound != nullptr) b.table->stopSound(hostId, b.userData);
        return fail(self, OL_ERR_STALE_HANDLE, "render_audio: the plugin is closed");
    }
    return OL_OK;
}

ol_result RenderAudioService::stop(ol_plugin self, ol_sound sound) noexcept {
    if (const ol_result rc = checkCall(self, true); OL_FAILED(rc)) return rc;
    const Backend b = backend();
    if (b.table == nullptr) return fail(self, OL_ERR_UNSUPPORTED, "render_audio: the backend was unbound");
    if (b.table->stopSound == nullptr) return fail(self, OL_ERR_UNSUPPORTED, "render_audio: the host cannot stop sounds");
    uint64_t hostId = 0;
    const Failure failed_ = [&]() -> Failure {
        std::lock_guard lock(mutex_);
        auto it = std::find_if(sounds_.begin(), sounds_.end(), [&](const Sound& s) { return s.handle == sound.value; });
        if (it == sounds_.end()) return Failure{OL_ERR_STALE_HANDLE, "render_audio: no such sound (it may have ended)"};
        if (it->plugin != self.value) return Failure{OL_ERR_DENIED, "render_audio: not this plugin's sound"};
        hostId = it->hostId;
        sounds_.erase(it);
        return Failure{};
    }();
    if (OL_FAILED(failed_.rc)) return fail(self, failed_.rc, failed_.why);
    if (b.table->stopSound(hostId, b.userData) < 0) logLine(OL_LOG_DEBUG, "stop of a sound that already ended");
    return OL_OK;
}

ol_result RenderAudioService::lookupSound(ol_plugin self, const char* name, uint32_t* outSoundId) noexcept {
    if (const ol_result rc = checkCall(self, false); OL_FAILED(rc)) return rc;
    if (name == nullptr || name[0] == '\0' || outSoundId == nullptr)
        return fail(self, OL_ERR_INVALID_ARG, "render_audio: null argument");
    const Backend b = backend();
    if (b.table == nullptr) return fail(self, OL_ERR_UNSUPPORTED, "render_audio: the backend was unbound");
    if (b.table->lookupSound == nullptr) return fail(self, OL_ERR_UNSUPPORTED, "render_audio: no sound table");
    uint32_t id = 0;
    const int32_t rc = b.table->lookupSound(name, &id, b.userData);
    if (rc < 0) return fail(self, rc == OL_ERR_NOT_FOUND ? OL_ERR_NOT_FOUND : rc, "render_audio: unknown sound name");
    *outSoundId = id;
    return OL_OK;
}

ol_result RenderAudioService::getVolumes(ol_plugin self, ol_sound_volumes* out) noexcept {
    if (const ol_result rc = checkCall(self, false); OL_FAILED(rc)) return rc;
    if (out == nullptr) return fail(self, OL_ERR_INVALID_ARG, "render_audio: null argument");
    if (!outSizeOk(out)) return fail(self, OL_ERR_BAD_STRUCT_SIZE, "render_audio: ol_sound_volumes.structSize too small");
    const Backend b = backend();
    if (b.table == nullptr) return fail(self, OL_ERR_UNSUPPORTED, "render_audio: the backend was unbound");
    if (b.table->getVolumes == nullptr) return fail(self, OL_ERR_UNSUPPORTED, "render_audio: the host has no mixer");
    ol_sound_volumes full = zeroed<ol_sound_volumes>();
    const int32_t rc = b.table->getVolumes(&full, b.userData);
    if (rc < 0) return fail(self, rc, "render_audio: the host failed to report volumes");
    full.structSize = sizeof(full);
    full.mutedMask &= kChannelMask;
    for (float& v : full.volume) v = std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f;
    copyOut(out, full);
    return OL_OK;
}

ol_result RenderAudioService::getSoundTableInfo(ol_plugin self, ol_sound_table_info* out) noexcept {
    if (const ol_result rc = checkCall(self, false); OL_FAILED(rc)) return rc;
    if (out == nullptr) return fail(self, OL_ERR_INVALID_ARG, "render_audio: null argument");
    if (!outSizeOk(out))
        return fail(self, OL_ERR_BAD_STRUCT_SIZE, "render_audio: ol_sound_table_info.structSize too small");
    const Backend b = backend();
    if (b.table == nullptr) return fail(self, OL_ERR_UNSUPPORTED, "render_audio: the backend was unbound");
    if (b.table->getSoundTableInfo == nullptr) return fail(self, OL_ERR_UNSUPPORTED, "render_audio: no sound table");
    ol_sound_table_info full = zeroed<ol_sound_table_info>();
    const int32_t rc = b.table->getSoundTableInfo(&full, b.userData);
    if (rc < 0) return fail(self, rc, "render_audio: the host failed to report the sound table");
    full.structSize = sizeof(full);
    full.flags &= OL_SOUND_TABLE_FROM_MOD | OL_SOUND_TABLE_STOCK_COPY;
    full.reserved = 0;
    copyOut(out, full);
    return OL_OK;
}

// =====================================================================================
// Unload [api.h rule 8]
// =====================================================================================

void RenderAudioService::onPluginUnload(ol_plugin plugin) noexcept {
    if (OL_HANDLE_IS_NULL(plugin)) return;
    struct Owned {
        uint64_t handle;
        int what; // 0 hook, 1 override, 2 effect, 3 sound
        uint64_t hostId;
    };
    std::vector<Owned> owned;
    bool dirty[4] = {false, false, false, false};
    Backend b;
    try {
        std::lock_guard lock(mutex_);
        closedPlugins_.insert(plugin.value); // inside the same lock as the sweep, so no record can slip in after it
        b = backend_;
        for (const Hook& h : hooks_)
            if (h.plugin == plugin.value) owned.push_back({h.handle, 0, 0});
        for (const Override& o : overrides_)
            if (o.plugin == plugin.value) {
                owned.push_back({o.handle, 1, 0});
                dirty[static_cast<uint32_t>(o.kind)] = true;
            }
        for (const Effect& e : effects_)
            if (e.plugin == plugin.value) owned.push_back({e.handle, 2, e.hostId});
        for (const Sound& s : sounds_)
            if (s.plugin == plugin.value) owned.push_back({s.handle, 3, s.hostId});
        const auto mine = [&](uint64_t p) { return p == plugin.value; };
        hooks_.erase(std::remove_if(hooks_.begin(), hooks_.end(), [&](const Hook& h) { return mine(h.plugin); }),
                     hooks_.end());
        overrides_.erase(
            std::remove_if(overrides_.begin(), overrides_.end(), [&](const Override& o) { return mine(o.plugin); }),
            overrides_.end());
        effects_.erase(std::remove_if(effects_.begin(), effects_.end(), [&](const Effect& e) { return mine(e.plugin); }),
                       effects_.end());
        sounds_.erase(std::remove_if(sounds_.begin(), sounds_.end(), [&](const Sound& s) { return mine(s.plugin); }),
                      sounds_.end());
        rates_.erase(std::remove_if(rates_.begin(), rates_.end(), [&](const RateWindow& r) { return mine(r.plugin); }),
                     rates_.end());
        for (int k = 1; k <= 3; ++k)
            if (dirty[k]) ++generation(static_cast<Kind>(k));
    } catch (...) {
        return;
    }
    // Newest first: handles grow monotonically across every kind.
    std::sort(owned.begin(), owned.end(), [](const Owned& x, const Owned& y) { return x.handle > y.handle; });
    if (b.table != nullptr) {
        for (const Owned& o : owned) {
            if (o.what == 2 && b.table->detachUnitEffect != nullptr) b.table->detachUnitEffect(o.hostId, b.userData);
            if (o.what == 3 && b.table->stopSound != nullptr) b.table->stopSound(o.hostId, b.userData);
        }
        for (int k = 1; k <= 3; ++k)
            if (dirty[k]) applyEffective(static_cast<Kind>(k));
    }
    refreshActiveHooks();
}

// =====================================================================================
// Process-wide registration
// =====================================================================================

RenderAudioService& render_audio_service_instance() noexcept {
    static RenderAudioService instance;
    return instance;
}

const ol_render_api* register_render_audio_service(const ol_render_audio_backend* table, void* userData) noexcept {
    RenderAudioService& s = render_audio_service_instance();
    g_current.store(&s);
    if (table != nullptr) s.bindBackend(table, userData);
    else s.unbindBackend();
    return s.renderTable();
}

const ol_audio_api* audio_api() noexcept { return render_audio_service_instance().audioTable(); }

void unregister_render_audio_service() noexcept { render_audio_service_instance().unbindBackend(); }

} // namespace openloader::render_audio
