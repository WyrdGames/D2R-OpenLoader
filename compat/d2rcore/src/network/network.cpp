/*
 * network.cpp — Group 10 (network, chat, game session) compat exports.
 *
 * 34 exports implementing the D2RCore network/chat/session seam.
 * Every game interaction goes through the binding registry; every core
 * interaction goes through core.* function-pointer bindings.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "network.hpp"
#include "openloader/compat/d2rcore_fallback.hpp"
#include "openloader/compat/d2rcore_bindings.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <type_traits>
#include <unordered_map>
#include <string>
#include <vector>

/* The active session is the game's inline session object; unbound, the host does not attach. */
extern "C" const ol_cr_required_binding_t ol_cr_network_required[] = {
    {"game.var.active_session", OL_CR_BIND_VAR},
    {"game.field.session.kind", OL_CR_BIND_FIELD},
    {"game.field.session.connection", OL_CR_BIND_FIELD},
    {"game.const.session_kind_tcpip", OL_CR_BIND_CONST},
    /* The game's original of every wrapper export: with one unbound, the host does not attach. */
    {"game.fn.orig_AddPlayerToGame", OL_CR_BIND_FN},
    {"game.fn.orig_BeginActiveGameShutdown", OL_CR_BIND_FN},
    {"game.fn.orig_CopyTcpSocketPendingReadCallbackRetained", OL_CR_BIND_FN},
    {"game.fn.orig_DestroyTcpSocketPendingReadCallbackRetained", OL_CR_BIND_FN},
    {"game.fn.orig_DisplayServerChatMessage", OL_CR_BIND_FN},
    {"game.fn.orig_DisplayServerSystemMessage", OL_CR_BIND_FN},
    {"game.fn.orig_HandleClientEndGameCommand", OL_CR_BIND_FN},
    {"game.fn.orig_HandleServerControlPacket", OL_CR_BIND_FN},
    {"game.fn.orig_MoveTcpSocketPendingReadCallbackRetained", OL_CR_BIND_FN},
    {"game.fn.orig_NotifyServerListenerFailed", OL_CR_BIND_FN},
    {"game.fn.orig_NotifyServerListenerReady", OL_CR_BIND_FN},
    {"game.fn.orig_ProcessTcpSocketPendingReadsSynchronized", OL_CR_BIND_FN},
    {"game.fn.orig_PushChatEntry", OL_CR_BIND_FN},
    {"game.fn.orig_ReceiveServerEndGame", OL_CR_BIND_FN},
    {"game.fn.orig_RemoveClientFromGame", OL_CR_BIND_FN},
    {"game.fn.orig_RequestActiveGameShutdown", OL_CR_BIND_FN},
    {"game.fn.orig_ResetPacketStreamParser", OL_CR_BIND_FN},
    {"game.fn.orig_SendActiveGameSessionPacket", OL_CR_BIND_FN},
    {"game.fn.orig_SendServerDisconnectCommandByClientId", OL_CR_BIND_FN},
    {"game.fn.orig_StopServerPacketQueueManager", OL_CR_BIND_FN},
    {"game.fn.orig_UpdateClientsAndAutosave", OL_CR_BIND_FN},
    OL_CR_FALLBACK_REQUIRED
    {nullptr, OL_CR_BIND_FN},
};

/* ═══════════════════════════════════════════════════════════════════════
 *  Module state (§0.2)
 * ═══════════════════════════════════════════════════════════════════════ */

static bool s_connecting      = false;
static bool s_active          = false;
static bool s_leave_requested = false;
static void *s_leave_connection = nullptr;
static bool s_server_ending   = false;

enum ListenerState : int32_t { ListenerIdle = 0, ListenerReady = 1, ListenerFailed = 2 };
struct ListenerRecord {
    int32_t  state = ListenerIdle;
    uint16_t port = 0;
    int32_t  error = 0;
    uint32_t generation = 0;
};
static std::mutex s_listener_mutex;
static ListenerRecord s_listener;

static thread_local int t_current_client = 0;
static thread_local int t_shutdown_depth = 0;

struct LastSentState {
    std::vector<uint8_t> bytes;
    int64_t frame = -1;
    bool    valid = false;
};
static LastSentState s_last_sent;
static int s_chat_keep_visible = 0;

static std::mutex s_registry_mutex;
static std::unordered_map<uintptr_t, void *> s_registry;

/* ── Test accessors ─────────────────────────────────────────────────── */

namespace ol::cr::network {
bool &connecting()         { return s_connecting; }
bool &active()             { return s_active; }
bool &leave_requested()    { return s_leave_requested; }
void *&leave_connection()  { return s_leave_connection; }
bool &server_ending()      { return s_server_ending; }
int  &chat_keep_visible()  { return s_chat_keep_visible; }
int  &current_client_ref() { return t_current_client; }
int  &shutdown_depth_ref() { return t_shutdown_depth; }
} // namespace ol::cr::network

/* ═══════════════════════════════════════════════════════════════════════
 *  Admission error codes (§1.4)
 * ═══════════════════════════════════════════════════════════════════════ */

static constexpr int64_t ErrDuplicateName  = 61953;
static constexpr int64_t ErrContentTooNew  = 61954;
static constexpr int64_t ErrContentRequired= 61955;
static constexpr int64_t ErrEnvironment    = 61956;
static constexpr int64_t ErrLevelRange     = 61957;

static constexpr int D2rlChatKind = 210;

/* ═══════════════════════════════════════════════════════════════════════
 *  Binding cache
 * ═══════════════════════════════════════════════════════════════════════ */

static const ol_cr_bindings_t *g_bindings = nullptr;

using SetUnitStatFn = bool (*)(void *unit, uint32_t stat, int32_t value, uint32_t layer);
static constexpr uint32_t SetUnitStatOrdinal = 1249;
static SetUnitStatFn g_set_unit_stat = nullptr;

static void *g_fn(const char *n) {
    return ol_cr_bindings_get_fn(g_bindings, n);
}
static intptr_t g_field(const char *n) {
    return ol_cr_bindings_get_field(g_bindings, n);
}
static intptr_t g_const(const char *n) {
    return ol_cr_bindings_get_const(g_bindings, n);
}
static void *g_var(const char *n) {
    return ol_cr_bindings_get_var(g_bindings, n);
}

/* ── Field access helpers ───────────────────────────────────────────── */

template <typename T>
static T rd(const void *obj, intptr_t off) {
    T v{};
    std::memcpy(&v, static_cast<const uint8_t *>(obj) + off, sizeof(T));
    return v;
}

template <typename T>
static void wr(void *obj, intptr_t off, T v) {
    std::memcpy(static_cast<uint8_t *>(obj) + off, &v, sizeof(T));
}

static const char *rd_str(const void *obj, intptr_t off) {
    return reinterpret_cast<const char *>(
        static_cast<const uint8_t *>(obj) + off);
}

/* The game's byte span: begin and end are both pointers. */
struct GameSpan {
    const uint8_t *begin;
    const uint8_t *end;
};

static void ServerSendRaw(int32_t clientId, const uint8_t *packet, size_t len) {
    auto si = reinterpret_cast<void *(*)()>(g_fn("game.fn.server_instance"));
    void *sr_raw = g_fn("game.fn.server_send_raw");
    if (!sr_raw) sr_raw = g_fn("game.fn.server_send_packet_span");
    auto sr = reinterpret_cast<void (*)(void *, int32_t, const GameSpan *)>(sr_raw);
    if (!si || !sr) return;
    const GameSpan span{packet, packet + len};
    sr(si(), clientId, &span);
}

/* The game stores a player's name inline at the start of the player data that unit.data points to. */
static std::string PlayerUnitName(const void *unit) {
    if (!unit || !ol_cr_bindings_is_bound(g_bindings, "game.field.unit.data", OL_CR_BIND_FIELD) ||
        !ol_cr_bindings_is_bound(g_bindings, "game.field.player_data.name", OL_CR_BIND_FIELD))
        return {};
    const void *data = rd<const void *>(unit, g_field("game.field.unit.data"));
    if (!data) return {};
    const char *name = rd_str(data, g_field("game.field.player_data.name"));
    intptr_t max = g_const("game.const.unit_name_max");
    if (max <= 0) max = 16;
    size_t n = 0;
    while (static_cast<intptr_t>(n) < max && name[n]) ++n;
    return std::string(name, n);
}

/* game.fn.client_player_unit(client, 0): a plain lookup; 1 would re-check by unit kind and id. */
static void *ClientPlayerUnit(void *client) {
    auto cpu = reinterpret_cast<void *(*)(void *, int32_t)>(g_fn("game.fn.client_player_unit"));
    return cpu ? cpu(client, 0) : nullptr;
}

static char *wr_str(void *obj, intptr_t off) {
    return reinterpret_cast<char *>(static_cast<uint8_t *>(obj) + off);
}

/* ═══════════════════════════════════════════════════════════════════════
 *  Shared definitions (§1)
 * ═══════════════════════════════════════════════════════════════════════ */

/* §1.1 EndRecord */
static void EndRecord(const char *reason) {
    if (!s_active) return;
    s_connecting = false;
    s_active     = false;
    auto fn = reinterpret_cast<void (*)(const char *)>(
        g_fn("core.session.record_end"));
    if (fn) fn(reason);
}

/* §1.2 ClearTracker / RunShutdown */
static void ClearTracker() {
    s_connecting      = false;
    s_active          = false;
    s_leave_requested = false;
    s_leave_connection = nullptr;
    s_server_ending   = false;
}

template <typename F>
static auto RunShutdown(F &&f) -> decltype(f()) {
    int d = t_shutdown_depth;
    ++t_shutdown_depth;
    if (d == 0) {
        auto pub = reinterpret_cast<void (*)()>(
            g_fn("core.plugins.publish_network_state"));
        if (pub) pub();
    }

    auto r = f();

    ClearTracker();
    --t_shutdown_depth;
    if (t_shutdown_depth == 0) {
        auto pub = reinterpret_cast<void (*)()>(
            g_fn("core.plugins.publish_network_state"));
        if (pub) pub();
        auto ter = reinterpret_cast<void (*)()>(
            g_fn("core.tcpenv.reset"));
        if (ter) ter();
        auto hur = reinterpret_cast<void (*)()>(
            g_fn("core.hostui.reset"));
        if (hur) hur();
    }
    return r;
}

/* §1.3 TcpSessionLive / LeavePending */
static void *SessionConnection() {
    void *ses = g_var("game.var.active_session");
    return ses ? rd<void *>(ses, g_field("game.field.session.connection")) : nullptr;
}

static bool TcpSessionLive() {
    void *ses = g_var("game.var.active_session");
    if (!ses) return false;
    auto kind = rd<int32_t>(ses, g_field("game.field.session.kind"));
    if (kind != g_const("game.const.session_kind_tcpip")) return false;
    if (!SessionConnection()) return false;
    // The connection pointer outlives a dead transport; only status 2 (connected) can still answer a leave.
    auto status = reinterpret_cast<int32_t (*)()>(g_fn("game.fn.net_client_session_status"));
    return !status || status() == 2;
}

static bool LeavePending() {
    if (!s_leave_requested) return false;
    if (s_leave_connection == SessionConnection()) return true;
    s_leave_requested  = false;
    s_leave_connection = nullptr;
    return false;
}

static void RequestLeave() {
    auto lr = reinterpret_cast<void (*)(void *)>(g_fn("game.fn.client_request_leave"));
    void *ses = g_var("game.var.active_session");
    if (lr && ses) lr(ses);
    s_leave_requested  = true;
    s_leave_connection = SessionConnection();
}

/* §1.4 EndScreenFor */
static int64_t EndScreenFor(int64_t error) {
    if (error == ErrDuplicateName)
        return g_const("game.const.end_screen_duplicate_name");
    if (error == ErrContentTooNew)
        return g_const("game.const.end_screen_content_too_new");
    if (error == ErrContentRequired)
        return g_const("game.const.end_screen_content_required");
    if (error == ErrEnvironment)
        return g_const("game.const.end_screen_environment");
    if (error == ErrLevelRange)
        return g_const("game.const.end_screen_level_range");

    struct MapEntry { int64_t err; int64_t scr; };
    auto map_ptr = reinterpret_cast<const MapEntry *>(
        g_const("game.const.error_end_screen_map"));
    if (map_ptr) {
        for (const MapEntry *m = map_ptr; m->err || m->scr; ++m) {
            if (m->err == error) return m->scr;
        }
    }
    return g_const("game.const.end_screen_generic");
}

