/*
 * test_q7.cpp — Encounter (1071, 1111, 1117, 1145-1147, 1164, 1165) and title/boot (112-114, 121, 130) exports.
 *
 * Test vectors from the released Q7 P1 and P2 specs, checked against fake game routines.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "cr_harness.hpp"
#include "openloader/compat/d2rcore_bindings.hpp"
#include "openloader/compat/d2rcore_record.h"
#include "openloader/compat/d2rcore_seam.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

extern "C" void ol_cr_register_noname(ol_cr_export_table_t* exports, const ol_cr_bindings_t* bindings);

namespace {

using Fn = void (*)(void);

template <typename F>
Fn as_fn(F* f) {
    return reinterpret_cast<Fn>(f);
}

/* ── Log sink ────────────────────────────────────────────────────────── */

std::vector<std::string> g_log;
std::mutex g_log_mutex;
bool g_log_throws = false;
bool g_game_throws = false;

void fake_log(const char* level, const char* message) {
    if (g_log_throws) throw std::runtime_error("log sink failed");
    std::lock_guard<std::mutex> lock(g_log_mutex);
    g_log.push_back(std::string(level ? level : "") + ": " + (message ? message : ""));
}

bool logged(const char* needle) {
    for (const auto& line : g_log)
        if (line.find(needle) != std::string::npos) return true;
    return false;
}

/* ── Fake game memory ────────────────────────────────────────────────── */

struct LevelEntry {
    uint64_t other;
    uint32_t activation_count;
    uint32_t tail;
};

struct FakeGame {
    uint64_t head[3];
    LevelEntry** level_table;
    uint64_t tail[2];
};

struct FakeRoom {
    int32_t level_id;
    int32_t drlg_level_id;
};

constexpr int kEntries = 8;
LevelEntry g_town{0x11, 0, 0x22};
LevelEntry g_moor{0x33, 0, 0x44};
LevelEntry* g_table[kEntries] = {};
FakeGame g_game{};

std::atomic<int> g_drlg_calls{0};

int32_t fake_room_level_id(void* room) {
    if (g_game_throws) throw std::runtime_error("game routine failed");
    return static_cast<FakeRoom*>(room)->level_id;
}

int32_t fake_room_level_id_drlg(void* room) {
    ++g_drlg_calls;
    return static_cast<FakeRoom*>(room)->drlg_level_id;
}

void reset_world() {
    g_log.clear();
    g_log_throws = false;
    g_game_throws = false;
    g_town = LevelEntry{0x11, 0, 0x22};
    g_moor = LevelEntry{0x33, 0, 0x44};
    std::memset(g_table, 0, sizeof(g_table));
    g_table[1] = &g_town;
    g_table[5] = &g_moor;
    g_game = FakeGame{};
    g_game.level_table = g_table;
    g_drlg_calls.store(0);
}

/* ── Argument-capturing forwards ─────────────────────────────────────── */

struct Capture {
    int calls = 0;
    uintptr_t a[6] = {};
};

Capture g_cap;

uintptr_t u(const void* p) { return reinterpret_cast<uintptr_t>(p); }
uintptr_t s(int64_t v) { return static_cast<uintptr_t>(static_cast<intptr_t>(v)); }

void note(uintptr_t a0 = 0, uintptr_t a1 = 0, uintptr_t a2 = 0, uintptr_t a3 = 0, uintptr_t a4 = 0,
          uintptr_t a5 = 0) {
    ++g_cap.calls;
    const uintptr_t v[6] = {a0, a1, a2, a3, a4, a5};
    for (int i = 0; i < 6; ++i) g_cap.a[i] = v[i];
}

uint16_t g_treasure_result = 0;

void fake_broadcast(void* game, const void* message) {
    if (g_game_throws) throw std::runtime_error("game routine failed");
    note(u(game), u(message));
}
void fake_minions(void* req, void* monster) { note(u(req), u(monster)); }
uint16_t fake_treasure(void* game, void* monster, int32_t difficulty, uint8_t alt) {
    if (g_game_throws) throw std::runtime_error("game routine failed");
    note(u(game), u(monster), static_cast<uintptr_t>(difficulty), alt);
    return g_treasure_result;
}
void fake_tier(void* monster, int32_t a, int32_t b, int32_t c, int32_t d) {
    note(u(monster), static_cast<uintptr_t>(static_cast<intptr_t>(a)), static_cast<uintptr_t>(static_cast<intptr_t>(b)),
         static_cast<uintptr_t>(static_cast<intptr_t>(c)), static_cast<uintptr_t>(static_cast<intptr_t>(d)));
}
void fake_roll(void* game, void* monster, int32_t a, int32_t lo, int32_t hi, void* ctx) {
    note(u(game), u(monster), static_cast<uintptr_t>(static_cast<intptr_t>(a)),
         static_cast<uintptr_t>(static_cast<intptr_t>(lo)), static_cast<uintptr_t>(static_cast<intptr_t>(hi)), u(ctx));
}
void fake_assign(void* game, void* monster, int32_t modifier, int32_t flag) {
    note(u(game), u(monster), static_cast<uintptr_t>(static_cast<intptr_t>(modifier)),
         static_cast<uintptr_t>(static_cast<intptr_t>(flag)));
}
void fake_label_set_text(void* label, const void* text) { note(u(label), u(text)); }
void fake_register_handler(int32_t id, void (*fn)(void)) { note(s(id), u(reinterpret_cast<const void*>(fn))); }
void fake_enumerate_pack(int32_t locale, void* cb) { note(static_cast<uintptr_t>(static_cast<intptr_t>(locale)), u(cb)); }

