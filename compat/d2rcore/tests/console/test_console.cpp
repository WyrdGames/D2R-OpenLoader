/*
 * test_console.cpp — All 30 synthetic test vectors for Group 12 (console).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "cr_harness.hpp"
#include "console.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

/* ── Fakegame structures ────────────────────────────────────────────── */

static constexpr char ESC = '\x01';

struct FakeStr {
    char  *data = nullptr;
    size_t len  = 0;
};

struct FakeLine {
    FakeStr  text;
    int32_t  attr = 0;
    uint32_t extra = 0;
};

struct FakeCon {
    FakeLine *lines_data = nullptr;
    size_t    lines_count = 0;
    size_t    lines_cap   = 0;
    int32_t   scroll_off  = 0;
};

/* ── Fakegame global state ──────────────────────────────────────────── */

namespace fg {
    FakeCon  con;
    bool     con_null = false;
    size_t   last_align = 0;
    bool     scroll_called = false;
    int32_t  scroll_value = 0;

    int32_t  debug_disabled = 0;
    int32_t  fa_enabled = 0;
    int32_t  fa_steps = 0;
    bool     mod_debug_off = false;
    bool     reload_active = false;
    int      frees = 0;

    bool     devlog_native = false;
    const char *suppression = nullptr;
    const char *config_dir = "";

    struct OrigEnq {
        int call_count = 0;
        std::string channel;
        int32_t severity = 0;
        int32_t pt1 = 0;
        std::string format;
        std::string formatted;
    } orig_enq;

    struct SinkCall {
        int arg0;
        std::string source;
        int32_t level;
        std::string file;
        int32_t line;
        std::string message;
    };
    std::vector<SinkCall> sink_calls;

    struct LogCall {
        std::string level;
        std::string text;
    };
    std::vector<LogCall> log_calls;

    struct ShowTz {
        int64_t a, b, c, d;
    };
    std::vector<ShowTz> tz_calls;
}

/* ── Fakegame stub functions ────────────────────────────────────────── */

static void *fake_console_get() {
    return fg::con_null ? nullptr : &fg::con;
}

static void fake_set_scroll(int32_t v) {
    fg::scroll_called = true;
    fg::scroll_value  = v;
}

static void fake_str_assign(void *s, const char *p, size_t len) {
    auto *gs = static_cast<FakeStr *>(s);
    delete[] gs->data;
    gs->data = new char[len + 1];
    std::memcpy(gs->data, p, len);
    gs->data[len] = '\0';
    gs->len = len;
}

static void fake_str_free(void *s) {
    auto *gs = static_cast<FakeStr *>(s);
    delete[] gs->data;
    gs->data = nullptr;
    gs->len  = 0;
}

static void fake_str_init(void *s) {
    auto *gs = static_cast<FakeStr *>(s);
    gs->data = nullptr;
    gs->len  = 0;
}

static void *fake_alloc(size_t sz, size_t align) {
    fg::last_align = align;
    return std::calloc(1, sz);
}
static void  fake_free(void *p) {
    ++fg::frees;
    std::free(p);
}

static void fake_orig_enqueue(const char *ch, int32_t sev, int32_t pt1,
                               const char *fmt, va_list args) {
    ++fg::orig_enq.call_count;
    fg::orig_enq.channel  = ch  ? ch  : "";
    fg::orig_enq.severity = sev;
    fg::orig_enq.pt1      = pt1;
    fg::orig_enq.format   = fmt ? fmt : "";
    if (fmt) {
        char buf[256];
        va_list ac;
        va_copy(ac, args);
        std::vsnprintf(buf, sizeof(buf), fmt, ac);
        va_end(ac);
        fg::orig_enq.formatted = buf;
    }
}

static void fake_show_tz(int64_t a, int64_t b, int64_t c, int64_t d) {
    fg::tz_calls.push_back({a, b, c, d});
}

static void fake_sink(int a0, const char *src, int32_t lv,
                       const char *file, int32_t ln, const char *msg) {
    fg::sink_calls.push_back({a0,
        src ? src : "", lv, file ? file : "", ln, msg ? msg : ""});
}

static void fake_log(const char *level, const char *text) {
    fg::log_calls.push_back({level ? level : "", text ? text : ""});
}

static bool fake_devlog(const char * /*cat*/) { return fg::devlog_native; }

static const char *fake_suppression() { return fg::suppression; }
static const char *fake_config_dir()  { return fg::config_dir; }