/* §1.5 SendServerError / RejectAdmission */
static void SendServerError(int32_t clientId, int64_t error) {
    intptr_t pkt_size = g_const("game.const.server_error_packet_size");
    std::vector<uint8_t> buf(static_cast<size_t>(pkt_size), 0);
    buf[0] = static_cast<uint8_t>(g_const("game.const.packet_server_error"));
    wr<int32_t>(buf.data(), g_field("game.field.server_error_packet.error"),
                static_cast<int32_t>(error));

    ServerSendRaw(clientId, buf.data(), buf.size());
}

static int64_t RejectAdmission(void *client, int64_t error) {
    auto cid_fn = reinterpret_cast<int32_t (*)(void *)>(
        g_fn("game.fn.client_id"));
    int32_t id = cid_fn ? cid_fn(client) : 0;
    SendServerError(id, error);
    if (cid_fn) {
        auto tef = reinterpret_cast<void (*)(int32_t)>(
            g_fn("core.tcpenv.forget_client"));
        if (tef) tef(id);
    }
    return error;
}

/* §1.6 Socket-callback registry */
static void *RegistryLookup(uintptr_t cb) {
    auto it = s_registry.find(cb);
    return (it != s_registry.end()) ? it->second : nullptr;
}

static bool RegistryStore(uintptr_t cb, void *weak) {
    std::lock_guard<std::mutex> lk(s_registry_mutex);
    auto it = s_registry.find(cb);
    if (it != s_registry.end()) {
        auto rel = reinterpret_cast<void (*)(void *)>(
            g_fn("game.fn.weak_release"));
        if (rel) rel(it->second);
        it->second = weak;
    } else {
        s_registry[cb] = weak;
    }
    return true;
}

static void RegistryErase(uintptr_t cb) {
    std::lock_guard<std::mutex> lk(s_registry_mutex);
    auto it = s_registry.find(cb);
    if (it != s_registry.end()) {
        auto rel = reinterpret_cast<void (*)(void *)>(
            g_fn("game.fn.weak_release"));
        if (rel) rel(it->second);
        s_registry.erase(it);
    }
}

static bool TcpReadRetentionBound() {
    return ol_cr_bindings_is_bound(g_bindings, "game.fn.socket_from_callback_target", OL_CR_BIND_FN) &&
           ol_cr_bindings_is_bound(g_bindings, "game.fn.weak_clone", OL_CR_BIND_FN) &&
           ol_cr_bindings_is_bound(g_bindings, "game.fn.weak_lock", OL_CR_BIND_FN) &&
           ol_cr_bindings_is_bound(g_bindings, "game.fn.weak_release", OL_CR_BIND_FN) &&
           ol_cr_bindings_is_bound(g_bindings, "game.fn.strong_release", OL_CR_BIND_FN) &&
           ol_cr_bindings_is_bound(g_bindings, "game.fn.lock_enter", OL_CR_BIND_FN) &&
           ol_cr_bindings_is_bound(g_bindings, "game.fn.lock_leave", OL_CR_BIND_FN) &&
           ol_cr_bindings_is_bound(g_bindings, "game.field.socket_callback.target", OL_CR_BIND_FIELD) &&
           ol_cr_bindings_is_bound(g_bindings, "game.field.tcp_socket.read_anchor", OL_CR_BIND_FIELD) &&
           ol_cr_bindings_is_bound(g_bindings, "game.field.tcp_socket.self_weak", OL_CR_BIND_FIELD) &&
           ol_cr_bindings_is_bound(g_bindings, "game.field.tcp_socket.lock", OL_CR_BIND_FIELD);
}

static void *ResolveFromCallback(void *cb_obj) {
    uintptr_t key = reinterpret_cast<uintptr_t>(cb_obj);
    {
        std::lock_guard<std::mutex> lk(s_registry_mutex);
        auto it = s_registry.find(key);
        if (it != s_registry.end()) return it->second;
    }

    intptr_t f_target = g_field("game.field.socket_callback.target");
    void *t = rd<void *>(cb_obj, f_target);
    if (!t) return nullptr;

    auto sfct = reinterpret_cast<void *(*)(void *)>(
        g_fn("game.fn.socket_from_callback_target"));
    if (!sfct) return nullptr;
    void *socket = sfct(t);
    if (!socket) return nullptr;

    intptr_t f_anchor = g_field("game.field.tcp_socket.read_anchor");
    void *anchor = static_cast<uint8_t *>(socket) + f_anchor;
    if (anchor != t) return nullptr;

    intptr_t f_weak = g_field("game.field.tcp_socket.self_weak");
    void *self_weak = rd<void *>(socket, f_weak);
    auto clone_fn = reinterpret_cast<void *(*)(void *)>(
        g_fn("game.fn.weak_clone"));
    return clone_fn ? clone_fn(self_weak) : nullptr;
}

/* §1.7 Display names */
static const char *DisplayName(void *rec) {
    if (!rec) return "";
    auto sdn = reinterpret_cast<const char *(*)(void *)>(
        g_fn("game.fn.social_display_name"));
    if (sdn) {
        const char *s = sdn(rec);
        if (s && s[0]) return s;
    }
    const char *name = rd_str(rec, g_field("game.field.roster_record.name"));
    if (name && name[0]) return name;
    const char *alt = rd_str(rec, g_field("game.field.roster_record.alt_name"));
    if (alt && alt[0]) return alt;
    return "";
}

static bool IsTagged(uint64_t v) { return (v >> 48) == 54005; }
static uint64_t TaggedSlot(uint32_t id) {
    return (54005ULL << 48) | static_cast<uint64_t>(id);
}

static const char *NameForIdentity(uint64_t v) {
    auto frr = reinterpret_cast<void *(*)(uint32_t)>(
        g_fn("game.fn.find_roster_record"));
    if (!frr) return "";
    void *rec = nullptr;
    if (IsTagged(v))
        rec = frr(static_cast<uint32_t>(v & 0xFFFFFFFFu));
    else if (v > 0 && v < (1ULL << 32))
        rec = frr(static_cast<uint32_t>(v));
    return rec ? DisplayName(rec) : "";
}

/* §1.8 Chat push records.
 * The game's chat push takes its text as a string record and four more
 * records by pointer. Every record here lives on our stack, and each one
 * that points at storage marks it not owned (the top bit of its capacity),
 * so the game copies from it and never frees it. */
namespace chat_abi {

constexpr int64_t kNotOwned = INT64_MIN;
constexpr size_t  kMaxText = 511;

struct StringRecord {           /* {data, size, capacity} */
    const char *data;
    int64_t     size;
    int64_t     capacity;
};

struct InlineRecord {           /* a record with a 16-byte inline buffer */
    int64_t  kind;
    void    *data;
    int64_t  size;
    int64_t  capacity;
};

struct ZeroRecord {
    uint64_t a;
    uint64_t b;
};

constexpr int64_t kInlineKind = 4;
constexpr int64_t kInlineCapacity = 15;

/* The game's push returns nothing (1016 calls it as void), so no result is read. */
using PushFn = void (*)(void *cd, const StringRecord *text, int64_t color,
                           int64_t channel, InlineRecord *extra,
                           ZeroRecord *z0, ZeroRecord *z1, ZeroRecord *z2,
                           ZeroRecord *z3, uint8_t flag);

} // namespace chat_abi

/* Pushes one line of at most `max_len` bytes into the chat box. Returns
 * whether the line was handed to the game; the game's push has no result. */
static bool PushChatLine(void *cd, const char *text, size_t len,
                         intptr_t max_len, int64_t color) {
    using namespace chat_abi;
    if (!cd || !text || max_len <= 0 ||
        static_cast<size_t>(max_len) > kMaxText ||
        len > static_cast<size_t>(max_len))
        return false;
    auto push = reinterpret_cast<PushFn>(g_fn("game.fn.orig_PushChatEntry"));
    if (!push) return false;

    char buf[kMaxText + 1] = {};
    std::memcpy(buf, text, len);
    alignas(16) StringRecord str{buf, static_cast<int64_t>(len), max_len | kNotOwned};

    alignas(16) unsigned char inline_buf[16] = {};
    alignas(16) InlineRecord extra{kInlineKind, inline_buf, 0, kInlineCapacity | kNotOwned};
    alignas(16) ZeroRecord z[4] = {};

    wr<uint8_t>(cd, g_field("game.field.chat_data.dirty"), 1);
    push(cd, &str, color, 0, &extra, &z[0], &z[1], &z[2], &z[3], 0);
    if (len != 0)
        s_chat_keep_visible =
            static_cast<int>(g_const("game.const.chat_keep_visible_frames"));
    return true;
}

/* §1.8 PushChatText */
static int64_t PushChatText(int64_t /*kind*/, int64_t color,
                            uint32_t /*unitId*/, const char *text) {
    if (!text || !text[0]) return 0;
    intptr_t max_len = g_const("game.const.chat_text_max");
    size_t len = std::strlen(text);
    if (static_cast<intptr_t>(len) > max_len) return 0;

    auto cd_fn = reinterpret_cast<void *(*)()>(g_fn("game.fn.chat_data"));
    if (!cd_fn) return 0;
    void *cd = cd_fn();
    if (!cd) return 0;

    return PushChatLine(cd, text, len, max_len, color) ? 1 : 0;
}

/* ═══════════════════════════════════════════════════════════════════════
 *  Bit-stream helpers for wide stat packets (§3.16)
 * ═══════════════════════════════════════════════════════════════════════ */

static bool bit_write(uint8_t *buf, int cap_bits, int &pos,
                      uint32_t val, int width) {
    if (pos + width > cap_bits) return false;
    for (int i = 0; i < width; ++i) {
        int byte_idx = (pos + i) / 8;
        int bit_idx  = (pos + i) % 8;
        if (val & (1u << i))
            buf[byte_idx] |= static_cast<uint8_t>(1u << bit_idx);
    }
    pos += width;
    return true;
}

static bool bit_read(const uint8_t *buf, int cap_bits, int &pos,
                     uint32_t &val, int width) {
    if (pos + width > cap_bits) return false;
    val = 0;
    for (int i = 0; i < width; ++i) {
        int byte_idx = (pos + i) / 8;
        int bit_idx  = (pos + i) % 8;
        if (buf[byte_idx] & (1u << bit_idx))
            val |= (1u << i);
    }
    pos += width;
    return true;
}

/* ═══════════════════════════════════════════════════════════════════════
 *  Export implementations (§3)
 * ═══════════════════════════════════════════════════════════════════════ */

/* §3.1  1001 ProcessReauthentication */
static bool EXPORT_ProcessReauthentication() noexcept { return true; }