struct Fakes {
    const char* name;
    ol_cr_binding_kind_t kind;
    Fn fn;
    intptr_t value;
};

const Fakes kAllBindings[] = {
    {"game.fn.broadcast_to_clients", OL_CR_BIND_FN, as_fn(&fake_broadcast), 0},
    {"game.fn.room_level_id", OL_CR_BIND_FN, as_fn(&fake_room_level_id), 0},
    {"game.fn.room_level_id_drlg", OL_CR_BIND_FN, as_fn(&fake_room_level_id_drlg), 0},
    {"game.field.level_table", OL_CR_BIND_FIELD, nullptr, static_cast<intptr_t>(offsetof(FakeGame, level_table))},
    {"game.field.level_entry.activation_count", OL_CR_BIND_FIELD, nullptr,
     static_cast<intptr_t>(offsetof(LevelEntry, activation_count))},
    {"game.fn.spawn_monster_minions", OL_CR_BIND_FN, as_fn(&fake_minions), 0},
    {"game.fn.monster_treasure_class", OL_CR_BIND_FN, as_fn(&fake_treasure), 0},
    {"game.fn.apply_monster_tier", OL_CR_BIND_FN, as_fn(&fake_tier), 0},
    {"game.fn.roll_monster_modifiers", OL_CR_BIND_FN, as_fn(&fake_roll), 0},
    {"game.fn.assign_monster_modifier", OL_CR_BIND_FN, as_fn(&fake_assign), 0},
    {"game.fn.label_set_text", OL_CR_BIND_FN, as_fn(&fake_label_set_text), 0},
    {"game.fn.register_input_handler", OL_CR_BIND_FN, as_fn(&fake_register_handler), 0},
    {"game.fn.enumerate_language_pack", OL_CR_BIND_FN, as_fn(&fake_enumerate_pack), 0},
};

struct Fixture {
    ol::cr::Bindings bind;
    ol::cr::ExportTable exports;

    explicit Fixture(const char* without = nullptr) {
        reset_world();
        g_cap = Capture{};
        for (const auto& b : kAllBindings) {
            if (without && std::strcmp(without, b.name) == 0) continue;
            if (b.kind == OL_CR_BIND_FN)
                bind.set_fn(b.name, b.fn);
            else
                bind.set_field(b.name, b.value);
        }
        bind.set_fn("core.fn.log", as_fn(&fake_log));
        ol_cr_register_noname(exports.get(), bind.get());
    }

    template <typename Sig>
    Sig* get(uint32_t ordinal) {
        Sig* f = exports.find_by_ordinal<Sig>(ordinal);
        CR_CHECK(f != nullptr);
        return f;
    }
};

/* ── Forwards: every argument in its position, the result passed through ─ */

void test_broadcast_1111() {
    std::fprintf(stderr, "1111: both arguments forwarded\n");
    Fixture f;
    auto fn = f.get<void(void*, const void*)>(1111);
    int game = 0, message = 0;
    fn(&game, &message);
    CR_CHECK_EQ(g_cap.calls, 1);
    CR_CHECK_EQ(g_cap.a[0], u(&game));
    CR_CHECK_EQ(g_cap.a[1], u(&message));
}

void test_minions_1145() {
    std::fprintf(stderr, "1145: request and monster forwarded\n");
    Fixture f;
    auto fn = f.get<void(void*, void*)>(1145);
    int request = 0, monster = 0;
    fn(&request, &monster);
    CR_CHECK_EQ(g_cap.calls, 1);
    CR_CHECK_EQ(g_cap.a[0], u(&request));
    CR_CHECK_EQ(g_cap.a[1], u(&monster));
}

