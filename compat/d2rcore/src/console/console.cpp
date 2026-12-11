/*
 * console.cpp — Group 12 (console, logging, debug) clean-room implementation.
 *
 * Implements 8 exports: 1003, 1004, 1005, 1011, 1026, 1041, 1108, 1169.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "console.h"
#include "openloader/compat/d2rcore_fallback.hpp"

#include <atomic>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>

/* The game's original of every wrapper export: with one unbound, the host does not attach. */
extern "C" const ol_cr_required_binding_t ol_cr_console_required[] = {
    {"game.fn.original_EnqueueFormattedMessageV", OL_CR_BIND_FN},
    {"game.fn.original_ShowTerrorZoneLevelMessage", OL_CR_BIND_FN},
    OL_CR_FALLBACK_REQUIRED
    {nullptr, OL_CR_BIND_FN},
};

namespace {

/* ── Function pointer typedefs ──────────────────────────────────────── */

using ConsoleGetFn      = void *(*)(void);
using ConsoleSetScrollFn = void (*)(int32_t);
using StringAssignFn    = void (*)(void *, const char *, size_t);
using StringFreeFn      = void (*)(void *);
using StringInitFn      = void (*)(void *);
using OrigEnqueueFn     = void (*)(const char *, int32_t, int32_t,
                                   const char *, va_list);
using ShowTzFn          = void (*)(int64_t, int64_t, int64_t, int64_t);
using NativeLogSinkFn   = void (*)(int, const char *, int32_t,
                                   const char *, int32_t, const char *);
using LogFn             = void (*)(const char *, const char *);
using DevLogFn          = bool (*)(const char *);
using GetSuppressionFn  = const char *(*)(void);
using GetConfigDirFn    = const char *(*)(void);
using GetLocalTimeFn    = void (*)(ol_cr_local_time_t *);

/* ── Cached binding values ──────────────────────────────────────────── */

struct Cached {
    ConsoleGetFn      console_get      = nullptr;
    ConsoleSetScrollFn console_set_scroll = nullptr;
    StringAssignFn    string_assign    = nullptr;
    StringFreeFn      string_free      = nullptr;
    StringInitFn      string_init      = nullptr;
    ol_cr_mem_alloc_fn mem_alloc       = nullptr;
    ol_cr_mem_free_fn  mem_free        = nullptr;
    OrigEnqueueFn     orig_enqueue     = nullptr;
    ShowTzFn          orig_show_tz     = nullptr;
    NativeLogSinkFn   native_log_sink  = nullptr;
    LogFn             log_fn           = nullptr;
    DevLogFn          devlog_fn        = nullptr;
    GetSuppressionFn  get_suppression  = nullptr;
    GetConfigDirFn    get_config_dir   = nullptr;
    GetLocalTimeFn    get_local_time   = nullptr;

    uint8_t *debug_disabled            = nullptr;
    int32_t *frame_advance_enabled     = nullptr;
    int32_t *frame_advance_pending_steps = nullptr;
    bool    *debug_disabled_by_mod     = nullptr;
    bool    *reload_restart_active     = nullptr;

    intptr_t lines_data_off     = 0;
    intptr_t lines_count_off    = 0;
    intptr_t lines_cap_off      = 0;
    intptr_t scroll_off         = 0;
    intptr_t line_text_off      = 0;
    intptr_t line_attr_off      = 0;
    intptr_t line_stride        = 0;
    intptr_t string_data_off    = 0;
    intptr_t string_size_off    = 0;

