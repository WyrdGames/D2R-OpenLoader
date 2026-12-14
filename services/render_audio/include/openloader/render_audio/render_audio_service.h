/* SPDX-License-Identifier: LGPL-3.0-or-later */
#pragma once

/*
 * Client v1.1 rendering, camera and audio service (W2-L4).
 *
 * Implements ol_render_api (OL_SERVICE_RENDER, 1400) and ol_audio_api
 * (OL_SERVICE_AUDIO, 1401) from <openloader/client/render_audio.h> on top of
 * the host's ol_render_audio_backend (<openloader/host/backend/render_audio.h>).
 *
 * The core side (this service) keeps plugin ownership, handles, priority
 * chains, the layered override records and the [render] settings values.
 * The host only ever sees effective values, host ids and (type, id) unit
 * pairs.
 *
 * Graceful degradation: with no backend bound, every plugin call answers
 * OL_ERR_UNSUPPORTED and nothing is recorded. A NULL backend slot makes only
 * the plugin calls that need it answer OL_ERR_UNSUPPORTED.
 *
 * Locking: one internal std::mutex guards the records. It is never held
 * while a plugin callback, a backend slot or a CoreBindings function runs,
 * so every callback may call back into either table (re-entrancy).
 */

#include <openloader/host/backend/render_audio.h>

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

namespace openloader::render_audio {

// What the composing core lends the service. Every member is optional; a
// NULL member degrades the matching feature as documented per member.
struct CoreBindings {
    void* userData = nullptr;
    // ol_unit handle -> host unit pair. OL_OK, or OL_ERR_STALE_HANDLE. NULL:
    // calls that take a non-null unit answer OL_ERR_UNSUPPORTED.
    int32_t (*unitToRef)(uint64_t unit, ol_unit_ref* out, void* userData) noexcept = nullptr;
    // Host unit pair -> ol_unit handle (0 when unknown). NULL: queries carry
    // a null unit.
    uint64_t (*refToUnit)(ol_unit_ref ref, void* userData) noexcept = nullptr;
    // presentation.h ol_image -> the host's overlay image id. NULL: image
    // unit effects answer OL_ERR_UNSUPPORTED.
    int32_t (*imageToHost)(uint64_t image, uint64_t* outHostId, void* userData) noexcept = nullptr;
    // A plugin's VFS sound path -> the path the mixer opens (the VFS rules).
    // NULL: the (validated, relative) VFS path is handed over unchanged.
    int32_t (*resolveSoundPath)(const char* vfsPath, char* out, size_t capacity, void* userData) noexcept = nullptr;
    // The event bus. The core stamps the sequence. NULL: no events.
    void (*postEvent)(const ol_event* event, void* userData) noexcept = nullptr;
    // One log line (OL_LOG_*). NULL: dropped.
    void (*log)(uint32_t level, const char* line, void* userData) noexcept = nullptr;
    // The detail line of a failed call [LH-23]. NULL: dropped.
    void (*detail)(ol_plugin plugin, ol_result result, const char* line, void* userData) noexcept = nullptr;
    // Non-zero on the UI (render) thread. NULL: every thread counts as UI.
    int32_t (*isUiThread)(void* userData) noexcept = nullptr;
    // A monotonic millisecond clock for the sound rate limit. NULL: steady_clock.
    uint64_t (*nowMillis)(void* userData) noexcept = nullptr;
};

class RenderAudioService {
public:
    // The core's documented per-plugin sound caps [AU-01..AU-03].
    static constexpr uint32_t kSoundsPerWindow = 16;    // play() calls ...
    static constexpr uint64_t kSoundWindowMillis = 1000; // ... per this window
    // Live sounds per plugin. Counted: every sound while the host has the
    // core hooks (soundEnded reports the end), and looping sounds always.
    // Without bindCore a one-shot's end is never reported, so one-shots are
    // not counted then; only the newest kMaxActiveSounds of them stay
    // stoppable (an older handle answers OL_ERR_STALE_HANDLE).
    static constexpr uint32_t kMaxActiveSounds = 64;
    static constexpr uint32_t kTextSinkBytes = 65536;   // ol_uix_text_sink.maxBytes
    // setActiveHooks bits.
    static constexpr uint32_t kHookAsset = 0x1u;
    static constexpr uint32_t kHookItemColor = 0x2u;
    static constexpr uint32_t kHookSound = 0x4u;
    static constexpr uint32_t kHookRenderPhase = 0x8u;

