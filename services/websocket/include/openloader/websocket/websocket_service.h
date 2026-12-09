/* SPDX-License-Identifier: LGPL-3.0-or-later
 *
 * OL_SERVICE_WEBSOCKET (1301): managed RFC 6455 client connections [NW-04].
 *
 * The service owns plugin sockets: handles, the DC-1 endpoint rule
 * (endpoint_policy.h), limits, the TLS check, delivery threads, events and
 * cleanup on unload or when the join ends. Bytes move through a transport:
 * the host's (ol_chat_backend ws* slots). Without one, connect answers
 * OL_ERR_UNSUPPORTED after the DC-1 rule passed; the core's own client
 * (ws_codec.h framing over system TLS) plugs in the same way.
 *
 * Threads: every table function is ANY. Transport callbacks may arrive on
 * any thread, also inside wsConnect. Plugin callbacks run on deliverOn: ANY
 * runs them inline on the transport's thread, GAME and UI queue them until
 * the core calls Pump(OL_THREAD_GAME / OL_THREAD_UI) on that thread. No lock
 * is held while a plugin callback or a transport slot runs, so callbacks may
 * call back into the table (send, close, getStatus, connect).
 */
#pragma once

#include <openloader/host/backend/chat.h>
#include <openloader/websocket/endpoint_policy.h>

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace openloader::websocket {

class WebSocketService {
public:
    struct Config {
        EndpointSources endpoints;
        /* OL_EVENT_WEBSOCKET to the core's event bus (sequence filled there). */
        std::function<void(const ol_event*)> emitEvent;
        /* One log line per denial or forced close. */
        std::function<void(const char*)> log;
        /* Open (not yet closed) sockets one plugin may hold: OL_ERR_LIMIT past it. */
        uint32_t maxSocketsPerPlugin = 32;
    };

    WebSocketService();
    ~WebSocketService();
    WebSocketService(const WebSocketService&) = delete;
    WebSocketService& operator=(const WebSocketService&) = delete;

    void SetConfig(Config config);
    /* The host's transport (the ws* slots of its chat backend); NULL clears. */
    ol_result SetBackend(const ol_chat_backend* backend, void* userData);

    const ol_websocket_api* Table() const noexcept { return &table_; }

    /* Close every socket of the plugin (1001) and drop its callbacks. */
    void OnPluginUnload(ol_plugin plugin);
    /* Close every SERVER socket (1001, "join ended"); the plugin is told. */
    void OnJoinEnded();
    /* Run queued deliveries for thread (OL_THREAD_GAME or OL_THREAD_UI).
     * Returns how many callbacks ran. */
    size_t Pump(uint32_t thread);

    size_t LiveSocketCount() const;

    ol_result Connect(ol_plugin self, const ol_ws_connect_desc* desc, ol_websocket* outSocket);
    ol_result SendText(ol_plugin self, ol_websocket socket, const char* text, size_t length);
    ol_result SendBinary(ol_plugin self, ol_websocket socket, const void* data, size_t size);
    ol_result Close(ol_plugin self, ol_websocket socket, uint32_t code, const char* reason);
    ol_result GetStatus(ol_plugin self, ol_websocket socket, ol_ws_status* out);

private:
    struct Socket;

    /* Heap-stable per-connection context the transport calls back with. It
     * outlives the socket's use (kept until the service is destroyed), so a
     * late transport callback never touches freed memory. */
    struct ConnContext {
        WebSocketService* service = nullptr;
        uint64_t handle = 0;
        ol_chat_ws_events events{};
    };

    struct Delivery {
        enum Kind : uint8_t { Open, Message, Close } kind = Open;
        uint64_t handle = 0;
        std::string subprotocol;
        std::vector<uint8_t> data;
        int32_t isText = 0;
        uint32_t code = 0;
        std::string reason;
        ol_result result = OL_OK;
    };

    struct Socket {
        uint64_t handle = 0;
        uint64_t plugin = 0;
        uint64_t connection = 0;
        bool connectionKnown = false;
        bool inConnect = true;      /* transport callbacks are deferred until wsConnect returned */
        bool dead = false;          /* unloaded or closed: no more deliveries */
        bool closeRequested = false;
        bool opened = false;
        uint32_t state = OL_WS_CONNECTING;
        uint32_t source = 0;
        uint32_t deliverOn = OL_THREAD_ANY;
        uint32_t maxMessageBytes = 0;
        bool secure = false;
        uint32_t tlsVerified = 0;
        uint64_t bytesSent = 0;
        uint64_t bytesReceived = 0;
        std::string host;
        ol_ws_open_fn onOpen = nullptr;
        ol_ws_message_fn onMessage = nullptr;
        ol_ws_close_fn onClose = nullptr;
        void* userData = nullptr;
        std::vector<Delivery> deferred; /* arrived during wsConnect */
    };

    struct Transport {
        const ol_chat_backend* backend = nullptr;
        void* userData = nullptr;
        bool present() const noexcept { return backend != nullptr && backend->wsConnect != nullptr; }
    };

    static void OL_CALL OnOpened(uint64_t connection, const char* subprotocol, void* ctx) OL_NOEXCEPT_TYPE;
    static void OL_CALL OnMessage(uint64_t connection, const void* data, size_t size, int32_t isText,
                                  void* ctx) OL_NOEXCEPT_TYPE;
    static void OL_CALL OnClosed(uint64_t connection, uint32_t code, const char* reason, int32_t result,
                                 void* ctx) OL_NOEXCEPT_TYPE;

    void HandleTransport(Delivery&& d);
    /* Route one delivery: inline (ANY) or onto the deliverOn queue. Lock not held. */
    void Route(uint64_t handle, Delivery&& d);
    void Deliver(const Delivery& d);
    void ForceClose(uint64_t handle, uint32_t wireCode, uint32_t reportCode, const char* reason, ol_result result);
    void EmitState(uint64_t handle, uint32_t state, ol_result result);
    void Log(const std::string& line);
    Transport transport() const;
    ol_result SendData(ol_plugin self, ol_websocket socket, const void* data, size_t size, int32_t isText);

    mutable std::mutex mutex_;
    Config config_;
    Transport transport_;
    std::unordered_map<uint64_t, Socket> sockets_;
    std::deque<std::unique_ptr<ConnContext>> contexts_;
    std::deque<Delivery> gameQueue_;
    std::deque<Delivery> uiQueue_;
    uint64_t nextHandle_ = 1;
    ol_websocket_api table_{};
};

} // namespace openloader::websocket
