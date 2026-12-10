#include <openloader/frontend/v1/ui_service.h>

#include <algorithm>
#include <cstring>
#include <thread>

namespace openloader::frontend::v1 {

namespace {

UiService* g_ui = nullptr;

// Table calls reach the active service on its UI thread only.
template <typename Fn>
ol_result OnUi(Fn&& call) {
    UiService* ui = g_ui;
    if (ui == nullptr) return OL_ERR_UNSUPPORTED;
    if (!ui->OnUiThread()) return OL_ERR_WRONG_THREAD;
    return call(*ui);
}

ol_result OL_CALL FindPanelEntry(ol_plugin s, const char* name,
                                  ol_panel* out) OL_NOEXCEPT_TYPE {
    return OnUi([&](UiService& u) { return u.FindPanel(s, name, out); });
}
ol_result OL_CALL CreatePanelEntry(ol_plugin s, const ol_panel_desc* d,
                                    ol_panel* out) OL_NOEXCEPT_TYPE {
    return OnUi([&](UiService& u) { return u.CreatePanel(s, d, out); });
}
ol_result OL_CALL DestroyPanelEntry(ol_plugin s,
                                     ol_panel p) OL_NOEXCEPT_TYPE {
    return OnUi([&](UiService& u) { return u.DestroyPanel(s, p); });
}
ol_result OL_CALL SetPanelVisibleEntry(ol_plugin s, ol_panel p,
                                        int32_t v) OL_NOEXCEPT_TYPE {
    return OnUi([&](UiService& u) { return u.SetPanelVisible(s, p, v); });
}
ol_result OL_CALL GetPanelVisibleEntry(ol_plugin s, ol_panel p,
                                        int32_t* v) OL_NOEXCEPT_TYPE {
    return OnUi([&](UiService& u) { return u.GetPanelVisible(s, p, v); });
}
ol_result OL_CALL FindWidgetEntry(ol_plugin s, ol_panel p, const char* path,
                                   ol_widget* out) OL_NOEXCEPT_TYPE {
    return OnUi([&](UiService& u) { return u.FindWidget(s, p, path, out); });
}
ol_result OL_CALL GetWidgetStateEntry(ol_plugin s, ol_widget w,
                                       ol_widget_state* out) OL_NOEXCEPT_TYPE {
    return OnUi([&](UiService& u) { return u.GetWidgetState(s, w, out); });
}
ol_result OL_CALL SetWidgetVisibleEntry(ol_plugin s, ol_widget w,
                                         int32_t v) OL_NOEXCEPT_TYPE {
    return OnUi([&](UiService& u) { return u.SetWidgetVisible(s, w, v); });
}
ol_result OL_CALL SetWidgetEnabledEntry(ol_plugin s, ol_widget w,
                                         int32_t e) OL_NOEXCEPT_TYPE {
    return OnUi([&](UiService& u) { return u.SetWidgetEnabled(s, w, e); });
}
ol_result OL_CALL SetWidgetRectEntry(ol_plugin s, ol_widget w,
                                      ol_rect r) OL_NOEXCEPT_TYPE {
    return OnUi([&](UiService& u) { return u.SetWidgetRect(s, w, r); });
}
ol_result OL_CALL SetWidgetTextColorEntry(ol_plugin s, ol_widget w,
                                           ol_color c) OL_NOEXCEPT_TYPE {
    return OnUi([&](UiService& u) { return u.SetWidgetTextColor(s, w, c); });
}
ol_result OL_CALL GetWidgetTextEntry(ol_plugin s, ol_widget w, char* buf,
                                      size_t cap,
                                      size_t* out) OL_NOEXCEPT_TYPE {
    return OnUi([&](UiService& u) { return u.GetWidgetText(s, w, buf, cap, out); });
}
ol_result OL_CALL SetWidgetTextEntry(ol_plugin s, ol_widget w,
                                      const char* t) OL_NOEXCEPT_TYPE {
    return OnUi([&](UiService& u) { return u.SetWidgetText(s, w, t); });
}
ol_result OL_CALL SetWidgetImageEntry(ol_plugin s, ol_widget w,
                                       const char* p,
                                       uint32_t f) OL_NOEXCEPT_TYPE {
    return OnUi([&](UiService& u) { return u.SetWidgetImage(s, w, p, f); });
}
ol_result OL_CALL HitTestEntry(ol_plugin s, int32_t x, int32_t y,
                                ol_widget* out) OL_NOEXCEPT_TYPE {
    return OnUi([&](UiService& u) { return u.HitTest(s, x, y, out); });
}
ol_result OL_CALL GetUiModesEntry(ol_plugin s,
                                   uint64_t* out) OL_NOEXCEPT_TYPE {
    return OnUi([&](UiService& u) { return u.GetUiModes(s, out); });
}
ol_result OL_CALL GetViewportEntry(ol_plugin s, int32_t* w,
                                    int32_t* h) OL_NOEXCEPT_TYPE {
    return OnUi([&](UiService& u) { return u.GetViewport(s, w, h); });
}

} // namespace

UiService::UiService() {
    std::memset(&table_, 0, sizeof(table_));
    table_.structSize = OL_UI_API_V1_SIZE;
    table_.version = OL_UI_VERSION;
    table_.findPanel = FindPanelEntry;
    table_.createPanel = CreatePanelEntry;
    table_.destroyPanel = DestroyPanelEntry;
    table_.setPanelVisible = SetPanelVisibleEntry;
    table_.getPanelVisible = GetPanelVisibleEntry;
    table_.findWidget = FindWidgetEntry;
    table_.getWidgetState = GetWidgetStateEntry;
    table_.setWidgetVisible = SetWidgetVisibleEntry;
    table_.setWidgetEnabled = SetWidgetEnabledEntry;
    table_.setWidgetRect = SetWidgetRectEntry;
    table_.setWidgetTextColor = SetWidgetTextColorEntry;
    table_.getWidgetText = GetWidgetTextEntry;
    table_.setWidgetText = SetWidgetTextEntry;
    table_.setWidgetImage = SetWidgetImageEntry;
    table_.hitTest = HitTestEntry;
    table_.getUiModes = GetUiModesEntry;
    table_.getViewport = GetViewportEntry;
    g_ui = this;
}

UiService::~UiService() {
    if (g_ui == this) g_ui = nullptr;
}

void UiService::SetBackend(const ol_ui_backend* backend, void* userData) {
    std::lock_guard lock(mutex_);
    backend_ = {backend, userData};
}

bool UiService::HasBackend() const {
    std::lock_guard lock(mutex_);
    return backend_.table != nullptr;
}

UiService::Backend UiService::CurrentBackend() const {
    std::lock_guard lock(mutex_);
    return backend_;
}

void UiService::SetUiThread(std::thread::id id, std::function<void(std::function<void()>)> post) {
    std::lock_guard lock(mutex_);
    uiThread_ = id;
    postToUi_ = std::move(post);
}

bool UiService::OnUiThread() const {
    std::lock_guard lock(mutex_);
    return uiThread_ == std::thread::id {} || uiThread_ == std::this_thread::get_id();
}

void UiService::SetViewport(int32_t w, int32_t h) {
    std::lock_guard lock(mutex_);
    viewportW_ = w;
    viewportH_ = h;
}

void UiService::SetUiModes(uint64_t modes) {
    std::lock_guard lock(mutex_);
    uiModes_ = modes;
}

void UiService::OnPluginUnload(ol_plugin plugin) {
    std::vector<ol_ui_panel_id> doomed;
    Backend backend;
    std::function<void(std::function<void()>)> post;
    {
        std::lock_guard lock(mutex_);
        closedPlugins_.insert(plugin.value);
        std::erase_if(panels_, [&](const PanelRecord& p) {
            if (p.plugin != plugin.value) return false;
            if (p.backendId) doomed.push_back(*p.backendId);
            return true;
        });
        std::erase_if(widgets_, [&](const WidgetRecord& w) { return FindPanelRecord(w.panel) == nullptr; });
        backend = backend_;
        post = postToUi_;
    }
    if (doomed.empty() || backend.table == nullptr || backend.table->destroyPanel == nullptr) return;
    auto destroy = [backend, ids = std::move(doomed)] {
        for (const ol_ui_panel_id id : ids) backend.table->destroyPanel(id, backend.userData);
    };
    if (OnUiThread()) {
        destroy();
    } else {
        post(std::move(destroy));
    }
}

UiService::PanelRecord* UiService::FindPanelRecord(uint64_t handle) {
    for (auto& p : panels_) {
        if (p.handle == handle) return &p;
    }
    return nullptr;
}

UiService::WidgetRecord* UiService::FindWidgetRecord(uint64_t handle) {
    for (auto& w : widgets_) {
        if (w.handle == handle) return &w;
    }
    return nullptr;
}

ol_result UiService::FindPanel(ol_plugin /*self*/, const char* name,
                                ol_panel* outPanel) {
    if (name == nullptr || outPanel == nullptr) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    for (const auto& p : panels_) {
        if (p.name == name) {
            outPanel->value = p.handle;
            return OL_OK;
        }
    }
    return OL_ERR_NOT_FOUND;
}

ol_result UiService::CreatePanel(ol_plugin self, const ol_panel_desc* desc,
                                  ol_panel* outPanel) {
    if (desc == nullptr || outPanel == nullptr) return OL_ERR_INVALID_ARG;
    if (desc->structSize < OL_PANEL_DESC_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
    if (desc->name == nullptr) return OL_ERR_INVALID_ARG;

    uint64_t handle = 0;
    Backend backend;
    {
        std::lock_guard lock(mutex_);
        if (closedPlugins_.count(self.value) != 0) return OL_ERR_STALE_HANDLE;
        for (const auto& p : panels_) {
            if (p.name == desc->name) return OL_ERR_CONFLICT;
        }
        // The record reserves the name while the backend builds the panel.
        handle = nextPanel_++;
        const int32_t visible = (desc->flags & OL_PANEL_FLAG_START_HIDDEN) ? 0 : 1;
        panels_.push_back({handle, self.value, std::nullopt, desc->name, visible});
        backend = backend_;
    }

    ol_ui_panel_id backendId = 0;
    int32_t rc = OL_OK;
    if (backend.table && backend.table->createPanel) {
        rc = backend.table->createPanel(desc->name, desc->flags, &backendId, backend.userData);
    }
    {
        std::lock_guard lock(mutex_);
        if (rc != OL_OK) {
            std::erase_if(panels_, [handle](const PanelRecord& p) { return p.handle == handle; });
            return rc;
        }
        if (auto* record = FindPanelRecord(handle)) {
            record->backendId = backendId;
            outPanel->value = handle;
            return OL_OK;
        }
    }
    // Swept while the backend was building it.
    if (backend.table && backend.table->destroyPanel) backend.table->destroyPanel(backendId, backend.userData);
    return OL_ERR_STALE_HANDLE;
}

ol_result UiService::DestroyPanel(ol_plugin self, ol_panel panel) {
    if (OL_HANDLE_IS_NULL(panel)) return OL_ERR_INVALID_ARG;
    std::optional<ol_ui_panel_id> backendId;
    Backend backend;
    {
        std::lock_guard lock(mutex_);
        auto* record = FindPanelRecord(panel.value);
        if (!record) return OL_ERR_STALE_HANDLE;
        if (record->plugin != self.value) return OL_ERR_DENIED;
        backendId = record->backendId;
        backend = backend_;
        std::erase_if(panels_, [&](const PanelRecord& p) { return p.handle == panel.value; });
        std::erase_if(widgets_, [&](const WidgetRecord& w) { return w.panel == panel.value; });
    }
    if (backendId && backend.table && backend.table->destroyPanel) {
        backend.table->destroyPanel(*backendId, backend.userData);
    }
    return OL_OK;
}

ol_result UiService::SetPanelVisible(ol_plugin self, ol_panel panel,
                                      int32_t visible) {
    if (OL_HANDLE_IS_NULL(panel)) return OL_ERR_INVALID_ARG;
    std::optional<ol_ui_panel_id> backendId;
    Backend backend;
    {
        std::lock_guard lock(mutex_);
        auto* record = FindPanelRecord(panel.value);
        if (!record) return OL_ERR_STALE_HANDLE;
        if (record->plugin != self.value) return OL_ERR_DENIED;
        backendId = record->backendId;
        backend = backend_;
    }
    if (backendId && backend.table && backend.table->setPanelVisible) {
        const int32_t rc = backend.table->setPanelVisible(*backendId, visible, backend.userData);
        if (rc != OL_OK) return rc;
    }
    std::lock_guard lock(mutex_);
    auto* record = FindPanelRecord(panel.value);
    if (!record) return OL_ERR_STALE_HANDLE;
    record->visible = visible;
    return OL_OK;
}

ol_result UiService::GetPanelVisible(ol_plugin /*self*/, ol_panel panel,
                                      int32_t* outVisible) {
    if (OL_HANDLE_IS_NULL(panel) || outVisible == nullptr)
        return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    auto* record = FindPanelRecord(panel.value);
    if (!record) return OL_ERR_STALE_HANDLE;
    *outVisible = record->visible;
    return OL_OK;
}

ol_result UiService::FindWidget(ol_plugin /*self*/, ol_panel panel,
                                 const char* path, ol_widget* outWidget) {
    if (OL_HANDLE_IS_NULL(panel) || path == nullptr || outWidget == nullptr)
        return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    auto* panelRec = FindPanelRecord(panel.value);
    if (!panelRec) return OL_ERR_STALE_HANDLE;

    for (const auto& w : widgets_) {
        if (w.panel == panel.value && w.path == path) {
            outWidget->value = w.handle;
            return OL_OK;
        }
    }
    return OL_ERR_NOT_FOUND;
}

ol_result UiService::RegisterWidget(ol_panel panel, const char* path,
                                     uint32_t kind, ol_rect rect,
                                     ol_widget* outWidget) {
    if (OL_HANDLE_IS_NULL(panel) || path == nullptr || *path == '\0' ||
        outWidget == nullptr)
        return OL_ERR_INVALID_ARG;
    if (kind > OL_WIDGET_KIND_GRID) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    if (!FindPanelRecord(panel.value)) return OL_ERR_STALE_HANDLE;
    for (const auto& w : widgets_) {
        if (w.panel == panel.value && w.path == path) return OL_ERR_CONFLICT;
    }

    uint64_t h = nextWidget_++;
    ol_widget_state state {};
    state.structSize = sizeof(ol_widget_state);
    state.kind = kind;
    state.flags = OL_WIDGET_VISIBLE | OL_WIDGET_ENABLED;
    state.rect = rect;
    widgets_.push_back({h, panel.value, path, state, {}});
    outWidget->value = h;
    return OL_OK;
}

ol_result UiService::GetWidgetState(ol_plugin /*self*/, ol_widget widget,
                                     ol_widget_state* out) {
    if (OL_HANDLE_IS_NULL(widget) || out == nullptr) return OL_ERR_INVALID_ARG;
    if (out->structSize < sizeof(ol_widget_state)) return OL_ERR_BAD_STRUCT_SIZE;
    std::lock_guard lock(mutex_);
    auto* record = FindWidgetRecord(widget.value);
    if (!record) return OL_ERR_STALE_HANDLE;
    uint32_t size = out->structSize;
    std::memcpy(out, &record->state, std::min<size_t>(size, sizeof(ol_widget_state)));
    out->structSize = size;
    return OL_OK;
}

ol_result UiService::SetWidgetVisible(ol_plugin /*self*/, ol_widget widget,
                                       int32_t visible) {
    if (OL_HANDLE_IS_NULL(widget)) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    auto* record = FindWidgetRecord(widget.value);
    if (!record) return OL_ERR_STALE_HANDLE;
    if (visible) {
        record->state.flags |= OL_WIDGET_VISIBLE;
    } else {
        record->state.flags &= ~OL_WIDGET_VISIBLE;
    }
    return OL_OK;
}

ol_result UiService::SetWidgetEnabled(ol_plugin /*self*/, ol_widget widget,
                                       int32_t enabled) {
    if (OL_HANDLE_IS_NULL(widget)) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    auto* record = FindWidgetRecord(widget.value);
    if (!record) return OL_ERR_STALE_HANDLE;
    if (enabled) {
        record->state.flags |= OL_WIDGET_ENABLED;
    } else {
        record->state.flags &= ~OL_WIDGET_ENABLED;
    }
    return OL_OK;
}

ol_result UiService::SetWidgetRect(ol_plugin /*self*/, ol_widget widget,
                                    ol_rect rect) {
    if (OL_HANDLE_IS_NULL(widget)) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    auto* record = FindWidgetRecord(widget.value);
    if (!record) return OL_ERR_STALE_HANDLE;
    record->state.rect = rect;
    return OL_OK;
}

ol_result UiService::SetWidgetTextColor(ol_plugin /*self*/, ol_widget widget,
                                         ol_color color) {
    if (OL_HANDLE_IS_NULL(widget)) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    auto* record = FindWidgetRecord(widget.value);
    if (!record) return OL_ERR_STALE_HANDLE;
    record->state.textColor = color;
    return OL_OK;
}

ol_result UiService::GetWidgetText(ol_plugin /*self*/, ol_widget widget,
                                    char* buffer, size_t capacity,
                                    size_t* outLength) {
    if (OL_HANDLE_IS_NULL(widget)) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    auto* record = FindWidgetRecord(widget.value);
    if (!record) return OL_ERR_STALE_HANDLE;
    // Text copy-out (api.h rule 4).
    const size_t len = record->text.size();
    if (outLength) *outLength = len;
    if (buffer == nullptr && capacity == 0) return OL_OK;
    if (buffer == nullptr || len + 1 > capacity) return OL_ERR_BUFFER_TOO_SMALL;
    std::memcpy(buffer, record->text.c_str(), len + 1);
    return OL_OK;
}

ol_result UiService::SetWidgetText(ol_plugin /*self*/, ol_widget widget,
                                    const char* text) {
    if (OL_HANDLE_IS_NULL(widget) || text == nullptr) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    auto* record = FindWidgetRecord(widget.value);
    if (!record) return OL_ERR_STALE_HANDLE;
    record->text = text;
    return OL_OK;
}

ol_result UiService::SetWidgetImage(ol_plugin /*self*/, ol_widget widget,
                                     const char* /*imagePath*/, uint32_t frame) {
    if (OL_HANDLE_IS_NULL(widget)) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    auto* record = FindWidgetRecord(widget.value);
    if (!record) return OL_ERR_STALE_HANDLE;
    record->state.frame = frame;
    return OL_OK;
}

ol_result UiService::HitTest(ol_plugin /*self*/, int32_t x, int32_t y,
                              ol_widget* outWidget) {
    if (outWidget == nullptr) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    // Later-declared widgets are on top. Bounds in 64 bits: x + width cannot
    // overflow there for any int32_t inputs.
    for (auto it = widgets_.rbegin(); it != widgets_.rend(); ++it) {
        const auto& w = *it;
        if (!(w.state.flags & OL_WIDGET_VISIBLE)) continue;
        const auto& r = w.state.rect;
        const int64_t left = r.x;
        const int64_t top = r.y;
        const int64_t right = left + static_cast<int64_t>(r.width);
        const int64_t bottom = top + static_cast<int64_t>(r.height);
        if (x >= left && x < right && y >= top && y < bottom) {
            outWidget->value = w.handle;
            return OL_OK;
        }
    }
    return OL_ERR_NOT_FOUND;
}

ol_result UiService::GetUiModes(ol_plugin /*self*/, uint64_t* outModes) {
    if (outModes == nullptr) return OL_ERR_INVALID_ARG;
    const Backend backend = CurrentBackend();
    if (backend.table && backend.table->getMode) {
        uint32_t mode = 0;
        if (backend.table->getMode(&mode, backend.userData) == OL_OK) {
            *outModes = mode;
            return OL_OK;
        }
    }
    std::lock_guard lock(mutex_);
    *outModes = uiModes_;
    return OL_OK;
}

ol_result UiService::GetViewport(ol_plugin /*self*/, int32_t* outWidth,
                                  int32_t* outHeight) {
    if (outWidth == nullptr || outHeight == nullptr) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    *outWidth = viewportW_;
    *outHeight = viewportH_;
    return OL_OK;
}

} // namespace openloader::frontend::v1
