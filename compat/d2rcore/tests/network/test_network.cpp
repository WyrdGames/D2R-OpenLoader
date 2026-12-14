/*
 * test_network.cpp — All synthetic test vectors for group 10 (network).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "cr_harness.hpp"
#include "network.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

using namespace cr_test;

/* ═══════════════════════════════════════════════════════════════════════
 *  Fake constants — every value is unique and arbitrary
 * ═══════════════════════════════════════════════════════════════════════ */

static constexpr uint8_t  OPCODE_CLIENT_CHAT       = 0x15;
static constexpr uint8_t  OPCODE_SERVER_CHAT       = 0x26;
static constexpr uint8_t  OPCODE_SERVER_ERROR      = 0x37;
static constexpr uint8_t  OPCODE_SERVER_GAME_EXIT  = 0x38;
static constexpr uint8_t  OPCODE_STAT_BIG          = 0x41;
static constexpr uint8_t  OPCODE_STAT_MEDIUM       = 0x42;
static constexpr uint8_t  OPCODE_STAT_SMALL        = 0x43;
static constexpr uint8_t  OPCODE_PING              = 0x50;
static constexpr uint8_t  OPCODE_INIT              = 0x51;
static constexpr uint8_t  OPCODE_HANDSHAKE         = 0x52;
static constexpr uint8_t  OPCODE_SYNC              = 0x53;
static constexpr uint8_t  OPCODE_NEVER_DEDUPE      = 0x54;

static constexpr int64_t  SESSION_KIND_TCPIP = 77;
static constexpr int64_t  CHAT_KIND_NORMAL   = 1;
static constexpr int64_t  CHAT_STYLE_NORMAL  = 10;
static constexpr int64_t  CHAT_STYLE_NOTICE  = 11;
static constexpr int64_t  CHAT_COLOR_PLAYER  = 20;
static constexpr int64_t  CHAT_COLOR_NOTICE  = 21;
static constexpr int64_t  CHAT_KEEP_FRAMES   = 1200;
static constexpr int64_t  CHAT_TEXT_MAX       = 200;
static constexpr int64_t  CHAT_LINE_MAX       = 240;
static constexpr int64_t  SENDER_MAX         = 15;
static constexpr int64_t  TEXT_MAX            = 100;
static constexpr int64_t  ALT_NAME_MAX       = 15;
static constexpr int64_t  SOCIAL_NAME_MAX    = 15;
static constexpr int64_t  UNIT_NAME_MAX      = 15;
static constexpr int64_t  MAX_PLAYERS        = 8;
static constexpr int64_t  UNIT_KIND_PLAYER   = 0;

static constexpr int64_t  SYSTEM_KIND_JOIN   = 30;
static constexpr int64_t  SYSTEM_KIND_LEAVE  = 31;
static constexpr int64_t  SYSTEM_KIND_SOCIAL = 32;
static constexpr int64_t  SYSTEM_KIND_RELOAD_A = 33;
static constexpr int64_t  SYSTEM_KIND_RELOAD_B = 34;
static constexpr int64_t  STRING_JOINED      = 500;
static constexpr int64_t  STRING_LEFT        = 501;

static constexpr int64_t  CT_CLASSIC   = 0;
static constexpr int64_t  CT_EXPANSION = 1;
static constexpr int64_t  CT_THIRD     = 2;
static constexpr int64_t  LEVEL_SPREAD_NONE = 0xff;

static constexpr int64_t  ES_DUP_NAME    = 90;
static constexpr int64_t  ES_CONTENT_NEW = 91;
static constexpr int64_t  ES_CONTENT_REQ = 92;
static constexpr int64_t  ES_ENVIRONMENT = 93;
static constexpr int64_t  ES_LEVEL_RANGE = 94;
static constexpr int64_t  ES_GENERIC     = 95;

static constexpr int64_t  ERR_CLASSIC_EXP = 1001;
static constexpr int64_t  ERR_EXP_CLASSIC = 1002;

static constexpr int64_t  STAT_LIFE      = 60;
static constexpr int64_t  STAT_MANA      = 61;
static constexpr int64_t  STAT_STAMINA   = 62;
static constexpr int64_t  STAT_LIFE_REG  = 63;
static constexpr int64_t  STAT_MANA_REG  = 64;
static constexpr int64_t  MODE_DEAD      = 12;
static constexpr int64_t  MODE_REVIVE    = 13;

static constexpr int64_t  READER_STOPPING = 44;

static constexpr char     ESC_NAME = '\x01';
static constexpr char     ESC_TEXT = '\x02';

/* Error-end-screen map */
struct MapEntry { int64_t err; int64_t scr; };
static MapEntry g_err_map[] = { {17, 96}, {0, 0} };

/* Large packet opcodes */
static uint8_t g_large_opcodes[] = { 0x70, 0x71, 0 };

/* ═══════════════════════════════════════════════════════════════════════
 *  Fake object layouts — using offsetof for precise field offsets
 * ═══════════════════════════════════════════════════════════════════════ */

#pragma pack(push, 1)

struct FakeSession {
    int32_t kind;
    int32_t id;
    void   *connection;
};

struct FakeClient {
    FakeClient *next;
    void       *player_unit;
    int16_t     unit_kind;
    int32_t     unit_id;
    char        name[32];
    void       *game;
};

struct FakeUnit {
    int16_t kind;
    int32_t id;
    void   *data;
};

/* The player's name sits inline at the start of the player data, exactly UNIT_NAME_MAX bytes with no guaranteed terminator. */
struct FakePlayerData {
    char name[UNIT_NAME_MAX];
};

struct FakeListenerError {
    const char *text;
    int32_t     code;
};

struct FakeSpan {
    const uint8_t *begin;
    const uint8_t *end;
};

struct FakeGame {
    FakeClient *first_client;
    int8_t      level_base;
    uint8_t     level_spread;
    uint8_t     pad_a[2];
    uint8_t     content_tier;
    uint8_t     pad_b[7];
};

struct FakeRosterRecord {
    char name[32];
    char alt_name[32];
    char social_name[32];
};

/* The dirty flag is one byte; the bytes after it belong to other fields
 * and must not change. */
struct FakeChatData {
    uint8_t dirty;
    uint8_t neighbour[7];
};

/* The game's string record: {data, size, capacity}. */
struct FakeChatText {
    const char *data;
    int64_t     length;
    int64_t     capacity;
};

struct FakeInlineRecord {
    int64_t  kind;
    uint8_t *data;
    int64_t  size;
    int64_t  capacity;
};

struct FakeZeroRecord {
    uint64_t a;
    uint64_t b;
};

/* What the last chat push received, checked field by field. */
struct PushShape {
    int64_t text_size = -1;
    int64_t text_capacity = 0;
    bool    text_terminated = false;
    int64_t channel = -1;
    bool    extra_ok = false;
    bool    zeros_ok = false;
    int     flag = -1;
};

/* The game's string record: text pointer, length, capacity (bit 63 = not owned). */
struct FakeChatFormat {
    const char *text;
    int64_t     length;
    int64_t     capacity;
};

struct FakeChatArg {
    uint64_t value;
    bool     present;
};

/* Starts with the string record; owns is reached through its bound field. */
struct FakeOwnedString {
    char   *data;
    int64_t size;
    int64_t capacity;
    bool    owns;
};

struct FakeServerChat {
    uint8_t opcode;
    uint8_t kind;
    uint8_t language;
    int16_t unit_kind;
    int32_t unit_id;
    uint8_t style;
    uint8_t color;
    char    sender[32];
    char    text[128];
};

struct FakeClientChat {
    uint8_t opcode;
    uint8_t kind;
    uint8_t subkind;
    /* variable-length body follows */
};

struct FakeServerError {
    uint8_t opcode;
    int32_t error;
};

struct FakeSystemPacket {
    uint8_t  kind;
    uint8_t  pad_kind[7];
    uint8_t  color;
    uint8_t  pad_color[7];
    uint32_t unit_id;
    uint64_t first;
};

struct FakeByteSpan {
    const uint8_t *begin;
    const uint8_t *end;
};

struct FakeSocketCallback {
    void *target;
};

struct FakeTcpSocket {
    void *self_weak;
    void *read_anchor;
    int   lock_count;
};

struct FakeWeakRef {
    FakeTcpSocket *socket;
};

struct FakePacketReader {
    int32_t pending;
    int32_t state;
};

struct FakeSyncPacket {
    uint8_t opcode;
    uint8_t pad[3];
    int32_t value;
};

#pragma pack(pop)

/* ═══════════════════════════════════════════════════════════════════════
 *  Mock tracking
 * ═══════════════════════════════════════════════════════════════════════ */

struct Mock {
    /* core.session */
    std::vector<std::string> record_end_reasons;

    /* core.plugins */
    int publish_count = 0;
    std::vector<int32_t> forget_client_ids;
    std::vector<void *> game_ticks;

    /* core.tcpenv */
    int tcpenv_reset_count = 0;
    std::vector<int32_t> tcpenv_forget_ids;
    bool admit_result = true;
    bool is_admitted_result = true;
    bool deliver_manifest_result = true;
    int  classify_outgoing_result = OL_CR_OUT_FORWARD;

    /* core.hosting */
    struct PE { void *client; int event; };
    std::vector<PE> player_events;
    std::vector<void *> sync_games;
    std::vector<uint16_t> hosting_ports;
    int hosting_stop_count = 0;

    /* core.hostlaunch */
    int hostlaunch_clear_count = 0;

    /* core.hostui */
    int hostui_reset_count = 0;

    /* core.portmap */
    std::vector<uint16_t> portmap_ports;
    int portmap_invalidate_count = 0;
    int portmap_release_count = 0;

    /* core.channel */
    bool send_large_result = true;
    int  send_large_count = 0;
    std::vector<std::vector<uint8_t>> large_packets;

    /* core.console */
    int  classify_remote_result = OL_CR_CMD_NOT_COMMAND;
    bool is_operator_result = false;
    struct CL { std::string text; int level; };
    std::vector<CL> console_lines;

    /* core.debug */
    bool mod_disabled_debug = false;

    /* core.saves */
    OlCrSaveSummary save_summary{false, nullptr, -1, 0};

    /* core.reload */
    bool restart_active = false;

    /* core.packets */
    bool has_thread_record = false;
    int  log_reader_stop_count = 0;

    /* Game functions */
    int  orig_call_count = 0;
    int64_t orig_return = 0;
    int64_t push_return = 1;   /* whatever the fake push leaves in RAX */
    std::vector<std::vector<uint8_t>> broadcasts;
    std::vector<std::pair<void *, std::vector<uint8_t>>> client_sends;
    std::vector<std::pair<int32_t, std::vector<uint8_t>>> raw_sends;
    std::vector<const void *> raw_send_servers;
    std::vector<int32_t> player_unit_flags;
    int  leave_request_count = 0;
    void *leave_session = nullptr;
    int32_t session_status = 2;
    int64_t end_screen_shown = -1;
    int  debug_command_count = 0;

    /* Chat */
    FakeChatData chat_data{};
    int push_chat_count = 0;
    std::string last_pushed_text;
    int64_t last_pushed_color = 0;
    PushShape push_shape{};

    /* Stat receivers */
    struct StatSet { intptr_t stat; int64_t val; };
    std::vector<StatSet> stats_set;
    struct PathTarget { uint32_t x, y; int32_t z; uint32_t tx, ty; };
    PathTarget path_target{};
    int64_t unit_mode_val = 0;
    int set_mode_count = 0;
    int refresh_count = 0;
    int64_t extra_set = -1;

    /* Client send (stat packets) */
    std::vector<std::vector<uint8_t>> client_sent_packets;

    /* Gameplay send */
    int client_send_packet_count = 0;
    int64_t client_frame_val = 0;
    int32_t sync_value = 0;
    bool    sync_value_ok = false;
    int     before_send_count = 0;
    int     after_send_count = 0;

    /* 1143 */
    int lock_enter_count = 0;
    int lock_leave_count = 0;

    /* Roster */
    std::vector<FakeRosterRecord *> roster_records;

    /* Local player */
    int64_t local_slot = 100;
    FakeUnit *local_unit = nullptr;

    void reset() { *this = Mock{}; }
} g_mock;

/* ═══════════════════════════════════════════════════════════════════════
 *  Mock function implementations
 * ═══════════════════════════════════════════════════════════════════════ */

static void mock_record_end(const char *r) {
    g_mock.record_end_reasons.emplace_back(r ? r : "");
}
static void mock_publish() { ++g_mock.publish_count; }
static void mock_forget_client(int32_t id) {
    g_mock.forget_client_ids.push_back(id);
}
static void mock_game_tick(void *g) { g_mock.game_ticks.push_back(g); }
static void mock_tcpenv_reset() { ++g_mock.tcpenv_reset_count; }
static void mock_tcpenv_forget(int32_t id) {
    g_mock.tcpenv_forget_ids.push_back(id);
}
static bool mock_admit(void *, void *) { return g_mock.admit_result; }
static bool mock_is_admitted(void *) { return g_mock.is_admitted_result; }
static bool mock_deliver_manifest() {
    return g_mock.deliver_manifest_result;
}
static int mock_classify_outgoing(void *) {
    return g_mock.classify_outgoing_result;
}
static void mock_player_event(void *c, int e) {
    g_mock.player_events.push_back({c, e});
}
static void mock_sync_players(void *g) { g_mock.sync_games.push_back(g); }
static void mock_hosting_listener(uint16_t p) {
    g_mock.hosting_ports.push_back(p);
}
static void mock_hosting_stop() { ++g_mock.hosting_stop_count; }
static void mock_hostlaunch_clear() { ++g_mock.hostlaunch_clear_count; }
static void mock_hostui_reset() { ++g_mock.hostui_reset_count; }
static void mock_portmap_listener(uint16_t p) {
    g_mock.portmap_ports.push_back(p);
}
static void mock_portmap_invalidate() { ++g_mock.portmap_invalidate_count; }
static void mock_portmap_release() { ++g_mock.portmap_release_count; }
static bool mock_send_large(const uint8_t *d, uint32_t s) {
    g_mock.large_packets.emplace_back(d, d + s);
    ++g_mock.send_large_count;
    return g_mock.send_large_result;
}
static int mock_classify_remote(void *, const char *, void *) {
    return g_mock.classify_remote_result;
}
static bool mock_is_operator(void *) { return g_mock.is_operator_result; }
static void mock_console_append(const char *t, int l) {
    g_mock.console_lines.push_back({t, l});
}
static bool mock_mod_disabled() { return g_mock.mod_disabled_debug; }
static OlCrSaveSummary mock_saves_summary(void *) {
    return g_mock.save_summary;
}
static bool mock_restart_active() { return g_mock.restart_active; }
static void *mock_thread_record(void *) {
    return g_mock.has_thread_record ? (void *)1 : nullptr;
}
static void mock_log_reader_stop(void *) {
    ++g_mock.log_reader_stop_count;
}

/* Game function mocks */
static void *mock_server_instance() { return (void *)0xBEEF; }
static void mock_server_send_raw(void *server, int32_t id, const FakeSpan *span) {
    g_mock.raw_send_servers.push_back(server);
    g_mock.raw_sends.push_back({id, {span->begin, span->end}});
}
static void mock_server_broadcast(void *, const uint8_t *d) {
    g_mock.broadcasts.emplace_back(d, d + sizeof(FakeServerChat));
}
static void mock_server_send_to_client(void *c, const uint8_t *d) {
    g_mock.client_sends.push_back({c, {d, d + sizeof(FakeServerChat)}});
}
static void mock_client_request_leave(void *ses) {
    g_mock.leave_session = ses;
    ++g_mock.leave_request_count;
}
static int32_t mock_session_status() { return g_mock.session_status; }
static void mock_client_show_end_screen(int64_t s) {
    g_mock.end_screen_shown = s;
}
static void *mock_chat_data() { return &g_mock.chat_data; }

/* mock_orig_push_chat used through binding as orig_PushChatEntry (5-arg) */

static void mock_run_debug_command(void *, void *, const char *, void *) {
    ++g_mock.debug_command_count;
}
static void *mock_console_context() { return (void *)0xC0C0; }

static std::unordered_map<uint32_t, FakeRosterRecord *> g_roster_map;
static void *mock_find_roster_by_id(uint32_t id) {
    auto it = g_roster_map.find(id);
    return it != g_roster_map.end() ? it->second : nullptr;
}

static const char *mock_social_display_name(void *) { return ""; }

static const char *mock_localized_string(intptr_t id) {
    if (id == STRING_JOINED) return "%s joined";
    if (id == STRING_LEFT) return "%s left";
    return "";
}

static int64_t mock_local_player_slot() { return g_mock.local_slot; }
static void *mock_local_player_unit(int64_t) { return g_mock.local_unit; }
static void *mock_client_player_unit_by_slot(int64_t) {
    return g_mock.local_unit;
}

static int32_t mock_client_id(void *c) {
    return static_cast<FakeClient *>(c)->unit_id;
}

static void *mock_client_player_unit(void *c, int32_t flag) {
    g_mock.player_unit_flags.push_back(flag);
    return static_cast<FakeClient *>(c)->player_unit;
}

static FakeClient *g_find_client_result = nullptr;
static void *mock_find_client_v2(int32_t) { return g_find_client_result; }