/* §3.2  1012 HandleClientChatMessage */
static int64_t EXPORT_HandleClientChatMessage(
    void *game, void *sender, const uint8_t *packet, uint32_t size) noexcept
{
    intptr_t min_sz  = g_const("game.const.client_chat_min_size");
    intptr_t opcode  = g_const("game.const.packet_client_chat");
    intptr_t hdr_sz  = g_const("game.const.client_chat_header_size");
    intptr_t pfx_bits= g_const("game.const.client_chat_tail_prefix_bits");

    if (!packet || size <= static_cast<uint32_t>(min_sz)) return 0;
    if (packet[0] != static_cast<uint8_t>(opcode)) return 0;

    uint32_t after_hdr = static_cast<uint32_t>(hdr_sz);
    if (after_hdr >= size) return 0;

    const uint8_t *body = packet + after_hdr;
    uint32_t remain = size - after_hdr;

    auto *msg_end = static_cast<const uint8_t *>(
        std::memchr(body, 0, remain));
    if (!msg_end) return 0;
    uint32_t msg_len = static_cast<uint32_t>(msg_end - body);
    if (msg_len == 0) return 0;
    remain -= (msg_len + 1);
    const char *message = reinterpret_cast<const char *>(body);

    const uint8_t *tgt_start = msg_end + 1;
    auto *tgt_end = static_cast<const uint8_t *>(
        std::memchr(tgt_start, 0, remain));
    if (!tgt_end) return 0;
    uint32_t tgt_len = static_cast<uint32_t>(tgt_end - tgt_start);
    remain -= (tgt_len + 1);

    uint32_t pfx_bytes = static_cast<uint32_t>((pfx_bits + 7) / 8);
    if (remain < pfx_bytes) return 0;
    uint32_t n = 0;
    std::memcpy(&n, tgt_end + 1, pfx_bytes);
    if (pfx_bits < 32) n &= (1u << pfx_bits) - 1;
    remain -= pfx_bytes;
    if (remain != n) return 0;

    intptr_t f_kind    = g_field("game.field.client_chat_packet.kind");
    intptr_t f_subkind = g_field("game.field.client_chat_packet.subkind");
    auto kind    = rd<uint8_t>(packet, f_kind);
    auto subkind = rd<uint8_t>(packet, f_subkind);

    (void)kind;

    /* Sender lookup */
    void *client = nullptr;
    if (!game || !sender) return 0;

    intptr_t f_first = g_field("game.field.game.first_client");
    intptr_t f_next  = g_field("game.field.client.next");
    intptr_t f_punit = g_field("game.field.client.player_unit");
    intptr_t f_ukind = g_field("game.field.client.unit_kind");
    intptr_t f_uid   = g_field("game.field.client.unit_id");
    intptr_t f_su_kind = g_field("game.field.unit.kind");
    intptr_t f_su_id   = g_field("game.field.unit.id");

    auto sender_kind = rd<int16_t>(sender, f_su_kind);
    auto sender_id   = rd<int32_t>(sender, f_su_id);

    for (void *c = rd<void *>(game, f_first); c;
         c = rd<void *>(c, f_next)) {
        if (rd<void *>(c, f_punit) == sender) { client = c; break; }
    }
    if (!client) {
        for (void *c = rd<void *>(game, f_first); c;
             c = rd<void *>(c, f_next)) {
            if (rd<int16_t>(c, f_ukind) == sender_kind &&
                rd<int32_t>(c, f_uid)   == sender_id) {
                client = c; break;
            }
        }
    }

    if (!client && subkind != D2rlChatKind) return 0;

    /* Debug tail */
    intptr_t dbg_tail_sz = g_const("game.const.client_chat_debug_tail_size");
    if (static_cast<intptr_t>(n) == dbg_tail_sz) {
        const uint8_t *tail = tgt_end + 1 + pfx_bytes;
        intptr_t f_first_tail  = g_field("game.field.client_chat_tail.first");
        intptr_t f_second_tail = g_field("game.field.client_chat_tail.second");
        auto val_a = rd<uint32_t>(tail, f_first_tail);
        auto val_b = rd<uint32_t>(tail, f_second_tail);
        auto *pa = static_cast<int64_t *>(g_var("game.var.debug_command_point_a"));
        auto *pb = static_cast<int64_t *>(g_var("game.var.debug_command_point_b"));
        if (pa) *pa = val_a;
        if (pb) *pb = val_b;
    }

    /* Ordinary chat */
    if (subkind != D2rlChatKind) {
        intptr_t pkt_sz = g_const("game.const.server_chat_packet_size");
        std::vector<uint8_t> pkt(static_cast<size_t>(pkt_sz), 0);
        pkt[0] = static_cast<uint8_t>(
            g_const("game.const.packet_server_chat"));
        wr<uint8_t>(pkt.data(),
                    g_field("game.field.server_chat_packet.kind"),
                    static_cast<uint8_t>(
                        g_const("game.const.chat_kind_normal")));
        wr<uint8_t>(pkt.data(),
                    g_field("game.field.server_chat_packet.language"),
                    subkind);
        wr<int16_t>(pkt.data(),
                    g_field("game.field.server_chat_packet.unit_kind"),
                    sender_kind);
        wr<int32_t>(pkt.data(),
                    g_field("game.field.server_chat_packet.unit_id"),
                    sender_id);
        wr<uint8_t>(pkt.data(),
                    g_field("game.field.server_chat_packet.style"),
                    static_cast<uint8_t>(
                        g_const("game.const.chat_style_normal")));
        wr<uint8_t>(pkt.data(),
                    g_field("game.field.server_chat_packet.color"),
                    static_cast<uint8_t>(
                        g_const("game.const.chat_color_player")));

        intptr_t sender_max = g_const("game.const.server_chat_sender_max");
        intptr_t text_max   = g_const("game.const.server_chat_text_max");
        intptr_t f_sender   = g_field("game.field.server_chat_packet.sender");
        intptr_t f_text     = g_field("game.field.server_chat_packet.text");

        const char *cname = rd_str(client,
                                   g_field("game.field.client.name"));
        char *dst_sender = wr_str(pkt.data(), f_sender);
        std::strncpy(dst_sender, cname ? cname : "",
                     static_cast<size_t>(sender_max));
        dst_sender[sender_max] = '\0';

        char *dst_text = wr_str(pkt.data(), f_text);
        std::strncpy(dst_text, message,
                     static_cast<size_t>(text_max));
        dst_text[text_max] = '\0';

        auto bcast = reinterpret_cast<void (*)(void *, const uint8_t *)>(
            g_fn("game.fn.server_broadcast"));
        if (bcast) bcast(game, pkt.data());
        return 0;
    }

    /* D2RL console command */
    const char *p = message;
    while (*p == ' ' || *p == '=' || (*p >= 9 && *p <= 13)) ++p;
    if (!*p) return 0;
    const char *word_end = p;
    while (*word_end && *word_end != ' ' && *word_end != '=' &&
           !(*word_end >= 9 && *word_end <= 13))
        ++word_end;
    if (word_end == p) return 0;

    auto ctx_fn = reinterpret_cast<void *(*)()>(
        g_fn("game.fn.console_context"));
    if (!ctx_fn) return 0;
    void *ctx = ctx_fn();
    if (!ctx) return 0;

    auto classify = reinterpret_cast<int (*)(void *, const char *, void *)>(
        g_fn("core.console.classify_remote"));
    if (!classify) return 0;
    int cls = classify(ctx, message, client);

    auto send_reply = [&](const char *text) {
        if (!client) return;
        intptr_t pkt_sz = g_const("game.const.server_chat_packet_size");
        std::vector<uint8_t> rpkt(static_cast<size_t>(pkt_sz), 0);
        rpkt[0] = static_cast<uint8_t>(
            g_const("game.const.packet_server_chat"));
        wr<uint8_t>(rpkt.data(),
                    g_field("game.field.server_chat_packet.kind"),
                    static_cast<uint8_t>(D2rlChatKind));
        wr<uint8_t>(rpkt.data(),
                    g_field("game.field.server_chat_packet.language"), 0);
        wr<int16_t>(rpkt.data(),
                    g_field("game.field.server_chat_packet.unit_kind"),
                    sender_kind);
        wr<int32_t>(rpkt.data(),
                    g_field("game.field.server_chat_packet.unit_id"),
                    sender_id);
        wr<uint8_t>(rpkt.data(),
                    g_field("game.field.server_chat_packet.style"),
                    static_cast<uint8_t>(
                        g_const("game.const.chat_style_notice")));
        wr<uint8_t>(rpkt.data(),
                    g_field("game.field.server_chat_packet.color"),
                    static_cast<uint8_t>(
                        g_const("game.const.chat_color_notice")));

        intptr_t text_max = g_const("game.const.server_chat_text_max");
        char *s = wr_str(rpkt.data(),
                         g_field("game.field.server_chat_packet.sender"));
        std::strncpy(s, "D2RLoader", static_cast<size_t>(
            g_const("game.const.server_chat_sender_max")));
        s[g_const("game.const.server_chat_sender_max")] = '\0';

        char *t = wr_str(rpkt.data(),
                         g_field("game.field.server_chat_packet.text"));
        std::strncpy(t, text, static_cast<size_t>(text_max));
        t[text_max] = '\0';

        auto stc = reinterpret_cast<void (*)(void *, const uint8_t *)>(
            g_fn("game.fn.server_send_to_client"));
        if (stc) stc(client, rpkt.data());
    };

    switch (cls) {
    case OL_CR_CMD_NEEDS_OPERATOR: {
        auto isop = reinterpret_cast<bool (*)(void *)>(
            g_fn("core.console.is_operator"));
        if (isop && isop(client)) {
            auto rdc = reinterpret_cast<
                void (*)(void *, void *, const char *, void *)>(
                g_fn("game.fn.run_debug_command"));
            if (rdc)
                rdc(game, sender, message,
                    g_var("game.var.debug_command_argument"));
        } else {
            send_reply("Operator permission required.");
        }
        break;
    }
    case OL_CR_CMD_LOCAL_ONLY:
        send_reply("Command is local-only.");
        break;
    case OL_CR_CMD_HOST_ONLY:
        send_reply("Host permission required.");
        break;
    case OL_CR_CMD_OPERATOR_ONLY:
        send_reply("Operator permission required.");
        break;
    default:
        break;
    }
    return 0;
}

/* strncpy semantics (copy up to n bytes, zero-fill the rest) without the
 * restrict contract, so overlapping record fields stay well defined. */
static void copy_padded(char *dst, const char *src, size_t n) noexcept {
    const size_t len = strnlen(src, n);
    std::memmove(dst, src, len);
    std::memset(dst + len, 0, n - len);
}

/* §3.3  1013 ResolveSocialPlayerRecordName */
static void EXPORT_ResolveSocialPlayerRecordName(void *rec) noexcept {
    if (!rec) return;
    intptr_t f_name    = g_field("game.field.roster_record.name");
    intptr_t f_alt     = g_field("game.field.roster_record.alt_name");
    intptr_t f_social  = g_field("game.field.roster_record.social_name");
    intptr_t alt_max   = g_const("game.const.roster_alt_name_max");
    intptr_t soc_max   = g_const("game.const.roster_social_name_max");

    const char *alt = rd_str(rec, f_alt);
    if (!alt[0]) {
        const char *name = rd_str(rec, f_name);
        char *dst = wr_str(rec, f_alt);
        copy_padded(dst, name, static_cast<size_t>(alt_max));
        dst[alt_max] = '\0';
    }

    const char *social = rd_str(rec, f_social);
    if (!social[0]) {
        const char *name = rd_str(rec, f_name);
        char *dst = wr_str(rec, f_social);
        copy_padded(dst, name, static_cast<size_t>(soc_max));
        dst[soc_max] = '\0';
    }
}

/* §3.4  1015 DisplayServerChatMessage — HandleServerChat helper */
static bool HandleServerChat(const uint8_t *p, int64_t &result) {
    if (!p) return false;
    if (p[0] != static_cast<uint8_t>(g_const("game.const.packet_server_chat")))
        return false;

    intptr_t f_kind = g_field("game.field.server_chat_packet.kind");
    auto kind = rd<uint8_t>(p, f_kind);

    if (kind == D2rlChatKind) {
        const char *text = rd_str(p,
            g_field("game.field.server_chat_packet.text"));
        if (!text || !text[0]) return false;
        auto color = rd<uint8_t>(p,
            g_field("game.field.server_chat_packet.color"));
        int level = (color >= 1 && color <= 4) ? color : 1;
        auto app = reinterpret_cast<void (*)(const char *, int)>(
            g_fn("core.console.append"));
        if (app) app(text, level);
        result = 1;
        return true;
    }

    intptr_t chat_normal = g_const("game.const.chat_kind_normal");
    intptr_t ukind_player = g_const("game.const.unit_kind_player");
    auto pkt_ukind = rd<int16_t>(p,
        g_field("game.field.server_chat_packet.unit_kind"));

    if (kind == static_cast<uint8_t>(chat_normal) &&
        pkt_ukind == static_cast<int16_t>(ukind_player)) {

        const char *text = rd_str(p,
            g_field("game.field.server_chat_packet.text"));
        if (!text || !text[0]) return false;

        const char *name_src = rd_str(p,
            g_field("game.field.server_chat_packet.sender"));
        char name[256];
        size_t nlen = 0;
        if (name_src) {
            nlen = std::strlen(name_src);
            if (nlen >= sizeof(name)) nlen = sizeof(name) - 1;
            std::memcpy(name, name_src, nlen);
        }
        name[nlen] = '\0';

        const char *remainder = text;
        if (nlen > 0 && std::strncmp(text, name, nlen) == 0 &&
            text[nlen] == ':' && text[nlen + 1] == ' ' &&
            text[nlen + 2] != '\0') {
            remainder = text + nlen + 2;
        }
        if (!remainder[0]) return false;

        intptr_t line_max = g_const("game.const.chat_line_max");
        std::vector<char> line(static_cast<size_t>(line_max) + 1, 0);
        size_t pos = 0;

        auto append_ch = [&](char c) {
            if (static_cast<intptr_t>(pos) < line_max)
                line[pos++] = c;
        };
        auto append_str = [&](const char *s) {
            while (*s && static_cast<intptr_t>(pos) < line_max)
                line[pos++] = *s++;
        };

        if (name[0]) {
            append_ch(static_cast<char>(
                g_const("game.const.color_escape_name")));
            append_str(name);
            append_ch(':');
            append_ch(' ');
            append_ch(static_cast<char>(
                g_const("game.const.color_escape_text")));
        }
        append_str(remainder);
        line[pos] = '\0';

        auto cd_fn = reinterpret_cast<void *(*)()>(
            g_fn("game.fn.chat_data"));
        if (!cd_fn) return false;
        void *cd = cd_fn();
        if (!cd) return false;

        auto color = rd<uint8_t>(p,
            g_field("game.field.server_chat_packet.color"));
        if (!PushChatLine(cd, line.data(), std::strlen(line.data()),
                          line_max, color))
            return false;
        result = 1;
        return true;
    }

    return false;
}

