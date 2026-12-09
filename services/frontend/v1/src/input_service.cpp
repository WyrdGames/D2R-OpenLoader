#include <openloader/frontend/v1/input_service.h>

#include <algorithm>
#include <cstring>

namespace openloader::frontend::v1 {

namespace {

InputService* g_input = nullptr;

ol_result OL_CALL AddKeyHookEntry(ol_plugin s, int32_t pri, ol_key_fn cb,
                                   void* ud,
                                   ol_input_hook* out) OL_NOEXCEPT_TYPE {
    return g_input ? g_input->AddKeyHook(s, pri, cb, ud, out)
                   : OL_ERR_UNSUPPORTED;
}
ol_result OL_CALL AddPointerHookEntry(ol_plugin s, int32_t pri,
                                       ol_pointer_fn cb, void* ud,
                                       ol_input_hook* out) OL_NOEXCEPT_TYPE {
    return g_input ? g_input->AddPointerHook(s, pri, cb, ud, out)
                   : OL_ERR_UNSUPPORTED;
}
ol_result OL_CALL RemoveHookEntry(ol_plugin s,
                                   ol_input_hook h) OL_NOEXCEPT_TYPE {
    return g_input ? g_input->RemoveHook(s, h) : OL_ERR_UNSUPPORTED;
}
ol_result OL_CALL RegisterHotkeyEntry(ol_plugin s, const ol_hotkey_desc* d,
                                       ol_hotkey* out) OL_NOEXCEPT_TYPE {
    return g_input ? g_input->RegisterHotkey(s, d, out) : OL_ERR_UNSUPPORTED;
}
ol_result OL_CALL UnregisterHotkeyEntry(ol_plugin s,
                                         ol_hotkey h) OL_NOEXCEPT_TYPE {
    return g_input ? g_input->UnregisterHotkey(s, h) : OL_ERR_UNSUPPORTED;
}
ol_result OL_CALL GetHotkeyBindingEntry(ol_plugin s, ol_hotkey h,
                                         uint32_t* k,
                                         uint32_t* m) OL_NOEXCEPT_TYPE {
    return g_input ? g_input->GetHotkeyBinding(s, h, k, m)
                   : OL_ERR_UNSUPPORTED;
}
ol_result OL_CALL IsKeyDownEntry(ol_plugin s, uint32_t key,
                                  int32_t* out) OL_NOEXCEPT_TYPE {
    return g_input ? g_input->IsKeyDown(s, key, out) : OL_ERR_UNSUPPORTED;
}
ol_result OL_CALL GetPointerEntry(ol_plugin s, int32_t* x, int32_t* y,
                                   uint32_t* b) OL_NOEXCEPT_TYPE {
    return g_input ? g_input->GetPointer(s, x, y, b) : OL_ERR_UNSUPPORTED;
}

} // namespace

InputService::InputService() {
    std::memset(&table_, 0, sizeof(table_));
    table_.structSize = OL_INPUT_API_V1_SIZE;
    table_.version = OL_INPUT_VERSION;
    table_.addKeyHook = AddKeyHookEntry;
    table_.addPointerHook = AddPointerHookEntry;
    table_.removeHook = RemoveHookEntry;
    table_.registerHotkey = RegisterHotkeyEntry;
    table_.unregisterHotkey = UnregisterHotkeyEntry;
    table_.getHotkeyBinding = GetHotkeyBindingEntry;
    table_.isKeyDown = IsKeyDownEntry;
    table_.getPointer = GetPointerEntry;
    g_input = this;
}

InputService::~InputService() {
    if (g_input == this) g_input = nullptr;
}

void InputService::SetBackend(const ol_input_backend* backend,
                               void* userData) {
    std::lock_guard lock(mutex_);
    backend_ = backend;
    backendUserData_ = userData;
}

void InputService::OnPluginUnload(ol_plugin plugin) {
    std::lock_guard lock(mutex_);
    std::erase_if(hooks_, [&](const HookRecord& h) {
        return h.plugin == plugin.value;
    });
    auto it = hotkeys_.begin();
    while (it != hotkeys_.end()) {
        if (it->plugin == plugin.value) {
            if (backend_ && backend_->unregisterHotkey) {
                backend_->unregisterHotkey(it->backendId, backendUserData_);
            }
            it = hotkeys_.erase(it);
        } else {
            ++it;
        }
    }
}

uint32_t InputService::DispatchKey(const ol_key_event* event) {
    if (!event) return OL_INPUT_PASS;
    std::vector<HookRecord> snapshot;
    {
        std::lock_guard lock(mutex_);
        for (const auto& h : hooks_) {
            if (h.kind == HookKind::Key) snapshot.push_back(h);
        }
    }
    std::stable_sort(snapshot.begin(), snapshot.end(),
                     [](const HookRecord& a, const HookRecord& b) {
                         return a.priority < b.priority;
                     });
    for (const auto& h : snapshot) {
        if (h.keyCallback && h.keyCallback(event, h.userData) == OL_INPUT_CONSUME) {
            return OL_INPUT_CONSUME;
        }
    }
    return OL_INPUT_PASS;
}

uint32_t InputService::DispatchPointer(const ol_pointer_event* event) {
    if (!event) return OL_INPUT_PASS;
    std::vector<HookRecord> snapshot;
    {
        std::lock_guard lock(mutex_);
        for (const auto& h : hooks_) {
            if (h.kind == HookKind::Pointer) snapshot.push_back(h);
        }
    }
    std::stable_sort(snapshot.begin(), snapshot.end(),
                     [](const HookRecord& a, const HookRecord& b) {
                         return a.priority < b.priority;
                     });
    for (const auto& h : snapshot) {
        if (h.pointerCallback &&
            h.pointerCallback(event, h.userData) == OL_INPUT_CONSUME) {
            return OL_INPUT_CONSUME;
        }
    }
    return OL_INPUT_PASS;
}

InputService::HookRecord* InputService::FindHook(uint64_t handle) {
    for (auto& h : hooks_) {
        if (h.handle == handle) return &h;
    }
    return nullptr;
}

InputService::HotkeyRecord* InputService::FindHotkeyRecord(uint64_t handle) {
    for (auto& h : hotkeys_) {
        if (h.handle == handle) return &h;
    }
    return nullptr;
}

ol_result InputService::AddKeyHook(ol_plugin self, int32_t priority,
                                    ol_key_fn callback, void* userData,
                                    ol_input_hook* outHook) {
    if (callback == nullptr || outHook == nullptr) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    uint64_t h = nextHook_++;
    hooks_.push_back({h, self.value, priority, HookKind::Key, callback, nullptr,
                      userData});
    outHook->value = h;
    return OL_OK;
}

ol_result InputService::AddPointerHook(ol_plugin self, int32_t priority,
                                        ol_pointer_fn callback, void* userData,
                                        ol_input_hook* outHook) {
    if (callback == nullptr || outHook == nullptr) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    uint64_t h = nextHook_++;
    hooks_.push_back({h, self.value, priority, HookKind::Pointer, nullptr,
                      callback, userData});
    outHook->value = h;
    return OL_OK;
}

ol_result InputService::RemoveHook(ol_plugin self, ol_input_hook hook) {
    if (OL_HANDLE_IS_NULL(hook)) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    auto* record = FindHook(hook.value);
    if (!record) return OL_ERR_STALE_HANDLE;
    if (record->plugin != self.value) return OL_ERR_DENIED;
    std::erase_if(hooks_,
                  [&](const HookRecord& h) { return h.handle == hook.value; });
    return OL_OK;
}

void OL_CALL InputService::HotkeyTrampoline(uint32_t /*hotkeyId*/,
                                           void* callbackData) OL_NOEXCEPT_TYPE {
    const auto* thunk = static_cast<const HotkeyThunk*>(callbackData);
    if (thunk == nullptr || thunk->service == nullptr) return;
    thunk->service->FireHotkey(ol_hotkey{thunk->handle});
}

bool InputService::FireHotkey(ol_hotkey hotkey) {
    ol_hotkey_fn callback = nullptr;
    void* userData = nullptr;
    {
        std::lock_guard lock(mutex_);
        auto* rec = FindHotkeyRecord(hotkey.value);
        if (rec == nullptr || rec->callback == nullptr) return false;
        callback = rec->callback;
        userData = rec->userData;
    }
    callback(hotkey, userData);
    return true;
}

ol_result InputService::RegisterHotkey(ol_plugin self,
                                        const ol_hotkey_desc* desc,
                                        ol_hotkey* outHotkey) {
    if (desc == nullptr || outHotkey == nullptr) return OL_ERR_INVALID_ARG;
    if (desc->structSize < OL_HOTKEY_DESC_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
    if (desc->name == nullptr || desc->callback == nullptr)
        return OL_ERR_INVALID_ARG;

    // Reserve the record first (so a concurrent registration of the same name
    // conflicts), then call the backend without the lock held: a backend may
    // fire the hotkey or call back into the service from registerHotkey.
    uint64_t h = 0;
    HotkeyThunk* thunk = nullptr;
    const ol_input_backend* backend = nullptr;
    void* backendUserData = nullptr;
    {
        std::lock_guard lock(mutex_);
        for (const auto& existing : hotkeys_) {
            if (existing.name == desc->name) return OL_ERR_CONFLICT;
        }
        h = nextHotkey_++;
        HotkeyRecord rec;
        rec.handle = h;
        rec.plugin = self.value;
        rec.name = desc->name;
        rec.key = desc->defaultKey;
        rec.modifiers = desc->defaultModifiers;
        rec.callback = desc->callback;
        rec.userData = desc->userData;
        rec.thunk = std::make_unique<HotkeyThunk>(HotkeyThunk{this, h});
        thunk = rec.thunk.get();
        hotkeys_.push_back(std::move(rec));
        backend = backend_;
        backendUserData = backendUserData_;
    }

    if (backend && backend->registerHotkey) {
        uint32_t backendId = 0;
        int32_t rc = backend->registerHotkey(desc->defaultKey,
                                             desc->defaultModifiers,
                                             &InputService::HotkeyTrampoline,
                                             thunk, &backendId, backendUserData);
        std::lock_guard lock(mutex_);
        if (rc != OL_OK) {
            std::erase_if(hotkeys_,
                          [h](const HotkeyRecord& r) { return r.handle == h; });
            return rc;
        }
        if (auto* rec = FindHotkeyRecord(h)) rec->backendId = backendId;
    }

    outHotkey->value = h;
    return OL_OK;
}

ol_result InputService::UnregisterHotkey(ol_plugin self, ol_hotkey hotkey) {
    if (OL_HANDLE_IS_NULL(hotkey)) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    auto* record = FindHotkeyRecord(hotkey.value);
    if (!record) return OL_ERR_STALE_HANDLE;
    if (record->plugin != self.value) return OL_ERR_DENIED;

    if (backend_ && backend_->unregisterHotkey) {
        backend_->unregisterHotkey(record->backendId, backendUserData_);
    }
    std::erase_if(
        hotkeys_,
        [&](const HotkeyRecord& h) { return h.handle == hotkey.value; });
    return OL_OK;
}

ol_result InputService::GetHotkeyBinding(ol_plugin /*self*/, ol_hotkey hotkey,
                                          uint32_t* outKey,
                                          uint32_t* outModifiers) {
    if (OL_HANDLE_IS_NULL(hotkey) || outKey == nullptr ||
        outModifiers == nullptr)
        return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    auto* record = FindHotkeyRecord(hotkey.value);
    if (!record) return OL_ERR_STALE_HANDLE;
    *outKey = record->key;
    *outModifiers = record->modifiers;
    return OL_OK;
}

ol_result InputService::IsKeyDown(ol_plugin /*self*/, uint32_t key,
                                   int32_t* outDown) {
    if (outDown == nullptr) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    if (backend_ && backend_->isKeyDown) {
        *outDown = backend_->isKeyDown(key, backendUserData_);
        return OL_OK;
    }
    *outDown = 0;
    return OL_OK;
}

ol_result InputService::GetPointer(ol_plugin /*self*/, int32_t* outX,
                                    int32_t* outY, uint32_t* outButtons) {
    if (outX == nullptr || outY == nullptr || outButtons == nullptr)
        return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    if (backend_ && backend_->getPointer) {
        int32_t rc = backend_->getPointer(outX, outY, backendUserData_);
        *outButtons = 0;
        return rc;
    }
    *outX = 0;
    *outY = 0;
    *outButtons = 0;
    return OL_OK;
}

size_t InputService::KeyHookCount() const {
    std::lock_guard lock(mutex_);
    return static_cast<size_t>(std::count_if(
        hooks_.begin(), hooks_.end(),
        [](const HookRecord& h) { return h.kind == HookKind::Key; }));
}

size_t InputService::PointerHookCount() const {
    std::lock_guard lock(mutex_);
    return static_cast<size_t>(std::count_if(
        hooks_.begin(), hooks_.end(),
        [](const HookRecord& h) { return h.kind == HookKind::Pointer; }));
}

size_t InputService::HotkeyCount() const {
    std::lock_guard lock(mutex_);
    return hotkeys_.size();
}

} // namespace openloader::frontend::v1
