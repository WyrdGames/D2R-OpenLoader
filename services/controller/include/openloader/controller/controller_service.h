/* SPDX-License-Identifier: LGPL-3.0-or-later */
#pragma once

/*
 * Client v1.1 controller service (OL_SERVICE_CONTROLLER, id 1500).
 *
 * Implements ol_controller_api [IN-01..IN-10, UI-05] on top of the host's
 * ol_controller_backend. The core keeps plugin ownership, handles, the
 * decision chains and the merged rule tables; the host gets effective
 * tables and answers through ol_controller_core_hooks.
 *
 * Graceful degradation: with no backend (or a NULL backend slot) the
 * matching plugin call answers OL_ERR_UNSUPPORTED and nothing else
 * changes. Hook registrations need a bound core (bindCore returned OL_OK).
 *
 * Locking: one std::mutex guards the service state. It is never held while
 * a plugin callback, a backend function, a bridge function, the event sink
 * or the log sink runs, so every callback may call back into the service
 * (register, remove, query) without deadlocking.
 */

#include <openloader/client/controller.h>
#include <openloader/host/backend/controller.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace openloader::controller {

/* The presentation.h key-hook chain (ol_input_api) that addKeyHookEx joins,
 * so ex hooks share one priority order with v1 key hooks and are removed
 * with ol_input_api.removeHook. */
struct KeyHookBridge {
    void* context = nullptr;
    ol_result (*addKeyHook)(void* context, ol_plugin self, int32_t priority, ol_key_fn callback, void* userData,
                            ol_input_hook* outHook) noexcept = nullptr;
    /* true while the hook is registered in the v1 chain. */
    bool (*isLive)(void* context, ol_input_hook hook) noexcept = nullptr;
};

/* Maps host keys to plugin handles: units ((type << 32) | id) through the
 * client_world.h handle registry, widgets and panels (host ids) through the
 * ui service. 0 is "none" both ways. Without a bridge the service keeps its
 * own registry (stable, never reused). */
struct HandleBridge {
    void* context = nullptr;
    uint64_t (*toHandle)(void* context, uint64_t hostKey) noexcept = nullptr;
    uint64_t (*toHostKey)(void* context, uint64_t handle) noexcept = nullptr;
};

/* Event delivery to subscribers. The sink assigns header.sequence. */
struct EventSink {
    void* context = nullptr;
    void (*publish)(void* context, const ol_event* event) noexcept = nullptr;
};

using LogFn = void (*)(void* context, const char* line) noexcept;

constexpr uint32_t kPadButtonMask = 0xFFFFu;
constexpr uint32_t kMaxRulesPerPlugin = 1024;
constexpr size_t kMaxNameBytes = 64;
constexpr size_t kMaxLabelBytes = 256;
constexpr uint32_t kMaxSkillBindings = 4096;

/* setActiveHooks bits (host/backend/controller.h). */
constexpr uint32_t kHookWorldAction = 1u << 0;
constexpr uint32_t kHookKeyInText = 1u << 1;
constexpr uint32_t kHookNavigate = 1u << 2;
constexpr uint32_t kHookInteract = 1u << 3;
constexpr uint32_t kHookAim = 1u << 4;

uint64_t UnitKey(ol_unit_ref ref) noexcept;
ol_unit_ref UnitRefFromKey(uint64_t key) noexcept;

class ControllerService {
public:
    ControllerService();
    ~ControllerService();
    ControllerService(const ControllerService&) = delete;
    ControllerService& operator=(const ControllerService&) = delete;

    /* The plugin-facing table. One service instance serves it at a time
     * (the most recently constructed live one). */
    const ol_controller_api* Table() const noexcept { return &table_; }

    /* ---- Composer wiring ------------------------------------------------ */

    /* Binds (or with NULL unbinds) the host backend: calls bindCore, then
     * pushes the effective tables and the active-hook mask. Returns the
     * bindCore result (OL_OK when the backend has no bindCore). */
    ol_result SetBackend(const ol_controller_backend* backend, void* userData);
    void SetKeyHookBridge(const KeyHookBridge* bridge);
    void SetUnitBridge(const HandleBridge* bridge);
    void SetWidgetBridge(const HandleBridge* bridge);
    void SetEventSink(const EventSink* sink);
    void SetLogSink(LogFn fn, void* context);
    /* Loader setting [testing] allow_test_input [IN-09]. */
    void SetAllowTestInput(bool allow);
    /* The user's rebinding of a chord by name (settings); buttons 0 clears. */
    void SetUserChordBinding(const char* name, uint32_t buttons, uint32_t holdMs);
    /* Calls from any other thread fail with OL_ERR_WRONG_THREAD. */
    void BindUiThread(std::thread::id id);