    char   color_esc[5] = {};
    size_t color_esc_len = 0;
};

Cached g_b;

/* ── Colour escape ──────────────────────────────────────────────────── */

// UTF-8 bytes of code point cp into out (NUL-terminated); 0 bytes for 0 or a value outside Unicode.
size_t encode_utf8(uint32_t cp, char (&out)[5]) {
    size_t n = 0;
    if (cp == 0 || cp > 0x10FFFF) n = 0;
    else if (cp < 0x80) out[n++] = static_cast<char>(cp);
    else if (cp < 0x800) {
        out[n++] = static_cast<char>(0xC0 | (cp >> 6));
        out[n++] = static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out[n++] = static_cast<char>(0xE0 | (cp >> 12));
        out[n++] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out[n++] = static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out[n++] = static_cast<char>(0xF0 | (cp >> 18));
        out[n++] = static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out[n++] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out[n++] = static_cast<char>(0x80 | (cp & 0x3F));
    }
    out[n] = '\0';
    return n;
}

/* ── Field helpers ──────────────────────────────────────────────────── */

template <typename T>
T &fld(void *base, intptr_t off) {
    return *reinterpret_cast<T *>(reinterpret_cast<char *>(base) + off);
}

void *line_at(void *data, size_t idx) {
    return reinterpret_cast<char *>(data) +
           static_cast<size_t>(g_b.line_stride) * idx;
}

void *line_text(void *ln) {
    return reinterpret_cast<char *>(ln) + g_b.line_text_off;
}

int32_t &line_attr(void *ln) {
    return *reinterpret_cast<int32_t *>(
        reinterpret_cast<char *>(ln) + g_b.line_attr_off);
}

/* ── Console vector helpers ─────────────────────────────────────────── */

size_t con_count(void *con)   { return fld<size_t>(con, g_b.lines_count_off); }

// Bit 63 of the line vector's capacity marks storage the console does not own.
constexpr size_t kCapNotOwned = size_t{1} << 63;

bool ensure_cap(void *con) {
    auto &data = fld<void *>(con, g_b.lines_data_off);
    auto &cnt  = fld<size_t>(con, g_b.lines_count_off);
    auto &cap  = fld<size_t>(con, g_b.lines_cap_off);
    const size_t old_cap = cap & ~kCapNotOwned;
    if (cnt < old_cap) return true;

    size_t new_cap = old_cap == 0 ? 8 : old_cap * 2;
    size_t stride  = static_cast<size_t>(g_b.line_stride);
    void *nd = g_b.mem_alloc(new_cap * stride, alignof(std::max_align_t));
    if (!nd) return false;
    std::memset(nd, 0, new_cap * stride);
    for (size_t i = 0; data && i < cnt; ++i) {
        std::memcpy(line_at(nd, i), line_at(data, i), stride);
        void *from = line_text(line_at(data, i));
        void *to   = line_text(line_at(nd, i));
        const char *text = fld<const char *>(from, g_b.string_data_off);
        g_b.string_init(to);
        g_b.string_assign(to, text ? text : "", fld<size_t>(from, g_b.string_size_off));
        g_b.string_free(from);
    }
    if (data && !(cap & kCapNotOwned)) g_b.mem_free(data);
    data = nd;
    cap  = new_cap;
    return true;
}

bool push_line(void *con, const char *txt, size_t len) {
    if (!ensure_cap(con)) return false;
    auto &cnt = fld<size_t>(con, g_b.lines_count_off);
    void *d   = fld<void *>(con, g_b.lines_data_off);
    void *ln  = line_at(d, cnt);
    g_b.string_init(line_text(ln));
    g_b.string_assign(line_text(ln), txt, len);
    line_attr(ln) = 0;
    ++cnt;
    return true;
}

void pop_line(void *con) {
    auto &cnt = fld<size_t>(con, g_b.lines_count_off);
    if (cnt == 0) return;
    --cnt;
    void *d  = fld<void *>(con, g_b.lines_data_off);
    void *ln = line_at(d, cnt);
    g_b.string_free(line_text(ln));
}

void set_line(void *con, size_t idx, const char *txt, size_t len) {
    void *d  = fld<void *>(con, g_b.lines_data_off);
    void *ln = line_at(d, idx);
    g_b.string_free(line_text(ln));
    g_b.string_assign(line_text(ln), txt, len);
    line_attr(ln) = 0;
}

/* ── Line format buffer ─────────────────────────────────────────────── */

struct LBuf {
    char  buf[2048];
    size_t pos;

    LBuf() : pos(0) { std::memset(buf, 0, sizeof(buf)); }

