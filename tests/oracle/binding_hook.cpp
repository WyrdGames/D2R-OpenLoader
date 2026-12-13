// SPDX-License-Identifier: LGPL-3.0-or-later
#include "binding_hook.hpp"

#include "fake_game.hpp"

#include "openloader/compat/d2rcore_seam.h"

#include <array>
#include <csignal>
#include <cstring>
#include <string>
#include <sys/mman.h>
#include <unordered_map>
#include <utility>
#include <vector>

namespace oracle::hook {

namespace {

constexpr size_t kTraps = 1024;
constexpr size_t kVarSlots = 1024;
constexpr size_t kVarSlotSize = 64 * 1024;

Sink *g_sink = nullptr;
bool g_active = false;
uint8_t *g_vars = nullptr;
volatile sig_atomic_t g_armed = 0;
bool g_registering = false;
std::string g_registration_misses;

struct Names {
    std::unordered_map<std::string, size_t> index;
    std::vector<std::string> names;
    size_t get(const char *name) {
        auto [it, fresh] = index.try_emplace(name, names.size());
        if (fresh) names.emplace_back(name);
        return it->second;
    }
};

Names &fn_names() {
    static Names n;
    return n;
}

Names &var_names() {
    static Names n;
    return n;
}

uint64_t on_trap(size_t i) {
    if (i < fn_names().names.size()) note(fn_names().names[i].c_str());
    return 0;
}

template <size_t I>
uint64_t trap() {
    return on_trap(I);
}

template <size_t... I>
constexpr std::array<uint64_t (*)(), sizeof...(I)> make_traps(std::index_sequence<I...>) {
    return {&trap<I>...};
}

const auto kTrapTable = make_traps(std::make_index_sequence<kTraps>{});

bool starts_with(const char *s, const char *prefix) { return std::strncmp(s, prefix, std::strlen(prefix)) == 0; }

// Non-core.fn.* loader-host callbacks the core invokes unconditionally without null checks; optional callbacks stay null.
constexpr const char *kRequiredCoreFns[] = {
    "core.debug.mod_disabled_debug",
    "core.herald.forget_game",
    "core.reload.on_game_created",
    "core.reload.on_regions_releasing",
    "core.reload.room_flags",
    "core.reload.suppress_room_population",
};

bool required_core_fn(const char *name) {
    for (const char *req : kRequiredCoreFns)
        if (std::strcmp(name, req) == 0) return true;
    return false;
}

// Game bindings plus loader-host callbacks that must be trapped when unbound.
bool game_fn(const char *name) {
    return name && (starts_with(name, "game.fn.") || starts_with(name, "game.slot.") ||
                    starts_with(name, "core.fn.") || required_core_fn(name));
}

// Offsets and constants of the game's own layout; a miss reads back as 0, which looks like a real value.
bool game_value(const char *name) {
    return name && (starts_with(name, "game.field.") || starts_with(name, "game.const."));
}

// The loader-host variables the core looks up by name (and the two console flags it names core.var.*): the core's own
// declarations, taken from its sources. Only these get a guard slot when unbound. Any other core.* name looked up as a
// variable is not one the core declares, so it is a mistyped lookup, and it stays visible as the null it is.
constexpr const char *kCoreVars[] = {
    "core.combat",
    "core.config.audio_locale",
    "core.config.automatic_port_mapping",
    "core.config.floor_item_display_limit",
    "core.config.game_port",
    "core.config.text_locale",
    "core.console_visible",
    "core.flag.cheatsettings_dirty",
    "core.flag.extended_limits",
    "core.flag.host_override_active",
    "core.flag.reload_restart_active",
    "core.flag.startup_suppress",
    "core.host_override_string",
    "core.plugin_callbacks",
    "core.plugin_count",
    "core.plugin_host_value",
    "core.stored_state_a",
    "core.stored_state_b",
    "core.stored_state_flag",
    "core.tls.capture_buffer",
    "core.tls.capture_handle",
    "core.tls.capture_limit",
    "core.tls.capture_mode",
    "core.tls.capture_offset",
    "core.tls.capture_ok",
    "core.ui_combined_state",
    "core.var.debug_disabled_by_mod",
    "core.var.reload_restart_active",
};

bool declared_core_var(const char *name) {
    if (!name || !starts_with(name, "core.")) return false;
    for (const char *declared : kCoreVars)
        if (std::strcmp(name, declared) == 0) return true;
    // The five SRW tables: core.table.<0-4>.entries (their capacities are constants, not variables).
    return std::strlen(name) == std::strlen("core.table.0.entries") && starts_with(name, "core.table.") &&
           name[11] >= '0' && name[11] <= '4' && std::strcmp(name + 12, ".entries") == 0;
}

// A name looked up as a variable that the replay stands in for when unbound: game.var.*, and the loader-host variables the core
// declares (core.flag.*, core.config.*, core.plugin_host_value and the like). An unbound one is as absent as an unbound game.var.*:
// the core tests the pointer and falls back to a default, which would pass for the host's answer.
bool game_var(const char *name) { return name && (starts_with(name, "game.var.") || declared_core_var(name)); }

bool var_lookup(const char *name) { return game_var(name); }

void (*fn_stand_in(const char *name))(void) {
    size_t i = fn_names().get(name);
    note(name);
    return i < kTraps ? reinterpret_cast<void (*)(void)>(kTrapTable[i]) : nullptr;
}

void *var_stand_in(const char *name) {
    size_t i = var_names().get(name);
    note(name);
    return g_vars && i < kVarSlots ? g_vars + i * kVarSlotSize : nullptr;
}

} // namespace

bool install() {
    void *p = mmap(nullptr, kVarSlots * kVarSlotSize, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED) return false;
    g_vars = static_cast<uint8_t *>(p);
    g_armed = 0;
    return true;
}

void arm() {
    if (!g_vars || g_armed) return;
    // Zero every slot again, so a call reads the same nothing whatever an earlier call stored there, then fault on any access.
    madvise(g_vars, kVarSlots * kVarSlotSize, MADV_DONTNEED);
    mprotect(g_vars, kVarSlots * kVarSlotSize, PROT_NONE);
    g_armed = 1;
}

bool unguard(uint64_t addr) {
    uint64_t base = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(g_vars));
    if (!g_vars || addr < base || addr >= base + kVarSlots * kVarSlotSize) return false;
    const uint64_t slot = base + (addr - base) / kVarSlotSize * kVarSlotSize;
    if (mprotect(reinterpret_cast<void *>(static_cast<uintptr_t>(slot)), kVarSlotSize, PROT_READ | PROT_WRITE) != 0)
        return false;
    g_armed = 0;
    return true;
}

