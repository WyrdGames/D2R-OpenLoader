/* SPDX-License-Identifier: LGPL-3.0-or-later */
// UI-ext service (OL_SERVICE_UI_EXT, id 1000, client v1.1).
//
// Serves <openloader/client/ui_ext.h> over the host's ol_ui_ext_backend:
// child layouts on stock panels [UI-01], load-time layout patches with
// rollback [UI-03], widget setters [UI-04], overlay textures, shapes,
// layers and order [UI-06..08], settings pages [UI-09], limits [UI-10],
// hover blocking [UI-11], widget listeners [UI-15] and hover-text
// providers [TT-06].
//
// The core keeps plugin ownership, handles, priority order, the merged
// patch list, rollback and settings values; the host only builds, shows
// and draws. Panels, widgets, overlays and images are the v1 UI and overlay
// services' handles; the composer binds a UiExtObjects that maps them to
// host ids. Settings values live in each plugin's own config table,
// reached through a UiExtConfig.
//
// Availability: without a bound backend every table call answers
// OL_ERR_UNAVAILABLE (getLimits still reports the core's limits); with a
// backend whose slot is NULL (or past its structSize) the call answers
// OL_ERR_UNSUPPORTED. Calls that take or give a panel, widget, overlay or
// image handle answer OL_ERR_UNAVAILABLE while no UiExtObjects is bound;
// settings apply and reset do so while no UiExtConfig is bound.
//
// Unload: QuiescePlugin refuses later registrations (OL_ERR_STALE_HANDLE) and drains running plugin callbacks.
//
// Teardown (Unbind and destruction): task admission closes first (until the next Bind, no UI-thread task is
// queued and registerSettingsPage and registerLayoutPatch answer OL_ERR_UNAVAILABLE), queued tasks are
// cancelled and the running one waited out, the core hooks are withdrawn and the running ones waited out,
// calls that reach the backend are refused (OL_ERR_UNAVAILABLE) and the running ones waited out, and the
// host then drops everything it built, before the call returns. A call being waited out keeps the backend for
// the calls it makes itself. A teardown started from inside a table call or a backend function does not wait
// for it; once that teardown has returned, the outer call makes no further call on the retired backend
// (it answers OL_ERR_UNAVAILABLE where it needed one).
// A layout patch still queued for the UI thread is dropped with its task, also when another backend takes
// over: its handle is stale (removeLayoutPatch answers OL_ERR_STALE_HANDLE) and the plugin registers again.
// The host drops it in discardSessionUi. For a table without that slot (a structSize short of it) the core
// removes the settings pages and patches itself, on the UI thread: a teardown from another thread posts the
// removals there and waits up to kTeardownUiWait for them to start. If the UI thread does not get to them
// (it is blocked on the caller, or drops posts at session end), the call returns, what was built stays in
// the host and the posted task does nothing when it runs. No slot detaches a child layout.
//
// Locking: one std::mutex guards the records. No backend function, plugin
// callback, event sink, object map or config store is called while it is
// held: calls copy what they need, release the lock, then call out.
#pragma once

#include <openloader/api/plugin_call_gate.h>
#include <openloader/client/ui_ext.h>
#include <openloader/host/backend/ui_ext.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace openloader::ui_ext {

// A v1 panel or widget handle resolved to the host's id. owner is the
// plugin that created it (0 for stock panels and widgets). For a widget,
// panel is its panel's handle.
struct ObjectRef {
    uint64_t hostId = 0;
    uint64_t owner = 0;
    uint64_t panel = 0;
};

// A v1 overlay as the overlay service holds it.
struct OverlayRef {
    uint64_t handle = 0;
    uint64_t hostId = 0;
    uint64_t owner = 0;
    uint32_t layer = 0;    // OL_LAYER_*
    int32_t zOrder = 0;    // from its ol_overlay_desc
    int32_t enabled = 0;   // by its plugin
    std::string pluginId;
    std::string name;
};

struct ImageRef {
    uint64_t hostId = 0;
    uint64_t owner = 0;
    uint32_t width = 0;
    uint32_t height = 0;
};

