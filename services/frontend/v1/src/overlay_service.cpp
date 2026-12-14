#include <openloader/frontend/v1/overlay_service.h>

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace openloader::frontend::v1 {

namespace {

OverlayService* g_overlay = nullptr;

ol_result OL_CALL AddOverlayEntry(ol_plugin s, const ol_overlay_desc* d,
                                   ol_overlay* out) OL_NOEXCEPT_TYPE {
    return g_overlay ? g_overlay->AddOverlay(s, d, out) : OL_ERR_UNSUPPORTED;
}
ol_result OL_CALL RemoveOverlayEntry(ol_plugin s,
                                      ol_overlay o) OL_NOEXCEPT_TYPE {
    return g_overlay ? g_overlay->RemoveOverlay(s, o) : OL_ERR_UNSUPPORTED;
}
ol_result OL_CALL SetOverlayEnabledEntry(ol_plugin s, ol_overlay o,
                                          int32_t e) OL_NOEXCEPT_TYPE {
    return g_overlay ? g_overlay->SetOverlayEnabled(s, o, e)
                     : OL_ERR_UNSUPPORTED;
}
ol_result OL_CALL LoadImageEntry(ol_plugin s, const char* p,
                                  ol_image* out) OL_NOEXCEPT_TYPE {
    return g_overlay ? g_overlay->LoadImage(s, p, out) : OL_ERR_UNSUPPORTED;
}
ol_result OL_CALL CreateImageEntry(ol_plugin s, uint32_t w, uint32_t h,
                                    const uint32_t* px,
                                    ol_image* out) OL_NOEXCEPT_TYPE {
    return g_overlay ? g_overlay->CreateImage(s, w, h, px, out)
                     : OL_ERR_UNSUPPORTED;
}
ol_result OL_CALL GetImageSizeEntry(ol_plugin s, ol_image i, uint32_t* w,
                                     uint32_t* h) OL_NOEXCEPT_TYPE {
    return g_overlay ? g_overlay->GetImageSize(s, i, w, h)
                     : OL_ERR_UNSUPPORTED;
}
ol_result OL_CALL ReleaseImageEntry(ol_plugin s,
                                     ol_image i) OL_NOEXCEPT_TYPE {
    return g_overlay ? g_overlay->ReleaseImage(s, i) : OL_ERR_UNSUPPORTED;
}

// Built-in draw table used when the host supplies no drawing functions: every
// call is accepted and draws nothing, so dc->api is never NULL.
void OL_CALL NullFillRect(const ol_draw_context*, ol_rect, ol_color) OL_NOEXCEPT_TYPE {}
void OL_CALL NullStrokeRect(const ol_draw_context*, ol_rect, ol_color, int32_t) OL_NOEXCEPT_TYPE {}
void OL_CALL NullDrawLine(const ol_draw_context*, int32_t, int32_t, int32_t, int32_t, ol_color,
                          int32_t) OL_NOEXCEPT_TYPE {}
void OL_CALL NullDrawText(const ol_draw_context*, int32_t, int32_t, const char*, ol_color,
                          uint32_t) OL_NOEXCEPT_TYPE {}
void OL_CALL NullMeasureText(const ol_draw_context*, const char*, uint32_t, int32_t* outWidth,
                             int32_t* outHeight) OL_NOEXCEPT_TYPE {
    if (outWidth) *outWidth = 0;
    if (outHeight) *outHeight = 0;
}
void OL_CALL NullDrawImage(const ol_draw_context*, ol_image, ol_rect, ol_color) OL_NOEXCEPT_TYPE {}
void OL_CALL NullPushClip(const ol_draw_context*, ol_rect) OL_NOEXCEPT_TYPE {}
void OL_CALL NullPopClip(const ol_draw_context*) OL_NOEXCEPT_TYPE {}

constexpr ol_draw_api kNullDrawApi = {
    sizeof(ol_draw_api), OL_OVERLAY_VERSION, NullFillRect, NullStrokeRect, NullDrawLine,
    NullDrawText,        NullMeasureText,    NullDrawImage, NullPushClip,  NullPopClip,
};

bool IsCompleteDrawApi(const ol_draw_api* api) {
    return api != nullptr && api->structSize >= sizeof(ol_draw_api) && api->fillRect &&
           api->strokeRect && api->drawLine && api->drawText && api->measureText &&
           api->drawImage && api->pushClip && api->popClip;
}

} // namespace

OverlayService::OverlayService() {
    std::memset(&table_, 0, sizeof(table_));
    table_.structSize = OL_OVERLAY_API_V1_SIZE;
    table_.version = OL_OVERLAY_VERSION;
    table_.addOverlay = AddOverlayEntry;
    table_.removeOverlay = RemoveOverlayEntry;
    table_.setOverlayEnabled = SetOverlayEnabledEntry;
    table_.loadImage = LoadImageEntry;
    table_.createImage = CreateImageEntry;
    table_.getImageSize = GetImageSizeEntry;
    table_.releaseImage = ReleaseImageEntry;
    g_overlay = this;
}

OverlayService::~OverlayService() {
    if (g_overlay == this) g_overlay = nullptr;
}

void OverlayService::SetBackend(const ol_ui_backend* backend, void* userData) {
    std::lock_guard lock(mutex_);
    backend_ = {backend, userData};
}

void OverlayService::SetUiThread(std::thread::id id, std::function<void(std::function<void()>)> post) {
    std::lock_guard lock(mutex_);
    uiThread_ = id;
    postToUi_ = std::move(post);
}

bool OverlayService::OnUiThread() const {
    std::lock_guard lock(mutex_);
    return uiThread_ == std::thread::id {} || uiThread_ == std::this_thread::get_id();
}

void OverlayService::SetCallbackGuard(CallbackGuard guard, FaultFn onFault) {
    std::lock_guard lock(mutex_);
    guard_ = guard;
    onFault_ = std::move(onFault);
}

void OverlayService::SetDrawApi(const ol_draw_api* drawApi) {
    std::lock_guard lock(mutex_);
    drawApi_ = IsCompleteDrawApi(drawApi) ? drawApi : nullptr;
}

void OverlayService::DestroyBackendOverlays(Backend backend, std::function<void(std::function<void()>)> post,
                                            std::vector<ol_ui_overlay_id> ids) const {
    if (ids.empty() || backend.table == nullptr || backend.table->destroyOverlay == nullptr) return;
    auto destroy = [backend, doomed = std::move(ids)] {
        for (const ol_ui_overlay_id id : doomed) backend.table->destroyOverlay(id, backend.userData);
    };
    if (OnUiThread()) {
        destroy();
    } else if (post) {
        post(std::move(destroy));
    }
}

void OverlayService::ClosePlugin(ol_plugin plugin) noexcept {
    try {
        calls_.Close(plugin.value);
        std::lock_guard lock(mutex_);
        closedPlugins_.insert(plugin.value);
    } catch (...) {
    }
}

bool OverlayService::PluginIdle(ol_plugin plugin) const noexcept {
    try {
        return calls_.Idle(plugin.value);
    } catch (...) {
        return false;
    }
}

void OverlayService::QuiescePlugin(ol_plugin plugin) noexcept {
    ClosePlugin(plugin);
    calls_.Drain(plugin.value);
}

void OverlayService::OnPluginUnload(ol_plugin plugin) {
    ClosePlugin(plugin);
    std::vector<ol_ui_overlay_id> doomed;
    Backend backend;
    std::function<void(std::function<void()>)> post;
    {
        std::lock_guard lock(mutex_);
        std::erase_if(overlays_, [&](const OverlayRecord& o) {
            if (o.plugin != plugin.value) return false;
            if (o.backendId) doomed.push_back(*o.backendId);
            return true;
        });
        std::erase_if(images_, [&](const ImageRecord& i) { return i.plugin == plugin.value; });
        backend = backend_;
        post = postToUi_;
    }
    DestroyBackendOverlays(backend, std::move(post), std::move(doomed));
}

void OverlayService::RunFrame(uint64_t frameIndex, int32_t viewportW,
                               int32_t viewportH) {
    std::vector<OverlayRecord> snapshot;
    const ol_draw_api* drawApi = &kNullDrawApi;
    CallbackGuard guard = nullptr;
    FaultFn onFault;
    {
        std::lock_guard lock(mutex_);
        if (drawApi_) drawApi = drawApi_;
        guard = guard_;
        onFault = onFault_;
        for (const auto& o : overlays_) {
            if (o.enabled && o.draw) snapshot.push_back(o);
        }
    }
    std::stable_sort(snapshot.begin(), snapshot.end(),
                     [](const OverlayRecord& a, const OverlayRecord& b) {
                         if (a.layer != b.layer) return a.layer < b.layer;
                         return a.zOrder < b.zOrder;
                     });

    ol_draw_context dc {};
    dc.structSize = sizeof(ol_draw_context);
    dc.api = drawApi;
    dc.frameIndex = frameIndex;
    dc.viewportWidth = viewportW;
    dc.viewportHeight = viewportH;
    dc.imguiContext = nullptr;
    dc.imguiVersion = 0;

    api::FaultCapture fault;
    for (const auto& o : snapshot) {
        bool ok = true;
        {
            const api::PluginCallGate::Call call(calls_, o.plugin);
            if (!call) continue;
            {
                std::lock_guard lock(mutex_);
                if (!FindOverlayRecord(o.handle)) continue;
            }
            dc.layer = o.layer;
            if (guard != nullptr) {
                ok = guard(o.draw, &dc, o.userData, &fault);
            } else {
                o.draw(&dc, o.userData);
            }
        }
        if (!ok) {
            std::vector<ol_ui_overlay_id> doomed;
            Backend backend;
            std::function<void(std::function<void()>)> post;
            {
                std::lock_guard lock(mutex_);
                std::erase_if(overlays_, [&](const OverlayRecord& rec) {
                    if (rec.handle != o.handle) return false;
                    if (rec.backendId) doomed.push_back(*rec.backendId);
                    return true;
                });
                backend = backend_;
                post = postToUi_;
            }
            DestroyBackendOverlays(backend, std::move(post), std::move(doomed));
            if (onFault) {
                try {
                    onFault(ol_plugin {o.plugin}, fault);
                } catch (...) {
                }
            }
        }
    }
}

OverlayService::OverlayRecord*
OverlayService::FindOverlayRecord(uint64_t handle) {
    for (auto& o : overlays_) {
        if (o.handle == handle) return &o;
    }
    return nullptr;
}

OverlayService::ImageRecord*
OverlayService::FindImageRecord(uint64_t handle) {
    for (auto& i : images_) {
        if (i.handle == handle) return &i;
    }
    return nullptr;
}

ol_result OverlayService::AddOverlay(ol_plugin self,
                                      const ol_overlay_desc* desc,
                                      ol_overlay* outOverlay) {
    if (desc == nullptr || outOverlay == nullptr) return OL_ERR_INVALID_ARG;
    if (desc->structSize < OL_OVERLAY_DESC_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
    if (desc->draw == nullptr || desc->name == nullptr || desc->flags != 0)
        return OL_ERR_INVALID_ARG;
    if (desc->layer > OL_LAYER_IMGUI) return OL_ERR_INVALID_ARG;
    if (desc->layer == OL_LAYER_IMGUI) return OL_ERR_UNSUPPORTED;

    uint64_t handle = 0;
    Backend backend;
    std::function<void(std::function<void()>)> post;
    {
        std::lock_guard lock(mutex_);
        if (closedPlugins_.count(self.value) != 0) return OL_ERR_STALE_HANDLE;
        handle = nextOverlay_++;
        overlays_.push_back({handle, self.value, std::nullopt, desc->layer, desc->zOrder,
                             desc->draw, desc->userData, 1});
        backend = backend_;
        post = postToUi_;
    }

    ol_ui_overlay_id backendId = 0;
    bool createdInBackend = false;
    int32_t rc = OL_OK;
    if (backend.table && backend.table->createOverlay) {
        rc = backend.table->createOverlay(desc->name, desc->flags, &backendId, backend.userData);
        createdInBackend = (rc == OL_OK);
    }

    {
        std::lock_guard lock(mutex_);
        if (rc != OL_OK) {
            std::erase_if(overlays_, [handle](const OverlayRecord& o) { return o.handle == handle; });
            return rc;
        }
        if (auto* record = FindOverlayRecord(handle)) {
            if (createdInBackend) record->backendId = backendId;
            outOverlay->value = handle;
            return OL_OK;
        }
    }
    // Swept while createOverlay ran outside the lock.
    if (createdInBackend) {
        DestroyBackendOverlays(backend, std::move(post), {backendId});
    }
    return OL_ERR_STALE_HANDLE;
}

ol_result OverlayService::RemoveOverlay(ol_plugin self, ol_overlay overlay) {
    if (OL_HANDLE_IS_NULL(overlay)) return OL_ERR_INVALID_ARG;
    std::vector<ol_ui_overlay_id> doomed;
    Backend backend;
    std::function<void(std::function<void()>)> post;
    {
        std::lock_guard lock(mutex_);
        auto* record = FindOverlayRecord(overlay.value);
        if (!record) return OL_ERR_STALE_HANDLE;
        if (record->plugin != self.value) return OL_ERR_DENIED;
        if (record->backendId) doomed.push_back(*record->backendId);
        std::erase_if(overlays_, [&](const OverlayRecord& o) {
            return o.handle == overlay.value;
        });
        backend = backend_;
        post = postToUi_;
    }
    DestroyBackendOverlays(backend, std::move(post), std::move(doomed));
    return OL_OK;
}

ol_result OverlayService::SetOverlayEnabled(ol_plugin self, ol_overlay overlay,
                                             int32_t enabled) {
    if (OL_HANDLE_IS_NULL(overlay)) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    auto* record = FindOverlayRecord(overlay.value);
    if (!record) return OL_ERR_STALE_HANDLE;
    if (record->plugin != self.value) return OL_ERR_DENIED;
    record->enabled = enabled;
    return OL_OK;
}

ol_result OverlayService::LoadImage(ol_plugin self, const char* virtualPath,
                                     ol_image* outImage) {
    (void)self;
    (void)virtualPath;
    (void)outImage;
    return OL_ERR_UNSUPPORTED;
}

ol_result OverlayService::CreateImage(ol_plugin self, uint32_t width,
                                       uint32_t height, const uint32_t* pixels,
                                       ol_image* outImage) {
    if (outImage == nullptr || width == 0 || height == 0 || pixels == nullptr)
        return OL_ERR_INVALID_ARG;
    if (width > kMaxImageDimension || height > kMaxImageDimension)
        return OL_ERR_LIMIT;
    // width, height <= 8192, so the product fits in 64 bits and in size_t.
    const uint64_t count = static_cast<uint64_t>(width) * height;
    if (count > SIZE_MAX / sizeof(uint32_t)) return OL_ERR_LIMIT;

    std::vector<uint32_t> copy(pixels, pixels + static_cast<size_t>(count));
    std::lock_guard lock(mutex_);
    if (closedPlugins_.count(self.value) != 0) return OL_ERR_STALE_HANDLE;
    uint64_t h = nextImage_++;
    images_.push_back({h, self.value, width, height, std::move(copy)});
    outImage->value = h;
    return OL_OK;
}

ol_result OverlayService::GetImageSize(ol_plugin /*self*/, ol_image image,
                                        uint32_t* outWidth,
                                        uint32_t* outHeight) {
    if (OL_HANDLE_IS_NULL(image) || outWidth == nullptr ||
        outHeight == nullptr)
        return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    auto* record = FindImageRecord(image.value);
    if (!record) return OL_ERR_STALE_HANDLE;
    *outWidth = record->width;
    *outHeight = record->height;
    return OL_OK;
}

ol_result OverlayService::ReleaseImage(ol_plugin self, ol_image image) {
    if (OL_HANDLE_IS_NULL(image)) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    auto* record = FindImageRecord(image.value);
    if (!record) return OL_ERR_STALE_HANDLE;
    if (record->plugin != self.value) return OL_ERR_DENIED;
    std::erase_if(images_,
                  [&](const ImageRecord& i) { return i.handle == image.value; });
    return OL_OK;
}

size_t OverlayService::OverlayCount() const {
    std::lock_guard lock(mutex_);
    return overlays_.size();
}

size_t OverlayService::ImageCount() const {
    std::lock_guard lock(mutex_);
    return images_.size();
}

} // namespace openloader::frontend::v1