static int64_t EXPORT_DisplayServerChatMessage(
    const uint8_t *packet) noexcept
{
    int64_t hr = 0;
    if (HandleServerChat(packet, hr)) return hr;
    auto orig = reinterpret_cast<int64_t (*)(const uint8_t *)>(
        g_fn("game.fn.orig_DisplayServerChatMessage"));
    return orig ? orig(packet) : 0;
}

/* §3.5  1016 PushChatEntry */
static void EXPORT_PushChatEntry(
    void *cd, void *text, int64_t color, int64_t /*channelFlags*/,
    int64_t extra1, int64_t extra2, int64_t extra3, int64_t extra4,
    int64_t extra5, uint8_t extra6) noexcept
{
    if (cd) wr<uint8_t>(cd, g_field("game.field.chat_data.dirty"), 1);

    auto orig = reinterpret_cast<
        void (*)(void *, void *, int64_t, int64_t,
                 int64_t, int64_t, int64_t, int64_t, int64_t, uint8_t)>(
        g_fn("game.fn.orig_PushChatEntry"));
    if (orig) orig(cd, text, color, 0, extra1, extra2, extra3, extra4,
                   extra5, extra6);

    if (text) {
        intptr_t f_len = g_field("game.field.chat_text.length");
        auto len = rd<int64_t>(text, f_len);
        if (len != 0) {
            s_chat_keep_visible = static_cast<int>(
                g_const("game.const.chat_keep_visible_frames"));
        }
    }
}

/* §3.6  1017 DisplayServerSystemMessage helpers */

static bool JoinLeave(const uint8_t *p, int64_t &result) {
    intptr_t f_kind   = g_field("game.field.system_packet.kind");
    intptr_t f_color  = g_field("game.field.system_packet.color");
    intptr_t f_uid    = g_field("game.field.system_packet.unit_id");
    intptr_t f_first  = g_field("game.field.system_packet.first");

    auto pk = rd<uint8_t>(p, f_kind);
    intptr_t join_k  = g_const("game.const.system_kind_join");
    intptr_t leave_k = g_const("game.const.system_kind_leave");
    if (pk != join_k && pk != leave_k) return false;

    auto first_val = rd<uint64_t>(p, f_first);
    if (first_val != 0) return false;

    auto uid = rd<uint32_t>(p, f_uid);
    bool is_join = (pk == join_k);

    if (uid == 0) {
        if (is_join) { result = 0; return true; }
        return false;
    }

    /* Local check */
    auto lps_fn = reinterpret_cast<int64_t (*)()>(
        g_fn("game.fn.local_player_slot"));
    intptr_t max_p = g_const("game.const.max_players");
    if (lps_fn) {
        int64_t slot = lps_fn();
        if (slot < max_p) {
            auto lpu_fn = reinterpret_cast<void *(*)(int64_t)>(
                g_fn("game.fn.local_player_unit"));
            if (lpu_fn) {
                void *lu = lpu_fn(slot);
                if (lu) {
                    auto lu_id = rd<uint32_t>(lu,
                        g_field("game.field.unit.id"));
                    if (lu_id == uid) { result = 0; return true; }
                }
            }
        }
    }

    auto frr = reinterpret_cast<void *(*)(uint32_t)>(
        g_fn("game.fn.find_roster_record"));
    if (!frr) return false;
    void *rec = frr(uid);
    if (!rec) return false;

    /* Get display name: try social_display_name first; then name, then alt */
    auto sdn = reinterpret_cast<const char *(*)(void *)>(
        g_fn("game.fn.social_display_name"));
    const char *dname = nullptr;
    if (sdn) {
        dname = sdn(rec);
        if (dname && !dname[0]) dname = nullptr;
    }
    if (!dname) {
        const char *n = rd_str(rec,
            g_field("game.field.roster_record.name"));
        if (n && n[0]) dname = n;
    }
    if (!dname) {
        const char *a = rd_str(rec,
            g_field("game.field.roster_record.alt_name"));
        if (a && a[0]) dname = a;
    }
    if (!dname) dname = "";

    intptr_t str_id = is_join
        ? g_const("game.const.string_player_joined")
        : g_const("game.const.string_player_left");
    auto loc_fn = reinterpret_cast<const char *(*)(intptr_t)>(
        g_fn("game.fn.localized_string"));
    const char *fmt = loc_fn ? loc_fn(str_id) : nullptr;

    if (dname[0] && fmt && fmt[0]) {
        intptr_t text_max = g_const("game.const.chat_text_max");
        std::vector<char> buf(static_cast<size_t>(text_max) + 1);
        std::snprintf(buf.data(), buf.size(), fmt, dname);
        buf[static_cast<size_t>(text_max)] = '\0';
        if (buf[0]) {
            auto clr = rd<uint8_t>(p, f_color);
            result = PushChatText(pk, clr, uid, buf.data());
            return true;
        }
    }

    result = 0;
    return true;
}

static bool SocialFormat(const uint8_t *p, int64_t &result) {
    intptr_t f_kind  = g_field("game.field.system_packet.kind");
    intptr_t f_color = g_field("game.field.system_packet.color");
    intptr_t f_uid   = g_field("game.field.system_packet.unit_id");
    intptr_t social_k= g_const("game.const.system_kind_social");

    auto pk = rd<uint8_t>(p, f_kind);
    if (pk != social_k) return false;

    auto smf = reinterpret_cast<
        bool (*)(const uint8_t *, char *, void *, void *)>(
        g_fn("game.fn.social_message_format"));
    if (!smf) return false;

    intptr_t text_max = g_const("game.const.chat_text_max");
    std::vector<char> fmt_buf(static_cast<size_t>(text_max) + 1, 0);
    struct Arg { uint64_t value; bool present; };
    Arg argA{}, argB{};

    bool ok = smf(p, fmt_buf.data(),
                  reinterpret_cast<void *>(&argA),
                  reinterpret_cast<void *>(&argB));

    auto uid = rd<uint32_t>(p, f_uid);

    auto frr = reinterpret_cast<void *(*)(uint32_t)>(
        g_fn("game.fn.find_roster_record"));

    auto name_for = [&](uint64_t v) -> const char * {
        if (uid != 0 && frr) {
            void *rec = frr(uid);
            if (rec) {
                const char *dn = DisplayName(rec);
                if (dn && dn[0]) return dn;
            }
        }
        return NameForIdentity(v);
    };

    const char *nameA = argA.present ? name_for(argA.value) : "";
    const char *nameB = argB.present ? name_for(argB.value) : "";

    if (!fmt_buf[0]) {
        if (!ok) { result = 0; return true; }
        return false;
    }

    std::vector<char> text_buf(static_cast<size_t>(text_max) + 1, 0);
    bool have_text = false;

    if (argA.present) {
        if (!nameA[0]) { /* fmt empty check applies */
            if (!ok) { result = 0; return true; }
            return false;
        }
        if (argB.present) {
            if (!nameB[0]) {
                if (!ok) { result = 0; return true; }
                return false;
            }
            std::snprintf(text_buf.data(), text_buf.size(),
                          fmt_buf.data(), nameA, nameB);
            have_text = text_buf[0] != '\0';
        } else {
            std::snprintf(text_buf.data(), text_buf.size(),
                          fmt_buf.data(), nameA);
            have_text = text_buf[0] != '\0';
        }
    } else {
        if (argB.present && nameB[0]) {
            std::snprintf(text_buf.data(), text_buf.size(),
                          fmt_buf.data(), "", nameB);
            have_text = text_buf[0] != '\0';
        } else if (!argB.present && !std::strstr(fmt_buf.data(), "%s")) {
            std::strncpy(text_buf.data(), fmt_buf.data(),
                         static_cast<size_t>(text_max));
            text_buf[static_cast<size_t>(text_max)] = '\0';
            have_text = text_buf[0] != '\0';
        }
    }

    if (have_text) {
        auto clr = rd<uint8_t>(p, f_color);
        result = PushChatText(pk, clr, uid, text_buf.data());
        return true;
    }

    if (!ok) { result = 0; return true; }
    return false;
}

static const uint8_t *Normalize(const uint8_t *p) {
    intptr_t f_kind  = g_field("game.field.system_packet.kind");
    intptr_t f_first = g_field("game.field.system_packet.first");
    intptr_t f_uid   = g_field("game.field.system_packet.unit_id");

    auto pk = rd<uint8_t>(p, f_kind);
    intptr_t join_k  = g_const("game.const.system_kind_join");
    intptr_t leave_k = g_const("game.const.system_kind_leave");
    if (pk != join_k && pk != leave_k) return p;

    auto first_val = rd<uint64_t>(p, f_first);
    if (first_val != 0) return p;

    auto uid = rd<uint32_t>(p, f_uid);

    /* Local check */
    auto lps_fn = reinterpret_cast<int64_t (*)()>(
        g_fn("game.fn.local_player_slot"));
    intptr_t max_p = g_const("game.const.max_players");
    if (lps_fn) {
        int64_t slot = lps_fn();
        if (slot < max_p) {
            auto lpu_fn = reinterpret_cast<void *(*)(int64_t)>(
                g_fn("game.fn.local_player_unit"));
            if (lpu_fn) {
                void *lu = lpu_fn(slot);
                if (lu) {
                    auto lu_id = rd<uint32_t>(lu,
                        g_field("game.field.unit.id"));
                    if (lu_id == uid) return nullptr;
                }
            }
        }
    }

    auto frr = reinterpret_cast<void *(*)(uint32_t)>(
        g_fn("game.fn.find_roster_record"));
    if (!frr) return p;
    void *rec = frr(uid);
    if (!rec) return p;

    static thread_local std::vector<uint8_t> norm_buf;
    intptr_t pkt_sz = g_const("game.const.system_packet_size");
    norm_buf.assign(p, p + static_cast<size_t>(pkt_sz));
    wr<uint64_t>(norm_buf.data(), f_first, TaggedSlot(uid));
    return norm_buf.data();
}

/* §3.6  1017 DisplayServerSystemMessage */
static int64_t EXPORT_DisplayServerSystemMessage(
    const uint8_t *packet) noexcept
{
    if (packet) {
        auto pk = rd<uint8_t>(packet,
            g_field("game.field.system_packet.kind"));
        intptr_t ra = g_const("game.const.system_kind_reload_a");
        intptr_t rb = g_const("game.const.system_kind_reload_b");
        if (pk == ra || pk == rb) {
            auto restart = reinterpret_cast<bool (*)()>(
                g_fn("core.reload.restart_active"));
            if (restart && restart()) return 0;
        }
    }

    int64_t jl_result = 0;
    if (JoinLeave(packet, jl_result)) return jl_result;

    int64_t sf_result = 0;
    if (SocialFormat(packet, sf_result)) return sf_result;

    const uint8_t *norm = Normalize(packet);
    if (!norm) return 0;

    auto orig = reinterpret_cast<int64_t (*)(const uint8_t *)>(
        g_fn("game.fn.orig_DisplayServerSystemMessage"));
    return orig ? orig(norm) : 0;
}

/* §3.7  1018 FindSocialPlayerRecordByAccountId */
static void *EXPORT_FindSocialPlayerRecordByAccountId(
    uint64_t identity) noexcept
{
    auto frr = reinterpret_cast<void *(*)(uint32_t)>(
        g_fn("game.fn.find_roster_record"));
    if (!frr) return nullptr;

    if (IsTagged(identity))
        return frr(static_cast<uint32_t>(identity & 0xFFFFFFFFu));
    if (identity >= 1 && identity < (1ULL << 32)) {
        void *r = frr(static_cast<uint32_t>(identity));
        if (r) return r;
    }
    return nullptr;
}