static void fake_local_time(ol_cr_local_time_t *t) {
    t->hour = 1; t->minute = 2; t->second = 3; t->milliseconds = 4;
}

/* ── String comparison helper ───────────────────────────────────────── */

#define CR_CHECK_STR(a, b)                                                     \
    do {                                                                        \
        ++cr_test::g_tests_run;                                                 \
        std::string _va = (a);                                                  \
        std::string _vb = (b);                                                  \
        if (_va != _vb) {                                                       \
            ++cr_test::g_tests_failed;                                          \
            std::fprintf(stderr, "FAIL %s:%d: string mismatch\n",              \
                         __FILE__, __LINE__);                                   \
            auto dump = [](const std::string &s) {                              \
                for (char c : s) {                                              \
                    if (c >= 32 && c < 127)                                     \
                        std::fputc(c, stderr);                                  \
                    else                                                        \
                        std::fprintf(stderr, "\\x%02x",                        \
                                     static_cast<unsigned char>(c));           \
                }                                                               \
            };                                                                  \
            std::fprintf(stderr, "  got:    [%zu] ", _va.size());              \
            dump(_va); std::fputc('\n', stderr);                                \
            std::fprintf(stderr, "  expect: [%zu] ", _vb.size());              \
            dump(_vb); std::fputc('\n', stderr);                                \
        }                                                                       \
    } while (0)

/* ── Helpers ────────────────────────────────────────────────────────── */

static std::string C(char x) { return std::string(1, ESC) + x; }
static std::string G() { return C('5'); }

static std::string read_line(size_t i) {
    if (i >= fg::con.lines_count) return "<oob>";
    const FakeLine &ln = fg::con.lines_data[i];
    if (!ln.text.data) return "";
    return std::string(ln.text.data, ln.text.len);
}

static void free_console() {
    for (size_t i = 0; i < fg::con.lines_count; ++i) {
        delete[] fg::con.lines_data[i].text.data;
        fg::con.lines_data[i].text.data = nullptr;
        fg::con.lines_data[i].text.len  = 0;
    }
    std::free(fg::con.lines_data);
    fg::con = FakeCon{};
}

static void reset_all() {
    free_console();
    fg::con_null       = false;
    fg::last_align     = 0;
    fg::scroll_called  = false;
    fg::scroll_value   = 0;
    fg::debug_disabled = 0;
    fg::fa_enabled     = 0;
    fg::fa_steps       = 0;
    fg::mod_debug_off  = false;
    fg::reload_active  = false;
    fg::frees          = 0;
    fg::devlog_native  = false;
    fg::suppression    = nullptr;
    fg::config_dir     = "";
    fg::orig_enq = {};
    fg::sink_calls.clear();
    fg::log_calls.clear();
    fg::tz_calls.clear();
    ol_cr_console_reset();
}

using AppendFn    = void (*)(const char *, int32_t);
using ToggleFn    = bool (*)(void);
using CvarPathFn  = bool (*)(void *);
using CombatFn    = uint64_t (*)(void *, const char *);
using GameDbgFn   = void (*)(void *, const char *, uint64_t);
using LogCbFn     = int64_t (*)(const char *, int32_t,
                                const char *, int32_t, const char *);
using ShowTzFn    = void (*)(int64_t, int64_t, int64_t, int64_t);

struct Exports {
    AppendFn   append   = nullptr;
    ToggleFn   toggle   = nullptr;
    CvarPathFn cvar     = nullptr;
    CombatFn   combat   = nullptr;
    GameDbgFn  gamedbg  = nullptr;
    LogCbFn    logcb    = nullptr;
    ShowTzFn   showtz   = nullptr;
};

static void call_enqueue(ol_cr_export_table_t *tbl,
                          const char *ch, int32_t sev, int32_t pt1,
                          const char *fmt, ...) {
    auto fn = reinterpret_cast<void(*)(const char*, int32_t, int32_t,
                                       const char*, va_list)>(
        ol_cr_export_table_find_by_ordinal(tbl, 1011));

    va_list args;
    va_start(args, fmt);
    fn(ch, sev, pt1, fmt, args);
    va_end(args);
}

static ol::cr::ExportTable *g_etbl = nullptr;