// The v1 UI and overlay services' objects (bound by the composer).
class UiExtObjects {
public:
    virtual ~UiExtObjects() = default;
    [[nodiscard]] virtual bool panel(uint64_t handle, ObjectRef& out) noexcept = 0;
    [[nodiscard]] virtual bool widget(uint64_t handle, ObjectRef& out) noexcept = 0;
    [[nodiscard]] virtual bool overlay(uint64_t handle, OverlayRef& out) noexcept = 0;
    [[nodiscard]] virtual bool image(uint64_t handle, ImageRef& out) noexcept = 0;
    // Reverse lookups for ids the host reports; 0 = unknown.
    [[nodiscard]] virtual uint64_t panelForHost(uint64_t hostPanelId) noexcept = 0;
    [[nodiscard]] virtual uint64_t widgetForHost(uint64_t hostWidgetId) noexcept = 0;
    // Give a host panel (a child layout, owner = its plugin; a stock panel,
    // owner 0) a v1 ol_panel handle so ol_ui_api works on it. Idempotent per
    // host id. 0 on failure.
    [[nodiscard]] virtual uint64_t adoptPanel(uint64_t owner, uint64_t hostPanelId, const char* name) noexcept = 0;
    // Every plugin's overlays.
    [[nodiscard]] virtual bool listOverlays(std::vector<OverlayRef>& out) noexcept = 0;
};

// One typed value of a plugin's config table.
enum class ConfigType : uint32_t { Bool = 1, Int = 2, Float = 3, String = 4 };

struct ConfigValue {
    ConfigType type = ConfigType::Bool;
    bool b = false;
    int64_t i = 0;
    double f = 0.0;
    std::string s;
};

// The plugins' own config tables (api.h configGet* / configSet*).
class UiExtConfig {
public:
    virtual ~UiExtConfig() = default;
    // OL_OK, OL_ERR_NOT_FOUND when the key is unset.
    virtual ol_result get(uint64_t plugin, const std::string& key, ConfigValue& out) noexcept = 0;
    virtual ol_result set(uint64_t plugin, const std::string& key, const ConfigValue& value) noexcept = 0;
    // Writes all entries or none where the store can; this default stops at the first failing set.
    virtual ol_result setBatch(uint64_t owner, const std::vector<std::pair<std::string, ConfigValue>>& entries) noexcept {
        for (const auto& [key, value] : entries) {
            const ol_result rc = set(owner, key, value);
            if (rc != OL_OK) return rc;
        }
        return OL_OK;
    }
};

// Delivers OL_EVENT_SETTINGS_APPLIED, OL_EVENT_LAYOUT_PATCHED and
// OL_EVENT_OVERLAY_VISIBILITY. target is the plugin the event concerns
// (the settings page owner), 0 for every subscriber. header.sequence is
// left 0 for the core to stamp.
class UiExtEvents {
public:
    virtual ~UiExtEvents() = default;
    virtual void raise(uint64_t target, const ol_event* event) noexcept = 0;
};

// The core's limits [UI-10]: the documented minimums, raised by the host.
struct CoreLimits {
    uint32_t maxPanelsPerPlugin = 1024;
    uint32_t maxOverlaysPerPlugin = 256;
    uint32_t maxLayoutPatches = 256;
    uint32_t maxImageBytes = 8192u * 8192u * 4u;
    uint32_t maxImagesPerPlugin = 1024;
    uint32_t maxSettingsPerPage = 256;
    uint32_t maxTextSinkBytes = 65536;
};

// Ops in one layout patch, and settings choices, are bounded so a single
// call cannot ask the core for unbounded memory.
inline constexpr uint32_t kMaxOpsPerPatch = 4096;
inline constexpr uint32_t kMaxChoicesPerSetting = 1024;

// How long a teardown off the UI thread waits for that thread (see "Teardown" above).
inline constexpr std::chrono::milliseconds kTeardownUiWait {2000};

// '*' matches one path segment, '**' any number (zero included); a NULL
// pattern matches every path. Segments are separated by '/'.
[[nodiscard]] bool MatchWidgetPath(const char* pattern, const char* path) noexcept;

