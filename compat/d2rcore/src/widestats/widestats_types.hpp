/*
 * widestats_types.hpp — D2RLoader-owned types for the wide stat system.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#ifndef OPENLOADER_WIDESTATS_TYPES_HPP
#define OPENLOADER_WIDESTATS_TYPES_HPP

#include <cstddef>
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

/* ── Game allocator ──────────────────────────────────────────────────────
 * The wide arrays live inside the game's stat lists, and the game frees them
 * with its own allocator. Every allocation and free therefore goes through
 * the game's allocator object: its first slot holds a table whose entry 1
 * allocates (bytes, alignment) and whose entry 4 frees. Registration
 * installs the function that returns that object. */
using AllocatorSource = void* (*)();
inline AllocatorSource& allocator_source() {
    static AllocatorSource source = nullptr;
    return source;
}

inline constexpr size_t kGameAllocAlign = 16;

/* Without an installed source (unit tests, or a build where the binding
 * is missing and every list write is refused) the C heap stands in. The
 * source is installed once at registration, so a block is always freed by
 * the allocator that made it. */
inline void* game_alloc(size_t bytes) {
    AllocatorSource source = allocator_source();
    void* p = nullptr;
    if (source) {
        void* self = source();
        if (!self) throw std::bad_alloc();
        void** table = *static_cast<void***>(self);
        auto alloc = reinterpret_cast<void* (*)(void*, size_t, size_t)>(table[1]);
        p = alloc(self, bytes, kGameAllocAlign);
    } else {
        p = std::malloc(bytes);
    }
    if (!p) throw std::bad_alloc();
    return p;
}

inline void game_free(void* p) {
    if (!p) return;
    AllocatorSource source = allocator_source();
    if (!source) {
        std::free(p);
        return;
    }
    void* self = source();
    if (!self) return;
    void** table = *static_cast<void***>(self);
    auto release = reinterpret_cast<void (*)(void*, void*)>(table[4]);
    release(self, p);
}

/* ── Growable arrays ─────────────────────────────────────────────────────
 * Layout {data, count, capacity}, 24 bytes. A negative capacity marks
 * storage the array does not own (an inline buffer inside the record);
 * the low 63 bits are its size. Such storage is never freed: the first
 * growth past it moves the elements to an owned block. Growth is 1.5x,
 * and never less than one more element. */
inline constexpr int64_t kCapacityNotOwned = INT64_MIN;

inline int64_t capacity_size(int64_t capacity) { return capacity & INT64_MAX; }
inline bool capacity_owned(int64_t capacity) { return capacity >= 0; }

/* The most elements of T one block can hold: both the element count and
 * the byte size must stay representable. */
template <typename T>
inline constexpr int64_t max_elements() {
    constexpr uint64_t by_bytes = SIZE_MAX / sizeof(T);
    return by_bytes < static_cast<uint64_t>(INT64_MAX)
        ? static_cast<int64_t>(by_bytes) : INT64_MAX;
}

/* 1.5x growth that saturates at `limit` instead of overflowing. A request
 * for more than `limit` elements cannot be met and throws. `minStep` is the
 * least growth when half the size rounds down to nothing. */
inline int64_t grown_capacity(int64_t capacity, int64_t needed, int64_t limit,
                              int64_t minStep = 0) {
    if (needed > limit) throw std::bad_alloc();
    int64_t size = capacity_size(capacity);
    int64_t half = size / 2;
    if (half < minStep) half = minStep;
    int64_t next = size > limit - half ? limit : size + half;
    return needed > next ? needed : next;
}

template <typename T>
inline void grow_storage(T*& data, int64_t count, int64_t& capacity) {
    if (count < 0 || count >= max_elements<T>()) throw std::bad_alloc();
    int64_t nc = grown_capacity(capacity, count + 1, max_elements<T>());
    auto* nd = static_cast<T*>(game_alloc(static_cast<size_t>(nc) * sizeof(T)));
    if (count > 0) std::memcpy(nd, data, static_cast<size_t>(count) * sizeof(T));
    if (data && capacity_owned(capacity)) game_free(data);
    data = nd;
    capacity = nc;
}

template <typename T>
inline void release_storage(T*& data, int64_t& count, int64_t& capacity) {
    if (capacity_owned(capacity)) {
        game_free(data);
        data = nullptr;
        capacity = 0;
    }
    count = 0;
}

struct WideVec {
    WideEntry* data;
    int64_t    count;
    int64_t    capacity;

    int64_t find(uint64_t k) const {
        int64_t lo = 0, hi = count;
        while (lo < hi) {
            int64_t mid = lo + (hi - lo) / 2;
            if (data[mid].key < k) lo = mid + 1;
            else hi = mid;
        }
        return lo;
    }

    WideEntry* lookup(uint64_t k) {
        int64_t i = find(k);
        if (i < count && data[i].key == k) return &data[i];
        return nullptr;
    }

    const WideEntry* lookup(uint64_t k) const {
        int64_t i = find(k);
        if (i < count && data[i].key == k) return &data[i];
        return nullptr;
    }

