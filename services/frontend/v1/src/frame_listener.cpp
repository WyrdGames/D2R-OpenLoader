#include <openloader/frontend/v1/frame_listener.h>

#include <cstring>

namespace openloader::frontend::v1 {

FrameListener::FrameListener() = default;

void FrameListener::SetEventDelivery(EventDeliveryFn fn) {
    std::lock_guard lock(mutex_);
    deliver_ = std::move(fn);
}

uint64_t FrameListener::FrameCount() const {
    std::lock_guard lock(mutex_);
    return frameCount_;
}

void FrameListener::OnUiFrame(uint64_t frameIndex, int32_t viewportW,
                                int32_t viewportH) {
    // Update state and snapshot the delivery callback under the lock, then
    // deliver with the lock released: a subscriber may call back into this
    // listener (SetEventDelivery, FrameCount) from inside the callback.
    EventDeliveryFn deliver;
    uint64_t sequence = 0;
    uint64_t deltaMicros = 0;
    bool viewportChanged = false;
    {
        std::lock_guard lock(mutex_);
        sequence = ++frameCount_;

        auto now = std::chrono::steady_clock::now();
        uint64_t nowMicros = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                now.time_since_epoch())
                .count());
        if (!firstFrame_) {
            deltaMicros =
                nowMicros > lastTimeMicros_ ? nowMicros - lastTimeMicros_ : 0;
        }
        firstFrame_ = false;
        lastTimeMicros_ = nowMicros;

        viewportChanged =
            viewportW != lastViewportW_ || viewportH != lastViewportH_;
        lastViewportW_ = viewportW;
        lastViewportH_ = viewportH;

        deliver = deliver_;
    }

    if (!deliver) return;

    ol_event_ui_frame frame {};
    frame.header.structSize = sizeof(ol_event_ui_frame);
    frame.header.eventId = OL_EVENT_UI_FRAME;
    frame.header.source = {0};
    frame.header.sequence = sequence;
    frame.frameIndex = frameIndex;
    frame.deltaMicros = deltaMicros;
    frame.viewportWidth = viewportW;
    frame.viewportHeight = viewportH;
    deliver(reinterpret_cast<const ol_event*>(&frame));

    if (viewportChanged) {
        ol_event_ui_frame vp = frame;
        vp.header.eventId = OL_EVENT_VIEWPORT;
        deliver(reinterpret_cast<const ol_event*>(&vp));
    }
}

} // namespace openloader::frontend::v1
