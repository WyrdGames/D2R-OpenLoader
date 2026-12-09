/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include <openloader/controller/controller_service.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace openloader::controller {

namespace {

std::atomic<ControllerService*> g_service{nullptr};

/* ---- small helpers ------------------------------------------------------- */

bool SingleBit(uint32_t v) noexcept { return v != 0 && (v & (v - 1)) == 0; }

bool PadButtons(uint32_t v) noexcept { return v != 0 && (v & ~kPadButtonMask) == 0; }

bool ValidContexts(uint32_t c) noexcept { return c != 0 && (c & ~OL_PAD_CTX_ALL) == 0; }

bool ValidWorldActionKind(uint32_t k) noexcept {
    return k >= OL_WORLD_ACTION_MOVE && k <= OL_WORLD_ACTION_CAST_RIGHT;
}

constexpr uint32_t kWorldActionFlags =
    OL_WORLD_ACTION_FROM_CONTROLLER | OL_WORLD_ACTION_HELD | OL_WORLD_ACTION_FORCE_STAND;

/* A stable id: 1..64 bytes of [A-Za-z0-9_.-]. */
bool ValidName(const char* s) noexcept {
    if (s == nullptr) return false;
    size_t n = 0;
    for (; s[n] != '\0'; ++n) {
        if (n >= kMaxNameBytes) return false;
        const char c = s[n];
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
                        c == '.' || c == '-';
        if (!ok) return false;
    }
    return n > 0;
}

bool ValidLabel(const char* s) noexcept {
    if (s == nullptr) return false;
    return std::strlen(s) <= kMaxLabelBytes;
}

uint32_t CallerSize(const void* out) noexcept {
    uint32_t size = 0;
    std::memcpy(&size, out, sizeof(size));
    return size;
}

/* Convention 1 copy-out: zero-fill the caller's struct, write the fields
 * that fit, store the bytes written into structSize. */
template <class T>
void CopyOut(T* out, const T& full) noexcept {
    const uint32_t callerSize = CallerSize(out);
    const uint32_t n = std::min<uint32_t>(callerSize, static_cast<uint32_t>(sizeof(T)));
    std::memset(static_cast<void*>(out), 0, callerSize);
    std::memcpy(static_cast<void*>(out), &full, n);
    std::memcpy(static_cast<void*>(out), &n, sizeof(n));
}

/* Output structs need room for at least structSize itself. */
bool OutSizeOk(const void* out) noexcept { return CallerSize(out) >= sizeof(uint32_t); }

bool SkillSlotValid(uint32_t slotKind, uint32_t index) noexcept {
    switch (slotKind) {
    case OL_SKILL_SLOT_LEFT:
    case OL_SKILL_SLOT_RIGHT:
    case OL_SKILL_SLOT_SWAP_LEFT:
    case OL_SKILL_SLOT_SWAP_RIGHT:
        return index == 0;
    case OL_SKILL_SLOT_HOTKEY:
        return index < 16;
    case OL_SKILL_SLOT_CONTROLLER:
        return true; /* the host's slot order; the backend checks the range */
    default:
        return false;
    }
}

/* ---- table thunks -------------------------------------------------------- */

#define OL_CTRL_FORWARD(call) \
    do { \
        ControllerService* svc_ = g_service.load(std::memory_order_acquire); \
        return svc_ != nullptr ? svc_->call : OL_ERR_UNSUPPORTED; \
    } while (0)

ol_result OL_CALL GetPointerStateEntry(ol_plugin p, ol_pointer_state* o) OL_NOEXCEPT_TYPE {
    OL_CTRL_FORWARD(GetPointerState(p, o));
}
ol_result OL_CALL AddKeyHookExEntry(ol_plugin p, const ol_key_hook_desc* d, ol_input_hook* o) OL_NOEXCEPT_TYPE {
    OL_CTRL_FORWARD(AddKeyHookEx(p, d, o));
}
ol_result OL_CALL AddWorldActionHookEntry(ol_plugin p, int32_t pri, ol_world_action_fn cb, void* ud,
                                          ol_input_rule* o) OL_NOEXCEPT_TYPE {
    OL_CTRL_FORWARD(AddWorldActionHook(p, pri, cb, ud, o));
}
ol_result OL_CALL GetSkillBindingEntry(ol_plugin p, uint32_t k, uint32_t i, ol_skill_binding* o) OL_NOEXCEPT_TYPE {
    OL_CTRL_FORWARD(GetSkillBinding(p, k, i, o));
}
ol_result OL_CALL SetSkillBindingEntry(ol_plugin p, uint32_t k, uint32_t i, uint32_t s) OL_NOEXCEPT_TYPE {
    OL_CTRL_FORWARD(SetSkillBinding(p, k, i, s));
}
ol_result OL_CALL EnumSkillBindingsEntry(ol_plugin p, ol_skill_binding* o, uint32_t c, uint32_t* n) OL_NOEXCEPT_TYPE {
    OL_CTRL_FORWARD(EnumSkillBindings(p, o, c, n));
}
ol_result OL_CALL GetControllerStateEntry(ol_plugin p, ol_controller_state* o) OL_NOEXCEPT_TYPE {
    OL_CTRL_FORWARD(GetControllerState(p, o));
}
ol_result OL_CALL RegisterChordEntry(ol_plugin p, const ol_chord_desc* d, ol_input_rule* o) OL_NOEXCEPT_TYPE {
    OL_CTRL_FORWARD(RegisterChord(p, d, o));
}
ol_result OL_CALL AddRemapEntry(ol_plugin p, const ol_pad_remap_desc* d, ol_input_rule* o) OL_NOEXCEPT_TYPE {
    OL_CTRL_FORWARD(AddRemap(p, d, o));
}
ol_result OL_CALL SetHintEntry(ol_plugin p, const ol_pad_hint_desc* d, ol_input_rule* o) OL_NOEXCEPT_TYPE {
    OL_CTRL_FORWARD(SetHint(p, d, o));
}
ol_result OL_CALL AddNavigationHookEntry(ol_plugin p, int32_t pri, ol_nav_fn cb, void* ud,
                                         ol_input_rule* o) OL_NOEXCEPT_TYPE {
    OL_CTRL_FORWARD(AddNavigationHook(p, pri, cb, ud, o));
}
ol_result OL_CALL AddInteractHookEntry(ol_plugin p, int32_t pri, ol_interact_fn cb, void* ud,
                                       ol_input_rule* o) OL_NOEXCEPT_TYPE {
    OL_CTRL_FORWARD(AddInteractHook(p, pri, cb, ud, o));
}
ol_result OL_CALL AddAimHookEntry(ol_plugin p, int32_t pri, ol_aim_fn cb, void* ud,
                                  ol_input_rule* o) OL_NOEXCEPT_TYPE {
    OL_CTRL_FORWARD(AddAimHook(p, pri, cb, ud, o));
}
ol_result OL_CALL RemoveRuleEntry(ol_plugin p, ol_input_rule r) OL_NOEXCEPT_TYPE {
    OL_CTRL_FORWARD(RemoveRule(p, r));
}
ol_result OL_CALL InjectTestInputEntry(ol_plugin p, const ol_test_input* i) OL_NOEXCEPT_TYPE {
    OL_CTRL_FORWARD(InjectTestInput(p, i));
}
ol_result OL_CALL GetInputBlockEntry(ol_plugin p, uint32_t* o) OL_NOEXCEPT_TYPE {
    OL_CTRL_FORWARD(GetInputBlock(p, o));
}
ol_result OL_CALL GetStockUiStateEntry(ol_plugin p, ol_stock_ui_state* o) OL_NOEXCEPT_TYPE {
    OL_CTRL_FORWARD(GetStockUiState(p, o));
}

#undef OL_CTRL_FORWARD

/* ---- core hook thunks (coreContext is the service) ----------------------- */

ControllerService* Self(void* coreContext) noexcept { return static_cast<ControllerService*>(coreContext); }

uint32_t OL_CALL HookWorldAction(const ol_controller_be_action* a, ol_controller_be_action* r,
                                 void* c) OL_NOEXCEPT_TYPE {
    return c != nullptr ? Self(c)->OnWorldAction(a, r) : OL_DECIDE_PASS;
}
uint32_t OL_CALL HookKeyInText(const ol_key_event* e, void* c) OL_NOEXCEPT_TYPE {
    return c != nullptr ? Self(c)->OnKeyInText(e) : OL_INPUT_PASS;
}
void OL_CALL HookInputModeChanged(uint32_t m, uint32_t p, void* c) OL_NOEXCEPT_TYPE {
    if (c != nullptr) Self(c)->OnInputModeChanged(m, p);
}
void OL_CALL HookPadButton(uint32_t b, uint32_t d, void* c) OL_NOEXCEPT_TYPE {
    if (c != nullptr) Self(c)->OnPadButton(b, d);
}
void OL_CALL HookChordFired(uint32_t i, void* c) OL_NOEXCEPT_TYPE {
    if (c != nullptr) Self(c)->OnChordFired(i);
}
uint32_t OL_CALL HookNavigate(uint32_t d, uint64_t panel, uint64_t from, uint64_t proposed, uint64_t* out,
                              void* c) OL_NOEXCEPT_TYPE {
    return c != nullptr ? Self(c)->OnNavigate(d, panel, from, proposed, out) : OL_DECIDE_PASS;
}
uint32_t OL_CALL HookInteractScore(ol_unit_ref cand, int32_t score, int32_t* out, void* c) OL_NOEXCEPT_TYPE {
    return c != nullptr ? Self(c)->OnInteractScore(cand, score, out) : OL_DECIDE_PASS;
}
uint32_t OL_CALL HookAim(uint32_t skill, float sx, float sy, ol_unit_ref proposed, int32_t wx, int32_t wy,
                         ol_unit_ref* ot, int32_t* ox, int32_t* oy, void* c) OL_NOEXCEPT_TYPE {
    return c != nullptr ? Self(c)->OnAim(skill, sx, sy, proposed, wx, wy, ot, ox, oy) : OL_DECIDE_PASS;
}
void OL_CALL HookStockUiChanged(const ol_stock_ui_state* s, void* c) OL_NOEXCEPT_TYPE {
    if (c != nullptr) Self(c)->OnStockUiChanged(s);
}
void OL_CALL HookSkillBindingChanged(void* c) OL_NOEXCEPT_TYPE {
    if (c != nullptr) Self(c)->OnSkillBindingChanged();
}

} // namespace

uint64_t UnitKey(ol_unit_ref ref) noexcept {
    return (static_cast<uint64_t>(ref.type) << 32) | ref.id;
}

ol_unit_ref UnitRefFromKey(uint64_t key) noexcept {
    ol_unit_ref ref{};
    ref.type = static_cast<uint32_t>(key >> 32);
    ref.id = static_cast<uint32_t>(key & 0xFFFFFFFFu);
    return ref;
}

/* ---- LocalHandles --------------------------------------------------------- */

uint64_t ControllerService::LocalHandles::ToHandle(uint64_t key) {
    if (key == 0) return 0;
    auto it = byKey_.find(key);
    if (it != byKey_.end()) return it->second;
    const uint64_t h = next_++;
    byKey_.emplace(key, h);
    byHandle_.emplace(h, key);
    return h;
}

uint64_t ControllerService::LocalHandles::ToKey(uint64_t handle) const {
    auto it = byHandle_.find(handle);
    return it != byHandle_.end() ? it->second : 0;
}

/* ---- construction and wiring --------------------------------------------- */

ControllerService::ControllerService() {
    table_.structSize = OL_CONTROLLER_API_V1_SIZE;
    table_.version = OL_CONTROLLER_VERSION;
    table_.getPointerState = GetPointerStateEntry;
    table_.addKeyHookEx = AddKeyHookExEntry;
    table_.addWorldActionHook = AddWorldActionHookEntry;
    table_.getSkillBinding = GetSkillBindingEntry;
    table_.setSkillBinding = SetSkillBindingEntry;
    table_.enumSkillBindings = EnumSkillBindingsEntry;
    table_.getControllerState = GetControllerStateEntry;
    table_.registerChord = RegisterChordEntry;
    table_.addRemap = AddRemapEntry;
    table_.setHint = SetHintEntry;
    table_.addNavigationHook = AddNavigationHookEntry;
    table_.addInteractHook = AddInteractHookEntry;
    table_.addAimHook = AddAimHookEntry;
    table_.removeRule = RemoveRuleEntry;
    table_.injectTestInput = InjectTestInputEntry;
    table_.getInputBlock = GetInputBlockEntry;
    table_.getStockUiState = GetStockUiStateEntry;

    hooks_.structSize = OL_CONTROLLER_CORE_HOOKS_V1_SIZE;
    hooks_.reserved = 0;
    hooks_.worldAction = HookWorldAction;
    hooks_.keyInText = HookKeyInText;
    hooks_.inputModeChanged = HookInputModeChanged;
    hooks_.padButton = HookPadButton;
    hooks_.chordFired = HookChordFired;
    hooks_.navigate = HookNavigate;
    hooks_.interactScore = HookInteractScore;
    hooks_.aim = HookAim;
    hooks_.stockUiChanged = HookStockUiChanged;
    hooks_.skillBindingChanged = HookSkillBindingChanged;

    g_service.store(this, std::memory_order_release);
}

ControllerService::~ControllerService() {
    ControllerService* expected = this;
    g_service.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
}

ol_result ControllerService::SetBackend(const ol_controller_backend* backend, void* userData) {
    ol_controller_backend copy{};
    if (backend != nullptr) {
        if (backend->structSize < offsetof(ol_controller_backend, bindCore)) return OL_ERR_BAD_STRUCT_SIZE;
        if (backend->reserved != 0) return OL_ERR_INVALID_ARG;
        /* Slots past the host's structSize stay NULL (unavailable). */
        const size_t n = std::min<size_t>(backend->structSize, sizeof(copy));
        std::memcpy(&copy, backend, n);
        copy.structSize = static_cast<uint32_t>(n);
    }
    {
        std::lock_guard lock(mutex_);
        backendCopy_ = copy;
        hasBackend_ = backend != nullptr;
        backendUserData_ = userData;
        coreBound_ = false;
        activeMask_ = 0;
        published_.reset();
    }
    if (backend == nullptr) return OL_OK;

    ol_result rc = OL_OK;
    if (copy.bindCore != nullptr) rc = copy.bindCore(&hooks_, this, userData);
    {
        std::lock_guard lock(mutex_);
        /* A later SetBackend may have replaced this one while bindCore ran. */
        if (!hasBackend_ || backendUserData_ != userData || std::memcmp(&backendCopy_, &copy, sizeof(copy)) != 0)
            return rc;
        coreBound_ = rc == OL_OK && copy.bindCore != nullptr;
        activeMask_ = ~0u; /* forces the first setActiveHooks */
    }
    if (rc != OL_OK) Log("controller: the host's bindCore failed; decision hooks are unavailable");
    PushTables();
    return rc;
}

void ControllerService::SetKeyHookBridge(const KeyHookBridge* bridge) {
    std::lock_guard lock(mutex_);
    keyBridge_ = (bridge != nullptr && bridge->addKeyHook != nullptr && bridge->isLive != nullptr) ? *bridge
                                                                                                 : KeyHookBridge{};
}

void ControllerService::SetUnitBridge(const HandleBridge* bridge) {
    std::lock_guard lock(mutex_);
    unitBridge_ = (bridge != nullptr && bridge->toHandle != nullptr && bridge->toHostKey != nullptr) ? *bridge
                                                                                                   : HandleBridge{};
}

void ControllerService::SetWidgetBridge(const HandleBridge* bridge) {
    std::lock_guard lock(mutex_);
    widgetBridge_ = (bridge != nullptr && bridge->toHandle != nullptr && bridge->toHostKey != nullptr)
                        ? *bridge
                        : HandleBridge{};
}

void ControllerService::SetEventSink(const EventSink* sink) {
    std::lock_guard lock(mutex_);
    sink_ = (sink != nullptr && sink->publish != nullptr) ? *sink : EventSink{};
}

void ControllerService::SetLogSink(LogFn fn, void* context) {
    std::lock_guard lock(mutex_);
    logFn_ = fn;
    logContext_ = context;
}

void ControllerService::SetAllowTestInput(bool allow) {
    std::lock_guard lock(mutex_);
    allowTestInput_ = allow;
}

void ControllerService::SetUserChordBinding(const char* name, uint32_t buttons, uint32_t holdMs) {
    if (!ValidName(name)) return;
    {
        std::lock_guard lock(mutex_);
        if (buttons == 0) {
            userChords_.erase(name);
        } else {
            if (!PadButtons(buttons)) return;
            userChords_[name] = {buttons, holdMs};
        }
    }
    PushTables();
}

void ControllerService::BindUiThread(std::thread::id id) {
    std::lock_guard lock(mutex_);
    uiThreadBound_ = id != std::thread::id{};
    uiThread_ = id;
}

/* ---- internals ------------------------------------------------------------ */

bool ControllerService::OnUiThread() const {
    std::lock_guard lock(mutex_);
    return !uiThreadBound_ || std::this_thread::get_id() == uiThread_;
}

ControllerService::BackendRef ControllerService::Backend() const {
    std::lock_guard lock(mutex_);
    BackendRef ref;
    ref.present = hasBackend_;
    ref.table = backendCopy_;
    ref.userData = backendUserData_;
    return ref;
}

void ControllerService::Log(const char* line) {
    logLines_.fetch_add(1);
    LogFn fn = nullptr;
    void* ctx = nullptr;
    {
        std::lock_guard lock(mutex_);
        fn = logFn_;
        ctx = logContext_;
    }
    if (fn != nullptr) fn(ctx, line);
}

void ControllerService::Publish(const ol_event* event) {
    EventSink sink;
    {
        std::lock_guard lock(mutex_);
        sink = sink_;
    }
    if (sink.publish != nullptr) sink.publish(sink.context, event);
}

uint64_t ControllerService::UnitToHandle(ol_unit_ref ref) {
    const uint64_t key = UnitKey(ref);
    if (key == 0) return 0;
    HandleBridge bridge;
    {
        std::lock_guard lock(mutex_);
        bridge = unitBridge_;
        if (bridge.toHandle == nullptr) return localUnits_.ToHandle(key);
    }
    return bridge.toHandle(bridge.context, key);
}

bool ControllerService::UnitFromHandle(ol_unit handle, ol_unit_ref* out) {
    *out = ol_unit_ref{};
    if (OL_HANDLE_IS_NULL(handle)) return true;
    HandleBridge bridge;
    uint64_t key = 0;
    {
        std::lock_guard lock(mutex_);
        bridge = unitBridge_;
        if (bridge.toHostKey == nullptr) key = localUnits_.ToKey(handle.value);
    }
    if (bridge.toHostKey != nullptr) key = bridge.toHostKey(bridge.context, handle.value);
    if (key == 0) return false;
    *out = UnitRefFromKey(key);
    return true;
}

uint64_t ControllerService::WidgetToHandle(uint64_t hostId) {
    if (hostId == 0) return 0;
    HandleBridge bridge;
    {
        std::lock_guard lock(mutex_);
        bridge = widgetBridge_;
        if (bridge.toHandle == nullptr) return localWidgets_.ToHandle(hostId);
    }
    return bridge.toHandle(bridge.context, hostId);
}

uint64_t ControllerService::WidgetToHost(uint64_t handle) {
    if (handle == 0) return 0;
    HandleBridge bridge;
    {
        std::lock_guard lock(mutex_);
        bridge = widgetBridge_;
        if (bridge.toHostKey == nullptr) return localWidgets_.ToKey(handle);
    }
    return bridge.toHostKey(bridge.context, handle);
}

size_t ControllerService::PluginRuleCountLocked(uint64_t plugin) const {
    size_t n = 0;
    for (const auto& r : rules_) n += r.plugin == plugin ? 1 : 0;
    for (const auto& k : keyTextHooks_) n += k.plugin == plugin ? 1 : 0;
    return n;
}

ol_result ControllerService::InsertRule(Rule rule, ol_input_rule* outRule) {
    {
        std::lock_guard lock(mutex_);
        if (PluginRuleCountLocked(rule.plugin) >= kMaxRulesPerPlugin) return OL_ERR_LIMIT;
        if (rule.kind == Kind::Chord) {
            for (const auto& r : rules_) {
                if (r.kind == Kind::Chord && r.name == rule.name) return OL_ERR_CONFLICT;
            }
        }
        rule.handle = nextRule_++;
        outRule->value = rule.handle;
        rules_.push_back(std::move(rule));
    }
    PushTables();
    return OL_OK;
}

ol_result ControllerService::AddChainRule(ol_plugin self, Kind kind, int32_t priority, void* userData,
                                          ol_world_action_fn wa, ol_nav_fn nav, ol_interact_fn ia, ol_aim_fn aim,
                                          ol_input_rule* outRule) {
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    if (outRule == nullptr || OL_HANDLE_IS_NULL(self)) return OL_ERR_INVALID_ARG;
    if (wa == nullptr && nav == nullptr && ia == nullptr && aim == nullptr) return OL_ERR_INVALID_ARG;
    if (!CoreBound()) return OL_ERR_UNSUPPORTED;
    Rule rule;
    rule.plugin = self.value;
    rule.kind = kind;
    rule.priority = priority;
    rule.userData = userData;
    rule.worldAction = wa;
    rule.navigate = nav;
    rule.interact = ia;
    rule.aim = aim;
    return InsertRule(std::move(rule), outRule);
}

std::vector<ControllerService::ChainLink> ControllerService::Chain(Kind kind) const {
    struct Sorted {
        int32_t priority;
        uint64_t handle;
        ChainLink link;
    };
    std::vector<Sorted> sorted;
    {
        std::lock_guard lock(mutex_);
        for (const auto& r : rules_) {
            if (r.kind != kind) continue;
            ChainLink link;
            link.handle = r.handle;
            link.userData = r.userData;
            link.worldAction = r.worldAction;
            link.navigate = r.navigate;
            link.interact = r.interact;
            link.aim = r.aim;
            sorted.push_back({r.priority, r.handle, link});
        }
    }
    /* Lower priority first; ties in registration order. */
    std::sort(sorted.begin(), sorted.end(), [](const Sorted& a, const Sorted& b) {
        return a.priority != b.priority ? a.priority < b.priority : a.handle < b.handle;
    });
    std::vector<ChainLink> out;
    out.reserve(sorted.size());
    for (auto& s : sorted) out.push_back(s.link);
    return out;
}

bool ControllerService::RuleLive(uint64_t handle) const {
    std::lock_guard lock(mutex_);
    return std::any_of(rules_.begin(), rules_.end(), [&](const Rule& r) { return r.handle == handle; });
}

/* Builds the effective tables. Remaps and hints are override records: per
 * button and per context, the highest priority wins, ties to the newest. */
std::shared_ptr<ControllerService::Published> ControllerService::BuildLocked() {
    auto pub = std::make_shared<Published>();

    /* Chords, in registration order. */
    std::vector<const Rule*> chords;
    for (const auto& r : rules_) {
        if (r.kind == Kind::Chord) chords.push_back(&r);
    }
    pub->strings.reserve(chords.size() * 2 + 64);
    for (const Rule* r : chords) {
        ol_chord_desc d{};
        d.structSize = OL_CHORD_DESC_V1_SIZE;
        d.buttons = r->buttons;
        d.holdMs = r->holdMs;
        auto user = userChords_.find(r->name);
        if (user != userChords_.end()) {
            d.buttons = user->second.first;
            d.holdMs = user->second.second;
        }
        d.contexts = r->contexts;
        pub->strings.push_back(r->name);
        d.name = pub->strings.back().c_str();
        pub->strings.push_back(r->label);
        d.label = pub->strings.back().c_str();
        d.callback = nullptr;
        d.userData = nullptr;
        pub->chords.push_back(d);
        pub->chordHandles.push_back(r->handle);
    }

    auto merge = [&](Kind kind, std::vector<ol_controller_be_rule>& out) {
        struct Winner {
            const Rule* rule = nullptr;
        };
        Winner winners[16][3];
        for (const auto& r : rules_) {
            if (r.kind != kind) continue;
            for (uint32_t bit = 0; bit < 16; ++bit) {
                if ((r.buttons & (1u << bit)) == 0) continue;
                for (uint32_t c = 0; c < 3; ++c) {
                    if ((r.contexts & (1u << c)) == 0) continue;
                    const Rule* w = winners[bit][c].rule;
                    /* rules_ is in registration order: >= lets ties go to the newest. */
                    if (w == nullptr || r.priority >= w->priority) winners[bit][c].rule = &r;
                }
            }
        }
        for (uint32_t bit = 0; bit < 16; ++bit) {
            /* Contexts whose winner says the same thing merge into one entry. */
            bool done[3] = {false, false, false};
            for (uint32_t c = 0; c < 3; ++c) {
                const Rule* w = winners[bit][c].rule;
                if (w == nullptr || done[c]) continue;
                uint32_t ctx = 0;
                for (uint32_t c2 = c; c2 < 3; ++c2) {
                    const Rule* w2 = winners[bit][c2].rule;
                    if (w2 == nullptr || done[c2]) continue;
                    const bool same = kind == Kind::Remap ? w2->to == w->to : w2->label == w->label;
                    if (same) {
                        ctx |= 1u << c2;
                        done[c2] = true;
                    }
                }
                ol_controller_be_rule e{};
                e.structSize = sizeof(ol_controller_be_rule);
                e.from = 1u << bit;
                e.to = kind == Kind::Remap ? w->to : 0;
                e.contexts = ctx;
                if (kind == Kind::Hint) {
                    pub->strings.push_back(w->label);
                    e.hintLabel = pub->strings.back().c_str();
                } else {
                    e.hintLabel = nullptr;
                }
                out.push_back(e);
            }
        }
    };
    /* Reserve so the c_str() pointers taken above stay valid. */
    size_t hintCount = 0;
    for (const auto& r : rules_) hintCount += r.kind == Kind::Hint ? 1 : 0;
    pub->strings.reserve(pub->strings.size() + 16 * 3 + hintCount);
    merge(Kind::Remap, pub->remaps);
    merge(Kind::Hint, pub->hints);

    uint32_t mask = 0;
    for (const auto& r : rules_) {
        switch (r.kind) {
        case Kind::WorldAction: mask |= kHookWorldAction; break;
        case Kind::Navigate: mask |= kHookNavigate; break;
        case Kind::Interact: mask |= kHookInteract; break;
        case Kind::Aim: mask |= kHookAim; break;
        default: break;
        }
    }
    if (!keyTextHooks_.empty()) mask |= kHookKeyInText;
    pub->activeMask = mask;
    return pub;
}

/* Hands the effective tables to the backend. Re-entrant: a change made
 * while a push runs (from a backend function, or a plugin callback the
 * backend triggered) marks the tables dirty and the running push sends the
 * newer generation next. No lock is held across a backend call. */
void ControllerService::PushTables() {
    std::shared_ptr<Published> pub;
    BackendRef be;
    uint32_t previousMask = 0;
    {
        std::lock_guard lock(mutex_);
        if (!hasBackend_) return;
        if (pushing_) {
            dirty_ = true;
            return;
        }
        pushing_ = true;
    }
    for (;;) {
        {
            std::lock_guard lock(mutex_);
            dirty_ = false;
            if (!hasBackend_) {
                pushing_ = false;
                return;
            }
            pub = BuildLocked();
            chordIndex_ = pub->chordHandles;
            previousMask = activeMask_;
            activeMask_ = pub->activeMask;
            be.present = hasBackend_;
            be.table = backendCopy_;
            be.userData = backendUserData_;
        }
        const auto& t = be.table;
        if (t.setChords != nullptr)
            t.setChords(pub->chords.empty() ? nullptr : pub->chords.data(), static_cast<uint32_t>(pub->chords.size()),
                        be.userData);
        if (t.setRemaps != nullptr)
            t.setRemaps(pub->remaps.empty() ? nullptr : pub->remaps.data(), static_cast<uint32_t>(pub->remaps.size()),
                        be.userData);
        if (t.setHints != nullptr)
            t.setHints(pub->hints.empty() ? nullptr : pub->hints.data(), static_cast<uint32_t>(pub->hints.size()),
                       be.userData);
        if (t.setActiveHooks != nullptr && previousMask != pub->activeMask)
            t.setActiveHooks(pub->activeMask, be.userData);
        {
            std::lock_guard lock(mutex_);
            published_ = pub;
            if (!dirty_) {
                pushing_ = false;
                return;
            }
        }
    }
}

/* ---- ownership -------------------------------------------------------------- */

void ControllerService::OnPluginUnload(ol_plugin plugin) {
    {
        std::lock_guard lock(mutex_);
        /* Rules carry no host-side state of their own: dropping them and
         * pushing the merged tables once is the reverse-order cleanup. */
        std::erase_if(rules_, [&](const Rule& r) { return r.plugin == plugin.value; });
        std::erase_if(keyTextHooks_, [&](const KeyTextHook& k) { return k.plugin == plugin.value; });
    }
    PushTables();
}

size_t ControllerService::RuleCount() const {
    std::lock_guard lock(mutex_);
    return rules_.size();
}

size_t ControllerService::KeyTextHookCount() const {
    std::lock_guard lock(mutex_);
    return keyTextHooks_.size();
}

uint32_t ControllerService::ActiveHookMask() const {
    std::lock_guard lock(mutex_);
    return activeMask_;
}

bool ControllerService::CoreBound() const {
    std::lock_guard lock(mutex_);
    return coreBound_;
}

/* ---- ol_controller_api ------------------------------------------------------ */

ol_result ControllerService::GetPointerState(ol_plugin, ol_pointer_state* out) {
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    if (!OutSizeOk(out)) return OL_ERR_BAD_STRUCT_SIZE;
    const BackendRef be = Backend();
    if (be.table.getPointerState == nullptr) return OL_ERR_UNSUPPORTED;
    ol_pointer_state full{};
    full.structSize = sizeof(full);
    const ol_result rc = be.table.getPointerState(&full, be.userData);
    if (rc != OL_OK) return rc;
    full.structSize = sizeof(full);
    full.buttons &= 0x1Fu; /* buttons 1..5 */
    CopyOut(out, full);
    return OL_OK;
}

ol_result ControllerService::AddKeyHookEx(ol_plugin self, const ol_key_hook_desc* desc, ol_input_hook* outHook) {
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    if (desc == nullptr || outHook == nullptr || OL_HANDLE_IS_NULL(self)) return OL_ERR_INVALID_ARG;
    if (desc->structSize < OL_KEY_HOOK_DESC_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
    if (desc->callback == nullptr || (desc->flags & ~OL_KEY_HOOK_IN_TEXT) != 0) return OL_ERR_INVALID_ARG;
    const bool inText = (desc->flags & OL_KEY_HOOK_IN_TEXT) != 0;
    KeyHookBridge bridge;
    {
        std::lock_guard lock(mutex_);
        bridge = keyBridge_;
        if (bridge.addKeyHook == nullptr) return OL_ERR_UNSUPPORTED;
        if (inText && !coreBound_) return OL_ERR_UNSUPPORTED;
        if (PluginRuleCountLocked(self.value) >= kMaxRulesPerPlugin) return OL_ERR_LIMIT;
    }
    ol_input_hook hook{};
    const ol_result rc = bridge.addKeyHook(bridge.context, self, desc->priority, desc->callback, desc->userData, &hook);
    if (rc != OL_OK) return rc;
    if (inText) {
        {
            std::lock_guard lock(mutex_);
            KeyTextHook k;
            k.hook = hook.value;
            k.plugin = self.value;
            k.priority = desc->priority;
            k.order = nextKeyOrder_++;
            k.callback = desc->callback;
            k.userData = desc->userData;
            keyTextHooks_.push_back(k);
        }
        PushTables();
    }
    *outHook = hook;
    return OL_OK;
}

ol_result ControllerService::AddWorldActionHook(ol_plugin self, int32_t priority, ol_world_action_fn callback,
                                                void* userData, ol_input_rule* outRule) {
    if (callback == nullptr) return OL_ERR_INVALID_ARG;
    return AddChainRule(self, Kind::WorldAction, priority, userData, callback, nullptr, nullptr, nullptr, outRule);
}

ol_result ControllerService::GetSkillBinding(ol_plugin, uint32_t slotKind, uint32_t index, ol_skill_binding* out) {
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    if (out == nullptr || !SkillSlotValid(slotKind, index)) return OL_ERR_INVALID_ARG;
    if (!OutSizeOk(out)) return OL_ERR_BAD_STRUCT_SIZE;
    const BackendRef be = Backend();
    if (be.table.getSkillBinding == nullptr) return OL_ERR_UNSUPPORTED;
    ol_skill_binding full{};
    full.structSize = sizeof(full);
    const ol_result rc = be.table.getSkillBinding(slotKind, index, &full, be.userData);
    if (rc != OL_OK) return rc;
    full.structSize = sizeof(full);
    full.slotKind = slotKind;
    full.index = index;
    full.reserved = 0;
    CopyOut(out, full);
    return OL_OK;
}

ol_result ControllerService::SetSkillBinding(ol_plugin self, uint32_t slotKind, uint32_t index, uint32_t skillId) {
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    if (OL_HANDLE_IS_NULL(self) || !SkillSlotValid(slotKind, index)) return OL_ERR_INVALID_ARG;
    const BackendRef be = Backend();
    if (be.table.setSkillBinding == nullptr) return OL_ERR_UNSUPPORTED;
    return be.table.setSkillBinding(slotKind, index, skillId, be.userData);
}

ol_result ControllerService::EnumSkillBindings(ol_plugin, ol_skill_binding* out, uint32_t capacity,
                                               uint32_t* outCount) {
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    if (outCount == nullptr || (capacity > 0 && out == nullptr)) return OL_ERR_INVALID_ARG;
    uint32_t stride = 0;
    if (capacity > 0) {
        stride = out[0].structSize;
        if (stride < sizeof(uint32_t)) return OL_ERR_BAD_STRUCT_SIZE;
    }
    const BackendRef be = Backend();
    if (be.table.enumSkillBindings == nullptr) return OL_ERR_UNSUPPORTED;

    /* Ask for the count first, then fetch everything at full size. */
    uint32_t total = 0;
    ol_result rc = be.table.enumSkillBindings(nullptr, 0, &total, be.userData);
    if (rc != OL_OK && rc != OL_ERR_BUFFER_TOO_SMALL) return rc;
    if (total > kMaxSkillBindings) return OL_ERR_LIMIT;
    std::vector<ol_skill_binding> all(total);
    if (total > 0) {
        for (auto& b : all) b.structSize = sizeof(ol_skill_binding);
        uint32_t got = 0;
        rc = be.table.enumSkillBindings(all.data(), total, &got, be.userData);
        if (rc != OL_OK && rc != OL_ERR_BUFFER_TOO_SMALL) return rc;
        total = std::min(got, total); /* the set may have shrunk */
    }
    const uint32_t written = std::min(total, capacity);
    auto* bytes = reinterpret_cast<unsigned char*>(out);
    for (uint32_t i = 0; i < written; ++i) {
        ol_skill_binding full = all[i];
        full.structSize = sizeof(full);
        full.reserved = 0;
        const uint32_t n = std::min<uint32_t>(stride, sizeof(full));
        unsigned char* dst = bytes + static_cast<size_t>(i) * stride;
        std::memset(dst, 0, stride);
        std::memcpy(dst, &full, n);
        std::memcpy(dst, &n, sizeof(n));
    }
    *outCount = total;
    return total > capacity ? OL_ERR_BUFFER_TOO_SMALL : OL_OK;
}

ol_result ControllerService::GetControllerState(ol_plugin, ol_controller_state* out) {
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    if (!OutSizeOk(out)) return OL_ERR_BAD_STRUCT_SIZE;
    const BackendRef be = Backend();
    if (be.table.getControllerState == nullptr) return OL_ERR_UNSUPPORTED;
    ol_controller_be_state s{};
    s.structSize = sizeof(s);
    const ol_result rc = be.table.getControllerState(&s, be.userData);
    if (rc != OL_OK) return rc;
    ol_controller_state full{};
    full.structSize = sizeof(full);
    full.inputMode = s.inputMode;
    full.padType = s.padType;
    full.buttons = s.buttons & kPadButtonMask;
    full.leftX = s.leftX;
    full.leftY = s.leftY;
    full.rightX = s.rightX;
    full.rightY = s.rightY;
    full.leftTrigger = s.leftTrigger;
    full.rightTrigger = s.rightTrigger;
    full.focused.value = WidgetToHandle(s.focusedWidget);
    full.hovered.value = UnitToHandle(s.hovered);
    CopyOut(out, full);
    return OL_OK;
}

ol_result ControllerService::RegisterChord(ol_plugin self, const ol_chord_desc* desc, ol_input_rule* outRule) {
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    if (desc == nullptr || outRule == nullptr || OL_HANDLE_IS_NULL(self)) return OL_ERR_INVALID_ARG;
    if (desc->structSize < OL_CHORD_DESC_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
    if (!PadButtons(desc->buttons) || !ValidContexts(desc->contexts) || !ValidName(desc->name) ||
        desc->callback == nullptr)
        return OL_ERR_INVALID_ARG;
    if (desc->label != nullptr && !ValidLabel(desc->label)) return OL_ERR_INVALID_ARG;
    {
        std::lock_guard lock(mutex_);
        if (backendCopy_.setChords == nullptr || !coreBound_) return OL_ERR_UNSUPPORTED;
    }
    Rule rule;
    rule.plugin = self.value;
    rule.kind = Kind::Chord;
    rule.buttons = desc->buttons;
    rule.holdMs = desc->holdMs;
    rule.contexts = desc->contexts;
    rule.name = desc->name;
    rule.label = desc->label != nullptr ? desc->label : "";
    rule.chord = desc->callback;
    rule.userData = desc->userData;
    return InsertRule(std::move(rule), outRule);
}

ol_result ControllerService::AddRemap(ol_plugin self, const ol_pad_remap_desc* desc, ol_input_rule* outRule) {
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    if (desc == nullptr || outRule == nullptr || OL_HANDLE_IS_NULL(self)) return OL_ERR_INVALID_ARG;
    if (desc->structSize < OL_PAD_REMAP_DESC_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
    if (!SingleBit(desc->from) || (desc->from & ~kPadButtonMask) != 0) return OL_ERR_INVALID_ARG;
    if (desc->to != 0 && (!SingleBit(desc->to) || (desc->to & ~kPadButtonMask) != 0)) return OL_ERR_INVALID_ARG;
    if (desc->to == desc->from || !ValidContexts(desc->contexts)) return OL_ERR_INVALID_ARG;
    {
        std::lock_guard lock(mutex_);
        if (backendCopy_.setRemaps == nullptr) return OL_ERR_UNSUPPORTED;
    }
    Rule rule;
    rule.plugin = self.value;
    rule.kind = Kind::Remap;
    rule.buttons = desc->from;
    rule.to = desc->to;
    rule.contexts = desc->contexts;
    rule.priority = desc->priority;
    return InsertRule(std::move(rule), outRule);
}

ol_result ControllerService::SetHint(ol_plugin self, const ol_pad_hint_desc* desc, ol_input_rule* outRule) {
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    if (desc == nullptr || outRule == nullptr || OL_HANDLE_IS_NULL(self)) return OL_ERR_INVALID_ARG;
    if (desc->structSize < OL_PAD_HINT_DESC_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
    if (!SingleBit(desc->button) || (desc->button & ~kPadButtonMask) != 0) return OL_ERR_INVALID_ARG;
    if (!ValidContexts(desc->contexts) || !ValidLabel(desc->label)) return OL_ERR_INVALID_ARG;
    {
        std::lock_guard lock(mutex_);
        if (backendCopy_.setHints == nullptr) return OL_ERR_UNSUPPORTED;
    }
    Rule rule;
    rule.plugin = self.value;
    rule.kind = Kind::Hint;
    rule.buttons = desc->button;
    rule.contexts = desc->contexts;
    rule.priority = desc->priority;
    rule.label = desc->label;
    return InsertRule(std::move(rule), outRule);
}

ol_result ControllerService::AddNavigationHook(ol_plugin self, int32_t priority, ol_nav_fn callback, void* userData,
                                               ol_input_rule* outRule) {
    if (callback == nullptr) return OL_ERR_INVALID_ARG;
    return AddChainRule(self, Kind::Navigate, priority, userData, nullptr, callback, nullptr, nullptr, outRule);
}

ol_result ControllerService::AddInteractHook(ol_plugin self, int32_t priority, ol_interact_fn callback,
                                             void* userData, ol_input_rule* outRule) {
    if (callback == nullptr) return OL_ERR_INVALID_ARG;
    return AddChainRule(self, Kind::Interact, priority, userData, nullptr, nullptr, callback, nullptr, outRule);
}

ol_result ControllerService::AddAimHook(ol_plugin self, int32_t priority, ol_aim_fn callback, void* userData,
                                        ol_input_rule* outRule) {
    if (callback == nullptr) return OL_ERR_INVALID_ARG;
    return AddChainRule(self, Kind::Aim, priority, userData, nullptr, nullptr, nullptr, callback, outRule);
}

ol_result ControllerService::RemoveRule(ol_plugin self, ol_input_rule rule) {
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    if (OL_HANDLE_IS_NULL(rule)) return OL_ERR_INVALID_ARG;
    {
        std::lock_guard lock(mutex_);
        auto it = std::find_if(rules_.begin(), rules_.end(), [&](const Rule& r) { return r.handle == rule.value; });
        if (it == rules_.end()) return OL_ERR_STALE_HANDLE;
        if (it->plugin != self.value) return OL_ERR_DENIED;
        rules_.erase(it);
    }
    PushTables();
    return OL_OK;
}

ol_result ControllerService::InjectTestInput(ol_plugin self, const ol_test_input* input) {
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    if (input == nullptr || OL_HANDLE_IS_NULL(self)) return OL_ERR_INVALID_ARG;
    if (input->structSize < OL_TEST_INPUT_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
    ol_test_input copy{};
    std::memcpy(&copy, input, sizeof(copy));
    copy.structSize = sizeof(copy);
    switch (copy.kind) {
    case OL_TEST_INPUT_KEY:
        if (copy.down > 1) return OL_ERR_INVALID_ARG;
        break;
    case OL_TEST_INPUT_POINTER:
        if (copy.button > 5 || copy.down > 1) return OL_ERR_INVALID_ARG;
        break;
    case OL_TEST_INPUT_WHEEL:
        break;
    case OL_TEST_INPUT_PAD:
        if (!SingleBit(copy.button) || (copy.button & ~kPadButtonMask) != 0 || copy.down > 1)
            return OL_ERR_INVALID_ARG;
        break;
    case OL_TEST_INPUT_ACTION:
        if (copy.action.structSize < sizeof(ol_world_action)) return OL_ERR_BAD_STRUCT_SIZE;
        if (!ValidWorldActionKind(copy.action.kind) || (copy.action.flags & ~kWorldActionFlags) != 0)
            return OL_ERR_INVALID_ARG;
        break;
    default:
        return OL_ERR_INVALID_ARG;
    }
    BackendRef be;
    {
        std::lock_guard lock(mutex_);
        if (!allowTestInput_) return OL_ERR_DENIED;
        be.present = hasBackend_;
        be.table = backendCopy_;
        be.userData = backendUserData_;
    }
    if (be.table.injectTestInput == nullptr) return OL_ERR_UNSUPPORTED;
    ol_controller_be_action action{};
    const ol_controller_be_action* actionPtr = nullptr;
    if (copy.kind == OL_TEST_INPUT_ACTION) {
        action.structSize = sizeof(action);
        action.kind = copy.action.kind;
        action.flags = copy.action.flags;
        action.skillId = copy.action.skillId;
        action.worldX = copy.action.worldX;
        action.worldY = copy.action.worldY;
        if (!UnitFromHandle(copy.action.target, &action.target)) return OL_ERR_STALE_HANDLE;
        actionPtr = &action;
    }
    return be.table.injectTestInput(&copy, actionPtr, be.userData);
}

ol_result ControllerService::GetInputBlock(ol_plugin, uint32_t* outReasons) {
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    if (outReasons == nullptr) return OL_ERR_INVALID_ARG;
    const BackendRef be = Backend();
    if (be.table.getInputBlock == nullptr) return OL_ERR_UNSUPPORTED;
    uint32_t reasons = 0;
    const ol_result rc = be.table.getInputBlock(&reasons, be.userData);
    if (rc != OL_OK) return rc;
    *outReasons = reasons;
    return OL_OK;
}

ol_result ControllerService::GetStockUiState(ol_plugin, ol_stock_ui_state* out) {
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    if (!OutSizeOk(out)) return OL_ERR_BAD_STRUCT_SIZE;
    const BackendRef be = Backend();
    if (be.table.getStockUiState == nullptr) return OL_ERR_UNSUPPORTED;
    ol_stock_ui_state full{};
    full.structSize = sizeof(full);
    const ol_result rc = be.table.getStockUiState(&full, be.userData);
    if (rc != OL_OK) return rc;
    full.structSize = sizeof(full);
    full.reserved = 0;
    CopyOut(out, full);
    return OL_OK;
}

/* ---- core hooks --------------------------------------------------------------- */

uint32_t ControllerService::OnWorldAction(const ol_controller_be_action* action, ol_controller_be_action* rewrite) {
    if (action == nullptr || rewrite == nullptr) return OL_DECIDE_PASS;
    if (action->structSize < sizeof(ol_controller_be_action) || rewrite->structSize < sizeof(ol_controller_be_action) ||
        !ValidWorldActionKind(action->kind)) {
        Log("controller: the host passed a world action with a short structSize or an unknown kind; PASS");
        return OL_DECIDE_PASS;
    }
    ol_world_action in{};
    in.structSize = sizeof(in);
    in.kind = action->kind;
    in.flags = action->flags;
    in.skillId = action->skillId;
    in.worldX = action->worldX;
    in.worldY = action->worldY;
    in.target.value = UnitToHandle(action->target);

    for (const ChainLink& link : Chain(Kind::WorldAction)) {
        if (!RuleLive(link.handle)) continue; /* removed by an earlier link */
        ol_world_action out = in;              /* rewrite starts as a copy */
        const uint32_t decision = link.worldAction(&in, &out, link.userData);
        if (decision == OL_DECIDE_PASS) continue;
        if (decision == OL_DECIDE_CONSUME) return OL_DECIDE_CONSUME;
        if (decision != OL_DECIDE_HANDLED) {
            Log("controller: world-action hook returned an unknown decision; treated as PASS");
            continue;
        }
        ol_controller_be_action be{};
        be.structSize = sizeof(be);
        be.kind = out.kind;
        be.flags = out.flags & kWorldActionFlags;
        be.skillId = out.skillId;
        be.worldX = out.worldX;
        be.worldY = out.worldY;
        if (!ValidWorldActionKind(out.kind) || !UnitFromHandle(out.target, &be.target)) {
            Log("controller: world-action rewrite is invalid (kind or target); treated as PASS");
            continue;
        }
        *rewrite = be;
        return OL_DECIDE_HANDLED;
    }
    return OL_DECIDE_PASS;
}

uint32_t ControllerService::OnKeyInText(const ol_key_event* event) {
    if (event == nullptr) return OL_INPUT_PASS;
    std::vector<KeyTextHook> hooks;
    KeyHookBridge bridge;
    {
        std::lock_guard lock(mutex_);
        hooks = keyTextHooks_;
        bridge = keyBridge_;
    }
    std::sort(hooks.begin(), hooks.end(), [](const KeyTextHook& a, const KeyTextHook& b) {
        return a.priority != b.priority ? a.priority < b.priority : a.order < b.order;
    });
    bool pruned = false;
    uint32_t result = OL_INPUT_PASS;
    for (const auto& h : hooks) {
        bool registered = false;
        {
            std::lock_guard lock(mutex_);
            registered = std::any_of(keyTextHooks_.begin(), keyTextHooks_.end(),
                                     [&](const KeyTextHook& k) { return k.hook == h.hook; });
        }
        if (!registered) continue;
        /* Removed through ol_input_api.removeHook: forget it. */
        if (bridge.isLive == nullptr || !bridge.isLive(bridge.context, ol_input_hook{h.hook})) {
            std::lock_guard lock(mutex_);
            std::erase_if(keyTextHooks_, [&](const KeyTextHook& k) { return k.hook == h.hook; });
            pruned = true;
            continue;
        }
        if (h.callback(event, h.userData) == OL_INPUT_CONSUME) {
            result = OL_INPUT_CONSUME;
            break;
        }
    }
    if (pruned) PushTables();
    return result;
}

void ControllerService::OnInputModeChanged(uint32_t mode, uint32_t previous) {
    if (mode != OL_INPUT_MODE_KBM && mode != OL_INPUT_MODE_CONTROLLER) {
        Log("controller: the host reported an unknown input mode; ignored");
        return;
    }
    ol_event_input_mode e{};
    e.header.structSize = sizeof(e);
    e.header.eventId = OL_EVENT_INPUT_MODE;
    e.mode = mode;
    e.previous = previous;
    Publish(&e.header);
}

void ControllerService::OnPadButton(uint32_t button, uint32_t down) {
    if (!SingleBit(button) || (button & ~kPadButtonMask) != 0) return;
    ol_event_pad_button e{};
    e.header.structSize = sizeof(e);
    e.header.eventId = OL_EVENT_CONTROLLER_BUTTON;
    e.button = button;
    e.down = down != 0 ? 1u : 0u;
    Publish(&e.header);
}

void ControllerService::OnChordFired(uint32_t chordIndex) {
    ol_chord_fn callback = nullptr;
    void* userData = nullptr;
    {
        std::lock_guard lock(mutex_);
        if (chordIndex >= chordIndex_.size()) return;
        const uint64_t handle = chordIndex_[chordIndex];
        for (const auto& r : rules_) {
            if (r.handle == handle && r.kind == Kind::Chord) {
                callback = r.chord;
                userData = r.userData;
                break;
            }
        }
    }
    if (callback != nullptr) callback(userData);
}

uint32_t ControllerService::OnNavigate(uint32_t direction, uint64_t panel, uint64_t from, uint64_t proposed,
                                       uint64_t* outTarget) {
    if (outTarget == nullptr || direction < OL_NAV_UP || direction > OL_NAV_PREV_TAB) return OL_DECIDE_PASS;
    ol_nav_query q{};
    q.structSize = sizeof(q);
    q.direction = direction;
    q.panel.value = WidgetToHandle(panel);
    q.from.value = WidgetToHandle(from);
    q.proposed.value = WidgetToHandle(proposed);
    for (const ChainLink& link : Chain(Kind::Navigate)) {
        if (!RuleLive(link.handle)) continue;
        ol_widget target = q.proposed;
        const uint32_t decision = link.navigate(&q, &target, link.userData);
        if (decision == OL_DECIDE_PASS) continue;
        if (decision != OL_DECIDE_HANDLED) {
            Log("controller: navigation hooks cannot CONSUME; treated as PASS");
            continue;
        }
        const uint64_t hostId = WidgetToHost(target.value);
        if (hostId == 0) {
            Log("controller: navigation target is null or unknown; treated as PASS");
            continue;
        }
        *outTarget = hostId;
        return OL_DECIDE_HANDLED;
    }
    return OL_DECIDE_PASS;
}

uint32_t ControllerService::OnInteractScore(ol_unit_ref candidate, int32_t score, int32_t* outScore) {
    if (outScore == nullptr) return OL_DECIDE_PASS;
    ol_interact_query q{};
    q.structSize = sizeof(q);
    q.score = score;
    q.candidate.value = UnitToHandle(candidate);
    for (const ChainLink& link : Chain(Kind::Interact)) {
        if (!RuleLive(link.handle)) continue;
        int32_t s = score;
        const uint32_t decision = link.interact(&q, &s, link.userData);
        if (decision == OL_DECIDE_PASS) continue;
        if (decision == OL_DECIDE_CONSUME) return OL_DECIDE_CONSUME;
        if (decision != OL_DECIDE_HANDLED) {
            Log("controller: interact hook returned an unknown decision; treated as PASS");
            continue;
        }
        *outScore = s;
        return OL_DECIDE_HANDLED;
    }
    return OL_DECIDE_PASS;
}

uint32_t ControllerService::OnAim(uint32_t skillId, float stickX, float stickY, ol_unit_ref proposed, int32_t worldX,
                                  int32_t worldY, ol_unit_ref* outTarget, int32_t* outX, int32_t* outY) {
    if (outTarget == nullptr || outX == nullptr || outY == nullptr) return OL_DECIDE_PASS;
    ol_aim_query q{};
    q.structSize = sizeof(q);
    q.skillId = skillId;
    q.stickX = stickX;
    q.stickY = stickY;
    q.proposed.value = UnitToHandle(proposed);
    q.worldX = worldX;
    q.worldY = worldY;
    for (const ChainLink& link : Chain(Kind::Aim)) {
        if (!RuleLive(link.handle)) continue;
        ol_unit target = q.proposed;
        int32_t x = worldX;
        int32_t y = worldY;
        const uint32_t decision = link.aim(&q, &target, &x, &y, link.userData);
        if (decision == OL_DECIDE_PASS) continue;
        if (decision != OL_DECIDE_HANDLED) {
            Log("controller: aim hooks cannot CONSUME; treated as PASS");
            continue;
        }
        ol_unit_ref ref{};
        if (!UnitFromHandle(target, &ref)) {
            Log("controller: aim target is a stale unit handle; treated as PASS");
            continue;
        }
        *outTarget = ref;
        *outX = x;
        *outY = y;
        return OL_DECIDE_HANDLED;
    }
    return OL_DECIDE_PASS;
}

void ControllerService::OnStockUiChanged(const ol_stock_ui_state* state) {
    if (state == nullptr || state->structSize < sizeof(uint32_t)) return;
    ol_event_stock_ui e{};
    e.header.structSize = sizeof(e);
    e.header.eventId = OL_EVENT_STOCK_UI_MODE;
    const size_t n = std::min<size_t>(state->structSize, sizeof(e.state));
    std::memcpy(&e.state, state, n);
    e.state.structSize = sizeof(e.state);
    e.state.reserved = 0;
    Publish(&e.header);
}

void ControllerService::OnSkillBindingChanged() {
    ol_event e{};
    e.structSize = sizeof(e);
    e.eventId = OL_EVENT_SKILL_BINDING;
    Publish(&e);
}

} // namespace openloader::controller
