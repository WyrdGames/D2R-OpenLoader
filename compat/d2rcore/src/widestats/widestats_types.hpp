/*
 * widestats_types.hpp — D2RLoader-owned types for the wide stat system.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#ifndef OPENLOADER_WIDESTATS_TYPES_HPP
#define OPENLOADER_WIDESTATS_TYPES_HPP

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>

namespace ws {

struct WideEntry {
    uint64_t key;
    int32_t  value;
    int32_t  reserved;
};

static_assert(sizeof(WideEntry) == 16);

inline uint32_t stat_of(uint64_t k) { return static_cast<uint32_t>(k >> 32); }
inline uint32_t layer_of(uint64_t k) { return static_cast<uint32_t>(k); }
inline uint64_t make_key(uint32_t s, uint32_t l) {
    return (static_cast<uint64_t>(s) << 32) | l;
}

/* A string key passed to the game's localized-string lookup. */
struct NameView {
    const char* data;
    uint64_t    size;
};

struct WideVec {
    WideEntry* data;
    int32_t    count;
    int32_t    capacity;

    int32_t find(uint64_t key) const {
        int32_t lo = 0, hi = count;
        while (lo < hi) {
            int32_t mid = lo + (hi - lo) / 2;
            if (data[mid].key < key) lo = mid + 1;
            else hi = mid;
        }
        return lo;
    }

    WideEntry* lookup(uint64_t key) {
        int32_t i = find(key);
        if (i < count && data[i].key == key) return &data[i];
        return nullptr;
    }

    const WideEntry* lookup(uint64_t key) const {
        int32_t i = find(key);
        if (i < count && data[i].key == key) return &data[i];
        return nullptr;
    }

    void grow() {
        int32_t nc = capacity < 4 ? 8 : capacity * 2;
        auto* nd = static_cast<WideEntry*>(std::realloc(data,
            static_cast<size_t>(nc) * sizeof(WideEntry)));
        if (!nd) throw std::bad_alloc();
        data = nd;
        capacity = nc;
    }

    WideEntry& insert_at(int32_t pos) {
        if (count >= capacity) grow();
        if (pos < count)
            std::memmove(&data[pos + 1], &data[pos],
                static_cast<size_t>(count - pos) * sizeof(WideEntry));
        ++count;
        data[pos] = {};
        return data[pos];
    }

    void remove_at(int32_t pos) {
        if (pos < count - 1)
            std::memmove(&data[pos], &data[pos + 1],
                static_cast<size_t>(count - 1 - pos) * sizeof(WideEntry));
        --count;
    }

    void clear() { count = 0; }
    void free_mem() { std::free(data); data = nullptr; count = 0; capacity = 0; }
};

struct KeySet {
    uint64_t* keys;
    int32_t   count;
    int32_t   capacity;

    int32_t find(uint64_t key) const {
        int32_t lo = 0, hi = count;
        while (lo < hi) {
            int32_t mid = lo + (hi - lo) / 2;
            if (keys[mid] < key) lo = mid + 1;
            else hi = mid;
        }
        return lo;
    }

    void insert(uint64_t key) {
        int32_t pos = find(key);
        if (pos < count && keys[pos] == key) return;
        if (count >= capacity) {
            int32_t nc = capacity < 4 ? 8 : capacity * 2;
            auto* nk = static_cast<uint64_t*>(std::realloc(keys,
                static_cast<size_t>(nc) * sizeof(uint64_t)));
            if (!nk) throw std::bad_alloc();
            keys = nk;
            capacity = nc;
        }
        if (pos < count)
            std::memmove(&keys[pos + 1], &keys[pos],
                static_cast<size_t>(count - pos) * sizeof(uint64_t));
        keys[pos] = key;
        ++count;
    }

    bool contains(uint64_t key) const {
        int32_t pos = find(key);
        return pos < count && keys[pos] == key;
    }

    void clear() { count = 0; }
    void free_mem() { std::free(keys); keys = nullptr; count = 0; capacity = 0; }
};

struct PoisonBucket {
    int32_t  sourceUnitId;
    WideVec  entries;
};

struct PoisonSources {
    PoisonBucket* buckets;
    int32_t       count;
    int32_t       capacity;

    PoisonBucket* find_bucket(int32_t srcId) {
        for (int32_t i = 0; i < count; ++i)
            if (buckets[i].sourceUnitId == srcId) return &buckets[i];
        return nullptr;
    }

    PoisonBucket& ensure_bucket(int32_t srcId) {
        if (auto* b = find_bucket(srcId)) return *b;
        if (count >= capacity) {
            int32_t nc = capacity < 4 ? 8 : capacity * 2;
            auto* nb = static_cast<PoisonBucket*>(std::realloc(buckets,
                static_cast<size_t>(nc) * sizeof(PoisonBucket)));
            if (!nb) throw std::bad_alloc();
            buckets = nb;
            capacity = nc;
        }
        auto& b = buckets[count++];
        b = {};
        b.sourceUnitId = srcId;
        return b;
    }
};

struct Price3 {
    int32_t a, b, c;
};

/* §2.6 serialised stat snapshot (D2RLoader format, §7.4). The buffer is
 * allocated with malloc and owned by the holder of the Snapshot. */
struct Snapshot {
    uint8_t* data;
    int32_t  size;
    int32_t  reserved;
};

struct ParamBlock {
    int32_t first;
    int32_t third;
};

inline constexpr ParamBlock default_param_block() { return {6, -1}; }

struct EffectRecord {
    uint8_t  type;
    uint8_t  state;
    int32_t  kind;
    uint64_t ownerKey;
    uint64_t ownerParam;
    int32_t  a;
    int32_t  b;
    ParamBlock paramBlock;
    void*    callback;
    EffectRecord* prev;
    EffectRecord* next;
};

static constexpr uint8_t EFFECT_DISPATCHING    = 1;
static constexpr uint8_t EFFECT_PENDING_DELETE  = 2;

} // namespace ws

#endif
