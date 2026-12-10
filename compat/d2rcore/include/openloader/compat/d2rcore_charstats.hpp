/*
 * d2rcore_charstats.hpp — The CharStats columns the game's own rows do not carry, kept per data set.
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */
#ifndef OPENLOADER_COMPAT_D2RCORE_CHARSTATS_HPP
#define OPENLOADER_COMPAT_D2RCORE_CHARSTATS_HPP

#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

namespace ol::cr::charstats {

// TwoHandedOffHandRestrictItemType as its four-character code, and TwoHandedDamageAsOneHanded.
struct TwoHanded {
    uint32_t restrict_item_type_code = 0;
    uint8_t  damage_as_one_handed = 0;
};

struct Store {
    std::mutex mutex;
    std::map<uint32_t, std::vector<TwoHanded>> rows;
};

inline Store& store() {
    static Store s;
    return s;
}

// Replaces the rows of one data set; an empty list removes them.
inline void publish(uint32_t data_set, std::vector<TwoHanded> rows) {
    std::lock_guard<std::mutex> lock(store().mutex);
    if (rows.empty()) store().rows.erase(data_set);
    else store().rows[data_set] = std::move(rows);
}

inline std::optional<TwoHanded> find(uint32_t data_set, uint32_t class_id) {
    std::lock_guard<std::mutex> lock(store().mutex);
    auto it = store().rows.find(data_set);
    if (it == store().rows.end() || class_id >= it->second.size()) return std::nullopt;
    return it->second[class_id];
}

} // namespace ol::cr::charstats

#endif