class UiExtService {
public:
    UiExtService();
    ~UiExtService();
    UiExtService(const UiExtService&) = delete;
    UiExtService& operator=(const UiExtService&) = delete;

    // ---- composition (attach thread) ----------------------------------------

    // Bind the host backend (NULL unbinds). Reads the host's limits, calls
    // backend->bindCore with the core hooks, then unbinds a backend bound
    // before. A backend with the same bindCore and userData as that one is the
    // same host: its hooks are replaced, not withdrawn.
    // OL_ERR_BAD_STRUCT_SIZE for a backend whose structSize does not reach
    // getLimits, OL_ERR_INVALID_ARG for a non-zero reserved field, else what
    // bindCore answers; a refused backend leaves the one bound before in place.
    // beforeBind runs once that one is gone and before the replacement serves
    // calls, so the replacement's UI thread (SetUiThread) is set there: the old
    // backend is torn down under its own. The event mask for the listeners and
    // hover providers already registered is posted there when Bind is not on it.
    ol_result Bind(const ol_ui_ext_backend* backend, void* userData,
                   const std::function<void()>& beforeBind = {}) noexcept;
    void Unbind() noexcept;
    [[nodiscard]] bool Bound() const noexcept;

    void SetObjects(UiExtObjects* objects) noexcept;
    void SetConfig(UiExtConfig* config) noexcept;
    void SetEvents(UiExtEvents* events) noexcept;
    // Names the page of a plugin that gave no title; unset or an empty name passes the host a NULL title.
    void SetOwnerNameResolver(std::function<std::string(uint64_t owner)> resolver) noexcept;
    // Once set, UI-thread calls elsewhere answer OL_ERR_WRONG_THREAD; post queues unload cleanup to that thread.
    void SetUiThread(std::thread::id id, std::function<void(std::function<void()>)> post);
    // The session phase (OL_PHASE_*; default OL_PHASE_RUNNING). During
    // OL_PHASE_ATTACH registerLayoutPatch may be called from any thread;
    // otherwise it is a UI-thread call like the rest.
    void SetPhase(uint32_t phase) noexcept;

    // Make this the instance the plugin table reaches (process-wide).
    void Install() noexcept;
    void Uninstall() noexcept;

    [[nodiscard]] const ol_ui_ext_api* Table() const noexcept { return &table_; }
    [[nodiscard]] const ol_ui_ext_core_hooks* Hooks() const noexcept;

    // Call before the plugin's unload export (see "Unload" above).
    void QuiescePlugin(ol_plugin plugin) noexcept;
    // For a plugin stopped after a fault: QuiescePlugin without the wait. No later listener, hover or settings call of
    // it starts and it registers nothing; PluginIdle says when the running ones are done.
    void ClosePlugin(ol_plugin plugin) noexcept;
    [[nodiscard]] bool PluginIdle(ol_plugin plugin) const noexcept;
    // Takes the plugin's settings pages out of the host (posted to the UI thread when called off it); idempotent.
    void RemovePluginPages(ol_plugin plugin) noexcept;
    // Told, on the leaving thread, when the last call of a closed plugin returns. Set before plugins register.
    void SetDrainedHook(std::function<void()> hook) { calls_.OnClosedIdle(std::move(hook)); }
    // Quiesces, then drops everything the plugin registered, newest first: listeners, hover
    // providers, settings pages, layout patches (the layouts are rebuilt),
    // overlay settings and child layout names.
    void OnPluginUnload(ol_plugin plugin) noexcept;

    // Host side: the user showed or hid an overlay in the settings' overlay
    // list. Raises OL_EVENT_OVERLAY_VISIBILITY on a change.
    void SetOverlayUserVisible(ol_overlay overlay, bool visible) noexcept;

    [[nodiscard]] CoreLimits Limits() const noexcept;
    [[nodiscard]] size_t PatchCount() const noexcept;
    [[nodiscard]] size_t ListenerCount() const noexcept;
    [[nodiscard]] size_t HoverProviderCount() const noexcept;
    [[nodiscard]] size_t SettingsPageCount() const noexcept;

    // ---- the plugin table ----------------------------------------------------