void test_treasure_1146() {
    std::fprintf(stderr, "1146: arguments forwarded, treasure class returned\n");
    Fixture f;
    auto fn = f.get<uint16_t(void*, void*, int32_t, uint8_t)>(1146);
    int game = 0, monster = 0;

    g_treasure_result = 0x211;
    CR_CHECK_EQ(fn(&game, &monster, 0, 0), uint16_t{0x211});
    CR_CHECK_EQ(g_cap.calls, 1);
    CR_CHECK_EQ(g_cap.a[0], u(&game));
    CR_CHECK_EQ(g_cap.a[1], u(&monster));
    CR_CHECK_EQ(g_cap.a[2], uintptr_t{0});
    CR_CHECK_EQ(g_cap.a[3], uintptr_t{0});

    g_treasure_result = 0xBEEF;
    CR_CHECK_EQ(fn(&game, &monster, 2, 1), uint16_t{0xBEEF});
    CR_CHECK_EQ(g_cap.calls, 2);
    CR_CHECK_EQ(g_cap.a[2], uintptr_t{2});
    CR_CHECK_EQ(g_cap.a[3], uintptr_t{1});

    g_treasure_result = 0;
    CR_CHECK_EQ(fn(&game, &monster, 1, 0), uint16_t{0});
}

void test_tier_1147() {
    std::fprintf(stderr, "1147: all five arguments forwarded\n");
    Fixture f;
    auto fn = f.get<void(void*, int32_t, int32_t, int32_t, int32_t)>(1147);
    int monster = 0;
    fn(&monster, 11, -22, 33, 0x44444444);
    CR_CHECK_EQ(g_cap.calls, 1);
    CR_CHECK_EQ(g_cap.a[0], u(&monster));
    CR_CHECK_EQ(g_cap.a[1], uintptr_t{11});
    CR_CHECK_EQ(g_cap.a[2], static_cast<uintptr_t>(static_cast<intptr_t>(-22)));
    CR_CHECK_EQ(g_cap.a[3], uintptr_t{33});
    CR_CHECK_EQ(g_cap.a[4], uintptr_t{0x44444444});
}

void test_roll_1164() {
    std::fprintf(stderr, "1164: all six arguments forwarded, stack arguments in place\n");
    Fixture f;
    auto fn = f.get<void(void*, void*, int32_t, int32_t, int32_t, void*)>(1164);
    int game = 0, monster = 0, ctx = 0;
    fn(&game, &monster, 0, 3, 7, &ctx);
    CR_CHECK_EQ(g_cap.calls, 1);
    CR_CHECK_EQ(g_cap.a[0], u(&game));
    CR_CHECK_EQ(g_cap.a[1], u(&monster));
    CR_CHECK_EQ(g_cap.a[2], uintptr_t{0});
    CR_CHECK_EQ(g_cap.a[3], uintptr_t{3});
    CR_CHECK_EQ(g_cap.a[4], uintptr_t{7});
    CR_CHECK_EQ(g_cap.a[5], u(&ctx));

    int other_ctx = 0;
    fn(&monster, &game, -5, 11, 19, &other_ctx);
    CR_CHECK_EQ(g_cap.calls, 2);
    CR_CHECK_EQ(g_cap.a[0], u(&monster));
    CR_CHECK_EQ(g_cap.a[1], u(&game));
    CR_CHECK_EQ(g_cap.a[2], s(-5));
    CR_CHECK_EQ(g_cap.a[3], uintptr_t{11});
    CR_CHECK_EQ(g_cap.a[4], uintptr_t{19});
    CR_CHECK_EQ(g_cap.a[5], u(&other_ctx));
}

void test_assign_1165() {
    std::fprintf(stderr, "1165: all four arguments forwarded\n");
    Fixture f;
    auto fn = f.get<void(void*, void*, int32_t, int32_t)>(1165);
    int game = 0, monster = 0;
    fn(&game, &monster, 0x9C, 1);
    CR_CHECK_EQ(g_cap.calls, 1);
    CR_CHECK_EQ(g_cap.a[0], u(&game));
    CR_CHECK_EQ(g_cap.a[1], u(&monster));
    CR_CHECK_EQ(g_cap.a[2], uintptr_t{0x9C});
    CR_CHECK_EQ(g_cap.a[3], uintptr_t{1});
    fn(&monster, &game, 0x31, 0);
    CR_CHECK_EQ(g_cap.a[0], u(&monster));
    CR_CHECK_EQ(g_cap.a[1], u(&game));
    CR_CHECK_EQ(g_cap.a[2], uintptr_t{0x31});
    CR_CHECK_EQ(g_cap.a[3], uintptr_t{0});
}