static bool mock_set_wide_unit_stat(void *, uint32_t s, int32_t v, uint32_t) {
    g_mock.stats_set.push_back({s, v});
    return true;
}
static void mock_unit_set_path_target(void *, uint32_t x, uint32_t y,
                                      int32_t z, uint32_t tx, uint32_t ty) {
    g_mock.path_target = {x, y, z, tx, ty};
}
static int64_t mock_unit_mode(void *) { return g_mock.unit_mode_val; }
static void mock_unit_set_mode(void *, int64_t) { ++g_mock.set_mode_count; }
static void mock_unit_refresh(void *) { ++g_mock.refresh_count; }
static void mock_unit_set_extra(void *, int64_t v) { g_mock.extra_set = v; }

static int64_t mock_client_send(void *, const uint8_t *d, uint32_t sz) {
    g_mock.client_sent_packets.emplace_back(d, d + sz);
    return 1;
}

static int64_t mock_client_frame() { return g_mock.client_frame_val; }
static void mock_before_client_send(uint8_t) { ++g_mock.before_send_count; }
static void mock_after_client_send(uint8_t, uint32_t) {
    ++g_mock.after_send_count;
}
static void mock_client_send_packet(const uint8_t *d, uint32_t s) {
    ++g_mock.client_send_packet_count;
    g_mock.client_sent_packets.emplace_back(d, d + s);
}
static bool mock_client_sync_value(int32_t *v) {
    if (g_mock.sync_value_ok) { *v = g_mock.sync_value; return true; }
    return false;
}
static uint32_t mock_declared_packet_length(const uint8_t *) { return 0; }

static void *mock_default_allocator() { return (void *)0xAA; }
static std::vector<void *> g_freed_ptrs;
static void mock_allocator_free(void *, void *p) {
    g_freed_ptrs.push_back(p);
}

static bool mock_social_message_format(const uint8_t *, char *,
                                       void *, void *) {
    return false;
}

/* Weak ref mocks */
static void *mock_weak_lock(void *ref) {
    if (!ref) return nullptr;
    return static_cast<FakeWeakRef *>(ref)->socket;
}
static void mock_strong_release(void *) {}
static void *mock_weak_clone(void *ref) {
    if (!ref) return nullptr;
    auto *src = static_cast<FakeWeakRef *>(ref);
    return new FakeWeakRef{src->socket};
}
static void mock_weak_release(void *ref) {
    delete static_cast<FakeWeakRef *>(ref);
}
static void mock_lock_enter(void *p) {
    auto *cnt = static_cast<int *>(p);
    ++(*cnt);
    ++g_mock.lock_enter_count;
}
static void mock_lock_leave(void *p) {
    auto *cnt = static_cast<int *>(p);
    --(*cnt);
    ++g_mock.lock_leave_count;
}

static FakeTcpSocket *g_socket_map = nullptr;
static void *mock_socket_from_target(void *t) {
    if (g_socket_map && &g_socket_map->read_anchor == t)
        return g_socket_map;
    return nullptr;
}

/* Orig forwarding stubs */
static int64_t mock_orig_return() {
    ++g_mock.orig_call_count;
    return g_mock.orig_return;
}
static int64_t mock_orig_i64_v(void *) {
    ++g_mock.orig_call_count;
    return g_mock.orig_return;
}
static int64_t mock_orig_i64_i32(int32_t) {
    ++g_mock.orig_call_count;
    return g_mock.orig_return;
}
static int64_t mock_orig_i64_vv(void *, void *) {
    ++g_mock.orig_call_count;
    return g_mock.orig_return;
}
static uint32_t mock_orig_u32() {
    ++g_mock.orig_call_count;
    return static_cast<uint32_t>(g_mock.orig_return);
}
static uint32_t mock_orig_add(void *, void *, void *) {
    ++g_mock.orig_call_count;
    return static_cast<uint32_t>(g_mock.orig_return);
}
static void mock_orig_void_v(void *) { ++g_mock.orig_call_count; }
static bool mock_orig_bool_v(void *) {
    ++g_mock.orig_call_count;
    return g_mock.orig_return != 0;
}
static void mock_orig_void_vb(void *, uint8_t) { ++g_mock.orig_call_count; }
static int64_t mock_orig_i64_vp(void *, uint16_t) {
    ++g_mock.orig_call_count;
    return g_mock.orig_return;
}
static void mock_orig_void_v4(void *, int32_t, int64_t, int64_t) {
    ++g_mock.orig_call_count;
}

/* PushChatEntry orig that checks every argument's shape and records the text */
static int64_t g_orig_push_channelFlags = -1;
static bool zero16(const FakeZeroRecord *z) { return z && z->a == 0 && z->b == 0; }
static int64_t mock_orig_pushchat_full(void *, const FakeChatText *text,
    int64_t color, int64_t cf, FakeInlineRecord *extra, FakeZeroRecord *z0,
    FakeZeroRecord *z1, FakeZeroRecord *z2, FakeZeroRecord *z3, uint8_t flag) {
    g_orig_push_channelFlags = cf;
    ++g_mock.orig_call_count;
    PushShape &sh = g_mock.push_shape;
    sh.channel = cf;
    sh.flag = flag;
    sh.zeros_ok = zero16(z0) && zero16(z1) && zero16(z2) && zero16(z3) &&
                  z0 != z1 && z1 != z2 && z2 != z3;
    sh.extra_ok = extra && extra->kind == 4 && extra->data && extra->size == 0 &&
                  extra->capacity == (INT64_MIN | 15);
    if (extra && extra->data)
        for (int i = 0; i < 16; ++i) sh.extra_ok = sh.extra_ok && extra->data[i] == 0;
    if (text && text->data) {
        sh.text_size = text->length;
        sh.text_capacity = text->capacity;
        sh.text_terminated = text->data[text->length] == '\0';
        g_mock.last_pushed_text.assign(text->data, static_cast<size_t>(text->length));
        ++g_mock.push_chat_count;
        g_mock.last_pushed_color = color;
    }
    return g_mock.push_return;
}

/* ═══════════════════════════════════════════════════════════════════════
 *  Session setup
 * ═══════════════════════════════════════════════════════════════════════ */

static FakeSession g_session;
static int64_t g_debug_point_a = 0, g_debug_point_b = 0;
static int32_t g_debug_arg = 0;
static int32_t g_overlay_visible = 0;
static bool    g_overlay_locked  = false;

