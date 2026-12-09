/* SPDX-License-Identifier: MIT
 * Fakegame data-items backend site.
 *
 * Provides a minimal ol_data_items_backend with two test tables (weapons and
 * armor) for the fakegame end-to-end test. The data is in-memory and
 * deterministic.
 */
#include <openloader/host/backend/data_items.h>

#include <cstdint>
#include <cstring>

namespace {

struct WeaponRow {
    uint32_t id;
    int16_t  minDamage;
    int16_t  maxDamage;
    uint32_t code;
};

struct ArmorRow {
    uint32_t id;
    int16_t  defense;
    uint16_t durability;
};

static WeaponRow g_weapons[] = {
    {0, 1,  6,  0x20317068}, // hp1
    {1, 3, 12,  0x20327068}, // hp2
    {2, 10, 30, 0x20337068}, // hp3
};

static ArmorRow g_armor[] = {
    {0, 10, 24},
    {1, 50, 60},
};

static constexpr uint32_t kTableWeapons = 1;
static constexpr uint32_t kTableArmor   = 2;

int32_t OL_CALL readRow(uint32_t tableId, uint32_t rowIndex,
                        ol_data_row* out, void* /*userData*/) {
    if (tableId == kTableWeapons) {
        if (rowIndex >= 3) return OL_ERR_NOT_FOUND;
        out->tableId = tableId;
        out->rowIndex = rowIndex;
        out->columnCount = 4;
        out->columns = &g_weapons[rowIndex];
        return OL_OK;
    }
    if (tableId == kTableArmor) {
        if (rowIndex >= 2) return OL_ERR_NOT_FOUND;
        out->tableId = tableId;
        out->rowIndex = rowIndex;
        out->columnCount = 3;
        out->columns = &g_armor[rowIndex];
        return OL_OK;
    }
    return OL_ERR_NOT_FOUND;
}

int32_t OL_CALL rowCount(uint32_t tableId, uint32_t* outCount,
                         void* /*userData*/) {
    if (tableId == kTableWeapons) { *outCount = 3; return OL_OK; }
    if (tableId == kTableArmor)   { *outCount = 2; return OL_OK; }
    return OL_ERR_NOT_FOUND;
}

int32_t OL_CALL tableDigest(uint32_t /*tableId*/, uint8_t outSha256[32],
                            void* /*userData*/) {
    std::memset(outSha256, 0xAA, 32);
    return OL_OK;
}

int32_t OL_CALL gameRule(uint32_t ruleId, int32_t* outValue,
                         void* /*userData*/) {
    if (ruleId == 0) { *outValue = 25; return OL_OK; }
    if (ruleId == 1) { *outValue = 1;  return OL_OK; }
    return OL_ERR_NOT_FOUND;
}

} // namespace

extern "C" {
ol_data_items_backend ol_fakegame_data_items_backend = {
    OL_DATA_ITEMS_BACKEND_V1_SIZE,
    0,
    readRow,
    rowCount,
    tableDigest,
    nullptr, // readItem
    gameRule,
};
}