    ol_result GetLimits(ol_plugin self, ol_uix_limits* out) noexcept;
    ol_result CanAttachToStockPanel(ol_plugin self, uint32_t stockPanel) noexcept;
    ol_result AttachChildLayout(ol_plugin self, const ol_uix_child_layout_desc* desc, ol_panel* outPanel) noexcept;
    ol_result GetStockPanel(ol_plugin self, uint32_t stockPanel, ol_panel* outPanel) noexcept;
    ol_result RegisterLayoutPatch(ol_plugin self, const ol_uix_layout_patch_desc* desc,
                                  ol_layout_patch* outPatch) noexcept;
    ol_result RemoveLayoutPatch(ol_plugin self, ol_layout_patch patch) noexcept;
    ol_result SetWidgetOpacity(ol_plugin self, ol_widget widget, float opacity) noexcept;
    ol_result SetWidgetScale(ol_plugin self, ol_widget widget, float scale) noexcept;
    ol_result SetWidgetFrame(ol_plugin self, ol_widget widget, uint32_t frame) noexcept;
    ol_result SelectTab(ol_plugin self, ol_widget tabStrip, uint32_t index) noexcept;
    ol_result SetTabEnabled(ol_plugin self, ol_widget tabStrip, uint32_t index, int32_t enabled) noexcept;
    ol_result GetSelectedTab(ol_plugin self, ol_widget tabStrip, uint32_t* outIndex) noexcept;
    ol_result HitTestAll(ol_plugin self, int32_t x, int32_t y, ol_widget* out, uint32_t capacity,
                         uint32_t* outCount) noexcept;
    ol_result GetWidgetPath(ol_plugin self, ol_widget widget, char* buffer, size_t capacity,
                            size_t* outLength) noexcept;
    ol_result SetPanelFlags(ol_plugin self, ol_panel panel, uint32_t flags, uint32_t mask) noexcept;
    ol_result AddWidgetListener(ol_plugin self, const ol_uix_widget_listener_desc* desc,
                                ol_widget_listener* outListener) noexcept;
    ol_result RemoveWidgetListener(ol_plugin self, ol_widget_listener listener) noexcept;
    ol_result AddHoverTextProvider(ol_plugin self, const char* panel, const char* pathPattern, int32_t priority,
                                   ol_uix_hover_fn callback, void* userData, ol_hover_provider* outProvider) noexcept;
    ol_result RemoveHoverTextProvider(ol_plugin self, ol_hover_provider provider) noexcept;
    ol_result GetDrawApi(ol_plugin self, const ol_uix_draw_api** outApi) noexcept;
    ol_result SetOverlayExt(ol_plugin self, ol_overlay overlay, const ol_uix_overlay_ext* ext) noexcept;
    ol_result SetOverlayOrder(ol_plugin self, ol_overlay overlay, int32_t zOrder) noexcept;
    ol_result EnumOverlays(ol_plugin self, ol_uix_overlay_info* out, uint32_t capacity, uint32_t* outCount) noexcept;
    ol_result UpdateImage(ol_plugin self, ol_image image, const uint32_t* pixels) noexcept;
    ol_result RegisterSettingsPage(ol_plugin self, const ol_uix_settings_page_desc* desc,
                                   ol_settings_page* outPage) noexcept;
    ol_result RemoveSettingsPage(ol_plugin self, ol_settings_page page) noexcept;
    ol_result OpenSettingsPage(ol_plugin self, ol_settings_page page) noexcept;

    // ---- core hooks (called by the host) ------------------------------------