    RenderAudioService() noexcept;
    ~RenderAudioService();
    RenderAudioService(const RenderAudioService&) = delete;
    RenderAudioService& operator=(const RenderAudioService&) = delete;

    // ---- Composition (attach thread) ----------------------------------------

    // Bind (or rebind) the host backend. Refused, leaving the service
    // unbound, when backend is NULL (OL_ERR_INVALID_ARG), structSize is below
    // OL_RENDER_AUDIO_BACKEND_V1_SIZE (OL_ERR_BAD_STRUCT_SIZE) or reserved is
    // not 0 (OL_ERR_INVALID_ARG). Hands the host the core hooks (bindCore),
    // re-applies the effective overrides and the active hook mask, and checks
    // the sound table [AU-07].
    ol_result bindBackend(const ol_render_audio_backend* backend, void* userData) noexcept;
    // Drop the backend; plugin calls then answer OL_ERR_UNSUPPORTED. Records
    // are kept and re-applied by the next bindBackend.
    void unbindBackend() noexcept;
    bool backendBound() const noexcept;
    // True when a backend is bound and fills at least one render (audio) callback slot.
    bool hasRenderCapability() const noexcept;
    bool hasAudioCapability() const noexcept;
    void setCoreBindings(const CoreBindings& bindings) noexcept;

    // ---- Core events -----------------------------------------------------------

    // Close plugin for good and remove everything it owns, newest first [api.h rule 8]. Every later call
    // of plugin answers OL_ERR_STALE_HANDLE and records nothing, so a retained table cannot recreate state.
    void onPluginUnload(ol_plugin plugin) noexcept;
    // Unit effects end by themselves when their unit goes away.
    void onUnitRemoved(ol_unit_ref unit) noexcept;
    // The event bus reports how many plugins subscribe to OL_EVENT_RENDER_PHASE.
    void setRenderPhaseSubscribers(uint32_t count) noexcept;

    // ---- User base aspect (below every plugin override) [RC-03] ---------------------

    // UI thread once bound; NULL or 0/0 clears, and a host refusal of a new value keeps the old one.
    ol_result setUserAspect(const ol_aspect_override* aspect) noexcept;

    // ---- [render] loader settings [RC-04, RC-10..RC-12] -------------------------

    // Set one per-mod [render] key from its TOML value text (integers,
    // true/false, a quoted or bare path). OL_ERR_NOT_FOUND for an unknown
    // key, OL_ERR_INVALID_ARG for a bad value. Keys: see the lane README.
    ol_result applyRenderSetting(const char* key, const char* value) noexcept;
    void clearRenderSettings() noexcept;
    // True when the sound table check at bind reported a stock copy [AU-07].
    bool soundTableLoadError() const noexcept;

    // ---- Tables ------------------------------------------------------------------

    const ol_render_api* renderTable() const noexcept { return &renderTable_; }
    const ol_audio_api* audioTable() const noexcept { return &audioTable_; }

    // ---- ol_render_api -------------------------------------------------------------

