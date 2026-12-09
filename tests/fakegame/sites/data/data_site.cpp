/* SPDX-License-Identifier: MIT
 * Fakegame data-items sites.
 *
 * The "game" half: exported, non-inlined data routines (two compiled tables,
 * weapons and armor, two game rules and one item record) that
 * sites/data/sites.list names for the data_items manifest section. The data
 * is in-memory and deterministic.
 *
 * The "host" half: when the SDK headers are on the include path (the
 * fakegame target itself does not add them), an ol_data_items_backend wired
 * to those routines, ol_fakegame_data_items_backend.
 */
#include <stdint.h>

#if defined(_WIN32)
#define FG_DATA_SITE extern "C" __declspec(dllexport) __declspec(noinline)
#else
#define FG_DATA_SITE extern "C" __attribute__((noinline, visibility("default")))
#endif

namespace {

// Same values as OL_OK / OL_ERR_NOT_FOUND / OL_ERR_BUFFER_TOO_SMALL.
constexpr int32_t kSiteOk = 0;
constexpr int32_t kSiteNotFound = -7;
constexpr int32_t kSiteBufferTooSmall = -8;

struct WeaponRow {
    uint32_t id;
    int16_t minDamage;
    int16_t maxDamage;
    uint32_t code;
};

struct ArmorRow {
    uint32_t id;
    int16_t defense;
    uint16_t durability;
};

// The host item record (v1) the data-items backend copies out from readItem:
// 17 little-endian u32 fields, structSize first (see
// services/units/src/backend_bridge.h, HostItemRecordV1).
struct ItemRecord {
    uint32_t structSize;
    uint32_t id, classId, code, quality, itemLevel, flags, location, page;
    int32_t gridX, gridY;
    uint32_t width, height, sockets, quantity;
    uint32_t ownerType, ownerId;
};

const WeaponRow g_weapons[] = {
    {0, 1, 6, 0x20317068},   // hp1
    {1, 3, 12, 0x20327068},  // hp2
    {2, 10, 30, 0x20337068}, // hp3
};

const ArmorRow g_armor[] = {
    {0, 10, 24},
    {1, 50, 60},
};

const ItemRecord g_items[] = {
    {sizeof(ItemRecord), 4, 20, 0x20317068, 7, 85, 0x1, 2, 0, 2, 1, 2, 3, 3, 1, 0, 1},
};

constexpr uint32_t kTableWeapons = 1;
constexpr uint32_t kTableArmor = 2;
constexpr uint32_t kWeaponCount = sizeof(g_weapons) / sizeof(g_weapons[0]);
constexpr uint32_t kArmorCount = sizeof(g_armor) / sizeof(g_armor[0]);

} // namespace

FG_DATA_SITE int32_t data_read_row(uint32_t tableId, uint32_t rowIndex,
                                   const void** outColumns,
                                   uint32_t* outColumnCount) {
    if (tableId == kTableWeapons && rowIndex < kWeaponCount) {
        *outColumns = &g_weapons[rowIndex];
        *outColumnCount = 4;
        return kSiteOk;
    }
    if (tableId == kTableArmor && rowIndex < kArmorCount) {
        *outColumns = &g_armor[rowIndex];
        *outColumnCount = 3;
        return kSiteOk;
    }
    return kSiteNotFound;
}

FG_DATA_SITE int32_t data_row_count(uint32_t tableId, uint32_t* outCount) {
    if (tableId == kTableWeapons) { *outCount = kWeaponCount; return kSiteOk; }
    if (tableId == kTableArmor) { *outCount = kArmorCount; return kSiteOk; }
    return kSiteNotFound;
}

FG_DATA_SITE int32_t data_table_digest(uint32_t tableId, uint8_t* outSha256) {
    if (tableId != kTableWeapons && tableId != kTableArmor) return kSiteNotFound;
    for (uint32_t i = 0; i < 32; ++i)
        outSha256[i] = static_cast<uint8_t>(0xA0u + tableId * 16u + i);
    return kSiteOk;
}

FG_DATA_SITE int32_t data_game_rule(uint32_t ruleId, int32_t* outValue) {
    if (ruleId == 0) { *outValue = 25; return kSiteOk; }
    if (ruleId == 1) { *outValue = 1; return kSiteOk; }
    return kSiteNotFound;
}

FG_DATA_SITE int32_t data_read_item(uint32_t unitId, void* buffer,
                                    uint32_t capacity, uint32_t* outSize) {
    for (const auto& item : g_items) {
        if (item.id != unitId) continue;
        *outSize = sizeof(ItemRecord);
        if (buffer == nullptr || capacity < sizeof(ItemRecord)) return kSiteBufferTooSmall;
        const auto* src = reinterpret_cast<const uint8_t*>(&item);
        auto* dst = static_cast<uint8_t*>(buffer);
        for (uint32_t i = 0; i < sizeof(ItemRecord); ++i) dst[i] = src[i];
        return kSiteOk;
    }
    return kSiteNotFound;
}

#if defined(__has_include)
#if __has_include(<openloader/host/backend/data_items.h>)
#include <openloader/host/backend/data_items.h>

static_assert(kSiteOk == OL_OK && kSiteNotFound == OL_ERR_NOT_FOUND &&
                  kSiteBufferTooSmall == OL_ERR_BUFFER_TOO_SMALL,
              "fakegame site codes follow the host-attach codes");

namespace {

int32_t OL_CALL backendReadRow(uint32_t tableId, uint32_t rowIndex,
                               ol_data_row* out, void* /*userData*/) noexcept {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    const void* columns = nullptr;
    uint32_t columnCount = 0;
    const int32_t rc = data_read_row(tableId, rowIndex, &columns, &columnCount);
    if (rc != OL_OK) return rc;
    out->tableId = tableId;
    out->rowIndex = rowIndex;
    out->columnCount = columnCount;
    out->columns = columns;
    return OL_OK;
}

int32_t OL_CALL backendRowCount(uint32_t tableId, uint32_t* outCount,
                                void* /*userData*/) noexcept {
    if (outCount == nullptr) return OL_ERR_INVALID_ARG;
    return data_row_count(tableId, outCount);
}

int32_t OL_CALL backendTableDigest(uint32_t tableId, uint8_t outSha256[32],
                                   void* /*userData*/) noexcept {
    if (outSha256 == nullptr) return OL_ERR_INVALID_ARG;
    return data_table_digest(tableId, outSha256);
}

int32_t OL_CALL backendReadItem(uint32_t unitId, void* buffer, uint32_t capacity,
                                uint32_t* outSize, void* /*userData*/) noexcept {
    if (outSize == nullptr) return OL_ERR_INVALID_ARG;
    return data_read_item(unitId, buffer, capacity, outSize);
}

int32_t OL_CALL backendGameRule(uint32_t ruleId, int32_t* outValue,
                                void* /*userData*/) noexcept {
    if (outValue == nullptr) return OL_ERR_INVALID_ARG;
    return data_game_rule(ruleId, outValue);
}

} // namespace

extern "C" const ol_data_items_backend ol_fakegame_data_items_backend = {
    OL_DATA_ITEMS_BACKEND_V1_SIZE,
    0,
    backendReadRow,
    backendRowCount,
    backendTableDigest,
    backendReadItem,
    backendGameRule,
};

#endif
#endif
