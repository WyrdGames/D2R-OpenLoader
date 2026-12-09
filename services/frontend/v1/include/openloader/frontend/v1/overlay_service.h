#pragma once

/*
 * Open API v1 overlay service (OL_SERVICE_OVERLAY, id 201).
 *
 * Draw callbacks, images. Driven through ol_ui_backend.
 * All functions are UI-thread only.
 */

#include <openloader/presentation.h>
#include <openloader/host/backend/ui.h>

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace openloader::frontend::v1 {

class OverlayService {
public:
    OverlayService();
    ~OverlayService();
    OverlayService(const OverlayService&) = delete;
    OverlayService& operator=(const OverlayService&) = delete;

    void SetBackend(const ol_ui_backend* backend, void* userData);

    /* The host's drawing functions, handed to draw callbacks as dc->api.
     * NULL (or a table smaller than ol_draw_api) = the built-in no-op table,
     * so dc->api is never NULL inside a draw callback. */
    void SetDrawApi(const ol_draw_api* drawApi);

    const ol_overlay_api* Table() const noexcept { return &table_; }

    void OnPluginUnload(ol_plugin plugin);

    void RunFrame(uint64_t frameIndex, int32_t viewportW, int32_t viewportH);

    ol_result AddOverlay(ol_plugin self, const ol_overlay_desc* desc,
                         ol_overlay* outOverlay);
    ol_result RemoveOverlay(ol_plugin self, ol_overlay overlay);
    ol_result SetOverlayEnabled(ol_plugin self, ol_overlay overlay,
                                int32_t enabled);
    ol_result LoadImage(ol_plugin self, const char* virtualPath,
                        ol_image* outImage);
    ol_result CreateImage(ol_plugin self, uint32_t width, uint32_t height,
                          const uint32_t* pixels, ol_image* outImage);
    ol_result GetImageSize(ol_plugin self, ol_image image, uint32_t* outWidth,
                           uint32_t* outHeight);
    ol_result ReleaseImage(ol_plugin self, ol_image image);

    static constexpr uint32_t kMaxImageDimension = 8192;

    size_t OverlayCount() const;
    size_t ImageCount() const;

private:
    struct OverlayRecord {
        uint64_t          handle = 0;
        uint64_t          plugin = 0;
        ol_ui_overlay_id  backendId = 0;
        uint32_t          layer = 0;
        int32_t           zOrder = 0;
        ol_draw_fn        draw = nullptr;
        void*             userData = nullptr;
        int32_t           enabled = 1;
    };

    struct ImageRecord {
        uint64_t  handle = 0;
        uint64_t  plugin = 0;
        uint32_t  width = 0;
        uint32_t  height = 0;
        std::vector<uint32_t> pixels;
    };

    OverlayRecord* FindOverlayRecord(uint64_t handle);
    ImageRecord* FindImageRecord(uint64_t handle);

    mutable std::mutex              mutex_;
    const ol_ui_backend*            backend_ = nullptr;
    void*                           backendUserData_ = nullptr;
    const ol_draw_api*              drawApi_ = nullptr;
    std::vector<OverlayRecord>      overlays_;
    std::vector<ImageRecord>        images_;
    uint64_t                        nextOverlay_ = 1;
    uint64_t                        nextImage_ = 1;
    ol_overlay_api                  table_;
};

} // namespace openloader::frontend::v1