    void col(char c) {
        if (pos + g_b.color_esc_len + 1 > 2047) return;
        std::memcpy(buf + pos, g_b.color_esc, g_b.color_esc_len);
        pos += g_b.color_esc_len;
        buf[pos++] = c;
    }
    void raw(const char *s, size_t n) {
        size_t a = 2047 - pos;
        size_t w = n < a ? n : a;
        std::memcpy(buf + pos, s, w);
        pos += w;
    }
    void str(const char *s) { raw(s, std::strlen(s)); }
    void ch(char c) { if (pos < 2047) buf[pos++] = c; }
    void done() { buf[pos] = '\0'; }
};

/* ── Tag info ───────────────────────────────────────────────────────── */

struct TagInfo { const char *tag; char tag_c; char body_c; };

TagInfo tag_for(int32_t lv) {
    switch (lv) {
        case 0: return {"CMD", 'O', '0'};
        case 1: return {"INF", 'U', '0'};
        case 3: return {"ERR", 'T', '0'};
        case 4: return {"WRN", '9', '0'};
        default: return {"DBG", 'M', '='};
    }
}

/* ── FormatLine (spec S2.2) ─────────────────────────────────────────── */

void format_line(LBuf &lb, const ol_cr_local_time_t &now,
                 const char *seg, size_t n, int32_t lv) {
    char ts[24];
    std::snprintf(ts, sizeof(ts), "%02u:%02u:%02u.%03u",
                  static_cast<unsigned>(now.hour),
                  static_cast<unsigned>(now.minute),
                  static_cast<unsigned>(now.second),
                  static_cast<unsigned>(now.milliseconds));

    bool inv = (n >= 17 && std::memcmp(seg, "Invalid command: ", 17) == 0);

    lb.col('5'); lb.str(ts); lb.ch(' ');
    lb.col('5'); lb.str("| ");

    if (inv) {
        size_t t = n - 17;
        if (t > 1200) t = 1200;
        lb.col('T'); lb.str("ERR "); lb.col('5'); lb.str("| ");
        lb.col('0'); lb.str("unknown command ");
        lb.col('9'); lb.ch('"'); lb.raw(seg + 17, t); lb.ch('"');
        lb.col('0');
    } else if (lv == 0) {
        size_t k = n < 1200 ? n : 1200;
        lb.col('O'); lb.str("CMD "); lb.col('5'); lb.str("| ");
        lb.col('0'); lb.str("Executing command: "); lb.raw(seg, k);
        lb.col('0');
    } else {
        size_t k = n < 1200 ? n : 1200;
        TagInfo ti = tag_for(lv);
        lb.col(ti.tag_c); lb.str(ti.tag); lb.ch(' ');
        lb.col('5'); lb.str("| ");
        lb.col(ti.body_c); lb.raw(seg, k);
        lb.col('0');
    }
}

/* ── Bounded length ─────────────────────────────────────────────────── */

size_t len4096(const char *s) {
    for (size_t i = 0; i < 4096; ++i)
        if (s[i] == '\0') return i;
    return 4096;
}

/* ── Module state ───────────────────────────────────────────────────── */

struct EchoRec {
    bool   pending = false;
    size_t index   = 0;
    char   text[1201] = {};
    size_t len     = 0;
};

struct AssertRun {
    bool     active = false;
    size_t   start  = 0;
    size_t   count  = 0;
    int32_t  level  = 0;
    uint32_t repeat = 0;
    size_t   len    = 0;
    char     text[4097] = {};
};

template <size_t SlotSz, size_t Cap>
struct Ring {
    char     slots[Cap][SlotSz]{};
    size_t   head    = 0;
    size_t   cnt     = 0;
    uint32_t dropped = 0;
    std::mutex mtx;

    void reset() {
        std::lock_guard<std::mutex> lk(mtx);
        head = cnt = 0;
        dropped = 0;
        std::memset(slots, 0, sizeof(slots));
    }
};

struct Capture {
    char   slots[32][2304]{};
    size_t start   = 0;
    size_t cnt     = 0;
    size_t omitted = 0;
    bool   armed   = false;
    std::mutex mtx;

    void reset() {
        std::lock_guard<std::mutex> lk(mtx);
        start = cnt = omitted = 0;
        armed = false;
        std::memset(slots, 0, sizeof(slots));
    }

    void arm() {
        std::lock_guard<std::mutex> lk(mtx);
        start = cnt = omitted = 0;
        armed = true;
    }