void test_label_113() {
    std::fprintf(stderr, "113: label and text forwarded\n");
    Fixture f;
    auto fn = f.get<void(void*, const void*)>(113);
    int label = 0, text = 0;
    for (int frame = 0; frame < 3; ++frame) fn(&label, &text);
    CR_CHECK_EQ(g_cap.calls, 3);
    CR_CHECK_EQ(g_cap.a[0], u(&label));
    CR_CHECK_EQ(g_cap.a[1], u(&text));
    CR_CHECK(g_log.empty());
}

void game_key_handler() {}
void second_handler() {}

void test_input_handler_121() {
    std::fprintf(stderr, "121: message id and handler forwarded\n");
    Fixture f;
    auto fn = f.get<void(int32_t, void (*)(void))>(121);
    fn(0x10010, &game_key_handler);
    CR_CHECK_EQ(g_cap.calls, 1);
    CR_CHECK_EQ(g_cap.a[0], uintptr_t{0x10010});
    CR_CHECK_EQ(g_cap.a[1], u(reinterpret_cast<const void*>(&game_key_handler)));
    fn(-3, &second_handler);
    CR_CHECK_EQ(g_cap.calls, 2);
    CR_CHECK_EQ(g_cap.a[0], s(-3));
    CR_CHECK_EQ(g_cap.a[1], u(reinterpret_cast<const void*>(&second_handler)));
}

void test_language_pack_130() {
    std::fprintf(stderr, "130: locale and callable forwarded, callable left alone\n");
    Fixture f;
    auto fn = f.get<void(int32_t, void*)>(130);
    unsigned char callable[32];
    for (size_t i = 0; i < sizeof(callable); ++i) callable[i] = static_cast<unsigned char>(i * 7 + 1);
    unsigned char before[sizeof(callable)];
    std::memcpy(before, callable, sizeof(callable));

    fn(0, callable);
    CR_CHECK_EQ(g_cap.calls, 1);
    CR_CHECK_EQ(g_cap.a[0], uintptr_t{0});
    CR_CHECK_EQ(g_cap.a[1], u(callable));
    fn(7, callable);
    CR_CHECK_EQ(g_cap.calls, 2);
    CR_CHECK_EQ(g_cap.a[0], uintptr_t{7});
    CR_CHECK(std::memcmp(before, callable, sizeof(callable)) == 0);
}

/* ── No-ops: nothing forwarded, nothing written ──────────────────────── */

void test_no_ops() {
    std::fprintf(stderr, "1071, 112, 114: no-ops that touch nothing\n");
    Fixture f;
    unsigned char game[64], monster[64], room[64];
    std::memset(game, 0xA1, sizeof(game));
    std::memset(monster, 0xB2, sizeof(monster));
    std::memset(room, 0xC3, sizeof(room));
    unsigned char game0[64], monster0[64], room0[64];
    std::memcpy(game0, game, sizeof(game));
    std::memcpy(monster0, monster, sizeof(monster));
    std::memcpy(room0, room, sizeof(room));

    f.get<void(void*, void*, void*)>(1071)(game, monster, room);
    f.get<void(void*, const void*)>(112)(game, monster);
    f.get<void(void*, void*)>(114)(room, nullptr);

    CR_CHECK_EQ(g_cap.calls, 0);
    CR_CHECK_EQ(g_drlg_calls, 0);
    CR_CHECK(g_log.empty());
    CR_CHECK(std::memcmp(game0, game, sizeof(game)) == 0);
    CR_CHECK(std::memcmp(monster0, monster, sizeof(monster)) == 0);
    CR_CHECK(std::memcmp(room0, room, sizeof(room)) == 0);
    CR_CHECK_EQ(g_town.activation_count, uint32_t{0});
}

void test_no_ops_without_bindings() {
    std::fprintf(stderr, "1071, 112, 114: need no binding\n");
    reset_world();
    ol::cr::Bindings bind;
    bind.set_fn("core.fn.log", as_fn(&fake_log));
    ol::cr::ExportTable exports;
    ol_cr_register_noname(exports.get(), bind.get());
    int x = 0;
    exports.find_by_ordinal<void(void*, void*, void*)>(1071)(&x, &x, &x);
    exports.find_by_ordinal<void(void*, const void*)>(112)(&x, &x);
    exports.find_by_ordinal<void(void*, void*)>(114)(&x, nullptr);
    CR_CHECK(g_log.empty());
}

/* ── 1117: room activation counter and level id ──────────────────────── */