static void setup_bindings(ol::cr::Bindings &b) {
    /* Functions — originals */
    b.set_fn("game.fn.orig_DisplayServerChatMessage",
             reinterpret_cast<void(*)(void)>(&mock_orig_i64_v));
    b.set_fn("game.fn.orig_PushChatEntry",
             reinterpret_cast<void(*)(void)>(&mock_orig_pushchat_full));
    b.set_fn("game.fn.orig_DisplayServerSystemMessage",
             reinterpret_cast<void(*)(void)>(&mock_orig_i64_v));
    b.set_fn("game.fn.orig_HandleClientEndGameCommand",
             reinterpret_cast<void(*)(void)>(&mock_orig_i64_i32));
    b.set_fn("game.fn.orig_SendServerDisconnectCommandByClientId",
             reinterpret_cast<void(*)(void)>(&mock_orig_i64_i32));
    b.set_fn("game.fn.orig_BeginActiveGameShutdown",
             reinterpret_cast<void(*)(void)>(&mock_orig_return));
    b.set_fn("game.fn.orig_ReceiveServerEndGame",
             reinterpret_cast<void(*)(void)>(&mock_orig_i64_v));
    b.set_fn("game.fn.orig_RequestActiveGameShutdown",
             reinterpret_cast<void(*)(void)>(&mock_orig_u32));
    b.set_fn("game.fn.orig_AddPlayerToGame",
             reinterpret_cast<void(*)(void)>(&mock_orig_add));
    b.set_fn("game.fn.orig_HandleServerControlPacket",
             reinterpret_cast<void(*)(void)>(&mock_orig_i64_v));
    b.set_fn("game.fn.orig_SendActiveGameSessionPacket",
             reinterpret_cast<void(*)(void)>(&mock_orig_i64_vv));
    b.set_fn("game.fn.orig_UpdateClientsAndAutosave",
             reinterpret_cast<void(*)(void)>(&mock_orig_void_v));
    b.set_fn("game.fn.orig_NotifyServerListenerReady",
             reinterpret_cast<void(*)(void)>(&mock_orig_i64_vp));
    b.set_fn("game.fn.orig_NotifyServerListenerFailed",
             reinterpret_cast<void(*)(void)>(&mock_orig_i64_vv));
    b.set_fn("game.fn.orig_StopServerPacketQueueManager",
             reinterpret_cast<void(*)(void)>(&mock_orig_void_v));
    b.set_fn("game.fn.orig_ProcessTcpSocketPendingReadsSynchronized",
             reinterpret_cast<void(*)(void)>(&mock_orig_i64_v));
    b.set_fn("game.fn.orig_DestroyTcpSocketPendingReadCallbackRetained",
             reinterpret_cast<void(*)(void)>(&mock_orig_void_vb));
    b.set_fn("game.fn.orig_MoveTcpSocketPendingReadCallbackRetained",
             reinterpret_cast<void(*)(void)>(&mock_orig_i64_vv));
    b.set_fn("game.fn.orig_CopyTcpSocketPendingReadCallbackRetained",
             reinterpret_cast<void(*)(void)>(&mock_orig_i64_vv));
    b.set_fn("game.fn.orig_RemoveClientFromGame",
             reinterpret_cast<void(*)(void)>(&mock_orig_void_v4));
    b.set_fn("game.fn.orig_ResetPacketStreamParser",
             reinterpret_cast<void(*)(void)>(&mock_orig_bool_v));

    /* Game functions */
    b.set_fn("game.fn.server_instance",
             reinterpret_cast<void(*)(void)>(&mock_server_instance));
    b.set_fn("game.fn.server_send_raw",
             reinterpret_cast<void(*)(void)>(&mock_server_send_raw));
    b.set_fn("game.fn.server_broadcast",
             reinterpret_cast<void(*)(void)>(&mock_server_broadcast));
    b.set_fn("game.fn.server_send_to_client",
             reinterpret_cast<void(*)(void)>(&mock_server_send_to_client));
    b.set_fn("game.fn.client_request_leave",
             reinterpret_cast<void(*)(void)>(&mock_client_request_leave));
    b.set_fn("game.fn.client_show_end_screen",
             reinterpret_cast<void(*)(void)>(&mock_client_show_end_screen));
    b.set_fn("game.fn.chat_data",
             reinterpret_cast<void(*)(void)>(&mock_chat_data));
    b.set_fn("game.fn.console_context",
             reinterpret_cast<void(*)(void)>(&mock_console_context));
    b.set_fn("game.fn.run_debug_command",
             reinterpret_cast<void(*)(void)>(&mock_run_debug_command));
    b.set_fn("game.fn.find_roster_record",
             reinterpret_cast<void(*)(void)>(&mock_find_roster_by_id));
    b.set_fn("game.fn.social_display_name",
             reinterpret_cast<void(*)(void)>(&mock_social_display_name));
    b.set_fn("game.fn.social_message_format",
             reinterpret_cast<void(*)(void)>(&mock_social_message_format));
    b.set_fn("game.fn.localized_string",
             reinterpret_cast<void(*)(void)>(&mock_localized_string));
    b.set_fn("game.fn.local_player_slot",
             reinterpret_cast<void(*)(void)>(&mock_local_player_slot));
    b.set_fn("game.fn.local_player_unit",
             reinterpret_cast<void(*)(void)>(&mock_local_player_unit));
    b.set_fn("game.fn.client_player_unit_by_slot",
             reinterpret_cast<void(*)(void)>(&mock_client_player_unit_by_slot));
    b.set_fn("game.fn.client_id",
             reinterpret_cast<void(*)(void)>(&mock_client_id));
    b.set_fn("game.fn.client_player_unit",
             reinterpret_cast<void(*)(void)>(&mock_client_player_unit));
    b.set_fn("game.fn.find_client",
             reinterpret_cast<void(*)(void)>(&mock_find_client_v2));
    b.set_fn("game.fn.client_send",
             reinterpret_cast<void(*)(void)>(&mock_client_send));
    b.set_fn("game.fn.unit_set_path_target",
             reinterpret_cast<void(*)(void)>(&mock_unit_set_path_target));
    b.set_fn("game.fn.unit_mode",
             reinterpret_cast<void(*)(void)>(&mock_unit_mode));
    b.set_fn("game.fn.unit_set_mode",
             reinterpret_cast<void(*)(void)>(&mock_unit_set_mode));
    b.set_fn("game.fn.unit_refresh",
             reinterpret_cast<void(*)(void)>(&mock_unit_refresh));
    b.set_fn("game.fn.unit_set_extra",
             reinterpret_cast<void(*)(void)>(&mock_unit_set_extra));
    b.set_fn("game.fn.declared_packet_length",
             reinterpret_cast<void(*)(void)>(&mock_declared_packet_length));
    b.set_fn("game.fn.client_frame",
             reinterpret_cast<void(*)(void)>(&mock_client_frame));
    b.set_fn("game.fn.before_client_send",
             reinterpret_cast<void(*)(void)>(&mock_before_client_send));
    b.set_fn("game.fn.after_client_send",
             reinterpret_cast<void(*)(void)>(&mock_after_client_send));
    b.set_fn("game.fn.client_send_packet",
             reinterpret_cast<void(*)(void)>(&mock_client_send_packet));
    b.set_fn("game.fn.client_sync_value",
             reinterpret_cast<void(*)(void)>(&mock_client_sync_value));
    b.set_fn("game.fn.default_allocator",
             reinterpret_cast<void(*)(void)>(&mock_default_allocator));
    b.set_fn("game.fn.allocator_free",
             reinterpret_cast<void(*)(void)>(&mock_allocator_free));
    b.set_fn("game.fn.socket_from_callback_target",
             reinterpret_cast<void(*)(void)>(&mock_socket_from_target));
    b.set_fn("game.fn.weak_lock",
             reinterpret_cast<void(*)(void)>(&mock_weak_lock));
    b.set_fn("game.fn.strong_release",
             reinterpret_cast<void(*)(void)>(&mock_strong_release));
    b.set_fn("game.fn.weak_clone",
             reinterpret_cast<void(*)(void)>(&mock_weak_clone));
    b.set_fn("game.fn.weak_release",
             reinterpret_cast<void(*)(void)>(&mock_weak_release));
    b.set_fn("game.fn.lock_enter",
             reinterpret_cast<void(*)(void)>(&mock_lock_enter));
    b.set_fn("game.fn.lock_leave",
             reinterpret_cast<void(*)(void)>(&mock_lock_leave));

    /* Core interfaces */
    b.set_fn("core.session.record_end",
             reinterpret_cast<void(*)(void)>(&mock_record_end));
    b.set_fn("core.plugins.publish_network_state",
             reinterpret_cast<void(*)(void)>(&mock_publish));
    b.set_fn("core.plugins.forget_client",
             reinterpret_cast<void(*)(void)>(&mock_forget_client));
    b.set_fn("core.plugins.server_game_tick",
             reinterpret_cast<void(*)(void)>(&mock_game_tick));
    b.set_fn("core.tcpenv.reset",
             reinterpret_cast<void(*)(void)>(&mock_tcpenv_reset));
    b.set_fn("core.tcpenv.forget_client",
             reinterpret_cast<void(*)(void)>(&mock_tcpenv_forget));
    b.set_fn("core.tcpenv.admit",
             reinterpret_cast<void(*)(void)>(&mock_admit));
    b.set_fn("core.tcpenv.is_admitted",
             reinterpret_cast<void(*)(void)>(&mock_is_admitted));
    b.set_fn("core.tcpenv.deliver_client_manifest",
             reinterpret_cast<void(*)(void)>(&mock_deliver_manifest));
    b.set_fn("core.tcpenv.classify_outgoing",
             reinterpret_cast<void(*)(void)>(&mock_classify_outgoing));
    b.set_fn("core.hosting.player_event",
             reinterpret_cast<void(*)(void)>(&mock_player_event));
    b.set_fn("core.hosting.sync_players",
             reinterpret_cast<void(*)(void)>(&mock_sync_players));
    b.set_fn("core.hosting.listener_ready",
             reinterpret_cast<void(*)(void)>(&mock_hosting_listener));
    b.set_fn("core.hosting.stop",
             reinterpret_cast<void(*)(void)>(&mock_hosting_stop));
    b.set_fn("core.hostlaunch.stop_and_clear",
             reinterpret_cast<void(*)(void)>(&mock_hostlaunch_clear));
    b.set_fn("core.hostui.reset",
             reinterpret_cast<void(*)(void)>(&mock_hostui_reset));
    b.set_fn("core.portmap.listener_ready",
             reinterpret_cast<void(*)(void)>(&mock_portmap_listener));
    b.set_fn("core.portmap.invalidate",
             reinterpret_cast<void(*)(void)>(&mock_portmap_invalidate));
    b.set_fn("core.portmap.release",
             reinterpret_cast<void(*)(void)>(&mock_portmap_release));
    b.set_fn("core.channel.send_large_gameplay_packet",
             reinterpret_cast<void(*)(void)>(&mock_send_large));
    b.set_fn("core.console.classify_remote",
             reinterpret_cast<void(*)(void)>(&mock_classify_remote));
    b.set_fn("core.console.is_operator",
             reinterpret_cast<void(*)(void)>(&mock_is_operator));
    b.set_fn("core.console.append",
             reinterpret_cast<void(*)(void)>(&mock_console_append));
    b.set_fn("core.debug.mod_disabled_debug",
             reinterpret_cast<void(*)(void)>(&mock_mod_disabled));
    b.set_fn("core.saves.summary",
             reinterpret_cast<void(*)(void)>(&mock_saves_summary));
    b.set_fn("core.reload.restart_active",
             reinterpret_cast<void(*)(void)>(&mock_restart_active));
    b.set_fn("core.packets.thread_record",
             reinterpret_cast<void(*)(void)>(&mock_thread_record));
    b.set_fn("core.packets.log_reader_stop",
             reinterpret_cast<void(*)(void)>(&mock_log_reader_stop));

    /* Variables */
    b.set_var("game.var.active_session", &g_session);
    b.set_var("game.var.debug_command_point_a", &g_debug_point_a);
    b.set_var("game.var.debug_command_point_b", &g_debug_point_b);
    b.set_var("game.var.debug_command_argument", &g_debug_arg);
    b.set_var("game.var.server_overlay_visible", &g_overlay_visible);
    b.set_var("game.var.server_overlay_locked", &g_overlay_locked);

    /* Field offsets */
    b.set_field("game.field.session.kind",
                offsetof(FakeSession, kind));
    b.set_field("game.field.session.connection",
                offsetof(FakeSession, connection));
    b.set_fn("game.fn.net_client_session_status",
             reinterpret_cast<void(*)(void)>(&mock_session_status));
    b.set_field("game.field.listener_error.code",
                offsetof(FakeListenerError, code));
    b.set_field("game.field.game.first_client",
                offsetof(FakeGame, first_client));
    b.set_field("game.field.game.content_tier",
                offsetof(FakeGame, content_tier));
    b.set_field("game.field.game.level_base",
                offsetof(FakeGame, level_base));
    b.set_field("game.field.game.level_spread",
                offsetof(FakeGame, level_spread));
    b.set_field("game.field.client.next",
                offsetof(FakeClient, next));
    b.set_field("game.field.client.player_unit",
                offsetof(FakeClient, player_unit));
    b.set_field("game.field.client.unit_kind",
                offsetof(FakeClient, unit_kind));
    b.set_field("game.field.client.unit_id",
                offsetof(FakeClient, unit_id));
    b.set_field("game.field.client.name",
                offsetof(FakeClient, name));
    b.set_field("game.field.client.game",
                offsetof(FakeClient, game));
    b.set_field("game.field.unit.kind",
                offsetof(FakeUnit, kind));
    b.set_field("game.field.unit.id",
                offsetof(FakeUnit, id));
    b.set_field("game.field.unit.data",
                offsetof(FakeUnit, data));
    b.set_field("game.field.player_data.name",
                offsetof(FakePlayerData, name));
    b.set_field("game.field.chat_data.dirty",
                offsetof(FakeChatData, dirty));
    b.set_field("game.field.chat_text.length",
                offsetof(FakeChatText, length));
    b.set_field("game.field.chat_arg.value",
                offsetof(FakeChatArg, value));
    b.set_field("game.field.chat_arg.present",
                offsetof(FakeChatArg, present));
    b.set_field("game.field.owned_string.owns",
                offsetof(FakeOwnedString, owns));
    b.set_field("game.field.server_chat_packet.kind",
                offsetof(FakeServerChat, kind));
    b.set_field("game.field.server_chat_packet.language",
                offsetof(FakeServerChat, language));
    b.set_field("game.field.server_chat_packet.unit_kind",
                offsetof(FakeServerChat, unit_kind));
    b.set_field("game.field.server_chat_packet.unit_id",
                offsetof(FakeServerChat, unit_id));
    b.set_field("game.field.server_chat_packet.style",
                offsetof(FakeServerChat, style));
    b.set_field("game.field.server_chat_packet.color",
                offsetof(FakeServerChat, color));
    b.set_field("game.field.server_chat_packet.sender",
                offsetof(FakeServerChat, sender));
    b.set_field("game.field.server_chat_packet.text",
                offsetof(FakeServerChat, text));
    b.set_field("game.field.server_error_packet.error",
                offsetof(FakeServerError, error));
    b.set_field("game.field.system_packet.kind",
                offsetof(FakeSystemPacket, kind));
    b.set_field("game.field.system_packet.color",
                offsetof(FakeSystemPacket, color));
    b.set_field("game.field.system_packet.unit_id",
                offsetof(FakeSystemPacket, unit_id));
    b.set_field("game.field.system_packet.first",
                offsetof(FakeSystemPacket, first));
    b.set_field("game.field.roster_record.name",
                offsetof(FakeRosterRecord, name));
    b.set_field("game.field.roster_record.alt_name",
                offsetof(FakeRosterRecord, alt_name));
    b.set_field("game.field.roster_record.social_name",
                offsetof(FakeRosterRecord, social_name));
    b.set_field("game.field.byte_span.begin",
                offsetof(FakeByteSpan, begin));
    b.set_field("game.field.byte_span.end",
                offsetof(FakeByteSpan, end));
    b.set_field("game.field.socket_callback.target",
                offsetof(FakeSocketCallback, target));
    b.set_field("game.field.tcp_socket.self_weak",
                offsetof(FakeTcpSocket, self_weak));
    b.set_field("game.field.tcp_socket.read_anchor",
                offsetof(FakeTcpSocket, read_anchor));
    b.set_field("game.field.tcp_socket.lock",
                offsetof(FakeTcpSocket, lock_count));
    b.set_field("game.field.packet_reader.state",
                offsetof(FakePacketReader, state));
    b.set_field("game.field.packet_reader.pending",
                offsetof(FakePacketReader, pending));
    b.set_field("game.field.sync_packet.value",
                offsetof(FakeSyncPacket, value));
    b.set_field("game.field.client_chat_packet.kind", 1);
    b.set_field("game.field.client_chat_packet.subkind", 2);
    b.set_field("game.field.client_chat_tail.first", 0);
    b.set_field("game.field.client_chat_tail.second", 4);

    /* Constants */
    b.set_const("game.const.session_kind_tcpip", SESSION_KIND_TCPIP);
    b.set_const("game.const.packet_client_chat", OPCODE_CLIENT_CHAT);
    b.set_const("game.const.client_chat_min_size", 3);
    b.set_const("game.const.client_chat_header_size", 3);
    b.set_const("game.const.client_chat_tail_prefix_bits", 8);
    b.set_const("game.const.client_chat_debug_tail_size", 8);
    b.set_const("game.const.packet_server_chat", OPCODE_SERVER_CHAT);
    b.set_const("game.const.server_chat_packet_size", sizeof(FakeServerChat));
    b.set_const("game.const.server_chat_sender_max", SENDER_MAX);
    b.set_const("game.const.server_chat_text_max", TEXT_MAX);
    b.set_const("game.const.chat_kind_normal", CHAT_KIND_NORMAL);
    b.set_const("game.const.chat_style_normal", CHAT_STYLE_NORMAL);
    b.set_const("game.const.chat_style_notice", CHAT_STYLE_NOTICE);
    b.set_const("game.const.chat_color_player", CHAT_COLOR_PLAYER);
    b.set_const("game.const.chat_color_notice", CHAT_COLOR_NOTICE);
    b.set_const("game.const.color_escape_name", ESC_NAME);
    b.set_const("game.const.color_escape_text", ESC_TEXT);
    b.set_const("game.const.chat_line_max", CHAT_LINE_MAX);
    b.set_const("game.const.chat_text_max", CHAT_TEXT_MAX);
    b.set_const("game.const.chat_keep_visible_frames", CHAT_KEEP_FRAMES);
    b.set_const("game.const.packet_server_error", OPCODE_SERVER_ERROR);
    b.set_const("game.const.server_error_packet_size", sizeof(FakeServerError));
    b.set_const("game.const.packet_server_game_exit", OPCODE_SERVER_GAME_EXIT);
    b.set_const("game.const.server_game_exit_size", 4);
    b.set_const("game.const.system_kind_join", SYSTEM_KIND_JOIN);
    b.set_const("game.const.system_kind_leave", SYSTEM_KIND_LEAVE);
    b.set_const("game.const.system_kind_social", SYSTEM_KIND_SOCIAL);
    b.set_const("game.const.system_kind_reload_a", SYSTEM_KIND_RELOAD_A);
    b.set_const("game.const.system_kind_reload_b", SYSTEM_KIND_RELOAD_B);
    b.set_const("game.const.string_player_joined", STRING_JOINED);
    b.set_const("game.const.string_player_left", STRING_LEFT);
    b.set_const("game.const.system_packet_size", sizeof(FakeSystemPacket));
    b.set_const("game.const.roster_alt_name_max", ALT_NAME_MAX);
    b.set_const("game.const.roster_social_name_max", SOCIAL_NAME_MAX);
    b.set_const("game.const.max_players", MAX_PLAYERS);
    b.set_const("game.const.unit_kind_player", UNIT_KIND_PLAYER);
    b.set_const("game.const.unit_name_max", UNIT_NAME_MAX);
    b.set_const("game.const.content_tier_classic", CT_CLASSIC);
    b.set_const("game.const.content_tier_expansion", CT_EXPANSION);
    b.set_const("game.const.content_tier_third", CT_THIRD);
    b.set_const("game.const.level_spread_none", LEVEL_SPREAD_NONE);
    b.set_const("game.const.end_screen_duplicate_name", ES_DUP_NAME);
    b.set_const("game.const.end_screen_content_too_new", ES_CONTENT_NEW);
    b.set_const("game.const.end_screen_content_required", ES_CONTENT_REQ);
    b.set_const("game.const.end_screen_environment", ES_ENVIRONMENT);
    b.set_const("game.const.end_screen_level_range", ES_LEVEL_RANGE);
    b.set_const("game.const.end_screen_generic", ES_GENERIC);
    b.set_const("game.const.error_end_screen_map",
                reinterpret_cast<intptr_t>(g_err_map));
    b.set_const("game.const.error_classic_in_expansion", ERR_CLASSIC_EXP);
    b.set_const("game.const.error_expansion_in_classic", ERR_EXP_CLASSIC);
    b.set_const("game.const.packet_stat_big", OPCODE_STAT_BIG);
    b.set_const("game.const.packet_stat_medium", OPCODE_STAT_MEDIUM);
    b.set_const("game.const.packet_stat_small", OPCODE_STAT_SMALL);
    b.set_const("game.const.stat_big_capacity_bits", 256);
    b.set_const("game.const.stat_medium_capacity_bits", 256);
    b.set_const("game.const.stat_small_capacity_bits", 128);
    b.set_const("game.const.wide_stat_bits_vital", 24);
    b.set_const("game.const.wide_stat_bits_regen", 6);
    b.set_const("game.const.wide_stat_bits_coord", 12);
    b.set_const("game.const.wide_stat_bits_delta", 8);
    b.set_const("game.const.signed_delta_limit", 128);
    b.set_const("game.const.coord_wrap", 4096);
    b.set_const("game.const.stat_fixed_point_scale", 100);
    b.set_const("game.const.stat_extra_bias", 7);
    b.set_const("game.const.stat_life", STAT_LIFE);
    b.set_const("game.const.stat_mana", STAT_MANA);
    b.set_const("game.const.stat_stamina", STAT_STAMINA);
    b.set_const("game.const.stat_life_regen", STAT_LIFE_REG);
    b.set_const("game.const.stat_mana_regen", STAT_MANA_REG);
    b.set_const("game.const.player_mode_dead", MODE_DEAD);
    b.set_const("game.const.player_mode_revive", MODE_REVIVE);
    b.set_const("game.const.client_opcode_ping", OPCODE_PING);
    b.set_const("game.const.client_opcode_init", OPCODE_INIT);
    b.set_const("game.const.client_opcode_handshake", OPCODE_HANDSHAKE);
    b.set_const("game.const.client_opcode_sync", OPCODE_SYNC);
    b.set_const("game.const.client_opcode_never_dedupe", OPCODE_NEVER_DEDUPE);
    b.set_const("game.const.client_opcode_sync_limit", 0x80);
    b.set_const("game.const.sync_packet_size", sizeof(FakeSyncPacket));
    b.set_const("game.const.packet_single_max", 32);
    b.set_const("game.const.packet_large_limit", 10000);
    b.set_const("game.const.large_packet_opcodes",
                reinterpret_cast<intptr_t>(g_large_opcodes));
    b.set_const("game.const.reader_state_stopping", READER_STOPPING);
}

static ol::cr::Bindings    g_bindings;
static ol::cr::ExportTable g_exports;

static void global_setup() {
    g_bindings = ol::cr::Bindings{};
    g_exports  = ol::cr::ExportTable{};
    setup_bindings(g_bindings);
    g_exports.register_export(1249, "SetWideUnitStat",
                          reinterpret_cast<void(*)(void)>(&mock_set_wide_unit_stat));
    ol_cr_register_network(g_exports.get(), g_bindings.get());
}

static void reset() {
    ol_cr_network_reset();
    g_mock.reset();
    g_session = {SESSION_KIND_TCPIP, 0, (void *)0x1};
    g_debug_point_a = 0;
    g_debug_point_b = 0;
    g_overlay_visible = 0;
    g_overlay_locked = false;
    g_roster_map.clear();
    g_find_client_result = nullptr;
    g_socket_map = nullptr;
    g_freed_ptrs.clear();
    g_orig_push_channelFlags = -1;
}

/* Build a client chat packet */
static std::vector<uint8_t> build_client_chat(
    uint8_t kind_val, uint8_t subkind_val,
    const char *msg, const char *target, const uint8_t *tail, uint32_t tail_sz)
{
    std::vector<uint8_t> pkt;
    pkt.push_back(OPCODE_CLIENT_CHAT);
    pkt.push_back(kind_val);
    pkt.push_back(subkind_val);
    for (const char *p = msg; ; ++p) { pkt.push_back(*p); if (!*p) break; }
    for (const char *p = target; ; ++p) { pkt.push_back(*p); if (!*p) break; }
    pkt.push_back(static_cast<uint8_t>(tail_sz));
    for (uint32_t i = 0; i < tail_sz; ++i)
        pkt.push_back(tail ? tail[i] : 0);
    return pkt;
}

/* ═══════════════════════════════════════════════════════════════════════
 *  Test vectors
 * ═══════════════════════════════════════════════════════════════════════ */

static void V_1001_1() {
    reset();
    auto fn = g_exports.find_by_ordinal<bool()>(1001);
    CR_CHECK(fn != nullptr);
    CR_CHECK(fn());
    CR_CHECK_EQ(g_mock.orig_call_count, 0);
}

static void V_1012_1() {
    reset();
    FakeUnit sender_u{}; sender_u.kind = 0; sender_u.id = 5;
    FakeClient cli{}; cli.player_unit = &sender_u; cli.unit_kind = 0;
    cli.unit_id = 5; std::strcpy(cli.name, "Ann");
    FakeGame game{}; game.first_client = &cli;
    cli.next = nullptr;

    auto pkt = build_client_chat(0, 1, "hi", "", nullptr, 0);
    auto fn = g_exports.find_by_ordinal<
        int64_t(void*, void*, const uint8_t*, uint32_t)>(1012);
    int64_t r = fn(&game, &sender_u, pkt.data(),
                   static_cast<uint32_t>(pkt.size()));
    CR_CHECK_EQ(r, int64_t{0});
    CR_CHECK_EQ(g_mock.broadcasts.size(), size_t{1});
    if (!g_mock.broadcasts.empty()) {
        auto *sc = reinterpret_cast<const FakeServerChat *>(
            g_mock.broadcasts[0].data());
        CR_CHECK_EQ(sc->kind, uint8_t(CHAT_KIND_NORMAL));
        CR_CHECK_EQ(sc->language, uint8_t{1});
        CR_CHECK(std::strcmp(sc->sender, "Ann") == 0);
        CR_CHECK(std::strcmp(sc->text, "hi") == 0);
    }
}

static void V_1012_2() {
    reset();
    FakeUnit su{}; su.kind = 0; su.id = 1;
    FakeClient cli{}; cli.player_unit = &su;
    cli.unit_kind = 0; cli.unit_id = 1;
    FakeGame game{}; game.first_client = &cli;
    auto pkt = build_client_chat(0, 1, "", "", nullptr, 0);
    /* Empty message: msg_len == 0 → invalid, so no broadcast */
    auto fn = g_exports.find_by_ordinal<
        int64_t(void*, void*, const uint8_t*, uint32_t)>(1012);
    fn(&game, &su, pkt.data(), static_cast<uint32_t>(pkt.size()));
    CR_CHECK(g_mock.broadcasts.empty());
}