    void record(const char *src_p, int32_t lvl,
                const char *file_p, int32_t line_num,
                const char *msg) {
        std::lock_guard<std::mutex> lk(mtx);
        if (!armed || !msg || msg[0] == '\0') return;

        if (cnt == 32) {
            start = (start + 1) % 32;
            cnt   = 31;
            ++omitted;
        }
        size_t idx = (start + cnt) % 32;

        const char *s = src_p ? src_p : "Storm";

        const char *base = "?";
        if (file_p) {
            base = file_p;
            for (const char *p = file_p; *p; ++p)
                if (*p == '/' || *p == '\\') base = p + 1;
        }

        int r = std::snprintf(slots[idx], 2304,
            "  Native archive message [%.48s level=%d %.96s:%d]: %s",
            s, lvl, base, line_num, msg);

        if (r >= 2304) {
            const char trunc[] = " [truncated]";
            std::memcpy(slots[idx] + 2304 - 1 - 12, trunc, 12);
            slots[idx][2303] = '\0';
        }

        for (size_t i = 0; slots[idx][i] != '\0'; ++i) {
            char c = slots[idx][i];
            if (c == '\n' || c == '\r') slots[idx][i] = ' ';
        }
        ++cnt;
    }
};

EchoRec            g_echo;
AssertRun          g_assert;
Ring<1024, 128>    g_combat;
Ring<257, 128>     g_game_dbg;
Capture            g_capture;
std::atomic<bool>  g_dupe_latch{false};

/* ── Rewrite (spec S2.5) ───────────────────────────────────────────── */

bool rewrite(void *con, const ol_cr_local_time_t &now,
             const char *text, size_t rw_start, size_t rw_count,
             uint32_t r) {
    const char *p = text;
    size_t i = 0;
    size_t N = con_count(con);

    while (*p != '\0') {
        const char *seg = p;
        while (*p != '\n' && *p != '\0') ++p;
        size_t n = static_cast<size_t>(p - seg);

        if (i == 0) {
            char suffix[32];
            int sr = std::snprintf(suffix, sizeof(suffix),
                " %s0[x%s4%u%s0]",
                g_b.color_esc, g_b.color_esc, r, g_b.color_esc);

            if (sr < 1) {
                LBuf lb;
                format_line(lb, now, "", 0, 4);
                lb.done();
                if (N == 0 || rw_start + i >= N) return false;
                set_line(con, rw_start + i, lb.buf, lb.pos);
            } else {
                size_t s = static_cast<size_t>(sr);
                if (s > 31) s = 31;
                size_t k = n;
                if (k > 1200 - s) k = 1200 - s;

                char combined[2048];
                std::memcpy(combined, seg, k);
                std::memcpy(combined + k, suffix, s);

                LBuf lb;
                format_line(lb, now, combined, k + s, 4);
                lb.done();
                if (N == 0 || rw_start + i >= N) return false;
                set_line(con, rw_start + i, lb.buf, lb.pos);
            }
        } else {
            LBuf lb;
            format_line(lb, now, seg, n, 4);
            lb.done();
            if (N == 0 || rw_start + i >= N) return false;
            set_line(con, rw_start + i, lb.buf, lb.pos);
        }

        ++i;
        if (*p == '\n') ++p;
    }
    return i == rw_count;
}

/* ═══════════════════════════════════════════════════════════════════════
 * Export implementations
 * ═══════════════════════════════════════════════════════════════════════ */

static constexpr char ASSERT_PFX[] =
    "An assertion was caught and ignored.";
static constexpr size_t ASSERT_PFX_LEN = 36;

/* 1004 — AppendConsoleMessage */

void impl_AppendConsoleMessage(const char *text, int32_t level) {
    if (!text || text[0] == '\0') return;

    void *con = g_b.console_get();
    if (!con) return;

    ol_cr_local_time_t now;
    g_b.get_local_time(&now);
    size_t L = len4096(text);

    /* Step 2: repeated assertion collapse */
    if (g_assert.active && level == 4 && L >= ASSERT_PFX_LEN &&
        std::memcmp(text, ASSERT_PFX, ASSERT_PFX_LEN) == 0) {
        size_t N = con_count(con);
        if (g_assert.count != 0 && g_assert.count <= N &&
            g_assert.start == N - g_assert.count &&
            g_assert.level == 4 && g_assert.len == L &&
            std::memcmp(g_assert.text, text, L) == 0) {

            uint32_t r = g_assert.repeat + 1;
            if (r == 0) r = 0xFFFFFFFF;

            if (rewrite(con, now, text,
                        g_assert.start, g_assert.count, r)) {
                g_assert.repeat = r;
                g_echo.pending  = false;
                return;
            }
        }
    }

    /* Step 3 */
    size_t startCount = con_count(con);
    int net = 0;

    /* Step 4: segments */
    const char *p = text;
    while (*p != '\0') {
        const char *seg = p;
        while (*p != '\n' && *p != '\0') ++p;
        size_t n = static_cast<size_t>(p - seg);

        /* 4.1 echo replacement */
        bool inv = (n >= 17 &&
                    std::memcmp(seg, "Invalid command: ", 17) == 0);
        bool keep;
        bool replaced = false;

        if (!inv) {
            keep = (level != 0);
        } else {
            keep = true;
            if (g_echo.pending && con_count(con) != 0) {
                size_t t = n - 17;
                if (t > 1200) t = 1200;
                size_t cur = con_count(con);
                if (g_echo.index == cur - 1 &&
                    g_echo.len == t &&
                    std::memcmp(g_echo.text, seg + 17, t) == 0) {
                    pop_line(con);
                    g_echo.pending = false;
                    replaced = true;
                }
            }
        }

        /* 4.2 format */
        LBuf lb;
        format_line(lb, now, seg, n, level);
        lb.done();

        /* 4.3 append */
        if (push_line(con, lb.buf, lb.pos)) {
            g_echo.pending = false;
            if (!keep) {
                g_echo.index = con_count(con) - 1;
                size_t cl = n < 1200 ? n : 1200;
                std::memcpy(g_echo.text, seg, cl);
                g_echo.text[cl] = '\0';
                g_echo.len     = cl;
                g_echo.pending = true;
            }
            net += replaced ? 0 : 1;
        } else {
            /* 4.4 growth failure */
            net += replaced ? -1 : 0;
        }

        if (*p == '\n') ++p;
    }

    /* Step 5: assert-run record */
    size_t added = con_count(con) - startCount;
    if (added != 0 && level == 4 && L >= ASSERT_PFX_LEN &&
        std::memcmp(text, ASSERT_PFX, ASSERT_PFX_LEN) == 0) {
        g_assert.active = true;
        g_assert.start  = startCount;
        g_assert.count  = added;
        g_assert.level  = 4;
        g_assert.repeat = 1;
        g_assert.len    = L;
        size_t cp = L < 4096 ? L : 4096;
        std::memcpy(g_assert.text, text, cp);
        g_assert.text[cp] = '\0';
    } else {
        g_assert.active = false;
    }

    /* Step 6: scroll */
    if (net != 0) {
        int32_t s = fld<int32_t>(con, g_b.scroll_off);
        if (s != 0) {
            int64_t ns = static_cast<int64_t>(s) + net;
            if (ns < 0) ns = 0;
            if (ns > 2147483647) ns = 2147483647;
            g_b.console_set_scroll(static_cast<int32_t>(ns));
        }
    }
}

/* 1011 — EnqueueFormattedMessageV */

void impl_EnqueueFormattedMessageV(const char *channel, int32_t severity,
                                   int32_t passthrough1, const char *fmt,
                                   va_list args) {
    const char *f = fmt ? fmt : "";

    /* Step 1: console copy */
    const char *sup = g_b.get_suppression();
    bool suppress = (sup && std::strstr(f, sup) != nullptr);

    if (!suppress) {
        char buf[4096];
        std::memset(buf, 0, sizeof(buf));
        va_list ac;
        va_copy(ac, args);
        int r = std::vsnprintf(buf, sizeof(buf), f, ac);
        va_end(ac);

        if (r < 0) {
            std::snprintf(buf, sizeof(buf),
                "Bad diagnostic message: format string is '%s'", f);
        }
        impl_AppendConsoleMessage(buf, severity == 1 ? 2 : 1);
    }

    /* Step 2: load-time duplicate channel */
    const char *ch = channel ? channel : "";
    if (std::strcmp(ch, "LOADDELETEDUPE") == 0) {
        char logbuf[4096];
        const char *pfx = "[D2R:LOADDELETEDUPE] ";
        size_t plen = std::strlen(pfx);
        std::memcpy(logbuf, pfx, plen);

        va_list ac2;
        va_copy(ac2, args);
        int r2 = std::vsnprintf(logbuf + plen,
                                sizeof(logbuf) - plen, f, ac2);
        va_end(ac2);

        if (r2 < 0) {
            std::snprintf(logbuf + plen, sizeof(logbuf) - plen,
                "Bad diagnostic message: format string is '%s'", f);
        }
        g_b.log_fn("WARN", logbuf);

        if (std::strstr(f, "Detected duplicate item") != nullptr) {
            bool expected = false;
            if (g_dupe_latch.compare_exchange_strong(expected, true)) {
                g_b.log_fn("WARN",
                    "D2R's native anti-duplicate protection removed the "
                    "later-loaded copy because its persistent item ID was "
                    "already present. Check both the character and shared "
                    "stash; restoring either one independently can recreate "
                    "this conflict.");
            }
        }
    }

    /* Step 3: forward unchanged */
    g_b.orig_enqueue(channel, severity, passthrough1, fmt, args);
}

/* 1108 — D2RLogCallback */

int64_t impl_D2RLogCallback(const char *source, int32_t lvl,
                             const char *file, int32_t line_num,
                             const char *message) {
    g_capture.record(source, lvl, file, line_num, message);

    if (lvl > 3 || g_b.devlog_fn("native_blizzard")) {
        g_b.native_log_sink(0, source, lvl, file, line_num, message);
    }
    return 0;
}

/* 1026 — WriteCombatDebugMessageToConsole */

uint64_t impl_WriteCombat(void * /*ctx*/, const char *text) {
    if (!text || text[0] == '\0') return 0;

    char buf[1024];
    size_t i = 0;
    while (i < 1023 && text[i] != '\0') {
        char c = text[i];
        buf[i] = (c == '\n' || c == '\r') ? ' ' : c;
        ++i;
    }
    buf[i] = '\0';

    std::lock_guard<std::mutex> lk(g_combat.mtx);
    if (g_combat.cnt == 128) {
        g_combat.head = (g_combat.head + 1) % 128;
        --g_combat.cnt;
        ++g_combat.dropped;
    }
    size_t idx = (g_combat.head + g_combat.cnt) % 128;
    std::memcpy(g_combat.slots[idx], buf, i + 1);
    ++g_combat.cnt;
    return 1;
}

/* 1041 — WriteGameDebugMessageToConsole */

void impl_WriteGameDebug(void * /*ctx*/, const char *text, uint64_t sz) {
    if (!text || sz == 0 || text[0] == '\0') return;

    size_t lim = sz < 256 ? static_cast<size_t>(sz) : 256;
    char buf[257];
    size_t i = 0;
    while (i < lim && text[i] != '\0') {
        buf[i] = text[i];
        ++i;
    }
    buf[i] = '\0';

    std::lock_guard<std::mutex> lk(g_game_dbg.mtx);
    if (g_game_dbg.cnt == 128) {
        g_game_dbg.head = (g_game_dbg.head + 1) % 128;
        --g_game_dbg.cnt;
        ++g_game_dbg.dropped;
    }
    size_t idx = (g_game_dbg.head + g_game_dbg.cnt) % 128;
    std::memcpy(g_game_dbg.slots[idx], buf, i + 1);
    ++g_game_dbg.cnt;
}

/* 1005 — BuildCVarRegistryStatePath */

bool impl_BuildCVarPath(void *out) {
    if (!out) return false;

    const char *dir = g_b.get_config_dir();
    if (!dir || dir[0] == '\0') return false;

    char path[4096];
    int r = std::snprintf(path, sizeof(path), "%s\\console_cvars.cfg", dir);
    if (r <= 0 || static_cast<size_t>(r) >= sizeof(path)) return false;

    g_b.string_assign(out, path, static_cast<size_t>(r));
    return true;
}

/* 1003 — ToggleFrameAdvance */

bool impl_ToggleFrameAdvance(void) {
    if (*g_b.debug_disabled_by_mod || *g_b.debug_disabled != 0)
        return false;

    int32_t old = *g_b.frame_advance_enabled;
    *g_b.frame_advance_pending_steps = 0;
    *g_b.frame_advance_enabled = (old == 0) ? 1 : 0;
    return old == 0;
}

/* 1169 — ShowTerrorZoneLevelMessage */

void impl_ShowTerrorZone(int64_t a, int64_t b, int64_t c, int64_t d) {
    if (*g_b.reload_restart_active) return;
    g_b.orig_show_tz(a, b, c, d);
}

} /* anonymous namespace */