static Exports setup() {
    static ol::cr::Bindings b;
    static bool done = false;
    if (!g_etbl) {
        g_etbl = new ol::cr::ExportTable();
    }
    if (done) {
        Exports e;
        e.append  = g_etbl->find_by_ordinal<void(const char*, int32_t)>(1004);
        e.toggle  = g_etbl->find_by_ordinal<bool()>(1003);
        e.cvar    = g_etbl->find_by_ordinal<bool(void*)>(1005);
        e.combat  = g_etbl->find_by_ordinal<uint64_t(void*, const char*)>(1026);
        e.gamedbg = g_etbl->find_by_ordinal<void(void*, const char*, uint64_t)>(1041);
        e.logcb   = g_etbl->find_by_ordinal<int64_t(const char*, int32_t,
                        const char*, int32_t, const char*)>(1108);
        e.showtz  = g_etbl->find_by_ordinal<void(int64_t,int64_t,int64_t,int64_t)>(1169);
        return e;
    }

    auto castfn = [](auto *fp) {
        return reinterpret_cast<void(*)(void)>(fp);
    };

    b.set_fn("game.fn.console_get",        castfn(&fake_console_get));
    b.set_fn("game.fn.console_set_scroll",  castfn(&fake_set_scroll));
    b.set_fn("game.fn.string_assign",       castfn(&fake_str_assign));
    b.set_fn("game.fn.string_free",         castfn(&fake_str_free));
    b.set_fn("game.fn.string_init",         castfn(&fake_str_init));
    b.set_fn("game.fn.mem_alloc",           castfn(&fake_alloc));
    b.set_fn("game.fn.mem_free",            castfn(&fake_free));
    b.set_fn("game.fn.original_EnqueueFormattedMessageV",
             castfn(&fake_orig_enqueue));
    b.set_fn("game.fn.original_ShowTerrorZoneLevelMessage",
             castfn(&fake_show_tz));
    b.set_fn("game.fn.native_log_sink",     castfn(&fake_sink));
    b.set_fn("core.fn.log",                 castfn(&fake_log));
    b.set_fn("core.fn.devlog",              castfn(&fake_devlog));
    b.set_fn("core.fn.get_console_suppression", castfn(&fake_suppression));
    b.set_fn("core.fn.get_config_dir_utf8", castfn(&fake_config_dir));
    b.set_fn("core.fn.get_local_time",      castfn(&fake_local_time));

    b.set_var("game.var.debug_disabled",         &fg::debug_disabled);
    b.set_var("game.var.frame_advance_enabled",  &fg::fa_enabled);
    b.set_var("game.var.frame_advance_pending_steps", &fg::fa_steps);
    b.set_var("core.var.debug_disabled_by_mod",  &fg::mod_debug_off);
    b.set_var("core.var.reload_restart_active",  &fg::reload_active);

    b.set_field("game.field.console.lines.data",
        static_cast<intptr_t>(offsetof(FakeCon, lines_data)));
    b.set_field("game.field.console.lines.count",
        static_cast<intptr_t>(offsetof(FakeCon, lines_count)));
    b.set_field("game.field.console.lines.capacity",
        static_cast<intptr_t>(offsetof(FakeCon, lines_cap)));
    b.set_field("game.field.console.scroll_offset",
        static_cast<intptr_t>(offsetof(FakeCon, scroll_off)));
    b.set_field("game.field.console_line.text",
        static_cast<intptr_t>(offsetof(FakeLine, text)));
    b.set_field("game.field.console_line.attr",
        static_cast<intptr_t>(offsetof(FakeLine, attr)));
    b.set_field("game.field.string.data",
        static_cast<intptr_t>(offsetof(FakeStr, data)));
    b.set_field("game.field.string.size",
        static_cast<intptr_t>(offsetof(FakeStr, len)));
    b.set_const("game.const.console_line_size",
        static_cast<intptr_t>(sizeof(FakeLine)));
    b.set_const("game.const.text_color_escape",
        static_cast<intptr_t>(ESC));

    ol_cr_register_console(g_etbl->get(), b.get());
    done = true;
    return setup();
}

/* ═══════════════════════════════════════════════════════════════════════
 * Test vectors V1–V30
 * ═══════════════════════════════════════════════════════════════════════ */

static void test_v01() {
    reset_all();
    fg::con_null = true;
    auto e = setup();
    e.append("hi", 1);
    CR_CHECK_EQ(fg::con.lines_count, size_t{0});
}

