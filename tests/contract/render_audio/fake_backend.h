/* SPDX-License-Identifier: MIT
 * A recording ol_render_audio_backend for the render/audio contract tests.
 * Every slot records its calls; a per-slot result can make it fail; optional
 * re-entry callbacks run inside a slot (to test that the service never holds
 * its lock across a backend call).
 */
#pragma once

#include <openloader/host/backend/render_audio.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ra_test {

struct FakeBackend {
    // bindCore
    const ol_render_audio_core_hooks* hooks = nullptr;
    void* coreContext = nullptr;
    int32_t bindCoreRc = OL_OK;
    int bindCoreCalls = 0;
    // setActiveHooks
    uint32_t activeMask = 0;
    int activeCalls = 0;

    // Effective values: has* false after a NULL (back to the user's settings).
    bool hasCamera = false;
    ol_render_be_camera camera{};
    int cameraCalls = 0;
    int32_t cameraRc = OL_OK;
    std::function<void()> onSetCamera; // runs inside setCamera, once per arm
    bool hasVisual = false;
    ol_visual_override visual{};
    int visualCalls = 0;
    int32_t visualRc = OL_OK;
    bool hasAspect = false;
    ol_aspect_override aspect{};
    int aspectCalls = 0;
    int32_t aspectRc = OL_OK;

    // Unit effects
    struct Effect {
        uint64_t id;
        ol_render_be_unit_effect desc;
        std::string path;
    };
    std::vector<Effect> effects;
    std::vector<uint64_t> detached; // in call order
    int32_t attachRc = OL_OK;
    uint64_t nextId = 1000;

    // Stats and settings
    ol_render_stats stats{};
    int32_t statsRc = OL_OK;
    ol_render_settings settings{};

    // Mixer
    struct Voice {
        uint64_t id;
        ol_render_be_sound desc;
        std::string name, path;
    };
    std::vector<Voice> voices;
    std::vector<uint64_t> stopped; // in call order
    int32_t playRc = OL_OK;
    std::function<void()> onPlay;
    ol_sound_volumes volumes{};
    ol_sound_table_info tableInfo{};

    FakeBackend();
    // The full table; the test may null slots in its copy.
    ol_render_audio_backend table() const;
};

} // namespace ra_test