/* ═══════════════════════════════════════════════════════════════════════
 * Public API
 * ═══════════════════════════════════════════════════════════════════════ */

void ol_cr_register_console(ol_cr_export_table_t *exports,
                            const ol_cr_bindings_t *bindings) {
    if (!exports || !bindings) return;

    auto fn = [&](const char *n) {
        return ol_cr_bindings_get_fn(bindings, n);
    };
    auto var = [&](const char *n) {
        return ol_cr_bindings_get_var(bindings, n);
    };

    g_b.console_get      = reinterpret_cast<ConsoleGetFn>(fn("game.fn.console_get"));
    g_b.console_set_scroll = reinterpret_cast<ConsoleSetScrollFn>(fn("game.fn.console_set_scroll"));
    g_b.string_assign    = reinterpret_cast<StringAssignFn>(fn("game.fn.string_assign"));
    g_b.string_free      = reinterpret_cast<StringFreeFn>(fn("game.fn.string_free"));
    g_b.string_init      = reinterpret_cast<StringInitFn>(fn("game.fn.string_init"));
    g_b.mem_alloc        = reinterpret_cast<ol_cr_mem_alloc_fn>(fn("game.fn.mem_alloc"));
    g_b.mem_free         = reinterpret_cast<ol_cr_mem_free_fn>(fn("game.fn.mem_free"));
    g_b.orig_enqueue     = reinterpret_cast<OrigEnqueueFn>(fn("game.fn.original_EnqueueFormattedMessageV"));
    g_b.orig_show_tz     = reinterpret_cast<ShowTzFn>(fn("game.fn.original_ShowTerrorZoneLevelMessage"));
    g_b.native_log_sink  = reinterpret_cast<NativeLogSinkFn>(fn("game.fn.native_log_sink"));
    g_b.log_fn           = reinterpret_cast<LogFn>(fn("core.fn.log"));
    g_b.devlog_fn        = reinterpret_cast<DevLogFn>(fn("core.fn.devlog"));
    g_b.get_suppression  = reinterpret_cast<GetSuppressionFn>(fn("core.fn.get_console_suppression"));
    g_b.get_config_dir   = reinterpret_cast<GetConfigDirFn>(fn("core.fn.get_config_dir_utf8"));
    g_b.get_local_time   = reinterpret_cast<GetLocalTimeFn>(fn("core.fn.get_local_time"));

    g_b.debug_disabled            = static_cast<uint8_t *>(var("game.var.debug_disabled"));
    g_b.frame_advance_enabled     = static_cast<int32_t *>(var("game.var.frame_advance_enabled"));
    g_b.frame_advance_pending_steps = static_cast<int32_t *>(var("game.var.frame_advance_pending_steps"));
    g_b.debug_disabled_by_mod     = static_cast<bool *>(var("core.var.debug_disabled_by_mod"));
    g_b.reload_restart_active     = static_cast<bool *>(var("core.var.reload_restart_active"));

    g_b.lines_data_off  = ol_cr_bindings_get_field(bindings, "game.field.console.lines.data");
    g_b.lines_count_off = ol_cr_bindings_get_field(bindings, "game.field.console.lines.count");
    g_b.lines_cap_off   = ol_cr_bindings_get_field(bindings, "game.field.console.lines.capacity");
    g_b.scroll_off      = ol_cr_bindings_get_field(bindings, "game.field.console.scroll_offset");
    g_b.line_text_off   = ol_cr_bindings_get_field(bindings, "game.field.console_line.text");
    g_b.line_attr_off   = ol_cr_bindings_get_field(bindings, "game.field.console_line.attr");
    g_b.line_stride     = ol_cr_bindings_get_const(bindings, "game.const.console_line_size");
    g_b.string_data_off = ol_cr_bindings_get_field(bindings, "game.field.string.data");
    g_b.string_size_off = ol_cr_bindings_get_field(bindings, "game.field.string.size");
    g_b.color_esc_len   = encode_utf8(
        static_cast<uint32_t>(ol_cr_bindings_get_const(bindings, "game.const.text_color_escape")),
        g_b.color_esc);

    ol_cr_export_table_register(exports, 1003, "ToggleFrameAdvance",
        reinterpret_cast<void(*)(void)>(&impl_ToggleFrameAdvance));
    ol_cr_export_table_register(exports, 1004, "AppendConsoleMessage",
        reinterpret_cast<void(*)(void)>(&impl_AppendConsoleMessage));
    ol_cr_export_table_register(exports, 1005, "BuildCVarRegistryStatePath",
        reinterpret_cast<void(*)(void)>(&impl_BuildCVarPath));
    ol_cr_export_table_register(exports, 1011, "EnqueueFormattedMessageV",
        reinterpret_cast<void(*)(void)>(&impl_EnqueueFormattedMessageV));
    ol_cr_export_table_register(exports, 1026, "WriteCombatDebugMessageToConsole",
        reinterpret_cast<void(*)(void)>(&impl_WriteCombat));
    ol_cr_export_table_register(exports, 1041, "WriteGameDebugMessageToConsole",
        reinterpret_cast<void(*)(void)>(&impl_WriteGameDebug));
    ol_cr_export_table_register(exports, 1108, "D2RLogCallback",
        reinterpret_cast<void(*)(void)>(&impl_D2RLogCallback));
    ol_cr_export_table_register(exports, 1169, "ShowTerrorZoneLevelMessage",
        reinterpret_cast<void(*)(void)>(&impl_ShowTerrorZone));
}

