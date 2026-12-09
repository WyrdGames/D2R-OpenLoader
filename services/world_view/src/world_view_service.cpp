/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include <openloader/world_view/world_view_service.h>
#include <openloader/world_view/text_sink.h>

#include <openloader/units/register.h>
#include <openloader/units/unit_service.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>

namespace openloader::world_view {
namespace {

WorldViewService* g_current = nullptr;

constexpr uint32_t kKnownLosFlags = OL_LOS_MISSILE | OL_LOS_WALK;

bool ValidSpace(uint32_t space) noexcept {
    return space == OL_SPACE_WORLD || space == OL_SPACE_SCREEN || space == OL_SPACE_AUTOMAP;
}

// ---- Default resolvers -------------------------------------------------

bool DefaultToRef(void* /*context*/, ol_unit unit, ol_unit_ref* out) noexcept {
    if (OL_HANDLE_IS_NULL(unit)) return false;
    try {
        uint32_t type = 0;
        uint32_t id = 0;
        if (!units::unit_service_instance().handles().resolve(unit.value, type, id)) return false;
        out->type = type;
        out->id = id;
        return true;
    } catch (...) {
        return false;
    }
}

ol_unit DefaultToHandle(void* /*context*/, ol_unit_ref ref) noexcept {
    try {
        return ol_unit{units::unit_service_instance().handles().acquire(ref.type, ref.id)};
    } catch (...) {
        return ol_unit{0};
    }
}

bool DefaultImage(void* /*context*/, ol_image image, uint64_t* out) noexcept {
    *out = image.value;
    return true;
}

// ---- Table thunks ------------------------------------------------------

#define OL_WV_CURRENT_OR_UNAVAILABLE()             \
    WorldViewService* svc = CurrentWorldViewService(); \
    if (svc == nullptr) return OL_ERR_UNAVAILABLE

ol_result OL_CALL ApiProject(ol_plugin self, uint32_t from, uint32_t to, ol_view_point in,
                             ol_view_point* out) OL_NOEXCEPT {
    OL_WV_CURRENT_OR_UNAVAILABLE();
    return svc->Project(self, from, to, in, out);
}
ol_result OL_CALL ApiGetCursor(ol_plugin self, ol_cursor_info* out) OL_NOEXCEPT {
    OL_WV_CURRENT_OR_UNAVAILABLE();
    return svc->GetCursor(self, out);
}
ol_result OL_CALL ApiGetVisibleArea(ol_plugin self, ol_view_area* out) OL_NOEXCEPT {
    OL_WV_CURRENT_OR_UNAVAILABLE();
    return svc->GetVisibleArea(self, out);
}
ol_result OL_CALL ApiLineOfSight(ol_plugin self, ol_view_point from, ol_view_point to, uint32_t flags,
                                 int32_t* outVisible) OL_NOEXCEPT {
    OL_WV_CURRENT_OR_UNAVAILABLE();
    return svc->LineOfSight(self, from, to, flags, outVisible);
}
ol_result OL_CALL ApiUnitLineOfSight(ol_plugin self, ol_unit from, ol_unit to, uint32_t flags,
                                     int32_t* outVisible) OL_NOEXCEPT {
    OL_WV_CURRENT_OR_UNAVAILABLE();
    return svc->UnitLineOfSight(self, from, to, flags, outVisible);
}
ol_result OL_CALL ApiEnumExits(ol_plugin self, uint32_t areaId, ol_level_exit* out, uint32_t capacity,
                               uint32_t* outCount) OL_NOEXCEPT {
    OL_WV_CURRENT_OR_UNAVAILABLE();
    return svc->EnumExits(self, areaId, out, capacity, outCount);
}
ol_result OL_CALL ApiEnumPresets(ol_plugin self, uint32_t areaId, ol_level_preset* out, uint32_t capacity,
                                 uint32_t* outCount) OL_NOEXCEPT {
    OL_WV_CURRENT_OR_UNAVAILABLE();
    return svc->EnumPresets(self, areaId, out, capacity, outCount);
}
ol_result OL_CALL ApiGetMapSeed(ol_plugin self, uint32_t* outSeed) OL_NOEXCEPT {
    OL_WV_CURRENT_OR_UNAVAILABLE();
    return svc->GetMapSeed(self, outSeed);
}
ol_result OL_CALL ApiAddUnitDisplayHook(ol_plugin self, int32_t priority, ol_unit_display_fn callback,
                                        void* userData, ol_view_hook* outHook) OL_NOEXCEPT {
    OL_WV_CURRENT_OR_UNAVAILABLE();
    return svc->AddUnitDisplayHook(self, priority, callback, userData, outHook);
}
ol_result OL_CALL ApiAddGroundLabelFilter(ol_plugin self, int32_t priority, ol_ground_label_fn callback,
                                          void* userData, ol_view_hook* outHook) OL_NOEXCEPT {
    OL_WV_CURRENT_OR_UNAVAILABLE();
    return svc->AddGroundLabelFilter(self, priority, callback, userData, outHook);
}
ol_result OL_CALL ApiSetShowItemsVote(ol_plugin self, uint32_t vote) OL_NOEXCEPT {
    OL_WV_CURRENT_OR_UNAVAILABLE();
    return svc->SetShowItemsVote(self, vote);
}
ol_result OL_CALL ApiGetShowItems(ol_plugin self, int32_t* outShown) OL_NOEXCEPT {
    OL_WV_CURRENT_OR_UNAVAILABLE();
    return svc->GetShowItems(self, outShown);
}
ol_result OL_CALL ApiSetShowHiddenItems(ol_plugin self, int32_t show) OL_NOEXCEPT {
    OL_WV_CURRENT_OR_UNAVAILABLE();
    return svc->SetShowHiddenItems(self, show);
}
ol_result OL_CALL ApiRemoveHook(ol_plugin self, ol_view_hook hook) OL_NOEXCEPT {
    OL_WV_CURRENT_OR_UNAVAILABLE();
    return svc->RemoveWorldHook(self, hook);
}

#undef OL_WV_CURRENT_OR_UNAVAILABLE

// ---- Core hook thunks (host -> core) -----------------------------------

uint32_t OL_CALL CoreUnitDisplay(ol_unit_ref unit, ol_color* ioColor, const ol_uix_text_sink* lines,
                                 void* coreContext) OL_NOEXCEPT {
    if (coreContext == nullptr) return OL_DECIDE_PASS;
    return static_cast<WorldViewService*>(coreContext)->DispatchUnitDisplay(unit, ioColor, lines);
}
uint32_t OL_CALL CoreGroundLabel(ol_unit_ref item, int32_t classicMode, ol_ground_label* ioLabel,
                                 const ol_uix_text_sink* text, void* coreContext) OL_NOEXCEPT {
    if (coreContext == nullptr) return OL_DECIDE_PASS;
    return static_cast<WorldViewService*>(coreContext)->DispatchGroundLabel(item, classicMode, ioLabel, text);
}
void OL_CALL CoreAutomapHeader(uint32_t areaId, const ol_uix_text_sink* lines, void* coreContext) OL_NOEXCEPT {
    if (coreContext == nullptr) return;
    static_cast<WorldViewService*>(coreContext)->DispatchAutomapHeader(areaId, lines);
}
uint32_t OL_CALL CoreTerrorLabel(uint32_t areaId, const ol_uix_text_sink* label, void* coreContext) OL_NOEXCEPT {
    if (coreContext == nullptr) return OL_DECIDE_PASS;
    return static_cast<WorldViewService*>(coreContext)->DispatchTerrorLabel(areaId, label);
}
void OL_CALL CoreAutomapChanged(void* coreContext) OL_NOEXCEPT {
    if (coreContext != nullptr) static_cast<WorldViewService*>(coreContext)->HostAutomapChanged();
}
void OL_CALL CoreTerrorZonesChanged(void* coreContext) OL_NOEXCEPT {
    if (coreContext != nullptr) static_cast<WorldViewService*>(coreContext)->HostTerrorZonesChanged();
}
void OL_CALL CoreShowItemsChanged(int32_t shown, void* coreContext) OL_NOEXCEPT {
    if (coreContext != nullptr) static_cast<WorldViewService*>(coreContext)->HostShowItemsChanged(shown);
}

} // namespace

WorldViewService* CurrentWorldViewService() noexcept { return g_current; }

// ---- Construction ------------------------------------------------------

WorldViewService::WorldViewService() noexcept {
    table_.structSize = OL_WORLD_VIEW_API_V1_SIZE;
    table_.version = OL_WORLD_VIEW_VERSION;
    table_.project = ApiProject;
    table_.getCursor = ApiGetCursor;
    table_.getVisibleArea = ApiGetVisibleArea;
    table_.lineOfSight = ApiLineOfSight;
    table_.unitLineOfSight = ApiUnitLineOfSight;
    table_.enumExits = ApiEnumExits;
    table_.enumPresets = ApiEnumPresets;
    table_.getMapSeed = ApiGetMapSeed;
    table_.addUnitDisplayHook = ApiAddUnitDisplayHook;
    table_.addGroundLabelFilter = ApiAddGroundLabelFilter;
    table_.setShowItemsVote = ApiSetShowItemsVote;
    table_.getShowItems = ApiGetShowItems;
    table_.setShowHiddenItems = ApiSetShowHiddenItems;
    table_.removeHook = ApiRemoveHook;

    coreHooks_.structSize = OL_WORLD_VIEW_CORE_HOOKS_V1_SIZE;
    coreHooks_.reserved = 0;
    coreHooks_.unitDisplay = CoreUnitDisplay;
    coreHooks_.groundLabel = CoreGroundLabel;
    coreHooks_.automapHeader = CoreAutomapHeader;
    coreHooks_.terrorLabel = CoreTerrorLabel;
    coreHooks_.automapChanged = CoreAutomapChanged;
    coreHooks_.terrorZonesChanged = CoreTerrorZonesChanged;
    coreHooks_.showItemsChanged = CoreShowItemsChanged;

    SetUnitResolver(nullptr);
    SetImageResolver(nullptr);
    g_current = this;
}

WorldViewService::~WorldViewService() {
    if (g_current == this) g_current = nullptr;
}

// ---- Configuration -----------------------------------------------------

ol_result WorldViewService::SetBackend(const ol_world_view_backend* backend, void* userData) noexcept {
    if (backend != nullptr) {
        if (backend->structSize < offsetof(ol_world_view_backend, bindCore)) return OL_ERR_BAD_STRUCT_SIZE;
        if (backend->reserved != 0) return OL_ERR_INVALID_ARG;
    }

    std::vector<Listener> listeners;
    bool wasBound = false;
    {
        std::lock_guard lock(mutex_);
        wasBound = backend_ != nullptr;
        backend_ = nullptr;
        backendUserData_ = nullptr;
        backendSize_ = 0;
        ++bindGeneration_;
        maskSent_ = false;
        showSent_ = false;
        listeners = listeners_;
    }

    // The previous host's session ends first (a direct rebind included), so
    // listeners drop the host ids it gave out before the new host replays.
    if (wasBound) {
        for (const auto& l : listeners) l.fn(l.context, false);
    }
    if (backend == nullptr) return OL_OK;

    {
        BackendRef ref{backend, userData, backend->structSize};
        if (auto bind = OL_WV_SLOT(ref, bindCore)) {
            const int32_t rc = bind(&coreHooks_, this, userData);
            if (rc != OL_OK) {
                if (!wasBound) {
                    for (const auto& l : listeners) l.fn(l.context, false);
                }
                return rc;
            }
        }
        {
            std::lock_guard lock(mutex_);
            backend_ = backend;
            backendUserData_ = userData;
            backendSize_ = backend->structSize;
        }
        SyncActiveHooks(true);
        (void)SyncShowItems(true);
    }
    for (const auto& l : listeners) l.fn(l.context, true);
    return OL_OK;
}

BackendRef WorldViewService::Backend() const noexcept {
    std::lock_guard lock(mutex_);
    return BackendRef{backend_, backendUserData_, backendSize_};
}

bool WorldViewService::Bound() const noexcept {
    std::lock_guard lock(mutex_);
    return backend_ != nullptr;
}

void WorldViewService::SetUnitResolver(const UnitResolver* resolver) noexcept {
    std::lock_guard lock(mutex_);
    if (resolver != nullptr && resolver->toRef != nullptr && resolver->toHandle != nullptr) {
        unitResolver_ = *resolver;
    } else {
        unitResolver_ = UnitResolver{nullptr, DefaultToRef, DefaultToHandle};
    }
}

void WorldViewService::SetImageResolver(const ImageResolver* resolver) noexcept {
    std::lock_guard lock(mutex_);
    if (resolver != nullptr && resolver->toHostId != nullptr) {
        imageResolver_ = *resolver;
    } else {
        imageResolver_ = ImageResolver{nullptr, DefaultImage};
    }
}

void WorldViewService::SetEventSink(EventSinkFn fn, void* context) noexcept {
    std::lock_guard lock(mutex_);
    eventSink_ = fn;
    eventContext_ = context;
}

void WorldViewService::SetLogSink(LogSinkFn fn, void* context) noexcept {
    std::lock_guard lock(mutex_);
    logSink_ = fn;
    logContext_ = context;
}

void WorldViewService::SetUiThread(std::thread::id id) noexcept {
    std::lock_guard lock(mutex_);
    uiThread_ = id;
}

bool WorldViewService::OnUiThread() const noexcept {
    std::lock_guard lock(mutex_);
    return uiThread_ == std::thread::id{} || uiThread_ == std::this_thread::get_id();
}

ol_result WorldViewService::CheckUi() const noexcept {
    return OnUiThread() ? static_cast<ol_result>(OL_OK) : static_cast<ol_result>(OL_ERR_WRONG_THREAD);
}

void WorldViewService::AddBindListener(BindListenerFn fn, void* context) noexcept {
    if (fn == nullptr) return;
    std::lock_guard lock(mutex_);
    try {
        listeners_.push_back(Listener{fn, context});
    } catch (...) {
    }
}

void WorldViewService::RemoveBindListener(BindListenerFn fn, void* context) noexcept {
    std::lock_guard lock(mutex_);
    std::erase_if(listeners_, [&](const Listener& l) { return l.fn == fn && l.context == context; });
}

// ---- Shared helpers ----------------------------------------------------

bool WorldViewService::UnitToRef(ol_unit unit, ol_unit_ref* out) const noexcept {
    if (out == nullptr || OL_HANDLE_IS_NULL(unit)) return false;
    UnitResolver r;
    {
        std::lock_guard lock(mutex_);
        r = unitResolver_;
    }
    return r.toRef(r.context, unit, out);
}

ol_unit WorldViewService::RefToUnit(ol_unit_ref ref) const noexcept {
    UnitResolver r;
    {
        std::lock_guard lock(mutex_);
        r = unitResolver_;
    }
    return r.toHandle(r.context, ref);
}

bool WorldViewService::ImageToHostId(ol_image image, uint64_t* out) const noexcept {
    if (out == nullptr) return false;
    ImageResolver r;
    {
        std::lock_guard lock(mutex_);
        r = imageResolver_;
    }
    return r.toHostId(r.context, image, out);
}

void WorldViewService::Emit(uint32_t eventId) const noexcept {
    EventSinkFn fn;
    void* context;
    {
        std::lock_guard lock(mutex_);
        fn = eventSink_;
        context = eventContext_;
    }
    if (fn != nullptr) fn(context, eventId);
}

void WorldViewService::Log(const char* line) const noexcept {
    LogSinkFn fn;
    void* context;
    {
        std::lock_guard lock(mutex_);
        fn = logSink_;
        context = logContext_;
    }
    if (fn != nullptr && line != nullptr) fn(context, line);
}

// ---- Hooks -------------------------------------------------------------

ol_result WorldViewService::AddHook(ol_plugin self, HookKind kind, int32_t priority, void (*fn)(void), void* userData,
                                    ol_view_hook* outHook) noexcept {
    if (OL_HANDLE_IS_NULL(self) || fn == nullptr || outHook == nullptr) return OL_ERR_INVALID_ARG;
    const ol_result ui = CheckUi();
    if (ui != OL_OK) return ui;
    {
        const BackendRef be = Backend();
        if (be && OL_WV_SLOT(be, bindCore) == nullptr) return OL_ERR_UNSUPPORTED;
    }
    {
        std::lock_guard lock(mutex_);
        const auto mine = std::count_if(hooks_.begin(), hooks_.end(), [&](const Hook& h) {
            return h.plugin == self.value && h.kind == kind;
        });
        if (static_cast<size_t>(mine) >= kMaxHooksPerPluginKind) return OL_ERR_LIMIT;
        Hook h;
        h.handle = nextHook_++;
        h.plugin = self.value;
        h.kind = kind;
        h.priority = priority;
        h.seq = nextSeq_++;
        h.fn = fn;
        h.userData = userData;
        try {
            hooks_.push_back(h);
        } catch (...) {
            return OL_ERR_INTERNAL;
        }
        outHook->value = h.handle;
    }
    SyncActiveHooks(false);
    return OL_OK;
}

ol_result WorldViewService::RemoveHook(ol_plugin self, ol_view_hook hook, uint32_t kindMask) noexcept {
    if (OL_HANDLE_IS_NULL(self) || OL_HANDLE_IS_NULL(hook)) return OL_ERR_INVALID_ARG;
    const ol_result ui = CheckUi();
    if (ui != OL_OK) return ui;
    {
        std::lock_guard lock(mutex_);
        auto it = std::find_if(hooks_.begin(), hooks_.end(), [&](const Hook& h) { return h.handle == hook.value; });
        if (it == hooks_.end()) return OL_ERR_STALE_HANDLE;
        if ((HookBit(it->kind) & kindMask) == 0) return OL_ERR_INVALID_ARG;
        if (it->plugin != self.value) return OL_ERR_DENIED;
        hooks_.erase(it);
    }
    SyncActiveHooks(false);
    return OL_OK;
}

uint32_t WorldViewService::ActiveHookMask() const noexcept {
    std::lock_guard lock(mutex_);
    uint32_t mask = 0;
    for (const auto& h : hooks_) mask |= HookBit(h.kind);
    return mask;
}

std::vector<WorldViewService::Hook> WorldViewService::ChainSnapshot(HookKind kind) const {
    std::vector<Hook> chain;
    {
        std::lock_guard lock(mutex_);
        for (const auto& h : hooks_) {
            if (h.kind == kind) chain.push_back(h);
        }
    }
    std::stable_sort(chain.begin(), chain.end(), [](const Hook& a, const Hook& b) {
        if (a.priority != b.priority) return a.priority < b.priority;
        return a.seq < b.seq;
    });
    return chain;
}

bool WorldViewService::HookLive(uint64_t handle) const noexcept {
    std::lock_guard lock(mutex_);
    return std::any_of(hooks_.begin(), hooks_.end(), [&](const Hook& h) { return h.handle == handle; });
}

void WorldViewService::NoteConsumeAsPass(uint64_t handle, const char* point) noexcept {
    bool first = false;
    {
        std::lock_guard lock(mutex_);
        for (auto& h : hooks_) {
            if (h.handle == handle && !h.consumeLogged) {
                h.consumeLogged = true;
                first = true;
            }
        }
    }
    if (first) {
        char line[160];
        std::snprintf(line, sizeof(line), "world_view: hook %llu returned CONSUME at %s; counted as PASS",
                      static_cast<unsigned long long>(handle), point);
        Log(line);
    }
}

void WorldViewService::SyncActiveHooks(bool force) noexcept {
    uint32_t mask = 0;
    uint64_t generation = 0;
    BackendRef be;
    {
        std::lock_guard lock(mutex_);
        for (const auto& h : hooks_) mask |= HookBit(h.kind);
        if (!force && maskSent_ && sentMask_ == mask) return;
        be = BackendRef{backend_, backendUserData_, backendSize_};
        generation = bindGeneration_;
    }
    auto set = OL_WV_SLOT(be, setActiveHooks);
    if (set == nullptr) return;
    if (set(mask, be.userData) != OL_OK) return;
    std::lock_guard lock(mutex_);
    if (generation == bindGeneration_) {
        maskSent_ = true;
        sentMask_ = mask;
    }
}

// ---- Show items [IT-11] ------------------------------------------------

uint32_t WorldViewService::MergedVoteLocked() const noexcept {
    bool on = false;
    for (const auto& v : votes_) {
        if (v.vote == OL_SHOW_ITEMS_VOTE_OFF) return OL_SHOW_ITEMS_VOTE_OFF;
        if (v.vote == OL_SHOW_ITEMS_VOTE_ON) on = true;
    }
    return on ? OL_SHOW_ITEMS_VOTE_ON : OL_SHOW_ITEMS_VOTE_NONE;
}

int32_t WorldViewService::MergedShowHiddenLocked() const noexcept {
    for (const auto& v : votes_) {
        if (v.showHidden != 0) return 1;
    }
    return 0;
}

uint32_t WorldViewService::MergedVote() const noexcept {
    std::lock_guard lock(mutex_);
    return MergedVoteLocked();
}

int32_t WorldViewService::MergedShowHidden() const noexcept {
    std::lock_guard lock(mutex_);
    return MergedShowHiddenLocked();
}

ol_result WorldViewService::SyncShowItems(bool force) noexcept {
    uint32_t vote = 0;
    int32_t hidden = 0;
    uint64_t generation = 0;
    BackendRef be;
    {
        std::lock_guard lock(mutex_);
        vote = MergedVoteLocked();
        hidden = MergedShowHiddenLocked();
        if (backend_ == nullptr) return OL_OK;
        if (!force && showSent_ && sentVote_ == vote && sentShowHidden_ == hidden) return OL_OK;
        if (force && !showSent_ && votes_.empty()) return OL_OK; // nothing to replay
        be = BackendRef{backend_, backendUserData_, backendSize_};
        generation = bindGeneration_;
    }
    auto set = OL_WV_SLOT(be, setShowItems);
    if (set == nullptr) return OL_ERR_UNSUPPORTED;
    const int32_t rc = set(vote, hidden, be.userData);
    if (rc != OL_OK) return rc;
    std::lock_guard lock(mutex_);
    if (generation == bindGeneration_) {
        showSent_ = true;
        sentVote_ = vote;
        sentShowHidden_ = hidden;
    }
    return OL_OK;
}

ol_result WorldViewService::SetShowItemsVote(ol_plugin self, uint32_t vote) noexcept {
    if (OL_HANDLE_IS_NULL(self) || vote > OL_SHOW_ITEMS_VOTE_OFF) return OL_ERR_INVALID_ARG;
    const ol_result ui = CheckUi();
    if (ui != OL_OK) return ui;
    {
        const BackendRef be = Backend();
        if (be && OL_WV_SLOT(be, setShowItems) == nullptr) return OL_ERR_UNSUPPORTED;
    }
    {
        std::lock_guard lock(mutex_);
        auto it = std::find_if(votes_.begin(), votes_.end(), [&](const Vote& v) { return v.plugin == self.value; });
        try {
            if (it == votes_.end()) it = votes_.insert(votes_.end(), Vote{self.value, 0, 0});
        } catch (...) {
            return OL_ERR_INTERNAL;
        }
        it->vote = vote;
        if (it->vote == OL_SHOW_ITEMS_VOTE_NONE && it->showHidden == 0) votes_.erase(it);
    }
    return SyncShowItems(false);
}

ol_result WorldViewService::SetShowHiddenItems(ol_plugin self, int32_t show) noexcept {
    if (OL_HANDLE_IS_NULL(self)) return OL_ERR_INVALID_ARG;
    const ol_result ui = CheckUi();
    if (ui != OL_OK) return ui;
    {
        const BackendRef be = Backend();
        if (be && OL_WV_SLOT(be, setShowItems) == nullptr) return OL_ERR_UNSUPPORTED;
    }
    {
        std::lock_guard lock(mutex_);
        auto it = std::find_if(votes_.begin(), votes_.end(), [&](const Vote& v) { return v.plugin == self.value; });
        try {
            if (it == votes_.end()) it = votes_.insert(votes_.end(), Vote{self.value, 0, 0});
        } catch (...) {
            return OL_ERR_INTERNAL;
        }
        it->showHidden = show != 0 ? 1 : 0;
        if (it->vote == OL_SHOW_ITEMS_VOTE_NONE && it->showHidden == 0) votes_.erase(it);
    }
    return SyncShowItems(false);
}

ol_result WorldViewService::GetShowItems(ol_plugin /*self*/, int32_t* outShown) noexcept {
    if (outShown == nullptr) return OL_ERR_INVALID_ARG;
    const ol_result ui = CheckUi();
    if (ui != OL_OK) return ui;
    const BackendRef be = Backend();
    if (!be) return OL_ERR_UNAVAILABLE;
    auto get = OL_WV_SLOT(be, getShowItems);
    if (get == nullptr) return OL_ERR_UNSUPPORTED;
    int32_t shown = 0;
    const int32_t rc = get(&shown, be.userData);
    if (rc != OL_OK) return rc;
    *outShown = shown != 0 ? 1 : 0;
    return OL_OK;
}

// ---- Unload ------------------------------------------------------------

void WorldViewService::OnPluginUnload(ol_plugin plugin) noexcept {
    if (OL_HANDLE_IS_NULL(plugin)) return;
    {
        std::lock_guard lock(mutex_);
        // Newest first (reverse registration order).
        for (auto it = hooks_.end(); it != hooks_.begin();) {
            --it;
            if (it->plugin == plugin.value) it = hooks_.erase(it);
        }
        std::erase_if(votes_, [&](const Vote& v) { return v.plugin == plugin.value; });
    }
    SyncActiveHooks(false);
    (void)SyncShowItems(false);
}

// ---- Projections [WU-10] -----------------------------------------------

ol_result WorldViewService::Project(ol_plugin /*self*/, uint32_t from, uint32_t to, ol_view_point in,
                                    ol_view_point* out) noexcept {
    if (out == nullptr || !ValidSpace(from) || !ValidSpace(to)) return OL_ERR_INVALID_ARG;
    const ol_result ui = CheckUi();
    if (ui != OL_OK) return ui;
    const BackendRef be = Backend();
    if (!be) return OL_ERR_UNAVAILABLE;
    auto project = OL_WV_SLOT(be, project);
    if (project == nullptr) return OL_ERR_UNSUPPORTED;
    if (from == OL_SPACE_AUTOMAP || to == OL_SPACE_AUTOMAP) {
        // The automap space exists only while the automap is shown.
        auto state = OL_WV_SLOT(be, getAutomapState);
        if (state == nullptr) return OL_ERR_UNSUPPORTED;
        ol_automap_state s{};
        s.structSize = static_cast<uint32_t>(sizeof(s));
        const int32_t rc = state(&s, be.userData);
        if (rc != OL_OK) return rc;
        if (s.open == 0) return OL_ERR_UNAVAILABLE;
    }
    if (from == to) {
        *out = in;
        return OL_OK;
    }
    ol_view_point result{};
    const int32_t rc = project(from, to, in, &result, be.userData);
    if (rc != OL_OK) return rc;
    *out = result;
    return OL_OK;
}

ol_result WorldViewService::GetCursor(ol_plugin /*self*/, ol_cursor_info* out) noexcept {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    if (!OutSizeOk(out)) return OL_ERR_BAD_STRUCT_SIZE;
    const ol_result ui = CheckUi();
    if (ui != OL_OK) return ui;
    const BackendRef be = Backend();
    if (!be) return OL_ERR_UNAVAILABLE;
    auto get = OL_WV_SLOT(be, getCursor);
    if (get == nullptr) return OL_ERR_UNSUPPORTED;
    ol_world_view_be_cursor c{};
    c.structSize = static_cast<uint32_t>(sizeof(c));
    const int32_t rc = get(&c, be.userData);
    if (rc != OL_OK) return rc;
    ol_cursor_info full{};
    full.structSize = static_cast<uint32_t>(sizeof(full));
    full.overUi = c.overUi != 0 ? 1u : 0u;
    full.screen = c.screen;
    full.world = c.world;
    if (c.hovered.type != 0 || c.hovered.id != 0) full.hovered = RefToUnit(c.hovered);
    CopyOut(out, full);
    return OL_OK;
}

ol_result WorldViewService::GetVisibleArea(ol_plugin /*self*/, ol_view_area* out) noexcept {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    if (!OutSizeOk(out)) return OL_ERR_BAD_STRUCT_SIZE;
    const ol_result ui = CheckUi();
    if (ui != OL_OK) return ui;
    const BackendRef be = Backend();
    if (!be) return OL_ERR_UNAVAILABLE;
    auto get = OL_WV_SLOT(be, getVisibleArea);
    if (get == nullptr) return OL_ERR_UNSUPPORTED;
    ol_view_area full{};
    full.structSize = static_cast<uint32_t>(sizeof(full));
    const int32_t rc = get(&full, be.userData);
    if (rc != OL_OK) return rc;
    full.structSize = static_cast<uint32_t>(sizeof(full));
    // A host may report the corners in either order; plugins get min <= max.
    if (full.worldMin.x > full.worldMax.x) std::swap(full.worldMin.x, full.worldMax.x);
    if (full.worldMin.y > full.worldMax.y) std::swap(full.worldMin.y, full.worldMax.y);
    CopyOut(out, full);
    return OL_OK;
}

// ---- Line of sight [WU-11] ---------------------------------------------

ol_result WorldViewService::LineOfSight(ol_plugin /*self*/, ol_view_point from, ol_view_point to, uint32_t flags,
                                        int32_t* outVisible) noexcept {
    if (outVisible == nullptr || (flags & ~kKnownLosFlags) != 0) return OL_ERR_INVALID_ARG;
    const ol_result ui = CheckUi();
    if (ui != OL_OK) return ui;
    const BackendRef be = Backend();
    if (!be) return OL_ERR_UNAVAILABLE;
    auto los = OL_WV_SLOT(be, lineOfSight);
    if (los == nullptr) return OL_ERR_UNSUPPORTED;
    int32_t visible = 0;
    const int32_t rc = los(from, to, flags, &visible, be.userData);
    if (rc != OL_OK) return rc;
    *outVisible = visible != 0 ? 1 : 0;
    return OL_OK;
}

ol_result WorldViewService::UnitLineOfSight(ol_plugin /*self*/, ol_unit from, ol_unit to, uint32_t flags,
                                            int32_t* outVisible) noexcept {
    if (outVisible == nullptr || (flags & ~kKnownLosFlags) != 0) return OL_ERR_INVALID_ARG;
    if (OL_HANDLE_IS_NULL(from) || OL_HANDLE_IS_NULL(to)) return OL_ERR_INVALID_ARG;
    const ol_result ui = CheckUi();
    if (ui != OL_OK) return ui;
    const BackendRef be = Backend();
    if (!be) return OL_ERR_UNAVAILABLE;
    auto los = OL_WV_SLOT(be, unitLineOfSight);
    if (los == nullptr) return OL_ERR_UNSUPPORTED;
    ol_unit_ref a{};
    ol_unit_ref b{};
    if (!UnitToRef(from, &a) || !UnitToRef(to, &b)) return OL_ERR_STALE_HANDLE;
    int32_t visible = 0;
    const int32_t rc = los(a, b, flags, &visible, be.userData);
    if (rc != OL_OK) return rc;
    *outVisible = visible != 0 ? 1 : 0;
    return OL_OK;
}

// ---- Level facts [LG-03] (ANY) -------------------------------------------

ol_result WorldViewService::EnumExits(ol_plugin /*self*/, uint32_t areaId, ol_level_exit* out, uint32_t capacity,
                                      uint32_t* outCount) noexcept {
    if (outCount == nullptr) return OL_ERR_INVALID_ARG;
    if (capacity != 0 && out == nullptr) return OL_ERR_INVALID_ARG;
    const BackendRef be = Backend();
    if (!be) return OL_ERR_UNAVAILABLE;
    auto en = OL_WV_SLOT(be, enumExits);
    if (en == nullptr) return OL_ERR_UNSUPPORTED;
    std::vector<ol_level_exit> all;
    const ol_result rc = FetchArray<ol_level_exit>(
        [&](ol_level_exit* buf, uint32_t cap, uint32_t* count) { return en(areaId, buf, cap, count, be.userData); },
        all);
    if (rc != OL_OK) return rc;
    return CopyOutStructs(all, out, capacity, outCount);
}

ol_result WorldViewService::EnumPresets(ol_plugin /*self*/, uint32_t areaId, ol_level_preset* out, uint32_t capacity,
                                        uint32_t* outCount) noexcept {
    if (outCount == nullptr) return OL_ERR_INVALID_ARG;
    if (capacity != 0 && out == nullptr) return OL_ERR_INVALID_ARG;
    const BackendRef be = Backend();
    if (!be) return OL_ERR_UNAVAILABLE;
    auto en = OL_WV_SLOT(be, enumPresets);
    if (en == nullptr) return OL_ERR_UNSUPPORTED;
    std::vector<ol_level_preset> all;
    const ol_result rc = FetchArray<ol_level_preset>(
        [&](ol_level_preset* buf, uint32_t cap, uint32_t* count) { return en(areaId, buf, cap, count, be.userData); },
        all);
    if (rc != OL_OK) return rc;
    return CopyOutStructs(all, out, capacity, outCount);
}

ol_result WorldViewService::GetMapSeed(ol_plugin /*self*/, uint32_t* outSeed) noexcept {
    if (outSeed == nullptr) return OL_ERR_INVALID_ARG;
    const BackendRef be = Backend();
    if (!be) return OL_ERR_UNAVAILABLE;
    auto get = OL_WV_SLOT(be, getMapSeed);
    if (get == nullptr) return OL_ERR_UNSUPPORTED;
    uint32_t seed = 0;
    const int32_t rc = get(&seed, be.userData);
    if (rc != OL_OK) return rc;
    *outSeed = seed;
    return OL_OK;
}

// ---- Display hooks [TT-07, IT-11] --------------------------------------

ol_result WorldViewService::AddUnitDisplayHook(ol_plugin self, int32_t priority, ol_unit_display_fn callback,
                                               void* userData, ol_view_hook* outHook) noexcept {
    return AddHook(self, HookKind::UnitDisplay, priority, reinterpret_cast<void (*)(void)>(callback), userData,
                   outHook);
}

ol_result WorldViewService::AddGroundLabelFilter(ol_plugin self, int32_t priority, ol_ground_label_fn callback,
                                                 void* userData, ol_view_hook* outHook) noexcept {
    return AddHook(self, HookKind::GroundLabel, priority, reinterpret_cast<void (*)(void)>(callback), userData,
                   outHook);
}

ol_result WorldViewService::RemoveWorldHook(ol_plugin self, ol_view_hook hook) noexcept {
    return RemoveHook(self, hook, kWorldViewHookKinds);
}

// ---- Decision points ---------------------------------------------------

uint32_t WorldViewService::DispatchUnitDisplay(ol_unit_ref unit, ol_color* ioColor,
                                               const ol_uix_text_sink* lines) noexcept {
    if (ioColor == nullptr) return OL_DECIDE_PASS;
    try {
        const auto chain = ChainSnapshot(HookKind::UnitDisplay);
        if (chain.empty()) return OL_DECIDE_PASS;
        ol_unit_display_query query{};
        query.structSize = static_cast<uint32_t>(sizeof(query));
        query.unitType = unit.type;
        query.unit = RefToUnit(unit);
        query.defaultColor = *ioColor;
        ScratchSink scratch;
        for (const auto& h : chain) {
            if (!HookLive(h.handle)) continue; // removed by an earlier link
            ol_color color = *ioColor;
            scratch.Clear();
            const auto fn = reinterpret_cast<ol_unit_display_fn>(h.fn);
            const uint32_t decision = fn(&query, &color, scratch.Sink(), h.userData);
            if (decision == OL_DECIDE_HANDLED) {
                *ioColor = color;
                if (!scratch.Text().empty() && HostSinkUsable(lines)) {
                    (void)WriteHostSink(lines, scratch.Text(), false);
                }
                return OL_DECIDE_HANDLED;
            }
            if (decision == OL_DECIDE_CONSUME) NoteConsumeAsPass(h.handle, "unit display");
        }
    } catch (...) {
    }
    return OL_DECIDE_PASS;
}

uint32_t WorldViewService::DispatchGroundLabel(ol_unit_ref item, int32_t classicMode, ol_ground_label* ioLabel,
                                               const ol_uix_text_sink* text) noexcept {
    if (ioLabel == nullptr || ioLabel->structSize < sizeof(uint32_t)) return OL_DECIDE_PASS;
    try {
        const auto chain = ChainSnapshot(HookKind::GroundLabel);
        if (chain.empty()) return OL_DECIDE_PASS;

        // The stock label as the host passed it (fields past its structSize
        // read as zero).
        ol_ground_label stock{};
        const uint32_t hostSize =
            ioLabel->structSize < sizeof(ol_ground_label) ? ioLabel->structSize : static_cast<uint32_t>(sizeof(ol_ground_label));
        std::memcpy(&stock, ioLabel, hostSize);
        stock.structSize = static_cast<uint32_t>(sizeof(stock));

        std::string stockText;
        (void)ReadHostSink(text, stockText);

        ol_ground_label_query query{};
        query.structSize = static_cast<uint32_t>(sizeof(query));
        query.classicMode = classicMode != 0 ? 1u : 0u;
        query.item = RefToUnit(item);
        query.stock = stock;

        ScratchSink scratch;
        for (const auto& h : chain) {
            if (!HookLive(h.handle)) continue;
            ol_ground_label label = stock;
            scratch.Assign(stockText);
            const auto fn = reinterpret_cast<ol_ground_label_fn>(h.fn);
            const uint32_t decision = fn(&query, &label, scratch.Sink(), h.userData);
            if (decision == OL_DECIDE_CONSUME) return OL_DECIDE_CONSUME; // hide the label
            if (decision == OL_DECIDE_HANDLED) {
                label.structSize = hostSize;
                std::memcpy(ioLabel, &label, hostSize);
                if (HostSinkUsable(text) && scratch.Text() != stockText) {
                    (void)WriteHostSink(text, scratch.Text(), true);
                }
                return OL_DECIDE_HANDLED;
            }
        }
    } catch (...) {
    }
    return OL_DECIDE_PASS;
}

void WorldViewService::DispatchAutomapHeader(uint32_t areaId, const ol_uix_text_sink* lines) noexcept {
    try {
        const auto chain = ChainSnapshot(HookKind::AutomapHeader);
        if (chain.empty()) return;
        ScratchSink scratch;
        std::string collected;
        for (const auto& h : chain) {
            if (!HookLive(h.handle)) continue;
            scratch.Clear();
            const auto fn = reinterpret_cast<ol_automap_header_fn>(h.fn);
            const uint32_t decision = fn(areaId, scratch.Sink(), h.userData);
            // Header providers append: PASS and HANDLED both keep their lines;
            // HANDLED stops the chain. A header cannot be consumed.
            if (!scratch.Text().empty()) {
                if (!collected.empty() && collected.back() != '\n') collected.push_back('\n');
                collected += scratch.Text();
            }
            if (decision == OL_DECIDE_HANDLED) break;
            if (decision == OL_DECIDE_CONSUME) NoteConsumeAsPass(h.handle, "automap header");
        }
        if (!collected.empty() && HostSinkUsable(lines)) (void)WriteHostSink(lines, collected, false);
    } catch (...) {
    }
}

uint32_t WorldViewService::DispatchTerrorLabel(uint32_t areaId, const ol_uix_text_sink* label) noexcept {
    try {
        const auto chain = ChainSnapshot(HookKind::TerrorLabel);
        if (chain.empty()) return OL_DECIDE_PASS;
        ScratchSink scratch;
        for (const auto& h : chain) {
            if (!HookLive(h.handle)) continue;
            scratch.Clear();
            const auto fn = reinterpret_cast<ol_terror_label_fn>(h.fn);
            const uint32_t decision = fn(areaId, scratch.Sink(), h.userData);
            if (decision == OL_DECIDE_HANDLED) {
                if (HostSinkUsable(label)) (void)WriteHostSink(label, scratch.Text(), true);
                return OL_DECIDE_HANDLED;
            }
            if (decision == OL_DECIDE_CONSUME) NoteConsumeAsPass(h.handle, "terror label");
        }
    } catch (...) {
    }
    return OL_DECIDE_PASS;
}

void WorldViewService::HostAutomapChanged() noexcept { Emit(OL_EVENT_AUTOMAP_STATE); }
void WorldViewService::HostTerrorZonesChanged() noexcept { Emit(OL_EVENT_TERROR_ZONES); }
void WorldViewService::HostShowItemsChanged(int32_t /*shown*/) noexcept { Emit(OL_EVENT_SHOW_ITEMS); }

} // namespace openloader::world_view