    /* Convention 8: removes everything the plugin registered, newest first. */
    void OnPluginUnload(ol_plugin plugin);

    /* ---- Introspection (tests, diagnostics) ------------------------------ */

    size_t RuleCount() const;
    size_t KeyTextHookCount() const;
    uint32_t ActiveHookMask() const;
    bool CoreBound() const;
    uint32_t LogLineCount() const noexcept { return logLines_.load(); }

    /* ---- ol_controller_api ---------------------------------------------- */

    ol_result GetPointerState(ol_plugin self, ol_pointer_state* out);
    ol_result AddKeyHookEx(ol_plugin self, const ol_key_hook_desc* desc, ol_input_hook* outHook);
    ol_result AddWorldActionHook(ol_plugin self, int32_t priority, ol_world_action_fn callback, void* userData,
                                 ol_input_rule* outRule);
    ol_result GetSkillBinding(ol_plugin self, uint32_t slotKind, uint32_t index, ol_skill_binding* out);
    ol_result SetSkillBinding(ol_plugin self, uint32_t slotKind, uint32_t index, uint32_t skillId);
    ol_result EnumSkillBindings(ol_plugin self, ol_skill_binding* out, uint32_t capacity, uint32_t* outCount);
    ol_result GetControllerState(ol_plugin self, ol_controller_state* out);
    ol_result RegisterChord(ol_plugin self, const ol_chord_desc* desc, ol_input_rule* outRule);
    ol_result AddRemap(ol_plugin self, const ol_pad_remap_desc* desc, ol_input_rule* outRule);
    ol_result SetHint(ol_plugin self, const ol_pad_hint_desc* desc, ol_input_rule* outRule);
    ol_result AddNavigationHook(ol_plugin self, int32_t priority, ol_nav_fn callback, void* userData,
                                ol_input_rule* outRule);
    ol_result AddInteractHook(ol_plugin self, int32_t priority, ol_interact_fn callback, void* userData,
                              ol_input_rule* outRule);
    ol_result AddAimHook(ol_plugin self, int32_t priority, ol_aim_fn callback, void* userData,
                         ol_input_rule* outRule);
    ol_result RemoveRule(ol_plugin self, ol_input_rule rule);
    ol_result InjectTestInput(ol_plugin self, const ol_test_input* input);
    ol_result GetInputBlock(ol_plugin self, uint32_t* outReasons);
    ol_result GetStockUiState(ol_plugin self, ol_stock_ui_state* out);

    /* ---- ol_controller_core_hooks (the host calls these) ----------------- */

    uint32_t OnWorldAction(const ol_controller_be_action* action, ol_controller_be_action* rewrite);
    uint32_t OnKeyInText(const ol_key_event* event);
    void OnInputModeChanged(uint32_t mode, uint32_t previous);
    void OnPadButton(uint32_t button, uint32_t down);
    void OnChordFired(uint32_t chordIndex);
    uint32_t OnNavigate(uint32_t direction, uint64_t panel, uint64_t from, uint64_t proposed, uint64_t* outTarget);
    uint32_t OnInteractScore(ol_unit_ref candidate, int32_t score, int32_t* outScore);
    uint32_t OnAim(uint32_t skillId, float stickX, float stickY, ol_unit_ref proposed, int32_t worldX, int32_t worldY,
                   ol_unit_ref* outTarget, int32_t* outX, int32_t* outY);
    void OnStockUiChanged(const ol_stock_ui_state* state);
    void OnSkillBindingChanged();

private:
    enum class Kind : uint8_t { WorldAction, Navigate, Interact, Aim, Chord, Remap, Hint };