void ol_cr_console_reset(void) {
    g_echo   = EchoRec{};
    g_assert = AssertRun{};
    g_combat.reset();
    g_game_dbg.reset();
    g_capture.reset();
    g_dupe_latch.store(false);
}

void ol_cr_console_get_echo(ol_cr_console_echo_info_t *out) {
    if (!out) return;
    out->pending = g_echo.pending;
    out->index   = g_echo.index;
    out->len     = g_echo.len;
}

void ol_cr_console_get_assert(ol_cr_console_assert_info_t *out) {
    if (!out) return;
    out->active = g_assert.active;
    out->start  = g_assert.start;
    out->count  = g_assert.count;
    out->repeat = g_assert.repeat;
    out->len    = g_assert.len;
}

size_t ol_cr_console_combat_queue_count(void) {
    std::lock_guard<std::mutex> lk(g_combat.mtx);
    return g_combat.cnt;
}

uint32_t ol_cr_console_combat_queue_dropped(void) {
    std::lock_guard<std::mutex> lk(g_combat.mtx);
    return g_combat.dropped;
}

bool ol_cr_console_combat_queue_pop(char *buf, size_t bufsize) {
    std::lock_guard<std::mutex> lk(g_combat.mtx);
    if (g_combat.cnt == 0) return false;
    size_t cp = bufsize < 1024 ? bufsize : 1024;
    std::memcpy(buf, g_combat.slots[g_combat.head], cp);
    g_combat.head = (g_combat.head + 1) % 128;
    --g_combat.cnt;
    return true;
}