/* §3.8  1019 PushClientChatEntry */
static void EXPORT_PushClientChatEntry(
    void *fmt_obj, uint8_t color, int64_t /*pt1*/,
    void *arg1, void *arg2,
    void *s1, void *s2) noexcept
{
    using chat_abi::StringRecord;
    intptr_t f_arg_val  = g_field("game.field.chat_arg.value");
    intptr_t f_arg_pres = g_field("game.field.chat_arg.present");
    intptr_t f_os_owns  = g_field("game.field.owned_string.owns");

    intptr_t text_max = g_const("game.const.chat_text_max");
    bool success = false;
    std::vector<char> text_buf(static_cast<size_t>(text_max) + 1, 0);

    auto arg_text = [&](void *arg, void *s) -> const char * {
        if (arg) {
            bool pres = rd<bool>(arg, f_arg_pres);
            if (pres) {
                uint64_t val = rd<uint64_t>(arg, f_arg_val);
                const char *n = NameForIdentity(val);
                if (n && n[0]) return n;
            }
        }
        if (s) {
            const auto *str = static_cast<const StringRecord *>(s);
            if (rd<bool>(s, f_os_owns) && str->size != 0 && str->data)
                return str->data;
        }
        return "";
    };

    /* The format is a string record: a pointer to its text, then its length. */
    const auto *fmt = static_cast<const StringRecord *>(fmt_obj);
    if (fmt && fmt->size > 0) {
        const char *ftext = fmt->data ? fmt->data : "";

        bool a1p = arg1 && rd<bool>(arg1, f_arg_pres);
        bool a2p = arg2 && rd<bool>(arg2, f_arg_pres);
        const char *t1 = arg_text(arg1, s1);
        const char *t2 = arg_text(arg2, s2);

        if (a1p && a2p) {
            std::snprintf(text_buf.data(), text_buf.size(), ftext, t1, t2);
        } else if (a1p) {
            std::snprintf(text_buf.data(), text_buf.size(), ftext, t1);
        } else if (a2p) {
            std::snprintf(text_buf.data(), text_buf.size(), ftext, "", t2);
        } else {
            if (!std::strstr(ftext, "%s")) {
                size_t n = std::min(static_cast<size_t>(fmt->size),
                                    static_cast<size_t>(text_max));
                std::memcpy(text_buf.data(), ftext, n);
                text_buf[n] = '\0';
            } else {
                std::snprintf(text_buf.data(), text_buf.size(),
                              ftext, "", "");
            }
        }
        success = text_buf[0] != '\0';
    }

    if (success) {
        PushChatText(0, color, 0, text_buf.data());
    }

    if (arg1) wr<bool>(arg1, f_arg_pres, false);
    if (arg2) wr<bool>(arg2, f_arg_pres, false);

    /* A string the game marks not-owned (capacity bit 63) is never freed. */
    auto free_os = [&](void *s) {
        if (!s) return;
        bool owns = rd<bool>(s, f_os_owns);
        if (!owns) return;
        const auto *str = static_cast<const StringRecord *>(s);
        void *data = const_cast<char *>(str->data);
        if (str->capacity >= 0 && data) {
            auto alloc_fn = reinterpret_cast<void *(*)()>(
                g_fn("game.fn.default_allocator"));
            auto free_fn = reinterpret_cast<void (*)(void *, void *)>(
                g_fn("game.fn.allocator_free"));
            if (alloc_fn && free_fn) free_fn(alloc_fn(), data);
        }
        wr<bool>(s, f_os_owns, false);
    };
    free_os(s1);
    free_os(s2);
}

/* §3.9  1020 HandleClientEndGameCommand */
static int64_t EXPORT_HandleClientEndGameCommand(int32_t clientId) noexcept {
    auto orig = reinterpret_cast<int64_t (*)(int32_t)>(
        g_fn("game.fn.orig_HandleClientEndGameCommand"));
    if (clientId == 0)
        return orig ? orig(clientId) : 0;

    auto forget = reinterpret_cast<void (*)(int32_t)>(
        g_fn("core.plugins.forget_client"));
    if (forget) forget(clientId);

    int saved = t_current_client;
    t_current_client = clientId;
    int64_t r = orig ? orig(clientId) : 0;

    auto tef = reinterpret_cast<void (*)(int32_t)>(
        g_fn("core.tcpenv.forget_client"));
    if (tef) tef(clientId);

    t_current_client = saved;
    return r;
}

/* §3.10 1021 SendServerDisconnectCommandByClientId */
static int64_t EXPORT_SendServerDisconnectCommandByClientId(
    int32_t clientId) noexcept
{
    if (clientId == t_current_client && clientId != 0) {
        intptr_t pkt_sz = g_const("game.const.server_game_exit_size");
        std::vector<uint8_t> buf(static_cast<size_t>(pkt_sz), 0);
        buf[0] = static_cast<uint8_t>(
            g_const("game.const.packet_server_game_exit"));
        ServerSendRaw(clientId, buf.data(), buf.size());
        return 1;
    }
    auto orig = reinterpret_cast<int64_t (*)(int32_t)>(
        g_fn("game.fn.orig_SendServerDisconnectCommandByClientId"));
    return orig ? orig(clientId) : 0;
}

/* §3.11 1022 BeginActiveGameShutdown */
static int64_t EXPORT_BeginActiveGameShutdown() noexcept {
    if (!s_server_ending && TcpSessionLive()) {
        if (!LeavePending()) RequestLeave();
        return 0;
    }
    EndRecord("game shutdown started");
    auto orig = reinterpret_cast<int64_t (*)()>(
        g_fn("game.fn.orig_BeginActiveGameShutdown"));
    return RunShutdown([&]() -> int64_t {
        return orig ? orig() : 0;
    });
}

/* §3.12 1023 ReceiveServerEndGame */
static int64_t EXPORT_ReceiveServerEndGame(void *packet) noexcept {
    EndRecord(LeavePending()
        ? "leave request completed"
        : "server ended the game");

    auto pub = reinterpret_cast<void (*)()>(
        g_fn("core.plugins.publish_network_state"));
    if (pub) pub();

    if (!s_leave_requested) {
        s_server_ending = true;
        auto orig = reinterpret_cast<int64_t (*)(void *)>(
            g_fn("game.fn.orig_ReceiveServerEndGame"));
        int64_t r = orig ? orig(packet) : 0;
        // server_ending stays set: the original only picks the end screen, and the deferred 1022/1024 shutdown clears it.
        s_connecting       = false;
        s_active           = false;
        s_leave_requested  = false;
        s_leave_connection = nullptr;
        return r;
    }

    s_leave_requested  = false;
    s_leave_connection = nullptr;
    s_server_ending    = true;

    auto orig_bgas = reinterpret_cast<int64_t (*)()>(
        g_fn("game.fn.orig_BeginActiveGameShutdown"));
    return RunShutdown([&]() -> int64_t {
        return orig_bgas ? orig_bgas() : 0;
    });
}

/* §3.13 1024 RequestActiveGameShutdown */
static uint32_t EXPORT_RequestActiveGameShutdown() noexcept {
    if (!s_server_ending && TcpSessionLive()) {
        if (!LeavePending()) RequestLeave();
        return 1;
    }
    EndRecord("game shutdown requested");
    auto orig = reinterpret_cast<uint32_t (*)()>(
        g_fn("game.fn.orig_RequestActiveGameShutdown"));
    return RunShutdown([&]() -> uint32_t {
        return orig ? orig() : 0;
    });
}

/* §3.14 1030 AddPlayerToGame */
static uint32_t EXPORT_AddPlayerToGame(
    void *client, void *game, void *passthrough1) noexcept
{
    intptr_t f_cid_name = g_field("game.field.client.name");

    auto cid_fn = reinterpret_cast<int32_t (*)(void *)>(
        g_fn("game.fn.client_id"));

    if (!client) goto env_check;

    {
        auto forget = reinterpret_cast<void (*)(int32_t)>(
            g_fn("core.plugins.forget_client"));
        if (forget && cid_fn) forget(cid_fn(client));
    }

    if (!game) goto env_check;

    {
        auto saves_fn = reinterpret_cast<OlCrSaveSummary (*)(void *)>(
            g_fn("core.saves.summary"));
        OlCrSaveSummary sum{};
        if (saves_fn) sum = saves_fn(client);

        /* Duplicate name check */
        intptr_t f_first  = g_field("game.field.game.first_client");
        intptr_t f_next   = g_field("game.field.client.next");

        std::string own_name;
        if (sum.valid && sum.name && sum.name[0]) {
            own_name = sum.name;
        } else {
            own_name = PlayerUnitName(ClientPlayerUnit(client));
        }
        if (own_name.empty()) own_name = rd_str(client, f_cid_name);

        if (!own_name.empty()) {
            for (void *c = rd<void *>(game, f_first); c;
                 c = rd<void *>(c, f_next)) {
                if (c == client) continue;
                std::string other_name = PlayerUnitName(ClientPlayerUnit(c));
                if (other_name.empty()) other_name = rd_str(c, f_cid_name);
                if (other_name.empty()) continue;

                auto ci = [](unsigned char a, unsigned char b) {
                    if (a >= 'A' && a <= 'Z') a += 32;
                    if (b >= 'A' && b <= 'Z') b += 32;
                    return a == b;
                };
                const char *a = own_name.c_str();
                const char *b = other_name.c_str();
                bool match = true;
                while (*a && *b) {
                    if (!ci(static_cast<unsigned char>(*a),
                            static_cast<unsigned char>(*b))) {
                        match = false;
                        break;
                    }
                    ++a; ++b;
                }
                if (match && *a == *b) {
                    return static_cast<uint32_t>(
                        RejectAdmission(client, ErrDuplicateName));
                }
            }
        }

        /* Content tier and level */
        if (sum.valid) {
            intptr_t f_ct  = g_field("game.field.game.content_tier");
            int64_t game_ct = rd<uint8_t>(game, f_ct);

            if (sum.content_tier >= 0 && sum.content_tier != game_ct) {
                intptr_t ct_third = g_const("game.const.content_tier_third");
                intptr_t ct_exp   = g_const("game.const.content_tier_expansion");
                intptr_t ct_cla   = g_const("game.const.content_tier_classic");

                if (sum.content_tier == ct_third)
                    return static_cast<uint32_t>(
                        RejectAdmission(client, ErrContentTooNew));
                if (game_ct == ct_third)
                    return static_cast<uint32_t>(
                        RejectAdmission(client, ErrContentRequired));
                if (game_ct == ct_exp && sum.content_tier == ct_cla)
                    return static_cast<uint32_t>(RejectAdmission(client,
                        g_const("game.const.error_classic_in_expansion")));
                if (game_ct == ct_cla && sum.content_tier == ct_exp)
                    return static_cast<uint32_t>(RejectAdmission(client,
                        g_const("game.const.error_expansion_in_classic")));
            }

            intptr_t f_lb = g_field("game.field.game.level_base");
            intptr_t f_ls = g_field("game.field.game.level_spread");
            int32_t base   = rd<int8_t>(game, f_lb);
            int32_t spread = rd<uint8_t>(game, f_ls);
            intptr_t spread_none = g_const("game.const.level_spread_none");

            if (base >= 0 && spread != static_cast<int32_t>(spread_none) &&
                sum.level != 0) {
                int32_t diff = base - sum.level;
                if (diff < 0) diff = -diff;
                if (diff > spread) {
                    return static_cast<uint32_t>(
                        RejectAdmission(client, ErrLevelRange));
                }
            }
        }
    }

env_check:
    {
        auto admit = reinterpret_cast<bool (*)(void *, void *)>(
            g_fn("core.tcpenv.admit"));
        if (admit && !admit(client, game)) {
            if (client) {
                RejectAdmission(client, ErrEnvironment);
            }
            return static_cast<uint32_t>(ErrEnvironment);
        }
    }

    {
        auto orig = reinterpret_cast<
            uint32_t (*)(void *, void *, void *)>(
            g_fn("game.fn.orig_AddPlayerToGame"));
        uint32_t e = orig ? orig(client, game, passthrough1) : 0;
        if (e == 0) {
            if (client && cid_fn) {
                int32_t cid = cid_fn(client);
                if (cid != 0) {
                    auto pe = reinterpret_cast<
                        void (*)(void *, int)>(
                        g_fn("core.hosting.player_event"));
                    if (pe) pe(client, OL_CR_PLAYER_JOINED);
                }
            }
            return 0;
        }

        if (client) {
            int32_t cid = cid_fn ? cid_fn(client) : 0;
            SendServerError(cid, e);
            auto tef = reinterpret_cast<void (*)(int32_t)>(
                g_fn("core.tcpenv.forget_client"));
            if (tef) tef(cid);
        }
        return e;
    }
}

/* §3.15 1031 HandleServerControlPacket */
static int64_t EXPORT_HandleServerControlPacket(void *packet) noexcept {
    if (!packet) return 0;
    struct Span { const uint8_t *begin; const uint8_t *end; };
    intptr_t f_begin = g_field("game.field.byte_span.begin");
    intptr_t f_end   = g_field("game.field.byte_span.end");
    auto begin = rd<const uint8_t *>(packet, f_begin);
    auto end   = rd<const uint8_t *>(packet, f_end);
    if (!begin || !end || end <= begin) return 0;

    intptr_t err_opcode = g_const("game.const.packet_server_error");
    if (begin[0] != static_cast<uint8_t>(err_opcode)) {
        auto orig = reinterpret_cast<int64_t (*)(void *)>(
            g_fn("game.fn.orig_HandleServerControlPacket"));
        return orig ? orig(packet) : 0;
    }

    intptr_t err_pkt_sz = g_const("game.const.server_error_packet_size");
    int64_t error = 0;
    if (end - begin >= err_pkt_sz)
        error = rd<int32_t>(begin,
                            g_field("game.field.server_error_packet.error"));

    EndRecord("server error received");
    ClearTracker();

    auto hur = reinterpret_cast<void (*)()>(g_fn("core.hostui.reset"));
    if (hur) hur();
    auto pub = reinterpret_cast<void (*)()>(
        g_fn("core.plugins.publish_network_state"));
    if (pub) pub();
    auto ter = reinterpret_cast<void (*)()>(g_fn("core.tcpenv.reset"));
    if (ter) ter();

    int64_t screen = EndScreenFor(error);
    auto ces = reinterpret_cast<void (*)(int64_t)>(
        g_fn("game.fn.client_show_end_screen"));
    if (ces) ces(screen);
    return 0;
}

