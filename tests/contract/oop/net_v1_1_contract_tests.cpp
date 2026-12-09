/* SPDX-License-Identifier: MIT
 * Contract tests for the OOP v1.1 net wrappers (<openloader/oop/net.hpp>).
 * Built with -fno-exceptions -fno-rtti: the wrappers must need neither.
 *
 * A v1 table (structSize OL_NET_API_V1_SIZE) answers Unsupported for every
 * v1.1 call without its slots ever being read; a v1.1 table reaches them. */

#include <openloader/oop/openloader.hpp>

#include <cstdio>
#include <cstring>
#include <new>

static int g_checks = 0;
static int g_failures = 0;

static void check(bool ok, const char* expr, const char* file, int line) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", file, line, expr);
    }
}

#define CHECK(expr) check(static_cast<bool>(expr), #expr, __FILE__, __LINE__)

namespace {

const char kUrl[] = "wss://chat.example.invalid/ws";
const uint8_t kBody[5] = {1, 2, 3, 4, 5};
const uint8_t* g_lastSig = nullptr;
int g_v11Calls = 0;

ol_result OL_CALL getJoinStatus(ol_plugin, ol_join_status* out) noexcept {
    out->state = OL_JOIN_ACCEPTED;
    return OL_OK;
}

ol_result OL_CALL getServerPolicyBody(ol_plugin, void* buffer, size_t capacity, size_t* outSize) noexcept {
    ++g_v11Calls;
    *outSize = sizeof(kBody);
    if (capacity < sizeof(kBody)) return OL_ERR_BUFFER_TOO_SMALL;
    std::memcpy(buffer, kBody, sizeof(kBody));
    return OL_OK;
}

ol_result OL_CALL getLuaPolicy(ol_plugin, ol_lua_policy* out) noexcept {
    ++g_v11Calls;
    out->state = OL_LUA_POLICY_TRUSTED;
    out->flags = OL_LUA_POLICY_UI_PUSH | OL_LUA_POLICY_WHITELIST;
    out->unlockScope = OL_LUA_UNLOCK_LOCAL_SCRIPTS;
    out->maxModuleBytes = 65536;
    out->signingKey[0] = 0xd7;
    return OL_OK;
}

ol_result OL_CALL checkLuaScript(ol_plugin, const char* name, const char*, const uint8_t* sig) noexcept {
    ++g_v11Calls;
    g_lastSig = sig;
    if (std::strcmp(name, "hud") == 0) return OL_OK;
    return OL_ERR_DENIED;
}

ol_result OL_CALL getEndpoint(ol_plugin, const char* name, char* buffer, size_t capacity, size_t* outLength) noexcept {
    ++g_v11Calls;
    if (std::strcmp(name, "chat") != 0) return OL_ERR_NOT_FOUND;
    *outLength = sizeof(kUrl) - 1;
    if (capacity < sizeof(kUrl)) return OL_ERR_BUFFER_TOO_SMALL;
    std::memcpy(buffer, kUrl, sizeof(kUrl));
    return OL_OK;
}

/* A v1 provider: the table memory ends at OL_NET_API_V1_SIZE. The v1.1 slots
 * live in a separate allocation so ASan reports any read past the v1 end. */
struct V1Table {
    ol_net_api* api;
    V1Table() {
        void* mem = ::operator new(OL_NET_API_V1_SIZE);
        std::memset(mem, 0, OL_NET_API_V1_SIZE);
        api = static_cast<ol_net_api*>(mem);
        api->structSize = OL_NET_API_V1_SIZE;
        api->version = OL_NET_VERSION;
        api->getJoinStatus = getJoinStatus;
    }
    ~V1Table() { ::operator delete(api); }
};

ol_net_api v11Table() {
    ol_net_api api {};
    api.structSize = OL_NET_API_V1_1_SIZE;
    api.version = OL_NET_VERSION;
    api.getJoinStatus = getJoinStatus;
    api.getServerPolicyBody = getServerPolicyBody;
    api.getLuaPolicy = getLuaPolicy;
    api.checkLuaScript = checkLuaScript;
    api.getEndpoint = getEndpoint;
    return api;
}

void test_v1_table_is_unsupported() {
    V1Table t;
    openloader::Net net(ol_plugin {}, t.api);
    g_v11Calls = 0;
    CHECK(net.valid());
    CHECK(!net.hasV1_1());
    auto js = net.joinStatus();
    CHECK(js.ok() && js.value().state == OL_JOIN_ACCEPTED);
    auto body = net.serverPolicyBody();
    CHECK(!body.ok() && body.error() == openloader::ErrorCode::Unsupported);
    auto lua = net.luaPolicy();
    CHECK(!lua.ok() && lua.error() == openloader::ErrorCode::Unsupported);
    CHECK(net.checkLuaScript("hud", "00").raw() == OL_ERR_UNSUPPORTED);
    auto ep = net.endpoint("chat");
    CHECK(!ep.ok() && ep.error() == openloader::ErrorCode::Unsupported);
    CHECK(g_v11Calls == 0);
    /* A v1 slot left empty is Unsupported too, never called. */
    CHECK(net.checkScript("hud", "00").raw() == OL_ERR_UNSUPPORTED);
}

void test_v1_1_long_table_with_empty_slot() {
    ol_net_api api = v11Table();
    api.getEndpoint = nullptr;
    openloader::Net net(ol_plugin {}, &api);
    CHECK(!net.hasV1_1());
    CHECK(net.luaPolicy().ok());
    auto ep = net.endpoint("chat");
    CHECK(!ep.ok() && ep.error() == openloader::ErrorCode::Unsupported);
}

void test_v1_1_calls() {
    ol_net_api api = v11Table();
    openloader::Net net(ol_plugin {}, &api);
    CHECK(net.hasV1_1());

    auto body = net.serverPolicyBody();
    CHECK(body.ok() && body.value().size() == sizeof(kBody) && body.value()[4] == 5);

    auto lua = net.luaPolicy();
    CHECK(lua.ok());
    const openloader::LuaPolicy& p = lua.value();
    CHECK(p.present() && p.verified() && p.trusted());
    CHECK(p.uiPush() && p.whitelist() && !p.disabled() && !p.hotReload() && !p.signatureRequired());
    CHECK(p.unlockScope() == OL_LUA_UNLOCK_LOCAL_SCRIPTS);
    CHECK(p.maxModuleBytes() == 65536);
    CHECK(p.hasSigningKey() && p.signingKey()[0] == 0xd7);

    uint8_t sig[64] = {};
    CHECK(net.checkLuaScript("hud", "00").ok());
    CHECK(g_lastSig == nullptr);
    CHECK(net.checkLuaScript("hud", "00", sig).ok());
    CHECK(g_lastSig == sig);
    CHECK(net.checkLuaScript("other", "00").raw() == OL_ERR_DENIED);
    CHECK(net.checkLuaScript("hud", "00", std::span<const uint8_t>(sig, 10)).raw() == OL_ERR_INVALID_ARG);

    auto ep = net.endpoint("chat");
    CHECK(ep.ok() && ep.value() == kUrl);
    auto none = net.endpoint("voice");
    CHECK(!none.ok() && none.error() == openloader::ErrorCode::NotFound);
}

void test_lua_policy_defaults() {
    openloader::LuaPolicy p;
    CHECK(p.raw().structSize == sizeof(ol_lua_policy));
    CHECK(!p.present() && !p.verified() && !p.trusted() && !p.hasSigningKey());
    ol_lua_policy raw {};
    raw.state = OL_LUA_POLICY_VERIFIED;
    openloader::LuaPolicy v(raw);
    CHECK(v.present() && v.verified() && !v.trusted());
}

void test_ui_push_event() {
    static const char text[] = "return {}";
    ol_event_ui_push e {};
    e.header.structSize = sizeof(e);
    e.header.eventId = OL_EVENT_UI_PUSH;
    e.op = OL_NET_UI_OP_MODULE;
    e.updateId = 7;
    e.flags = OL_UI_PUSH_SIGNED | OL_UI_PUSH_LISTED;
    e.payload = text;
    e.size = sizeof(text) - 1;
    std::memcpy(e.name, "hud_main", 8);
    e.sha256[31] = 0x42;

    const ol_event_ui_push* c = openloader::UiPushEvent::cast(&e.header);
    CHECK(c == &e);
    openloader::UiPushEvent ev(*c);
    CHECK(ev.isModule() && !ev.isConstants() && !ev.isUnload() && !ev.isReset());
    CHECK(ev.updateId() == 7);
    CHECK(ev.isSigned() && ev.isListed() && !ev.replaces());
    CHECK(ev.name() == "hud_main");
    CHECK(ev.payloadText() == "return {}");
    CHECK(ev.payload().size() == 9);
    CHECK(ev.sha256()[31] == 0x42);

    /* Wrong id, short payload, null: no cast. */
    ol_event_ui_push other = e;
    other.header.eventId = OL_EVENT_UI_PUSH + 1;
    CHECK(openloader::UiPushEvent::cast(&other.header) == nullptr);
    other = e;
    other.header.structSize = sizeof(ol_event);
    CHECK(openloader::UiPushEvent::cast(&other.header) == nullptr);
    CHECK(openloader::UiPushEvent::cast(nullptr) == nullptr);

    ol_event_ui_push reset {};
    reset.op = OL_NET_UI_OP_RESET;
    openloader::UiPushEvent r(reset);
    CHECK(r.isReset() && r.payload().empty() && r.name().empty());
}

void test_unqueried_net() {
    openloader::Net net;
    CHECK(!net.valid() && !net.hasV1_1());
    auto lua = net.luaPolicy();
    CHECK(!lua.ok() && lua.error() == openloader::ErrorCode::Unsupported);
}

} // namespace

int main() {
    test_v1_table_is_unsupported();
    test_v1_1_long_table_with_empty_slot();
    test_v1_1_calls();
    test_lua_policy_defaults();
    test_ui_push_event();
    test_unqueried_net();
    std::printf("net_v1_1_contract_tests: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