static void V_1012_3() {
    reset();
    FakeUnit su{}; su.kind = 0; su.id = 1;
    FakeClient cli{}; cli.player_unit = &su;
    FakeGame game{}; game.first_client = &cli;
    /* tail length off by one */
    auto pkt = build_client_chat(0, 1, "hi", "", nullptr, 0);
    /* Corrupt: change tail length byte to 1 but don't add extra byte */
    pkt[pkt.size() - 1] = 1; /* says 1 tail byte but there are 0 */
    auto fn = g_exports.find_by_ordinal<
        int64_t(void*, void*, const uint8_t*, uint32_t)>(1012);
    fn(&game, &su, pkt.data(), static_cast<uint32_t>(pkt.size()));
    CR_CHECK(g_mock.broadcasts.empty());
}

static void V_1012_4() {
    reset();
    FakeUnit su{}; su.kind = 0; su.id = 99;
    FakeGame game{}; game.first_client = nullptr;
    auto pkt = build_client_chat(0, 1, "hi", "", nullptr, 0);
    auto fn = g_exports.find_by_ordinal<
        int64_t(void*, void*, const uint8_t*, uint32_t)>(1012);
    fn(&game, &su, pkt.data(), static_cast<uint32_t>(pkt.size()));
    CR_CHECK(g_mock.broadcasts.empty());
}

static void V_1012_5() {
    reset();
    FakeUnit su{}; su.kind = 0; su.id = 1;
    FakeClient cli{}; cli.player_unit = &su;
    cli.unit_kind = 0; cli.unit_id = 0;
    std::strcpy(cli.name, "Host");
    FakeGame game{}; game.first_client = &cli;
    g_mock.classify_remote_result = OL_CR_CMD_NEEDS_OPERATOR;
    g_mock.is_operator_result = true;
    auto pkt = build_client_chat(0, 210, "  spawn x", "", nullptr, 0);
    auto fn = g_exports.find_by_ordinal<
        int64_t(void*, void*, const uint8_t*, uint32_t)>(1012);
    fn(&game, &su, pkt.data(), static_cast<uint32_t>(pkt.size()));
    CR_CHECK_EQ(g_mock.debug_command_count, 1);
}

static void V_1012_6() {
    reset();
    FakeUnit su{}; su.kind = 0; su.id = 3;
    FakeClient cli{}; cli.player_unit = &su;
    cli.unit_kind = 0; cli.unit_id = 3;
    std::strcpy(cli.name, "Joe");
    FakeGame game{}; game.first_client = &cli;
    g_mock.classify_remote_result = OL_CR_CMD_NEEDS_OPERATOR;
    g_mock.is_operator_result = false;
    auto pkt = build_client_chat(0, 210, "spawn x", "", nullptr, 0);
    auto fn = g_exports.find_by_ordinal<
        int64_t(void*, void*, const uint8_t*, uint32_t)>(1012);
    fn(&game, &su, pkt.data(), static_cast<uint32_t>(pkt.size()));
    CR_CHECK_EQ(g_mock.client_sends.size(), size_t{1});
    if (!g_mock.client_sends.empty()) {
        auto *sc = reinterpret_cast<const FakeServerChat *>(
            g_mock.client_sends[0].second.data());
        CR_CHECK(std::strstr(sc->text, "Operator permission required."));
        CR_CHECK(std::strcmp(sc->sender, "D2RLoader") == 0);
    }
}

static void V_1012_7() {
    reset();
    FakeUnit su{}; su.kind = 0; su.id = 1;
    FakeClient cli{}; cli.player_unit = &su;
    cli.unit_kind = 0; cli.unit_id = 1;
    FakeGame game{}; game.first_client = &cli;
    g_mock.classify_remote_result = OL_CR_CMD_LOCAL_ONLY;
    auto pkt = build_client_chat(0, 210, "localcmd", "", nullptr, 0);
    auto fn = g_exports.find_by_ordinal<
        int64_t(void*, void*, const uint8_t*, uint32_t)>(1012);
    fn(&game, &su, pkt.data(), static_cast<uint32_t>(pkt.size()));
    CR_CHECK_EQ(g_mock.client_sends.size(), size_t{1});
    if (!g_mock.client_sends.empty()) {
        auto *sc = reinterpret_cast<const FakeServerChat *>(
            g_mock.client_sends[0].second.data());
        CR_CHECK(std::strstr(sc->text, "Command is local-only."));
    }
}

static void V_1012_8() {
    reset();
    FakeUnit su{}; su.kind = 0; su.id = 1;
    FakeClient cli{}; cli.player_unit = &su;
    FakeGame game{}; game.first_client = &cli;
    auto pkt = build_client_chat(0, 210, "   ", "", nullptr, 0);
    auto fn = g_exports.find_by_ordinal<
        int64_t(void*, void*, const uint8_t*, uint32_t)>(1012);
    fn(&game, &su, pkt.data(), static_cast<uint32_t>(pkt.size()));
    CR_CHECK(g_mock.client_sends.empty());
    CR_CHECK(g_mock.broadcasts.empty());
}

static void V_1012_9() {
    reset();
    FakeUnit su{}; su.kind = 0; su.id = 1;
    FakeClient cli{}; cli.player_unit = &su;
    FakeGame game{}; game.first_client = &cli;
    uint8_t tail[8] = {};
    uint32_t first_val = 5, second_val = 9;
    std::memcpy(tail, &first_val, 4);
    std::memcpy(tail + 4, &second_val, 4);
    auto pkt = build_client_chat(0, 210, "cmd", "", tail, 8);
    auto fn = g_exports.find_by_ordinal<
        int64_t(void*, void*, const uint8_t*, uint32_t)>(1012);
    fn(&game, &su, pkt.data(), static_cast<uint32_t>(pkt.size()));
    CR_CHECK_EQ(g_debug_point_a, int64_t{5});
    CR_CHECK_EQ(g_debug_point_b, int64_t{9});
}

static void V_1012_10() {
    reset();
    FakeUnit su{}; su.kind = 0; su.id = 1;
    FakeClient cli{}; cli.player_unit = &su;
    cli.unit_kind = 0; cli.unit_id = 1;
    std::strcpy(cli.name, "X");
    FakeGame game{}; game.first_client = &cli;
    std::string long_msg(300, 'A');
    auto pkt = build_client_chat(0, 1, long_msg.c_str(), "", nullptr, 0);
    auto fn = g_exports.find_by_ordinal<
        int64_t(void*, void*, const uint8_t*, uint32_t)>(1012);
    fn(&game, &su, pkt.data(), static_cast<uint32_t>(pkt.size()));
    CR_CHECK_EQ(g_mock.broadcasts.size(), size_t{1});
    if (!g_mock.broadcasts.empty()) {
        auto *sc = reinterpret_cast<const FakeServerChat *>(
            g_mock.broadcasts[0].data());
        CR_CHECK_EQ(std::strlen(sc->text), size_t(TEXT_MAX));
    }
}

static void V_1013_1() {
    reset();
    FakeRosterRecord rec{}; std::strcpy(rec.name, "Bob");
    auto fn = g_exports.find_by_ordinal<void(void*)>(1013);
    fn(&rec);
    CR_CHECK(std::strcmp(rec.alt_name, "Bob") == 0);
    CR_CHECK(std::strcmp(rec.social_name, "Bob") == 0);
}

static void V_1013_2() {
    reset();
    FakeRosterRecord rec{};
    std::strcpy(rec.name, "Bob");
    std::strcpy(rec.alt_name, "X");
    std::strcpy(rec.social_name, "Y");
    auto fn = g_exports.find_by_ordinal<void(void*)>(1013);
    fn(&rec);
    CR_CHECK(std::strcmp(rec.alt_name, "X") == 0);
    CR_CHECK(std::strcmp(rec.social_name, "Y") == 0);
}

static void V_1013_3() {
    reset();
    auto fn = g_exports.find_by_ordinal<void(void*)>(1013);
    fn(nullptr);
}

static void V_1015_1() {
    reset();
    FakeServerChat pkt{};
    pkt.opcode = OPCODE_SERVER_CHAT;
    pkt.kind = 210;
    std::strcpy(pkt.text, "done");
    pkt.color = 4;
    auto fn = g_exports.find_by_ordinal<int64_t(const uint8_t*)>(1015);
    int64_t r = fn(reinterpret_cast<const uint8_t *>(&pkt));
    CR_CHECK_EQ(r, int64_t{1});
    CR_CHECK_EQ(g_mock.console_lines.size(), size_t{1});
    if (!g_mock.console_lines.empty()) {
        CR_CHECK(g_mock.console_lines[0].text == "done");
        CR_CHECK_EQ(g_mock.console_lines[0].level, 4);
    }
    CR_CHECK_EQ(g_mock.orig_call_count, 0);
}

static void V_1015_2() {
    reset();
    FakeServerChat pkt{};
    pkt.opcode = OPCODE_SERVER_CHAT;
    pkt.kind = 210;
    std::strcpy(pkt.text, "msg");
    pkt.color = 9;
    auto fn = g_exports.find_by_ordinal<int64_t(const uint8_t*)>(1015);
    fn(reinterpret_cast<const uint8_t *>(&pkt));
    CR_CHECK_EQ(g_mock.console_lines.size(), size_t{1});
    if (!g_mock.console_lines.empty())
        CR_CHECK_EQ(g_mock.console_lines[0].level, 1);
}

static void V_1015_3() {
    reset();
    FakeServerChat pkt{};
    pkt.opcode = OPCODE_SERVER_CHAT;
    pkt.kind = static_cast<uint8_t>(CHAT_KIND_NORMAL);
    pkt.unit_kind = static_cast<int16_t>(UNIT_KIND_PLAYER);
    std::strcpy(pkt.sender, "Ann");
    std::strcpy(pkt.text, "Ann: hello");
    pkt.color = 3;
    auto fn = g_exports.find_by_ordinal<int64_t(const uint8_t*)>(1015);
    fn(reinterpret_cast<const uint8_t *>(&pkt));
    CR_CHECK_EQ(g_mock.push_chat_count, 1);
    std::string expected;
    expected += ESC_NAME;
    expected += "Ann: ";
    expected += ESC_TEXT;
    expected += "hello";
    CR_CHECK(g_mock.last_pushed_text == expected);
    /* Normal chat: a not-owned string record of chat_line_max capacity
     * and the same extra records as PushChatText. */
    CR_CHECK_EQ(g_mock.push_shape.text_size, static_cast<int64_t>(expected.size()));
    CR_CHECK_EQ(g_mock.push_shape.text_capacity, INT64_MIN | CHAT_LINE_MAX);
    CR_CHECK(g_mock.push_shape.text_terminated);
    CR_CHECK_EQ(g_mock.push_shape.channel, int64_t{0});
    CR_CHECK(g_mock.push_shape.extra_ok);
    CR_CHECK(g_mock.push_shape.zeros_ok);
    CR_CHECK_EQ(g_mock.push_shape.flag, 0);
}

/* The game's push returns nothing: a negative value left in RAX must not
 * make 1015 treat the line as unhandled and show it again through the
 * original. */
static void V_1015_3b() {
    reset();
    g_mock.push_return = -1;
    FakeServerChat pkt{};
    pkt.opcode = OPCODE_SERVER_CHAT;
    pkt.kind = static_cast<uint8_t>(CHAT_KIND_NORMAL);
    pkt.unit_kind = static_cast<int16_t>(UNIT_KIND_PLAYER);
    std::strcpy(pkt.sender, "Ann");
    std::strcpy(pkt.text, "Ann: hello");
    pkt.color = 3;
    auto fn = g_exports.find_by_ordinal<int64_t(const uint8_t*)>(1015);
    fn(reinterpret_cast<const uint8_t *>(&pkt));
    CR_CHECK_EQ(g_mock.push_chat_count, 1);
    CR_CHECK_EQ(g_mock.orig_call_count, 1);   /* the push only */
    g_mock.push_return = 1;
}

static void V_1015_4() {
    reset();
    FakeServerChat pkt{};
    pkt.opcode = OPCODE_SERVER_CHAT;
    pkt.kind = static_cast<uint8_t>(CHAT_KIND_NORMAL);
    pkt.unit_kind = static_cast<int16_t>(UNIT_KIND_PLAYER);
    std::strcpy(pkt.sender, "Ann");
    std::strcpy(pkt.text, "Ann: ");
    auto fn = g_exports.find_by_ordinal<int64_t(const uint8_t*)>(1015);
    fn(reinterpret_cast<const uint8_t *>(&pkt));
    CR_CHECK_EQ(g_mock.orig_call_count, 1);
}

static void V_1015_5() {
    reset();
    uint8_t pkt[128] = {};
    pkt[0] = 0xFF;
    auto fn = g_exports.find_by_ordinal<int64_t(const uint8_t*)>(1015);
    fn(pkt);
    CR_CHECK_EQ(g_mock.orig_call_count, 1);
}

static void V_1016_1() {
    reset();
    FakeChatData cd{}; cd.dirty = 0;
    std::memset(cd.neighbour, 0xAA, sizeof(cd.neighbour));
    FakeChatText tx{}; tx.data = "abc"; tx.length = 3;
    auto fn = g_exports.find_by_ordinal<
        void(void*, void*, int64_t, int64_t,
             int64_t, int64_t, int64_t, int64_t, int64_t, uint8_t)>(1016);
    fn(&cd, &tx, 5, 7, 0, 0, 0, 0, 0, 0);
    CR_CHECK_EQ(cd.dirty, 1);
    CR_CHECK(cd.neighbour[0] == 0xAA && cd.neighbour[2] == 0xAA);
    CR_CHECK_EQ(g_orig_push_channelFlags, int64_t{0});
    CR_CHECK_EQ(ol::cr::network::chat_keep_visible(), int(CHAT_KEEP_FRAMES));
}

static void V_1016_2() {
    reset();
    FakeChatData cd{}; cd.dirty = 0;
    FakeChatText tx{}; tx.data = ""; tx.length = 0;
    ol::cr::network::chat_keep_visible() = 0;
    auto fn = g_exports.find_by_ordinal<
        void(void*, void*, int64_t, int64_t,
             int64_t, int64_t, int64_t, int64_t, int64_t, uint8_t)>(1016);
    fn(&cd, &tx, 5, 7, 0, 0, 0, 0, 0, 0);
    CR_CHECK_EQ(ol::cr::network::chat_keep_visible(), 0);
}

static void V_1017_1() {
    reset();
    g_mock.restart_active = true;
    FakeSystemPacket sp{};
    sp.kind = SYSTEM_KIND_RELOAD_A;
    auto fn = g_exports.find_by_ordinal<int64_t(const uint8_t*)>(1017);
    int64_t r = fn(reinterpret_cast<const uint8_t*>(&sp));
    CR_CHECK_EQ(r, int64_t{0});
    CR_CHECK_EQ(g_mock.orig_call_count, 0);
}

static void V_1017_2() {
    reset();
    FakeRosterRecord rec{}; std::strcpy(rec.name, "Cid");
    g_roster_map[12] = &rec;
    g_mock.local_slot = 100;
    FakeSystemPacket sp{};
    sp.kind = SYSTEM_KIND_JOIN;
    sp.first = 0;
    sp.unit_id = 12;
    sp.color = 3;
    auto fn = g_exports.find_by_ordinal<int64_t(const uint8_t*)>(1017);
    fn(reinterpret_cast<const uint8_t*>(&sp));
    CR_CHECK_EQ(g_mock.push_chat_count, 1);
    CR_CHECK(g_mock.last_pushed_text == "Cid joined");
    /* PushChatText: a not-owned string record of chat_text_max capacity,
     * a not-owned inline record, four distinct zeroed records, channel 0,
     * flag 0, and the dirty flag set as one byte. */
    CR_CHECK_EQ(g_mock.push_shape.text_size, int64_t{10});
    CR_CHECK_EQ(g_mock.push_shape.text_capacity, INT64_MIN | CHAT_TEXT_MAX);
    CR_CHECK(g_mock.push_shape.text_terminated);
    CR_CHECK_EQ(g_mock.push_shape.channel, int64_t{0});
    CR_CHECK(g_mock.push_shape.extra_ok);
    CR_CHECK(g_mock.push_shape.zeros_ok);
    CR_CHECK_EQ(g_mock.push_shape.flag, 0);
    CR_CHECK_EQ(g_mock.chat_data.dirty, 1);
    CR_CHECK(g_mock.chat_data.neighbour[0] == 0 && g_mock.chat_data.neighbour[6] == 0);
}

static void V_1017_3() {
    reset();
    FakeUnit lu{}; lu.id = 12;
    g_mock.local_unit = &lu;
    g_mock.local_slot = 0;
    FakeSystemPacket sp{};
    sp.kind = SYSTEM_KIND_JOIN;
    sp.first = 0;
    sp.unit_id = 12;
    auto fn = g_exports.find_by_ordinal<int64_t(const uint8_t*)>(1017);
    int64_t r = fn(reinterpret_cast<const uint8_t*>(&sp));
    CR_CHECK_EQ(r, int64_t{0});
    CR_CHECK_EQ(g_mock.push_chat_count, 0);
}

static void V_1017_4() {
    reset();
    g_mock.local_slot = 100;
    FakeSystemPacket sp{};
    sp.kind = SYSTEM_KIND_LEAVE;
    sp.first = 0;
    sp.unit_id = 12;
    auto fn = g_exports.find_by_ordinal<int64_t(const uint8_t*)>(1017);
    fn(reinterpret_cast<const uint8_t*>(&sp));
    CR_CHECK_EQ(g_mock.orig_call_count, 1);
}