void set_sink(Sink *sink) { g_sink = sink; }

bool active() { return g_active; }

const char *var_for_address(uint64_t addr) {
    uint64_t base = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(g_vars));
    if (!g_vars || addr < base || addr >= base + kVarSlots * kVarSlotSize) return nullptr;
    size_t i = static_cast<size_t>((addr - base) / kVarSlotSize);
    return i < var_names().names.size() ? var_names().names[i].c_str() : nullptr;
}

void begin_registration() {
    g_registering = true;
    g_registration_misses.clear();
}

std::string end_registration() {
    g_registering = false;
    return std::exchange(g_registration_misses, std::string());
}

void note_value_miss(const char *name) {
    note(name);
    if (!g_registering) return;
    if ((", " + g_registration_misses + ", ").find(", " + std::string(name) + ", ") != std::string::npos) return;
    if (!g_registration_misses.empty()) g_registration_misses += ", ";
    g_registration_misses += name;
}

void note(const char *name) {
    Sink *s = g_sink;
    if (!s || !s->in_call || !name) return;
    const size_t n = std::strlen(name);
    const size_t cap = sizeof s->names;
    size_t len = s->len;
    for (size_t at = 0; at < len;) {
        size_t end = at;
        while (end < len && s->names[end] != ',') ++end;
        if (end - at == n && std::memcmp(s->names + at, name, n) == 0) return;
        at = end + 2;
    }
    size_t need = (len ? 2 : 0) + n;
    if (len + need >= cap) return;
    if (len) {
        s->names[len++] = ',';
        s->names[len++] = ' ';
    }
    std::memcpy(s->names + len, name, n);
    s->len = static_cast<uint32_t>(len + n);
}

} // namespace oracle::hook

using oracle::hook::fn_stand_in;
using oracle::hook::game_fn;
using oracle::hook::game_value;
using oracle::hook::game_var;
using oracle::hook::var_lookup;
using oracle::hook::var_stand_in;