static void test_v02() {
    reset_all();
    auto e = setup();
    e.append("hi", 1);
    CR_CHECK_EQ(fg::con.lines_count, size_t{1});
    CR_CHECK(fg::last_align != 0 && (fg::last_align & (fg::last_align - 1)) == 0);
    CR_CHECK(fg::last_align <= OL_CR_MEM_ALIGN_MAX);
    std::string exp = G() + "01:02:03.004 " + G() + "| "
        + C('U') + "INF " + G() + "| " + C('0') + "hi" + C('0');
    CR_CHECK_STR(read_line(0), exp);
}

static void test_v03() {
    reset_all();
    auto e = setup();
    e.append("a\nb\n", 3);
    CR_CHECK_EQ(fg::con.lines_count, size_t{2});

    std::string hdr = G() + "01:02:03.004 " + G() + "| "
        + C('T') + "ERR " + G() + "| " + C('0');
    CR_CHECK_STR(read_line(0), hdr + "a" + C('0'));
    CR_CHECK_STR(read_line(1), hdr + "b" + C('0'));
}

static void test_v04() {
    reset_all();
    auto e = setup();
    e.append("a\n\nb", 9);
    CR_CHECK_EQ(fg::con.lines_count, size_t{3});

    std::string hdr = G() + "01:02:03.004 " + G() + "| "
        + C('M') + "DBG " + G() + "| " + C('=');
    CR_CHECK_STR(read_line(0), hdr + "a" + C('0'));
    CR_CHECK_STR(read_line(1), hdr + C('0'));
    CR_CHECK_STR(read_line(2), hdr + "b" + C('0'));
}

static void test_v05() {
    reset_all();
    auto e = setup();
    e.append("go", 0);
    CR_CHECK_EQ(fg::con.lines_count, size_t{1});

    std::string exp = G() + "01:02:03.004 " + G() + "| "
        + C('O') + "CMD " + G() + "| "
        + C('0') + "Executing command: go" + C('0');
    CR_CHECK_STR(read_line(0), exp);

    ol_cr_console_echo_info_t ei;
    ol_cr_console_get_echo(&ei);
    CR_CHECK(ei.pending);
    CR_CHECK_EQ(ei.index, size_t{0});
}

static void test_v06() {
    reset_all();
    auto e = setup();
    e.append("go", 0);
    e.append("Invalid command: go", 1);

    CR_CHECK_EQ(fg::con.lines_count, size_t{1});

    std::string exp = G() + "01:02:03.004 " + G() + "| "
        + C('T') + "ERR " + G() + "| "
        + C('0') + "unknown command " + C('9') + "\"go\"" + C('0');
    CR_CHECK_STR(read_line(0), exp);
}

static void test_v07() {
    reset_all();
    auto e = setup();
    e.append("go", 0);
    e.append("x", 1);
    e.append("Invalid command: go", 1);

    CR_CHECK_EQ(fg::con.lines_count, size_t{3});
}

static void test_v08() {
    reset_all();
    auto e = setup();
    e.append("An assertion was caught and ignored.\nat f", 4);

    CR_CHECK_EQ(fg::con.lines_count, size_t{2});

    std::string hdr = G() + "01:02:03.004 " + G() + "| "
        + C('9') + "WRN " + G() + "| " + C('0');
    CR_CHECK_STR(read_line(0),
        hdr + "An assertion was caught and ignored." + C('0'));
    CR_CHECK_STR(read_line(1), hdr + "at f" + C('0'));

    ol_cr_console_assert_info_t ai;
    ol_cr_console_get_assert(&ai);
    CR_CHECK(ai.active);
    CR_CHECK_EQ(ai.start,  size_t{0});
    CR_CHECK_EQ(ai.count,  size_t{2});
    CR_CHECK_EQ(ai.repeat, uint32_t{1});
}

static void test_v09() {
    reset_all();
    auto e = setup();
    e.append("An assertion was caught and ignored.\nat f", 4);
    e.append("An assertion was caught and ignored.\nat f", 4);

    CR_CHECK_EQ(fg::con.lines_count, size_t{2});

    std::string hdr = G() + "01:02:03.004 " + G() + "| "
        + C('9') + "WRN " + G() + "| " + C('0');
    std::string suffix = " " + C('0') + "[x" + C('4') + "2" + C('0') + "]";
    CR_CHECK_STR(read_line(0),
        hdr + "An assertion was caught and ignored." + suffix + C('0'));
    CR_CHECK_STR(read_line(1), hdr + "at f" + C('0'));

    ol_cr_console_assert_info_t ai;
    ol_cr_console_get_assert(&ai);
    CR_CHECK_EQ(ai.repeat, uint32_t{2});
}