size_t ol_cr_console_game_queue_count(void) {
    std::lock_guard<std::mutex> lk(g_game_dbg.mtx);
    return g_game_dbg.cnt;
}

bool ol_cr_console_game_queue_pop(char *buf, size_t bufsize) {
    std::lock_guard<std::mutex> lk(g_game_dbg.mtx);
    if (g_game_dbg.cnt == 0) return false;
    size_t cp = bufsize < 257 ? bufsize : 257;
    std::memcpy(buf, g_game_dbg.slots[g_game_dbg.head], cp);
    g_game_dbg.head = (g_game_dbg.head + 1) % 128;
    --g_game_dbg.cnt;
    return true;
}

void ol_cr_console_get_capture(ol_cr_console_capture_info_t *out) {
    if (!out) return;
    std::lock_guard<std::mutex> lk(g_capture.mtx);
    out->count   = g_capture.cnt;
    out->omitted = g_capture.omitted;
    out->armed   = g_capture.armed;
}

void ol_cr_console_capture_arm(void) {
    g_capture.arm();
}

bool ol_cr_console_capture_slot(size_t index, char *buf, size_t bufsize) {
    std::lock_guard<std::mutex> lk(g_capture.mtx);
    if (index >= g_capture.cnt) return false;
    size_t real = (g_capture.start + index) % 32;
    size_t cp = bufsize < 2304 ? bufsize : 2304;
    std::memcpy(buf, g_capture.slots[real], cp);
    return true;
}
