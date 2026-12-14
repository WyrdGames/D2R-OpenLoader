/* SPDX-License-Identifier: LGPL-3.0-or-later */
// UI-ext service: see ui_ext_service.h.
#include <openloader/ui_ext/ui_ext_service.h>

#include "settings_value.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstring>
#include <map>
#include <new>
#include <optional>
#include <string_view>
#include <utility>

namespace openloader::ui_ext {

namespace {

std::atomic<UiExtService*> g_current {nullptr};

constexpr uint32_t kMinStructSize = 4;
constexpr uint32_t kPanelFlagMask = OL_UIX_PANEL_BLOCK_HOVER | OL_UIX_PANEL_BLOCK_WORLD | OL_UIX_PANEL_CONTROLLER_NAV;
constexpr uint32_t kSettingFlagMask = OL_SETTING_FLAG_RESTART | OL_SETTING_FLAG_ADVANCED | OL_SETTING_FLAG_READONLY;
constexpr uint32_t kMaxLayer = OL_LAYER_PANEL;

bool validStockPanel(uint32_t p) noexcept { return p >= OL_STOCK_PANEL_INVENTORY && p <= OL_STOCK_PANEL_HUD; }

bool nonEmpty(const char* s) noexcept { return s != nullptr && s[0] != '\0'; }

template <class F>
ol_result guarded(F&& body) noexcept {
    try {
        return body();
    } catch (const std::bad_alloc&) {
        return OL_ERR_LIMIT;
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
}

template <class T>
T readElement(const T* base, uint32_t stride, uint32_t i) noexcept {
    T v {};
    const auto* p = reinterpret_cast<const unsigned char*>(base) + static_cast<size_t>(i) * stride;
    std::memcpy(static_cast<void*>(&v), p, std::min<size_t>(stride, sizeof(T)));
    return v;
}

template <class T>
void copyStructOut(T* out, T value) noexcept {
    const uint32_t n = std::min<uint32_t>(out->structSize, static_cast<uint32_t>(sizeof(T)));
    value.structSize = n;
    std::memcpy(static_cast<void*>(out), &value, n);
}

template <size_t N>
void copyText(char (&dst)[N], const std::string& src) noexcept {
    std::memset(dst, 0, N);
    size_t n = std::min(src.size(), N - 1);
    while (n > 0 && n < src.size() && (static_cast<unsigned char>(src[n]) & 0xC0u) == 0x80u) --n;
    std::memcpy(dst, src.data(), n);
}

// Clears a "busy" flag when the scope ends, exception or not.
struct ApplyingReset {
    std::mutex& mutex;
    bool& flag;
    ~ApplyingReset() {
        std::lock_guard lock(mutex);
        flag = false;
    }
};

UiExtService* current() noexcept { return g_current.load(std::memory_order_acquire); }

// ---- plugin table entries -------------------------------------------------

#define OL_UIX_ENTRY(call) \
    do { auto* c = current(); return c ? c->call : OL_ERR_UNAVAILABLE; } while (0)

ol_result OL_CALL GetLimitsEntry(ol_plugin s, ol_uix_limits* o) OL_NOEXCEPT_TYPE {
    auto* c = current();
    if (c != nullptr) return c->GetLimits(s, o);
    // No service installed: the documented minimums still hold.
    if (o == nullptr) return OL_ERR_INVALID_ARG;
    if (o->structSize < kMinStructSize) return OL_ERR_BAD_STRUCT_SIZE;
    const CoreLimits l;
    ol_uix_limits v {};
    v.maxPanelsPerPlugin = l.maxPanelsPerPlugin;
    v.maxOverlaysPerPlugin = l.maxOverlaysPerPlugin;
    v.maxLayoutPatches = l.maxLayoutPatches;
    v.maxImageBytes = l.maxImageBytes;
    v.maxImagesPerPlugin = l.maxImagesPerPlugin;
    v.maxSettingsPerPage = l.maxSettingsPerPage;
    v.maxTextSinkBytes = l.maxTextSinkBytes;
    copyStructOut(o, v);
    return OL_OK;
}
ol_result OL_CALL CanAttachEntry(ol_plugin s, uint32_t p) OL_NOEXCEPT_TYPE { OL_UIX_ENTRY(CanAttachToStockPanel(s, p)); }
ol_result OL_CALL AttachChildEntry(ol_plugin s, const ol_uix_child_layout_desc* d, ol_panel* o) OL_NOEXCEPT_TYPE {
    OL_UIX_ENTRY(AttachChildLayout(s, d, o));
}
ol_result OL_CALL GetStockPanelEntry(ol_plugin s, uint32_t p, ol_panel* o) OL_NOEXCEPT_TYPE {
    OL_UIX_ENTRY(GetStockPanel(s, p, o));
}
ol_result OL_CALL RegisterPatchEntry(ol_plugin s, const ol_uix_layout_patch_desc* d, ol_layout_patch* o) OL_NOEXCEPT_TYPE {
    OL_UIX_ENTRY(RegisterLayoutPatch(s, d, o));
}
ol_result OL_CALL RemovePatchEntry(ol_plugin s, ol_layout_patch p) OL_NOEXCEPT_TYPE { OL_UIX_ENTRY(RemoveLayoutPatch(s, p)); }
ol_result OL_CALL OpacityEntry(ol_plugin s, ol_widget w, float v) OL_NOEXCEPT_TYPE { OL_UIX_ENTRY(SetWidgetOpacity(s, w, v)); }
ol_result OL_CALL ScaleEntry(ol_plugin s, ol_widget w, float v) OL_NOEXCEPT_TYPE { OL_UIX_ENTRY(SetWidgetScale(s, w, v)); }
ol_result OL_CALL FrameEntry(ol_plugin s, ol_widget w, uint32_t f) OL_NOEXCEPT_TYPE { OL_UIX_ENTRY(SetWidgetFrame(s, w, f)); }
ol_result OL_CALL SelectTabEntry(ol_plugin s, ol_widget w, uint32_t i) OL_NOEXCEPT_TYPE { OL_UIX_ENTRY(SelectTab(s, w, i)); }
ol_result OL_CALL TabEnabledEntry(ol_plugin s, ol_widget w, uint32_t i, int32_t e) OL_NOEXCEPT_TYPE {
    OL_UIX_ENTRY(SetTabEnabled(s, w, i, e));
}
ol_result OL_CALL SelectedTabEntry(ol_plugin s, ol_widget w, uint32_t* o) OL_NOEXCEPT_TYPE { OL_UIX_ENTRY(GetSelectedTab(s, w, o)); }
ol_result OL_CALL HitTestAllEntry(ol_plugin s, int32_t x, int32_t y, ol_widget* o, uint32_t cap, uint32_t* n) OL_NOEXCEPT_TYPE {
    OL_UIX_ENTRY(HitTestAll(s, x, y, o, cap, n));
}
ol_result OL_CALL WidgetPathEntry(ol_plugin s, ol_widget w, char* b, size_t cap, size_t* n) OL_NOEXCEPT_TYPE {
    OL_UIX_ENTRY(GetWidgetPath(s, w, b, cap, n));
}
ol_result OL_CALL PanelFlagsEntry(ol_plugin s, ol_panel p, uint32_t f, uint32_t m) OL_NOEXCEPT_TYPE {
    OL_UIX_ENTRY(SetPanelFlags(s, p, f, m));
}
ol_result OL_CALL AddListenerEntry(ol_plugin s, const ol_uix_widget_listener_desc* d, ol_widget_listener* o) OL_NOEXCEPT_TYPE {
    OL_UIX_ENTRY(AddWidgetListener(s, d, o));
}
ol_result OL_CALL RemoveListenerEntry(ol_plugin s, ol_widget_listener l) OL_NOEXCEPT_TYPE { OL_UIX_ENTRY(RemoveWidgetListener(s, l)); }
ol_result OL_CALL AddHoverEntry(ol_plugin s, const char* panel, const char* pattern, int32_t prio, ol_uix_hover_fn cb,
                                void* ud, ol_hover_provider* o) OL_NOEXCEPT_TYPE {
    OL_UIX_ENTRY(AddHoverTextProvider(s, panel, pattern, prio, cb, ud, o));
}
ol_result OL_CALL RemoveHoverEntry(ol_plugin s, ol_hover_provider p) OL_NOEXCEPT_TYPE { OL_UIX_ENTRY(RemoveHoverTextProvider(s, p)); }
ol_result OL_CALL DrawApiEntry(ol_plugin s, const ol_uix_draw_api** o) OL_NOEXCEPT_TYPE { OL_UIX_ENTRY(GetDrawApi(s, o)); }
ol_result OL_CALL OverlayExtEntry(ol_plugin s, ol_overlay ov, const ol_uix_overlay_ext* e) OL_NOEXCEPT_TYPE {
    OL_UIX_ENTRY(SetOverlayExt(s, ov, e));
}
ol_result OL_CALL OverlayOrderEntry(ol_plugin s, ol_overlay ov, int32_t z) OL_NOEXCEPT_TYPE { OL_UIX_ENTRY(SetOverlayOrder(s, ov, z)); }
ol_result OL_CALL EnumOverlaysEntry(ol_plugin s, ol_uix_overlay_info* o, uint32_t cap, uint32_t* n) OL_NOEXCEPT_TYPE {
    OL_UIX_ENTRY(EnumOverlays(s, o, cap, n));
}
ol_result OL_CALL UpdateImageEntry(ol_plugin s, ol_image i, const uint32_t* p) OL_NOEXCEPT_TYPE { OL_UIX_ENTRY(UpdateImage(s, i, p)); }
ol_result OL_CALL RegisterPageEntry(ol_plugin s, const ol_uix_settings_page_desc* d, ol_settings_page* o) OL_NOEXCEPT_TYPE {
    OL_UIX_ENTRY(RegisterSettingsPage(s, d, o));
}
ol_result OL_CALL RemovePageEntry(ol_plugin s, ol_settings_page p) OL_NOEXCEPT_TYPE { OL_UIX_ENTRY(RemoveSettingsPage(s, p)); }
ol_result OL_CALL OpenPageEntry(ol_plugin s, ol_settings_page p) OL_NOEXCEPT_TYPE { OL_UIX_ENTRY(OpenSettingsPage(s, p)); }

#undef OL_UIX_ENTRY

// ---- core hooks -------------------------------------------------------------

// The context a backend gets is a number, not the service, and the hook table is static: a host that
// calls after the hooks are withdrawn finds nothing. Never destroyed, for hosts that call at exit.
struct HookContexts {
    std::mutex mutex;
    std::map<uintptr_t, UiExtService*> bound;
    uintptr_t next = 1;
    api::PluginCallGate running; // hook calls, by context
};

HookContexts& hookContexts() {
    static HookContexts* contexts = new HookContexts;
    return *contexts;
}

uintptr_t openHookContext(UiExtService* service) {
    HookContexts& c = hookContexts();
    std::lock_guard lock(c.mutex);
    c.bound.emplace(c.next, service);
    return c.next++;
}

// Refuses later calls of the context and waits out the running ones.
void closeHookContext(uintptr_t context) noexcept {
    HookContexts& c = hookContexts();
    c.running.Close(context);
    c.running.Drain(context);
    std::lock_guard lock(c.mutex);
    c.bound.erase(context);
}

template <class R, class F>
R inHook(void* context, R gone, F&& body) noexcept {
    try {
        HookContexts& c = hookContexts();
        const auto key = reinterpret_cast<uintptr_t>(context);
        const api::PluginCallGate::Call call(c.running, key);
        if (!call) return gone;
        UiExtService* service = nullptr;
        {
            std::lock_guard lock(c.mutex);
            if (auto it = c.bound.find(key); it != c.bound.end()) service = it->second;
        }
        return service != nullptr ? body(*service) : gone;
    } catch (...) {
        return gone;
    }
}

void OL_CALL WidgetEventHook(const ol_ui_ext_be_widget_event* e, void* ctx) OL_NOEXCEPT_TYPE {
    (void)inHook(ctx, 0, [&](UiExtService& service) {
        service.OnWidgetEvent(e);
        return 0;
    });
}
uint32_t OL_CALL HoverTextHook(const char* panel, const char* path, uint64_t widget, const ol_uix_text_sink* text,
                               void* ctx) OL_NOEXCEPT_TYPE {
    return inHook(ctx, static_cast<uint32_t>(OL_DECIDE_PASS), [&](UiExtService& service) {
        return service.OnHoverText(panel, path, widget, text);
    });
}
ol_result OL_CALL SettingsActionHook(uint64_t page, uint32_t action, const char* key, const char* value,
                                     void* ctx) OL_NOEXCEPT_TYPE {
    return inHook(ctx, static_cast<ol_result>(OL_ERR_UNAVAILABLE), [&](UiExtService& service) {
        return service.OnSettingsAction(page, action, key, value);
    });
}
ol_result OL_CALL SettingValueHook(uint64_t page, const char* key, const ol_uix_text_sink* text,
                                   void* ctx) OL_NOEXCEPT_TYPE {
    return inHook(ctx, static_cast<ol_result>(OL_ERR_UNAVAILABLE), [&](UiExtService& service) {
        return service.OnSettingValue(page, key, text);
    });
}

const ol_ui_ext_core_hooks kCoreHooks = {
    OL_UI_EXT_CORE_HOOKS_V1_SIZE, 0, WidgetEventHook, HoverTextHook, SettingsActionHook, SettingValueHook,
};

bool validSink(const ol_uix_text_sink* sink) noexcept {
    return sink != nullptr && sink->structSize >= OL_UIX_TEXT_SINK_V1_SIZE && sink->append != nullptr;
}

} // namespace

// ---- path patterns --------------------------------------------------------------

namespace {

std::vector<std::string_view> splitPath(std::string_view p) {
    std::vector<std::string_view> out;
    size_t start = 0;
    while (start <= p.size()) {
        const size_t slash = p.find('/', start);
        const size_t end = slash == std::string_view::npos ? p.size() : slash;
        if (end > start) out.push_back(p.substr(start, end - start));
        if (slash == std::string_view::npos) break;
        start = slash + 1;
    }
    return out;
}

bool matchSegments(const std::vector<std::string_view>& pat, size_t pi, const std::vector<std::string_view>& path,
                   size_t si) {
    while (pi < pat.size()) {
        if (pat[pi] == "**") {
            // Collapse runs of '**', then try every split point.
            while (pi < pat.size() && pat[pi] == "**") ++pi;
            if (pi == pat.size()) return true;
            for (size_t k = si; k <= path.size(); ++k) {
                if (matchSegments(pat, pi, path, k)) return true;
            }
            return false;
        }
        if (si >= path.size()) return false;
        if (pat[pi] != "*" && pat[pi] != path[si]) return false;
        ++pi;
        ++si;
    }
    return si == path.size();
}

} // namespace

bool MatchWidgetPath(const char* pattern, const char* path) noexcept {
    if (pattern == nullptr) return true;
    if (path == nullptr) return false;
    try {
        return matchSegments(splitPath(pattern), 0, splitPath(path), 0);
    } catch (...) {
        return false;
    }
}

// ---- construction and composition ---------------------------------------------

UiExtService::UiExtService() {
    table_.structSize = OL_UI_EXT_API_V1_SIZE;
    table_.version = OL_UI_EXT_VERSION;
    table_.getLimits = GetLimitsEntry;
    table_.canAttachToStockPanel = CanAttachEntry;
    table_.attachChildLayout = AttachChildEntry;
    table_.getStockPanel = GetStockPanelEntry;
    table_.registerLayoutPatch = RegisterPatchEntry;
    table_.removeLayoutPatch = RemovePatchEntry;
    table_.setWidgetOpacity = OpacityEntry;
    table_.setWidgetScale = ScaleEntry;
    table_.setWidgetFrame = FrameEntry;
    table_.selectTab = SelectTabEntry;
    table_.setTabEnabled = TabEnabledEntry;
    table_.getSelectedTab = SelectedTabEntry;
    table_.hitTestAll = HitTestAllEntry;
    table_.getWidgetPath = WidgetPathEntry;
    table_.setPanelFlags = PanelFlagsEntry;
    table_.addWidgetListener = AddListenerEntry;
    table_.removeWidgetListener = RemoveListenerEntry;
    table_.addHoverTextProvider = AddHoverEntry;
    table_.removeHoverTextProvider = RemoveHoverEntry;
    table_.getDrawApi = DrawApiEntry;
    table_.setOverlayExt = OverlayExtEntry;
    table_.setOverlayOrder = OverlayOrderEntry;
    table_.enumOverlays = EnumOverlaysEntry;
    table_.updateImage = UpdateImageEntry;
    table_.registerSettingsPage = RegisterPageEntry;
    table_.removeSettingsPage = RemovePageEntry;
    table_.openSettingsPage = OpenPageEntry;
    posted_->service = this;
}

UiExtService::~UiExtService() {
    Uninstall();
    Unbind();
}

const ol_ui_ext_core_hooks* UiExtService::Hooks() const noexcept { return &kCoreHooks; }

void UiExtService::PostToUi(std::function<void(UiExtService&)> task) {
    std::function<void(std::function<void()>)> post;
    uint64_t generation = 0;
    {
        // One step with Unbind's close: a task is either refused or in the generation Unbind ends.
        std::lock_guard lock(mutex_);
        if (!admitting_) return;
        post = postToUi_;
        generation = posted_->generation.load();
    }
    if (!post) return;
    post([posted = posted_, generation, task = std::move(task)] {
        std::lock_guard lock(posted->mutex);
        if (posted->service != nullptr && posted->generation.load() == generation) task(*posted->service);
    });
}

ol_result UiExtService::Bind(const ol_ui_ext_backend* backend, void* userData,
                             const std::function<void()>& beforeBind) noexcept {
    if (backend == nullptr) {
        Unbind();
        return OL_OK;
    }
    constexpr uint32_t kMinBackend =
        static_cast<uint32_t>(offsetof(ol_ui_ext_backend, getLimits) + sizeof(void (*)(void)));
    if (backend->structSize < kMinBackend) return OL_ERR_BAD_STRUCT_SIZE;
    if (backend->reserved != 0) return OL_ERR_INVALID_ARG;

    // Only slots the host's structSize covers whole: half a pointer is not a function.
    constexpr size_t kFirstSlot = offsetof(ol_ui_ext_backend, bindCore);
    constexpr size_t kSlot = sizeof(void (*)(void));
    static_assert((sizeof(ol_ui_ext_backend) - kFirstSlot) % kSlot == 0, "the table is slots from bindCore on");
    size_t covered = std::min<size_t>(backend->structSize, sizeof(ol_ui_ext_backend));
    covered -= (covered - kFirstSlot) % kSlot;
    ol_ui_ext_backend copy {};
    std::memcpy(&copy, backend, covered);
    copy.structSize = static_cast<uint32_t>(covered);

    CoreLimits limits;
    if (copy.getLimits != nullptr) {
        ol_uix_limits host {};
        host.structSize = sizeof(host);
        if (copy.getLimits(&host, userData) == OL_OK) {
            // The host may raise a documented minimum, never lower it.
            limits.maxPanelsPerPlugin = std::max(limits.maxPanelsPerPlugin, host.maxPanelsPerPlugin);
            limits.maxOverlaysPerPlugin = std::max(limits.maxOverlaysPerPlugin, host.maxOverlaysPerPlugin);
            limits.maxLayoutPatches = std::max(limits.maxLayoutPatches, host.maxLayoutPatches);
            limits.maxSettingsPerPage = std::max(limits.maxSettingsPerPage, host.maxSettingsPerPage);
            limits.maxTextSinkBytes = std::max(limits.maxTextSinkBytes, host.maxTextSinkBytes);
            if (host.maxImageBytes != 0) limits.maxImageBytes = host.maxImageBytes;
            if (host.maxImagesPerPlugin != 0) limits.maxImagesPerPlugin = host.maxImagesPerPlugin;
        }
    }
    // The hooks go over while the host bound before is still up, so a refusal changes nothing.
    uintptr_t context = 0;
    if (copy.bindCore != nullptr) {
        const ol_result rc = guarded([&]() -> ol_result {
            context = openHookContext(this);
            return copy.bindCore(&kCoreHooks, reinterpret_cast<void*>(context), userData);
        });
        if (rc != OL_OK) {
            if (context != 0) closeHookContext(context);
            return rc;
        }
    }
    bool sameHost = false;
    {
        std::lock_guard lock(mutex_);
        sameHost = context != 0 && hookContext_ != 0 && backend_.bindCore == copy.bindCore && userData_ == userData;
    }
    // The host bound before gets its hooks and UI back.
    TearDown(sameHost);
    if (beforeBind) {
        const ol_result rc = guarded([&]() -> ol_result {
            beforeBind();
            return OL_OK;
        });
        if (rc != OL_OK) {
            if (context != 0) {
                (void)copy.bindCore(nullptr, nullptr, userData);
                closeHookContext(context);
            }
            return rc;
        }
    }
    {
        std::lock_guard lock(mutex_);
        hookContext_ = context;
        backend_ = copy;
        userData_ = userData;
        ++binding_;
        bound_ = true;
        admitting_ = true;
        limits_ = limits;
        sentMask_ = 0;
        sentHover_ = 0;
    }
    // Registered listeners and providers: the new backend hears of them on its UI thread.
    if (OnUiThread()) {
        RefreshEventMask();
    } else {
        PostToUi([](UiExtService& service) { service.RefreshEventMask(); });
    }
    return OL_OK;
}

void UiExtService::Unbind() noexcept { TearDown(false); }

void UiExtService::TearDown(bool keepHostHooks) noexcept {
    {
        // Closed before the drain: nothing registered from here on can reach this backend.
        std::lock_guard lock(mutex_);
        admitting_ = false;
        ++posted_->generation;
    }
    {
        // A posted task that is running finishes here; one still queued does nothing.
        std::lock_guard lock(posted_->mutex);
    }
    WithdrawHooks(keepHostHooks);
    // After the hooks, so a callback running in one keeps the backend to its end. Drain skips this thread's
    // own calls: a teardown from inside one does not wait for itself.
    uint64_t binding = 0;
    {
        std::lock_guard lock(mutex_);
        closer_ = std::this_thread::get_id();
        binding = binding_;
    }
    direct_.Drain(binding);
    DiscardHostUi();
    std::lock_guard lock(mutex_);
    closer_ = {};
    // A patch still waiting for the UI thread lost its task above: its handle goes with it.
    std::erase_if(patches_, [](const PatchRecord& p) { return !p.committed; });
    backend_ = ol_ui_ext_backend {};
    userData_ = nullptr;
    bound_ = false;
    limits_ = CoreLimits {};
}

void UiExtService::WithdrawHooks(bool keepHostHooks) noexcept {
    uintptr_t context = 0;
    ol_ui_ext_backend be {};
    void* userData = nullptr;
    {
        std::lock_guard lock(mutex_);
        context = std::exchange(hookContext_, 0);
        be = backend_;
        userData = userData_;
    }
    if (context == 0) return;
    if (be.bindCore != nullptr && !keepHostHooks) (void)be.bindCore(nullptr, nullptr, userData);
    closeHookContext(context);
}

void UiExtService::DiscardHostUi() noexcept {
    const bool onUi = OnUiThread();
    ol_ui_ext_backend be {};
    void* userData = nullptr;
    std::vector<uint64_t> pageIds;
    std::vector<std::string> layouts;
    bool reporting = false;
    uint64_t binding = 0;
    try {
        std::lock_guard lock(mutex_);
        if (!bound_) return;
        binding = binding_;
        be = backend_;
        userData = userData_;
        // What a cancelled task would have removed, then everything still shown.
        pageIds.swap(pendingPageRemovals_);
        layouts.swap(pendingLayouts_);
        for (auto it = pages_.rbegin(); it != pages_.rend(); ++it) {
            if (it->inHost) pageIds.push_back(it->handle);
            it->inHost = false;
        }
        for (const auto& p : patches_) {
            if (p.inHost) layouts.push_back(p.layout);
        }
        std::sort(layouts.begin(), layouts.end());
        layouts.erase(std::unique(layouts.begin(), layouts.end()), layouts.end());
        reporting = sentMask_ != 0 || sentHover_ != 0;
        sentMask_ = 0;
        sentHover_ = 0;
    } catch (...) {
    }
    const bool anything = !pageIds.empty() || !layouts.empty() || reporting;
    // Any of these calls can run a teardown of its own, which finishes the job; this one then stops.
    const auto remove = [this, binding, be, userData, pageIds = std::move(pageIds), layouts = std::move(layouts),
                         reporting] {
        if (be.removeSettingsPage != nullptr) {
            for (const uint64_t id : pageIds) {
                if (!Live(binding)) return;
                (void)be.removeSettingsPage(id, userData);
            }
        }
        if (be.setLayoutOps != nullptr) {
            for (const auto& layout : layouts) {
                if (!Live(binding)) return;
                uint32_t failed = 0;
                (void)be.setLayoutOps(layout.c_str(), nullptr, 0, &failed, userData);
            }
        }
        if (reporting && be.setWidgetEventMask != nullptr && Live(binding)) (void)be.setWidgetEventMask(0, 0, userData);
    };
    // These slots are UI-thread calls. From elsewhere the host does it all in discardSessionUi; a table
    // without that slot gets them on the UI thread while this one waits.
    if (onUi) {
        remove();
    } else if (be.discardSessionUi == nullptr && anything) {
        RunOnUiAndWait(remove);
    }
    if (be.discardSessionUi != nullptr && Live(binding)) (void)be.discardSessionUi(userData);
}

void UiExtService::RunOnUiAndWait(const std::function<void()>& work) noexcept {
    // Shared with the queued task, which may run after this call has given up.
    struct Waited {
        std::mutex mutex;
        std::condition_variable ran;
        std::function<void()> work; // empty once run or abandoned
    };
    try {
        std::function<void(std::function<void()>)> post;
        {
            std::lock_guard lock(mutex_);
            post = postToUi_;
        }
        if (!post) return;
        auto waited = std::make_shared<Waited>();
        waited->work = work;
        post([waited] {
            // Held while the work runs: the waiter cannot give up in the middle of it.
            std::lock_guard lock(waited->mutex);
            if (!waited->work) return;
            waited->work();
            waited->work = nullptr;
            waited->ran.notify_all();
        });
        std::unique_lock lock(waited->mutex);
        waited->ran.wait_for(lock, kTeardownUiWait, [&] { return !waited->work; });
        waited->work = nullptr;
    } catch (...) {
    }
}

bool UiExtService::Bound() const noexcept {
    std::lock_guard lock(mutex_);
    return bound_;
}

void UiExtService::SetObjects(UiExtObjects* objects) noexcept {
    std::lock_guard lock(mutex_);
    objects_ = objects;
}

void UiExtService::SetConfig(UiExtConfig* config) noexcept {
    std::lock_guard lock(mutex_);
    config_ = config;
}

void UiExtService::SetEvents(UiExtEvents* events) noexcept {
    std::lock_guard lock(mutex_);
    events_ = events;
}

void UiExtService::SetOwnerNameResolver(std::function<std::string(uint64_t owner)> resolver) noexcept {
    std::lock_guard lock(mutex_);
    ownerName_.swap(resolver); // the old one dies with the parameter, outside the lock
}

void UiExtService::SetUiThread(std::thread::id id, std::function<void(std::function<void()>)> post) {
    std::lock_guard lock(mutex_);
    uiThread_ = id;
    postToUi_ = std::move(post);
}

void UiExtService::SetPhase(uint32_t phase) noexcept {
    std::lock_guard lock(mutex_);
    phase_ = phase;
}

void UiExtService::Install() noexcept { g_current.store(this, std::memory_order_release); }

void UiExtService::Uninstall() noexcept {
    UiExtService* expected = this;
    g_current.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
}

CoreLimits UiExtService::Limits() const noexcept {
    std::lock_guard lock(mutex_);
    return limits_;
}

size_t UiExtService::PatchCount() const noexcept {
    std::lock_guard lock(mutex_);
    return patches_.size();
}

size_t UiExtService::ListenerCount() const noexcept {
    std::lock_guard lock(mutex_);
    return listeners_.size();
}

size_t UiExtService::HoverProviderCount() const noexcept {
    std::lock_guard lock(mutex_);
    return hovers_.size();
}

size_t UiExtService::SettingsPageCount() const noexcept {
    std::lock_guard lock(mutex_);
    return pages_.size();
}

UiExtService::Snapshot UiExtService::Take() noexcept {
    Snapshot s;
    try {
        std::lock_guard lock(mutex_);
        s.objects = objects_;
        s.config = config_;
        s.events = events_;
        s.ownerName = ownerName_;
        // A teardown admits only what another thread's call, already in flight, makes itself.
        const bool open = closer_ == std::thread::id {}
                          || (closer_ != std::this_thread::get_id() && direct_.Inside(binding_));
        if (bound_ && open) {
            s.inFlight = std::make_unique<api::PluginCallGate::Call>(direct_, binding_);
            s.be = backend_;
            s.userData = userData_;
            s.binding = binding_;
            s.bound = true;
        }
    } catch (...) {
    }
    return s;
}

bool UiExtService::Live(uint64_t binding) const noexcept {
    std::lock_guard lock(mutex_);
    return bound_ && binding_ == binding;
}

bool UiExtService::OnUiThread() const noexcept {
    std::lock_guard lock(mutex_);
    return uiThread_ == std::thread::id {} || uiThread_ == std::this_thread::get_id();
}

bool UiExtService::OnUiThreadOrAttach() const noexcept {
    std::lock_guard lock(mutex_);
    return phase_ == OL_PHASE_ATTACH || uiThread_ == std::thread::id {} || uiThread_ == std::this_thread::get_id();
}

uint64_t UiExtService::NextHandle() {
    std::lock_guard lock(mutex_);
    return nextHandle_++;
}

ol_result UiExtService::ResolveWidget(const Snapshot& s, ol_widget widget, uint64_t& hostId) noexcept {
    if (s.objects == nullptr) return OL_ERR_UNAVAILABLE;
    ObjectRef ref;
    if (widget.value == 0 || !s.objects->widget(widget.value, ref) || ref.hostId == 0) return OL_ERR_STALE_HANDLE;
    hostId = ref.hostId;
    return OL_OK;
}

// ---- limits [UI-10] ---------------------------------------------------------------

ol_result UiExtService::GetLimits(ol_plugin /*self*/, ol_uix_limits* out) noexcept {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    if (out->structSize < kMinStructSize) return OL_ERR_BAD_STRUCT_SIZE;
    const CoreLimits l = Limits();
    ol_uix_limits v {};
    v.maxPanelsPerPlugin = l.maxPanelsPerPlugin;
    v.maxOverlaysPerPlugin = l.maxOverlaysPerPlugin;
    v.maxLayoutPatches = l.maxLayoutPatches;
    v.maxImageBytes = l.maxImageBytes;
    v.maxImagesPerPlugin = l.maxImagesPerPlugin;
    v.maxSettingsPerPage = l.maxSettingsPerPage;
    v.maxTextSinkBytes = l.maxTextSinkBytes;
    copyStructOut(out, v);
    return OL_OK;
}

// ---- stock panels [UI-01] -----------------------------------------------------------

ol_result UiExtService::CanAttachToStockPanel(ol_plugin /*self*/, uint32_t stockPanel) noexcept {
    if (!validStockPanel(stockPanel)) return OL_ERR_INVALID_ARG;
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    return guarded([&]() -> ol_result {
        const Snapshot s = Take();
        if (!s.bound) return OL_ERR_UNAVAILABLE;
        if (s.be.attachChildLayout == nullptr || s.be.getStockPanel == nullptr) return OL_ERR_UNSUPPORTED;
        ol_ui_panel_id id = 0;
        const int32_t rc = s.be.getStockPanel(stockPanel, &id, s.userData);
        if (rc != OL_OK) return rc;
        return id != 0 ? static_cast<ol_result>(OL_OK) : static_cast<ol_result>(OL_ERR_UNSUPPORTED);
    });
}

ol_result UiExtService::AttachChildLayout(ol_plugin self, const ol_uix_child_layout_desc* desc,
                                          ol_panel* outPanel) noexcept {
    if (desc == nullptr || outPanel == nullptr) return OL_ERR_INVALID_ARG;
    if (desc->structSize < OL_UIX_CHILD_LAYOUT_DESC_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
    if (!validStockPanel(desc->stockPanel) || !nonEmpty(desc->name)) return OL_ERR_INVALID_ARG;
    if (desc->rect.width < 0 || desc->rect.height < 0) return OL_ERR_INVALID_ARG;
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    return guarded([&]() -> ol_result {
        const api::PluginCallGate::Call registering(calls_, self.value);
        if (!registering) return OL_ERR_STALE_HANDLE;
        const Snapshot s = Take();
        if (!s.bound) return OL_ERR_UNAVAILABLE;
        if (s.be.attachChildLayout == nullptr) return OL_ERR_UNSUPPORTED;
        if (s.objects == nullptr) return OL_ERR_UNAVAILABLE;
        const std::string name = desc->name;
        const std::string layoutPath = desc->layoutPath != nullptr ? desc->layoutPath : "";
        const std::string anchor = desc->anchor != nullptr ? desc->anchor : "";
        {
            // Reserve the name and the slot before calling out, so a
            // re-entrant attach of the same name sees it taken.
            std::lock_guard lock(mutex_);
            if (childNames_.count(name) != 0) return OL_ERR_CONFLICT;
            if (childCounts_[self.value] >= limits_.maxPanelsPerPlugin) return OL_ERR_LIMIT;
            childNames_[name] = self.value;
            ++childCounts_[self.value];
        }
        auto release = [&]() {
            std::lock_guard lock(mutex_);
            childNames_.erase(name);
            if (auto it = childCounts_.find(self.value); it != childCounts_.end() && it->second > 0) --it->second;
        };
        ol_uix_child_layout_desc copy {};
        std::memcpy(&copy, desc, OL_UIX_CHILD_LAYOUT_DESC_V1_SIZE);
        copy.structSize = OL_UIX_CHILD_LAYOUT_DESC_V1_SIZE;
        copy.name = name.c_str();
        copy.layoutPath = desc->layoutPath != nullptr ? layoutPath.c_str() : nullptr;
        copy.anchor = desc->anchor != nullptr ? anchor.c_str() : nullptr;
        ol_ui_panel_id hostId = 0;
        int32_t rc = s.be.attachChildLayout(&copy, &hostId, s.userData);
        if (rc == OL_OK && !Live(s.binding)) rc = OL_ERR_UNAVAILABLE;
        if (rc != OL_OK || hostId == 0) {
            release();
            return rc != OL_OK ? rc : OL_ERR_INTERNAL;
        }
        const uint64_t handle = s.objects->adoptPanel(self.value, hostId, name.c_str());
        if (handle == 0) {
            release();
            return OL_ERR_INTERNAL;
        }
        outPanel->value = handle;
        return OL_OK;
    });
}

ol_result UiExtService::GetStockPanel(ol_plugin /*self*/, uint32_t stockPanel, ol_panel* outPanel) noexcept {
    if (outPanel == nullptr || !validStockPanel(stockPanel)) return OL_ERR_INVALID_ARG;
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    return guarded([&]() -> ol_result {
        const Snapshot s = Take();
        if (!s.bound) return OL_ERR_UNAVAILABLE;
        if (s.be.getStockPanel == nullptr) return OL_ERR_UNSUPPORTED;
        if (s.objects == nullptr) return OL_ERR_UNAVAILABLE;
        ol_ui_panel_id hostId = 0;
        const int32_t rc = s.be.getStockPanel(stockPanel, &hostId, s.userData);
        if (rc != OL_OK) return rc;
        if (!Live(s.binding)) return OL_ERR_UNAVAILABLE;
        if (hostId == 0) return OL_ERR_NOT_FOUND;
        const std::string name = "stock:" + std::to_string(stockPanel);
        const uint64_t handle = s.objects->adoptPanel(0, hostId, name.c_str());
        if (handle == 0) return OL_ERR_INTERNAL;
        {
            std::lock_guard lock(mutex_);
            stockPanels_[stockPanel] = handle;
        }
        outPanel->value = handle;
        return OL_OK;
    });
}

// ---- layout patches [UI-03] ----------------------------------------------------------

ol_result UiExtService::ApplyLayout(const Snapshot& s, const std::string& layout, const PatchRecord* adding,
                                    uint64_t removing, uint32_t& failed, bool addingAlone) {
    std::vector<PatchRecord> list;
    if (!addingAlone) {
        std::lock_guard lock(mutex_);
        for (const auto& p : patches_) {
            if (p.committed && p.layout == layout && p.handle != removing) list.push_back(p);
        }
    }
    if (adding != nullptr) list.push_back(*adding);
    std::stable_sort(list.begin(), list.end(), [](const PatchRecord& a, const PatchRecord& b) {
        return a.priority != b.priority ? a.priority < b.priority : a.seq < b.seq;
    });
    std::vector<ol_uix_patch_op> ops;
    for (const auto& p : list) {
        for (const auto& o : p.ops) {
            ol_uix_patch_op op {};
            op.structSize = sizeof(op);
            op.kind = o.kind;
            op.path = o.path.c_str();
            op.parent = o.hasParent ? o.parent.c_str() : nullptr;
            op.property = o.hasProperty ? o.property.c_str() : nullptr;
            op.value = o.hasValue ? o.value.c_str() : nullptr;
            op.rect = o.rect;
            ops.push_back(op);
        }
    }
    failed = 0;
    if (!Live(s.binding)) return OL_ERR_UNAVAILABLE;
    uint32_t hostFailed = 0;
    const int32_t rc = s.be.setLayoutOps(layout.c_str(), ops.empty() ? nullptr : ops.data(),
                                         static_cast<uint32_t>(ops.size()), &hostFailed, s.userData);
    failed = std::min<uint32_t>(hostFailed, static_cast<uint32_t>(ops.size()));
    return rc;
}

void UiExtService::RaiseLayoutEvent(const Snapshot& s, const std::string& layout, uint32_t patchCount,
                                    uint32_t failed) {
    if (s.events == nullptr) return;
    ol_event_layout ev {};
    ev.header.structSize = sizeof(ev);
    ev.header.eventId = OL_EVENT_LAYOUT_PATCHED;
    ev.patchCount = patchCount;
    ev.failedCount = failed;
    copyText(ev.layout, layout);
    s.events->raise(0, &ev.header);
}

ol_result UiExtService::RegisterLayoutPatch(ol_plugin self, const ol_uix_layout_patch_desc* desc,
                                            ol_layout_patch* outPatch) noexcept {
    if (desc == nullptr || outPatch == nullptr) return OL_ERR_INVALID_ARG;
    if (desc->structSize < OL_UIX_LAYOUT_PATCH_DESC_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
    if (!nonEmpty(desc->layout) || desc->opCount == 0 || desc->ops == nullptr) return OL_ERR_INVALID_ARG;
    if ((desc->flags & ~OL_PATCH_FLAG_OPTIONAL) != 0) return OL_ERR_INVALID_ARG;
    if (desc->opCount > kMaxOpsPerPatch) return OL_ERR_LIMIT;
    const uint32_t stride = desc->ops[0].structSize;
    if (stride < OL_UIX_PATCH_OP_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
    if (!OnUiThreadOrAttach()) return OL_ERR_WRONG_THREAD; // ANY during OL_PHASE_ATTACH, else UI
    return guarded([&]() -> ol_result {
        const api::PluginCallGate::Call registering(calls_, self.value);
        if (!registering) return OL_ERR_STALE_HANDLE;
        PatchRecord rec;
        rec.owner = self.value;
        rec.priority = desc->priority;
        rec.flags = desc->flags;
        rec.layout = desc->layout;
        rec.ops.reserve(desc->opCount);
        for (uint32_t i = 0; i < desc->opCount; ++i) {
            const ol_uix_patch_op op = readElement(desc->ops, stride, i);
            if (op.structSize < OL_UIX_PATCH_OP_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
            if (op.kind < OL_PATCH_OP_ADD || op.kind > OL_PATCH_OP_REPARENT) return OL_ERR_INVALID_ARG;
            if (!nonEmpty(op.path)) return OL_ERR_INVALID_ARG;
            const bool needParent = op.kind == OL_PATCH_OP_ADD || op.kind == OL_PATCH_OP_REPARENT;
            const bool needValue = op.kind == OL_PATCH_OP_ADD || op.kind == OL_PATCH_OP_SET;
            if (needParent && op.parent == nullptr) return OL_ERR_INVALID_ARG;
            if (needValue && op.value == nullptr) return OL_ERR_INVALID_ARG;
            if (op.kind == OL_PATCH_OP_SET && !nonEmpty(op.property)) return OL_ERR_INVALID_ARG;
            if ((op.kind == OL_PATCH_OP_MOVE || op.kind == OL_PATCH_OP_ADD) &&
                (op.rect.width < 0 || op.rect.height < 0)) {
                return OL_ERR_INVALID_ARG;
            }
            OpStore st;
            st.kind = op.kind;
            st.path = op.path;
            if (needParent) { st.parent = op.parent; st.hasParent = true; }
            if (op.kind == OL_PATCH_OP_SET) { st.property = op.property; st.hasProperty = true; }
            if (needValue) { st.value = op.value; st.hasValue = true; }
            st.rect = op.rect;
            rec.ops.push_back(std::move(st));
        }

        const Snapshot s = Take();
        if (!s.bound) return OL_ERR_UNAVAILABLE;
        if (s.be.setLayoutOps == nullptr) return OL_ERR_UNSUPPORTED;

        const bool onUi = OnUiThread();
        uint64_t handle = 0;
        {
            std::lock_guard lock(mutex_);
            if (!admitting_) return OL_ERR_UNAVAILABLE;
            size_t own = 0;
            for (const auto& p : patches_) own += p.owner == self.value ? 1 : 0;
            if (own >= limits_.maxLayoutPatches) return OL_ERR_LIMIT;
            handle = rec.handle = nextHandle_++;
            rec.seq = nextSeq_++;
            patches_.push_back(std::move(rec));
        }
        // Off the UI thread only during attach; the host rebuilds layouts on the UI thread only.
        if (!onUi) {
            PostToUi([handle](UiExtService& service) { (void)service.CommitPatch(handle); });
        } else if (const ol_result rc = CommitPatch(handle); rc != OL_OK) {
            return rc;
        }
        outPatch->value = handle;
        return OL_OK;
    });
}

ol_result UiExtService::CommitPatch(uint64_t patchId) noexcept {
    const ol_result result = guarded([&]() -> ol_result {
        const Snapshot s = Take();
        PatchRecord rec;
        LayoutState* state = nullptr;
        {
            std::lock_guard lock(mutex_);
            auto it = std::find_if(patches_.begin(), patches_.end(),
                                   [&](const PatchRecord& p) { return p.handle == patchId; });
            if (it == patches_.end()) return OL_ERR_STALE_HANDLE;
            if (it->committed) return OL_OK;
            if (!s.bound || s.be.setLayoutOps == nullptr) return OL_ERR_UNAVAILABLE;
            state = &layouts_[it->layout]; // std::map: the node stays put
            if (state->applying) return OL_ERR_BUSY; // a re-entrant patch of the same layout
            rec = *it;
            // Marked before the call: an unload on another thread meanwhile queues a rebuild behind it.
            it->inHost = true;
            state->applying = true;
        }
        ApplyingReset reset {mutex_, state->applying};

        // Rebuilds what the host held before this call and records its result.
        auto restore = [&]() {
            uint32_t restored = 0;
            ApplyLayout(s, rec.layout, nullptr, 0, restored);
            std::lock_guard lock(mutex_);
            state->failed = restored;
        };

        if ((rec.flags & OL_PATCH_FLAG_OPTIONAL) == 0) {
            // All or nothing: the patch's own ops are checked against the stock
            // layout, alone, so no other plugin's patch can hide or cause a miss.
            uint32_t own = 0;
            const ol_result probe = ApplyLayout(s, rec.layout, &rec, 0, own, true);
            if (probe != OL_OK || own != 0) {
                restore();
                return probe != OL_OK ? probe : static_cast<ol_result>(OL_ERR_NOT_FOUND);
            }
        }

        uint32_t failed = 0;
        ol_result rc = ApplyLayout(s, rec.layout, &rec, 0, failed);
        if (rc == OL_OK && !Live(s.binding)) rc = OL_ERR_UNAVAILABLE;
        if (rc != OL_OK) {
            // The host kept the previous build; make sure of it.
            restore();
            return rc;
        }
        uint32_t count = 0;
        {
            std::lock_guard lock(mutex_);
            for (auto& p : patches_) {
                if (p.handle == patchId) p.committed = true;
                count += p.committed && p.layout == rec.layout ? 1 : 0;
            }
            state->failed = failed;
        }
        RaiseLayoutEvent(s, rec.layout, count, failed);
        return OL_OK;
    });
    if (result != OL_OK) {
        std::lock_guard lock(mutex_);
        std::erase_if(patches_, [&](const PatchRecord& p) { return p.handle == patchId && !p.committed; });
    }
    return result;
}

ol_result UiExtService::RemoveLayoutPatch(ol_plugin self, ol_layout_patch patch) noexcept {
    if (!OnUiThreadOrAttach()) return OL_ERR_WRONG_THREAD; // as registerLayoutPatch
    return guarded([&]() -> ol_result {
        const Snapshot s = Take();
        const bool onUi = OnUiThread();
        std::string layout;
        LayoutState* state = nullptr;
        {
            std::lock_guard lock(mutex_);
            auto it = std::find_if(patches_.begin(), patches_.end(),
                                   [&](const PatchRecord& p) { return p.handle == patch.value; });
            if (it == patches_.end()) return OL_ERR_STALE_HANDLE;
            if (it->owner != self.value) return OL_ERR_DENIED;
            layout = it->layout;
            state = &layouts_[layout];
            if (onUi && state->applying) return OL_ERR_BUSY;
            if (!s.bound || s.be.setLayoutOps == nullptr || !it->inHost) {
                // Nothing to rebuild: the record just goes. A teardown under way still has the host to clean.
                if (closer_ != std::thread::id {} && it->inHost) pendingLayouts_.push_back(layout);
                patches_.erase(it);
                return OL_OK;
            }
            if (onUi) {
                state->applying = true;
            } else {
                pendingLayouts_.push_back(layout);
                patches_.erase(it);
            }
        }
        if (!onUi) {
            PostToUi([layout](UiExtService& service) { service.CleanUpHost({}, {layout}); });
            return OL_OK;
        }
        ApplyingReset reset {mutex_, state->applying};
        uint32_t failed = 0;
        const ol_result rc = ApplyLayout(s, layout, nullptr, patch.value, failed);
        uint32_t count = 0;
        {
            std::lock_guard lock(mutex_);
            std::erase_if(patches_, [&](const PatchRecord& p) { return p.handle == patch.value; });
            state->failed = failed;
            for (const auto& p : patches_) count += p.committed && p.layout == layout ? 1 : 0;
        }
        RaiseLayoutEvent(s, layout, count, failed);
        return rc;
    });
}

// ---- widgets [UI-04, UI-11] ----------------------------------------------------------

ol_result UiExtService::SetWidgetOpacity(ol_plugin /*self*/, ol_widget widget, float opacity) noexcept {
    if (!std::isfinite(opacity) || opacity < 0.0f || opacity > 1.0f) return OL_ERR_INVALID_ARG;
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    const Snapshot s = Take();
    if (!s.bound) return OL_ERR_UNAVAILABLE;
    if (s.be.setWidgetOpacity == nullptr) return OL_ERR_UNSUPPORTED;
    uint64_t id = 0;
    if (const ol_result rc = ResolveWidget(s, widget, id); rc != OL_OK) return rc;
    return s.be.setWidgetOpacity(id, opacity, s.userData);
}

ol_result UiExtService::SetWidgetScale(ol_plugin /*self*/, ol_widget widget, float scale) noexcept {
    if (!std::isfinite(scale) || scale <= 0.0f) return OL_ERR_INVALID_ARG;
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    const Snapshot s = Take();
    if (!s.bound) return OL_ERR_UNAVAILABLE;
    if (s.be.setWidgetScale == nullptr) return OL_ERR_UNSUPPORTED;
    uint64_t id = 0;
    if (const ol_result rc = ResolveWidget(s, widget, id); rc != OL_OK) return rc;
    return s.be.setWidgetScale(id, scale, s.userData);
}

ol_result UiExtService::SetWidgetFrame(ol_plugin /*self*/, ol_widget widget, uint32_t frame) noexcept {
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    const Snapshot s = Take();
    if (!s.bound) return OL_ERR_UNAVAILABLE;
    if (s.be.setWidgetFrame == nullptr) return OL_ERR_UNSUPPORTED;
    uint64_t id = 0;
    if (const ol_result rc = ResolveWidget(s, widget, id); rc != OL_OK) return rc;
    return s.be.setWidgetFrame(id, frame, s.userData);
}

ol_result UiExtService::SelectTab(ol_plugin /*self*/, ol_widget tabStrip, uint32_t index) noexcept {
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    const Snapshot s = Take();
    if (!s.bound) return OL_ERR_UNAVAILABLE;
    if (s.be.selectTab == nullptr) return OL_ERR_UNSUPPORTED;
    uint64_t id = 0;
    if (const ol_result rc = ResolveWidget(s, tabStrip, id); rc != OL_OK) return rc;
    return s.be.selectTab(id, index, s.userData);
}

ol_result UiExtService::SetTabEnabled(ol_plugin /*self*/, ol_widget tabStrip, uint32_t index, int32_t enabled) noexcept {
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    const Snapshot s = Take();
    if (!s.bound) return OL_ERR_UNAVAILABLE;
    if (s.be.setTabEnabled == nullptr) return OL_ERR_UNSUPPORTED;
    uint64_t id = 0;
    if (const ol_result rc = ResolveWidget(s, tabStrip, id); rc != OL_OK) return rc;
    return s.be.setTabEnabled(id, index, enabled != 0 ? 1 : 0, s.userData);
}

ol_result UiExtService::GetSelectedTab(ol_plugin /*self*/, ol_widget tabStrip, uint32_t* outIndex) noexcept {
    if (outIndex == nullptr) return OL_ERR_INVALID_ARG;
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    const Snapshot s = Take();
    if (!s.bound) return OL_ERR_UNAVAILABLE;
    if (s.be.getSelectedTab == nullptr) return OL_ERR_UNSUPPORTED;
    uint64_t id = 0;
    if (const ol_result rc = ResolveWidget(s, tabStrip, id); rc != OL_OK) return rc;
    uint32_t index = 0;
    const int32_t rc = s.be.getSelectedTab(id, &index, s.userData);
    if (rc == OL_OK) *outIndex = index;
    return rc;
}

ol_result UiExtService::HitTestAll(ol_plugin /*self*/, int32_t x, int32_t y, ol_widget* out, uint32_t capacity,
                                   uint32_t* outCount) noexcept {
    if (outCount == nullptr || (out == nullptr && capacity > 0)) return OL_ERR_INVALID_ARG;
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    return guarded([&]() -> ol_result {
        const Snapshot s = Take();
        if (!s.bound) return OL_ERR_UNAVAILABLE;
        if (s.be.hitTestAll == nullptr) return OL_ERR_UNSUPPORTED;
        if (s.objects == nullptr) return OL_ERR_UNAVAILABLE;
        std::vector<uint64_t> ids;
        uint32_t want = 0;
        int32_t rc = s.be.hitTestAll(x, y, nullptr, 0, &want, s.userData);
        if (rc != OL_OK && rc != OL_ERR_BUFFER_TOO_SMALL) return rc;
        bool done = false;
        for (int attempt = 0; attempt < 4 && !done; ++attempt) {
            if (!Live(s.binding)) return OL_ERR_UNAVAILABLE;
            ids.assign(want, 0);
            uint32_t got = 0;
            rc = s.be.hitTestAll(x, y, ids.empty() ? nullptr : ids.data(), want, &got, s.userData);
            if (rc == OL_OK) {
                ids.resize(std::min(got, want));
                done = true;
            } else if (rc == OL_ERR_BUFFER_TOO_SMALL) {
                want = got;
            } else {
                return rc;
            }
        }
        if (!done) return OL_ERR_BUSY;
        std::vector<ol_widget> widgets;
        widgets.reserve(ids.size());
        for (const uint64_t id : ids) {
            const uint64_t h = s.objects->widgetForHost(id);
            if (h != 0) widgets.push_back(ol_widget {h});
        }
        const uint32_t total = static_cast<uint32_t>(widgets.size());
        const uint32_t n = std::min(total, capacity);
        if (n > 0) std::memcpy(out, widgets.data(), n * sizeof(ol_widget));
        *outCount = total;
        return total > capacity ? OL_ERR_BUFFER_TOO_SMALL : OL_OK;
    });
}

ol_result UiExtService::GetWidgetPath(ol_plugin /*self*/, ol_widget widget, char* buffer, size_t capacity,
                                      size_t* outLength) noexcept {
    if (outLength == nullptr || (buffer == nullptr && capacity > 0)) return OL_ERR_INVALID_ARG;
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    return guarded([&]() -> ol_result {
        const Snapshot s = Take();
        if (!s.bound) return OL_ERR_UNAVAILABLE;
        if (s.be.getWidgetPath == nullptr) return OL_ERR_UNSUPPORTED;
        uint64_t id = 0;
        if (const ol_result rc = ResolveWidget(s, widget, id); rc != OL_OK) return rc;
        // Through a buffer of the service's own, sized by a host query.
        size_t len = 0;
        int32_t rc = s.be.getWidgetPath(id, nullptr, 0, &len, s.userData);
        if (rc != OL_OK && rc != OL_ERR_BUFFER_TOO_SMALL) return rc;
        std::string text;
        bool done = false;
        for (int attempt = 0; attempt < 4 && !done; ++attempt) {
            if (!Live(s.binding)) return OL_ERR_UNAVAILABLE;
            text.assign(len + 1, '\0');
            size_t got = 0;
            rc = s.be.getWidgetPath(id, text.data(), text.size(), &got, s.userData);
            if (rc == OL_OK) {
                text.resize(std::min(got, len));
                text.resize(std::strlen(text.c_str()));
                done = true;
            } else if (rc == OL_ERR_BUFFER_TOO_SMALL) {
                len = got;
            } else {
                return rc;
            }
        }
        if (!done) return OL_ERR_BUSY;
        *outLength = text.size();
        if (capacity < text.size() + 1) return OL_ERR_BUFFER_TOO_SMALL;
        std::memcpy(buffer, text.c_str(), text.size() + 1);
        return OL_OK;
    });
}

ol_result UiExtService::SetPanelFlags(ol_plugin self, ol_panel panel, uint32_t flags, uint32_t mask) noexcept {
    if ((mask & ~kPanelFlagMask) != 0 || (flags & ~kPanelFlagMask) != 0) return OL_ERR_INVALID_ARG;
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    const Snapshot s = Take();
    if (!s.bound) return OL_ERR_UNAVAILABLE;
    if (s.be.setPanelFlags == nullptr) return OL_ERR_UNSUPPORTED;
    if (s.objects == nullptr) return OL_ERR_UNAVAILABLE;
    ObjectRef ref;
    if (panel.value == 0 || !s.objects->panel(panel.value, ref) || ref.hostId == 0) return OL_ERR_STALE_HANDLE;
    if (ref.owner != self.value) return OL_ERR_DENIED; // own panels only
    return s.be.setPanelFlags(ref.hostId, flags & mask, mask, s.userData);
}

// ---- widget listeners and hover text [UI-15, TT-06] -----------------------------------

void UiExtService::RefreshEventMask() {
    uint32_t mask = 0;
    int32_t hover = 0;
    const Snapshot s = Take();
    if (!s.bound) return;
    {
        std::lock_guard lock(mutex_);
        for (const auto& l : listeners_) mask |= l.mask;
        hover = hovers_.empty() ? 0 : 1;
        if (mask == sentMask_ && hover == sentHover_) return;
        sentMask_ = mask;
        sentHover_ = hover;
    }
    if (s.be.setWidgetEventMask != nullptr) s.be.setWidgetEventMask(mask, hover, s.userData);
}

ol_result UiExtService::AddWidgetListener(ol_plugin self, const ol_uix_widget_listener_desc* desc,
                                          ol_widget_listener* outListener) noexcept {
    if (desc == nullptr || outListener == nullptr) return OL_ERR_INVALID_ARG;
    if (desc->structSize < OL_UIX_WIDGET_LISTENER_DESC_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
    if (desc->callback == nullptr || desc->eventMask == 0 || (desc->eventMask & ~OL_WIDGET_EV_ALL) != 0) {
        return OL_ERR_INVALID_ARG;
    }
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    return guarded([&]() -> ol_result {
        const api::PluginCallGate::Call registering(calls_, self.value);
        if (!registering) return OL_ERR_STALE_HANDLE;
        const Snapshot s = Take();
        if (!s.bound) return OL_ERR_UNAVAILABLE;
        if (s.be.setWidgetEventMask == nullptr) return OL_ERR_UNSUPPORTED;
        ListenerRecord rec;
        rec.owner = self.value;
        rec.mask = desc->eventMask;
        if (desc->panel != nullptr) { rec.anyPanel = false; rec.panel = desc->panel; }
        if (desc->pathPattern != nullptr) { rec.anyPath = false; rec.pattern = desc->pathPattern; }
        rec.callback = desc->callback;
        rec.userData = desc->userData;
        {
            std::lock_guard lock(mutex_);
            rec.handle = nextHandle_++;
            listeners_.push_back(rec);
        }
        outListener->value = rec.handle;
        RefreshEventMask();
        return OL_OK;
    });
}

ol_result UiExtService::RemoveWidgetListener(ol_plugin self, ol_widget_listener listener) noexcept {
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    return guarded([&]() -> ol_result {
        {
            std::lock_guard lock(mutex_);
            auto it = std::find_if(listeners_.begin(), listeners_.end(),
                                   [&](const ListenerRecord& l) { return l.handle == listener.value; });
            if (it == listeners_.end()) return OL_ERR_STALE_HANDLE;
            if (it->owner != self.value) return OL_ERR_DENIED;
            listeners_.erase(it);
        }
        RefreshEventMask();
        return OL_OK;
    });
}

ol_result UiExtService::AddHoverTextProvider(ol_plugin self, const char* panel, const char* pathPattern,
                                             int32_t priority, ol_uix_hover_fn callback, void* userData,
                                             ol_hover_provider* outProvider) noexcept {
    if (callback == nullptr || outProvider == nullptr) return OL_ERR_INVALID_ARG;
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    return guarded([&]() -> ol_result {
        const api::PluginCallGate::Call registering(calls_, self.value);
        if (!registering) return OL_ERR_STALE_HANDLE;
        const Snapshot s = Take();
        if (!s.bound) return OL_ERR_UNAVAILABLE;
        if (s.be.setWidgetEventMask == nullptr) return OL_ERR_UNSUPPORTED;
        HoverRecord rec;
        rec.owner = self.value;
        rec.priority = priority;
        if (panel != nullptr) { rec.anyPanel = false; rec.panel = panel; }
        if (pathPattern != nullptr) { rec.anyPath = false; rec.pattern = pathPattern; }
        rec.callback = callback;
        rec.userData = userData;
        {
            std::lock_guard lock(mutex_);
            rec.handle = nextHandle_++;
            rec.seq = nextSeq_++;
            hovers_.push_back(rec);
        }
        outProvider->value = rec.handle;
        RefreshEventMask();
        return OL_OK;
    });
}

ol_result UiExtService::RemoveHoverTextProvider(ol_plugin self, ol_hover_provider provider) noexcept {
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    return guarded([&]() -> ol_result {
        {
            std::lock_guard lock(mutex_);
            auto it = std::find_if(hovers_.begin(), hovers_.end(),
                                   [&](const HoverRecord& h) { return h.handle == provider.value; });
            if (it == hovers_.end()) return OL_ERR_STALE_HANDLE;
            if (it->owner != self.value) return OL_ERR_DENIED;
            hovers_.erase(it);
        }
        RefreshEventMask();
        return OL_OK;
    });
}

void UiExtService::OnWidgetEvent(const ol_ui_ext_be_widget_event* event) noexcept {
    if (event == nullptr || event->structSize < sizeof(ol_ui_ext_be_widget_event)) return;
    const uint32_t kind = event->kind;
    if (kind == 0 || (kind & (kind - 1)) != 0 || (kind & OL_WIDGET_EV_ALL) == 0) return;
    try {
        const Snapshot s = Take();
        std::vector<ListenerRecord> matches;
        {
            std::lock_guard lock(mutex_);
            for (const auto& l : listeners_) {
                if ((l.mask & kind) == 0) continue;
                if (!l.anyPanel && (event->panelName == nullptr || l.panel != event->panelName)) continue;
                if (!l.anyPath && !MatchWidgetPath(l.pattern.c_str(), event->path)) continue;
                matches.push_back(l);
            }
        }
        if (matches.empty()) return;
        ol_uix_widget_event ev {};
        ev.structSize = sizeof(ev);
        ev.kind = kind;
        ev.button = event->button;
        ev.value = event->value;
        ev.x = event->x;
        ev.y = event->y;
        if (s.objects != nullptr) {
            ev.panel.value = s.objects->panelForHost(event->panelId);
            ev.widget.value = s.objects->widgetForHost(event->widgetId);
        }
        copyText(ev.path, event->path != nullptr ? std::string(event->path) : std::string());
        for (const auto& l : matches) {
            const api::PluginCallGate::Call call(calls_, l.owner);
            if (!call) continue;
            {
                // A listener removed by an earlier callback of this event is
                // not called.
                std::lock_guard lock(mutex_);
                const bool alive = std::any_of(listeners_.begin(), listeners_.end(),
                                               [&](const ListenerRecord& r) { return r.handle == l.handle; });
                if (!alive) continue;
            }
            l.callback(&ev, l.userData);
        }
    } catch (...) {
    }
}

uint32_t UiExtService::OnHoverText(const char* panelName, const char* path, uint64_t widgetId,
                                   const ol_uix_text_sink* text) noexcept {
    if (!validSink(text)) return OL_DECIDE_PASS;
    try {
        const Snapshot s = Take();
        std::vector<HoverRecord> chain;
        {
            std::lock_guard lock(mutex_);
            for (const auto& h : hovers_) {
                if (!h.anyPanel && (panelName == nullptr || h.panel != panelName)) continue;
                if (!h.anyPath && !MatchWidgetPath(h.pattern.c_str(), path)) continue;
                chain.push_back(h);
            }
        }
        if (chain.empty()) return OL_DECIDE_PASS;
        std::stable_sort(chain.begin(), chain.end(), [](const HoverRecord& a, const HoverRecord& b) {
            return a.priority != b.priority ? a.priority < b.priority : a.seq < b.seq;
        });
        ol_uix_hover_query q {};
        q.structSize = sizeof(q);
        if (s.objects != nullptr) {
            q.widget.value = s.objects->widgetForHost(widgetId);
            ObjectRef ref;
            if (q.widget.value != 0 && s.objects->widget(q.widget.value, ref)) q.panel.value = ref.panel;
        }
        copyText(q.path, path != nullptr ? std::string(path) : std::string());
        copyText(q.panelName, panelName != nullptr ? std::string(panelName) : std::string());
        for (const auto& h : chain) {
            const api::PluginCallGate::Call call(calls_, h.owner);
            if (!call) continue;
            {
                std::lock_guard lock(mutex_);
                const bool alive = std::any_of(hovers_.begin(), hovers_.end(),
                                               [&](const HoverRecord& r) { return r.handle == h.handle; });
                if (!alive) continue;
            }
            const uint32_t d = h.callback(&q, text, h.userData);
            if (d == OL_DECIDE_HANDLED || d == OL_DECIDE_CONSUME) return d; // hover text allows CONSUME
        }
        return OL_DECIDE_PASS;
    } catch (...) {
        return OL_DECIDE_PASS;
    }
}

// ---- overlays and images [UI-06, UI-07, UI-08] --------------------------------------

ol_result UiExtService::GetDrawApi(ol_plugin /*self*/, const ol_uix_draw_api** outApi) noexcept {
    if (outApi == nullptr) return OL_ERR_INVALID_ARG;
    const Snapshot s = Take();
    if (!s.bound) return OL_ERR_UNAVAILABLE;
    if (s.be.getDrawApi == nullptr) return OL_ERR_UNSUPPORTED;
    const ol_uix_draw_api* api = nullptr;
    const int32_t rc = s.be.getDrawApi(&api, s.userData);
    if (rc != OL_OK) return rc;
    if (!Live(s.binding)) return OL_ERR_UNAVAILABLE; // the table went with its backend
    if (api == nullptr || api->structSize < kMinStructSize) return OL_ERR_UNSUPPORTED;
    *outApi = api;
    return OL_OK;
}

ol_result UiExtService::SetOverlayExt(ol_plugin self, ol_overlay overlay, const ol_uix_overlay_ext* ext) noexcept {
    if (ext == nullptr) return OL_ERR_INVALID_ARG;
    if (ext->structSize < OL_UIX_OVERLAY_EXT_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
    if ((ext->flags & ~OL_UIX_OVERLAY_USER_TOGGLE) != 0) return OL_ERR_INVALID_ARG;
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    return guarded([&]() -> ol_result {
        const api::PluginCallGate::Call registering(calls_, self.value);
        if (!registering) return OL_ERR_STALE_HANDLE;
        const Snapshot s = Take();
        if (!s.bound) return OL_ERR_UNAVAILABLE;
        if (s.be.setOverlayPlacement == nullptr) return OL_ERR_UNSUPPORTED;
        if (s.objects == nullptr) return OL_ERR_UNAVAILABLE;
        OverlayRef ov;
        if (overlay.value == 0 || !s.objects->overlay(overlay.value, ov) || ov.hostId == 0) return OL_ERR_STALE_HANDLE;
        if (ov.owner != self.value) return OL_ERR_DENIED;
        if (ov.layer > kMaxLayer) return OL_ERR_INVALID_ARG;
        uint64_t anchorHost = 0;
        if (ov.layer == OL_LAYER_PANEL) {
            ObjectRef pr;
            if (ext->anchorPanel.value == 0) return OL_ERR_INVALID_ARG;
            if (!s.objects->panel(ext->anchorPanel.value, pr) || pr.hostId == 0) return OL_ERR_STALE_HANDLE;
            anchorHost = pr.hostId;
        } else if (ext->anchorPanel.value != 0) {
            return OL_ERR_INVALID_ARG; // only OL_LAYER_PANEL overlays have an anchor
        }
        int32_t z = ov.zOrder;
        {
            std::lock_guard lock(mutex_);
            if (auto it = overlayExt_.find(overlay.value); it != overlayExt_.end() && it->second.hasOrder) {
                z = it->second.zOrder;
            }
        }
        const int32_t rc = s.be.setOverlayPlacement(ov.hostId, ov.layer, z, anchorHost, s.userData);
        if (rc != OL_OK) return rc;
        std::lock_guard lock(mutex_);
        OverlayExtRecord& rec = overlayExt_[overlay.value];
        rec.owner = self.value;
        rec.flags = ext->flags;
        rec.anchorPanel = ext->anchorPanel.value;
        rec.label = ext->settingsLabel != nullptr ? ext->settingsLabel : "";
        if ((ext->flags & OL_UIX_OVERLAY_USER_TOGGLE) == 0) rec.userVisible = true;
        return OL_OK;
    });
}

ol_result UiExtService::SetOverlayOrder(ol_plugin self, ol_overlay overlay, int32_t zOrder) noexcept {
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    return guarded([&]() -> ol_result {
        const api::PluginCallGate::Call registering(calls_, self.value);
        if (!registering) return OL_ERR_STALE_HANDLE;
        const Snapshot s = Take();
        if (!s.bound) return OL_ERR_UNAVAILABLE;
        if (s.be.setOverlayPlacement == nullptr) return OL_ERR_UNSUPPORTED;
        if (s.objects == nullptr) return OL_ERR_UNAVAILABLE;
        OverlayRef ov;
        if (overlay.value == 0 || !s.objects->overlay(overlay.value, ov) || ov.hostId == 0) return OL_ERR_STALE_HANDLE;
        if (ov.owner != self.value) return OL_ERR_DENIED;
        uint64_t anchor = 0;
        {
            std::lock_guard lock(mutex_);
            if (auto it = overlayExt_.find(overlay.value); it != overlayExt_.end()) anchor = it->second.anchorPanel;
        }
        uint64_t anchorHost = 0;
        if (anchor != 0) {
            ObjectRef pr;
            if (s.objects->panel(anchor, pr)) anchorHost = pr.hostId;
        }
        const int32_t rc = s.be.setOverlayPlacement(ov.hostId, ov.layer, zOrder, anchorHost, s.userData);
        if (rc != OL_OK) return rc;
        std::lock_guard lock(mutex_);
        OverlayExtRecord& rec = overlayExt_[overlay.value];
        rec.owner = self.value;
        rec.hasOrder = true;
        rec.zOrder = zOrder;
        return OL_OK;
    });
}

ol_result UiExtService::EnumOverlays(ol_plugin /*self*/, ol_uix_overlay_info* out, uint32_t capacity,
                                     uint32_t* outCount) noexcept {
    if (outCount == nullptr || (out == nullptr && capacity > 0)) return OL_ERR_INVALID_ARG;
    if (capacity > 0 && out->structSize < kMinStructSize) return OL_ERR_BAD_STRUCT_SIZE;
    return guarded([&]() -> ol_result {
        const Snapshot s = Take();
        if (!s.bound) return OL_ERR_UNAVAILABLE;
        if (s.objects == nullptr) return OL_ERR_UNAVAILABLE;
        std::vector<OverlayRef> all;
        if (!s.objects->listOverlays(all)) return OL_ERR_UNAVAILABLE;
        std::vector<ol_uix_overlay_info> infos;
        infos.reserve(all.size());
        {
            std::lock_guard lock(mutex_);
            for (const auto& ov : all) {
                ol_uix_overlay_info info {};
                info.structSize = sizeof(info);
                info.layer = ov.layer;
                info.zOrder = ov.zOrder;
                info.enabled = ov.enabled;
                info.userVisible = 1;
                info.overlay.value = ov.handle;
                if (auto it = overlayExt_.find(ov.handle); it != overlayExt_.end()) {
                    if (it->second.hasOrder) info.zOrder = it->second.zOrder;
                    info.flags = it->second.flags;
                    info.userVisible = it->second.userVisible ? 1 : 0;
                }
                copyText(info.pluginId, ov.pluginId);
                copyText(info.name, ov.name);
                infos.push_back(info);
            }
        }
        // Draw order: layer, then zOrder, then creation (handle) order.
        std::stable_sort(infos.begin(), infos.end(), [](const ol_uix_overlay_info& a, const ol_uix_overlay_info& b) {
            if (a.layer != b.layer) return a.layer < b.layer;
            if (a.zOrder != b.zOrder) return a.zOrder < b.zOrder;
            return a.overlay.value < b.overlay.value;
        });
        const uint32_t total = static_cast<uint32_t>(infos.size());
        const uint32_t n = std::min(total, capacity);
        if (n > 0) {
            const uint32_t stride = out->structSize;
            const uint32_t bytes = std::min<uint32_t>(stride, static_cast<uint32_t>(sizeof(ol_uix_overlay_info)));
            auto* base = reinterpret_cast<unsigned char*>(out);
            for (uint32_t i = 0; i < n; ++i) {
                ol_uix_overlay_info v = infos[i];
                v.structSize = bytes;
                std::memcpy(base + static_cast<size_t>(i) * stride, &v, bytes);
            }
        }
        *outCount = total;
        return total > capacity ? OL_ERR_BUFFER_TOO_SMALL : OL_OK;
    });
}

void UiExtService::SetOverlayUserVisible(ol_overlay overlay, bool visible) noexcept {
    try {
        const Snapshot s = Take();
        {
            std::lock_guard lock(mutex_);
            OverlayExtRecord& rec = overlayExt_[overlay.value];
            if (rec.userVisible == visible) return;
            rec.userVisible = visible;
        }
        if (s.events == nullptr) return;
        ol_event ev {};
        ev.structSize = sizeof(ev);
        ev.eventId = OL_EVENT_OVERLAY_VISIBILITY;
        s.events->raise(0, &ev);
    } catch (...) {
    }
}

ol_result UiExtService::UpdateImage(ol_plugin self, ol_image image, const uint32_t* pixels) noexcept {
    if (pixels == nullptr) return OL_ERR_INVALID_ARG;
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    const Snapshot s = Take();
    if (!s.bound) return OL_ERR_UNAVAILABLE;
    if (s.be.updateImage == nullptr) return OL_ERR_UNSUPPORTED;
    if (s.objects == nullptr) return OL_ERR_UNAVAILABLE;
    ImageRef ref;
    if (image.value == 0 || !s.objects->image(image.value, ref) || ref.hostId == 0) return OL_ERR_STALE_HANDLE;
    if (ref.owner != self.value) return OL_ERR_DENIED;
    if (ref.width == 0 || ref.height == 0) return OL_ERR_INVALID_ARG;
    const uint64_t bytes = static_cast<uint64_t>(ref.width) * ref.height * 4u;
    if (bytes > Limits().maxImageBytes) return OL_ERR_LIMIT;
    return s.be.updateImage(ref.hostId, pixels, ref.width, ref.height, s.userData);
}

// ---- settings pages [UI-09] ------------------------------------------------------------

ol_result UiExtService::RegisterSettingsPage(ol_plugin self, const ol_uix_settings_page_desc* desc,
                                             ol_settings_page* outPage) noexcept {
    if (desc == nullptr || outPage == nullptr) return OL_ERR_INVALID_ARG;
    if (desc->structSize < OL_UIX_SETTINGS_PAGE_DESC_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
    if (desc->flags != 0 || desc->reserved != 0) return OL_ERR_INVALID_ARG;
    if (desc->settingCount == 0 || desc->settings == nullptr) return OL_ERR_INVALID_ARG;
    const uint32_t stride = desc->settings[0].structSize;
    if (stride < OL_UIX_SETTING_DESC_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
    return guarded([&]() -> ol_result {
        const api::PluginCallGate::Call registering(calls_, self.value);
        if (!registering) return OL_ERR_STALE_HANDLE;
        if (desc->settingCount > Limits().maxSettingsPerPage) return OL_ERR_LIMIT;
        PageRecord page;
        page.owner = self.value;
        if (desc->title != nullptr) { page.title = desc->title; page.hasTitle = true; }
        for (uint32_t i = 0; i < desc->settingCount; ++i) {
            const ol_uix_setting_desc d = readElement(desc->settings, stride, i);
            if (d.structSize < OL_UIX_SETTING_DESC_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
            if (d.kind > OL_SETTING_HOTKEY || (d.flags & ~kSettingFlagMask) != 0) return OL_ERR_INVALID_ARG;
            if (d.label == nullptr) return OL_ERR_INVALID_ARG;
            SettingStore st;
            st.kind = d.kind;
            st.flags = d.flags;
            st.label = d.label;
            if (d.help != nullptr) { st.help = d.help; st.hasHelp = true; }
            if (d.kind != OL_SETTING_HEADER) {
                if (!nonEmpty(d.key)) return OL_ERR_INVALID_ARG;
                st.key = d.key;
                for (const auto& other : page.settings) {
                    if (other.kind != OL_SETTING_HEADER && other.key == st.key) return OL_ERR_INVALID_ARG;
                }
            }
            if (d.kind == OL_SETTING_INT || d.kind == OL_SETTING_FLOAT) {
                if (!std::isfinite(d.minValue) || !std::isfinite(d.maxValue) || !std::isfinite(d.step) ||
                    d.minValue > d.maxValue || d.step < 0) {
                    return OL_ERR_INVALID_ARG;
                }
                st.minValue = d.minValue;
                st.maxValue = d.maxValue;
                st.step = d.step;
            }
            if (d.kind == OL_SETTING_CHOICE) {
                if (d.choiceCount == 0 || d.choices == nullptr) return OL_ERR_INVALID_ARG;
                if (d.choiceCount > kMaxChoicesPerSetting) return OL_ERR_LIMIT;
                for (uint32_t c = 0; c < d.choiceCount; ++c) {
                    if (d.choices[c] == nullptr) return OL_ERR_INVALID_ARG;
                    st.choices.emplace_back(d.choices[c]);
                    if (d.choiceLabels != nullptr) {
                        if (d.choiceLabels[c] == nullptr) return OL_ERR_INVALID_ARG;
                        st.choiceLabels.emplace_back(d.choiceLabels[c]);
                    }
                }
            }
            if (d.defaultValue != nullptr && d.kind != OL_SETTING_HEADER) {
                st.defaultValue = d.defaultValue;
                st.hasDefault = true;
                ConfigValue v;
                if (!ParseSettingValue(st.kind, st.defaultValue.c_str(), v)) return OL_ERR_INVALID_ARG;
                if (CheckSettingRange(st.kind, st.minValue, st.maxValue, st.choices, v) != OL_OK) {
                    return OL_ERR_INVALID_ARG;
                }
            }
            page.settings.push_back(std::move(st));
        }

        const Snapshot s = Take();
        if (!s.bound) return OL_ERR_UNAVAILABLE;
        if (s.be.addSettingsPage == nullptr) return OL_ERR_UNSUPPORTED;
        // A key whose type in the table differs from the setting kind.
        if (s.config != nullptr) {
            for (const auto& st : page.settings) {
                if (st.kind == OL_SETTING_HEADER) continue;
                ConfigValue v;
                const ol_result rc = s.config->get(self.value, st.key, v);
                if (rc == OL_OK && !SettingAcceptsType(st.kind, v.type)) return OL_ERR_TYPE_MISMATCH;
            }
        }

        page.handle = NextHandle();
        const uint64_t handle = page.handle;
        const bool onUi = OnUiThread();
        {
            // Visible before the host sees it: a host that asks for a value
            // while building the page finds the record.
            std::lock_guard lock(mutex_);
            if (!admitting_) return OL_ERR_UNAVAILABLE;
            // Asked under mutex_: a close meanwhile may have removed this plugin's pages already.
            if (calls_.Closed(self.value)) return OL_ERR_STALE_HANDLE;
            pages_.push_back(std::move(page));
        }
        // registerSettingsPage is ANY; the host builds the page on the UI thread only.
        if (!onUi) {
            PostToUi([handle](UiExtService& service) { (void)service.ShowPage(handle); });
        } else if (const ol_result rc = ShowPage(handle); rc != OL_OK) {
            return rc;
        }
        outPage->value = handle;
        return OL_OK;
    });
}

ol_result UiExtService::ShowPage(uint64_t pageId) noexcept {
    const ol_result result = guarded([&]() -> ol_result {
        const Snapshot s = Take();
        PageRecord page;
        {
            std::lock_guard lock(mutex_);
            auto it = std::find_if(pages_.begin(), pages_.end(), [&](const PageRecord& p) { return p.handle == pageId; });
            if (it == pages_.end()) return OL_ERR_STALE_HANDLE;
            if (it->inHost) return OL_OK;
            if (!s.bound || s.be.addSettingsPage == nullptr) return OL_ERR_UNAVAILABLE;
            page = *it;
            // Marked before the call: an unload on another thread meanwhile queues the removal behind it.
            it->inHost = true;
        }

        // The host's copy: pointers into this record, valid for the call.
        std::vector<ol_uix_setting_desc> descs(page.settings.size());
        std::vector<std::vector<const char*>> choicePtrs(page.settings.size());
        std::vector<std::vector<const char*>> labelPtrs(page.settings.size());
        for (size_t i = 0; i < page.settings.size(); ++i) {
            const SettingStore& st = page.settings[i];
            ol_uix_setting_desc& d = descs[i];
            d.structSize = sizeof(d);
            d.kind = st.kind;
            d.key = st.kind == OL_SETTING_HEADER ? nullptr : st.key.c_str();
            d.label = st.label.c_str();
            d.help = st.hasHelp ? st.help.c_str() : nullptr;
            d.minValue = st.minValue;
            d.maxValue = st.maxValue;
            d.step = st.step;
            for (const auto& c : st.choices) choicePtrs[i].push_back(c.c_str());
            for (const auto& c : st.choiceLabels) labelPtrs[i].push_back(c.c_str());
            d.choices = choicePtrs[i].empty() ? nullptr : choicePtrs[i].data();
            d.choiceLabels = labelPtrs[i].empty() ? nullptr : labelPtrs[i].data();
            d.choiceCount = static_cast<uint32_t>(st.choices.size());
            d.flags = st.flags;
            d.defaultValue = st.hasDefault ? st.defaultValue.c_str() : nullptr;
        }
        if (!page.hasTitle && s.ownerName) {
            page.title = s.ownerName(page.owner);
            page.hasTitle = !page.title.empty();
        }
        ol_uix_settings_page_desc pd {};
        pd.structSize = sizeof(pd);
        pd.title = page.hasTitle ? page.title.c_str() : nullptr;
        pd.settingCount = static_cast<uint32_t>(descs.size());
        pd.settings = descs.data();
        return s.be.addSettingsPage(pageId, &pd, s.userData);
    });
    if (result != OL_OK) {
        std::lock_guard lock(mutex_);
        std::erase_if(pages_, [&](const PageRecord& p) { return p.handle == pageId; });
    }
    return result;
}

ol_result UiExtService::RemoveSettingsPage(ol_plugin self, ol_settings_page page) noexcept {
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    return guarded([&]() -> ol_result {
        const Snapshot s = Take();
        bool inHost = false;
        {
            std::lock_guard lock(mutex_);
            auto it = std::find_if(pages_.begin(), pages_.end(),
                                   [&](const PageRecord& p) { return p.handle == page.value; });
            if (it == pages_.end()) return OL_ERR_STALE_HANDLE;
            if (it->owner != self.value) return OL_ERR_DENIED;
            inHost = it->inHost;
            if (inHost && !s.bound && closer_ != std::thread::id {}) pendingPageRemovals_.push_back(page.value); // for the teardown
            pages_.erase(it);
        }
        if (inHost && s.bound && s.be.removeSettingsPage != nullptr) s.be.removeSettingsPage(page.value, s.userData);
        return OL_OK;
    });
}

ol_result UiExtService::OpenSettingsPage(ol_plugin self, ol_settings_page page) noexcept {
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    const Snapshot s = Take();
    {
        std::lock_guard lock(mutex_);
        auto it = std::find_if(pages_.begin(), pages_.end(), [&](const PageRecord& p) { return p.handle == page.value; });
        if (it == pages_.end()) return OL_ERR_STALE_HANDLE;
        if (it->owner != self.value) return OL_ERR_DENIED;
    }
    if (!s.bound) return OL_ERR_UNAVAILABLE;
    if (s.be.openSettingsPage == nullptr) return OL_ERR_UNSUPPORTED;
    // A page registered off this thread may not have reached the host yet.
    if (const ol_result rc = ShowPage(page.value); rc != OL_OK) return rc;
    if (!Live(s.binding)) return OL_ERR_UNAVAILABLE;
    return s.be.openSettingsPage(page.value, s.userData);
}

void UiExtService::RaiseSettingsEvent(const Snapshot& s, uint64_t page, uint64_t owner, uint32_t action,
                                      uint32_t changed) {
    if (s.events == nullptr) return;
    ol_event_settings ev {};
    ev.header.structSize = sizeof(ev);
    ev.header.eventId = OL_EVENT_SETTINGS_APPLIED;
    ev.page.value = page;
    ev.action = action;
    ev.changed = changed;
    s.events->raise(owner, &ev.header);
}

ol_result UiExtService::ParseFor(const SettingStore& setting, const char* valueText, ConfigValue& out) {
    if (!ParseSettingValue(setting.kind, valueText, out)) return OL_ERR_INVALID_ARG;
    return CheckSettingRange(setting.kind, setting.minValue, setting.maxValue, setting.choices, out);
}

ol_result UiExtService::CompareStored(const Snapshot& s, uint64_t owner, const SettingStore& setting,
                                      const ConfigValue& value, bool& differs) {
    ConfigValue now;
    const ol_result got = s.config->get(owner, setting.key, now);
    if (got == OL_OK && !SettingAcceptsType(setting.kind, now.type)) return OL_ERR_TYPE_MISMATCH;
    differs = got != OL_OK || !SameConfigValue(now, value);
    return OL_OK;
}

ol_result UiExtService::StageSetting(const Snapshot& s, PageRecord& page, const char* key, const char* valueText) {
    if (s.config == nullptr) return OL_ERR_UNAVAILABLE;
    if (valueText == nullptr) return OL_ERR_INVALID_ARG;
    const auto st = std::find_if(page.settings.begin(), page.settings.end(), [&](const SettingStore& x) {
        return x.kind != OL_SETTING_HEADER && x.key == key;
    });
    if (st == page.settings.end()) return OL_ERR_NOT_FOUND;
    if ((st->flags & OL_SETTING_FLAG_READONLY) != 0) return OL_ERR_DENIED;
    ConfigValue v;
    if (const ol_result rc = ParseFor(*st, valueText, v); rc != OL_OK) return rc;
    bool differs = false;
    if (const ol_result rc = CompareStored(s, page.owner, *st, v, differs); rc != OL_OK) return rc;
    const auto at = std::find_if(page.pendingWrites.begin(), page.pendingWrites.end(),
                                 [&](const auto& entry) { return entry.first == st->key; });
    if (at != page.pendingWrites.end()) {
        at->second = std::move(v);
    } else {
        page.pendingWrites.emplace_back(st->key, std::move(v));
    }
    return OL_OK;
}

ol_result UiExtService::OnSettingsAction(uint64_t pageId, uint32_t action, const char* key,
                                         const char* valueText) noexcept {
    if (action != OL_SETTINGS_APPLY && action != OL_SETTINGS_RESET) return OL_ERR_INVALID_ARG;
    return guarded([&]() -> ol_result {
        const Snapshot s = Take();
        PageRecord page;
        std::optional<api::PluginCallGate::Call> call;
        {
            std::lock_guard lock(mutex_);
            auto it = std::find_if(pages_.begin(), pages_.end(), [&](const PageRecord& p) { return p.handle == pageId; });
            if (it == pages_.end()) return OL_ERR_STALE_HANDLE;
            if (!call.emplace(calls_, it->owner)) return OL_ERR_STALE_HANDLE;
            page = *it;
            // The batch now lives in page: only an accepted keyed apply puts it back. A reset supersedes its own keys.
            if (action == OL_SETTINGS_APPLY) {
                it->pendingWrites.clear();
            } else {
                std::erase_if(it->pendingWrites, [&](const auto& entry) { return key == nullptr || entry.first == key; });
            }
        }

        if (action == OL_SETTINGS_APPLY && key != nullptr) {
            if (const ol_result rc = StageSetting(s, page, key, valueText); rc != OL_OK) return rc;
            std::lock_guard lock(mutex_);
            for (auto& p : pages_) {
                if (p.handle == pageId) p.pendingWrites = std::move(page.pendingWrites);
            }
            return OL_OK;
        }

        std::vector<std::pair<std::string, ConfigValue>> toWrite;
        if (action == OL_SETTINGS_APPLY) {
            if (!page.pendingWrites.empty()) {
                if (s.config == nullptr) return OL_ERR_UNAVAILABLE;
                for (auto& [name, value] : page.pendingWrites) {
                    const auto st = std::find_if(page.settings.begin(), page.settings.end(),
                                                 [&](const SettingStore& x) { return x.key == name; });
                    bool differs = false;
                    if (const ol_result rc = CompareStored(s, page.owner, *st, value, differs); rc != OL_OK) return rc;
                    if (differs) toWrite.emplace_back(name, std::move(value));
                }
                if (!toWrite.empty()) {
                    if (const ol_result rc = s.config->setBatch(page.owner, toWrite); rc != OL_OK) return rc;
                }
                // The page may have gone while the store was writing: no event for it then.
                std::lock_guard lock(mutex_);
                if (std::none_of(pages_.begin(), pages_.end(), [&](const PageRecord& p) { return p.handle == pageId; })) {
                    return OL_ERR_STALE_HANDLE;
                }
            }
            RaiseSettingsEvent(s, pageId, page.owner, OL_SETTINGS_APPLY, static_cast<uint32_t>(toWrite.size()));
            return OL_OK;
        }

        // RESET: write the defaults.
        if (s.config == nullptr) return OL_ERR_UNAVAILABLE;
        bool found = key == nullptr;
        ol_result result = OL_OK;
        for (const auto& st : page.settings) {
            if (st.kind == OL_SETTING_HEADER) continue;
            if (key != nullptr && st.key != key) continue;
            found = true;
            if (!st.hasDefault || (st.flags & OL_SETTING_FLAG_READONLY) != 0) {
                if (key != nullptr) result = (st.flags & OL_SETTING_FLAG_READONLY) != 0 ? static_cast<ol_result>(OL_ERR_DENIED)
                                                                         : static_cast<ol_result>(OL_ERR_NOT_FOUND);
                continue;
            }
            ConfigValue v;
            bool differs = false;
            ol_result rc = ParseFor(st, st.defaultValue.c_str(), v);
            if (rc == OL_OK) rc = CompareStored(s, page.owner, st, v, differs);
            if (rc != OL_OK && result == OL_OK) result = rc;
            if (differs) toWrite.emplace_back(st.key, std::move(v));
        }
        if (!found) return OL_ERR_NOT_FOUND;
        if (!toWrite.empty()) {
            if (const ol_result rc = s.config->setBatch(page.owner, toWrite); rc != OL_OK) {
                if (result == OL_OK) result = rc;
                toWrite.clear();
            }
        }
        RaiseSettingsEvent(s, pageId, page.owner, OL_SETTINGS_RESET, static_cast<uint32_t>(toWrite.size()));
        return result;
    });
}

ol_result UiExtService::OnSettingValue(uint64_t pageId, const char* key, const ol_uix_text_sink* valueText) noexcept {
    if (key == nullptr || !validSink(valueText)) return OL_ERR_INVALID_ARG;
    return guarded([&]() -> ol_result {
        const Snapshot s = Take();
        uint64_t owner = 0;
        SettingStore setting;
        std::optional<api::PluginCallGate::Call> call;
        {
            std::lock_guard lock(mutex_);
            auto it = std::find_if(pages_.begin(), pages_.end(), [&](const PageRecord& p) { return p.handle == pageId; });
            if (it == pages_.end()) return OL_ERR_STALE_HANDLE;
            if (!call.emplace(calls_, it->owner)) return OL_ERR_STALE_HANDLE;
            auto st = std::find_if(it->settings.begin(), it->settings.end(), [&](const SettingStore& x) {
                return x.kind != OL_SETTING_HEADER && x.key == key;
            });
            if (st == it->settings.end()) return OL_ERR_NOT_FOUND;
            owner = it->owner;
            setting = *st;
        }
        std::string text;
        ConfigValue v;
        const ol_result rc = s.config != nullptr ? s.config->get(owner, setting.key, v) : OL_ERR_NOT_FOUND;
        if (rc == OL_OK) {
            if (!SettingAcceptsType(setting.kind, v.type)) return OL_ERR_TYPE_MISMATCH;
            text = FormatConfigValue(v);
        } else if (rc == OL_ERR_NOT_FOUND && setting.hasDefault) {
            text = setting.defaultValue;
        } else {
            return rc == OL_OK ? OL_ERR_NOT_FOUND : rc;
        }
        return valueText->append(valueText->context, text.data(), text.size());
    });
}

// ---- unload ---------------------------------------------------------------------------

void UiExtService::ClosePlugin(ol_plugin plugin) noexcept {
    try {
        calls_.Close(plugin.value);
    } catch (...) {
    }
}

bool UiExtService::PluginIdle(ol_plugin plugin) const noexcept {
    try {
        return calls_.Idle(plugin.value);
    } catch (...) {
        return false;
    }
}

void UiExtService::QuiescePlugin(ol_plugin plugin) noexcept {
    ClosePlugin(plugin);
    calls_.Drain(plugin.value);
}

std::vector<uint64_t> UiExtService::DropPages(uint64_t owner) {
    std::vector<uint64_t> pageIds;
    for (auto it = pages_.rbegin(); it != pages_.rend(); ++it) {
        if (it->owner == owner && it->inHost) pageIds.push_back(it->handle);
    }
    // Kept until done, for a teardown that cancels the posted removal.
    pendingPageRemovals_.insert(pendingPageRemovals_.end(), pageIds.begin(), pageIds.end());
    std::erase_if(pages_, [&](const PageRecord& p) { return p.owner == owner; });
    return pageIds;
}

void UiExtService::RemovePluginPages(ol_plugin plugin) noexcept {
    try {
        std::vector<uint64_t> pageIds;
        {
            std::lock_guard lock(mutex_);
            pageIds = DropPages(plugin.value);
        }
        if (!pageIds.empty()) CleanUpHostOnUi(pageIds, {});
    } catch (...) {
    }
}

void UiExtService::CleanUpHostOnUi(const std::vector<uint64_t>& pageIds, const std::vector<std::string>& layouts) {
    if (OnUiThread()) {
        CleanUpHost(pageIds, layouts);
        return;
    }
    PostToUi([pageIds, layouts](UiExtService& service) { service.CleanUpHost(pageIds, layouts); });
}

void UiExtService::OnPluginUnload(ol_plugin plugin) noexcept {
    QuiescePlugin(plugin);
    try {
        std::vector<uint64_t> pageIds;
        std::vector<std::string> layouts;
        {
            std::lock_guard lock(mutex_);
            std::erase_if(listeners_, [&](const ListenerRecord& l) { return l.owner == plugin.value; });
            std::erase_if(hovers_, [&](const HoverRecord& h) { return h.owner == plugin.value; });
            pageIds = DropPages(plugin.value);
            for (auto it = patches_.rbegin(); it != patches_.rend(); ++it) {
                if (it->owner == plugin.value && it->inHost &&
                    std::find(layouts.begin(), layouts.end(), it->layout) == layouts.end()) {
                    layouts.push_back(it->layout);
                }
            }
            std::erase_if(patches_, [&](const PatchRecord& p) { return p.owner == plugin.value; });
            for (auto it = overlayExt_.begin(); it != overlayExt_.end();) {
                it = it->second.owner == plugin.value ? overlayExt_.erase(it) : std::next(it);
            }
            for (auto it = childNames_.begin(); it != childNames_.end();) {
                it = it->second == plugin.value ? childNames_.erase(it) : std::next(it);
            }
            childCounts_.erase(plugin.value);
            // Kept until done, for the teardown that cancels the task below.
            pendingLayouts_.insert(pendingLayouts_.end(), layouts.begin(), layouts.end());
        }
        CleanUpHostOnUi(pageIds, layouts);
    } catch (...) {
    }
}

void UiExtService::CleanUpHost(const std::vector<uint64_t>& pageIds, const std::vector<std::string>& layouts) noexcept {
    try {
        const Snapshot s = Take();
        // Takes one pending entry; false when it is already done.
        auto claim = [&](auto& pending, const auto& what) {
            std::lock_guard lock(mutex_);
            const auto it = std::find(pending.begin(), pending.end(), what);
            if (it == pending.end()) return false;
            pending.erase(it);
            return true;
        };
        if (s.bound) {
            for (const uint64_t id : pageIds) {
                if (!Live(s.binding)) break;
                if (claim(pendingPageRemovals_, id) && s.be.removeSettingsPage != nullptr) {
                    s.be.removeSettingsPage(id, s.userData);
                }
            }
            if (s.be.setLayoutOps != nullptr) {
                for (const auto& layout : layouts) {
                    if (!Live(s.binding)) break;
                    if (!claim(pendingLayouts_, layout)) continue;
                    uint32_t failed = 0;
                    uint32_t count = 0;
                    ApplyLayout(s, layout, nullptr, 0, failed);
                    {
                        std::lock_guard lock(mutex_);
                        layouts_[layout].failed = failed;
                        for (const auto& p : patches_) count += p.committed && p.layout == layout ? 1 : 0;
                    }
                    RaiseLayoutEvent(s, layout, count, failed);
                }
            }
        }
        RefreshEventMask();
    } catch (...) {
    }
}

} // namespace openloader::ui_ext
