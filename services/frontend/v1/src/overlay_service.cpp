#include <openloader/frontend/v1/overlay_service.h>

#include <algorithm>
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
    backend_ = backend;
    backendUserData_ = userData;
}

void OverlayService::OnPluginUnload(ol_plugin plugin) {
    std::lock_guard lock(mutex_);
    auto it = overlays_.begin();
    while (it != overlays_.end()) {
        if (it->plugin == plugin.value) {
            if (backend_ && backend_->destroyOverlay) {
                backend_->destroyOverlay(it->backendId, backendUserData_);
            }
            it = overlays_.erase(it);
        } else {
            ++it;
        }
    }
    std::erase_if(images_,
                  [&](const ImageRecord& i) { return i.plugin == plugin.value; });
}

void OverlayService::RunFrame(uint64_t frameIndex, int32_t viewportW,
                               int32_t viewportH) {
    std::vector<OverlayRecord> snapshot;
    {
        std::lock_guard lock(mutex_);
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
    dc.frameIndex = frameIndex;
    dc.viewportWidth = viewportW;
    dc.viewportHeight = viewportH;
    dc.imguiContext = nullptr;
    dc.imguiVersion = 0;

    for (const auto& o : snapshot) {
        dc.layer = o.layer;
        o.draw(&dc, o.userData);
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
    if (desc->draw == nullptr) return OL_ERR_INVALID_ARG;
    if (desc->layer == OL_LAYER_IMGUI) return OL_ERR_UNSUPPORTED;

    std::lock_guard lock(mutex_);

    ol_ui_overlay_id backendId = 0;
    if (backend_ && backend_->createOverlay) {
        int32_t rc = backend_->createOverlay(desc->name, desc->flags,
                                             &backendId, backendUserData_);
        if (rc != OL_OK) return rc;
    }

    uint64_t h = nextOverlay_++;
    overlays_.push_back(
        {h, self.value, backendId, desc->layer, desc->zOrder, desc->draw,
         desc->userData, 1});
    outOverlay->value = h;
    return OL_OK;
}

ol_result OverlayService::RemoveOverlay(ol_plugin self, ol_overlay overlay) {
    if (OL_HANDLE_IS_NULL(overlay)) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    auto* record = FindOverlayRecord(overlay.value);
    if (!record) return OL_ERR_STALE_HANDLE;
    if (record->plugin != self.value) return OL_ERR_DENIED;

    if (backend_ && backend_->destroyOverlay) {
        backend_->destroyOverlay(record->backendId, backendUserData_);
    }
    std::erase_if(overlays_, [&](const OverlayRecord& o) {
        return o.handle == overlay.value;
    });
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

    std::lock_guard lock(mutex_);
    uint64_t h = nextImage_++;
    images_.push_back({h, self.value, width, height});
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