extern "C" {

void *__real_ol_cr_bindings_get_fn(const ol_cr_bindings_t *b, const char *name);
void *__real_ol_cr_bindings_get_var(const ol_cr_bindings_t *b, const char *name);
bool __real_ol_cr_bindings_get(const ol_cr_bindings_t *b, const char *name, ol_cr_binding_kind_t *out_kind,
                               ol_cr_binding_value_t *out_value);
bool __real_ol_cr_bindings_is_bound(const ol_cr_bindings_t *b, const char *name, ol_cr_binding_kind_t kind);
intptr_t __real_ol_cr_bindings_get_field(const ol_cr_bindings_t *b, const char *name);
intptr_t __real_ol_cr_bindings_get_const(const ol_cr_bindings_t *b, const char *name);

// Unbound game functions and slots become per-name traps that record the miss and return 0.
void *__wrap_ol_cr_bindings_get_fn(const ol_cr_bindings_t *b, const char *name) {
    oracle::hook::g_active = true;
    void *p = __real_ol_cr_bindings_get_fn(b, name);
    if (p || !game_fn(name)) return p;
    return reinterpret_cast<void *>(fn_stand_in(name));
}

// Unbound game variables become per-name guard slots; a read through one faults and names the binding.
void *__wrap_ol_cr_bindings_get_var(const ol_cr_bindings_t *b, const char *name) {
    oracle::hook::g_active = true;
    void *p = __real_ol_cr_bindings_get_var(b, name);
    if (p) oracle::fake_game_note_lookup(name);
    if (p || !var_lookup(name)) return p;
    return var_stand_in(name);
}

// An unbound game.field.* or game.const.* is recorded as a miss; the 0 it returns is no answer from the game.
intptr_t __wrap_ol_cr_bindings_get_field(const ol_cr_bindings_t *b, const char *name) {
    oracle::hook::g_active = true;
    ol_cr_binding_kind_t kind;
    ol_cr_binding_value_t value{};
    if (__real_ol_cr_bindings_get(b, name, &kind, &value) && kind == OL_CR_BIND_FIELD) return value.field;
    if (game_value(name)) oracle::hook::note_value_miss(name);
    return __real_ol_cr_bindings_get_field(b, name);
}

intptr_t __wrap_ol_cr_bindings_get_const(const ol_cr_bindings_t *b, const char *name) {
    oracle::hook::g_active = true;
    ol_cr_binding_kind_t kind;
    ol_cr_binding_value_t value{};
    if (__real_ol_cr_bindings_get(b, name, &kind, &value) && kind == OL_CR_BIND_CONST) return value.constant;
    if (game_value(name)) oracle::hook::note_value_miss(name);
    return __real_ol_cr_bindings_get_const(b, name);
}

bool __wrap_ol_cr_bindings_get(const ol_cr_bindings_t *b, const char *name, ol_cr_binding_kind_t *out_kind,
                               ol_cr_binding_value_t *out_value) {
    oracle::hook::g_active = true;
    bool found = __real_ol_cr_bindings_get(b, name, out_kind, out_value);
    if (found) oracle::fake_game_note_lookup(name);
    if (found ||!(game_fn(name) || game_var(name))) return found;
    ol_cr_binding_value_t v{};
    ol_cr_binding_kind_t k;
    if (game_fn(name)) {
        k = OL_CR_BIND_FN;
        v.fn = fn_stand_in(name);
    } else {
        k = OL_CR_BIND_VAR;
        v.var = var_stand_in(name);
    }
    if (out_kind) *out_kind = k;
    if (out_value) *out_value = v;
    return true;
}

// Records call-time absence checks (e.g. require_bound) so early-exit bailouts report needs_game instead of differ.
bool __wrap_ol_cr_bindings_is_bound(const ol_cr_bindings_t *b, const char *name, ol_cr_binding_kind_t kind) {
    oracle::hook::g_active = true;
    if (__real_ol_cr_bindings_is_bound(b, name, kind)) {
        if (kind == OL_CR_BIND_VAR) oracle::fake_game_note_lookup(name);
        return true;
    }
    if ((kind == OL_CR_BIND_FN && game_fn(name)) || (kind == OL_CR_BIND_VAR && var_lookup(name)) ||
        ((kind == OL_CR_BIND_FIELD || kind == OL_CR_BIND_CONST) && game_value(name)))
        oracle::hook::note(name);
    return false;
}

}
