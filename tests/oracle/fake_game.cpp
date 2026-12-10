// SPDX-License-Identifier: LGPL-3.0-or-later
#include "fake_game.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <utility>

namespace oracle {

namespace {

int32_t g_debug_disabled = 0;
int32_t g_frame_advance_enabled = 0;
int32_t g_frame_advance_pending_steps = 0;
bool g_debug_disabled_by_mod = false;
bool g_reload_restart_active = false;
char g_command_line_a[] = "fakegame.exe -replay";
wchar_t g_command_line_w[] = L"fakegame.exe -replay";

constexpr intptr_t kBitReaderOverflow = 4;
constexpr intptr_t kStatIdTerminator = 511;

void *fake_mem_alloc(size_t size, size_t align) {
    if (align < sizeof(void *)) align = sizeof(void *);
    size_t rounded = (size + align - 1) / align * align;
    return std::aligned_alloc(align, rounded ? rounded : align);
}

void fake_mem_free(void *p) { std::free(p); }

// Reader layout: u32 value at +0, u32 overflow flag at +kBitReaderOverflow.
uint32_t fake_bit_reader_read(void *reader, uint32_t bits, uint64_t, uint64_t) {
    uint32_t v;
    std::memcpy(&v, reader, sizeof v);
    return bits >= 32 ? v : v & ((1u << bits) - 1u);
}

// Fonts: the core's builtin table holds 11 slots, each pointing at a FreeType-like face.
constexpr size_t kBuiltinFonts = 11;

struct FakeFtSize {
    int32_t ascender = 0;
    int32_t descender = 0;
    int32_t height = 0;
    int32_t max_advance = 0;
};

struct FakeFtFace {
    FakeFtSize *size = nullptr;
    FakeFtSize size_storage;
};

struct FakeFontSlot {
    FakeFtFace *face = nullptr;
    uint32_t size = 0;
};

struct FakeTextSystem {
    void *font_map = nullptr;
};

FakeFtFace g_faces[kBuiltinFonts];
FakeFontSlot g_font_slots[kBuiltinFonts];
void *g_builtin_font_table[kBuiltinFonts];
const char *g_builtin_font_paths[kBuiltinFonts];
FakeTextSystem g_text_system;

// Synthetic 26.6 metrics: ascender 4/5 em, descender 1/5 em, line 6/5 em, advance 1 em, a little wider per face.
int fake_ft_set_pixel_sizes(void *face, uint32_t width, uint32_t height) {
    auto *f = static_cast<FakeFtFace *>(face);
    const int32_t em = static_cast<int32_t>(height ? height : width) * 64;
    const int32_t index = static_cast<int32_t>(f - g_faces);
    f->size->ascender = em * 4 / 5;
    f->size->descender = -em / 5;
    f->size->height = em * 6 / 5;
    f->size->max_advance = em + index * 64;
    return 0;
}

void *fake_text_system() { return &g_text_system; }

// Strings: no language is ever returned by an export, so the fake game runs in language 0.
int fake_get_language() { return 0; }

const char *g_missing_text = "[fake missing text]";

// Level records: synthetic layout and acts (40 levels per act), not the game's table.
constexpr int32_t kFakeLevels = 256;
constexpr int32_t kFakeLevelsPerAct = 40;
constexpr intptr_t kActCount = 5;

struct FakeLevelRecord {
    int32_t id = 0;
    int32_t act = 0;
};

FakeLevelRecord g_levels[kFakeLevels];

void *fake_get_level_record(uint64_t, int32_t level_id) {
    if (level_id < 0 || level_id >= kFakeLevels) return nullptr;
    return &g_levels[level_id];
}

// Client session: the fake game is never inside a game.
struct FakeClientSession {
    void *active_game = nullptr;
};

FakeClientSession g_client_session;

bool fake_devlog(const char *) { return false; }

void fake_native_log_sink(int, const char *, int32_t, const char *, int32_t, const char *) {}

// Passthrough slots: the core forwards these to the game unchanged; the stand-in records what it was handed.
struct PassSlot {
    const char *name;
    int argc;
};

constexpr PassSlot kPassSlots[] = {
    {"game.slot.casc_file_lookup", 4}, {"game.slot.archive_open", 1}, {"game.slot.archive_lookup", 1},
    {"game.slot.archive_open_logged", 1}, {"game.slot.build_layout", 4}, {"game.slot.suppressed_118", 3},
    {"game.slot.suppressed_119", 3},     {"game.slot.save_136", 3},
};

Forwarded g_forwarded;
uint64_t g_slot_ret = 0;

uint64_t on_forward(size_t slot, uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
    if (g_forwarded.count++ == 0) {
        g_forwarded.slot = kPassSlots[slot].name;
        g_forwarded.argc = kPassSlots[slot].argc;
        g_forwarded.args = {a, b, c, d};
    }
    return g_slot_ret;
}

template <size_t I>
uint64_t pass_slot(uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
    return on_forward(I, a, b, c, d);
}

template <class F>
void (*as_fn(F *f))(void) {
    return reinterpret_cast<void (*)(void)>(f);
}

template <size_t... I>
void install_pass_slots(ol_cr_bindings_t *b, std::index_sequence<I...>) {
    (ol_cr_bindings_set_fn(b, kPassSlots[I].name, as_fn(&pass_slot<I>)), ...);
}

intptr_t offset(size_t off) { return static_cast<intptr_t>(off); }

void install_fonts(ol_cr_bindings_t *b) {
    for (size_t i = 0; i < kBuiltinFonts; ++i) {
        g_faces[i].size = &g_faces[i].size_storage;
        g_font_slots[i].face = &g_faces[i];
        g_builtin_font_table[i] = &g_font_slots[i];
        g_builtin_font_paths[i] = "fake/font.ttf";
    }
    ol_cr_bindings_set_var(b, "game.var.builtin_font_table", g_builtin_font_table);
    ol_cr_bindings_set_var(b, "game.var.builtin_font_paths", g_builtin_font_paths);
    ol_cr_bindings_set_field(b, "game.field.font_slot.face", offset(offsetof(FakeFontSlot, face)));
    ol_cr_bindings_set_field(b, "game.field.font_slot.size", offset(offsetof(FakeFontSlot, size)));
    ol_cr_bindings_set_field(b, "game.field.ft_face.size", offset(offsetof(FakeFtFace, size)));
    ol_cr_bindings_set_field(b, "game.field.ft_size.ascender", offset(offsetof(FakeFtSize, ascender)));
    ol_cr_bindings_set_field(b, "game.field.ft_size.descender", offset(offsetof(FakeFtSize, descender)));
    ol_cr_bindings_set_field(b, "game.field.ft_size.height", offset(offsetof(FakeFtSize, height)));
    ol_cr_bindings_set_field(b, "game.field.ft_size.max_advance", offset(offsetof(FakeFtSize, max_advance)));
    ol_cr_bindings_set_fn(b, "game.fn.ft_set_pixel_sizes", as_fn(&fake_ft_set_pixel_sizes));
    ol_cr_bindings_set_fn(b, "game.fn.text_system", as_fn(&fake_text_system));
    ol_cr_bindings_set_field(b, "game.field.text_system.font_map", offset(offsetof(FakeTextSystem, font_map)));
}

void install_levels(ol_cr_bindings_t *b) {
    for (int32_t id = 0; id < kFakeLevels; ++id) {
        g_levels[id].id = id;
        g_levels[id].act = id > 0 ? std::min<int32_t>((id - 1) / kFakeLevelsPerAct, kActCount - 1) : 0;
    }
    ol_cr_bindings_set_fn(b, "game.fn.get_level_record", as_fn(&fake_get_level_record));
    ol_cr_bindings_set_field(b, "game.field.level_record.act", offset(offsetof(FakeLevelRecord, act)));
    ol_cr_bindings_set_const(b, "game.const.act_count", kActCount);
}

} // namespace

void fake_game_begin_call(uint64_t slot_ret) {
    g_forwarded = Forwarded{};
    g_slot_ret = slot_ret;
}

const Forwarded &fake_game_forwarded() { return g_forwarded; }

void fake_game_install(ol_cr_bindings_t *b) {
    ol_cr_bindings_set_fn(b, "game.fn.mem_alloc", as_fn(&fake_mem_alloc));
    ol_cr_bindings_set_fn(b, "game.fn.mem_free", as_fn(&fake_mem_free));
    ol_cr_bindings_set_var(b, "game.var.debug_disabled", &g_debug_disabled);
    ol_cr_bindings_set_var(b, "game.var.frame_advance_enabled", &g_frame_advance_enabled);
    ol_cr_bindings_set_var(b, "game.var.frame_advance_pending_steps", &g_frame_advance_pending_steps);
    ol_cr_bindings_set_var(b, "core.var.debug_disabled_by_mod", &g_debug_disabled_by_mod);
    ol_cr_bindings_set_var(b, "core.var.reload_restart_active", &g_reload_restart_active);
    ol_cr_bindings_set_var(b, "game.var.launch_command_line_a", g_command_line_a);
    ol_cr_bindings_set_var(b, "game.var.launch_command_line_w", g_command_line_w);
    ol_cr_bindings_set_fn(b, "game.fn.bit_reader_read", as_fn(&fake_bit_reader_read));
    ol_cr_bindings_set_field(b, "game.field.bit_reader.overflow", kBitReaderOverflow);
    ol_cr_bindings_set_const(b, "game.const.player_stat_id_terminator", kStatIdTerminator);

    install_fonts(b);
    ol_cr_bindings_set_fn(b, "game.fn.get_language", as_fn(&fake_get_language));
    ol_cr_bindings_set_var(b, "game.var.missing_text", &g_missing_text);
    install_levels(b);
    ol_cr_bindings_set_var(b, "game.var.client_session", &g_client_session);
    ol_cr_bindings_set_field(b, "game.field.client_session_active_game",
                             offset(offsetof(FakeClientSession, active_game)));
    ol_cr_bindings_set_fn(b, "core.fn.devlog", as_fn(&fake_devlog));
    ol_cr_bindings_set_fn(b, "game.fn.native_log_sink", as_fn(&fake_native_log_sink));
    install_pass_slots(b, std::make_index_sequence<std::size(kPassSlots)>{});
}

} // namespace oracle