void test_room_activation_1117() {
    std::fprintf(stderr, "1117: counter plus level id\n");
    Fixture f;
    auto fn = f.get<int32_t(void*, void*)>(1117);
    FakeRoom town{1, 1};
    FakeRoom moor{5, 2};

    CR_CHECK_EQ(fn(&g_game, &town), 1);
    CR_CHECK_EQ(g_town.activation_count, uint32_t{1});
    CR_CHECK_EQ(g_moor.activation_count, uint32_t{0});
    CR_CHECK_EQ(g_drlg_calls, 1);

    /* The result is the map-level id, not the id the counter was found by. */
    CR_CHECK_EQ(fn(&g_game, &moor), 2);
    CR_CHECK_EQ(g_moor.activation_count, uint32_t{1});
    CR_CHECK_EQ(g_town.activation_count, uint32_t{1});

    for (int i = 0; i < 4; ++i) CR_CHECK_EQ(fn(&g_game, &town), 1);
    CR_CHECK_EQ(g_town.activation_count, uint32_t{5});

    /* Only the counter field changes. */
    CR_CHECK_EQ(g_town.other, uint64_t{0x11});
    CR_CHECK_EQ(g_town.tail, uint32_t{0x22});
    CR_CHECK_EQ(g_moor.other, uint64_t{0x33});
    CR_CHECK_EQ(g_moor.tail, uint32_t{0x44});
    CR_CHECK(g_log.empty());
}

void test_room_activation_zero_results_1117() {
    std::fprintf(stderr, "1117: zero results\n");
    Fixture f;
    auto fn = f.get<int32_t(void*, void*)>(1117);
    FakeRoom town{1, 1};

    CR_CHECK_EQ(fn(nullptr, &town), 0);
    CR_CHECK_EQ(fn(&g_game, nullptr), 0);
    CR_CHECK_EQ(g_drlg_calls, 0);

    for (int32_t id : {0, -1, 0x10000, 0x7fffffff}) {
        FakeRoom room{id, 3};
        CR_CHECK_EQ(fn(&g_game, &room), 0);
    }
    CR_CHECK_EQ(g_drlg_calls, 0);

    /* No entry for this id: no counter, no second read. */
    FakeRoom missing{3, 3};
    CR_CHECK_EQ(fn(&g_game, &missing), 0);
    CR_CHECK_EQ(g_drlg_calls, 0);

    /* The counter moves before the map-level read, and a level id below 1 reads as 0. */
    FakeRoom no_level{1, 0};
    CR_CHECK_EQ(fn(&g_game, &no_level), 0);
    CR_CHECK_EQ(g_town.activation_count, uint32_t{1});
    FakeRoom negative{1, -4};
    CR_CHECK_EQ(fn(&g_game, &negative), 0);
    CR_CHECK_EQ(g_town.activation_count, uint32_t{2});
    CR_CHECK_EQ(g_drlg_calls, 2);

    /* Level 0xFFFF is the last id the game can name. */
    LevelEntry last{0, 0, 0};
    static LevelEntry* big[0x10000] = {};
    big[0xFFFF] = &last;
    g_game.level_table = big;
    FakeRoom edge{0xFFFF, 9};
    CR_CHECK_EQ(fn(&g_game, &edge), 9);
    CR_CHECK_EQ(last.activation_count, uint32_t{1});

    g_game.level_table = nullptr;
    CR_CHECK_EQ(fn(&g_game, &town), 0);
    CR_CHECK(g_log.empty());
}

void test_counter_wraps_1117() {
    std::fprintf(stderr, "1117: 32-bit counter wraps\n");
    Fixture f;
    auto fn = f.get<int32_t(void*, void*)>(1117);
    g_town.activation_count = 0xFFFFFFFFu;
    FakeRoom town{1, 1};
    CR_CHECK_EQ(fn(&g_game, &town), 1);
    CR_CHECK_EQ(g_town.activation_count, uint32_t{0});
    CR_CHECK_EQ(g_town.tail, uint32_t{0x22});
}

/* ── Missing bindings ────────────────────────────────────────────────── */

void test_optional_label_unbound_113() {
    std::fprintf(stderr, "113: unbound set-text is a logged no-op\n");
    Fixture f("game.fn.label_set_text");
    auto fn = f.get<void(void*, const void*)>(113);
    int label = 0, text = 0;
    for (int frame = 0; frame < 5; ++frame) fn(&label, &text);
    CR_CHECK_EQ(g_cap.calls, 0);
    CR_CHECK_EQ(g_log.size(), size_t{1});
    CR_CHECK(logged("ERROR"));
    CR_CHECK(logged("game.fn.label_set_text"));
}