static void V_1017_5() {
    reset();
    FakeRosterRecord rec{}; std::strcpy(rec.name, "Cid");
    uint32_t uid = 12;
    g_roster_map[uid] = &rec;
    g_mock.local_slot = 100;

    struct Local {
        static bool sfm(const uint8_t *, char *fmt, void *a, void *b) {
            std::strcpy(fmt, "%s waves");
            auto *aa = static_cast<FakeChatArg*>(a);
            auto *bb = static_cast<FakeChatArg*>(b);
            uint64_t tagged = (54005ULL << 48) | 12ULL;
            *aa = {tagged, true};
            *bb = {0, false};
            return true;
        }
    };
    g_bindings.set_fn("game.fn.social_message_format",
        reinterpret_cast<void(*)(void)>(&Local::sfm));

    FakeSystemPacket sp{};
    sp.kind = SYSTEM_KIND_SOCIAL;
    sp.first = 0;
    sp.unit_id = uid;
    sp.color = 2;
    auto fn = g_exports.find_by_ordinal<int64_t(const uint8_t*)>(1017);
    fn(reinterpret_cast<const uint8_t*>(&sp));
    CR_CHECK_EQ(g_mock.push_chat_count, 1);
    CR_CHECK(g_mock.last_pushed_text == "Cid waves");

    g_bindings.set_fn("game.fn.social_message_format",
        reinterpret_cast<void(*)(void)>(&mock_social_message_format));
}

static void V_1017_6() {
    reset();
    struct Local {
        static bool sfm(const uint8_t *, char *fmt, void *, void *) {
            fmt[0] = '\0';
            return true;
        }
    };
    g_bindings.set_fn("game.fn.social_message_format",
        reinterpret_cast<void(*)(void)>(&Local::sfm));

    FakeSystemPacket sp{};
    sp.kind = SYSTEM_KIND_SOCIAL;
    auto fn = g_exports.find_by_ordinal<int64_t(const uint8_t*)>(1017);
    fn(reinterpret_cast<const uint8_t*>(&sp));
    CR_CHECK_EQ(g_mock.orig_call_count, 1);

    g_bindings.set_fn("game.fn.social_message_format",
        reinterpret_cast<void(*)(void)>(&mock_social_message_format));
}

static void V_1017_7() {
    reset();
    struct Local {
        static bool sfm(const uint8_t *, char *fmt, void *, void *) {
            fmt[0] = '\0';
            return false;
        }
    };
    g_bindings.set_fn("game.fn.social_message_format",
        reinterpret_cast<void(*)(void)>(&Local::sfm));

    FakeSystemPacket sp{};
    sp.kind = SYSTEM_KIND_SOCIAL;
    auto fn = g_exports.find_by_ordinal<int64_t(const uint8_t*)>(1017);
    int64_t r = fn(reinterpret_cast<const uint8_t*>(&sp));
    CR_CHECK_EQ(r, int64_t{0});
    CR_CHECK_EQ(g_mock.push_chat_count, 0);

    g_bindings.set_fn("game.fn.social_message_format",
        reinterpret_cast<void(*)(void)>(&mock_social_message_format));
}

static void V_1018_1() {
    reset();
    FakeRosterRecord rec{}; std::strcpy(rec.name, "Five");
    g_roster_map[5] = &rec;
    uint64_t tagged = (54005ULL << 48) | 5ULL;
    auto fn = g_exports.find_by_ordinal<void*(uint64_t)>(1018);
    void *r = fn(tagged);
    CR_CHECK(r == &rec);
}

static void V_1018_2() {
    reset();
    FakeRosterRecord rec{}; std::strcpy(rec.name, "Five");
    g_roster_map[5] = &rec;
    auto fn = g_exports.find_by_ordinal<void*(uint64_t)>(1018);
    CR_CHECK(fn(5) == &rec);
}

static void V_1018_3() {
    reset();
    auto fn = g_exports.find_by_ordinal<void*(uint64_t)>(1018);
    CR_CHECK(fn(0) == nullptr);
    CR_CHECK(fn(1ULL << 32) == nullptr);
    CR_CHECK(fn((1ULL << 40) + 5) == nullptr);
}

static void V_1019_1() {
    reset();
    FakeRosterRecord rec{}; std::strcpy(rec.name, "Dee");
    uint64_t tagged = (54005ULL << 48) | 4ULL;
    g_roster_map[4] = &rec;

    // The text sits behind a pointer; the record's own bytes are not text.
    static const char kLeft[] = "%s left";
    FakeChatFormat fmt{kLeft, 7, 7};
    FakeChatArg arg1{tagged, true}, arg2{0, false};
    FakeOwnedString s1{}, s2{};

    auto fn = g_exports.find_by_ordinal<
        void(void*, uint8_t, int64_t, void*, void*, void*, void*)>(1019);
    fn(&fmt, 5, 0, &arg1, &arg2, &s1, &s2);
    CR_CHECK_EQ(g_mock.push_chat_count, 1);
    CR_CHECK(g_mock.last_pushed_text == "Dee left");
    CR_CHECK(!arg1.present);
}

static void V_1019_2() {
    reset();
    // No %s: exactly `length` bytes of the text are used.
    static const char kPlain[] = "plain text";
    FakeChatFormat fmt{kPlain, 5, 10};
    FakeChatArg arg1{0, false}, arg2{0, false};

    auto fn = g_exports.find_by_ordinal<
        void(void*, uint8_t, int64_t, void*, void*, void*, void*)>(1019);
    fn(&fmt, 3, 0, &arg1, &arg2, nullptr, nullptr);
    CR_CHECK_EQ(g_mock.push_chat_count, 1);
    CR_CHECK(g_mock.last_pushed_text == "plain");
}

static void V_1019_3() {
    reset();
    FakeChatFormat fmt{};
    fmt.length = 0;
    char owned_data[] = "hello";
    FakeOwnedString s1{owned_data, 5, 5, true};
    FakeChatArg arg1{0, false}, arg2{0, false};

    auto fn = g_exports.find_by_ordinal<
        void(void*, uint8_t, int64_t, void*, void*, void*, void*)>(1019);
    fn(&fmt, 3, 0, &arg1, &arg2, &s1, nullptr);
    CR_CHECK_EQ(g_mock.push_chat_count, 0);
    CR_CHECK(!g_freed_ptrs.empty());
    CR_CHECK(!s1.owns);
}

/* A string whose capacity carries the not-owned bit is used as an argument
 * but never freed; its owns flag is still cleared. */
static void V_1019_4() {
    reset();
    static const char kJoined[] = "%s joined";
    FakeChatFormat fmt{kJoined, 9, 9};
    char name[] = "Akara";
    FakeOwnedString s1{name, 5, 5 | INT64_MIN, true};
    FakeChatArg arg1{0, true}, arg2{0, false};

    auto fn = g_exports.find_by_ordinal<
        void(void*, uint8_t, int64_t, void*, void*, void*, void*)>(1019);
    fn(&fmt, 3, 0, &arg1, &arg2, &s1, nullptr);
    CR_CHECK_EQ(g_mock.push_chat_count, 1);
    CR_CHECK(g_mock.last_pushed_text == "Akara joined");
    CR_CHECK(g_freed_ptrs.empty());
    CR_CHECK(!s1.owns);
}

static void V_1020_1() {
    reset();
    auto fn = g_exports.find_by_ordinal<int64_t(int32_t)>(1020);
    fn(4);
    CR_CHECK(!g_mock.forget_client_ids.empty());
    CR_CHECK_EQ(g_mock.forget_client_ids[0], 4);
    CR_CHECK_EQ(g_mock.orig_call_count, 1);
    CR_CHECK(!g_mock.tcpenv_forget_ids.empty());
    CR_CHECK_EQ(g_mock.tcpenv_forget_ids[0], 4);
}

static void V_1020_2() {
    reset();
    auto fn = g_exports.find_by_ordinal<int64_t(int32_t)>(1020);
    fn(0);
    CR_CHECK_EQ(g_mock.orig_call_count, 1);
    CR_CHECK(g_mock.forget_client_ids.empty());
}

static void V_1021_1() {
    reset();
    ol::cr::network::current_client_ref() = 4;
    auto fn = g_exports.find_by_ordinal<int64_t(int32_t)>(1021);
    int64_t r = fn(4);
    CR_CHECK_EQ(r, int64_t{1});
    CR_CHECK_EQ(g_mock.orig_call_count, 0);
    CR_CHECK_EQ(g_mock.raw_sends.size(), size_t{1});
    if (!g_mock.raw_sends.empty()) {
        CR_CHECK_EQ(g_mock.raw_sends[0].first, 4);
        /* The game takes a begin/end span, not a bare packet pointer. */
        CR_CHECK_EQ(g_mock.raw_sends[0].second.size(), size_t{4});
        CR_CHECK_EQ(g_mock.raw_sends[0].second[0], OPCODE_SERVER_GAME_EXIT);
        CR_CHECK(g_mock.raw_send_servers[0] == reinterpret_cast<void *>(0xBEEF));
    }
}

static void V_1021_2() {
    reset();
    ol::cr::network::current_client_ref() = 0;
    auto fn = g_exports.find_by_ordinal<int64_t(int32_t)>(1021);
    fn(5);
    CR_CHECK_EQ(g_mock.orig_call_count, 1);
}

static void V_1022_1() {
    reset();
    ol::cr::network::active() = true;
    g_session = {SESSION_KIND_TCPIP, 0, (void *)0x1};
    auto fn = g_exports.find_by_ordinal<int64_t()>(1022);
    int64_t r = fn();
    CR_CHECK_EQ(r, int64_t{0});
    CR_CHECK_EQ(g_mock.leave_request_count, 1);
    CR_CHECK(g_mock.leave_session == &g_session);
    CR_CHECK(ol::cr::network::leave_requested());
    CR_CHECK_EQ(g_mock.orig_call_count, 0);
}

static void V_1022_2() {
    reset();
    ol::cr::network::active() = true;
    ol::cr::network::leave_requested() = true;
    ol::cr::network::leave_connection() = (void *)0x1;
    g_session = {SESSION_KIND_TCPIP, 0, (void *)0x1};
    auto fn = g_exports.find_by_ordinal<int64_t()>(1022);
    int64_t r = fn();
    CR_CHECK_EQ(r, int64_t{0});
    CR_CHECK_EQ(g_mock.leave_request_count, 0);
}

static void V_1022_4() {
    reset();
    ol::cr::network::active() = true;
    g_session = {SESSION_KIND_TCPIP, 0, (void *)0x1};
    g_mock.session_status = 1;
    auto fn = g_exports.find_by_ordinal<int64_t()>(1022);
    fn();
    CR_CHECK_EQ(g_mock.leave_request_count, 0);
    CR_CHECK(!g_mock.record_end_reasons.empty());
    CR_CHECK(g_mock.record_end_reasons[0] == "game shutdown started");
    CR_CHECK_EQ(g_mock.orig_call_count, 1);
    CR_CHECK(!ol::cr::network::leave_requested());
}

static void V_1022_5() {
    reset();
    ol::cr::network::active() = true;
    ol::cr::network::leave_requested() = true;
    ol::cr::network::leave_connection() = (void *)0xA;
    g_session = {SESSION_KIND_TCPIP, 0, (void *)0xB};
    auto fn = g_exports.find_by_ordinal<int64_t()>(1022);
    CR_CHECK_EQ(fn(), int64_t{0});
    CR_CHECK_EQ(g_mock.leave_request_count, 1);
    CR_CHECK_EQ(g_mock.orig_call_count, 0);
    CR_CHECK(ol::cr::network::leave_requested());
    CR_CHECK(ol::cr::network::leave_connection() == (void *)0xB);

    /* The fresh request now blocks a second one on the same connection. */
    CR_CHECK_EQ(fn(), int64_t{0});
    CR_CHECK_EQ(g_mock.leave_request_count, 1);
}

static void V_1022_3() {
    reset();
    ol::cr::network::active() = true;
    g_session = {0, 0, nullptr};
    auto fn = g_exports.find_by_ordinal<int64_t()>(1022);
    fn();
    CR_CHECK(!g_mock.record_end_reasons.empty());
    CR_CHECK(g_mock.record_end_reasons[0] == "game shutdown started");
    CR_CHECK_EQ(g_mock.orig_call_count, 1);
    CR_CHECK_EQ(g_mock.publish_count, 2);
    CR_CHECK_EQ(g_mock.tcpenv_reset_count, 1);
    CR_CHECK_EQ(g_mock.hostui_reset_count, 1);
    CR_CHECK(!ol::cr::network::active());
}

static void V_1023_1() {
    reset();
    ol::cr::network::active() = true;
    auto fn = g_exports.find_by_ordinal<int64_t(void*)>(1023);
    fn(nullptr);
    CR_CHECK(!g_mock.record_end_reasons.empty());
    CR_CHECK(g_mock.record_end_reasons[0] == "server ended the game");
    CR_CHECK_EQ(g_mock.orig_call_count, 1);
    CR_CHECK(!ol::cr::network::active());
}

static void V_1023_2() {
    reset();
    ol::cr::network::active() = true;
    ol::cr::network::leave_requested() = true;
    ol::cr::network::leave_connection() = g_session.connection;
    auto fn = g_exports.find_by_ordinal<int64_t(void*)>(1023);
    fn(nullptr);
    CR_CHECK(!g_mock.record_end_reasons.empty());
    CR_CHECK(g_mock.record_end_reasons[0] == "leave request completed");
    CR_CHECK_EQ(g_mock.orig_call_count, 1);
    CR_CHECK(!ol::cr::network::leave_requested());
    CR_CHECK(ol::cr::network::leave_connection() == nullptr);
}

static void V_1023_3() {
    reset();
    ol::cr::network::active() = true;
    g_session = {SESSION_KIND_TCPIP, 0, (void *)0x1};
    auto fn1023 = g_exports.find_by_ordinal<int64_t(void*)>(1023);
    fn1023(nullptr);
    CR_CHECK_EQ(g_mock.orig_call_count, 1);
    CR_CHECK(ol::cr::network::server_ending());
    CR_CHECK(!ol::cr::network::active());
    CR_CHECK_EQ(g_mock.tcpenv_reset_count, 0);
    CR_CHECK_EQ(g_mock.hostui_reset_count, 0);

    auto fn1022 = g_exports.find_by_ordinal<int64_t()>(1022);
    fn1022();
    CR_CHECK_EQ(g_mock.leave_request_count, 0);
    CR_CHECK_EQ(g_mock.orig_call_count, 2);
    CR_CHECK_EQ(g_mock.tcpenv_reset_count, 1);
    CR_CHECK_EQ(g_mock.hostui_reset_count, 1);
    CR_CHECK(!ol::cr::network::server_ending());
    CR_CHECK(!ol::cr::network::leave_requested());
    CR_CHECK(!ol::cr::network::active());
    CR_CHECK(!ol::cr::network::connecting());
}

static void V_1024_1() {
    reset();
    g_session = {SESSION_KIND_TCPIP, 0, (void *)0x1};
    auto fn = g_exports.find_by_ordinal<uint32_t()>(1024);
    uint32_t r = fn();
    CR_CHECK_EQ(r, uint32_t{1});
    CR_CHECK_EQ(g_mock.leave_request_count, 1);
    CR_CHECK(g_mock.leave_session == &g_session);
    CR_CHECK(ol::cr::network::leave_requested());
}

static void V_1030_1() {
    reset();
    FakePlayerData pd{}; std::strcpy(pd.name, "Eve");
    FakeUnit pu{}; pu.data = &pd;
    FakeClient cli{}; cli.unit_id = 1; cli.player_unit = &pu;
    std::strcpy(cli.name, "Eve");
    FakeClient other{}; other.unit_id = 2; other.player_unit = nullptr;
    std::strcpy(other.name, "eve");
    other.next = nullptr;
    cli.next = &other;
    FakeGame game{}; game.first_client = &cli;
    game.content_tier = CT_EXPANSION;
    game.level_base = -1;
    game.level_spread = static_cast<uint8_t>(LEVEL_SPREAD_NONE);
    cli.game = &game; other.game = &game;
    g_mock.save_summary = {true, "Eve", CT_EXPANSION, 10};
    g_mock.admit_result = true;

    auto fn = g_exports.find_by_ordinal<
        uint32_t(void*, void*, void*)>(1030);
    uint32_t r = fn(&cli, &game, nullptr);
    CR_CHECK_EQ(r, uint32_t(61953));
    CR_CHECK_EQ(g_mock.orig_call_count, 0);
}

static void V_1030_2() {
    reset();
    FakeClient cli{}; cli.unit_id = 1; std::strcpy(cli.name, "X");
    FakeGame game{}; game.first_client = &cli; cli.next = nullptr;
    game.content_tier = CT_EXPANSION;
    game.level_base = -1;
    game.level_spread = static_cast<uint8_t>(LEVEL_SPREAD_NONE);
    cli.game = &game;
    g_mock.save_summary = {true, "X", CT_THIRD, 10};
    g_mock.admit_result = true;

    auto fn = g_exports.find_by_ordinal<
        uint32_t(void*, void*, void*)>(1030);
    uint32_t r = fn(&cli, &game, nullptr);
    CR_CHECK_EQ(r, uint32_t(61954));
}

