/* SPDX-License-Identifier: MIT
 * Fakegame net hook sites.
 * Provides the net backend callbacks for the fakegame test host:
 * a loopback transport that connects, sends and receives 0xd0 envelopes.
 */
#include <openloader/host/backend/net.h>
#include <cstring>
#include <vector>

namespace {

ol_net_receive_fn g_coreReceiver = nullptr;
ol_net_state_fn   g_coreState = nullptr;
void*             g_coreContext = nullptr;
bool              g_connected = false;

struct PendingEnvelope {
    std::vector<uint8_t> data;
};

std::vector<PendingEnvelope> g_pendingToClient;

}

extern "C" {

static int32_t OL_CALL net_set_receiver(ol_net_receive_fn receiver, ol_net_state_fn stateCallback,
                                         void* coreContext, void*) noexcept {
    g_coreReceiver = receiver;
    g_coreState = stateCallback;
    g_coreContext = coreContext;
    return OL_OK;
}

static int32_t OL_CALL net_connect(const char*, uint32_t, uint32_t, void*) noexcept {
    g_connected = true;
    if (g_coreState) g_coreState(2 /* OL_NET_STATE_CONNECTED */, 0, g_coreContext);
    return OL_OK;
}

static int32_t OL_CALL net_send(const void* data, uint32_t size, void*) noexcept {
    if (!g_connected) return OL_ERR_UNAVAILABLE;
    if (data == nullptr && size != 0) return OL_ERR_INVALID_ARG;
    try {
        PendingEnvelope pe;
        pe.data.assign((const uint8_t*)data, (const uint8_t*)data + size);
        g_pendingToClient.push_back(std::move(pe));
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
    return OL_OK;
}

static int32_t OL_CALL net_close(void*) noexcept {
    g_connected = false;
    return OL_OK;
}

void fakegame_net_fill_backend(ol_net_backend* backend) {
    if (!backend) return;
    std::memset(backend, 0, sizeof(ol_net_backend));
    backend->structSize = OL_NET_BACKEND_V1_SIZE;
    backend->setReceiver = net_set_receiver;
    backend->connect = net_connect;
    backend->send = net_send;
    backend->close = net_close;
}

void fakegame_net_deliver_to_core(const void* data, uint32_t size) {
    if (g_coreReceiver) g_coreReceiver(data, size, g_coreContext);
}

void fakegame_net_report_state(uint32_t state, int32_t result) {
    if (g_coreState) g_coreState(state, result, g_coreContext);
}

uint32_t fakegame_net_pending_count(void) {
    return (uint32_t)g_pendingToClient.size();
}

void fakegame_net_clear_pending(void) {
    g_pendingToClient.clear();
}

void fakegame_net_reset(void) {
    g_coreReceiver = nullptr;
    g_coreState = nullptr;
    g_coreContext = nullptr;
    g_connected = false;
    g_pendingToClient.clear();
}

}
