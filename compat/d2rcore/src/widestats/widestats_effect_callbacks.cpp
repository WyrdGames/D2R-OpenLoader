/*
 * widestats_effect_callbacks.cpp — §2.6: the effect-callback table.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "widestats_internal.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <utility>

namespace ws {
namespace {

constexpr int32_t kLastIndex = 0x28;

// Indices whose wide behaviour is not reconstructed yet; each fails closed.
constexpr bool is_wide_index(int32_t i) {
    return (i >= 6 && i <= 21) || i == 28 || i == 30 || i == 31;
}

void log_once(std::atomic<bool>& logged, const char* line) {
    if (!logged.exchange(true) && g_ws.logError) g_ws.logError(line);
}

// The game's table stores 32-bit owner parameters, so a wide value cannot reach it.
template <int32_t N>
int32_t forward_to_game(void* game, int32_t event, void* unit, void* target, void* hit,
                        uint64_t ownerParam, int32_t a, int32_t b, ParamBlock* params) {
    if ((ownerParam >> 32) != 0) return 0;
    using GameEntry = int32_t (*)(void*, int32_t, void*, void*, void*, int32_t, int32_t, int32_t,
                                  ParamBlock*);
    void* const* table = g_ws.var_GameEffectTable;
    if (!table) {
        static std::atomic<bool> logged{false};
        log_once(logged, "Wide stats: game.var.EffectCallbackTable is not bound. Forwarded effect callbacks do nothing and return 0.");
        return 0;
    }
    auto entry = reinterpret_cast<GameEntry>(table[N]);
    if (!entry) return 0;
    return entry(game, event, unit, target, hit, static_cast<int32_t>(ownerParam), a, b, params);
}

template <int32_t N>
int32_t fail_closed(void*, int32_t, void*, void*, void*, uint64_t, int32_t, int32_t, ParamBlock*) {
    static std::atomic<bool> logged{false};
    char line[160];
    std::snprintf(line, sizeof(line),
                  "Wide stats: effect callback %d has no wide implementation yet. "
                  "Calls to it do nothing and return 0.", static_cast<int>(N));
    log_once(logged, line);
    return 0;
}

template <int32_t N>
constexpr EffectCallbackFn entry_for() {
    if constexpr (N == 0) return nullptr;
    else if constexpr (is_wide_index(N)) return &fail_closed<N>;
    else return &forward_to_game<N>;
}

template <std::size_t... I>
constexpr std::array<EffectCallbackFn, sizeof...(I)> make_table(std::index_sequence<I...>) {
    return {{entry_for<static_cast<int32_t>(I)>()...}};
}

constexpr auto kTable = make_table(std::make_index_sequence<kLastIndex + 1>{});

} // namespace

EffectCallbackFn effect_callback(int32_t index) {
    if (static_cast<uint32_t>(index) > static_cast<uint32_t>(kLastIndex)) return nullptr;
    return kTable[static_cast<std::size_t>(index)];
}

} // namespace ws