    struct Rule {
        uint64_t handle = 0;
        uint64_t plugin = 0;
        Kind kind = Kind::WorldAction;
        int32_t priority = 0;
        void* userData = nullptr;
        ol_world_action_fn worldAction = nullptr;
        ol_nav_fn navigate = nullptr;
        ol_interact_fn interact = nullptr;
        ol_aim_fn aim = nullptr;
        ol_chord_fn chord = nullptr;
        uint32_t buttons = 0;  /* chord: buttons; remap: from; hint: button */
        uint32_t to = 0;       /* remap */
        uint32_t holdMs = 0;   /* chord */
        uint32_t contexts = 0;
        std::string name;      /* chord */
        std::string label;     /* chord, hint */
    };

    struct KeyTextHook {
        uint64_t hook = 0;     /* the ol_input_hook from the bridge */
        uint64_t plugin = 0;
        int32_t priority = 0;
        uint64_t order = 0;
        ol_key_fn callback = nullptr;
        void* userData = nullptr;
    };

    struct ChainLink {
        uint64_t handle = 0;
        void* userData = nullptr;
        ol_world_action_fn worldAction = nullptr;
        ol_nav_fn navigate = nullptr;
        ol_interact_fn interact = nullptr;
        ol_aim_fn aim = nullptr;
    };

    /* One pushed generation of the effective tables. Kept alive until the
     * next generation reaches the backend. */
    struct Published {
        std::vector<std::string> strings;
        std::vector<ol_chord_desc> chords;
        std::vector<uint64_t> chordHandles;
        std::vector<ol_controller_be_rule> remaps;
        std::vector<ol_controller_be_rule> hints;
        uint32_t activeMask = 0;
    };

    /* A copy of the host's table: slots past its structSize are NULL. */
    struct BackendRef {
        bool present = false;
        ol_controller_backend table{};
        void* userData = nullptr;
    };

    class LocalHandles {
    public:
        uint64_t ToHandle(uint64_t key);
        uint64_t ToKey(uint64_t handle) const;
    private:
        std::map<uint64_t, uint64_t> byKey_;
        std::map<uint64_t, uint64_t> byHandle_;
        uint64_t next_ = 1;
    };

    bool OnUiThread() const;
    BackendRef Backend() const;
    void Log(const char* line);
    void Publish(const ol_event* event);

    uint64_t UnitToHandle(ol_unit_ref ref);
    bool UnitFromHandle(ol_unit handle, ol_unit_ref* out);
    uint64_t WidgetToHandle(uint64_t hostId);
    uint64_t WidgetToHost(uint64_t handle);

    size_t PluginRuleCountLocked(uint64_t plugin) const;
    ol_result AddChainRule(ol_plugin self, Kind kind, int32_t priority, void* userData, ol_world_action_fn wa,
                           ol_nav_fn nav, ol_interact_fn ia, ol_aim_fn aim, ol_input_rule* outRule);
    ol_result InsertRule(Rule rule, ol_input_rule* outRule);
    std::vector<ChainLink> Chain(Kind kind) const;
    bool RuleLive(uint64_t handle) const;

    std::shared_ptr<Published> BuildLocked();
    void PushTables();

    mutable std::mutex mutex_;
    ol_controller_backend backendCopy_{};
    bool hasBackend_ = false;
    void* backendUserData_ = nullptr;
    bool coreBound_ = false;
    ol_controller_core_hooks hooks_{};
    KeyHookBridge keyBridge_{};
    HandleBridge unitBridge_{};
    HandleBridge widgetBridge_{};
    EventSink sink_{};
    LogFn logFn_ = nullptr;
    void* logContext_ = nullptr;
    bool allowTestInput_ = false;
    bool uiThreadBound_ = false;
    std::thread::id uiThread_{};
    std::map<std::string, std::pair<uint32_t, uint32_t>> userChords_;

    std::vector<Rule> rules_;              /* registration order */
    std::vector<KeyTextHook> keyTextHooks_;
    uint64_t nextRule_ = 1;
    uint64_t nextKeyOrder_ = 1;
    LocalHandles localUnits_;
    LocalHandles localWidgets_;

    std::shared_ptr<Published> published_;  /* last generation handed to the backend */
    std::vector<uint64_t> chordIndex_;      /* index -> chord rule, of the newest generation */
    uint32_t activeMask_ = 0;
    bool pushing_ = false;
    bool dirty_ = false;

    std::atomic<uint32_t> logLines_{0};
    ol_controller_api table_{};
};

} // namespace openloader::controller