    ol_result pushCamera(ol_plugin self, const ol_camera_override* desc, ol_render_override* out) noexcept;
    ol_result pushVisual(ol_plugin self, const ol_visual_override* desc, ol_render_override* out) noexcept;
    ol_result pushAspect(ol_plugin self, const ol_aspect_override* desc, ol_render_override* out) noexcept;
    ol_result updateCamera(ol_plugin self, ol_render_override record, const ol_camera_override* desc) noexcept;
    ol_result updateVisual(ol_plugin self, ol_render_override record, const ol_visual_override* desc) noexcept;
    ol_result updateAspect(ol_plugin self, ol_render_override record, const ol_aspect_override* desc) noexcept;
    ol_result removeOverride(ol_plugin self, ol_render_override record) noexcept;
    ol_result attachUnitEffect(ol_plugin self, const ol_unit_effect_desc* desc, ol_unit_effect* out) noexcept;
    ol_result detachUnitEffect(ol_plugin self, ol_unit_effect effect) noexcept;
    ol_result enumUnitEffects(ol_plugin self, ol_unit unit, ol_unit_effect* out, uint32_t capacity,
                              uint32_t* outCount) noexcept;
    ol_result addAssetHook(ol_plugin self, uint32_t kind, int32_t priority, ol_asset_decide_fn callback,
                           void* userData, ol_render_hook* out) noexcept;
    ol_result addItemColorHook(ol_plugin self, int32_t priority, ol_item_color_fn callback, void* userData,
                               ol_render_hook* out) noexcept;
    ol_result removeHook(ol_plugin self, ol_render_hook hook) noexcept;
    ol_result getStats(ol_plugin self, ol_render_stats* out) noexcept;
    ol_result getSettings(ol_plugin self, ol_render_settings* out) noexcept;

    // ---- ol_audio_api -----------------------------------------------------------------

    ol_result play(ol_plugin self, const ol_sound_desc* desc, ol_sound* out) noexcept;
    ol_result stop(ol_plugin self, ol_sound sound) noexcept;
    ol_result lookupSound(ol_plugin self, const char* name, uint32_t* outSoundId) noexcept;
    ol_result addSoundHook(ol_plugin self, int32_t priority, ol_sound_decide_fn callback, void* userData,
                           ol_sound_hook* out) noexcept;
    ol_result removeSoundHook(ol_plugin self, ol_sound_hook hook) noexcept;
    ol_result getVolumes(ol_plugin self, ol_sound_volumes* out) noexcept;
    ol_result getSoundTableInfo(ol_plugin self, ol_sound_table_info* out) noexcept;

    // ---- Core hooks (called by the host through ol_render_audio_core_hooks) ---------

    uint32_t decideAsset(uint32_t kind, uint32_t unitType, uint32_t unitId, uint32_t classId,
                         const ol_uix_text_sink* asset) noexcept;
    uint32_t decideItemColor(ol_unit_ref item, uint32_t quality, uint32_t* ioPalette, ol_color* ioTint) noexcept;
    uint32_t decideSound(uint32_t soundId, uint32_t channel, int32_t hasSubtitle, ol_unit_ref unit,
                         uint64_t pluginSound, float volume, uint32_t* outFlags, float* outScale) noexcept;
    void renderPhase(uint32_t phase, uint64_t frameIndex) noexcept;
    void renderModeChanged() noexcept;
    void soundEnded(uint64_t hostSound) noexcept;

private:
    enum class Kind : uint32_t { Camera = 1, Visual = 2, Aspect = 3 };

    struct Override {
        uint64_t handle = 0;
        uint64_t plugin = 0;
        Kind kind = Kind::Camera;
        int32_t priority = 0;
        uint64_t seq = 0; // newer wins ties
        ol_camera_override camera{};
        ol_unit_ref follow{};
        ol_visual_override visual{};
        ol_aspect_override aspect{};
    };
    struct Effect {
        uint64_t handle = 0;
        uint64_t plugin = 0;
        uint64_t unit = 0;
        ol_unit_ref ref{};
        uint64_t hostId = 0;
    };
    enum class HookKind : uint32_t { Asset = 1, ItemColor = 2, Sound = 3 };
    struct Hook {
        uint64_t handle = 0;
        uint64_t plugin = 0;
        HookKind kind = HookKind::Asset;
        uint32_t assetKind = 0;
        int32_t priority = 0;
        uint64_t seq = 0;
        void* fn = nullptr; // the typed callback, cast back by kind
        void* userData = nullptr;
    };
    struct Sound {
        uint64_t handle = 0;
        uint64_t plugin = 0;
        uint64_t hostId = 0;
        uint32_t soundId = 0;
        uint32_t channel = 0;
        std::string name;
        // False for a one-shot played while bindCore is unavailable: its end
        // is never reported, so it does not count against kMaxActiveSounds.
        bool notifiable = true;
    };
    struct RateWindow {
        uint64_t plugin = 0;
        uint64_t windowStart = 0;
        uint32_t count = 0;
    };
    struct Backend {
        const ol_render_audio_backend* table = nullptr;
        void* userData = nullptr;
        bool coreBound = false; // bindCore accepted the hooks
    };

