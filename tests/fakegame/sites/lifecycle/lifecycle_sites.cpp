/* SPDX-License-Identifier: MIT
 * Fakegame lifecycle hook sites.
 * Provides the lifecycle backend callbacks for the fakegame test host:
 * getProcessMode and getSession.
 */
#include <openloader/host/backend/lifecycle.h>
#include <cstring>

namespace {

uint32_t g_processMode = OL_PROCESS_MODE_SINGLEPLAYER;
ol_session_state g_sessionState {};
bool g_sessionActive = false;

}

extern "C" {

void fakegame_lifecycle_set_process_mode(uint32_t mode) {
    g_processMode = mode;
}

void fakegame_lifecycle_set_session(const ol_session_state* state) {
    if (state) {
        g_sessionState = *state;
        g_sessionActive = true;
    } else {
        g_sessionActive = false;
    }
}

static int32_t OL_CALL lifecycle_get_process_mode(void*, uint32_t* outMode) noexcept {
    if (!outMode) return OL_ERR_INVALID_ARG;
    *outMode = g_processMode;
    return OL_OK;
}

static int32_t OL_CALL lifecycle_get_session(void*, ol_session_state* out) noexcept {
    if (!out) return OL_ERR_INVALID_ARG;
    if (!g_sessionActive) return OL_ERR_UNAVAILABLE;
    *out = g_sessionState;
    return OL_OK;
}

void fakegame_lifecycle_fill_backend(ol_lifecycle_backend* backend) {
    if (!backend) return;
    std::memset(backend, 0, sizeof(ol_lifecycle_backend));
    backend->structSize = OL_LIFECYCLE_BACKEND_V1_SIZE;
    backend->getProcessMode = lifecycle_get_process_mode;
    backend->getSession = lifecycle_get_session;
}

}