static void test_v10() {
    reset_all();
    auto e = setup();
    e.append("An assertion was caught and ignored.\nat f", 4);
    e.append("z", 1);
    e.append("An assertion was caught and ignored.\nat f", 4);

    CR_CHECK_EQ(fg::con.lines_count, size_t{5});
}

static void test_v11() {
    reset_all();
    auto e = setup();
    fg::con.scroll_off = 5;
    e.append("a\nb", 1);

    CR_CHECK(fg::scroll_called);
    CR_CHECK_EQ(fg::scroll_value, int32_t{7});
}

static void test_v12() {
    reset_all();
    auto e = setup();
    fg::con.scroll_off = 0;
    e.append("a", 1);

    CR_CHECK(!fg::scroll_called);
}

static void test_v13() {
    reset_all();
    auto e = setup();
    std::string big(2000, 'q');
    e.append(big.c_str(), 1);

    CR_CHECK_EQ(fg::con.lines_count, size_t{1});

    std::string line = read_line(0);
    /* Count 'q' chars in the line */
    size_t qcount = 0;
    for (char c : line) if (c == 'q') ++qcount;
    CR_CHECK_EQ(qcount, size_t{1200});
}

static void test_v14() {
    reset_all();
    auto e = setup();
    (void)e;

    call_enqueue(g_etbl->get(), "C", 1, 0, "n=%d", 7);

    CR_CHECK_EQ(fg::con.lines_count, size_t{1});
    std::string line = read_line(0);
    std::string hdr = G() + "01:02:03.004 " + G() + "| "
        + C('M') + "DBG " + G() + "| " + C('=');
    CR_CHECK_STR(line, hdr + "n=7" + C('0'));

    CR_CHECK_EQ(fg::orig_enq.call_count, 1);
    CR_CHECK_STR(fg::orig_enq.channel, std::string("C"));
    CR_CHECK_EQ(fg::orig_enq.severity, int32_t{1});
    CR_CHECK_STR(fg::orig_enq.formatted, std::string("n=7"));
}

static void test_v15() {
    reset_all();
    auto e = setup();
    (void)e;
    fg::suppression = "skip";

    call_enqueue(g_etbl->get(), "C", 0, 0, "skip me");

    CR_CHECK_EQ(fg::con.lines_count, size_t{0});
    CR_CHECK_EQ(fg::orig_enq.call_count, 1);
}

static void test_v16() {
    reset_all();
    auto e = setup();
    (void)e;

    call_enqueue(g_etbl->get(),
        "LOADDELETEDUPE", 0, 0, "Detected duplicate item %u", 5);
    call_enqueue(g_etbl->get(),
        "LOADDELETEDUPE", 0, 0, "Detected duplicate item %u", 5);

    CR_CHECK_EQ(fg::log_calls.size(), size_t{3});
    CR_CHECK_STR(fg::log_calls[0].level, std::string("WARN"));
    CR_CHECK_STR(fg::log_calls[0].text,
        std::string("[D2R:LOADDELETEDUPE] Detected duplicate item 5"));
    CR_CHECK_STR(fg::log_calls[1].level, std::string("WARN"));
    /* Advisory is log_calls[1] */
    CR_CHECK_STR(fg::log_calls[2].level, std::string("WARN"));
    CR_CHECK_STR(fg::log_calls[2].text,
        std::string("[D2R:LOADDELETEDUPE] Detected duplicate item 5"));
    /* Only 3 total log calls (dup warn + advisory + dup warn) */
    CR_CHECK_EQ(fg::orig_enq.call_count, 2);
}

static void test_v17() {
    reset_all();
    auto e = setup();
    fg::devlog_native = false;

    int64_t ret = e.logcb("S", 2, "a/b\\c.cpp", 9, "m");
    CR_CHECK_EQ(ret, int64_t{0});
    CR_CHECK(fg::sink_calls.empty());
}