    Backend backend() const;
    CoreBindings bindings() const;
    bool onUiThread() const noexcept;
    ol_result fail(ol_plugin self, ol_result rc, const char* line) const noexcept;
    void logLine(uint32_t level, const std::string& line) const noexcept;
    uint64_t nextHandle() noexcept; // under mutex_
    uint64_t nowMillis() const noexcept;

    ol_result checkCall(ol_plugin self, bool uiOnly) const noexcept;
    bool closedLocked(ol_plugin self) const noexcept; // under mutex_
    ol_result pushOverride(ol_plugin self, Override record, ol_render_override* out) noexcept;
    ol_result updateOverride(ol_plugin self, uint64_t handle, const Override& values) noexcept;
    // Recompute the effective value of kind and hand it to the host. Loops
    // when a nested call changed the records meanwhile.
    ol_result applyEffective(Kind kind) noexcept;
    void computeCamera(bool& any, ol_render_be_camera& out) const;   // under mutex_
    void computeVisual(bool& any, ol_visual_override& out) const;    // under mutex_
    void computeAspect(bool& any, ol_aspect_override& out) const;    // under mutex_
    uint64_t& generation(Kind kind) noexcept;                         // under mutex_
    void reapplyAll() noexcept;
    void refreshActiveHooks() noexcept;
    ol_result addHook(ol_plugin self, HookKind kind, uint32_t assetKind, int32_t priority, void* fn,
                      void* userData, uint64_t* outHandle) noexcept;
    std::vector<Hook> chain(HookKind kind, uint32_t assetKind) const; // sorted snapshot
    bool hookAlive(uint64_t handle) const;
    void post(const ol_event* event) const noexcept;
    ol_result resolveUnit(uint64_t unit, ol_unit_ref* out) const noexcept;
    uint64_t unitHandle(ol_unit_ref ref) const noexcept;

    mutable std::mutex mutex_;
    Backend backend_;
    CoreBindings bindings_;
    ol_render_audio_core_hooks coreHooks_{};
    ol_render_api renderTable_{};
    ol_audio_api audioTable_{};

    std::vector<Override> overrides_;
    std::vector<Effect> effects_;
    std::vector<Hook> hooks_;
    std::vector<Sound> sounds_;
    std::vector<RateWindow> rates_;
    std::unordered_set<uint64_t> closedPlugins_;
    uint64_t nextHandle_ = 1;
    uint64_t nextSeq_ = 1;
    uint64_t genCamera_ = 0;
    uint64_t genVisual_ = 0;
    uint64_t genAspect_ = 0;
    uint32_t activeMask_ = 0xFFFFFFFFu; // last mask handed to the host
    uint32_t phaseSubscribers_ = 0;
    bool haveSettings_ = false;
    ol_render_settings settings_{};
    bool hasUserAspect_ = false;
    ol_aspect_override userAspect_{};
    bool hostHoldsAspect_ = false; // outlives unbind, so the next bind can restore stock
    bool soundTableError_ = false;
};

// Process-wide instance used by the composition (the tables' thunks call the
// instance that was registered last).
RenderAudioService& render_audio_service_instance() noexcept;
// Bind backend (may be NULL: the tables then answer OL_ERR_UNSUPPORTED) to
// the process-wide service and return its render table; audio_api() returns
// the audio table. Pointers stay valid for the process.
const ol_render_api* register_render_audio_service(const ol_render_audio_backend* backend,
                                                   void* userData) noexcept;
const ol_audio_api* audio_api() noexcept;
void unregister_render_audio_service() noexcept;

} // namespace openloader::render_audio
