// PRIVATE. By-name lookup over the loaded PV-BIND table (ol_host_services::resolveGameSymbol).

#include "game_symbols.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <iterator>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>

namespace olp::host {
namespace {

struct Entry {
    ol_cr_binding_kind_t kind;
    olp_source_t source;
    uint64_t number;
};

struct CompatFn {
    std::string_view name;
    const char* exportName;
};

constexpr std::string_view kHostCurrentServerGame = "host.fn.current_server_game";
constexpr std::string_view kCompatPrefix = "compat.";
constexpr std::string_view kAsyncKeyStateSymbol = "core.fn.get_async_key_state";
constexpr std::string_view kRefreshModSettingsSymbol = "core.fn.refresh_mod_settings";
constexpr std::string_view kActiveSaveDirSymbol = "core.fn.active_save_directory";
constexpr CompatFn kCompatFns[] = {
    {"compat.fn.get_namespaced_string_by_id", "GetNamespacedStringById"},
    {"compat.fn.resolve_namespaced_string_key", "ResolveNamespacedStringKey"},
    {"compat.fn.read_wide_unit_stat", "ReadWideUnitStat"},
    {"compat.fn.read_wide_max_durability", "ReadWideMaxDurability"},
    {"compat.fn.read_wide_unit_base_stat", "ReadWideUnitBaseStat"},
    {"compat.fn.set_wide_unit_stat", "SetWideUnitStat"},
    {"compat.fn.add_wide_unit_stat", "AddWideUnitStat"},
    {"compat.fn.read_wide_item_defense", "ReadWideItemDefense"},
    {"compat.fn.read_wide_max_weapon_damage", "ReadWideMaximumWeaponDamage"},
    {"compat.fn.read_wide_min_weapon_damage", "ReadWideMinimumWeaponDamage"},
    {"compat.fn.read_wide_skill_level", "ReadWideSkillLevel"},
    {"compat.fn.assign_and_send_wide_item_stat_update", "AssignAndSendWideItemStatUpdate"},
    {"compat.fn.set_plugin_string_sources", "olp_set_plugin_string_sources"},
    {"compat.fn.are_saves_idle", "olp_are_saves_idle"},
    {"compat.fn.execute_console_command", "ol_compat_execute_console_command"},
    {"compat.fn.set_dev_session_policy", "ol_compat_set_dev_session_policy"},
    {"core.fn.set_tcpip_host_port", "ol_compat_set_tcpip_host_port"},
    {"core.fn.tcpip_listener_state", "ol_compat_tcpip_listener_state"},
    {"core.fn.tcpip_join_attempts", "ol_compat_tcpip_join_attempts"},
};

std::shared_mutex g_mutex;
std::unordered_map<std::string, Entry> g_index;
uintptr_t g_base = 0;
uintptr_t g_compat[std::size(kCompatFns)] = {};
std::atomic<void*> g_currentServerGame{nullptr};

bool toKind(uint32_t sym, ol_cr_binding_kind_t& out) noexcept {
    switch (sym) {
    case OL_SYM_FN: out = OL_CR_BIND_FN; return true;
    case OL_SYM_FIELD: out = OL_CR_BIND_FIELD; return true;
    case OL_SYM_CONST: out = OL_CR_BIND_CONST; return true;
    case OL_SYM_VAR: out = OL_CR_BIND_VAR; return true;
    default: return false;
    }
}

}  // namespace

void bindGameSymbols(const olp_bindings_t* table, uintptr_t base) {
    std::unique_lock lock(g_mutex);
    g_index.clear();
    g_base = base;
    const size_t count = table ? olp_bindings_count(table) : 0;
    g_index.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        olp_binding_info_t b{};
        if (!olp_bindings_at(table, i, &b) || !b.name) continue;
        g_index.emplace(b.name, Entry{b.kind, b.source, b.number});
    }
}

