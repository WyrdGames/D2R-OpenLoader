/*
 * ws_fake_game.hpp — Synthetic game objects and bindings shared by the widestats tests.
 *
 * Every offset, width and flag bit here is a synthetic test value supplied
 * through the seam; none is a game value.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#ifndef OPENLOADER_WIDESTATS_TESTS_WS_FAKE_GAME_HPP
#define OPENLOADER_WIDESTATS_TESTS_WS_FAKE_GAME_HPP

#include "widestats_internal.hpp"
#include "widestats_types.hpp"
#include "openloader/compat/d2rcore_bindings.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <vector>

namespace wsfake {

/* ── Synthetic stat-list flag bits ── */
inline constexpr uint32_t kExt          = 0x0001;
inline constexpr uint32_t kTracked      = 0x0002;
inline constexpr uint32_t kTrackedMark  = 0x0004;
inline constexpr uint32_t kDisabled     = 0x0008;
inline constexpr uint32_t kTimed        = 0x0010;
inline constexpr uint32_t kCbExpire     = 0x0020;
inline constexpr uint32_t kInactive     = 0x0040;
inline constexpr uint32_t kRecompute    = 0x0080;
inline constexpr uint32_t kSkipDmg      = kInactive;
inline constexpr uint32_t kDeathKeep    = 0x0E00;
inline constexpr uint32_t kChargeHolder = 0x1000;
inline constexpr uint32_t kMonSection   = 0x2000;
inline constexpr uint32_t kHasDamage    = 0x4000;
inline constexpr uint32_t kParentHasDamage = 0x8000;

inline constexpr int32_t kPlayer = 0, kMonster = 1, kObject = 2, kMissile = 3, kItem = 4;

/* ── Synthetic ItemStatCost row flag bits ── */
inline constexpr uint32_t kIscFlagSigned       = 1u << 1;
inline constexpr uint32_t kIscFlagDamagerelated = 1u << 12;
inline constexpr uint32_t kIscFlagFMin         = 1u << 13;
inline constexpr uint32_t kIscFlagFCallback    = 1u << 14;
inline constexpr uint32_t kIscFlagQueueChanged = 1u << 15;
inline constexpr uint32_t kIscFlagSendOther    = 1u << 16;
inline constexpr uint32_t kIscFlagClientRefresh = 1u << 17;

inline constexpr uint16_t kNoStat = 0xffff;

struct FakeOpInput {
    uint16_t opBase;
    uint16_t stat;
    uint8_t  op;
    uint8_t  param;
};

inline constexpr int32_t kFakeDependentsMax = 64;
inline constexpr int32_t kFakeOpInputsMax = 16;

struct FakeISCRow {
    int32_t  oldSigned;  // unbound; holds garbage so only the flags bit can decide
    uint32_t flags;
    uint8_t  valShift;
    int32_t  minAccr;
    uint8_t  keepZero;
    uint8_t  hasOpSource;
    uint8_t  hasOpInputs;
    uint8_t  recomputeOnChange;
    uint8_t  op;
    uint16_t opStat[3];
    uint16_t dependents[kFakeDependentsMax];
    FakeOpInput opInputs[kFakeOpInputsMax];
    int32_t  priceMultiply;
    int32_t  priceAdd;
    uint8_t  priceMode;
    int16_t  itemEvent;
    uint8_t  saveBits;
    int32_t  saveAdd;
    int32_t  saveParamBits;
    uint8_t  sendBits;
    uint8_t  sendParamBits;
    uint8_t  afterSendWidths;  // unbound; set by tests to catch a read wider than one byte
};

struct FakeCharStatsRow {
    uint8_t lifePerVit;
    uint8_t staminaPerVit;
    uint8_t manaPerMagic;
};