    void OnWidgetEvent(const ol_ui_ext_be_widget_event* event) noexcept;
    uint32_t OnHoverText(const char* panelName, const char* path, uint64_t widgetId,
                         const ol_uix_text_sink* text) noexcept;
    // APPLY with a key stages it (a refusal drops the batch), key NULL writes the batch and raises the event; RESET writes at once.
    // Both answer OL_ERR_STALE_HANDLE for a closed plugin; its unload waits out a running one.
    ol_result OnSettingsAction(uint64_t pageId, uint32_t action, const char* key, const char* valueText) noexcept;
    ol_result OnSettingValue(uint64_t pageId, const char* key, const ol_uix_text_sink* valueText) noexcept;

private:
    struct OpStore {
        uint32_t kind = 0;
        std::string path, parent, property, value;
        bool hasParent = false, hasProperty = false, hasValue = false;
        ol_rect rect {};
    };
    struct PatchRecord {
        uint64_t handle = 0;
        uint64_t owner = 0;
        uint64_t seq = 0;
        int32_t priority = 0;
        uint32_t flags = 0;
        std::string layout;
        std::vector<OpStore> ops;
        bool committed = false; // passed its checks: part of the merged list
        bool inHost = false;    // setLayoutOps ran or is running with it
    };
    struct LayoutState {
        bool applying = false;
        uint32_t failed = 0; // failed ops of the list the host holds now
    };
    struct ListenerRecord {
        uint64_t handle = 0;
        uint64_t owner = 0;
        uint32_t mask = 0;
        bool anyPanel = true, anyPath = true;
        std::string panel, pattern;
        ol_uix_widget_fn callback = nullptr;
        void* userData = nullptr;
    };
    struct HoverRecord {
        uint64_t handle = 0;
        uint64_t owner = 0;
        uint64_t seq = 0;
        int32_t priority = 0;
        bool anyPanel = true, anyPath = true;
        std::string panel, pattern;
        ol_uix_hover_fn callback = nullptr;
        void* userData = nullptr;
    };
    struct OverlayExtRecord {
        uint64_t owner = 0;
        uint32_t flags = 0;
        uint64_t anchorPanel = 0;
        std::string label;
        bool hasOrder = false;
        int32_t zOrder = 0;
        bool userVisible = true;
    };
    struct SettingStore {
        uint32_t kind = 0;
        uint32_t flags = 0;
        std::string key, label, help, defaultValue;
        bool hasHelp = false, hasDefault = false;
        double minValue = 0, maxValue = 0, step = 0;
        std::vector<std::string> choices, choiceLabels;
    };
    struct PageRecord {
        uint64_t handle = 0;
        uint64_t owner = 0;
        std::string title;
        bool hasTitle = false;
        std::vector<SettingStore> settings;
        std::vector<std::pair<std::string, ConfigValue>> pendingWrites; // applied, not yet written
        bool inHost = false; // addSettingsPage ran or is running
    };
    // Shared with every task posted to the UI thread. A running task holds the mutex, so teardown
    // waits it out; one still queued then finds its generation over.
    struct PostedTasks {
        std::recursive_mutex mutex;
        std::atomic<uint64_t> generation {0};
        UiExtService* service = nullptr;
    };
    struct Snapshot {
        // Held while bound is true: this backend's teardown waits until the snapshot goes.
        std::unique_ptr<api::PluginCallGate::Call> inFlight;
        bool bound = false;
        ol_ui_ext_backend be {}; // zero past the host's structSize
        void* userData = nullptr;
        uint64_t binding = 0; // binding_ when taken; see Live
        UiExtObjects* objects = nullptr;
        UiExtConfig* config = nullptr;
        UiExtEvents* events = nullptr;
        std::function<std::string(uint64_t)> ownerName;
    };

