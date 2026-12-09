/* SPDX-License-Identifier: MIT
 *
 * Contract tests: OL_SERVICE_WEBSOCKET (client v1.1 chat.h) [NW-04] and DC-1.
 *
 * The service runs over the fakegame chat site's loopback transport
 * (tests/fakegame/sites/chat). DC-1: endpoints only from the plugin's own
 * config, the joined server's ENDPOINTS record, or loopback; wss:// for
 * every remote; ws:// only for loopback with ALLOW_PLAINTEXT; TLS always
 * verified. Every check is an always-on CHECK (also under -DNDEBUG).
 */
#include <openloader/websocket/endpoint_policy.h>
#include <openloader/websocket/websocket_service.h>
#include <openloader/websocket/ws_codec.h>

#include "chat_site.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using openloader::websocket::WebSocketService;
namespace ws = openloader::websocket;
namespace codec = openloader::websocket::codec;
namespace site = fakegame::chat;

static int g_failures = 0;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            std::fprintf(stderr, "%s(%d): CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                                                \
        }                                                                                \
    } while (0)

namespace {

constexpr ol_plugin kA{1};
constexpr ol_plugin kB{2};

/* What a plugin's callbacks saw. */
struct Seen {
    std::mutex mutex;
    std::vector<std::string> events; /* "open:<sub>", "msg:<t|b>:<data>", "close:<code>:<reason>:<result>" */
    std::vector<uint64_t> sockets;
    bool nulTerminated = true;
    void Add(uint64_t socket, std::string e) {
        std::lock_guard lock(mutex);
        events.push_back(std::move(e));
        sockets.push_back(socket);
    }
    std::vector<std::string> Events() {
        std::lock_guard lock(mutex);
        return events;
    }
};

void OL_CALL OnOpen(ol_websocket s, const char* sub, void* ud) noexcept {
    static_cast<Seen*>(ud)->Add(s.value, std::string("open:") + (sub ? sub : "(null)"));
}
void OL_CALL OnMessage(ol_websocket s, const void* data, size_t size, int32_t isText, void* ud) noexcept {
    auto* seen = static_cast<Seen*>(ud);
    if (isText && static_cast<const char*>(data)[size] != '\0') seen->nulTerminated = false;
    seen->Add(s.value, std::string("msg:") + (isText ? "t:" : "b:") + std::string(static_cast<const char*>(data), size));
}
void OL_CALL OnClose(ol_websocket s, uint32_t code, const char* reason, ol_result result, void* ud) noexcept {
    static_cast<Seen*>(ud)->Add(s.value, "close:" + std::to_string(code) + ":" + (reason ? reason : "") + ":" +
                                             std::to_string(result));
}

struct Fixture {
    WebSocketService svc;
    std::vector<std::string> logs;
    std::vector<ol_event_websocket> events;
    std::mutex eventsMutex;
    std::map<std::pair<uint64_t, std::string>, std::string> config;  /* (plugin, key) -> url */
    std::map<std::string, std::string> announced;                    /* name -> url */
    bool joined = true;

    explicit Fixture(bool transport = true, bool resolvers = true, uint32_t maxSockets = 32) {
        site::Reset();
        WebSocketService::Config c;
        if (resolvers) {
            c.endpoints.userConfig = [this](ol_plugin p, const char* key, std::string* url) -> ol_result {
                auto it = config.find({p.value, key});
                if (it == config.end()) return OL_ERR_NOT_FOUND;
                *url = it->second;
                return OL_OK;
            };
            c.endpoints.serverEndpoint = [this](ol_plugin, const char* name, std::string* url) -> ol_result {
                if (!joined) return OL_ERR_NOT_FOUND;
                auto it = announced.find(name);
                if (it == announced.end()) return OL_ERR_NOT_FOUND;
                *url = it->second;
                return OL_OK;
            };
        }
        c.emitEvent = [this](const ol_event* e) {
            if (e->eventId != OL_EVENT_WEBSOCKET || e->structSize != sizeof(ol_event_websocket)) return;
            std::lock_guard lock(eventsMutex);
            events.push_back(*reinterpret_cast<const ol_event_websocket*>(e));
        };
        c.log = [this](const char* line) {
            std::lock_guard lock(eventsMutex);
            logs.emplace_back(line);
        };
        c.maxSocketsPerPlugin = maxSockets;
        svc.SetConfig(std::move(c));
        CHECK(svc.SetBackend(transport ? site::Backend() : site::BackendWithoutTransport(), nullptr) == OL_OK);
    }
    ~Fixture() { site::Reset(); }
    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;

    const ol_websocket_api* api() const { return svc.Table(); }

    std::vector<uint32_t> States(uint64_t socket) {
        std::lock_guard lock(eventsMutex);
        std::vector<uint32_t> out;
        for (const auto& e : events)
            if (e.socket.value == socket) out.push_back(e.state);
        return out;
    }
    size_t LogCount() {
        std::lock_guard lock(eventsMutex);
        return logs.size();
    }
};

ol_ws_connect_desc Loopback(const char* url, Seen* seen, uint32_t flags = OL_WS_FLAG_ALLOW_PLAINTEXT) {
    ol_ws_connect_desc d{};
    d.structSize = OL_WS_CONNECT_DESC_V1_SIZE;
    d.endpointSource = OL_WS_ENDPOINT_LOOPBACK;
    d.url = url;
    d.flags = flags;
    d.onOpen = OnOpen;
    d.onMessage = OnMessage;
    d.onClose = OnClose;
    d.userData = seen;
    return d;
}

ol_ws_connect_desc UserConfig(const char* key, Seen* seen) {
    ol_ws_connect_desc d = Loopback(nullptr, seen, 0);
    d.endpointSource = OL_WS_ENDPOINT_USER_CONFIG;
    d.configKey = key;
    return d;
}

ol_ws_connect_desc Server(const char* name, Seen* seen) {
    ol_ws_connect_desc d = Loopback(nullptr, seen, 0);
    d.endpointSource = OL_WS_ENDPOINT_SERVER;
    d.endpointName = name;
    return d;
}

uint64_t LastConnection() {
    auto r = site::WsRequests();
    return r.empty() ? 0 : r.back().connection;
}

ol_ws_status Status(Fixture& f, ol_plugin p, ol_websocket s, ol_result* result = nullptr) {
    ol_ws_status st{};
    st.structSize = sizeof(st);
    const ol_result r = f.api()->getStatus(p, s, &st);
    if (result) *result = r;
    return st;
}

/* ---- Table, defaults ------------------------------------------------------- */

void test_table_layout() {
    Fixture f;
    const ol_websocket_api* t = f.api();
    CHECK(t->structSize == OL_WEBSOCKET_API_V1_SIZE);
    CHECK(t->version == OL_WEBSOCKET_VERSION);
    CHECK(t->connect && t->sendText && t->sendBinary && t->close && t->getStatus);
    CHECK(OL_STRUCT_HAS_FIELD(t, ol_websocket_api, getStatus));
}

void test_request_defaults() {
    Fixture f;
    Seen seen;
    ol_websocket s{};
    auto d = Loopback("ws://127.0.0.1:9000/feed?x=1", &seen);
    CHECK(f.api()->connect(kA, &d, &s) == OL_OK);
    CHECK(s.value != 0);
    auto req = site::WsRequests();
    CHECK(req.size() == 1);
    if (req.size() == 1) {
        CHECK(req[0].url == "ws://127.0.0.1:9000/feed?x=1");
        CHECK(req[0].flags == OL_WS_FLAG_ALLOW_PLAINTEXT);
        CHECK(req[0].pingIntervalMs == 30000);
        CHECK(req[0].maxMessageBytes == (1u << 20));
        CHECK(req[0].connectTimeoutMs == 10000);
    }
    auto d2 = Loopback("ws://127.0.0.1:9000/", &seen, OL_WS_FLAG_ALLOW_PLAINTEXT | OL_WS_FLAG_NO_AUTO_PING);
    d2.maxMessageBytes = 4096;
    d2.connectTimeoutMs = 50;
    CHECK(f.api()->connect(kA, &d2, &s) == OL_OK);
    req = site::WsRequests();
    CHECK(req.size() == 2 && req[1].pingIntervalMs == 0 && req[1].maxMessageBytes == 4096 &&
          req[1].connectTimeoutMs == 50);
}

/* ---- DC-1 ------------------------------------------------------------------ */

void test_dc1_loopback_allowed() {
    Fixture f;
    Seen seen;
    ol_websocket s{};
    const char* ok[] = {"ws://127.0.0.1:1/", "ws://127.255.10.3:65535", "WS://127.0.0.1/x",
                        "ws://[::1]:8080/", "ws://[0:0:0:0:0:0:0:1]/", "wss://127.0.0.1/", "wss://[::1]/"};
    for (const char* url : ok) {
        auto d = Loopback(url, &seen);
        CHECK(f.api()->connect(kA, &d, &s) == OL_OK);
    }
    /* wss:// loopback does not need the plaintext flag. */
    auto d = Loopback("wss://127.0.0.1:443/", &seen, 0);
    CHECK(f.api()->connect(kA, &d, &s) == OL_OK);
    CHECK(site::WsRequests().size() == 8);
}

void test_dc1_loopback_denied() {
    Fixture f;
    Seen seen;
    ol_websocket s{};
    const char* denied[] = {
        "ws://localhost:9000/",       /* names are never loopback */
        "ws://10.0.0.1/",            /* remote */
        "ws://192.168.1.10:80/",     /* LAN is remote */
        "ws://0127.0.0.1/",          /* octal spelling */
        "ws://127.1/",               /* short form */
        "ws://127.0.0.1.evil.com/",  /* a name */
        "ws://[::2]/",
        "ws://[::ffff:127.0.0.1]/",  /* mapped address */
        "ws://[::1%25eth0]/",        /* zone id */
        "http://127.0.0.1/",         /* not a WebSocket URL */
        "ws://user:pw@127.0.0.1/",   /* userinfo */
        "ws://127.0.0.1/#frag",      /* fragment */
        "ws://127.0.0.1:0/",
        "ws://127.0.0.1:99999/",
        "ws://127.0.0.1 /",
        "ws://127.0.0.1./",          /* trailing dot: a resolver would treat it as a name */
        "WS://127.0.0.1../",
        "ws://.127.0.0.1/",
    };
    for (const char* url : denied) {
        const size_t logs = f.LogCount();
        auto d = Loopback(url, &seen);
        s.value = 77;
        CHECK(f.api()->connect(kA, &d, &s) == OL_ERR_DENIED);
        CHECK(s.value == 0);
        CHECK(f.LogCount() == logs + 1); /* exactly one log line per denial */
    }
    /* ws:// without the plaintext flag. */
    auto d = Loopback("ws://127.0.0.1:9000/", &seen, 0);
    CHECK(f.api()->connect(kA, &d, &s) == OL_ERR_DENIED);
    /* LOOPBACK takes only url. */
    d = Loopback("ws://127.0.0.1:9000/", &seen);
    d.configKey = "chat.ws";
    CHECK(f.api()->connect(kA, &d, &s) == OL_ERR_DENIED);
    d = Loopback("ws://127.0.0.1:9000/", &seen);
    d.endpointName = "lobby";
    CHECK(f.api()->connect(kA, &d, &s) == OL_ERR_DENIED);
    d = Loopback(nullptr, &seen);
    CHECK(f.api()->connect(kA, &d, &s) == OL_ERR_INVALID_ARG);
    CHECK(site::WsRequests().empty()); /* the transport was never asked */
}

void test_dc1_arbitrary_url_denied() {
    Fixture f;
    f.config[{kA.value, "chat.ws"}] = "wss://chat.example.org/socket";
    f.announced["lobby"] = "wss://srv.example.net/lobby";
    Seen seen;
    ol_websocket s{};
    /* A free URL rides along with a remote source: refused, not ignored. */
    auto d = UserConfig("chat.ws", &seen);
    d.url = "wss://attacker.example.com/";
    CHECK(f.api()->connect(kA, &d, &s) == OL_ERR_DENIED);
    d = Server("lobby", &seen);
    d.url = "wss://attacker.example.com/";
    CHECK(f.api()->connect(kA, &d, &s) == OL_ERR_DENIED);
    d = UserConfig("chat.ws", &seen);
    d.endpointName = "lobby";
    CHECK(f.api()->connect(kA, &d, &s) == OL_ERR_DENIED);
    /* No source at all, or one that does not exist. */
    for (uint32_t source : {0u, 4u, 99u, 0xFFFFFFFFu}) {
        auto x = Loopback("wss://attacker.example.com/", &seen, 0);
        x.endpointSource = source;
        CHECK(f.api()->connect(kA, &x, &s) == OL_ERR_DENIED);
    }
    /* A remote URL handed as LOOPBACK. */
    auto lb = Loopback("wss://attacker.example.com/", &seen, 0);
    CHECK(f.api()->connect(kA, &lb, &s) == OL_ERR_DENIED);
    CHECK(site::WsRequests().empty());
}

void test_dc1_user_config() {
    Fixture f;
    f.config[{kA.value, "chat.ws"}] = "wss://Chat.Example.org:8443/socket";
    f.config[{kA.value, "plain.ws"}] = "ws://chat.example.org/socket";
    f.config[{kA.value, "creds.ws"}] = "wss://u:p@chat.example.org/";
    f.config[{kA.value, "local.ws"}] = "ws://127.0.0.1:9000/";
    f.config[{kB.value, "b.ws"}] = "wss://b.example.org/";
    Seen seen;
    ol_websocket s{};
    auto d = UserConfig("chat.ws", &seen);
    CHECK(f.api()->connect(kA, &d, &s) == OL_OK);
    /* The transport gets the canonical URL, not the configured spelling. */
    CHECK(LastConnection() != 0 && site::WsRequests().back().url == "wss://chat.example.org:8443/socket");
    ol_result r = OL_OK;
    auto st = Status(f, kA, s, &r);
    CHECK(r == OL_OK && st.endpointSource == OL_WS_ENDPOINT_USER_CONFIG);
    CHECK(std::strcmp(st.host, "chat.example.org") == 0);
    /* Remote must be wss://; the plaintext flag is LOOPBACK only. */
    d = UserConfig("plain.ws", &seen);
    CHECK(f.api()->connect(kA, &d, &s) == OL_ERR_DENIED);
    d = UserConfig("local.ws", &seen);
    d.flags = OL_WS_FLAG_ALLOW_PLAINTEXT;
    CHECK(f.api()->connect(kA, &d, &s) == OL_ERR_DENIED);
    d = UserConfig("chat.ws", &seen);
    d.flags = OL_WS_FLAG_ALLOW_PLAINTEXT;
    CHECK(f.api()->connect(kA, &d, &s) == OL_ERR_DENIED);
    d = UserConfig("creds.ws", &seen);
    CHECK(f.api()->connect(kA, &d, &s) == OL_ERR_DENIED);
    /* Absent key; another plugin's table is not ours. */
    d = UserConfig("missing.ws", &seen);
    CHECK(f.api()->connect(kA, &d, &s) == OL_ERR_NOT_FOUND);
    d = UserConfig("b.ws", &seen);
    CHECK(f.api()->connect(kA, &d, &s) == OL_ERR_NOT_FOUND);
    d = UserConfig("", &seen);
    CHECK(f.api()->connect(kA, &d, &s) == OL_ERR_INVALID_ARG);
    CHECK(site::WsRequests().size() == 1);
}

void test_dc1_server_endpoint_and_join_end() {
    Fixture f;
    f.announced["lobby"] = "wss://srv.example.net:8443/lobby";
    f.announced["plain"] = "ws://srv.example.net/plain";
    Seen srv, loop;
    ol_websocket a{}, l{};
    auto d = Server("lobby", &srv);
    CHECK(f.api()->connect(kA, &d, &a) == OL_OK);
    CHECK(site::WsRequests().back().url == "wss://srv.example.net:8443/lobby");
    const uint64_t srvConn = LastConnection();
    auto ld = Loopback("ws://127.0.0.1:9000/", &loop);
    CHECK(f.api()->connect(kA, &ld, &l) == OL_OK);
    ol_websocket tmp{};
    d = Server("plain", &srv);
    CHECK(f.api()->connect(kA, &d, &tmp) == OL_ERR_DENIED);
    d = Server("lobby", &srv);
    d.flags = OL_WS_FLAG_ALLOW_PLAINTEXT;
    CHECK(f.api()->connect(kA, &d, &tmp) == OL_ERR_DENIED);
    d = Server("unknown", &srv);
    CHECK(f.api()->connect(kA, &d, &tmp) == OL_ERR_NOT_FOUND);
    d = Server(nullptr, &srv);
    CHECK(f.api()->connect(kA, &d, &tmp) == OL_ERR_INVALID_ARG);

    site::WsOpen(srvConn, "proto");
    /* The join ends: SERVER sockets close, loopback ones stay. */
    f.joined = false;
    f.svc.OnJoinEnded();
    auto closed = site::WsClosedByCore();
    CHECK(closed.size() == 1 && closed[0] == srvConn);
    CHECK(site::WsLastCloseCode() == 1001);
    auto ev = srv.Events();
    CHECK(ev.size() == 2 && ev[1] == "close:1001:join ended:0");
    CHECK(Status(f, kA, a).state == OL_WS_CLOSED);
    CHECK(Status(f, kA, l).state == OL_WS_CONNECTING);
    d = Server("lobby", &srv);
    CHECK(f.api()->connect(kA, &d, &tmp) == OL_ERR_NOT_FOUND);
    /* The transport's later ack does not reach the plugin a second time. */
    site::WsPump();
    CHECK(srv.Events().size() == 2);
}

void test_dc1_no_default_endpoints() {
    Fixture f(true, false);
    Seen seen;
    ol_websocket s{};
    auto d = UserConfig("chat.ws", &seen);
    CHECK(f.api()->connect(kA, &d, &s) == OL_ERR_DENIED);
    d = Server("lobby", &seen);
    CHECK(f.api()->connect(kA, &d, &s) == OL_ERR_DENIED);
    CHECK(site::WsRequests().empty());
    /* A config that is not wired never invents a URL: an empty Config. */
    WebSocketService::Config empty;
    CHECK(!empty.endpoints.userConfig && !empty.endpoints.serverEndpoint);
}

/* ---- TLS ------------------------------------------------------------------- */

void test_tls_always_verified() {
    {
        Fixture f;
        site::WsKnobs k;
        k.tlsVerified = false;
        site::SetWsKnobs(k);
        Seen seen;
        ol_websocket s{};
        auto d = Loopback("wss://127.0.0.1:8443/", &seen, 0);
        CHECK(f.api()->connect(kA, &d, &s) == OL_OK);
        site::WsOpen(LastConnection(), "");
        auto ev = seen.Events();
        CHECK(ev.size() == 1 && ev[0] == "close:1006:tls certificate not verified:" + std::to_string(OL_ERR_DENIED));
        CHECK(Status(f, kA, s).state == OL_WS_FAILED);
        CHECK(site::WsLastCloseCode() == 1008);
        CHECK(f.api()->sendText(kA, s, "x", 1) == OL_ERR_WRONG_PHASE);
    }
    {
        /* A transport without the TLS report never carries plugin data over wss://. */
        Fixture f;
        site::WsKnobs k;
        k.tlsSlot = false;
        site::SetWsKnobs(k);
        Seen seen;
        ol_websocket s{};
        f.announced["lobby"] = "wss://srv.example.net/";
        auto d = Server("lobby", &seen);
        CHECK(f.api()->connect(kA, &d, &s) == OL_OK);
        site::WsOpen(LastConnection(), "");
        CHECK(Status(f, kA, s).state == OL_WS_FAILED);
        CHECK(seen.Events().size() == 1);
    }
    {
        Fixture f;
        Seen seen;
        ol_websocket s{}, p{};
        auto d = Loopback("wss://127.0.0.1:8443/", &seen, 0);
        CHECK(f.api()->connect(kA, &d, &s) == OL_OK);
        site::WsOpen(LastConnection(), "");
        auto st = Status(f, kA, s);
        CHECK(st.state == OL_WS_OPEN && st.tlsVerified == 1);
        auto pd = Loopback("ws://127.0.0.1:9000/", &seen);
        CHECK(f.api()->connect(kA, &pd, &p) == OL_OK);
        site::WsOpen(LastConnection(), "");
        CHECK(Status(f, kA, p).tlsVerified == 0);
        /* There is no flag to turn verification off: unknown bits are refused. */
        auto bad = Loopback("wss://127.0.0.1:8443/", &seen, 0x4);
        CHECK(f.api()->connect(kA, &bad, &p) == OL_ERR_INVALID_ARG);
        bad = Loopback("wss://127.0.0.1:8443/", &seen, 0x80000000u);
        CHECK(f.api()->connect(kA, &bad, &p) == OL_ERR_INVALID_ARG);
    }
}

/* ---- Headers and subprotocols ---------------------------------------------- */

void test_headers_and_subprotocols() {
    Fixture f;
    Seen seen;
    ol_websocket s{};
    /* An allowlist: anything but X-*, Authorization and Accept-Language is refused. */
    for (const char* name : {"Host", "upgrade", "Connection", "Sec-WebSocket-Key", "sec-websocket-protocol", "Origin",
                             "Proxy-Authorization", "X-Forwarded-For", "Content-Length", "Accept", "X-"}) {
        ol_ws_header h{name, "v"};
        auto d = Loopback("ws://127.0.0.1:9000/", &seen);
        d.headers = &h;
        d.headerCount = 1;
        CHECK(f.api()->connect(kA, &d, &s) == OL_ERR_DENIED);
    }
    ol_ws_header crlf{"X-Plugin", "a\r\nHost: evil"};
    auto d = Loopback("ws://127.0.0.1:9000/", &seen);
    d.headers = &crlf;
    d.headerCount = 1;
    CHECK(f.api()->connect(kA, &d, &s) == OL_ERR_INVALID_ARG);
    ol_ws_header badName{"X Plugin", "v"};
    d.headers = &badName;
    CHECK(f.api()->connect(kA, &d, &s) == OL_ERR_INVALID_ARG);
    d.headers = nullptr;
    CHECK(f.api()->connect(kA, &d, &s) == OL_ERR_INVALID_ARG);
    ol_ws_header good[2] = {{"X-Plugin", "chat"}, {"Authorization", "Bearer user-token"}};
    d.headers = good;
    d.headerCount = 2;
    const char* subs[] = {"chat.v1", "chat.v2"};
    d.subprotocols = subs;
    d.subprotocolCount = 2;
    CHECK(f.api()->connect(kA, &d, &s) == OL_OK);
    CHECK(site::WsRequests().size() == 1 && site::WsRequests()[0].headerCount == 2);
    const char* badSub[] = {"chat v1"};
    d.subprotocols = badSub;
    d.subprotocolCount = 1;
    d.headerCount = 0;
    CHECK(f.api()->connect(kA, &d, &s) == OL_ERR_INVALID_ARG);
    d.subprotocols = nullptr;
    CHECK(f.api()->connect(kA, &d, &s) == OL_ERR_INVALID_ARG);
    /* DC-1 is checked first: a denied endpoint is DENIED whatever else is wrong. */
    auto both = Loopback("wss://attacker.example.com/", &seen, 0x4);
    both.headers = &crlf;
    both.headerCount = 1;
    CHECK(f.api()->connect(kA, &both, &s) == OL_ERR_DENIED);
}

/* ---- Lifecycle ------------------------------------------------------------- */

void test_lifecycle_and_messages() {
    Fixture f;
    Seen seen;
    ol_websocket s{};
    auto d = Loopback("ws://127.0.0.1:9000/", &seen);
    CHECK(f.api()->connect(kA, &d, &s) == OL_OK);
    const uint64_t conn = LastConnection();
    CHECK(Status(f, kA, s).state == OL_WS_CONNECTING);
    CHECK(f.api()->sendText(kA, s, "early", OL_TEXT_NUL_TERMINATED) == OL_ERR_WRONG_PHASE);
    site::WsOpen(conn, "chat.v1");
    CHECK(Status(f, kA, s).state == OL_WS_OPEN);
    CHECK(f.api()->sendText(kA, s, "hello", OL_TEXT_NUL_TERMINATED) == OL_OK);
    const uint8_t bin[3] = {0x00, 0xFF, 0x10};
    CHECK(f.api()->sendBinary(kA, s, bin, 3) == OL_OK);
    CHECK(site::WsPump() == 2);
    auto ev = seen.Events();
    CHECK(ev.size() == 3);
    if (ev.size() == 3) {
        CHECK(ev[0] == "open:chat.v1");
        CHECK(ev[1] == "msg:t:hello");
        CHECK(ev[2] == std::string("msg:b:") + std::string(reinterpret_cast<const char*>(bin), 3));
    }
    CHECK(seen.nulTerminated);
    auto st = Status(f, kA, s);
    CHECK(st.bytesSent == 8 && st.bytesReceived == 8 && st.endpointSource == OL_WS_ENDPOINT_LOOPBACK);
    CHECK(std::strcmp(st.host, "127.0.0.1") == 0);

    CHECK(f.api()->close(kA, s, 1000, "bye") == OL_OK);
    CHECK(Status(f, kA, s).state == OL_WS_CLOSING);
    CHECK(f.api()->close(kA, s, 1000, "again") == OL_OK); /* already closing */
    CHECK(f.api()->sendText(kA, s, "late", 4) == OL_ERR_WRONG_PHASE);
    site::WsPump();
    ev = seen.Events();
    CHECK(!ev.empty() && ev.back() == "close:1000:bye:0");
    CHECK(Status(f, kA, s).state == OL_WS_CLOSED);
    CHECK(f.api()->close(kA, s, 1000, "x") == OL_ERR_WRONG_PHASE);
    CHECK((f.States(s.value) == std::vector<uint32_t>{OL_WS_CONNECTING, OL_WS_OPEN, OL_WS_CLOSING, OL_WS_CLOSED}));
    /* Nothing reaches the plugin after its close. */
    site::WsServerMessage(conn, "ghost", 5, 1);
    CHECK(seen.Events().size() == ev.size());
}

void test_transport_gets_canonical_url() {
    Fixture f;
    Seen seen;
    ol_websocket s{};
    const std::pair<const char*, const char*> cases[] = {
        {"WS://127.0.0.1:0080/x", "ws://127.0.0.1/x"},
        {"ws://[0:0:0:0:0:0:0:1]:09000", "ws://[::1]:9000/"},
        {"wss://127.0.0.1:443?q=1", "wss://127.0.0.1/?q=1"},
        {"wSs://127.0.0.2:8443/A/b", "wss://127.0.0.2:8443/A/b"},
    };
    for (const auto& [given, sent] : cases) {
        auto d = Loopback(given, &seen);
        CHECK(f.api()->connect(kA, &d, &s) == OL_OK);
        CHECK(!site::WsRequests().empty() && site::WsRequests().back().url == sent);
    }
}

struct UnloadDuringConnect {
    Fixture* f = nullptr;
    int calls = 0;
};

void UnloadInsideConnect(void* ctx) {
    auto* u = static_cast<UnloadDuringConnect*>(ctx);
    ++u->calls;
    u->f->svc.OnPluginUnload(kA);
}

void test_unload_during_connect_closes() {
    Fixture f;
    UnloadDuringConnect u;
    u.f = &f;
    site::WsKnobs k;
    k.openInsideConnect = true; /* the open arrives for a socket that is already gone */
    k.duringConnect = UnloadInsideConnect;
    k.duringConnectContext = &u;
    site::SetWsKnobs(k);
    Seen seen;
    ol_websocket s{};
    s.value = 9;
    auto d = Loopback("ws://127.0.0.1:9000/", &seen);
    CHECK(f.api()->connect(kA, &d, &s) == OL_ERR_STALE_HANDLE);
    CHECK(u.calls == 1);
    CHECK(s.value == 0);
    const uint64_t conn = LastConnection();
    auto closed = site::WsClosedByCore();
    CHECK(conn != 0 && closed.size() == 1 && closed[0] == conn);
    CHECK(site::WsLastCloseCode() == 1001);
    CHECK(f.svc.LiveSocketCount() == 0);
    site::WsPump();
    CHECK(seen.Events().empty()); /* nothing reaches the unloaded plugin */
}

void test_failures_before_open() {
    Fixture f;
    Seen seen;
    ol_websocket s{};
    auto d = Loopback("ws://127.0.0.1:9000/", &seen);
    CHECK(f.api()->connect(kA, &d, &s) == OL_OK);
    site::WsServerClose(LastConnection(), 1006, "refused", OL_ERR_UNAVAILABLE);
    auto ev = seen.Events();
    CHECK(ev.size() == 1 && ev[0] == "close:1006:refused:" + std::to_string(OL_ERR_UNAVAILABLE));
    CHECK(Status(f, kA, s).state == OL_WS_FAILED);
    /* A transport that refuses at once: the error is the connect result. */
    site::WsKnobs k;
    k.connectResult = OL_ERR_UNAVAILABLE;
    site::SetWsKnobs(k);
    ol_websocket s2{};
    s2.value = 5;
    CHECK(f.api()->connect(kA, &d, &s2) == OL_ERR_UNAVAILABLE);
    CHECK(s2.value == 0);
    CHECK(f.svc.LiveSocketCount() == 0);
}

void test_no_transport() {
    Fixture f(false);
    Seen seen;
    ol_websocket s{};
    auto d = Loopback("ws://127.0.0.1:9000/", &seen);
    CHECK(f.api()->connect(kA, &d, &s) == OL_ERR_UNSUPPORTED);
    auto bad = Loopback("ws://8.8.8.8/", &seen);
    CHECK(f.api()->connect(kA, &bad, &s) == OL_ERR_DENIED); /* DC-1 still answers first */
}

/* ---- Limits ---------------------------------------------------------------- */

void test_limits() {
    Fixture f(true, true, 2);
    Seen seen;
    ol_websocket s{}, t{}, u{};
    auto d = Loopback("ws://127.0.0.1:9000/", &seen);
    d.maxMessageBytes = (16u << 20) + 1;
    CHECK(f.api()->connect(kA, &d, &s) == OL_ERR_INVALID_ARG);
    d.maxMessageBytes = 8;
    CHECK(f.api()->connect(kA, &d, &s) == OL_OK);
    site::WsOpen(LastConnection(), "");
    CHECK(f.api()->sendText(kA, s, "123456789", 9) == OL_ERR_LIMIT);
    CHECK(f.api()->sendText(kA, s, "\xFF\xFE", 2) == OL_ERR_INVALID_ARG);
    CHECK(f.api()->sendText(kA, s, nullptr, 0) == OL_ERR_INVALID_ARG);
    CHECK(f.api()->sendBinary(kA, s, nullptr, 3) == OL_ERR_INVALID_ARG);
    for (uint32_t code : {0u, 999u, 1004u, 1005u, 1006u, 1015u, 2000u, 5000u})
        CHECK(f.api()->close(kA, s, code, "x") == OL_ERR_INVALID_ARG);
    std::string longReason(124, 'r');
    CHECK(f.api()->close(kA, s, 1000, longReason.c_str()) == OL_ERR_INVALID_ARG);
    CHECK(f.api()->close(kA, s, 1000, "\xC3") == OL_ERR_INVALID_ARG);

    /* Per-plugin socket cap; closed sockets do not count. */
    auto d2 = Loopback("ws://127.0.0.1:9001/", &seen);
    CHECK(f.api()->connect(kA, &d2, &t) == OL_OK);
    CHECK(f.api()->connect(kA, &d2, &u) == OL_ERR_LIMIT);
    CHECK(f.api()->connect(kB, &d2, &u) == OL_OK);

    /* An incoming message past maxMessageBytes closes with 1009. */
    const uint64_t conn = site::WsRequests()[0].connection;
    site::WsServerMessage(conn, "0123456789", 10, 0);
    auto ev = seen.Events();
    CHECK(!ev.empty() && ev.back() == "close:1009:message too big:" + std::to_string(OL_ERR_LIMIT));
    CHECK(site::WsLastCloseCode() == 1009);
    CHECK(f.api()->connect(kA, &d2, &u) == OL_OK);
}

void test_invalid_utf8_from_peer() {
    Fixture f;
    Seen seen;
    ol_websocket s{};
    auto d = Loopback("ws://127.0.0.1:9000/", &seen);
    CHECK(f.api()->connect(kA, &d, &s) == OL_OK);
    site::WsOpen(LastConnection(), "");
    site::WsServerMessage(LastConnection(), "\xED\xA0\x80", 3, 1); /* a surrogate */
    auto ev = seen.Events();
    CHECK(ev.size() == 2 && ev[1] == "close:1007:invalid utf-8:" + std::to_string(OL_ERR_INVALID_ARG));
    CHECK(site::WsLastCloseCode() == 1007);
    /* The same bytes as binary are fine on a fresh socket. */
    Seen seen2;
    auto d2 = Loopback("ws://127.0.0.1:9000/", &seen2);
    CHECK(f.api()->connect(kA, &d2, &s) == OL_OK);
    site::WsOpen(LastConnection(), "");
    site::WsServerMessage(LastConnection(), "\xED\xA0\x80", 3, 0);
    CHECK(seen2.Events().size() == 2);
}

/* ---- structSize ------------------------------------------------------------ */

void test_struct_size() {
    Fixture f;
    Seen seen;
    ol_websocket s{};
    auto d = Loopback("ws://127.0.0.1:9000/", &seen);
    d.structSize = OL_WS_CONNECT_DESC_V1_SIZE - 1;
    CHECK(f.api()->connect(kA, &d, &s) == OL_ERR_BAD_STRUCT_SIZE);
    d.structSize = 0;
    CHECK(f.api()->connect(kA, &d, &s) == OL_ERR_BAD_STRUCT_SIZE);
    CHECK(f.api()->connect(kA, nullptr, &s) == OL_ERR_INVALID_ARG);
    d.structSize = OL_WS_CONNECT_DESC_V1_SIZE;
    CHECK(f.api()->connect(kA, &d, nullptr) == OL_ERR_INVALID_ARG);
    /* A newer caller's bigger desc: the tail is ignored. */
    struct {
        ol_ws_connect_desc d;
        uint64_t future[2];
    } big{};
    big.d = Loopback("ws://127.0.0.1:9000/", &seen);
    big.d.structSize = sizeof(big);
    big.future[0] = big.future[1] = ~0ull;
    CHECK(f.api()->connect(kA, &big.d, &s) == OL_OK);
    ol_websocket tmp{};
    d.reserved = 1;
    CHECK(f.api()->connect(kA, &d, &tmp) == OL_ERR_INVALID_ARG);
    d.reserved = 0;
    d.deliverOn = 9;
    CHECK(f.api()->connect(kA, &d, &tmp) == OL_ERR_INVALID_ARG);

    /* getStatus into an older, smaller struct writes only what fits. */
    struct {
        ol_ws_status st;
        uint32_t guard;
    } small{};
    std::memset(&small, 0xAB, sizeof(small));
    small.st.structSize = 8;
    CHECK(f.api()->getStatus(kA, s, &small.st) == OL_OK);
    CHECK(small.st.structSize == 8 && small.st.state == OL_WS_CONNECTING);
    uint8_t after[8];
    std::memcpy(after, reinterpret_cast<uint8_t*>(&small.st) + 8, sizeof(after));
    CHECK(std::all_of(after, after + 8, [](uint8_t b) { return b == 0xAB; }));
    CHECK(small.guard == 0xABABABABu);
    ol_ws_status zero{};
    CHECK(f.api()->getStatus(kA, s, &zero) == OL_ERR_BAD_STRUCT_SIZE);
    CHECK(f.api()->getStatus(kA, s, nullptr) == OL_ERR_INVALID_ARG);
    auto full = Status(f, kA, s);
    CHECK(full.structSize == sizeof(ol_ws_status));
    /* A newer caller's bigger struct: the whole buffer is zero-filled. */
    struct {
        ol_ws_status st;
        uint8_t future[16];
    } bigOut{};
    std::memset(&bigOut, 0xCD, sizeof(bigOut));
    bigOut.st.structSize = sizeof(bigOut);
    CHECK(f.api()->getStatus(kA, s, &bigOut.st) == OL_OK);
    CHECK(bigOut.st.structSize == sizeof(ol_ws_status));
    CHECK(std::all_of(bigOut.future, bigOut.future + 16, [](uint8_t b) { return b == 0; }));

    /* A host transport table that is too small is refused. */
    ol_chat_backend b = *site::Backend();
    b.structSize = 16;
    CHECK(f.svc.SetBackend(&b, nullptr) == OL_ERR_BAD_STRUCT_SIZE);
}

/* ---- Threads and re-entrancy ----------------------------------------------- */

void test_deliver_on_threads() {
    Fixture f;
    Seen ui, game;
    ol_websocket su{}, sg{};
    auto du = Loopback("ws://127.0.0.1:9000/", &ui);
    du.deliverOn = OL_THREAD_UI;
    auto dg = Loopback("ws://127.0.0.1:9001/", &game);
    dg.deliverOn = OL_THREAD_GAME;
    CHECK(f.api()->connect(kA, &du, &su) == OL_OK);
    const uint64_t cu = LastConnection();
    CHECK(f.api()->connect(kA, &dg, &sg) == OL_OK);
    const uint64_t cg = LastConnection();
    site::WsOpen(cu, "");
    site::WsOpen(cg, "");
    site::WsServerMessage(cu, "u", 1, 1);
    site::WsServerMessage(cg, "g", 1, 1);
    CHECK(ui.Events().empty() && game.Events().empty());
    CHECK(f.svc.Pump(OL_THREAD_UI) == 2);
    CHECK((ui.Events() == std::vector<std::string>{"open:", "msg:t:u"}));
    CHECK(game.Events().empty());
    CHECK(f.svc.Pump(OL_THREAD_GAME) == 2);
    CHECK((game.Events() == std::vector<std::string>{"open:", "msg:t:g"}));
    CHECK(f.svc.Pump(OL_THREAD_ANY) == 0);
    /* Unloading drops what was still queued. */
    site::WsServerMessage(cu, "lost", 4, 1);
    f.svc.OnPluginUnload(kA);
    CHECK(f.svc.Pump(OL_THREAD_UI) == 0);
    CHECK(ui.Events().size() == 2);
}

struct ReentrantState {
    Fixture* f = nullptr;
    Seen seen;
    ol_websocket second{};
    ol_result sendInOpen = 1;
    ol_result closeInMessage = 1;
    ol_result connectInClose = 1;
    ol_result statusInClose = 1;
    uint32_t stateInOpen = 0;
};

void OL_CALL ReOpen(ol_websocket s, const char*, void* ud) noexcept {
    auto* r = static_cast<ReentrantState*>(ud);
    r->sendInOpen = r->f->api()->sendText(kA, s, "from-open", OL_TEXT_NUL_TERMINATED);
    ol_ws_status st{};
    st.structSize = sizeof(st);
    r->f->api()->getStatus(kA, s, &st);
    r->stateInOpen = st.state;
    r->seen.Add(s.value, "open");
}
void OL_CALL ReMessage(ol_websocket s, const void*, size_t, int32_t, void* ud) noexcept {
    auto* r = static_cast<ReentrantState*>(ud);
    r->closeInMessage = r->f->api()->close(kA, s, 4000, "done");
    r->seen.Add(s.value, "msg");
}
void OL_CALL ReClose(ol_websocket s, uint32_t code, const char*, ol_result, void* ud) noexcept {
    auto* r = static_cast<ReentrantState*>(ud);
    ol_ws_status st{};
    st.structSize = sizeof(st);
    r->statusInClose = r->f->api()->getStatus(kA, s, &st);
    if (r->second.value == 0) {
        ol_ws_connect_desc d = Loopback("ws://127.0.0.1:9100/", &r->seen);
        r->connectInClose = r->f->api()->connect(kA, &d, &r->second);
    }
    r->seen.Add(s.value, "close:" + std::to_string(code));
}

void test_reentrant_callbacks() {
    Fixture f;
    site::WsKnobs k;
    k.openInsideConnect = true; /* the transport opens before wsConnect returns */
    site::SetWsKnobs(k);
    ReentrantState r;
    r.f = &f;
    ol_ws_connect_desc d = Loopback("ws://127.0.0.1:9000/", nullptr);
    d.userData = &r;
    d.onOpen = ReOpen;
    d.onMessage = ReMessage;
    d.onClose = ReClose;
    ol_websocket s{};
    CHECK(f.api()->connect(kA, &d, &s) == OL_OK);
    /* onOpen ran after the connection was known, so it could send. */
    CHECK(r.sendInOpen == OL_OK);
    CHECK(r.stateInOpen == OL_WS_OPEN);
    CHECK(!r.seen.sockets.empty() && r.seen.sockets[0] == s.value);
    site::WsPump(); /* the echo: onMessage closes from inside */
    CHECK(r.closeInMessage == OL_OK);
    site::WsPump(); /* the close ack: onClose connects again from inside */
    CHECK(r.statusInClose == OL_OK);
    CHECK(r.connectInClose == OL_OK && r.second.value != 0 && r.second.value != s.value);
    /* The socket made inside onClose opened (inside its own connect, after
     * its handle was known) before that onClose returned. */
    auto ev = r.seen.Events();
    CHECK((ev == std::vector<std::string>{"open", "msg", "open:", "close:4000"}));
    CHECK(r.seen.sockets.size() == 4 && r.seen.sockets[2] == r.second.value && r.seen.sockets[3] == s.value);
}

void test_ownership_and_unload() {
    Fixture f;
    Seen seen;
    ol_websocket s{};
    auto d = Loopback("ws://127.0.0.1:9000/", &seen);
    CHECK(f.api()->connect(kA, &d, &s) == OL_OK);
    const uint64_t conn = LastConnection();
    site::WsOpen(conn, "");
    CHECK(f.api()->sendText(kB, s, "x", 1) == OL_ERR_DENIED);
    CHECK(f.api()->sendBinary(kB, s, "x", 1) == OL_ERR_DENIED);
    CHECK(f.api()->close(kB, s, 1000, nullptr) == OL_ERR_DENIED);
    ol_result r = OL_OK;
    Status(f, kB, s, &r);
    CHECK(r == OL_ERR_DENIED);
    CHECK(f.api()->sendText(kA, ol_websocket{0}, "x", 1) == OL_ERR_INVALID_ARG);
    CHECK(f.api()->sendText(kA, ol_websocket{424242}, "x", 1) == OL_ERR_STALE_HANDLE);

    f.svc.OnPluginUnload(kA);
    auto closed = site::WsClosedByCore();
    CHECK(closed.size() == 1 && closed[0] == conn && site::WsLastCloseCode() == 1001);
    const size_t before = seen.Events().size();
    site::WsServerMessage(conn, "after unload", 12, 1);
    site::WsPump();
    CHECK(seen.Events().size() == before);
    Status(f, kA, s, &r);
    CHECK(r == OL_ERR_STALE_HANDLE);
    CHECK(f.svc.LiveSocketCount() == 0);
}

void test_concurrent_send_and_deliver() {
    Fixture f;
    Seen seen;
    ol_websocket s{};
    auto d = Loopback("ws://127.0.0.1:9000/", &seen);
    CHECK(f.api()->connect(kA, &d, &s) == OL_OK);
    site::WsOpen(LastConnection(), "");
    std::atomic<int> okSends{0};
    std::atomic<bool> stop{false};
    std::vector<std::thread> senders;
    for (int t = 0; t < 4; ++t) {
        senders.emplace_back([&] {
            for (int i = 0; i < 200; ++i)
                if (f.api()->sendText(kA, s, "m", 1) == OL_OK) ++okSends;
        });
    }
    std::thread pump([&] {
        while (!stop.load()) site::WsPump();
    });
    std::thread status([&] {
        while (!stop.load()) {
            ol_ws_status st{};
            st.structSize = sizeof(st);
            f.api()->getStatus(kA, s, &st);
        }
    });
    for (auto& t : senders) t.join();
    stop = true;
    pump.join();
    status.join();
    site::WsPump();
    CHECK(okSends.load() == 800);
    auto st = Status(f, kA, s);
    CHECK(st.bytesSent == 800 && st.bytesReceived == 800);
    CHECK(seen.Events().size() == 801);
}

/* ---- Endpoint parsing and the codec ----------------------------------------- */

void test_url_parser() {
    ws::ParsedUrl u;
    std::string why;
    CHECK(!ws::ParseWsUrl("wss://Example.COM./a", &u, &why)); /* trailing dot */
    CHECK(!ws::ParseWsUrl("ws://127.0.0.1./", &u, &why));
    CHECK(!ws::ParseWsUrl("ws://a..b/", &u, &why));
    CHECK(ws::ParseWsUrl("wss://Example.COM/a/b?c=%20", &u, &why));
    CHECK(u.secure && u.host == "example.com" && u.port == 443 && u.resource == "/a/b?c=%20");
    CHECK(ws::CanonicalUrl(u) == "wss://example.com/a/b?c=%20");
    CHECK(ws::ParseWsUrl("WSS://EXAMPLE.com:00443?q", &u, &why) && ws::CanonicalUrl(u) == "wss://example.com/?q");
    CHECK(ws::ParseWsUrl("Ws://127.0.0.1:0080/x", &u, &why) && ws::CanonicalUrl(u) == "ws://127.0.0.1/x");
    CHECK(ws::ParseWsUrl("ws://127.0.0.1:443/", &u, &why) && ws::CanonicalUrl(u) == "ws://127.0.0.1:443/");
    CHECK(ws::ParseWsUrl("ws://[0:0:0:0:0:0:0:1]:09000", &u, &why) && ws::CanonicalUrl(u) == "ws://[::1]:9000/");
    CHECK(ws::ParseWsUrl("ws://[2001:DB8:0:0:1:0:0:1]/", &u, &why) &&
          ws::CanonicalUrl(u) == "ws://[2001:db8::1:0:0:1]/");
    CHECK(ws::ParseWsUrl("ws://[::]/", &u, &why) && ws::CanonicalUrl(u) == "ws://[::]/");
    CHECK(ws::ParseWsUrl("ws://[1::]/", &u, &why) && ws::CanonicalUrl(u) == "ws://[1::]/");
    CHECK(ws::ParseWsUrl("ws://[1:0:2:0:3:0:4:0]/", &u, &why) &&
          ws::CanonicalUrl(u) == "ws://[1:0:2:0:3:0:4:0]/");
    CHECK(ws::ParseWsUrl("ws://h?x", &u, &why) && u.port == 80 && u.resource == "/?x");
    CHECK(ws::ParseWsUrl("ws://[::1]:9", &u, &why) && u.ipv6 && u.host == "::1" && u.port == 9);
    CHECK(ws::IsLoopbackHost(u));
    CHECK(ws::ParseWsUrl("ws://[0:0::1]/", &u, &why) && ws::IsLoopbackHost(u));
    CHECK(ws::ParseWsUrl("ws://127.0.0.1", &u, &why) && ws::IsLoopbackHost(u));
    CHECK(ws::ParseWsUrl("ws://126.255.255.255", &u, &why) && !ws::IsLoopbackHost(u));
    CHECK(ws::ParseWsUrl("ws://128.0.0.1", &u, &why) && !ws::IsLoopbackHost(u));
    CHECK(ws::ParseWsUrl("ws://127.0.0.256", &u, &why) && !ws::IsLoopbackHost(u));
    CHECK(ws::ParseWsUrl("ws://localhost", &u, &why) && !ws::IsLoopbackHost(u));
    CHECK(!ws::ParseWsUrl("ws://[::1/", &u, &why));
    CHECK(!ws::ParseWsUrl("ws://[1:2:3:4:5:6:7:8:9]/", &u, &why));
    CHECK(!ws::ParseWsUrl("ws://[:::1]/", &u, &why));
    CHECK(!ws::ParseWsUrl("ws://h:/", &u, &why));
    CHECK(!ws::ParseWsUrl("ws://h_x/", &u, &why));
    CHECK(!ws::ParseWsUrl("ws://h/%zz", &u, &why));
    CHECK(!ws::ParseWsUrl("ws://", &u, &why));
    CHECK(!ws::ParseWsUrl("ftp://h/", &u, &why));
    CHECK(!ws::ParseWsUrl(std::string("ws://h/\x01"), &u, &why));
    CHECK(!ws::IsAllowedHeaderName("SEC-WEBSOCKET-VERSION"));
    CHECK(ws::IsAllowedHeaderName("X-Sec"));
    CHECK(ws::IsAllowedHeaderName("accept-language"));
    CHECK(!ws::IsAllowedHeaderName("x-forwarded-host"));
}

/* An unmasked server frame (payload < 64 KiB). Sized once, then copied in:
 * GCC 13 at -O3 misreads push_back growth as an overflow. */
std::vector<uint8_t> ServerFrame(uint8_t first, const std::string& payload) {
    uint8_t header[4] = {first, 0, 0, 0};
    size_t headerSize = 2;
    if (payload.size() < 126) {
        header[1] = static_cast<uint8_t>(payload.size());
    } else {
        header[1] = 126;
        header[2] = static_cast<uint8_t>(payload.size() >> 8);
        header[3] = static_cast<uint8_t>(payload.size());
        headerSize = 4;
    }
    std::vector<uint8_t> f(headerSize + payload.size());
    std::memcpy(f.data(), header, headerSize);
    if (!payload.empty()) std::memcpy(f.data() + headerSize, payload.data(), payload.size());
    return f;
}

void test_codec() {
    uint8_t digest[20];
    codec::Sha1("abc", 3, digest);
    CHECK(codec::Base64(digest, 20) == "qZk+NkcGgWq6PiVxeFDCbJzQ2J0=");
    CHECK(codec::AcceptKey("dGhlIHNhbXBsZSBub25jZQ==") == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");
    CHECK(codec::Base64(reinterpret_cast<const uint8_t*>("f"), 1) == "Zg==");
    CHECK(codec::Base64(reinterpret_cast<const uint8_t*>("fo"), 2) == "Zm8=");

    auto frame = codec::EncodeFrame(codec::kText, true, "Hello", 5, 0x37fa213d);
    const uint8_t rfc[] = {0x81, 0x85, 0x37, 0xfa, 0x21, 0x3d, 0x7f, 0x9f, 0x4d, 0x51, 0x58}; /* RFC 6455 5.7 */
    CHECK(frame.size() == sizeof(rfc) && std::equal(frame.begin(), frame.end(), rfc));
    std::string mid(300, 'a');
    frame = codec::EncodeFrame(codec::kBinary, true, mid.data(), mid.size(), 1);
    CHECK(frame[1] == (0x80 | 126) && frame[2] == 0x01 && frame[3] == 0x2C && frame.size() == 300 + 8);
    std::string big(70000, 'b');
    frame = codec::EncodeFrame(codec::kBinary, true, big.data(), big.size(), 1);
    CHECK(frame[1] == (0x80 | 127) && frame.size() == 70000 + 14);
    auto cp = codec::EncodeClosePayload(1000, std::string(200, 'r'));
    CHECK(cp.size() == 125 && cp[0] == 0x03 && cp[1] == 0xE8);

    {
        /* Fragmented text with a ping in between, fed one byte at a time. */
        codec::Decoder dec(1024);
        std::vector<uint8_t> in;
        auto a = ServerFrame(0x01, "Hel");
        auto p = ServerFrame(0x89, "hb");
        auto b = ServerFrame(0x80, "lo");
        in.insert(in.end(), a.begin(), a.end());
        in.insert(in.end(), p.begin(), p.end());
        in.insert(in.end(), b.begin(), b.end());
        std::vector<codec::DecodedEvent> out;
        for (uint8_t byte : in) CHECK(dec.Feed(&byte, 1, &out));
        CHECK(out.size() == 2);
        if (out.size() == 2) {
            CHECK(out[0].kind == codec::DecodedEvent::Ping);
            CHECK(out[1].kind == codec::DecodedEvent::Message && out[1].isText &&
                  std::string(out[1].payload.begin(), out[1].payload.end()) == "Hello");
        }
    }
    auto expectError = [](const std::vector<uint8_t>& bytes, uint16_t code, size_t max = 1024) {
        codec::Decoder dec(max);
        std::vector<codec::DecodedEvent> out;
        CHECK(!dec.Feed(bytes.data(), bytes.size(), &out));
        CHECK(!out.empty() && out.back().kind == codec::DecodedEvent::Error && out.back().closeCode == code);
        CHECK(dec.failed());
    };
    expectError({0x81, 0x81, 0, 0, 0, 0, 'x'}, codec::kCloseProtocol);              /* masked from a server */
    expectError(ServerFrame(0xC1, "x"), codec::kCloseProtocol);                     /* RSV1 */
    expectError(ServerFrame(0x09, "x"), codec::kCloseProtocol);                     /* fragmented control */
    expectError(ServerFrame(0x80, "x"), codec::kCloseProtocol);                     /* continuation first */
    expectError(ServerFrame(0x83, "x"), codec::kCloseProtocol);                     /* reserved opcode */
    expectError(ServerFrame(0x81, "\xC0\x80"), codec::kCloseInvalidData);           /* overlong NUL */
    expectError(ServerFrame(0x82, std::string(200, 'z')), codec::kCloseTooBig, 100);
    expectError({0x81, 126, 0x00, 0x05, 'a', 'b', 'c', 'd', 'e'}, codec::kCloseProtocol); /* non-minimal length */
    {
        std::vector<uint8_t> bytes = ServerFrame(0x01, std::string(60, 'a'));
        auto more = ServerFrame(0x80, std::string(60, 'a'));
        bytes.insert(bytes.end(), more.begin(), more.end());
        expectError(bytes, codec::kCloseTooBig, 100); /* joined fragments count */
    }
    {
        codec::Decoder dec(1024);
        std::vector<codec::DecodedEvent> out;
        std::string payload = std::string("\x03\xE8", 2) + "bye";
        auto c = ServerFrame(0x88, payload);
        CHECK(!dec.Feed(c.data(), c.size(), &out));
        CHECK(out.size() == 1 && out[0].kind == codec::DecodedEvent::Close && out[0].closeCode == 1000 &&
              std::string(out[0].payload.begin(), out[0].payload.end()) == "bye");
        auto none = ServerFrame(0x88, "");
        codec::Decoder dec2(1024);
        out.clear();
        dec2.Feed(none.data(), none.size(), &out);
        CHECK(out.size() == 1 && out[0].closeCode == 1005);
        expectError(ServerFrame(0x88, std::string("\x03\xED", 2)), codec::kCloseProtocol); /* 1005 on the wire */
    }
    CHECK(codec::IsValidUtf8("\xF0\x9F\x98\x80", 4));
    CHECK(!codec::IsValidUtf8("\xF4\x90\x80\x80", 4)); /* past the last code point */
    CHECK(!codec::IsValidUtf8("\xE2\x82", 2));         /* truncated */
}

struct Case {
    const char* name;
    void (*fn)();
};

const Case kCases[] = {
    {"table_layout", test_table_layout},
    {"request_defaults", test_request_defaults},
    {"dc1_loopback_allowed", test_dc1_loopback_allowed},
    {"dc1_loopback_denied", test_dc1_loopback_denied},
    {"dc1_arbitrary_url_denied", test_dc1_arbitrary_url_denied},
    {"dc1_user_config", test_dc1_user_config},
    {"dc1_server_endpoint_and_join_end", test_dc1_server_endpoint_and_join_end},
    {"dc1_no_default_endpoints", test_dc1_no_default_endpoints},
    {"tls_always_verified", test_tls_always_verified},
    {"headers_and_subprotocols", test_headers_and_subprotocols},
    {"lifecycle_and_messages", test_lifecycle_and_messages},
    {"transport_gets_canonical_url", test_transport_gets_canonical_url},
    {"unload_during_connect_closes", test_unload_during_connect_closes},
    {"failures_before_open", test_failures_before_open},
    {"no_transport", test_no_transport},
    {"limits", test_limits},
    {"invalid_utf8_from_peer", test_invalid_utf8_from_peer},
    {"struct_size", test_struct_size},
    {"deliver_on_threads", test_deliver_on_threads},
    {"reentrant_callbacks", test_reentrant_callbacks},
    {"ownership_and_unload", test_ownership_and_unload},
    {"concurrent_send_and_deliver", test_concurrent_send_and_deliver},
    {"url_parser", test_url_parser},
    {"codec", test_codec},
};

} // namespace

int main(int argc, char** argv) {
    int ran = 0;
    for (const Case& c : kCases) {
        if (argc > 1 && std::strcmp(argv[1], c.name) != 0) continue;
        const int before = g_failures;
        c.fn();
        std::printf("%s %s\n", g_failures == before ? "PASS" : "FAIL", c.name);
        ++ran;
    }
    if (ran == 0) {
        std::fprintf(stderr, "unknown case %s\n", argc > 1 ? argv[1] : "");
        return 2;
    }
    std::printf("websocket contract: %d case(s), %d failure(s)\n", ran, g_failures);
    return g_failures == 0 ? 0 : 1;
}