struct FakeStatList {
    uint32_t flags = 0;
    uint32_t ownerType = 0;
    void*    ownerUnit = nullptr;
    void*    unit = nullptr;
    void*    parent = nullptr;
    void*    firstMod = nullptr;
    void*    secondModHead = nullptr;
    void*    next = nullptr;
    void*    prev = nullptr;
    int32_t  stateId = 0;
    float    remainingTime = 0.0f;
    void*    expireCb = nullptr;
    void*    removeCb = nullptr;
    void*    statChangeCb = nullptr;
    void*    statChangeCbCtx = nullptr;
    ws::WideVec  baseStats{};
    ws::WideVec  fullStats{};
    ws::KeySet   changedKeys{};
    ws::PoisonSources poisonSources{};
    void*    skill = nullptr;
    int32_t  level = 0;
    uint32_t stateBits[32] = {};

    FakeStatList() = default;
    FakeStatList(uint32_t f, uint32_t ot, void* ou) : flags(f), ownerType(ot), ownerUnit(ou) {}
    FakeStatList(const FakeStatList&) = delete;
    FakeStatList& operator=(const FakeStatList&) = delete;
    ~FakeStatList() {
        baseStats.free_mem();
        fullStats.free_mem();
        changedKeys.free_mem();
        poisonSources.free_mem();
    }
};

struct FakeUnit {
    int32_t  type;
    int32_t  classId;
    uint32_t id;
    void*    statList;
    uint8_t  dataCtx;
    void*    inventory;
    void*    itemData;
    uint32_t flags = 0;
    uint64_t seed = 0;
    uint32_t flags2 = 0;
    int32_t  castId = 0;
    ws::EffectRecord* effects = nullptr;
    void*    act = nullptr;
};

// Fake game allocator: slot 1 of the object's table allocates (bytes, alignment), slot 4 frees; counters show the wide arrays use it.
struct FakeAllocator;
struct FakeAllocTable {
    void* slot0;
    void* (*alloc)(FakeAllocator*, size_t, size_t);
    void* slot2;
    void* slot3;
    void  (*release)(FakeAllocator*, void*);
};

struct FakeAllocator {
    const FakeAllocTable* table;
    int64_t allocs;
    int64_t frees;
    size_t  lastBytes;
    size_t  lastAlign;
};

extern FakeAllocator g_alloc;
extern bool g_alloc_fails;
void release_live_blocks();

// State the engine stubs read; reset() restores the defaults.
extern FakeISCRow g_isc_rows[512];
extern std::map<int32_t, FakeCharStatsRow> g_char_stats;

struct TimeStubs {
    int32_t timeOfDay;   // TimeOfDay's return
    int32_t timeOut;     // TimeOfDay's *outTime
    int32_t statValue;   // TimeBasedStatValue's return
    int32_t minOut;      // TimeBasedStatValue's *outMin
    int32_t maxOut;      // TimeBasedStatValue's *outMax
    int32_t todCalls;
    int32_t valueCalls;
    void*   lastAct;
    uint32_t lastPacked;
    int32_t lastDay;
    int32_t lastTime;
};
extern TimeStubs g_time;

void reset();

// Registers the stat-list, unit, row and engine bindings these objects back.
void register_core_bindings(ol::cr::Bindings& b);

// The core bindings registered with the widestats library; ready() is true once the layout is bound.
struct World {
    ol::cr::Bindings bindings;
    ol::cr::ExportTable exports;
    World();
    bool ready() const;
};

// Prints the assertion summary, frees the fake allocator's blocks, and returns the process exit code.
int finish(const char* label);

/* ── Helpers ── */
void put(ws::WideVec& v, uint32_t s, uint32_t l, int32_t val);
void add_base_entry(FakeStatList* sl, uint32_t s, uint32_t l, int32_t v);
void add_full_entry(FakeStatList* sl, uint32_t s, uint32_t l, int32_t v);
void add_both(FakeStatList* sl, uint32_t s, uint32_t l, int32_t v);
int32_t basev(FakeStatList& sl, uint32_t s, uint32_t l = 0);
int32_t fullv(FakeStatList& sl, uint32_t s, uint32_t l = 0);
bool has_full(FakeStatList& sl, uint32_t s, uint32_t l = 0);
FakeUnit make_unit(int32_t type, void* sl, uint32_t id = 1);

} // namespace wsfake

#endif