    [[nodiscard]] Snapshot Take() noexcept;
    // False once that binding's teardown has returned. A backend call can run one on this thread, so ask
    // before calling the same table again.
    [[nodiscard]] bool Live(uint64_t binding) const noexcept;
    [[nodiscard]] bool OnUiThread() const noexcept;
    [[nodiscard]] bool OnUiThreadOrAttach() const noexcept;
    [[nodiscard]] uint64_t NextHandle();
    ol_result ResolveWidget(const Snapshot& s, ol_widget widget, uint64_t& hostId) noexcept;
    ol_result ApplyLayout(const Snapshot& s, const std::string& layout, const PatchRecord* adding,
                          uint64_t removing, uint32_t& failed, bool addingAlone = false);
    void RaiseLayoutEvent(const Snapshot& s, const std::string& layout, uint32_t patchCount, uint32_t failed);
    void RefreshEventMask();
    // UI thread: adds a registered page to the host unless it has it already; a refused page is dropped.
    ol_result ShowPage(uint64_t pageId) noexcept;
    // UI thread: applies a registered patch unless it is applied already; a refused patch is dropped.
    ol_result CommitPatch(uint64_t patchId) noexcept;
    // Unbind; keepHostHooks when the host holds a replacement's hooks by now, which stay.
    void TearDown(bool keepHostHooks) noexcept;
    // Teardown: takes the core hooks back from the host and waits out the running ones.
    void WithdrawHooks(bool keepHostHooks) noexcept;
    // Teardown: has the host drop what it built for this service.
    void DiscardHostUi() noexcept;
    // Teardown: runs work on the UI thread, or not at all, within kTeardownUiWait.
    void RunOnUiAndWait(const std::function<void()>& work) noexcept;
    // Queues a task for the UI thread; dropped once the service is unbound.
    void PostToUi(std::function<void(UiExtService&)> task);
    void CleanUpHost(const std::vector<uint64_t>& pageIds, const std::vector<std::string>& layouts) noexcept;
    // CleanUpHost now on the UI thread, else posted to it.
    void CleanUpHostOnUi(const std::vector<uint64_t>& pageIds, const std::vector<std::string>& layouts);
    // With mutex_ held: drops the owner's page records; returns the host removals now owed, newest first.
    [[nodiscard]] std::vector<uint64_t> DropPages(uint64_t owner);
    void RaiseSettingsEvent(const Snapshot& s, uint64_t page, uint64_t owner, uint32_t action, uint32_t changed);
    // Parses valueText for the setting and checks its range.
    static ol_result ParseFor(const SettingStore& setting, const char* valueText, ConfigValue& out);
    // Refuses a stored value of another type; differs says whether writing value would change the table.
    static ol_result CompareStored(const Snapshot& s, uint64_t owner, const SettingStore& setting,
                                   const ConfigValue& value, bool& differs);
    // Checks one applied value and puts it in page.pendingWrites.
    static ol_result StageSetting(const Snapshot& s, PageRecord& page, const char* key, const char* valueText);

    mutable std::mutex mutex_;
    bool bound_ = false;
    bool admitting_ = false; // new UI-thread work is accepted: bound and not tearing down
    std::thread::id closer_ {}; // the thread tearing down: no new calls into the backend while set
    uint64_t binding_ = 0;   // counts the binds; keys direct_
    ol_ui_ext_backend backend_ {};
    void* userData_ = nullptr;
    UiExtObjects* objects_ = nullptr;
    UiExtConfig* config_ = nullptr;
    UiExtEvents* events_ = nullptr;
    std::function<std::string(uint64_t)> ownerName_;
    std::thread::id uiThread_ {};
    std::function<void(std::function<void()>)> postToUi_;
    uint32_t phase_ = OL_PHASE_RUNNING;
    CoreLimits limits_ {};
    uint64_t nextHandle_ = 1;
    uint64_t nextSeq_ = 1;

    std::map<std::string, uint64_t> childNames_; // child layout name -> owner
    std::map<uint64_t, uint32_t> childCounts_;   // owner -> child layouts
    std::map<uint32_t, uint64_t> stockPanels_;   // OL_STOCK_PANEL_* -> handle
    std::vector<PatchRecord> patches_;
    std::map<std::string, LayoutState> layouts_;
    std::vector<ListenerRecord> listeners_;
    std::vector<HoverRecord> hovers_;
    std::map<uint64_t, OverlayExtRecord> overlayExt_;
    std::vector<PageRecord> pages_;
    // Host removals still owed for records already gone.
    std::vector<uint64_t> pendingPageRemovals_;
    std::vector<std::string> pendingLayouts_;
    uintptr_t hookContext_ = 0; // what bindCore got; 0 = no hooks handed over
    uint32_t sentMask_ = 0;
    int32_t sentHover_ = 0;

    ol_ui_ext_api table_ {};
    api::PluginCallGate calls_;
    api::PluginCallGate direct_; // threads holding a bound Snapshot, by binding_
    std::shared_ptr<PostedTasks> posted_ = std::make_shared<PostedTasks>();
};

} // namespace openloader::ui_ext