/* §3.16 Stat-packet senders (1035, 1036, 1037) */

static int64_t EXPORT_SendPlayerCommonStatChangeBig(
    void *conn, uint32_t life, uint32_t mana, uint32_t stamina,
    uint8_t lifeRegen, uint8_t manaRegen, uint16_t x, uint16_t y,
    uint8_t dx, uint8_t dy, uint32_t extra) noexcept
{
    int cap = static_cast<int>(g_const("game.const.stat_big_capacity_bits"));
    int w_vital = static_cast<int>(g_const("game.const.wide_stat_bits_vital"));
    int w_regen = static_cast<int>(g_const("game.const.wide_stat_bits_regen"));
    int w_coord = static_cast<int>(g_const("game.const.wide_stat_bits_coord"));
    int w_delta = static_cast<int>(g_const("game.const.wide_stat_bits_delta"));

    size_t buf_sz = 1 + (static_cast<size_t>(cap) + 7) / 8;
    std::vector<uint8_t> buf(buf_sz, 0);
    buf[0] = static_cast<uint8_t>(g_const("game.const.packet_stat_big"));

    int pos = 0;
    uint8_t *stream = buf.data() + 1;
    bool ok = true;
    ok = ok && bit_write(stream, cap, pos, life, w_vital);
    ok = ok && bit_write(stream, cap, pos, mana, w_vital);
    ok = ok && bit_write(stream, cap, pos, stamina, w_vital);
    ok = ok && bit_write(stream, cap, pos, lifeRegen, w_regen);
    ok = ok && bit_write(stream, cap, pos, manaRegen, w_regen);
    ok = ok && bit_write(stream, cap, pos, x, w_coord);
    ok = ok && bit_write(stream, cap, pos, y, w_coord);
    ok = ok && bit_write(stream, cap, pos, dx, w_delta);
    ok = ok && bit_write(stream, cap, pos, dy, w_delta);
    ok = ok && bit_write(stream, cap, pos, extra, w_vital);
    if (!ok) return 0;

    uint32_t len = 1 + (static_cast<uint32_t>(pos) + 7) / 8;
    auto cs = reinterpret_cast<int64_t (*)(void *, const uint8_t *, uint32_t)>(
        g_fn("game.fn.client_send"));
    return cs ? cs(conn, buf.data(), len) : 0;
}

static int64_t EXPORT_SendPlayerCommonStatChangeMedium(
    void *conn, uint32_t life, uint32_t mana, uint32_t stamina,
    uint16_t x, uint16_t y, uint8_t dx, uint8_t dy,
    uint32_t extra) noexcept
{
    int cap = static_cast<int>(g_const("game.const.stat_medium_capacity_bits"));
    int w_vital = static_cast<int>(g_const("game.const.wide_stat_bits_vital"));
    int w_coord = static_cast<int>(g_const("game.const.wide_stat_bits_coord"));
    int w_delta = static_cast<int>(g_const("game.const.wide_stat_bits_delta"));

    size_t buf_sz = 1 + (static_cast<size_t>(cap) + 7) / 8;
    std::vector<uint8_t> buf(buf_sz, 0);
    buf[0] = static_cast<uint8_t>(g_const("game.const.packet_stat_medium"));

    int pos = 0;
    uint8_t *stream = buf.data() + 1;
    bool ok = true;
    ok = ok && bit_write(stream, cap, pos, life, w_vital);
    ok = ok && bit_write(stream, cap, pos, mana, w_vital);
    ok = ok && bit_write(stream, cap, pos, stamina, w_vital);
    ok = ok && bit_write(stream, cap, pos, x, w_coord);
    ok = ok && bit_write(stream, cap, pos, y, w_coord);
    ok = ok && bit_write(stream, cap, pos, dx, w_delta);
    ok = ok && bit_write(stream, cap, pos, dy, w_delta);
    ok = ok && bit_write(stream, cap, pos, extra, w_vital);
    if (!ok) return 0;

    uint32_t len = 1 + (static_cast<uint32_t>(pos) + 7) / 8;
    auto cs = reinterpret_cast<int64_t (*)(void *, const uint8_t *, uint32_t)>(
        g_fn("game.fn.client_send"));
    return cs ? cs(conn, buf.data(), len) : 0;
}

static int64_t EXPORT_SendPlayerCommonStatChangeSmall(
    void *conn, uint32_t stamina, uint32_t x, uint16_t y,
    uint8_t dx, uint8_t dy) noexcept
{
    int cap = static_cast<int>(g_const("game.const.stat_small_capacity_bits"));
    int w_vital = static_cast<int>(g_const("game.const.wide_stat_bits_vital"));
    int w_coord = static_cast<int>(g_const("game.const.wide_stat_bits_coord"));
    int w_delta = static_cast<int>(g_const("game.const.wide_stat_bits_delta"));

    size_t buf_sz = 1 + (static_cast<size_t>(cap) + 7) / 8;
    std::vector<uint8_t> buf(buf_sz, 0);
    buf[0] = static_cast<uint8_t>(g_const("game.const.packet_stat_small"));

    uint32_t x_masked = x & ((1u << w_coord) - 1);

    int pos = 0;
    uint8_t *stream = buf.data() + 1;
    bool ok = true;
    ok = ok && bit_write(stream, cap, pos, stamina, w_vital);
    ok = ok && bit_write(stream, cap, pos, x_masked, w_coord);
    ok = ok && bit_write(stream, cap, pos, y, w_coord);
    ok = ok && bit_write(stream, cap, pos, dx, w_delta);
    ok = ok && bit_write(stream, cap, pos, dy, w_delta);
    if (!ok) return 0;

    uint32_t len = 1 + (static_cast<uint32_t>(pos) + 7) / 8;
    auto cs = reinterpret_cast<int64_t (*)(void *, const uint8_t *, uint32_t)>(
        g_fn("game.fn.client_send"));
    return cs ? cs(conn, buf.data(), len) : 0;
}

/* §3.16 Stat-packet receivers (1032, 1033, 1034) — shared helper */

static void receive_stat_common(const uint8_t *packet, uint8_t expected_opcode,
                                bool is_big, bool is_medium) noexcept {
    if (!packet || packet[0] != expected_opcode) return;

    int cap = 0;
    if (is_big)
        cap = static_cast<int>(g_const("game.const.stat_big_capacity_bits"));
    else if (is_medium)
        cap = static_cast<int>(g_const("game.const.stat_medium_capacity_bits"));
    else
        cap = static_cast<int>(g_const("game.const.stat_small_capacity_bits"));

    int w_vital = static_cast<int>(g_const("game.const.wide_stat_bits_vital"));
    int w_regen = static_cast<int>(g_const("game.const.wide_stat_bits_regen"));
    int w_coord = static_cast<int>(g_const("game.const.wide_stat_bits_coord"));
    int w_delta = static_cast<int>(g_const("game.const.wide_stat_bits_delta"));

    const uint8_t *stream = packet + 1;
    int pos = 0;
    uint32_t life = 0, mana = 0, stamina = 0;
    uint32_t lifeRegen = 0, manaRegen = 0;
    uint32_t x = 0, y = 0, dx = 0, dy = 0, extra = 0;

    if (is_big || is_medium) {
        if (!bit_read(stream, cap, pos, life, w_vital)) return;
        if (!bit_read(stream, cap, pos, mana, w_vital)) return;
        if (!bit_read(stream, cap, pos, stamina, w_vital)) return;
        if (is_big) {
            if (!bit_read(stream, cap, pos, lifeRegen, w_regen)) return;
            if (!bit_read(stream, cap, pos, manaRegen, w_regen)) return;
        }
    } else {
        if (!bit_read(stream, cap, pos, stamina, w_vital)) return;
    }
    if (!bit_read(stream, cap, pos, x, w_coord)) return;
    if (!bit_read(stream, cap, pos, y, w_coord)) return;
    if (!bit_read(stream, cap, pos, dx, w_delta)) return;
    if (!bit_read(stream, cap, pos, dy, w_delta)) return;
    if (is_big || is_medium) {
        if (!bit_read(stream, cap, pos, extra, w_vital)) return;
    }

    auto lps = reinterpret_cast<int64_t (*)()>(
        g_fn("game.fn.local_player_slot"));
    if (!lps) return;
    auto cpubs = reinterpret_cast<void *(*)(int64_t)>(
        g_fn("game.fn.client_player_unit_by_slot"));
    if (!cpubs) return;
    void *u = cpubs(lps());
    if (!u) return;

    SetUnitStatFn set_stat = g_set_unit_stat;
    int64_t scale = g_const("game.const.stat_fixed_point_scale");
    auto scaled = [scale](uint32_t v) { return static_cast<int32_t>(static_cast<int64_t>(v) * scale); };
    auto stat_id = [](const char *n) { return static_cast<uint32_t>(g_const(n)); };

    if (is_big || is_medium) {
        if (set_stat) {
            set_stat(u, stat_id("game.const.stat_life"), scaled(life), 0);
            set_stat(u, stat_id("game.const.stat_mana"), scaled(mana), 0);
            set_stat(u, stat_id("game.const.stat_stamina"), scaled(stamina), 0);
        }
        if (is_big && set_stat) {
            set_stat(u, stat_id("game.const.stat_life_regen"),
                     static_cast<int32_t>(lifeRegen), 0);
            set_stat(u, stat_id("game.const.stat_mana_regen"),
                     static_cast<int32_t>(manaRegen), 0);
        }
    } else {
        if (set_stat)
            set_stat(u, stat_id("game.const.stat_stamina"), scaled(stamina), 0);
    }

    intptr_t s_limit = g_const("game.const.signed_delta_limit");
    intptr_t c_wrap  = g_const("game.const.coord_wrap");
    uint32_t dw      = static_cast<uint32_t>(1) << w_delta;

    auto sx = [&](uint32_t d) -> int32_t {
        return (d <= static_cast<uint32_t>(s_limit))
            ? static_cast<int32_t>(d)
            : static_cast<int32_t>(d) - static_cast<int32_t>(dw);
    };

    uint32_t tx = (static_cast<uint32_t>(
        static_cast<int32_t>(x) + sx(dx)) +
        static_cast<uint32_t>(c_wrap)) % static_cast<uint32_t>(c_wrap);
    uint32_t ty = (static_cast<uint32_t>(
        static_cast<int32_t>(y) + sx(dy)) +
        static_cast<uint32_t>(c_wrap)) % static_cast<uint32_t>(c_wrap);

    auto uspt = reinterpret_cast<
        void (*)(void *, uint32_t, uint32_t, int32_t, uint32_t, uint32_t)>(
        g_fn("game.fn.unit_set_path_target"));
    if (uspt) uspt(u, x, y, 0, tx, ty);

    if (is_big || is_medium) {
        if (life != 0) {
            auto um = reinterpret_cast<int64_t (*)(void *)>(
                g_fn("game.fn.unit_mode"));
            intptr_t dead_m = g_const("game.const.player_mode_dead");
            if (um && um(u) == dead_m) {
                intptr_t rev_m = g_const("game.const.player_mode_revive");
                auto usm = reinterpret_cast<void (*)(void *, int64_t)>(
                    g_fn("game.fn.unit_set_mode"));
                auto ur = reinterpret_cast<void (*)(void *)>(
                    g_fn("game.fn.unit_refresh"));
                if (usm) usm(u, rev_m);
                if (ur) ur(u);
            }
        }
        intptr_t bias = g_const("game.const.stat_extra_bias");
        auto use = reinterpret_cast<void (*)(void *, int64_t)>(
            g_fn("game.fn.unit_set_extra"));
        if (use)
            use(u, static_cast<int64_t>(extra) + bias);
    }
}

static void EXPORT_ReceivePlayerCommonStatChangeBig(
    const uint8_t *packet) noexcept
{
    receive_stat_common(packet,
        static_cast<uint8_t>(g_const("game.const.packet_stat_big")),
        true, false);
}

static void EXPORT_ReceivePlayerCommonStatChangeMedium(
    const uint8_t *packet) noexcept
{
    receive_stat_common(packet,
        static_cast<uint8_t>(g_const("game.const.packet_stat_medium")),
        false, true);
}