const char* bindCompatSymbols(void* compatModule) noexcept {
    uintptr_t found[std::size(kCompatFns)] = {};
    for (size_t i = 0; i < std::size(kCompatFns); ++i) {
        found[i] = reinterpret_cast<uintptr_t>(GetProcAddress(static_cast<HMODULE>(compatModule), kCompatFns[i].exportName));
        if (!found[i]) return kCompatFns[i].exportName;
    }
    std::unique_lock lock(g_mutex);
    for (size_t i = 0; i < std::size(kCompatFns); ++i) g_compat[i] = found[i];
    return nullptr;
}

void unbindGameSymbols() noexcept {
    std::unique_lock lock(g_mutex);
    g_index.clear();
    g_base = 0;
    for (uintptr_t& address : g_compat) address = 0;
    g_currentServerGame.store(nullptr, std::memory_order_release);
}

void* OL_CALL currentServerGame() noexcept {
    return g_currentServerGame.load(std::memory_order_acquire);
}

void setCurrentServerGame(void* game) noexcept {
    g_currentServerGame.store(game, std::memory_order_release);
}

void clearCurrentServerGame(void* game) noexcept {
    if (!game) {
        g_currentServerGame.store(nullptr, std::memory_order_release);
        return;
    }
    void* expected = game;
    g_currentServerGame.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
}

uint32_t asyncKeyState(uint32_t vk) noexcept {
    return vk < 256 ? static_cast<uint16_t>(GetAsyncKeyState(static_cast<int>(vk))) & 0x8000u : 0u;
}

bool lookupGameSymbol(const char* name, ol_cr_binding_kind_t kind, uint64_t& out) noexcept {
    if (!name) return false;
    try {
        if (kind == OL_CR_BIND_FN && std::string_view(name) == kAsyncKeyStateSymbol) {
            out = reinterpret_cast<uintptr_t>(&asyncKeyState);
            return true;
        }
        if (kind == OL_CR_BIND_FN && std::string_view(name) == kRefreshModSettingsSymbol) {
            out = reinterpret_cast<uintptr_t>(&refreshModSettings);
            return true;
        }
        if (std::string_view(name) == kActiveSaveDirSymbol) {
            if (kind != OL_CR_BIND_FN) return false;
            out = reinterpret_cast<uintptr_t>(&activeSaveDirectory);
            return true;
        }
        std::shared_lock lock(g_mutex);
        if (std::string_view(name) == kHostCurrentServerGame) {
            if (kind != OL_CR_BIND_FN) return false;
            out = reinterpret_cast<uintptr_t>(&currentServerGame);
            return true;
        }
        for (size_t i = 0; kind == OL_CR_BIND_FN && i < std::size(kCompatFns); ++i) {
            if (kCompatFns[i].name != name || !g_compat[i]) continue;
            out = g_compat[i];
            return true;
        }
        if (std::string_view(name).starts_with(kCompatPrefix)) return false;
        const auto it = g_index.find(name);
        if (it == g_index.end() || it->second.kind != kind) return false;
        const Entry& e = it->second;
        const bool addressed = kind == OL_CR_BIND_FN || kind == OL_CR_BIND_VAR;
        if (e.source != (addressed ? OLP_SOURCE_RVA : OLP_SOURCE_VALUE)) return false;
        if (!addressed) {
            out = e.number;
            return true;
        }
        // A rebased image nulls every image-relative binding in the compat registry; the core sees the same.
        if (!g_base || olp_bindings_state() == OLP_STATE_BASE_MISMATCH) return false;
        out = static_cast<uint64_t>(g_base) + e.number;
        return true;
    } catch (...) {
        return false;
    }
}

int32_t OL_CALL resolveGameSymbol(const char* name, uint32_t kind, uint64_t* outValue, void*) noexcept {
    ol_cr_binding_kind_t k{};
    if (!name || !outValue || !toKind(kind, k)) return OL_SYM_BAD_ARGS;
    uint64_t v = 0;
    if (!lookupGameSymbol(name, k, v)) return OL_SYM_NOT_FOUND;
    *outValue = v;
    return OL_SYM_OK;
}

}  // namespace olp::host