    void grow() { grow_storage(data, count, capacity); }

    WideEntry& insert_at(int64_t pos) {
        if (count >= capacity_size(capacity)) grow();
        if (pos < count)
            std::memmove(&data[pos + 1], &data[pos],
                static_cast<size_t>(count - pos) * sizeof(WideEntry));
        ++count;
        data[pos] = {};
        return data[pos];
    }

    void remove_at(int64_t pos) {
        if (pos < count - 1)
            std::memmove(&data[pos], &data[pos + 1],
                static_cast<size_t>(count - 1 - pos) * sizeof(WideEntry));
        --count;
    }

    void clear() { count = 0; }
    void free_mem() { release_storage(data, count, capacity); }
};

static_assert(sizeof(WideVec) == 24);
static_assert(offsetof(WideVec, count) == 8);
static_assert(offsetof(WideVec, capacity) == 16);

struct KeySet {
    uint64_t* keys;
    int64_t   count;
    int64_t   capacity;

    int64_t find(uint64_t k) const {
        int64_t lo = 0, hi = count;
        while (lo < hi) {
            int64_t mid = lo + (hi - lo) / 2;
            if (keys[mid] < k) lo = mid + 1;
            else hi = mid;
        }
        return lo;
    }

    void insert(uint64_t k) {
        int64_t pos = find(k);
        if (pos < count && keys[pos] == k) return;
        if (count >= capacity_size(capacity)) grow_storage(keys, count, capacity);
        if (pos < count)
            std::memmove(&keys[pos + 1], &keys[pos],
                static_cast<size_t>(count - pos) * sizeof(uint64_t));
        keys[pos] = k;
        ++count;
    }

    bool contains(uint64_t k) const {
        int64_t pos = find(k);
        return pos < count && keys[pos] == k;
    }

    void clear() { count = 0; }
    void free_mem() { release_storage(keys, count, capacity); }
};

static_assert(sizeof(KeySet) == 24);

/* One poisoning source: its unit id and its entries, which start in an
 * inline buffer of eight. 160 bytes. */
inline constexpr int64_t kPoisonInline = 8;

struct PoisonBucket {
    int32_t   sourceUnitId;
    int32_t   reserved;
    WideVec   entries;
    WideEntry inlineEntries[kPoisonInline];

    void init(int32_t srcId) {
        sourceUnitId = srcId;
        reserved = 0;
        entries.data = inlineEntries;
        entries.count = 0;
        entries.capacity = kCapacityNotOwned | kPoisonInline;
    }

    /* Takes over `from`, which is left empty. An owned block moves by
     * pointer; inline entries are copied into this record's own buffer. */
    void take(PoisonBucket& from) {
        sourceUnitId = from.sourceUnitId;
        reserved = 0;
        if (capacity_owned(from.entries.capacity)) {
            entries = from.entries;
        } else {
            entries.data = inlineEntries;
            entries.count = from.entries.count;
            entries.capacity = kCapacityNotOwned | kPoisonInline;
            if (from.entries.count > 0)
                std::memcpy(inlineEntries, from.entries.data,
                    static_cast<size_t>(from.entries.count) * sizeof(WideEntry));
        }
        from.entries = {};
    }
};

static_assert(sizeof(PoisonBucket) == 0xa0);
static_assert(offsetof(PoisonBucket, entries) == 8);
static_assert(offsetof(PoisonBucket, inlineEntries) == 0x20);

struct PoisonSources {
    PoisonBucket* buckets;
    int64_t       count;
    int64_t       capacity;

    PoisonBucket* find_bucket(int32_t srcId) {
        for (int64_t i = 0; i < count; ++i)
            if (buckets[i].sourceUnitId == srcId) return &buckets[i];
        return nullptr;
    }

    PoisonBucket& ensure_bucket(int32_t srcId) {
        if (auto* b = find_bucket(srcId)) return *b;
        if (count >= capacity_size(capacity)) {
            if (count < 0 || count >= max_elements<PoisonBucket>()) throw std::bad_alloc();
            /* Grows by half, and by at least one. */
            int64_t nc = grown_capacity(capacity, count + 1,
                                        max_elements<PoisonBucket>(), 1);
            auto* nb = static_cast<PoisonBucket*>(
                game_alloc(static_cast<size_t>(nc) * sizeof(PoisonBucket)));
            for (int64_t i = 0; i < count; ++i) nb[i].take(buckets[i]);
            if (buckets && capacity_owned(capacity)) game_free(buckets);
            buckets = nb;
            capacity = nc;
        }
        auto& b = buckets[count++];
        b.init(srcId);
        return b;
    }

    /* Empties the set but keeps the bucket block for reuse. */
    void clear() {
        for (int64_t i = 0; i < count; ++i) buckets[i].entries.free_mem();
        count = 0;
    }

    void free_mem() {
        for (int64_t i = 0; i < count; ++i) buckets[i].entries.free_mem();
        release_storage(buckets, count, capacity);
    }
};

static_assert(sizeof(PoisonSources) == 24);

struct Price3 {
    int32_t a, b, c;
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
