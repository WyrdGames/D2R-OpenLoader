/*
 * other.cpp — Clean-room Group 14 (other) exports for D2RCore compatibility.
 *
 * Exports:
 *   1229  ReadPlayerFormatStatId
 *   1355  PlaceSecondaryBorderGroup
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "other.hpp"

#include "openloader/compat/d2rcore_item_read.hpp"
#include "openloader/compat/d2rcore_record.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

static const ol_cr_bindings_t *s_bindings = nullptr;

static thread_local ol_cr_player_format *tls_player_format = nullptr;
static thread_local bool tls_player_stats_read_failed = false;

static ol_cr_fatal_handler_fn s_fatal_handler = nullptr;

void ol_cr_other_set_player_format(ol_cr_player_format *fmt) {
    tls_player_format = fmt;
}

ol_cr_player_format *ol_cr_other_get_player_format(void) {
    return tls_player_format;
}

void ol_cr_other_set_player_stats_read_failed(bool v) {
    tls_player_stats_read_failed = v;
}

bool ol_cr_other_get_player_stats_read_failed(void) {
    return tls_player_stats_read_failed;
}

void ol_cr_other_set_fatal_handler(ol_cr_fatal_handler_fn fn) {
    s_fatal_handler = fn;
}

/* ── helpers ──────────────────────────────────────────────────────────── */

namespace {

template <typename T>
T rd(const void *base, intptr_t off) {
    T val;
    std::memcpy(&val, static_cast<const char *>(base) + off, sizeof(T));
    return val;
}

template <typename T>
void wr(void *base, intptr_t off, T val) {
    std::memcpy(static_cast<char *>(base) + off, &val, sizeof(T));
}

[[noreturn]] void outdoor_fatal(const char *reason, uint64_t detail) {
    char buf[256];
    std::snprintf(buf, sizeof(buf),
                  "Outdoor map generation stopped because %s (detail=%llu).",
                  reason, static_cast<unsigned long long>(detail));
    if (s_fatal_handler) {
        s_fatal_handler(buf);
    }
    std::fprintf(stderr, "%s\n", buf);
    ol::cr::record::fatal(0, buf);
    std::abort();
}

uint32_t seed_step(void *level, intptr_t seed_off) {
    uint32_t lo = rd<uint32_t>(level, seed_off);
    uint32_t hi = rd<uint32_t>(level, seed_off +
                               static_cast<intptr_t>(sizeof(uint32_t)));
    uint64_t mul = static_cast<uint64_t>(
        ol_cr_bindings_get_const(s_bindings, "game.const.seed_multiplier"));
    uint64_t x = static_cast<uint64_t>(lo) * mul + static_cast<uint64_t>(hi);
    lo = static_cast<uint32_t>(x & 0xFFFFFFFFu);
    hi = static_cast<uint32_t>(x >> 32);
    wr<uint32_t>(level, seed_off, lo);
    wr<uint32_t>(level, seed_off +
                 static_cast<intptr_t>(sizeof(uint32_t)), hi);
    return lo;
}

} // anonymous namespace

/* ── Export 1229: ReadPlayerFormatStatId ──────────────────────────────── */

static uint32_t ReadPlayerFormatStatId(void *reader, uint32_t bits,
                                       uint64_t passthrough1,
                                       uint64_t passthrough2) {
    uint32_t n;
    uint32_t term;
    const bool wide = (ol::cr::tl_read_context != nullptr && ol::cr::tl_read_context->wide)
                   || (tls_player_format != nullptr && tls_player_format->wide);
    if (wide) {
        n = 16;
        term = 65535u;
    } else {
        n = bits;
        term = static_cast<uint32_t>(
            ol_cr_bindings_get_const(s_bindings,
                                     "game.const.player_stat_id_terminator"));
    }

    using read_fn_t = uint32_t (*)(void *, uint32_t, uint64_t, uint64_t);
    auto read_fn = reinterpret_cast<read_fn_t>(
        ol_cr_bindings_get_fn(s_bindings, "game.fn.bit_reader_read"));
    uint32_t v = read_fn(reader, n, passthrough1, passthrough2);

    intptr_t overflow_off =
        ol_cr_bindings_get_field(s_bindings, "game.field.bit_reader.overflow");
    uint32_t overflow = rd<uint32_t>(reader, overflow_off);

    if (overflow == 0u && (v == term || v < 32768u)) {
        return (v == term) ? 65535u : v;
    }

    tls_player_stats_read_failed = true;
    if (tls_player_format != nullptr) {
        tls_player_format->failed = true;
    }
    if (ol::cr::tl_read_context != nullptr) {
        ol::cr::tl_read_context->failed = true;
    }
    return 65535u;
}

/* ── Export 1355: PlaceSecondaryBorderGroup ───────────────────────────── */

