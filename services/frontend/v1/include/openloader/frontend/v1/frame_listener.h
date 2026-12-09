#pragma once

/*
 * UI-thread frame listener [RC-09].
 *
 * Receives onUiFrame from the lifecycle hub and builds OL_EVENT_UI_FRAME
 * payloads for subscribers. Also fires OL_EVENT_VIEWPORT when the viewport
 * size changes.
 */

#include <openloader/presentation.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <vector>

namespace openloader::frontend::v1 {

using EventDeliveryFn = std::function<void(const ol_event* event)>;

class FrameListener {
public:
    FrameListener();
    ~FrameListener() = default;
    FrameListener(const FrameListener&) = delete;
    FrameListener& operator=(const FrameListener&) = delete;

    void SetEventDelivery(EventDeliveryFn fn);

    void OnUiFrame(uint64_t frameIndex, int32_t viewportW, int32_t viewportH);

    uint64_t FrameCount() const noexcept { return frameCount_; }

private:
    mutable std::mutex  mutex_;
    EventDeliveryFn     deliver_;
    uint64_t            frameCount_ = 0;
    uint64_t            lastTimeMicros_ = 0;
    int32_t             lastViewportW_ = 0;
    int32_t             lastViewportH_ = 0;
    bool                firstFrame_ = true;
};

} // namespace openloader::frontend::v1