static void EXPORT_ReceivePlayerCommonStatChangeSmall(
    const uint8_t *packet) noexcept
{
    receive_stat_common(packet,
        static_cast<uint8_t>(g_const("game.const.packet_stat_small")),
        false, false);
}

/* §3.17 1107 SendActiveGameSessionPacket */
static void AbortTcpSession() {
    ClearTracker();
    auto hur = reinterpret_cast<void (*)()>(g_fn("core.hostui.reset"));
    if (hur) hur();
    auto pub = reinterpret_cast<void (*)()>(
        g_fn("core.plugins.publish_network_state"));
    if (pub) pub();
    auto ter = reinterpret_cast<void (*)()>(g_fn("core.tcpenv.reset"));
    if (ter) ter();
    auto ces = reinterpret_cast<void (*)(int64_t)>(
        g_fn("game.fn.client_show_end_screen"));
    if (ces)
        ces(g_const("game.const.end_screen_environment"));
}

static int64_t EXPORT_SendActiveGameSessionPacket(
    void *session, void *packet) noexcept
{
    auto orig = reinterpret_cast<int64_t (*)(void *, void *)>(
        g_fn("game.fn.orig_SendActiveGameSessionPacket"));

    if (!session ||
        rd<int32_t>(session, g_field("game.field.session.kind")) !=
            g_const("game.const.session_kind_tcpip"))
        return orig ? orig(session, packet) : 0;

    intptr_t f_begin = g_field("game.field.byte_span.begin");
    intptr_t f_end   = g_field("game.field.byte_span.end");
    if (!packet) return orig ? orig(session, packet) : 0;
    auto begin = rd<const uint8_t *>(packet, f_begin);
    auto end   = rd<const uint8_t *>(packet, f_end);
    if (!begin || end <= begin) return orig ? orig(session, packet) : 0;

    uint8_t opcode = begin[0];
    intptr_t ping_op = g_const("game.const.client_opcode_ping");
    intptr_t init_op = g_const("game.const.client_opcode_init");
    if (opcode == static_cast<uint8_t>(ping_op) ||
        opcode == static_cast<uint8_t>(init_op))
        return orig ? orig(session, packet) : 0;

    intptr_t hs_op = g_const("game.const.client_opcode_handshake");
    if (opcode == static_cast<uint8_t>(hs_op)) {
        auto dcm = reinterpret_cast<bool (*)()>(
            g_fn("core.tcpenv.deliver_client_manifest"));
        if (!dcm || !dcm()) {
            AbortTcpSession();
            return 0;
        }
    }

    auto classify = reinterpret_cast<int (*)(void *)>(
        g_fn("core.tcpenv.classify_outgoing"));
    if (classify) {
        int cls = classify(packet);
        switch (cls) {
        case OL_CR_OUT_FORWARD:
            return orig ? orig(session, packet) : 0;
        case OL_CR_OUT_QUEUED:
            return 0;
        case OL_CR_OUT_NO_SESSION:
        case OL_CR_OUT_OVERFLOW:
            AbortTcpSession();
            return 0;
        }
    }
    return orig ? orig(session, packet) : 0;
}

/* §3.18 1110 UpdateClientsAndAutosave */
static void EXPORT_UpdateClientsAndAutosave(void *game) noexcept {
    auto tick = reinterpret_cast<void (*)(void *)>(
        g_fn("core.plugins.server_game_tick"));
    if (tick) tick(game);
    auto orig = reinterpret_cast<void (*)(void *)>(
        g_fn("game.fn.orig_UpdateClientsAndAutosave"));
    if (orig) orig(game);
    auto sync = reinterpret_cast<void (*)(void *)>(
        g_fn("core.hosting.sync_players"));
    if (sync) sync(game);
}

/* §3.19 Listener record, published whole under one lock */
static void StoreListener(int32_t state, uint16_t port, int32_t error) {
    std::lock_guard<std::mutex> lk(s_listener_mutex);
    s_listener = {state, port, error, s_listener.generation + 1};
}

extern "C" int32_t ol_compat_tcpip_listener_state(
    uint16_t *port, int32_t *error, uint32_t *generation) noexcept
{
    ListenerRecord rec;
    {
        std::lock_guard<std::mutex> lk(s_listener_mutex);
        rec = s_listener;
    }
    if (port) *port = rec.port;
    if (error) *error = rec.error;
    if (generation) *generation = rec.generation;
    return rec.state;
}

/* §3.19 1112 NotifyServerListenerReady */
static int64_t EXPORT_NotifyServerListenerReady(
    void *server, uint16_t boundPort) noexcept
{
    auto orig = reinterpret_cast<int64_t (*)(void *, uint16_t)>(
        g_fn("game.fn.orig_NotifyServerListenerReady"));
    int64_t r = orig ? orig(server, boundPort) : 0;
    auto plr = reinterpret_cast<void (*)(uint16_t)>(
        g_fn("core.portmap.listener_ready"));
    if (plr) plr(boundPort);
    auto hlr = reinterpret_cast<void (*)(uint16_t)>(
        g_fn("core.hosting.listener_ready"));
    if (hlr) hlr(boundPort);
    StoreListener(ListenerReady, boundPort, 0);
    return r;
}

/* §3.20 1113 NotifyServerListenerFailed */
static int64_t EXPORT_NotifyServerListenerFailed(
    void *server, void *error) noexcept
{
    auto orig = reinterpret_cast<int64_t (*)(void *, void *)>(
        g_fn("game.fn.orig_NotifyServerListenerFailed"));
    int64_t r = orig ? orig(server, error) : 0;

    auto hs = reinterpret_cast<void (*)()>(g_fn("core.hosting.stop"));
    if (hs) hs();
    auto hlsc = reinterpret_cast<void (*)()>(
        g_fn("core.hostlaunch.stop_and_clear"));
    if (hlsc) hlsc();
    auto ter = reinterpret_cast<void (*)()>(g_fn("core.tcpenv.reset"));
    if (ter) ter();
    auto pi = reinterpret_cast<void (*)()>(g_fn("core.portmap.invalidate"));
    if (pi) pi();
    int32_t code = 0;
    if (error && ol_cr_bindings_is_bound(g_bindings, "game.field.listener_error.code", OL_CR_BIND_FIELD))
        code = rd<int32_t>(error, g_field("game.field.listener_error.code"));
    StoreListener(ListenerFailed, 0, code);
    return r;
}

/* §3.21 1114 StopServerPacketQueueManager */
static void EXPORT_StopServerPacketQueueManager(void *manager) noexcept {
    auto hs = reinterpret_cast<void (*)()>(g_fn("core.hosting.stop"));
    if (hs) hs();
    auto hlsc = reinterpret_cast<void (*)()>(
        g_fn("core.hostlaunch.stop_and_clear"));
    if (hlsc) hlsc();
    auto pr = reinterpret_cast<void (*)()>(g_fn("core.portmap.release"));
    if (pr) pr();
    auto orig = reinterpret_cast<void (*)(void *)>(
        g_fn("game.fn.orig_StopServerPacketQueueManager"));
    if (orig) orig(manager);
}

/* §3.22 1121 ToggleServerOverlay */
static bool EXPORT_ToggleServerOverlay() noexcept {
    auto dmd = reinterpret_cast<bool (*)()>(
        g_fn("core.debug.mod_disabled_debug"));
    if (dmd && dmd()) return false;

    auto *vis = static_cast<int32_t *>(
        g_var("game.var.server_overlay_visible"));
    auto *lck = static_cast<bool *>(
        g_var("game.var.server_overlay_locked"));
    if (!vis) return false;
    if (lck && *lck) return false;

    *vis = (*vis != 0) ? 0 : 1;
    return *vis == 1;
}

/* §3.23 1134 SendClientGameplayPacket */
static void EXPORT_SendClientGameplayPacket(
    const uint8_t *packet, uint32_t size) noexcept
{
    if (!packet || size < 1) return;

    intptr_t single_max = g_const("game.const.packet_single_max");
    intptr_t large_lim  = g_const("game.const.packet_large_limit");
    bool is_valid = false;

    if (size <= static_cast<uint32_t>(single_max)) {
        is_valid = true;
    } else if (size < static_cast<uint32_t>(large_lim)) {
        auto opcodes_ptr = reinterpret_cast<const uint8_t *>(
            g_const("game.const.large_packet_opcodes"));
        bool opcode_ok = false;
        if (opcodes_ptr) {
            for (const uint8_t *o = opcodes_ptr; *o; ++o) {
                if (*o == packet[0]) { opcode_ok = true; break; }
            }
        }
        if (opcode_ok) {
            auto dpl = reinterpret_cast<uint32_t (*)(const uint8_t *)>(
                g_fn("game.fn.declared_packet_length"));
            if (dpl && dpl(packet) == size) is_valid = true;
        }
    }
    if (!is_valid) return;

    auto cf = reinterpret_cast<int64_t (*)()>(g_fn("game.fn.client_frame"));
    int64_t frame = cf ? cf() : 0;

    intptr_t never_dd = g_const("game.const.client_opcode_never_dedupe");
    if (s_last_sent.valid && frame == s_last_sent.frame &&
        packet[0] != static_cast<uint8_t>(never_dd) &&
        s_last_sent.bytes.size() == size &&
        std::memcmp(s_last_sent.bytes.data(), packet, size) == 0) {
        return;
    }

    s_last_sent.bytes.assign(packet, packet + size);
    s_last_sent.frame = frame;
    s_last_sent.valid = true;

    auto bcs = reinterpret_cast<void (*)(uint8_t)>(
        g_fn("game.fn.before_client_send"));
    if (bcs) bcs(packet[0]);

    if (size <= static_cast<uint32_t>(single_max)) {
        auto csp = reinterpret_cast<void (*)(const uint8_t *, uint32_t)>(
            g_fn("game.fn.client_send_packet"));
        if (csp) csp(packet, size);
    } else {
        intptr_t sync_lim = g_const("game.const.client_opcode_sync_limit");
        if (packet[0] < static_cast<uint8_t>(sync_lim)) {
            int32_t sv = 0;
            auto csv = reinterpret_cast<bool (*)(int32_t *)>(
                g_fn("game.fn.client_sync_value"));
            if (csv && csv(&sv)) {
                intptr_t sync_sz = g_const("game.const.sync_packet_size");
                std::vector<uint8_t> spkt(static_cast<size_t>(sync_sz), 0);
                spkt[0] = static_cast<uint8_t>(
                    g_const("game.const.client_opcode_sync"));
                wr<int32_t>(spkt.data(),
                    g_field("game.field.sync_packet.value"), sv);

                /* Send through 1107 with active_session */
                void *ses = g_var("game.var.active_session");

                /* Build a ByteSpan for the sync packet */
                intptr_t f_begin = g_field("game.field.byte_span.begin");
                intptr_t f_end   = g_field("game.field.byte_span.end");
                uint8_t span_buf[64] = {};
                wr<const uint8_t *>(span_buf, f_begin, spkt.data());
                wr<const uint8_t *>(span_buf, f_end,
                                    spkt.data() + spkt.size());
                EXPORT_SendActiveGameSessionPacket(ses, span_buf);
            }
        }
        auto cslg = reinterpret_cast<bool (*)(const uint8_t *, uint32_t)>(
            g_fn("core.channel.send_large_gameplay_packet"));
        if (cslg) {
            if (!cslg(packet, size)) {
                /* log failure — non-normative */
            }
        }
    }

    auto acs = reinterpret_cast<void (*)(uint8_t, uint32_t)>(
        g_fn("game.fn.after_client_send"));
    if (acs) acs(packet[0], size);
}

/* §3.24 1143 ProcessTcpSocketPendingReadsSynchronized */
static int64_t EXPORT_ProcessTcpSocketPendingReadsSynchronized(
    void *cb) noexcept
{
    auto orig = reinterpret_cast<int64_t (*)(void *)>(
        g_fn("game.fn.orig_ProcessTcpSocketPendingReadsSynchronized"));
    if (!TcpReadRetentionBound()) return orig ? orig(cb) : 0;
    if (!cb) return 0;
    uintptr_t key = reinterpret_cast<uintptr_t>(cb);
    void *w = nullptr;
    {
        std::lock_guard<std::mutex> lk(s_registry_mutex);
        w = RegistryLookup(key);
    }
    if (!w) return 0;

    auto wl = reinterpret_cast<void *(*)(void *)>(
        g_fn("game.fn.weak_lock"));
    void *owner = wl ? wl(w) : nullptr;
    if (!owner) return 0;

    intptr_t f_target = g_field("game.field.socket_callback.target");
    intptr_t f_anchor = g_field("game.field.tcp_socket.read_anchor");
    intptr_t f_lock   = g_field("game.field.tcp_socket.lock");

    void *t = rd<void *>(cb, f_target);
    void *anchor = static_cast<uint8_t *>(owner) + f_anchor;
    if (!owner || anchor != t) {
        auto sr = reinterpret_cast<void (*)(void *)>(
            g_fn("game.fn.strong_release"));
        if (sr) sr(owner);
        return 0;
    }

    void *lock_ptr = static_cast<uint8_t *>(owner) + f_lock;
    auto le = reinterpret_cast<void (*)(void *)>(g_fn("game.fn.lock_enter"));
    auto ll = reinterpret_cast<void (*)(void *)>(g_fn("game.fn.lock_leave"));
    if (le) le(lock_ptr);

    int64_t r = orig ? orig(cb) : 0;

    if (ll) ll(lock_ptr);
    auto sr = reinterpret_cast<void (*)(void *)>(
        g_fn("game.fn.strong_release"));
    if (sr) sr(owner);
    return r;
}