void test_counter_unbound_1117() {
    std::fprintf(stderr, "1117: unbound activation counter is skipped, logged once, level id still returned\n");
    Fixture f("game.field.level_entry.activation_count");
    auto fn = f.get<int32_t(void*, void*)>(1117);
    FakeRoom town{1, 1};
    FakeRoom moor{5, 2};
    CR_CHECK_EQ(fn(&g_game, &town), 1);
    CR_CHECK_EQ(fn(&g_game, &moor), 2);
    CR_CHECK_EQ(fn(&g_game, &town), 1);
    CR_CHECK_EQ(g_drlg_calls, 3);
    CR_CHECK_EQ(g_town.activation_count, uint32_t{0});
    CR_CHECK_EQ(g_moor.activation_count, uint32_t{0});
    CR_CHECK_EQ(g_town.other, uint64_t{0x11});
    CR_CHECK_EQ(g_town.tail, uint32_t{0x22});
    CR_CHECK_EQ(g_log.size(), size_t{1});
    CR_CHECK(logged("WARN"));
    CR_CHECK(logged("game.field.level_entry.activation_count"));

    /* The earlier checks still hold: no entry or an out-of-range id returns 0, and nothing is logged again. */
    FakeRoom missing{3, 3};
    FakeRoom out_of_range{0, 3};
    CR_CHECK_EQ(fn(&g_game, &missing), 0);
    CR_CHECK_EQ(fn(&g_game, &out_of_range), 0);
    CR_CHECK_EQ(fn(nullptr, &town), 0);
    FakeRoom no_level{1, 0};
    CR_CHECK_EQ(fn(&g_game, &no_level), 0);
    CR_CHECK_EQ(g_log.size(), size_t{1});
}

template <typename Sig, typename... A>
void expect_unbound(uint32_t ordinal, const char* binding, A... args) {
    Fixture f(binding);
    auto fn = f.get<Sig>(ordinal);
    if constexpr (std::is_void_v<decltype(fn(args...))>) {
        fn(args...);
    } else {
        CR_CHECK_EQ(fn(args...), decltype(fn(args...)){});
    }
    CR_CHECK_EQ(g_cap.calls, 0);
    CR_CHECK(logged(binding));
    CR_CHECK(logged("ERROR"));
}

void test_required_unbound_at_call() {
    std::fprintf(stderr, "required bindings unbound at call time: logged, neutral result, nothing forwarded\n");
    int p = 0, q = 0;
    FakeRoom town{1, 1};
    expect_unbound<void(void*, const void*)>(1111, "game.fn.broadcast_to_clients", &p, &q);
    expect_unbound<void(void*, void*)>(1145, "game.fn.spawn_monster_minions", &p, &q);
    expect_unbound<uint16_t(void*, void*, int32_t, uint8_t)>(1146, "game.fn.monster_treasure_class", &p, &q, 0, uint8_t{0});
    expect_unbound<void(void*, int32_t, int32_t, int32_t, int32_t)>(1147, "game.fn.apply_monster_tier", &p, 1, 2, 3, 4);
    expect_unbound<void(void*, void*, int32_t, int32_t, int32_t, void*)>(1164, "game.fn.roll_monster_modifiers", &p, &q, 0,
                                                                         1, 2, &p);
    expect_unbound<void(void*, void*, int32_t, int32_t)>(1165, "game.fn.assign_monster_modifier", &p, &q, 3, 0);
    expect_unbound<void(int32_t, void (*)(void))>(121, "game.fn.register_input_handler", 0x10010, &game_key_handler);
    expect_unbound<void(int32_t, void*)>(130, "game.fn.enumerate_language_pack", 0, &p);
    for (const char* name : {"game.fn.room_level_id", "game.fn.room_level_id_drlg", "game.field.level_table"})
        expect_unbound<int32_t(void*, void*)>(1117, name, &g_game, &town);
    CR_CHECK_EQ(g_town.activation_count, uint32_t{0});
}

/* ── Exceptions never leave an export ────────────────────────────────── */

template <typename F>
bool no_throw(F&& call) {
    try {
        call();
    } catch (...) {
        return false;
    }
    return true;
}