static bool PlaceSecondaryBorderGroup(uint8_t placementFlag,
                                      void *ctx, void *group, void *preset) {
    /* 1. null checks */
    if (ctx == nullptr || group == nullptr || preset == nullptr) {
        outdoor_fatal("a secondary-border argument is null", 0);
    }

    /* 2. layout null checks */
    intptr_t off_ctx_level =
        ol_cr_bindings_get_field(s_bindings, "game.field.outdoor_ctx.level");
    intptr_t off_ctx_grid =
        ol_cr_bindings_get_field(s_bindings, "game.field.outdoor_ctx.grid");
    intptr_t off_ctx_mode =
        ol_cr_bindings_get_field(s_bindings, "game.field.outdoor_ctx.mode");

    void *level = rd<void *>(ctx, off_ctx_level);
    void *grid  = rd<void *>(ctx, off_ctx_grid);

    if (level == nullptr || grid == nullptr) {
        outdoor_fatal("the secondary-border layout is null", 0);
    }

    intptr_t off_layout_flags =
        ol_cr_bindings_get_field(s_bindings, "game.field.level.layout_flags");
    uint32_t *layout_flags_ptr = rd<uint32_t *>(level, off_layout_flags);
    if (layout_flags_ptr == nullptr) {
        outdoor_fatal("the secondary-border layout is null", 0);
    }

    /* 3. dimension checks */
    intptr_t off_span =
        ol_cr_bindings_get_field(s_bindings, "game.field.border_group.span");
    intptr_t off_pw =
        ol_cr_bindings_get_field(s_bindings, "game.field.border_preset.width");
    intptr_t off_ph =
        ol_cr_bindings_get_field(s_bindings, "game.field.border_preset.height");

    int32_t span_val = rd<int32_t>(group, off_span);
    int32_t pw       = rd<int32_t>(preset, off_pw);
    int32_t ph       = rd<int32_t>(preset, off_ph);

    if (span_val <= 0 || pw <= 0 || ph <= 0) {
        outdoor_fatal("a secondary-border dimension is invalid", 0);
    }

    /* 4. adjust */
    int32_t mode_val = rd<int32_t>(ctx, off_ctx_mode);
    int32_t mode_adj = static_cast<int32_t>(
        ol_cr_bindings_get_const(s_bindings,
                                 "game.const.outdoor_ctx_mode_adjusted"));
    uint32_t adjust_mask = static_cast<uint32_t>(
        ol_cr_bindings_get_const(s_bindings,
                                 "game.const.border_layout_adjust_mask"));

    int32_t adjust = 1;
    if (mode_val == mode_adj) {
        uint32_t flags_val = *layout_flags_ptr;
        adjust = ((flags_val & adjust_mask) == 0u) ? 1 : -1;
    }

    /* 5. compute cols, r1, rows (signed 64-bit) */
    intptr_t off_grid_w =
        ol_cr_bindings_get_field(s_bindings, "game.field.outdoor_grid.width");
    intptr_t off_grid_h =
        ol_cr_bindings_get_field(s_bindings, "game.field.outdoor_grid.height");

    int32_t grid_w = rd<int32_t>(grid, off_grid_w);
    int32_t grid_h = rd<int32_t>(grid, off_grid_h);

    int64_t cols = static_cast<int64_t>(grid_w)
                 - static_cast<int64_t>(pw) * static_cast<int64_t>(span_val)
                 + static_cast<int64_t>(adjust);
    int64_t r1   = static_cast<int64_t>(grid_h)
                 - static_cast<int64_t>(ph) * static_cast<int64_t>(span_val);
    int64_t rows = r1 + 1;

    if (cols < INT32_MIN || r1 < static_cast<int64_t>(INT32_MIN) - 1) {
        outdoor_fatal(
            "the secondary-border dimensions are outside the game's range", 0);
    }

    /* 6. zero / opposite sign */
    if (cols == 0 || rows == 0 || (cols > 0) != (rows > 0)) {
        if (pw == 2147483647) {
            outdoor_fatal("the secondary-border variant width would overflow",
                          static_cast<uint64_t>(
                              static_cast<uint32_t>(pw)));
        }
        return false;
    }

    /* 7. both negative */
    if (cols < 0) {
        outdoor_fatal("the secondary-border area is negative", 0);
    }

    /* 8. count overflow */
    uint64_t ucols = static_cast<uint64_t>(cols);
    uint64_t urows = static_cast<uint64_t>(rows);
    if (ucols != 0u && urows > UINT64_MAX / ucols) {
        outdoor_fatal("the secondary-border coordinate count is too large",
                      ucols);
    }
    uint64_t count = urows * ucols;
    if (count >= (static_cast<uint64_t>(1) << 32)) {
        outdoor_fatal(
            "the secondary-border coordinate storage size would overflow",
            count);
    }
    if (pw == 2147483647) {
        outdoor_fatal("the secondary-border variant width would overflow",
                      static_cast<uint64_t>(
                          static_cast<uint32_t>(pw)));
    }

    /* 9. allocate cells */
    struct Cell {
        uint32_t x;
        uint32_t y;
    };
    auto *cells = static_cast<Cell *>(
        std::malloc(static_cast<size_t>(count) * sizeof(Cell)));
    if (cells == nullptr) {
        outdoor_fatal("coordinate storage could not be allocated", count);
    }

    uint32_t cols32 = static_cast<uint32_t>(cols);
    uint32_t rows32 = static_cast<uint32_t>(rows);
    for (uint32_t cy = 0; cy < rows32; cy++) {
        for (uint32_t cx = 0; cx < cols32; cx++) {
            cells[cy * cols32 + cx] = {cx, cy};
        }
    }

    /* 10. shuffle */
    intptr_t off_seed =
        ol_cr_bindings_get_field(s_bindings, "game.field.level.seed");
    uint32_t count32 = static_cast<uint32_t>(count);
    for (uint32_t si = 0; si < count32; si++) {
        uint32_t a = seed_step(level, off_seed) % count32;
        uint32_t b = seed_step(level, off_seed) % count32;
        Cell tmp = cells[a];
        cells[a] = cells[b];
        cells[b] = tmp;
    }

    /* 11. place */
    intptr_t off_drlg_type =
        ol_cr_bindings_get_field(s_bindings, "game.field.level.drlg_type");
    int32_t drlg_type = rd<int32_t>(level, off_drlg_type);
    int32_t skip_min = static_cast<int32_t>(
        ol_cr_bindings_get_const(s_bindings,
                                 "game.const.border_skip_drlg_min"));
    int32_t skip_max = static_cast<int32_t>(
        ol_cr_bindings_get_const(s_bindings,
                                 "game.const.border_skip_drlg_max"));

    intptr_t off_remaining =
        ol_cr_bindings_get_field(s_bindings,
                                 "game.field.border_group.remaining");
    intptr_t off_variant_count =
        ol_cr_bindings_get_field(s_bindings,
                                 "game.field.border_preset.variant_count");

    using can_place_fn_t =
        bool (*)(uint8_t, uint32_t, uint32_t, void *, void *, void *);
    using place_fn_t =
        void (*)(uint8_t, uint32_t, uint32_t, void *, void *, void *, int32_t);
    auto can_place_fn = reinterpret_cast<can_place_fn_t>(
        ol_cr_bindings_get_fn(s_bindings,
                              "game.fn.outdoor_border_can_place"));
    auto place_fn = reinterpret_cast<place_fn_t>(
        ol_cr_bindings_get_fn(s_bindings, "game.fn.outdoor_border_place"));

    for (uint32_t pi = 0; pi < count32; pi++) {
        uint32_t cx = cells[pi].x;
        uint32_t cy = cells[pi].y;

        /* 11.1 skip */
        if (mode_val == mode_adj
            && cols <= 5
            && drlg_type >= skip_min && drlg_type <= skip_max
            && r1 <= 4
            && cx == 2u && cy == 2u) {
            continue;
        }

        /* 11.2 can place */
        if (!can_place_fn(placementFlag, cx, cy, ctx, preset, group)) {
            continue;
        }

        /* 11.3 variant */
        int32_t k = rd<int32_t>(preset, off_variant_count);
        int64_t variant;
        if (k <= 0) {
            variant = static_cast<int64_t>(pw) + 1;
        } else {
            uint32_t sv = seed_step(level, off_seed);
            variant =
                (static_cast<int64_t>(sv % static_cast<uint32_t>(k)) + 1) *
                (static_cast<int64_t>(pw) + 1);
        }
        if (variant > 2147483647) {
            std::free(cells);
            outdoor_fatal("the secondary-border variant is too large", 0);
        }

        /* 11.4 place */
        place_fn(placementFlag, cx, cy, ctx, preset, group,
                 static_cast<int32_t>(variant));

        /* 11.5 remaining */
        uint32_t remaining = rd<uint32_t>(group, off_remaining);
        if (remaining < 2u) {
            std::free(cells);
            return true;
        }
    }

    /* 12. release, return false */
    std::free(cells);
    return false;
}

/* ── registration ────────────────────────────────────────────────────── */

void ol_cr_register_other(ol_cr_export_table_t *exports,
                          const ol_cr_bindings_t *bindings) {
    s_bindings = bindings;
    ol_cr_export_table_register(
        exports, 1229, "ReadPlayerFormatStatId",
        ol::cr::record::export_fn<&ReadPlayerFormatStatId>());
    ol_cr_export_table_register(
        exports, 1355, "PlaceSecondaryBorderGroup",
        ol::cr::record::export_fn<&PlaceSecondaryBorderGroup>());
}
