// SPDX-License-Identifier: LGPL-3.0-or-later
#include "fake_game.hpp"

#include <cstdint>
#include <cstdlib>
#include <cstring>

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

template <class F>
void (*as_fn(F *f))(void) {
    return reinterpret_cast<void (*)(void)>(f);
}

} // namespace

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
}

} // namespace oracle