static void test_v18() {
    reset_all();
    auto e = setup();
    fg::devlog_native = false;

    int64_t ret = e.logcb("S", 4, "a/b\\c.cpp", 9, "m");
    CR_CHECK_EQ(ret, int64_t{0});
    CR_CHECK_EQ(fg::sink_calls.size(), size_t{1});
    CR_CHECK_EQ(fg::sink_calls[0].arg0, 0);
    CR_CHECK_STR(fg::sink_calls[0].source, std::string("S"));
    CR_CHECK_EQ(fg::sink_calls[0].level, int32_t{4});
    CR_CHECK_STR(fg::sink_calls[0].message, std::string("m"));
}

static void test_v19() {
    reset_all();
    auto e = setup();
    ol_cr_console_capture_arm();

    e.logcb(nullptr, 1, "x/y.c", 3, "hello");

    ol_cr_console_capture_info_t ci;
    ol_cr_console_get_capture(&ci);
    CR_CHECK_EQ(ci.count, size_t{1});

    char buf[2304];
    CR_CHECK(ol_cr_console_capture_slot(0, buf, sizeof(buf)));
    CR_CHECK_STR(std::string(buf),
        std::string("  Native archive message [Storm level=1 y.c:3]: hello"));
}

static void test_v20() {
    reset_all();
    auto e = setup();
    ol_cr_console_capture_arm();

    for (int i = 0; i < 32; ++i) {
        char msg[32];
        std::snprintf(msg, sizeof(msg), "msg%d", i);
        e.logcb("S", 1, "f.c", 1, msg);
    }

    e.logcb("S", 1, "f.c", 1, "overflow");

    ol_cr_console_capture_info_t ci;
    ol_cr_console_get_capture(&ci);
    CR_CHECK_EQ(ci.count,   size_t{32});
    CR_CHECK_EQ(ci.omitted, size_t{1});

    char buf[2304];
    ol_cr_console_capture_slot(0, buf, sizeof(buf));
    std::string s(buf);
    CR_CHECK(s.find("msg1") != std::string::npos);
}

static void test_v21() {
    reset_all();
    auto e = setup();

    uint64_t ret = e.combat(nullptr, "a\nb");
    CR_CHECK_EQ(ret, uint64_t{1});
    CR_CHECK_EQ(ol_cr_console_combat_queue_count(), size_t{1});

    char buf[1024];
    ol_cr_console_combat_queue_pop(buf, sizeof(buf));
    CR_CHECK_STR(std::string(buf), std::string("a b"));
}

static void test_v22() {
    reset_all();
    auto e = setup();

    for (int i = 0; i < 128; ++i) e.combat(nullptr, "x");
    e.combat(nullptr, "y");

    CR_CHECK_EQ(ol_cr_console_combat_queue_count(), size_t{128});
    CR_CHECK_EQ(ol_cr_console_combat_queue_dropped(), uint32_t{1});
}

static void test_v23() {
    reset_all();
    auto e = setup();

    e.gamedbg(nullptr, "abcdef", 3);
    CR_CHECK_EQ(ol_cr_console_game_queue_count(), size_t{1});

    char buf[257];
    ol_cr_console_game_queue_pop(buf, sizeof(buf));
    CR_CHECK_STR(std::string(buf), std::string("abc"));
}

static void test_v24() {
    reset_all();
    auto e = setup();

    e.gamedbg(nullptr, "x", 0);
    CR_CHECK_EQ(ol_cr_console_game_queue_count(), size_t{0});
}

static void test_v25() {
    reset_all();
    auto e = setup();
    fg::config_dir = "C:\\R\\d2rloader\\config";

    FakeStr out{};
    bool ret = e.cvar(&out);
    CR_CHECK(ret);
    CR_CHECK(out.data != nullptr);
    if (out.data)
        CR_CHECK_STR(std::string(out.data, out.len),
            std::string("C:\\R\\d2rloader\\config\\console_cvars.cfg"));
    delete[] out.data;
}

static void test_v26() {
    reset_all();
    auto e = setup();
    fg::config_dir = "";

    FakeStr out{};
    out.data = new char[4];
    std::memcpy(out.data, "old", 4);
    out.len = 3;

    bool ret = e.cvar(&out);
    CR_CHECK(!ret);
    CR_CHECK_STR(std::string(out.data, out.len), std::string("old"));
    delete[] out.data;
}

static void test_v27() {
    reset_all();
    auto e = setup();
    fg::fa_enabled = 0;
    fg::fa_steps   = 3;

    bool ret = e.toggle();
    CR_CHECK(ret);
    CR_CHECK_EQ(fg::fa_enabled, int32_t{1});
    CR_CHECK_EQ(fg::fa_steps,   int32_t{0});
}