void test_throwing_log_contained() {
    std::fprintf(stderr, "a throwing log sink: no exception leaves, the failure value comes back\n");
    int p = 0, q = 0;
    FakeRoom town{1, 1};
    auto contained = [&](const char* binding, auto call) {
        Fixture f(binding);
        g_log_throws = true;
        CR_CHECK(no_throw([&] { call(f); }));
        CR_CHECK_EQ(g_cap.calls, 0);
    };
    contained("game.fn.broadcast_to_clients", [&](Fixture& f) { f.get<void(void*, const void*)>(1111)(&p, &q); });
    contained("game.fn.spawn_monster_minions", [&](Fixture& f) { f.get<void(void*, void*)>(1145)(&p, &q); });
    contained("game.fn.apply_monster_tier",
              [&](Fixture& f) { f.get<void(void*, int32_t, int32_t, int32_t, int32_t)>(1147)(&p, 1, 2, 3, 4); });
    contained("game.fn.roll_monster_modifiers", [&](Fixture& f) {
        f.get<void(void*, void*, int32_t, int32_t, int32_t, void*)>(1164)(&p, &q, 1, 2, 3, &p);
    });
    contained("game.fn.assign_monster_modifier",
              [&](Fixture& f) { f.get<void(void*, void*, int32_t, int32_t)>(1165)(&p, &q, 1, 0); });
    contained("game.fn.register_input_handler",
              [&](Fixture& f) { f.get<void(int32_t, void (*)(void))>(121)(0x10010, &game_key_handler); });
    contained("game.fn.enumerate_language_pack", [&](Fixture& f) { f.get<void(int32_t, void*)>(130)(7, &p); });
    {
        Fixture f("game.fn.monster_treasure_class");
        g_log_throws = true;
        auto fn = f.get<uint16_t(void*, void*, int32_t, uint8_t)>(1146);
        uint16_t result = 0xFFFF;
        CR_CHECK(no_throw([&] { result = fn(&p, &q, 1, 0); }));
        CR_CHECK_EQ(result, uint16_t{0});
    }
    for (const char* binding : {"game.fn.room_level_id", "game.fn.room_level_id_drlg", "game.field.level_table"}) {
        Fixture f(binding);
        g_log_throws = true;
        auto fn = f.get<int32_t(void*, void*)>(1117);
        int32_t result = -1;
        CR_CHECK(no_throw([&] { result = fn(&g_game, &town); }));
        CR_CHECK_EQ(result, 0);
    }
    {
        Fixture f("game.fn.label_set_text");
        g_log_throws = true;
        auto fn = f.get<void(void*, const void*)>(113);
        CR_CHECK(no_throw([&] { fn(&p, &q); }));
    }
    {
        /* The warning is only a diagnostic: a failing log must not turn the level id into 0. */
        Fixture f("game.field.level_entry.activation_count");
        g_log_throws = true;
        auto fn = f.get<int32_t(void*, void*)>(1117);
        int32_t result = -1;
        CR_CHECK(no_throw([&] { result = fn(&g_game, &town); }));
        CR_CHECK_EQ(result, 1);
        CR_CHECK_EQ(g_town.activation_count, uint32_t{0});
    }
}

void test_throwing_game_routine_contained() {
    std::fprintf(stderr, "a throwing game routine: no exception leaves, the failure value comes back\n");
    Fixture f;
    int p = 0, q = 0;
    g_game_throws = true;
    CR_CHECK(no_throw([&] { f.get<void(void*, const void*)>(1111)(&p, &q); }));
    uint16_t treasure = 0xFFFF;
    CR_CHECK(no_throw([&] { treasure = f.get<uint16_t(void*, void*, int32_t, uint8_t)>(1146)(&p, &q, 0, 0); }));
    CR_CHECK_EQ(treasure, uint16_t{0});
    FakeRoom town{1, 1};
    int32_t level = -1;
    CR_CHECK(no_throw([&] { level = f.get<int32_t(void*, void*)>(1117)(&g_game, &town); }));
    CR_CHECK_EQ(level, 0);
    CR_CHECK_EQ(g_town.activation_count, uint32_t{0});
}

/* ── Concurrency ─────────────────────────────────────────────────────── */

void test_counter_unbound_concurrent_1117() {
    std::fprintf(stderr, "1117: unbound counter warns once across threads, every caller gets its level id\n");
    Fixture f("game.field.level_entry.activation_count");
    auto fn = f.get<int32_t(void*, void*)>(1117);

    constexpr int kThreads = 8;
    constexpr int kCalls = 500;
    struct World {
        LevelEntry entry{0, 0, 0};
        LevelEntry* table[4] = {};
        FakeGame game{};
    };
    std::vector<World> worlds(kThreads);
    for (auto& w : worlds) {
        w.table[2] = &w.entry;
        w.game.level_table = w.table;
    }
    std::atomic<int> wrong{0};
    std::atomic<bool> go{false};
    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&, t] {
            while (!go.load()) {
            }
            FakeRoom room{2, 10 + t};
            for (int i = 0; i < kCalls; ++i)
                if (fn(&worlds[static_cast<size_t>(t)].game, &room) != 10 + t) ++wrong;
        });
    }
    go.store(true);
    for (auto& th : threads) th.join();
    CR_CHECK_EQ(wrong.load(), 0);
    CR_CHECK_EQ(g_log.size(), size_t{1});
    CR_CHECK(logged("game.field.level_entry.activation_count"));
    for (auto& w : worlds) CR_CHECK_EQ(w.entry.activation_count, uint32_t{0});
}