static void V_1030_3() {
    reset();
    FakeClient cli{}; cli.unit_id = 1; std::strcpy(cli.name, "X");
    FakeGame game{}; game.first_client = &cli; cli.next = nullptr;
    game.content_tier = CT_THIRD;
    game.level_base = -1;
    game.level_spread = static_cast<uint8_t>(LEVEL_SPREAD_NONE);
    cli.game = &game;
    g_mock.save_summary = {true, "X", CT_EXPANSION, 10};
    g_mock.admit_result = true;

    auto fn = g_exports.find_by_ordinal<
        uint32_t(void*, void*, void*)>(1030);
    uint32_t r = fn(&cli, &game, nullptr);
    CR_CHECK_EQ(r, uint32_t(61955));
}

static void V_1030_4() {
    reset();
    FakeClient cli{}; cli.unit_id = 1; std::strcpy(cli.name, "X");
    FakeGame game{}; game.first_client = &cli; cli.next = nullptr;
    game.content_tier = CT_EXPANSION;
    game.level_base = 30;
    game.level_spread = 5;
    cli.game = &game;
    g_mock.save_summary = {true, "X", CT_EXPANSION, 40};
    g_mock.admit_result = true;

    auto fn = g_exports.find_by_ordinal<
        uint32_t(void*, void*, void*)>(1030);
    uint32_t r = fn(&cli, &game, nullptr);
    CR_CHECK_EQ(r, uint32_t(61957));
}

static void V_1030_5() {
    reset();
    FakeClient cli{}; cli.unit_id = 1; std::strcpy(cli.name, "X");
    FakeGame game{}; game.first_client = &cli; cli.next = nullptr;
    game.content_tier = CT_EXPANSION;
    game.level_base = -1;
    game.level_spread = static_cast<uint8_t>(LEVEL_SPREAD_NONE);
    cli.game = &game;
    g_mock.save_summary = {true, "X", CT_EXPANSION, 10};
    g_mock.admit_result = false;

    auto fn = g_exports.find_by_ordinal<
        uint32_t(void*, void*, void*)>(1030);
    uint32_t r = fn(&cli, &game, nullptr);
    CR_CHECK_EQ(r, uint32_t(61956));
    /* The error packet reaches server_send_raw as a span of exactly the packet size. */
    CR_CHECK_EQ(g_mock.raw_sends.size(), size_t{1});
    if (!g_mock.raw_sends.empty()) {
        const auto &sent = g_mock.raw_sends[0];
        CR_CHECK_EQ(sent.first, 1);
        CR_CHECK_EQ(sent.second.size(), sizeof(FakeServerError));
        if (sent.second.size() == sizeof(FakeServerError)) {
            FakeServerError pkt;
            std::memcpy(&pkt, sent.second.data(), sizeof pkt);
            CR_CHECK_EQ(pkt.opcode, OPCODE_SERVER_ERROR);
            CR_CHECK_EQ(pkt.error, int32_t{61956});
        }
    }
}

static void V_1030_6() {
    reset();
    FakeClient cli{}; cli.unit_id = 2; std::strcpy(cli.name, "X");
    FakeGame game{}; game.first_client = &cli; cli.next = nullptr;
    game.content_tier = CT_EXPANSION;
    game.level_base = -1;
    game.level_spread = static_cast<uint8_t>(LEVEL_SPREAD_NONE);
    cli.game = &game;
    g_mock.save_summary = {true, "X", CT_EXPANSION, 10};
    g_mock.admit_result = true;
    g_mock.orig_return = 0;

    auto fn = g_exports.find_by_ordinal<
        uint32_t(void*, void*, void*)>(1030);
    uint32_t r = fn(&cli, &game, nullptr);
    CR_CHECK_EQ(r, uint32_t{0});
    CR_CHECK_EQ(g_mock.player_events.size(), size_t{1});
}

static void V_1030_7() {
    reset();
    FakeClient cli{}; cli.unit_id = 2; std::strcpy(cli.name, "X");
    FakeGame game{}; game.first_client = &cli; cli.next = nullptr;
    game.content_tier = CT_EXPANSION;
    game.level_base = -1;
    game.level_spread = static_cast<uint8_t>(LEVEL_SPREAD_NONE);
    cli.game = &game;
    g_mock.save_summary = {true, "X", CT_EXPANSION, 10};
    g_mock.admit_result = true;
    g_mock.orig_return = 17;

    auto fn = g_exports.find_by_ordinal<
        uint32_t(void*, void*, void*)>(1030);
    uint32_t r = fn(&cli, &game, nullptr);
    CR_CHECK_EQ(r, uint32_t{17});
    CR_CHECK(!g_mock.raw_sends.empty());
    CR_CHECK(!g_mock.tcpenv_forget_ids.empty());
}

/* The name is read through unit.data, bounded by unit_name_max, and client_player_unit gets an explicit 0 flag. */
static void V_1030_player_data_name() {
    reset();
    FakePlayerData own_pd{}; std::strcpy(own_pd.name, "Eve");
    FakePlayerData other_pd{}; std::strcpy(other_pd.name, "EVE");
    FakeUnit own_u{}; own_u.data = &own_pd;
    FakeUnit other_u{}; other_u.data = &other_pd;
    FakeClient cli{}; cli.unit_id = 1; cli.player_unit = &own_u; std::strcpy(cli.name, "a");
    FakeClient other{}; other.unit_id = 2; other.player_unit = &other_u; std::strcpy(other.name, "b");
    cli.next = &other;
    FakeGame game{}; game.first_client = &cli;
    game.content_tier = CT_EXPANSION;
    game.level_base = -1;
    game.level_spread = static_cast<uint8_t>(LEVEL_SPREAD_NONE);
    cli.game = &game; other.game = &game;
    g_mock.admit_result = true;

    auto fn = g_exports.find_by_ordinal<uint32_t(void*, void*, void*)>(1030);
    CR_CHECK_EQ(fn(&cli, &game, nullptr), uint32_t(61953));
    CR_CHECK_EQ(g_mock.orig_call_count, 0);
    CR_CHECK_EQ(g_mock.player_unit_flags.size(), size_t{2});
    for (int32_t f : g_mock.player_unit_flags) CR_CHECK_EQ(f, int32_t{0});

    /* A different name in the player data admits the player. */
    reset();
    std::strcpy(other_pd.name, "Zed");
    g_mock.admit_result = true;
    CR_CHECK_EQ(fn(&cli, &game, nullptr), uint32_t(0));
    CR_CHECK_EQ(g_mock.orig_call_count, 1);
}

static void V_1030_unterminated_name() {
    reset();
    /* No terminator within unit_name_max: the read must stop at the bound, not run on. */
    auto *own_pd = new FakePlayerData;
    auto *other_pd = new FakePlayerData;
    std::memset(own_pd->name, 'A', sizeof own_pd->name);
    std::memset(other_pd->name, 'a', sizeof other_pd->name);
    FakeUnit own_u{}; own_u.data = own_pd;
    FakeUnit other_u{}; other_u.data = other_pd;
    FakeClient cli{}; cli.unit_id = 1; cli.player_unit = &own_u;
    FakeClient other{}; other.unit_id = 2; other.player_unit = &other_u;
    cli.next = &other;
    FakeGame game{}; game.first_client = &cli;
    game.content_tier = CT_EXPANSION;
    game.level_base = -1;
    game.level_spread = static_cast<uint8_t>(LEVEL_SPREAD_NONE);
    cli.game = &game; other.game = &game;
    g_mock.admit_result = true;

    auto fn = g_exports.find_by_ordinal<uint32_t(void*, void*, void*)>(1030);
    CR_CHECK_EQ(fn(&cli, &game, nullptr), uint32_t(61953));
    delete own_pd;
    delete other_pd;
}

static void V_1030_no_player_data() {
    reset();
    /* A unit without player data falls back to the client name. */
    FakeUnit own_u{}; own_u.data = nullptr;
    FakeClient cli{}; cli.unit_id = 1; cli.player_unit = &own_u; std::strcpy(cli.name, "Bob");
    FakeClient other{}; other.unit_id = 2; other.player_unit = nullptr; std::strcpy(other.name, "bob");
    cli.next = &other;
    FakeGame game{}; game.first_client = &cli;
    game.content_tier = CT_EXPANSION;
    game.level_base = -1;
    game.level_spread = static_cast<uint8_t>(LEVEL_SPREAD_NONE);
    cli.game = &game; other.game = &game;
    g_mock.admit_result = true;

    auto fn = g_exports.find_by_ordinal<uint32_t(void*, void*, void*)>(1030);
    CR_CHECK_EQ(fn(&cli, &game, nullptr), uint32_t(61953));
}

static void V_1030_8() {
    reset();
    FakeClient cli{}; cli.unit_id = 3; std::strcpy(cli.name, "X");
    FakeGame game{}; game.first_client = &cli; cli.next = nullptr;
    game.content_tier = CT_EXPANSION;
    game.level_base = -1;
    game.level_spread = static_cast<uint8_t>(LEVEL_SPREAD_NONE);
    cli.game = &game;
    g_mock.save_summary = {true, "X", CT_EXPANSION, 10};
    g_mock.admit_result = false;

    auto fn = g_exports.find_by_ordinal<uint32_t(void*, void*, void*)>(1030);
    CR_CHECK_EQ(fn(&cli, &game, nullptr), uint32_t(61956));
    CR_CHECK_EQ(g_mock.orig_call_count, 0);
    CR_CHECK_EQ(g_mock.raw_sends.size(), size_t{1});
    if (!g_mock.raw_sends.empty()) CR_CHECK_EQ(g_mock.raw_sends[0].first, 3);
    CR_CHECK_EQ(g_mock.tcpenv_forget_ids.size(), size_t{1});
    if (!g_mock.tcpenv_forget_ids.empty()) CR_CHECK_EQ(g_mock.tcpenv_forget_ids[0], 3);
}

static void V_1031_1() {
    reset();
    ol::cr::network::active() = true;
    FakeServerError err_pkt{};
    err_pkt.opcode = OPCODE_SERVER_ERROR;
    err_pkt.error = 61956;
    FakeByteSpan span{reinterpret_cast<const uint8_t*>(&err_pkt),
                      reinterpret_cast<const uint8_t*>(&err_pkt) +
                          sizeof(err_pkt)};
    auto fn = g_exports.find_by_ordinal<int64_t(void*)>(1031);
    fn(&span);
    CR_CHECK_EQ(g_mock.end_screen_shown, ES_ENVIRONMENT);
    CR_CHECK_EQ(g_mock.orig_call_count, 0);
    CR_CHECK(!ol::cr::network::active());
    CR_CHECK_EQ(g_mock.tcpenv_reset_count, 1);
    CR_CHECK_EQ(g_mock.hostui_reset_count, 1);
}

static void V_1031_2() {
    reset();
    uint8_t tiny[1] = {OPCODE_SERVER_ERROR};
    FakeByteSpan span{tiny, tiny + 1};
    auto fn = g_exports.find_by_ordinal<int64_t(void*)>(1031);
    fn(&span);
    CR_CHECK_EQ(g_mock.end_screen_shown, ES_GENERIC);
}

static void V_1031_3() {
    reset();
    uint8_t pkt[16] = {0xFF};
    FakeByteSpan span{pkt, pkt + 16};
    auto fn = g_exports.find_by_ordinal<int64_t(void*)>(1031);
    fn(&span);
    CR_CHECK_EQ(g_mock.orig_call_count, 1);
}

static void V_1031_4() {
    reset();
    uint8_t pkt[1] = {};
    FakeByteSpan span{pkt, pkt};
    auto fn = g_exports.find_by_ordinal<int64_t(void*)>(1031);
    int64_t r = fn(&span);
    CR_CHECK_EQ(r, int64_t{0});
    CR_CHECK_EQ(g_mock.orig_call_count, 0);
}

static void V_1035_1() {
    reset();
    auto fn = g_exports.find_by_ordinal<
        int64_t(void*, uint32_t, uint32_t, uint32_t,
                uint8_t, uint8_t, uint16_t, uint16_t,
                uint8_t, uint8_t, uint32_t)>(1035);
    fn(nullptr, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10);
    CR_CHECK_EQ(g_mock.client_sent_packets.size(), size_t{1});
    if (!g_mock.client_sent_packets.empty())
        CR_CHECK_EQ(g_mock.client_sent_packets[0].size(), size_t{20});
}

static void V_1036_1() {
    reset();
    auto fn = g_exports.find_by_ordinal<
        int64_t(void*, uint32_t, uint32_t, uint32_t,
                uint16_t, uint16_t, uint8_t, uint8_t, uint32_t)>(1036);
    fn(nullptr, 1, 2, 3, 4, 5, 6, 7, 8);
    CR_CHECK_EQ(g_mock.client_sent_packets.size(), size_t{1});
    if (!g_mock.client_sent_packets.empty())
        CR_CHECK_EQ(g_mock.client_sent_packets[0].size(), size_t{18});
}

static void V_1037_1() {
    reset();
    auto fn = g_exports.find_by_ordinal<
        int64_t(void*, uint32_t, uint32_t, uint16_t,
                uint8_t, uint8_t)>(1037);
    fn(nullptr, 3, 70000, 7, 8, 9);
    CR_CHECK_EQ(g_mock.client_sent_packets.size(), size_t{1});
    if (!g_mock.client_sent_packets.empty())
        CR_CHECK_EQ(g_mock.client_sent_packets[0].size(), size_t{9});
}

static void V_1032_1() {
    reset();
    FakeUnit lu{}; g_mock.local_unit = &lu; g_mock.local_slot = 0;
    auto send_fn = g_exports.find_by_ordinal<
        int64_t(void*, uint32_t, uint32_t, uint32_t,
                uint8_t, uint8_t, uint16_t, uint16_t,
                uint8_t, uint8_t, uint32_t)>(1035);
    send_fn(nullptr, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10);
    CR_CHECK(!g_mock.client_sent_packets.empty());
    auto &pkt = g_mock.client_sent_packets[0];
    g_mock.stats_set.clear();
    g_mock.path_target = {};
    g_mock.extra_set = -1;
    auto recv_fn = g_exports.find_by_ordinal<void(const uint8_t*)>(1032);
    recv_fn(pkt.data());
    bool found_life = false, found_mana = false, found_stam = false;
    for (auto &s : g_mock.stats_set) {
        if (s.stat == STAT_LIFE)    { CR_CHECK_EQ(s.val, int64_t{100}); found_life = true; }
        if (s.stat == STAT_MANA)    { CR_CHECK_EQ(s.val, int64_t{200}); found_mana = true; }
        if (s.stat == STAT_STAMINA) { CR_CHECK_EQ(s.val, int64_t{300}); found_stam = true; }
    }
    CR_CHECK(found_life); CR_CHECK(found_mana); CR_CHECK(found_stam);
    CR_CHECK_EQ(g_mock.path_target.x, uint32_t{6});
    CR_CHECK_EQ(g_mock.path_target.y, uint32_t{7});
    CR_CHECK_EQ(g_mock.path_target.tx, uint32_t{14});
    CR_CHECK_EQ(g_mock.path_target.ty, uint32_t{16});
    CR_CHECK_EQ(g_mock.extra_set, int64_t{17});
}

static void V_1032_2() {
    reset();
    FakeUnit lu{}; g_mock.local_unit = &lu; g_mock.local_slot = 0;
    auto send_fn = g_exports.find_by_ordinal<
        int64_t(void*, uint32_t, uint32_t, uint32_t,
                uint8_t, uint8_t, uint16_t, uint16_t,
                uint8_t, uint8_t, uint32_t)>(1035);
    send_fn(nullptr, 1, 2, 3, 4, 5, 100, 100, 200, 0, 10);
    auto &pkt = g_mock.client_sent_packets[0];
    g_mock.stats_set.clear();
    auto recv_fn = g_exports.find_by_ordinal<void(const uint8_t*)>(1032);
    recv_fn(pkt.data());
    int32_t sx = 200 - 256;
    uint32_t expect_tx = (100 + sx + 4096) % 4096;
    CR_CHECK_EQ(g_mock.path_target.tx, expect_tx);
}

static void V_1032_3() {
    reset();
    FakeUnit lu{}; g_mock.local_unit = &lu; g_mock.local_slot = 0;
    auto send_fn = g_exports.find_by_ordinal<
        int64_t(void*, uint32_t, uint32_t, uint32_t,
                uint8_t, uint8_t, uint16_t, uint16_t,
                uint8_t, uint8_t, uint32_t)>(1035);
    send_fn(nullptr, 1, 2, 3, 4, 5, 100, 100, 128, 0, 10);
    auto &pkt = g_mock.client_sent_packets[0];
    g_mock.stats_set.clear();
    auto recv_fn = g_exports.find_by_ordinal<void(const uint8_t*)>(1032);
    recv_fn(pkt.data());
    CR_CHECK_EQ(g_mock.path_target.tx, uint32_t{(100 + 128) % 4096});
}

