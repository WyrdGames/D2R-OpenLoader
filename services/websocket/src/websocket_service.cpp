/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include <openloader/websocket/websocket_service.h>
#include <openloader/websocket/ws_codec.h>

#include <algorithm>
#include <cstring>

namespace openloader::websocket {

namespace {

constexpr uint32_t kDefaultMaxMessage = 1u << 20;
constexpr uint32_t kMaxMessageCap = 16u << 20;
constexpr uint32_t kDefaultPingMs = 30000;
constexpr uint32_t kDefaultConnectTimeoutMs = 10000;
constexpr uint32_t kMaxSubprotocols = 16;
constexpr uint32_t kMaxHeaders = 32;
constexpr uint32_t kKnownFlags = OL_WS_FLAG_ALLOW_PLAINTEXT | OL_WS_FLAG_NO_AUTO_PING;

WebSocketService* g_service = nullptr;

ol_result OL_CALL ConnectEntry(ol_plugin s, const ol_ws_connect_desc* d, ol_websocket* out) OL_NOEXCEPT_TYPE {
    try {
        return g_service ? g_service->Connect(s, d, out) : OL_ERR_UNSUPPORTED;
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
}
ol_result OL_CALL SendTextEntry(ol_plugin s, ol_websocket w, const char* t, size_t n) OL_NOEXCEPT_TYPE {
    try {
        return g_service ? g_service->SendText(s, w, t, n) : OL_ERR_UNSUPPORTED;
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
}
ol_result OL_CALL SendBinaryEntry(ol_plugin s, ol_websocket w, const void* d, size_t n) OL_NOEXCEPT_TYPE {
    try {
        return g_service ? g_service->SendBinary(s, w, d, n) : OL_ERR_UNSUPPORTED;
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
}
ol_result OL_CALL CloseEntry(ol_plugin s, ol_websocket w, uint32_t c, const char* r) OL_NOEXCEPT_TYPE {
    try {
        return g_service ? g_service->Close(s, w, c, r) : OL_ERR_UNSUPPORTED;
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
}
ol_result OL_CALL GetStatusEntry(ol_plugin s, ol_websocket w, ol_ws_status* o) OL_NOEXCEPT_TYPE {
    try {
        return g_service ? g_service->GetStatus(s, w, o) : OL_ERR_UNSUPPORTED;
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
}

bool IsFinal(uint32_t state) noexcept { return state == OL_WS_CLOSED || state == OL_WS_FAILED; }

bool IsToken(const char* s) noexcept {
    if (s == nullptr || s[0] == '\0') return false;
    size_t n = 0;
    for (const char* p = s; *p; ++p, ++n) {
        const auto u = static_cast<unsigned char>(*p);
        if (u <= 0x20 || u >= 0x7F || std::strchr("()<>@,;:\\\"/[]?={}", *p) != nullptr) return false;
    }
    return n <= 64;
}

} // namespace

WebSocketService::WebSocketService() {
    table_.structSize = OL_WEBSOCKET_API_V1_SIZE;
    table_.version = OL_WEBSOCKET_VERSION;
    table_.connect = ConnectEntry;
    table_.sendText = SendTextEntry;
    table_.sendBinary = SendBinaryEntry;
    table_.close = CloseEntry;
    table_.getStatus = GetStatusEntry;
    g_service = this;
}

WebSocketService::~WebSocketService() {
    if (g_service == this) g_service = nullptr;
}

void WebSocketService::SetConfig(Config config) {
    std::lock_guard lock(mutex_);
    config_ = std::move(config);
}

ol_result WebSocketService::SetBackend(const ol_chat_backend* backend, void* userData) {
    if (backend != nullptr && (backend->structSize < OL_CHAT_BACKEND_V1_SIZE || backend->reserved != 0))
        return OL_ERR_BAD_STRUCT_SIZE;
    std::lock_guard lock(mutex_);
    transport_.backend = backend;
    transport_.userData = userData;
    return OL_OK;
}

WebSocketService::Transport WebSocketService::transport() const {
    std::lock_guard lock(mutex_);
    return transport_;
}

void WebSocketService::Log(const std::string& line) {
    std::function<void(const char*)> log;
    {
        std::lock_guard lock(mutex_);
        log = config_.log;
    }
    if (log) log(line.c_str());
}

void WebSocketService::EmitState(uint64_t handle, uint32_t state, ol_result result) {
    std::function<void(const ol_event*)> emit;
    {
        std::lock_guard lock(mutex_);
        emit = config_.emitEvent;
    }
    if (!emit) return;
    ol_event_websocket ev{};
    ev.header.structSize = sizeof(ev);
    ev.header.eventId = OL_EVENT_WEBSOCKET;
    ev.socket.value = handle;
    ev.state = state;
    ev.result = result;
    emit(&ev.header);
}

size_t WebSocketService::LiveSocketCount() const {
    std::lock_guard lock(mutex_);
    size_t n = 0;
    for (const auto& [h, s] : sockets_)
        if (!s.dead && !IsFinal(s.state)) ++n;
    return n;
}

ol_result WebSocketService::Connect(ol_plugin self, const ol_ws_connect_desc* desc, ol_websocket* outSocket) {
    if (desc == nullptr || outSocket == nullptr) return OL_ERR_INVALID_ARG;
    outSocket->value = 0;
    if (desc->structSize < OL_WS_CONNECT_DESC_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
    /* Read only the v1 fields (api.h rule 1): a newer caller's tail is ignored. */
    ol_ws_connect_desc d{};
    std::memcpy(&d, desc, OL_WS_CONNECT_DESC_V1_SIZE);
    Config config;
    {
        std::lock_guard lock(mutex_);
        config = config_;
    }

    /* DC-1 first: a refused endpoint is refused whatever else is wrong. */
    ResolvedEndpoint endpoint;
    std::string detail;
    const ol_result policy = ResolveEndpoint(self, d, config.endpoints, &endpoint, &detail);
    if (OL_FAILED(policy)) {
        Log(detail);
        return policy;
    }

    if ((d.flags & ~kKnownFlags) != 0 || d.reserved != 0) return OL_ERR_INVALID_ARG;
    if (d.deliverOn != OL_THREAD_ANY && d.deliverOn != OL_THREAD_GAME && d.deliverOn != OL_THREAD_UI)
        return OL_ERR_INVALID_ARG;
    if (d.subprotocolCount > kMaxSubprotocols || d.headerCount > kMaxHeaders) return OL_ERR_LIMIT;
    if (d.subprotocolCount > 0 && d.subprotocols == nullptr) return OL_ERR_INVALID_ARG;
    for (uint32_t i = 0; i < d.subprotocolCount; ++i)
        if (!IsToken(d.subprotocols[i])) return OL_ERR_INVALID_ARG;
    if (d.headerCount > 0 && d.headers == nullptr) return OL_ERR_INVALID_ARG;
    for (uint32_t i = 0; i < d.headerCount; ++i) {
        const ol_ws_header& h = d.headers[i];
        if (h.name == nullptr || h.value == nullptr) return OL_ERR_INVALID_ARG;
        if (!IsValidHeaderName(h.name) || !IsValidHeaderValue(h.value)) return OL_ERR_INVALID_ARG;
        if (!IsAllowedHeaderName(h.name)) {
            Log(std::string("websocket: header '") + h.name + "' may not be set by a plugin");
            return OL_ERR_DENIED;
        }
    }
    if (d.maxMessageBytes > kMaxMessageCap) return OL_ERR_INVALID_ARG;
    const uint32_t maxMessage = d.maxMessageBytes == 0 ? kDefaultMaxMessage : d.maxMessageBytes;

    ConnContext* context = nullptr;
    Transport t;
    uint64_t handle = 0;
    {
        std::lock_guard lock(mutex_);
        t = transport_;
        if (t.present()) {
            uint32_t live = 0;
            for (const auto& [h, s] : sockets_)
                if (s.plugin == self.value && !s.dead && !IsFinal(s.state)) ++live;
            if (live >= config_.maxSocketsPerPlugin) return OL_ERR_LIMIT;
            handle = nextHandle_++;
            Socket s;
            s.handle = handle;
            s.plugin = self.value;
            s.source = endpoint.source;
            s.deliverOn = d.deliverOn;
            s.maxMessageBytes = maxMessage;
            s.secure = endpoint.parsed.secure;
            s.host = endpoint.parsed.host;
            s.onOpen = d.onOpen;
            s.onMessage = d.onMessage;
            s.onClose = d.onClose;
            s.userData = d.userData;
            sockets_.emplace(handle, std::move(s));
            auto c = std::make_unique<ConnContext>();
            c->service = this;
            c->handle = handle;
            c->events.structSize = sizeof(ol_chat_ws_events);
            c->events.coreContext = c.get();
            c->events.opened = OnOpened;
            c->events.message = OnMessage;
            c->events.closed = OnClosed;
            context = c.get();
            contexts_.push_back(std::move(c));
        }
    }
    if (!t.present()) {
        Log("websocket: no transport on this host");
        return OL_ERR_UNSUPPORTED;
    }

    ol_chat_ws_request request{};
    request.structSize = OL_CHAT_WS_REQUEST_V1_SIZE;
    request.flags = d.flags;
    request.url = endpoint.url.c_str();
    request.subprotocols = d.subprotocols;
    request.subprotocolCount = d.subprotocolCount;
    request.headerCount = d.headerCount;
    request.headers = d.headers;
    request.pingIntervalMs = (d.flags & OL_WS_FLAG_NO_AUTO_PING) ? 0 : (d.pingIntervalMs ? d.pingIntervalMs : kDefaultPingMs);
    request.maxMessageBytes = maxMessage;
    request.connectTimeoutMs = d.connectTimeoutMs ? d.connectTimeoutMs : kDefaultConnectTimeoutMs;

    uint64_t connection = 0;
    const int32_t r = t.backend->wsConnect(&request, &context->events, &connection, t.userData);

    std::vector<Delivery> deferred;
    bool unloadedMeanwhile = false;
    {
        std::lock_guard lock(mutex_);
        auto it = sockets_.find(handle);
        if (it == sockets_.end()) {
            unloadedMeanwhile = true;
        } else if (OL_FAILED(r)) {
            it->second.deferred.clear();
            sockets_.erase(it);
            return r;
        } else {
            Socket& s = it->second;
            s.connection = connection;
            s.connectionKnown = true;
            s.inConnect = false;
            deferred.swap(s.deferred);
        }
    }
    if (unloadedMeanwhile) {
        /* The plugin unloaded while wsConnect ran. OnPluginUnload could not
         * close a connection whose id was not known yet, so close it here. */
        if (OL_FAILED(r)) return r;
        if (t.backend->wsClose) t.backend->wsClose(connection, codec::kCloseGoingAway, "plugin unloaded", t.userData);
        Log("websocket: plugin unloaded while connecting; connection closed");
        return OL_ERR_STALE_HANDLE;
    }
    outSocket->value = handle;
    EmitState(handle, OL_WS_CONNECTING, OL_OK);
    for (auto& dl : deferred) HandleTransport(std::move(dl));
    return OL_OK;
}

void OL_CALL WebSocketService::OnOpened(uint64_t, const char* subprotocol, void* ctx) OL_NOEXCEPT_TYPE {
    auto* c = static_cast<ConnContext*>(ctx);
    if (c == nullptr || c->service == nullptr) return;
    try {
        Delivery d;
        d.kind = Delivery::Open;
        d.handle = c->handle;
        d.subprotocol = subprotocol ? subprotocol : "";
        c->service->HandleTransport(std::move(d));
    } catch (...) {
    }
}

void OL_CALL WebSocketService::OnMessage(uint64_t, const void* data, size_t size, int32_t isText,
                                         void* ctx) OL_NOEXCEPT_TYPE {
    auto* c = static_cast<ConnContext*>(ctx);
    if (c == nullptr || c->service == nullptr || (data == nullptr && size != 0)) return;
    try {
        Delivery d;
        d.kind = Delivery::Message;
        d.handle = c->handle;
        d.isText = isText ? 1 : 0;
        const auto* p = static_cast<const uint8_t*>(data);
        if (size) d.data.assign(p, p + size);
        c->service->HandleTransport(std::move(d));
    } catch (...) {
    }
}

void OL_CALL WebSocketService::OnClosed(uint64_t, uint32_t code, const char* reason, int32_t result,
                                        void* ctx) OL_NOEXCEPT_TYPE {
    auto* c = static_cast<ConnContext*>(ctx);
    if (c == nullptr || c->service == nullptr) return;
    try {
        Delivery d;
        d.kind = Delivery::Close;
        d.handle = c->handle;
        d.code = code;
        d.reason = reason ? reason : "";
        d.result = result;
        c->service->HandleTransport(std::move(d));
    } catch (...) {
    }
}

void WebSocketService::HandleTransport(Delivery&& d) {
    const uint64_t handle = d.handle;
    bool secure = false;
    uint64_t connection = 0;
    {
        std::lock_guard lock(mutex_);
        auto it = sockets_.find(handle);
        if (it == sockets_.end() || it->second.dead) return;
        Socket& s = it->second;
        if (s.inConnect) {
            s.deferred.push_back(std::move(d));
            return;
        }
        if (IsFinal(s.state)) return; /* a forced close already told the plugin */
        secure = s.secure;
        connection = s.connection;
        switch (d.kind) {
        case Delivery::Open:
            if (s.state != OL_WS_CONNECTING) return;
            break;
        case Delivery::Message:
            if (s.state != OL_WS_OPEN && s.state != OL_WS_CLOSING) return;
            break;
        case Delivery::Close:
            break;
        }
    }

    if (d.kind == Delivery::Open) {
        int32_t verified = 0;
        if (secure) {
            const Transport t = transport();
            if (t.backend == nullptr || t.backend->wsGetTlsVerified == nullptr ||
                OL_FAILED(t.backend->wsGetTlsVerified(connection, &verified, t.userData)))
                verified = 0;
            if (verified == 0) {
                /* No switch turns verification off: a transport that cannot
                 * prove a verified chain does not get to carry plugin data. */
                ForceClose(handle, codec::kClosePolicy, 1006, "tls certificate not verified", OL_ERR_DENIED);
                return;
            }
        }
        {
            std::lock_guard lock(mutex_);
            auto it = sockets_.find(handle);
            if (it == sockets_.end() || it->second.dead || it->second.state != OL_WS_CONNECTING) return;
            it->second.state = OL_WS_OPEN;
            it->second.opened = true;
            it->second.tlsVerified = secure && verified ? 1u : 0u;
        }
        EmitState(handle, OL_WS_OPEN, OL_OK);
        Route(handle, std::move(d));
        return;
    }

    if (d.kind == Delivery::Message) {
        enum { Ok, TooBig, BadText } verdict = Ok;
        {
            std::lock_guard lock(mutex_);
            auto it = sockets_.find(handle);
            if (it == sockets_.end() || it->second.dead) return;
            if (d.data.size() > it->second.maxMessageBytes) verdict = TooBig;
            else if (d.isText && !codec::IsValidUtf8(reinterpret_cast<const char*>(d.data.data()), d.data.size()))
                verdict = BadText;
            else it->second.bytesReceived += d.data.size();
        }
        if (verdict == TooBig) {
            ForceClose(handle, codec::kCloseTooBig, codec::kCloseTooBig, "message too big", OL_ERR_LIMIT);
            return;
        }
        if (verdict == BadText) {
            ForceClose(handle, codec::kCloseInvalidData, codec::kCloseInvalidData, "invalid utf-8", OL_ERR_INVALID_ARG);
            return;
        }
        Route(handle, std::move(d));
        return;
    }

    uint32_t state = OL_WS_CLOSED;
    {
        std::lock_guard lock(mutex_);
        auto it = sockets_.find(handle);
        if (it == sockets_.end() || it->second.dead || IsFinal(it->second.state)) return;
        Socket& s = it->second;
        if (OL_FAILED(d.result) || (!s.opened && !s.closeRequested)) state = OL_WS_FAILED;
        s.state = state;
    }
    EmitState(handle, state, d.result);
    Route(handle, std::move(d));
}

void WebSocketService::ForceClose(uint64_t handle, uint32_t wireCode, uint32_t reportCode, const char* reason,
                                  ol_result result) {
    uint64_t connection = 0;
    uint32_t state = OL_WS_CLOSED;
    std::string host;
    {
        std::lock_guard lock(mutex_);
        auto it = sockets_.find(handle);
        if (it == sockets_.end() || it->second.dead || IsFinal(it->second.state)) return;
        Socket& s = it->second;
        state = (OL_FAILED(result) && !s.opened) || result == OL_ERR_DENIED ? OL_WS_FAILED : OL_WS_CLOSED;
        s.state = state;
        connection = s.connection;
        host = s.host;
    }
    const Transport t = transport();
    if (t.backend && t.backend->wsClose) t.backend->wsClose(connection, wireCode, reason, t.userData);
    Log(std::string("websocket: closed connection to ") + host + " (" + std::to_string(wireCode) + " " + reason + ")");
    EmitState(handle, state, result);
    Delivery d;
    d.kind = Delivery::Close;
    d.handle = handle;
    d.code = reportCode;
    d.reason = reason;
    d.result = result;
    Route(handle, std::move(d));
}

void WebSocketService::Route(uint64_t handle, Delivery&& d) {
    {
        std::lock_guard lock(mutex_);
        auto it = sockets_.find(handle);
        if (it == sockets_.end() || it->second.dead) return;
        const uint32_t thread = it->second.deliverOn;
        if (thread == OL_THREAD_GAME) {
            gameQueue_.push_back(std::move(d));
            return;
        }
        if (thread == OL_THREAD_UI) {
            uiQueue_.push_back(std::move(d));
            return;
        }
    }
    Deliver(d);
}

void WebSocketService::Deliver(const Delivery& d) {
    ol_ws_open_fn onOpen = nullptr;
    ol_ws_message_fn onMessage = nullptr;
    ol_ws_close_fn onClose = nullptr;
    void* userData = nullptr;
    {
        std::lock_guard lock(mutex_);
        auto it = sockets_.find(d.handle);
        if (it == sockets_.end() || it->second.dead) return;
        Socket& s = it->second;
        onOpen = s.onOpen;
        onMessage = s.onMessage;
        onClose = s.onClose;
        userData = s.userData;
        if (d.kind == Delivery::Close) s.dead = true; /* the last thing a socket says */
    }
    const ol_websocket socket{d.handle};
    switch (d.kind) {
    case Delivery::Open:
        if (onOpen) onOpen(socket, d.subprotocol.c_str(), userData);
        break;
    case Delivery::Message:
        if (onMessage) {
            /* Text gets a NUL after the bytes so a C plugin can print it. */
            std::vector<uint8_t> buf(d.data);
            buf.push_back(0);
            onMessage(socket, buf.data(), d.data.size(), d.isText, userData);
        }
        break;
    case Delivery::Close:
        if (onClose) onClose(socket, d.code, d.reason.c_str(), d.result, userData);
        break;
    }
}

size_t WebSocketService::Pump(uint32_t thread) {
    if (thread != OL_THREAD_GAME && thread != OL_THREAD_UI) return 0;
    size_t budget = 0;
    {
        std::lock_guard lock(mutex_);
        budget = (thread == OL_THREAD_GAME ? gameQueue_ : uiQueue_).size();
    }
    size_t ran = 0;
    for (size_t i = 0; i < budget; ++i) {
        Delivery d;
        {
            std::lock_guard lock(mutex_);
            auto& q = thread == OL_THREAD_GAME ? gameQueue_ : uiQueue_;
            if (q.empty()) break;
            d = std::move(q.front());
            q.pop_front();
        }
        Deliver(d);
        ++ran;
    }
    return ran;
}

void WebSocketService::OnPluginUnload(ol_plugin plugin) {
    std::vector<std::pair<uint64_t, uint64_t>> toClose; /* handle, connection */
    {
        std::lock_guard lock(mutex_);
        for (auto it = sockets_.begin(); it != sockets_.end();) {
            Socket& s = it->second;
            if (s.plugin != plugin.value) {
                ++it;
                continue;
            }
            if (!IsFinal(s.state) && s.connectionKnown) toClose.emplace_back(s.handle, s.connection);
            it = sockets_.erase(it);
        }
        auto gone = [&](const Delivery& d) { return sockets_.find(d.handle) == sockets_.end(); };
        std::erase_if(gameQueue_, gone);
        std::erase_if(uiQueue_, gone);
    }
    const Transport t = transport();
    for (const auto& [handle, connection] : toClose) {
        if (t.backend && t.backend->wsClose) t.backend->wsClose(connection, codec::kCloseGoingAway, "plugin unloaded", t.userData);
        EmitState(handle, OL_WS_CLOSED, OL_OK);
    }
}

void WebSocketService::OnJoinEnded() {
    std::vector<uint64_t> handles;
    {
        std::lock_guard lock(mutex_);
        for (const auto& [h, s] : sockets_)
            if (s.source == OL_WS_ENDPOINT_SERVER && !s.dead && !IsFinal(s.state)) handles.push_back(h);
    }
    std::sort(handles.begin(), handles.end());
    for (uint64_t h : handles) ForceClose(h, codec::kCloseGoingAway, codec::kCloseGoingAway, "join ended", OL_OK);
}

ol_result WebSocketService::SendData(ol_plugin self, ol_websocket socket, const void* data, size_t size,
                                     int32_t isText) {
    if (OL_HANDLE_IS_NULL(socket)) return OL_ERR_INVALID_ARG;
    if (data == nullptr && size != 0) return OL_ERR_INVALID_ARG;
    if (isText && !codec::IsValidUtf8(static_cast<const char*>(data), size)) return OL_ERR_INVALID_ARG;
    uint64_t connection = 0;
    Transport t;
    {
        std::lock_guard lock(mutex_);
        auto it = sockets_.find(socket.value);
        if (it == sockets_.end()) return OL_ERR_STALE_HANDLE;
        Socket& s = it->second;
        if (s.plugin != self.value) return OL_ERR_DENIED;
        if (s.state != OL_WS_OPEN) return OL_ERR_WRONG_PHASE;
        if (size > s.maxMessageBytes) return OL_ERR_LIMIT;
        connection = s.connection;
        t = transport_;
    }
    if (t.backend == nullptr || t.backend->wsSend == nullptr) return OL_ERR_UNSUPPORTED;
    const int32_t r = t.backend->wsSend(connection, data, size, isText, t.userData);
    if (OL_FAILED(r)) return r;
    std::lock_guard lock(mutex_);
    auto it = sockets_.find(socket.value);
    if (it != sockets_.end()) it->second.bytesSent += size;
    return OL_OK;
}

ol_result WebSocketService::SendText(ol_plugin self, ol_websocket socket, const char* text, size_t length) {
    if (text == nullptr) return OL_ERR_INVALID_ARG;
    if (length == OL_TEXT_NUL_TERMINATED) length = std::strlen(text);
    return SendData(self, socket, text, length, 1);
}

ol_result WebSocketService::SendBinary(ol_plugin self, ol_websocket socket, const void* data, size_t size) {
    return SendData(self, socket, data, size, 0);
}

ol_result WebSocketService::Close(ol_plugin self, ol_websocket socket, uint32_t code, const char* reason) {
    if (OL_HANDLE_IS_NULL(socket)) return OL_ERR_INVALID_ARG;
    if (code < 1000 || code > 4999 || !codec::IsSendableCloseCode(code)) return OL_ERR_INVALID_ARG;
    const char* why = reason ? reason : "";
    const size_t whyLen = std::strlen(why);
    if (whyLen > 123 || !codec::IsValidUtf8(why, whyLen)) return OL_ERR_INVALID_ARG;
    uint64_t connection = 0;
    Transport t;
    {
        std::lock_guard lock(mutex_);
        auto it = sockets_.find(socket.value);
        if (it == sockets_.end()) return OL_ERR_STALE_HANDLE;
        Socket& s = it->second;
        if (s.plugin != self.value) return OL_ERR_DENIED;
        if (IsFinal(s.state)) return OL_ERR_WRONG_PHASE;
        if (s.state == OL_WS_CLOSING) return OL_OK;
        s.closeRequested = true;
        s.state = OL_WS_CLOSING;
        connection = s.connection;
        t = transport_;
    }
    EmitState(socket.value, OL_WS_CLOSING, OL_OK);
    if (t.backend && t.backend->wsClose) {
        const int32_t r = t.backend->wsClose(connection, code, why, t.userData);
        if (OL_SUCCEEDED(r)) return OL_OK;
    }
    /* No transport close: finish locally so the plugin still hears onClose. */
    {
        std::lock_guard lock(mutex_);
        auto it = sockets_.find(socket.value);
        if (it == sockets_.end() || it->second.dead || IsFinal(it->second.state)) return OL_OK;
        it->second.state = OL_WS_CLOSED;
    }
    EmitState(socket.value, OL_WS_CLOSED, OL_OK);
    Delivery d;
    d.kind = Delivery::Close;
    d.handle = socket.value;
    d.code = 1006;
    d.reason = why;
    d.result = OL_ERR_UNAVAILABLE;
    Route(socket.value, std::move(d));
    return OL_OK;
}

ol_result WebSocketService::GetStatus(ol_plugin self, ol_websocket socket, ol_ws_status* out) {
    if (out == nullptr || OL_HANDLE_IS_NULL(socket)) return OL_ERR_INVALID_ARG;
    uint32_t callerSize = 0;
    std::memcpy(&callerSize, out, sizeof(callerSize));
    if (callerSize < sizeof(uint32_t)) return OL_ERR_BAD_STRUCT_SIZE;
    ol_ws_status full{};
    {
        std::lock_guard lock(mutex_);
        auto it = sockets_.find(socket.value);
        if (it == sockets_.end()) return OL_ERR_STALE_HANDLE;
        const Socket& s = it->second;
        if (s.plugin != self.value) return OL_ERR_DENIED;
        full.state = s.state;
        full.bytesSent = s.bytesSent;
        full.bytesReceived = s.bytesReceived;
        full.endpointSource = s.source;
        full.tlsVerified = s.tlsVerified;
        const size_t n = std::min(s.host.size(), sizeof(full.host) - 1);
        std::memcpy(full.host, s.host.data(), n);
    }
    const uint32_t n = std::min<uint32_t>(callerSize, sizeof(ol_ws_status));
    full.structSize = n;
    std::memset(out, 0, callerSize); /* api.h rule 1: the callee zero-fills the caller's buffer */
    std::memcpy(out, &full, n);
    return OL_OK;
}

} // namespace openloader::websocket