/* §3.25 1148 DestroyTcpSocketPendingReadCallbackRetained */
static void EXPORT_DestroyTcpSocketPendingReadCallbackRetained(
    void *cb, uint8_t flag) noexcept
{
    auto orig = reinterpret_cast<void (*)(void *, uint8_t)>(
        g_fn("game.fn.orig_DestroyTcpSocketPendingReadCallbackRetained"));
    if (!TcpReadRetentionBound()) {
        if (orig) orig(cb, flag);
        return;
    }
    if (cb) RegistryErase(reinterpret_cast<uintptr_t>(cb));
    if (orig) orig(cb, flag);
}

/* §3.26 1149 MoveTcpSocketPendingReadCallbackRetained */
static int64_t EXPORT_MoveTcpSocketPendingReadCallbackRetained(
    void *src, void *dst) noexcept
{
    auto orig = reinterpret_cast<int64_t (*)(void *, void *)>(
        g_fn("game.fn.orig_MoveTcpSocketPendingReadCallbackRetained"));
    int64_t r = orig ? orig(src, dst) : 0;
    if (!TcpReadRetentionBound()) return r;

    if (!dst) return r;
    if (r == 0) return 0;

    intptr_t f_target = g_field("game.field.socket_callback.target");

    if (!src) {
        wr<void *>(dst, f_target, nullptr);
        return r;
    }

    uintptr_t src_key = reinterpret_cast<uintptr_t>(src);
    uintptr_t dst_key = reinterpret_cast<uintptr_t>(dst);

    if (src == dst) {
        std::lock_guard<std::mutex> lk(s_registry_mutex);
        if (RegistryLookup(src_key)) return r;
        /* fall through to resolve */
    } else {
        std::lock_guard<std::mutex> lk(s_registry_mutex);
        void *existing = RegistryLookup(src_key);
        if (existing) {
            /* Move: store in dst, erase src — single critical section */
            auto it = s_registry.find(dst_key);
            if (it != s_registry.end()) {
                auto rel = reinterpret_cast<void (*)(void *)>(
                    g_fn("game.fn.weak_release"));
                if (rel) rel(it->second);
                it->second = existing;
            } else {
                s_registry[dst_key] = existing;
            }
            s_registry.erase(src_key);
            return r;
        }
    }

    void *w = ResolveFromCallback(src);
    if (!w) {
        wr<void *>(dst, f_target, nullptr);
    } else if (!RegistryStore(dst_key, w)) {
        wr<void *>(dst, f_target, nullptr);
    }
    return r;
}

/* §3.27 1150 CopyTcpSocketPendingReadCallbackRetained */
static int64_t EXPORT_CopyTcpSocketPendingReadCallbackRetained(
    void *src, void *dst) noexcept
{
    auto orig = reinterpret_cast<int64_t (*)(void *, void *)>(
        g_fn("game.fn.orig_CopyTcpSocketPendingReadCallbackRetained"));
    int64_t r = orig ? orig(src, dst) : 0;
    if (!TcpReadRetentionBound()) return r;

    if (!dst) return r;
    if (r == 0) return 0;

    intptr_t f_target = g_field("game.field.socket_callback.target");
    void *w = ResolveFromCallback(src);
    if (!w || !RegistryStore(reinterpret_cast<uintptr_t>(dst), w)) {
        wr<void *>(dst, f_target, nullptr);
    }
    return r;
}

/* §3.28 1357 RemoveClientFromGame */
static void EXPORT_RemoveClientFromGame(
    void *game, int32_t clientId,
    int64_t passthrough1, int64_t passthrough2) noexcept
{
    if (clientId != 0) {
        auto fc = reinterpret_cast<void *(*)(int32_t)>(
            g_fn("game.fn.find_client"));
        if (fc) {
            void *c = fc(clientId);
            if (c &&
                rd<void *>(c, g_field("game.field.client.game")) == game &&
                rd<void *>(c, g_field("game.field.client.player_unit")) &&
                true) {
                auto admitted = reinterpret_cast<bool (*)(void *)>(
                    g_fn("core.tcpenv.is_admitted"));
                if (admitted && admitted(c)) {
                    auto pe = reinterpret_cast<void (*)(void *, int)>(
                        g_fn("core.hosting.player_event"));
                    if (pe) pe(c, OL_CR_PLAYER_LEFT);
                }
            }
        }
    }
    auto orig = reinterpret_cast<
        void (*)(void *, int32_t, int64_t, int64_t)>(
        g_fn("game.fn.orig_RemoveClientFromGame"));
    if (orig) orig(game, clientId, passthrough1, passthrough2);
}

/* §3.29 1358 ResetPacketStreamParser */
static bool EXPORT_ResetPacketStreamParser(void *reader) noexcept {
    if (reader) {
        intptr_t f_state   = g_field("game.field.packet_reader.state");
        intptr_t f_pending = g_field("game.field.packet_reader.pending");
        intptr_t stopping  = g_const("game.const.reader_state_stopping");

        auto st  = rd<int32_t>(reader, f_state);
        auto pen = rd<int32_t>(reader, f_pending);

        if (st == stopping && pen == 0) {
            auto tr = reinterpret_cast<void *(*)(void *)>(
                g_fn("core.packets.thread_record"));
            if (tr) {
                void *rec = tr(reader);
                if (rec) {
                    auto lrs = reinterpret_cast<void (*)(void *)>(
                        g_fn("core.packets.log_reader_stop"));
                    if (lrs) lrs(rec);
                }
            }
        }
    }
    auto orig = reinterpret_cast<bool (*)(void *)>(
        g_fn("game.fn.orig_ResetPacketStreamParser"));
    return orig && orig(reader);
}

/* ═══════════════════════════════════════════════════════════════════════
 *  Registration and reset
 * ═══════════════════════════════════════════════════════════════════════ */

static void reset_state() {
    s_connecting      = false;
    s_active          = false;
    s_leave_requested = false;
    s_leave_connection = nullptr;
    s_server_ending   = false;
    {
        std::lock_guard<std::mutex> lk(s_listener_mutex);
        s_listener = {};
    }
    t_current_client  = 0;
    t_shutdown_depth  = 0;
    s_last_sent       = {};
    s_chat_keep_visible = 0;
    {
        std::lock_guard<std::mutex> lk(s_registry_mutex);
        auto rel = reinterpret_cast<void (*)(void *)>(
            g_bindings ? g_fn("game.fn.weak_release") : nullptr);
        for (auto &[k, v] : s_registry) {
            if (rel && v) rel(v);
        }
        s_registry.clear();
    }
}

void ol_cr_network_reset() { reset_state(); }

void ol_cr_network_clear_end_game() {
    s_leave_requested  = false;
    s_leave_connection = nullptr;
    s_server_ending    = false;
}

bool ol_cr_register_network(ol_cr_export_table_t *exports,
                            const ol_cr_bindings_t *bindings) {
    if (!exports || !bindings) return false;
    g_bindings = bindings;
    reset_state();
    // The game's own set-stat entry is a thunk into this export, so take it from the table.
    g_set_unit_stat = reinterpret_cast<SetUnitStatFn>(
        ol_cr_export_table_find_by_ordinal(exports, SetUnitStatOrdinal));

#define REG(ord, name, fn) \
    ol_cr_export_table_register(exports, ord, name, \
        reinterpret_cast<void (*)(void)>(fn))

    REG(1001, "ProcessReauthentication",
        &EXPORT_ProcessReauthentication);
    REG(1012, "HandleClientChatMessage",
        &EXPORT_HandleClientChatMessage);
    REG(1013, "ResolveSocialPlayerRecordName",
        &EXPORT_ResolveSocialPlayerRecordName);
    REG(1015, "DisplayServerChatMessage",
        &EXPORT_DisplayServerChatMessage);
    REG(1016, "PushChatEntry",
        &EXPORT_PushChatEntry);
    REG(1017, "DisplayServerSystemMessage",
        &EXPORT_DisplayServerSystemMessage);
    REG(1018, "FindSocialPlayerRecordByAccountId",
        &EXPORT_FindSocialPlayerRecordByAccountId);
    REG(1019, "PushClientChatEntry",
        &EXPORT_PushClientChatEntry);
    REG(1020, "HandleClientEndGameCommand",
        &EXPORT_HandleClientEndGameCommand);
    REG(1021, "SendServerDisconnectCommandByClientId",
        &EXPORT_SendServerDisconnectCommandByClientId);
    REG(1022, "BeginActiveGameShutdown",
        &EXPORT_BeginActiveGameShutdown);
    REG(1023, "ReceiveServerEndGame",
        &EXPORT_ReceiveServerEndGame);
    REG(1024, "RequestActiveGameShutdown",
        &EXPORT_RequestActiveGameShutdown);
    REG(1030, "AddPlayerToGame",
        &EXPORT_AddPlayerToGame);
    REG(1031, "HandleServerControlPacket",
        &EXPORT_HandleServerControlPacket);
    REG(1032, "ReceivePlayerCommonStatChangeBig",
        &EXPORT_ReceivePlayerCommonStatChangeBig);
    REG(1033, "ReceivePlayerCommonStatChangeMedium",
        &EXPORT_ReceivePlayerCommonStatChangeMedium);
    REG(1034, "ReceivePlayerCommonStatChangeSmall",
        &EXPORT_ReceivePlayerCommonStatChangeSmall);
    REG(1035, "SendPlayerCommonStatChangeBig",
        &EXPORT_SendPlayerCommonStatChangeBig);
    REG(1036, "SendPlayerCommonStatChangeMedium",
        &EXPORT_SendPlayerCommonStatChangeMedium);
    REG(1037, "SendPlayerCommonStatChangeSmall",
        &EXPORT_SendPlayerCommonStatChangeSmall);
    REG(1107, "SendActiveGameSessionPacket",
        &EXPORT_SendActiveGameSessionPacket);
    REG(1110, "UpdateClientsAndAutosave",
        &EXPORT_UpdateClientsAndAutosave);
    REG(1112, "NotifyServerListenerReady",
        &EXPORT_NotifyServerListenerReady);
    REG(1113, "NotifyServerListenerFailed",
        &EXPORT_NotifyServerListenerFailed);
    REG(1114, "StopServerPacketQueueManager",
        &EXPORT_StopServerPacketQueueManager);
    REG(1121, "ToggleServerOverlay",
        &EXPORT_ToggleServerOverlay);
    static_assert(std::is_same_v<decltype(&EXPORT_SendClientGameplayPacket),
                                 void (*)(const uint8_t*, uint32_t) noexcept>,
                  "1134 must keep the game routine's void(const uint8_t*, uint32_t) prototype");
    REG(1134, "SendClientGameplayPacket",
        &EXPORT_SendClientGameplayPacket);
    REG(1143, "ProcessTcpSocketPendingReadsSynchronized",
        &EXPORT_ProcessTcpSocketPendingReadsSynchronized);
    REG(1148, "DestroyTcpSocketPendingReadCallbackRetained",
        &EXPORT_DestroyTcpSocketPendingReadCallbackRetained);
    REG(1149, "MoveTcpSocketPendingReadCallbackRetained",
        &EXPORT_MoveTcpSocketPendingReadCallbackRetained);
    REG(1150, "CopyTcpSocketPendingReadCallbackRetained",
        &EXPORT_CopyTcpSocketPendingReadCallbackRetained);
    REG(1357, "RemoveClientFromGame",
        &EXPORT_RemoveClientFromGame);
    static_assert(std::is_same_v<decltype(&EXPORT_ResetPacketStreamParser),
                                 bool (*)(void*) noexcept>,
                  "1358 returns the game routine's bool, which one game site tests in al");
    REG(1358, "ResetPacketStreamParser",
        &EXPORT_ResetPacketStreamParser);

#undef REG
    return true;
}