static void V_1032_4() {
    reset();
    FakeUnit lu{}; g_mock.local_unit = &lu; g_mock.local_slot = 0;
    g_mock.unit_mode_val = MODE_DEAD;
    auto send_fn = g_exports.find_by_ordinal<
        int64_t(void*, uint32_t, uint32_t, uint32_t,
                uint8_t, uint8_t, uint16_t, uint16_t,
                uint8_t, uint8_t, uint32_t)>(1035);
    send_fn(nullptr, 5, 2, 3, 4, 5, 6, 7, 8, 9, 10);
    auto &pkt = g_mock.client_sent_packets[0];
    g_mock.stats_set.clear();
    auto recv_fn = g_exports.find_by_ordinal<void(const uint8_t*)>(1032);
    recv_fn(pkt.data());
    CR_CHECK_EQ(g_mock.set_mode_count, 1);
    CR_CHECK_EQ(g_mock.refresh_count, 1);
}

static void V_1032_5() {
    reset();
    g_mock.local_unit = nullptr;
    uint8_t wrong[32] = {0xFF};
    auto recv_fn = g_exports.find_by_ordinal<void(const uint8_t*)>(1032);
    recv_fn(wrong);
    CR_CHECK(g_mock.stats_set.empty());
    recv_fn(nullptr);
    CR_CHECK(g_mock.stats_set.empty());
}

static void V_1032_6() {
    ol::cr::ExportTable bare;
    ol_cr_register_network(bare.get(), g_bindings.get());
    reset();
    FakeUnit lu{}; g_mock.local_unit = &lu; g_mock.local_slot = 0;
    auto send_fn = bare.find_by_ordinal<
        int64_t(void*, uint32_t, uint32_t, uint32_t,
                uint8_t, uint8_t, uint16_t, uint16_t,
                uint8_t, uint8_t, uint32_t)>(1035);
    send_fn(nullptr, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10);
    CR_CHECK(!g_mock.client_sent_packets.empty());
    auto &pkt = g_mock.client_sent_packets[0];
    g_mock.path_target = {};
    g_mock.extra_set = -1;
    bare.find_by_ordinal<void(const uint8_t*)>(1032)(pkt.data());
    CR_CHECK(g_mock.stats_set.empty());
    CR_CHECK_EQ(g_mock.path_target.x, uint32_t{6});
    CR_CHECK_EQ(g_mock.path_target.tx, uint32_t{14});
    CR_CHECK_EQ(g_mock.extra_set, int64_t{17});
    global_setup();
}

static void V_1034_1() {
    reset();
    FakeUnit lu{}; g_mock.local_unit = &lu; g_mock.local_slot = 0;
    auto send_fn = g_exports.find_by_ordinal<
        int64_t(void*, uint32_t, uint32_t, uint16_t,
                uint8_t, uint8_t)>(1037);
    send_fn(nullptr, 9, 10, 20, 0, 0);
    auto &pkt = g_mock.client_sent_packets[0];
    g_mock.stats_set.clear();
    auto recv_fn = g_exports.find_by_ordinal<void(const uint8_t*)>(1034);
    recv_fn(pkt.data());
    bool found_stam = false;
    for (auto &s : g_mock.stats_set)
        if (s.stat == STAT_STAMINA) { CR_CHECK_EQ(s.val, int64_t{900}); found_stam = true; }
    CR_CHECK(found_stam);
}

static void V_1107_1() {
    reset();
    FakeSession ses{0, 0, nullptr};
    uint8_t data[4] = {0x01, 0, 0, 0};
    FakeByteSpan span{data, data + 4};
    auto fn = g_exports.find_by_ordinal<int64_t(void*, void*)>(1107);
    fn(&ses, &span);
    CR_CHECK_EQ(g_mock.orig_call_count, 1);
}

static void V_1107_2() {
    reset();
    g_session = {SESSION_KIND_TCPIP, 0, (void *)0x1};
    uint8_t data[4] = {OPCODE_PING, 0, 0, 0};
    FakeByteSpan span{data, data + 4};
    auto fn = g_exports.find_by_ordinal<int64_t(void*, void*)>(1107);
    fn(&g_session, &span);
    CR_CHECK_EQ(g_mock.orig_call_count, 1);
}

static void V_1107_3() {
    reset();
    g_session = {SESSION_KIND_TCPIP, 0, (void *)0x1};
    g_mock.classify_outgoing_result = OL_CR_OUT_QUEUED;
    uint8_t data[4] = {0x01, 0, 0, 0};
    FakeByteSpan span{data, data + 4};
    auto fn = g_exports.find_by_ordinal<int64_t(void*, void*)>(1107);
    int64_t r = fn(&g_session, &span);
    CR_CHECK_EQ(r, int64_t{0});
    CR_CHECK_EQ(g_mock.orig_call_count, 0);
}

static void V_1107_4() {
    reset();
    g_session = {SESSION_KIND_TCPIP, 0, (void *)0x1};
    g_mock.deliver_manifest_result = false;
    uint8_t data[4] = {OPCODE_HANDSHAKE, 0, 0, 0};
    FakeByteSpan span{data, data + 4};
    auto fn = g_exports.find_by_ordinal<int64_t(void*, void*)>(1107);
    int64_t r = fn(&g_session, &span);
    CR_CHECK_EQ(r, int64_t{0});
    CR_CHECK_EQ(g_mock.end_screen_shown, ES_ENVIRONMENT);
}

static void V_1107_5() {
    reset();
    g_session = {SESSION_KIND_TCPIP, 0, (void *)0x1};
    g_mock.classify_outgoing_result = OL_CR_OUT_OVERFLOW;
    uint8_t data[4] = {0x01, 0, 0, 0};
    FakeByteSpan span{data, data + 4};
    auto fn = g_exports.find_by_ordinal<int64_t(void*, void*)>(1107);
    fn(&g_session, &span);
    CR_CHECK_EQ(g_mock.end_screen_shown, ES_ENVIRONMENT);
    CR_CHECK_EQ(g_mock.tcpenv_reset_count, 1);
}

static void V_1110_1() {
    reset();
    FakeGame game{};
    auto fn = g_exports.find_by_ordinal<void(void*)>(1110);
    fn(&game);
    CR_CHECK_EQ(g_mock.game_ticks.size(), size_t{1});
    CR_CHECK_EQ(g_mock.orig_call_count, 1);
    CR_CHECK_EQ(g_mock.sync_games.size(), size_t{1});
}

static void V_1112_1() {
    reset();
    auto fn = g_exports.find_by_ordinal<int64_t(void*, uint16_t)>(1112);
    fn(nullptr, 4000);
    CR_CHECK_EQ(g_mock.orig_call_count, 1);
    CR_CHECK(!g_mock.portmap_ports.empty());
    CR_CHECK_EQ(g_mock.portmap_ports[0], uint16_t{4000});
    CR_CHECK(!g_mock.hosting_ports.empty());
    CR_CHECK_EQ(g_mock.hosting_ports[0], uint16_t{4000});
    CR_CHECK(g_mock.raw_sends.empty());
    uint16_t port = 0; int32_t error = -1; uint32_t gen = 0;
    CR_CHECK_EQ(ol_compat_tcpip_listener_state(&port, &error, &gen), int32_t{1});
    CR_CHECK_EQ(port, uint16_t{4000});
    CR_CHECK_EQ(error, int32_t{0});
    CR_CHECK_EQ(gen, uint32_t{1});
}

static void V_1113_1() {
    reset();
    auto fn = g_exports.find_by_ordinal<int64_t(void*, void*)>(1113);
    fn(nullptr, nullptr);
    CR_CHECK_EQ(g_mock.orig_call_count, 1);
    CR_CHECK_EQ(g_mock.hosting_stop_count, 1);
    CR_CHECK_EQ(g_mock.hostlaunch_clear_count, 1);
    CR_CHECK_EQ(g_mock.tcpenv_reset_count, 1);
    CR_CHECK_EQ(g_mock.portmap_invalidate_count, 1);
    int32_t error = -1;
    CR_CHECK_EQ(ol_compat_tcpip_listener_state(nullptr, &error, nullptr), int32_t{2});
    CR_CHECK_EQ(error, int32_t{0});
}

static void V_1113_2() {
    reset();
    uint16_t port = 1; int32_t error = -1; uint32_t gen = 9;
    CR_CHECK_EQ(ol_compat_tcpip_listener_state(&port, &error, &gen), int32_t{0});
    CR_CHECK_EQ(port, uint16_t{0});
    CR_CHECK_EQ(error, int32_t{0});
    CR_CHECK_EQ(gen, uint32_t{0});

    auto ready = g_exports.find_by_ordinal<int64_t(void*, uint16_t)>(1112);
    ready(nullptr, 4000);
    FakeListenerError err{"bind failed", 10048};
    auto failed = g_exports.find_by_ordinal<int64_t(void*, void*)>(1113);
    failed(nullptr, &err);
    CR_CHECK_EQ(ol_compat_tcpip_listener_state(&port, &error, &gen), int32_t{2});
    CR_CHECK_EQ(port, uint16_t{0});
    CR_CHECK_EQ(error, int32_t{10048});
    CR_CHECK_EQ(gen, uint32_t{2});

    /* Only 1112 and 1113 publish: stopping the queue leaves the record. */
    auto stop = g_exports.find_by_ordinal<void(void*)>(1114);
    stop(nullptr);
    CR_CHECK_EQ(ol_compat_tcpip_listener_state(nullptr, nullptr, &gen), int32_t{2});
    CR_CHECK_EQ(gen, uint32_t{2});
}

static void V_1114_1() {
    reset();
    auto fn = g_exports.find_by_ordinal<void(void*)>(1114);
    fn(nullptr);
    CR_CHECK_EQ(g_mock.hosting_stop_count, 1);
    CR_CHECK_EQ(g_mock.hostlaunch_clear_count, 1);
    CR_CHECK_EQ(g_mock.portmap_release_count, 1);
    CR_CHECK_EQ(g_mock.orig_call_count, 1);
}

static void V_1121_1() {
    reset();
    g_mock.mod_disabled_debug = true;
    auto fn = g_exports.find_by_ordinal<bool()>(1121);
    CR_CHECK(!fn());
}

static void V_1121_2() {
    reset();
    g_overlay_visible = 0;
    auto fn = g_exports.find_by_ordinal<bool()>(1121);
    CR_CHECK(fn());
    CR_CHECK_EQ(g_overlay_visible, 1);
}

static void V_1121_3() {
    reset();
    g_overlay_visible = 1;
    auto fn = g_exports.find_by_ordinal<bool()>(1121);
    CR_CHECK(!fn());
    CR_CHECK_EQ(g_overlay_visible, 0);
}

static void V_1121_4() {
    reset();
    g_overlay_visible = 0;
    g_overlay_locked = true;
    auto fn = g_exports.find_by_ordinal<bool()>(1121);
    CR_CHECK(!fn());
    CR_CHECK_EQ(g_overlay_visible, 0);
}

static void V_1134_1() {
    reset();
    g_mock.client_frame_val = 3;
    uint8_t pkt[10] = {0x01};
    auto fn = g_exports.find_by_ordinal<
        void(const uint8_t*, uint32_t)>(1134);
    fn(pkt, 10);
    CR_CHECK_EQ(g_mock.client_send_packet_count, 1);
    g_mock.client_sent_packets.clear();
    g_mock.client_send_packet_count = 0;
    fn(pkt, 10);
    CR_CHECK_EQ(g_mock.client_send_packet_count, 0);
}

static void V_1134_2() {
    reset();
    g_mock.client_frame_val = 3;
    uint8_t pkt[10] = {OPCODE_NEVER_DEDUPE};
    auto fn = g_exports.find_by_ordinal<
        void(const uint8_t*, uint32_t)>(1134);
    fn(pkt, 10);
    CR_CHECK_EQ(g_mock.client_send_packet_count, 1);
    g_mock.client_sent_packets.clear();
    g_mock.client_send_packet_count = 0;
    fn(pkt, 10);
    CR_CHECK_EQ(g_mock.client_send_packet_count, 1);
}

static void V_1134_3() {
    reset();
    g_mock.client_frame_val = 3;
    uint8_t pkt[10] = {0x01};
    auto fn = g_exports.find_by_ordinal<
        void(const uint8_t*, uint32_t)>(1134);
    fn(pkt, 10);
    g_mock.client_sent_packets.clear();
    g_mock.client_send_packet_count = 0;
    g_mock.client_frame_val = 4;
    fn(pkt, 10);
    CR_CHECK_EQ(g_mock.client_send_packet_count, 1);
}

static void V_1134_4() {
    reset();
    g_mock.client_frame_val = 1;
    g_mock.sync_value_ok = true;
    g_mock.sync_value = 7;
    g_session = {SESSION_KIND_TCPIP, 0, (void *)0x1};
    g_mock.classify_outgoing_result = OL_CR_OUT_FORWARD;

    struct Local {
        static uint32_t dpl(const uint8_t *) { return 50; }
    };
    g_bindings.set_fn("game.fn.declared_packet_length",
        reinterpret_cast<void(*)(void)>(&Local::dpl));

    uint8_t pkt[50] = {0x70};  /* 0x70 is in g_large_opcodes and < sync_limit */
    auto fn = g_exports.find_by_ordinal<
        void(const uint8_t*, uint32_t)>(1134);
    fn(pkt, 50);
    CR_CHECK(g_mock.send_large_count >= 1);
    CR_CHECK_EQ(g_mock.orig_call_count, 1);

    g_bindings.set_fn("game.fn.declared_packet_length",
        reinterpret_cast<void(*)(void)>(&mock_declared_packet_length));
}

static void V_1134_5() {
    reset();
    auto fn = g_exports.find_by_ordinal<
        void(const uint8_t*, uint32_t)>(1134);
    fn(nullptr, 10);
    CR_CHECK_EQ(g_mock.client_send_packet_count, 0);
    uint8_t pkt[1] = {0x01};
    fn(pkt, 0);
    CR_CHECK_EQ(g_mock.client_send_packet_count, 0);
}

static void V_1143_1() {
    reset();
    FakeSocketCallback cb{}; cb.target = (void *)0x100;
    auto fn = g_exports.find_by_ordinal<int64_t(void*)>(1143);
    int64_t r = fn(&cb);
    CR_CHECK_EQ(r, int64_t{0});
    CR_CHECK_EQ(g_mock.orig_call_count, 0);
}

static void V_1143_2() {
    reset();
    FakeTcpSocket sock{};
    sock.lock_count = 0;
    FakeWeakRef wr{&sock};
    sock.self_weak = &wr;
    FakeSocketCallback cb{}; cb.target = &sock.read_anchor;

    g_socket_map = &sock;
    auto copy_fn = g_exports.find_by_ordinal<int64_t(void*, void*)>(1150);
    g_mock.orig_return = 1;
    FakeSocketCallback dummy_src{}; dummy_src.target = &sock.read_anchor;
    copy_fn(&dummy_src, &cb);

    g_mock.orig_call_count = 0;
    g_mock.orig_return = 42;
    auto fn = g_exports.find_by_ordinal<int64_t(void*)>(1143);
    int64_t r = fn(&cb);
    CR_CHECK_EQ(r, int64_t{42});
    CR_CHECK_EQ(g_mock.orig_call_count, 1);
    CR_CHECK_EQ(g_mock.lock_enter_count, 1);
    CR_CHECK_EQ(g_mock.lock_leave_count, 1);
}

static void V_1143_3() {
    reset();
    FakeWeakRef wr{nullptr};
    FakeTcpSocket dead_sock{};
    dead_sock.self_weak = &wr;
    FakeSocketCallback cb{}; cb.target = &dead_sock.read_anchor;
    g_socket_map = &dead_sock;

    auto copy_fn = g_exports.find_by_ordinal<int64_t(void*, void*)>(1150);
    g_mock.orig_return = 1;
    FakeSocketCallback src_cb{}; src_cb.target = &dead_sock.read_anchor;
    copy_fn(&src_cb, &cb);

    g_mock.orig_call_count = 0;
    auto fn = g_exports.find_by_ordinal<int64_t(void*)>(1143);
    int64_t r = fn(&cb);
    CR_CHECK_EQ(r, int64_t{0});
}

static void V_1150_1() {
    reset();
    FakeTcpSocket sock{};
    sock.self_weak = new FakeWeakRef{&sock};
    FakeSocketCallback src{}; src.target = &sock.read_anchor;
    FakeSocketCallback dst{};
    g_socket_map = &sock;
    g_mock.orig_return = 1;
    auto fn = g_exports.find_by_ordinal<int64_t(void*, void*)>(1150);
    int64_t r = fn(&src, &dst);
    CR_CHECK_EQ(r, int64_t{1});
    delete static_cast<FakeWeakRef*>(sock.self_weak);
}

static void V_1150_2() {
    reset();
    FakeWeakRef expired{nullptr};
    FakeTcpSocket dead{};
    dead.self_weak = &expired;
    FakeSocketCallback src{}; src.target = &dead.read_anchor;
    FakeSocketCallback dst{};
    g_socket_map = &dead;
    g_mock.orig_return = 1;
    auto fn = g_exports.find_by_ordinal<int64_t(void*, void*)>(1150);
    fn(&src, &dst);
    CR_CHECK(dst.target == nullptr);
}