static void test_v28() {
    reset_all();
    auto e = setup();
    fg::debug_disabled = 1;
    fg::fa_enabled     = 0;
    fg::fa_steps       = 5;

    bool ret = e.toggle();
    CR_CHECK(!ret);
    CR_CHECK_EQ(fg::fa_enabled, int32_t{0});
    CR_CHECK_EQ(fg::fa_steps,   int32_t{5});

    fg::debug_disabled = 0x100;
    CR_CHECK(e.toggle());
    CR_CHECK_EQ(fg::fa_enabled, int32_t{1});
}

static void test_v29() {
    reset_all();
    auto e = setup();
    fg::reload_active = true;

    e.showtz(1, 2, 3, 4);
    CR_CHECK(fg::tz_calls.empty());
}

static void test_v30() {
    reset_all();
    auto e = setup();
    fg::reload_active = false;

    e.showtz(11, 22, 33, 44);
    CR_CHECK_EQ(fg::tz_calls.size(), size_t{1});
    CR_CHECK_EQ(fg::tz_calls[0].a, int64_t{11});
    CR_CHECK_EQ(fg::tz_calls[0].b, int64_t{22});
    CR_CHECK_EQ(fg::tz_calls[0].c, int64_t{33});
    CR_CHECK_EQ(fg::tz_calls[0].d, int64_t{44});
}

/* V31: growing past the first 8 lines moves each string and frees the old array. */
static void test_v31() {
    reset_all();
    auto e = setup();
    const char *texts[9] = {"x0", "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8"};
    for (const char *t : texts) e.append(t, 1);
    CR_CHECK_EQ(fg::con.lines_count, size_t{9});
    CR_CHECK_EQ(fg::con.lines_cap, size_t{16});
    CR_CHECK_EQ(fg::frees, 1);
    for (size_t i = 0; i < 9; ++i)
        CR_CHECK(read_line(i).find(texts[i]) != std::string::npos);
    CR_CHECK(fg::con.lines_data[0].text.data != fg::con.lines_data[8].text.data);
}

/* V32: capacity bit 63 marks a borrowed array: grow from the masked capacity, never free it, store the new capacity bare. */
static void test_v32() {
    reset_all();
    auto e = setup();
    static FakeLine borrowed[2];
    char *t0 = new char[2]{'a', '\0'};
    char *t1 = new char[2]{'b', '\0'};
    borrowed[0] = FakeLine{{t0, 1}, 7, 0xC0FFEEu};
    borrowed[1] = FakeLine{{t1, 1}, 0, 0x5EEDu};
    fg::con.lines_data  = borrowed;
    fg::con.lines_count = 2;
    fg::con.lines_cap   = 2 | (size_t{1} << 63);
    e.append("c", 1);
    CR_CHECK_EQ(fg::frees, 0);
    CR_CHECK(fg::con.lines_data != borrowed);
    CR_CHECK_EQ(fg::con.lines_cap, size_t{4});
    CR_CHECK_EQ(fg::con.lines_count, size_t{3});
    CR_CHECK_STR(read_line(0), "a");
    CR_CHECK_STR(read_line(1), "b");
    CR_CHECK_EQ(fg::con.lines_data[0].attr, 7);
    CR_CHECK_EQ(fg::con.lines_data[0].extra, 0xC0FFEEu);
    CR_CHECK_EQ(fg::con.lines_data[1].extra, 0x5EEDu);
    CR_CHECK(borrowed[0].text.data == nullptr && borrowed[1].text.data == nullptr);
}

/* ── Entry point ────────────────────────────────────────────────────── */

int main() {
    setup();

    test_v01(); test_v02(); test_v03(); test_v04(); test_v05();
    test_v06(); test_v07(); test_v08(); test_v09(); test_v10();
    test_v11(); test_v12(); test_v13(); test_v14(); test_v15();
    test_v16(); test_v17(); test_v18(); test_v19(); test_v20();
    test_v21(); test_v22(); test_v23(); test_v24(); test_v25();
    test_v26(); test_v27(); test_v28(); test_v29(); test_v30();
    test_v31(); test_v32();

    std::printf("console: %d/%d tests passed\n",
                cr_test::g_tests_run - cr_test::g_tests_failed,
                cr_test::g_tests_run);

    free_console();
    delete g_etbl;
    g_etbl = nullptr;

    return cr_test::g_tests_failed ? 1 : 0;
}