void test_label_unbound_concurrent_113() {
    std::fprintf(stderr, "113: unbound set-text warns once across threads\n");
    Fixture f("game.fn.label_set_text");
    auto fn = f.get<void(void*, const void*)>(113);
    std::atomic<bool> go{false};
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t)
        threads.emplace_back([&] {
            int x = 0;
            while (!go.load()) {
            }
            for (int i = 0; i < 200; ++i) fn(&x, &x);
        });
    go.store(true);
    for (auto& th : threads) th.join();
    CR_CHECK_EQ(g_log.size(), size_t{1});
}

} // namespace

/* ── The recorded caller is the game's call site, not the export ─────── */

#if defined(_MSC_VER)
#define CR_NOINLINE __declspec(noinline)
#else
#define CR_NOINLINE __attribute__((noinline))
#endif

volatile int32_t g_sink = 0;

/* Stands in for the game's call site: the work after the call keeps the return address inside this function. */
CR_NOINLINE int32_t synthetic_caller_1117(int32_t (*fn)(void*, void*), void* game, void* room) {
    const int32_t level = fn(game, room);
    g_sink = level;
    return level;
}

/* The caller column reads "module+0xOFFSET"; two rows of one module give the distance between their addresses. */
bool caller_offset(const std::string& line, uintptr_t& offset) {
    const size_t plus = line.find("+0x");
    if (plus == std::string::npos) return false;
    offset = static_cast<uintptr_t>(std::stoull(line.substr(plus + 3), nullptr, 16));
    return true;
}

void test_counter_unbound_caller_1117() {
    std::fprintf(stderr, "1117: the unbound-counter record names the caller of the export\n");
    const auto path = std::filesystem::current_path() / "q7_record.tsv";
    CR_CHECK(ol_cr_record_open(path.string().c_str()));
    {
        Fixture f("game.field.level_entry.activation_count");
        auto fn = f.get<int32_t(void*, void*)>(1117);
        FakeRoom town{1, 1};
        CR_CHECK_EQ(synthetic_caller_1117(fn, &g_game, &town), 1);
        CR_CHECK_EQ(synthetic_caller_1117(fn, &g_game, &town), 1);
        const auto anchor = reinterpret_cast<uintptr_t>(&synthetic_caller_1117);
        (void)ol_cr_record(1, OL_CR_KIND_UNBOUND, "q7 anchor", reinterpret_cast<const void*>(anchor));
        /* The record is read back below, so the export's own address is anchored too. */
        const auto entry = reinterpret_cast<uintptr_t>(fn);
        (void)ol_cr_record(2, OL_CR_KIND_UNBOUND, "q7 export", reinterpret_cast<const void*>(entry));
        ol_cr_record_close();

        std::ifstream in(path);
        std::string line, unbound, anchor_row, export_row;
        while (std::getline(in, line)) {
            if (line.rfind("1117\t", 0) == 0 && line.find("activation_count") != std::string::npos) unbound = line;
            if (line.find("q7 anchor") != std::string::npos) anchor_row = line;
            if (line.find("q7 export") != std::string::npos) export_row = line;
        }
        uintptr_t at_unbound = 0, at_anchor = 0, at_export = 0;
        CR_CHECK(caller_offset(unbound, at_unbound));
        CR_CHECK(caller_offset(anchor_row, at_anchor));
        CR_CHECK(caller_offset(export_row, at_export));
        /* The warning is once-only, so the row has one hit, at an address just after the anchor. */
        CR_CHECK(unbound.rfind("1117\t1\t", 0) == 0);
        CR_CHECK(at_unbound > at_anchor);
        CR_CHECK(at_unbound - at_anchor < 512);
        CR_CHECK(at_unbound != at_export);
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

int main() {
    test_broadcast_1111();
    test_minions_1145();
    test_treasure_1146();
    test_tier_1147();
    test_roll_1164();
    test_assign_1165();
    test_label_113();
    test_input_handler_121();
    test_language_pack_130();
    test_no_ops();
    test_no_ops_without_bindings();
    test_room_activation_1117();
    test_room_activation_zero_results_1117();
    test_counter_wraps_1117();
    test_optional_label_unbound_113();
    test_counter_unbound_1117();
    test_counter_unbound_caller_1117();
    test_required_unbound_at_call();
    test_throwing_log_contained();
    test_throwing_game_routine_contained();
    test_counter_unbound_concurrent_1117();
    test_label_unbound_concurrent_113();

    std::fprintf(stderr, "\n%d/%d passed\n", cr_test::g_tests_run - cr_test::g_tests_failed, cr_test::g_tests_run);
    return cr_test::g_tests_failed == 0 ? 0 : 1;
}