static void V_1149_1() {
    reset();
    FakeTcpSocket sock{};
    sock.self_weak = new FakeWeakRef{&sock};
    FakeSocketCallback src{}; src.target = &sock.read_anchor;
    FakeSocketCallback dst{};
    g_socket_map = &sock;
    g_mock.orig_return = 1;

    auto copy_fn = g_exports.find_by_ordinal<int64_t(void*, void*)>(1150);
    copy_fn(&src, &src);

    g_mock.orig_call_count = 0;
    auto fn = g_exports.find_by_ordinal<int64_t(void*, void*)>(1149);
    fn(&src, &dst);
    CR_CHECK_EQ(g_mock.orig_call_count, 1);
    delete static_cast<FakeWeakRef*>(sock.self_weak);
}

static void V_1149_2() {
    reset();
    FakeSocketCallback dst{};
    g_mock.orig_return = 1;
    auto fn = g_exports.find_by_ordinal<int64_t(void*, void*)>(1149);
    fn(nullptr, &dst);
    CR_CHECK(dst.target == nullptr);
}

static void V_1149_3() {
    reset();
    FakeSocketCallback src{}, dst{};
    g_mock.orig_return = 0;
    auto fn = g_exports.find_by_ordinal<int64_t(void*, void*)>(1149);
    int64_t r = fn(&src, &dst);
    CR_CHECK_EQ(r, int64_t{0});
}

static void V_1148_1() {
    reset();
    FakeTcpSocket sock{};
    sock.self_weak = new FakeWeakRef{&sock};
    FakeSocketCallback cb{}; cb.target = &sock.read_anchor;
    g_socket_map = &sock;
    g_mock.orig_return = 1;
    auto copy_fn = g_exports.find_by_ordinal<int64_t(void*, void*)>(1150);
    copy_fn(&cb, &cb);

    g_mock.orig_call_count = 0;
    auto fn = g_exports.find_by_ordinal<void(void*, uint8_t)>(1148);
    fn(&cb, 0);
    CR_CHECK_EQ(g_mock.orig_call_count, 1);
    delete static_cast<FakeWeakRef*>(sock.self_weak);
}

static void V_1143_unbound_passthrough() {
    reset();
    g_bindings.set_fn("game.fn.socket_from_callback_target", nullptr);

    FakeSocketCallback src{}; src.target = (void *)0x1234;
    FakeSocketCallback dst{}; dst.target = (void *)0x5678;

    auto copy_fn = g_exports.find_by_ordinal<int64_t(void*, void*)>(1150);
    g_mock.orig_return = 11;
    CR_CHECK_EQ(copy_fn(&src, &dst), int64_t{11});
    CR_CHECK_EQ(g_mock.orig_call_count, 1);
    CR_CHECK(dst.target == (void *)0x5678);

    auto move_fn = g_exports.find_by_ordinal<int64_t(void*, void*)>(1149);
    g_mock.orig_call_count = 0;
    g_mock.orig_return = 22;
    CR_CHECK_EQ(move_fn(nullptr, &dst), int64_t{22});
    CR_CHECK_EQ(g_mock.orig_call_count, 1);
    CR_CHECK(dst.target == (void *)0x5678);

    auto proc_fn = g_exports.find_by_ordinal<int64_t(void*)>(1143);
    g_mock.orig_call_count = 0;
    g_mock.orig_return = 33;
    CR_CHECK_EQ(proc_fn(&dst), int64_t{33});
    CR_CHECK_EQ(g_mock.orig_call_count, 1);
    CR_CHECK_EQ(g_mock.lock_enter_count, 0);

    auto destroy_fn = g_exports.find_by_ordinal<void(void*, uint8_t)>(1148);
    g_mock.orig_call_count = 0;
    destroy_fn(&dst, 1);
    CR_CHECK_EQ(g_mock.orig_call_count, 1);

    g_bindings.set_fn("game.fn.socket_from_callback_target",
        reinterpret_cast<void(*)(void)>(&mock_socket_from_target));
}

static void V_1107_session_id_nonzero() {
    reset();
    g_session = {SESSION_KIND_TCPIP, 0x12345678, (void *)0x1};
    g_mock.classify_outgoing_result = OL_CR_OUT_QUEUED;
    uint8_t data[4] = {0x01, 0, 0, 0};
    FakeByteSpan span{data, data + 4};
    auto fn1107 = g_exports.find_by_ordinal<int64_t(void*, void*)>(1107);
    CR_CHECK_EQ(fn1107(&g_session, &span), int64_t{0});
    CR_CHECK_EQ(g_mock.orig_call_count, 0);

    ol::cr::network::active() = true;
    auto fn1022 = g_exports.find_by_ordinal<int64_t()>(1022);
    CR_CHECK_EQ(fn1022(), int64_t{0});
    CR_CHECK_EQ(g_mock.leave_request_count, 1);
    CR_CHECK(g_mock.leave_session == &g_session);
    CR_CHECK(ol::cr::network::leave_requested());

    reset();
    g_session = {SESSION_KIND_TCPIP, 0x12345678, (void *)0x1};
    auto fn1024 = g_exports.find_by_ordinal<uint32_t()>(1024);
    CR_CHECK_EQ(fn1024(), uint32_t{1});
    CR_CHECK_EQ(g_mock.leave_request_count, 1);
    CR_CHECK(g_mock.leave_session == &g_session);
    CR_CHECK(ol::cr::network::leave_requested());
}

static void V_1030_1031_5byte_error_packet() {
    reset();
    CR_CHECK_EQ(sizeof(FakeServerError), size_t{5});
    CR_CHECK_EQ(offsetof(FakeServerError, error), size_t{1});

    FakeClient cli{}; cli.unit_id = 7; std::strcpy(cli.name, "P1");
    FakeGame game{}; game.first_client = &cli;
    game.content_tier = CT_EXPANSION;
    game.level_base = -1;
    game.level_spread = static_cast<uint8_t>(LEVEL_SPREAD_NONE);
    cli.game = &game;
    g_mock.save_summary = {true, "P1", CT_EXPANSION, 10};
    g_mock.admit_result = false;

    auto fn1030 = g_exports.find_by_ordinal<uint32_t(void*, void*, void*)>(1030);
    CR_CHECK_EQ(fn1030(&cli, &game, nullptr), uint32_t{61956});
    CR_CHECK_EQ(g_mock.raw_sends.size(), size_t{1});
    CR_CHECK_EQ(g_mock.raw_sends[0].second.size(), size_t{5});

    auto *heap_pkt = new uint8_t[5];
    std::memcpy(heap_pkt, g_mock.raw_sends[0].second.data(), 5);
    FakeByteSpan span{heap_pkt, heap_pkt + 5};
    auto fn1031 = g_exports.find_by_ordinal<int64_t(void*)>(1031);
    fn1031(&span);
    CR_CHECK_EQ(g_mock.end_screen_shown, ES_ENVIRONMENT);
    delete[] heap_pkt;
}

static void V_1021_fallback_packet_span() {
    reset();
    g_bindings.set_fn("game.fn.server_send_raw", nullptr);
    g_bindings.set_fn("game.fn.server_send_packet_span",
        reinterpret_cast<void(*)(void)>(&mock_server_send_raw));

    ol::cr::network::current_client_ref() = 4;
    auto fn = g_exports.find_by_ordinal<int64_t(int32_t)>(1021);
    CR_CHECK_EQ(fn(4), int64_t{1});
    CR_CHECK_EQ(g_mock.orig_call_count, 0);
    CR_CHECK_EQ(g_mock.raw_sends.size(), size_t{1});
    if (!g_mock.raw_sends.empty()) {
        CR_CHECK_EQ(g_mock.raw_sends[0].first, 4);
        CR_CHECK_EQ(g_mock.raw_sends[0].second.size(), size_t{4});
        CR_CHECK_EQ(g_mock.raw_sends[0].second[0], OPCODE_SERVER_GAME_EXIT);
    }

    g_bindings.set_fn("game.fn.server_send_raw",
        reinterpret_cast<void(*)(void)>(&mock_server_send_raw));
    g_bindings.set_fn("game.fn.server_send_packet_span", nullptr);
}

static void V_1030_empty_name_guard() {
    reset();
    FakeClient cli{}; cli.unit_id = 1;
    FakeClient other{}; other.unit_id = 2;
    cli.next = &other;
    FakeGame game{}; game.first_client = &cli;
    game.content_tier = CT_EXPANSION;
    game.level_base = -1;
    game.level_spread = static_cast<uint8_t>(LEVEL_SPREAD_NONE);
    cli.game = &game; other.game = &game;
    g_mock.admit_result = true;

    auto fn = g_exports.find_by_ordinal<uint32_t(void*, void*, void*)>(1030);
    CR_CHECK_EQ(fn(&cli, &game, nullptr), uint32_t{0});
    CR_CHECK_EQ(g_mock.orig_call_count, 1);

    reset();
    g_bindings.set_const("game.const.unit_name_max", 0);
    char pd_a[16] = "HeroName";
    char pd_b[16] = "heroname";
    FakeUnit u_a{}; u_a.data = pd_a;
    FakeUnit u_b{}; u_b.data = pd_b;
    cli.player_unit = &u_a;
    other.player_unit = &u_b;
    g_mock.admit_result = true;
    CR_CHECK_EQ(fn(&cli, &game, nullptr), uint32_t{61953});
    g_bindings.set_const("game.const.unit_name_max", UNIT_NAME_MAX);
}

static void V_1030_adjacent_game_fields() {
    reset();
    FakeClient cli{}; cli.unit_id = 1; std::strcpy(cli.name, "P1");
    FakeGame game{}; game.first_client = &cli;
    std::memset(game.pad_a, 0xFF, sizeof(game.pad_a));
    std::memset(game.pad_b, 0xFF, sizeof(game.pad_b));
    game.content_tier = CT_EXPANSION;
    game.level_base = 30;
    game.level_spread = static_cast<uint8_t>(LEVEL_SPREAD_NONE);
    cli.game = &game;
    g_mock.save_summary = {true, "P1", CT_EXPANSION, 40};
    g_mock.admit_result = true;

    auto fn = g_exports.find_by_ordinal<uint32_t(void*, void*, void*)>(1030);
    CR_CHECK_EQ(fn(&cli, &game, nullptr), uint32_t{0});
    CR_CHECK_EQ(g_mock.orig_call_count, 1);

    reset();
    game.level_spread = 5;
    g_mock.save_summary = {true, "P1", CT_EXPANSION, 40};
    g_mock.admit_result = true;
    CR_CHECK_EQ(fn(&cli, &game, nullptr), uint32_t{61957});
    CR_CHECK_EQ(g_mock.orig_call_count, 0);
}

static void V_1017_adjacent_bytes() {
    reset();
    FakeRosterRecord rec{}; std::strcpy(rec.name, "Cid");
    g_roster_map[12] = &rec;
    g_mock.local_slot = 100;

    FakeSystemPacket sp{};
    std::memset(sp.pad_kind, 0xFF, sizeof(sp.pad_kind));
    std::memset(sp.pad_color, 0xFF, sizeof(sp.pad_color));
    sp.kind = SYSTEM_KIND_JOIN;
    sp.color = 3;
    sp.unit_id = 12;
    sp.first = 0;

    auto fn = g_exports.find_by_ordinal<int64_t(const uint8_t*)>(1017);
    fn(reinterpret_cast<const uint8_t*>(&sp));
    CR_CHECK_EQ(g_mock.push_chat_count, 1);
    CR_CHECK(g_mock.last_pushed_text == "Cid joined");
    CR_CHECK_EQ(g_mock.last_pushed_color, int64_t{3});

    reset();
    g_mock.restart_active = true;
    FakeSystemPacket rp{};
    std::memset(rp.pad_kind, 0xFF, sizeof(rp.pad_kind));
    rp.kind = SYSTEM_KIND_RELOAD_A;
    CR_CHECK_EQ(fn(reinterpret_cast<const uint8_t*>(&rp)), int64_t{0});
    CR_CHECK_EQ(g_mock.orig_call_count, 0);
}

static void V_1357_1() {
    reset();
    FakeUnit pu{}; pu.id = 3;
    FakeGame game{};
    FakeClient cli{}; cli.unit_id = 3; cli.player_unit = &pu;
    cli.game = &game;
    g_find_client_result = &cli;
    g_mock.is_admitted_result = true;
    auto fn = g_exports.find_by_ordinal<
        void(void*, int32_t, int64_t, int64_t)>(1357);
    fn(&game, 3, 0, 0);
    CR_CHECK_EQ(g_mock.player_events.size(), size_t{1});
    if (!g_mock.player_events.empty())
        CR_CHECK_EQ(g_mock.player_events[0].event, OL_CR_PLAYER_LEFT);
    CR_CHECK_EQ(g_mock.orig_call_count, 1);
}

static void V_1357_2() {
    reset();
    FakeUnit pu{}; pu.id = 3;
    FakeGame game{};
    FakeGame other_game{};
    FakeClient cli{}; cli.unit_id = 3; cli.player_unit = &pu;
    cli.game = &other_game;
    g_find_client_result = &cli;
    auto fn = g_exports.find_by_ordinal<
        void(void*, int32_t, int64_t, int64_t)>(1357);
    fn(&game, 3, 0, 0);
    CR_CHECK(g_mock.player_events.empty());
    CR_CHECK_EQ(g_mock.orig_call_count, 1);
}

static void V_1358_1() {
    reset();
    FakePacketReader rd{}; rd.state = READER_STOPPING; rd.pending = 0;
    g_mock.has_thread_record = true;
    g_mock.orig_return = 1;
    auto fn = g_exports.find_by_ordinal<bool(void*)>(1358);
    CR_CHECK(fn(&rd));
    CR_CHECK_EQ(g_mock.log_reader_stop_count, 1);
    CR_CHECK_EQ(g_mock.orig_call_count, 1);
}

static void V_1358_2() {
    reset();
    g_mock.orig_return = 1;
    auto fn = g_exports.find_by_ordinal<bool(void*)>(1358);
    CR_CHECK(fn(nullptr));
    CR_CHECK_EQ(g_mock.orig_call_count, 1);
}

static void V_1358_3() {
    reset();
    FakePacketReader rd{}; rd.state = READER_STOPPING; rd.pending = 0;
    g_mock.has_thread_record = true;
    g_mock.orig_return = 0;
    auto fn = g_exports.find_by_ordinal<bool(void*)>(1358);
    CR_CHECK(!fn(&rd));
    CR_CHECK_EQ(g_mock.orig_call_count, 1);
}

/* ═══════════════════════════════════════════════════════════════════════
 *  main
 * ═══════════════════════════════════════════════════════════════════════ */

int main() {
    global_setup();
    CR_CHECK_EQ(g_exports.count(), size_t{34 + 1});  // network exports plus the 1249 stand-in

    V_1001_1();
    V_1012_1(); V_1012_2(); V_1012_3(); V_1012_4(); V_1012_5();
    V_1012_6(); V_1012_7(); V_1012_8(); V_1012_9(); V_1012_10();
    V_1013_1(); V_1013_2(); V_1013_3();
    V_1015_1(); V_1015_2(); V_1015_3(); V_1015_3b(); V_1015_4(); V_1015_5();
    V_1016_1(); V_1016_2();
    V_1017_1(); V_1017_2(); V_1017_3(); V_1017_4(); V_1017_5();
    V_1017_6(); V_1017_7();
    V_1018_1(); V_1018_2(); V_1018_3();
    V_1019_1(); V_1019_2(); V_1019_3(); V_1019_4();
    V_1020_1(); V_1020_2();
    V_1021_1(); V_1021_2();
    V_1022_1(); V_1022_2(); V_1022_3(); V_1022_4(); V_1022_5();
    V_1023_1(); V_1023_2(); V_1023_3();
    V_1024_1();
    V_1030_1(); V_1030_2(); V_1030_3(); V_1030_4(); V_1030_5();
    V_1030_6(); V_1030_7(); V_1030_8();
    V_1030_player_data_name(); V_1030_unterminated_name(); V_1030_no_player_data();
    V_1031_1(); V_1031_2(); V_1031_3(); V_1031_4();
    V_1035_1(); V_1036_1(); V_1037_1();
    V_1032_1(); V_1032_2(); V_1032_3(); V_1032_4(); V_1032_5(); V_1032_6();
    V_1034_1();
    V_1107_1(); V_1107_2(); V_1107_3(); V_1107_4(); V_1107_5();
    V_1110_1();
    V_1112_1(); V_1113_1(); V_1113_2(); V_1114_1();
    V_1121_1(); V_1121_2(); V_1121_3(); V_1121_4();
    V_1134_1(); V_1134_2(); V_1134_3(); V_1134_4(); V_1134_5();
    V_1143_1(); V_1143_2(); V_1143_3();
    V_1150_1(); V_1150_2();
    V_1149_1(); V_1149_2(); V_1149_3();
    V_1148_1();
    V_1143_unbound_passthrough();
    V_1107_session_id_nonzero();
    V_1030_1031_5byte_error_packet();
    V_1021_fallback_packet_span();
    V_1030_empty_name_guard();
    V_1030_adjacent_game_fields();
    V_1017_adjacent_bytes();
    V_1357_1(); V_1357_2();
    V_1358_1(); V_1358_2(); V_1358_3();

    std::fprintf(stderr, "\n%d tests run, %d failed.\n",
                 g_tests_run, g_tests_failed);
    return g_tests_failed ? 1 : 0;
}
