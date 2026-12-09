#include <openloader/frontend/v1/frame_listener.h>

#include <cstring>

namespace openloader::frontend::v1 {

FrameListener::FrameListener() = default;

void FrameListener::SetEventDelivery(EventDeliveryFn fn) {
    std::lock_guard lock(mutex_);
    deliver_ = std::move(fn);
}

void FrameListener::OnUiFrame(uint64_t frameIndex, int32_t viewportW,
                                int32_t viewportH) {
    std::lock_guard lock(mutex_);
    ++frameCount_;

    auto now = std::chrono::steady_clock::now();
    uint64_t nowMicros =
        static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                  now.time_since_epoch())
                                  .count());
    uint64_t deltaMicros = 0;
    if (!firstFrame_) {
        deltaMicros = nowMicros > lastTimeMicros_ ? nowMicros - lastTimeMicros_ : 0;
    }
    firstFrame_ = false;
    lastTimeMicros_ = nowMicros;

    if (deliver_) {
        ol_event_ui_frame frame {};
        frame.header.structSize = sizeof(ol_event_ui_frame);
        frame.header.eventId = OL_EVENT_UI_FRAME;
        frame.header.source = {0};
        frame.header.sequence = frameCount_;
        frame.frameIndex = frameIndex;
        frame.deltaMicros = deltaMicros;
        frame.viewportWidth = viewportW;
        frame.viewportHeight = viewportH;
        deliver_(reinterpret_cast<const ol_event*>(&frame));
    }

    bool viewportChanged =
        viewportW != lastViewportW_ || viewportH != lastViewportH_;
    if (viewportChanged && deliver_) {
        ol_event_ui_frame vp {};
        vp.header.structSize = sizeof(ol_event_ui_frame);
        vp.header.eventId = OL_EVENT_VIEWPORT;
        vp.header.source = {0};
        vp.header.sequence = frameCount_;
        vp.frameIndex = frameIndex;
        vp.deltaMicros = deltaMicros;
        vp.viewportWidth = viewportW;
        vp.viewportHeight = viewportH;
        deliver_(reinterpret_cast<const ol_event*>(&vp));
    }
    lastViewportW_ = viewportW;
    lastViewportH_ = viewportH;
}

} // namespace openloader::frontend::v1
