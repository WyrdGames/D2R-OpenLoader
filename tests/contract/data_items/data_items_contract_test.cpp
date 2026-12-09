/* SPDX-License-Identifier: MIT
 * Contract tests for the data-items service (ol_data_api).
 * Covers DT-01..05, DT-07: findTable, getTableInfo, getColumn, readRows,
 * readInt, readText, findRow, patchRow/revertPatch, registerCustomTable,
 * getTableDigest, getDataDigest; structSize copy-out, patch overlays,
 * ownership, overflow guards, digest errors and backend re-entrancy.
 */
#include <openloader/gamedata/v1/data_service.h>
#include <openloader/gamedata/v1/register.h>

#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

// --- Fake backend data ---

struct TestRow {
    uint32_t id;
    int16_t  damage;
    uint8_t  flags;
    uint8_t  pad;
};

static TestRow g_weaponsRows[] = {
    {1, 10, 0x01, 0},
    {2, 25, 0x03, 0},
    {3, 50, 0x07, 0},
};

static uint8_t g_weaponsDigest[32];
static void initWeaponsDigest() {
    for (int i = 0; i < 32; ++i)
        g_weaponsDigest[i] = static_cast<uint8_t>((i * 7 + 3) & 0xFF);
}

int32_t OL_CALL fakeReadRow(uint32_t tableId, uint32_t rowIndex,
                            ol_data_row* out, void* /*userData*/) noexcept {
    if (tableId != 1) return OL_ERR_NOT_FOUND;
    if (rowIndex >= 3) return OL_ERR_NOT_FOUND;
    out->tableId = tableId;
    out->rowIndex = rowIndex;
    out->columnCount = 3;
    out->columns = &g_weaponsRows[rowIndex];
    return OL_OK;
}

int32_t OL_CALL fakeRowCount(uint32_t tableId, uint32_t* outCount,
                             void* /*userData*/) noexcept {
    if (tableId != 1) return OL_ERR_NOT_FOUND;
    *outCount = 3;
    return OL_OK;
}

int32_t OL_CALL fakeTableDigest(uint32_t tableId, uint8_t outSha256[32],
                                void* /*userData*/) noexcept {
    if (tableId != 1) return OL_ERR_NOT_FOUND;
    std::memcpy(outSha256, g_weaponsDigest, 32);
    return OL_OK;
}

int32_t OL_CALL fakeGameRule(uint32_t ruleId, int32_t* outValue,
                             void* /*userData*/) noexcept {
    if (ruleId == 1) { *outValue = 42; return OL_OK; }
    return OL_ERR_NOT_FOUND;
}

ol_data_items_backend g_backend = {
    .structSize = OL_DATA_ITEMS_BACKEND_V1_SIZE,
    .reserved = 0,
    .readRow = fakeReadRow,
    .rowCount = fakeRowCount,
    .tableDigest = fakeTableDigest,
    .readItem = nullptr,
    .gameRule = fakeGameRule,
};

// --- Test framework ---

int g_passed = 0;
int g_failed = 0;

void check(bool cond, const char* msg, int line) {
    if (cond) {
        g_passed++;
    } else {
        std::fprintf(stderr, "FAIL line %d: %s\n", line, msg);
        g_failed++;
    }
}

#define CHECK(cond) check((cond), #cond, __LINE__)

// --- Tests ---

void test_findTable() {
    using namespace openloader::gamedata::v1;
    DataService svc;
    svc.bindBackend(&g_backend, nullptr);
    svc.registerTable("weapons", OL_TABLE_COMPILED, 1, 3, sizeof(TestRow), 3);

    ol_plugin self = {1};
    ol_table tbl{};
    CHECK(svc.findTable(self, "weapons", &tbl) == OL_OK);
    CHECK(tbl.value != 0);

    // Case insensitive
    ol_table tbl2{};
    CHECK(svc.findTable(self, "Weapons", &tbl2) == OL_OK);
    CHECK(tbl2.value == tbl.value);

    // Not found
    ol_table tbl3{};
    CHECK(svc.findTable(self, "armor", &tbl3) == OL_ERR_NOT_FOUND);

    // Null args
    CHECK(svc.findTable(self, nullptr, &tbl) == OL_ERR_INVALID_ARG);
    CHECK(svc.findTable(self, "weapons", nullptr) == OL_ERR_INVALID_ARG);
}

void test_getTableInfo() {
    using namespace openloader::gamedata::v1;
    DataService svc;
    svc.bindBackend(&g_backend, nullptr);
    uint64_t h = svc.registerTable("weapons", OL_TABLE_COMPILED, 1, 3,
                                   sizeof(TestRow), 3);

    ol_plugin self = {1};
    ol_table tbl = {h};
    ol_table_info info{};
    info.structSize = sizeof(info);
    CHECK(svc.getTableInfo(self, tbl, &info) == OL_OK);
    CHECK(info.kind == OL_TABLE_COMPILED);
    CHECK(info.rowCount == 3);
    CHECK(info.rowSize == sizeof(TestRow));
    CHECK(info.columnCount == 3);
    CHECK(std::string(info.name) == "weapons");
    CHECK(info.revision >= 1);
}

void test_getColumn() {
    using namespace openloader::gamedata::v1;
    DataService svc;
    svc.bindBackend(&g_backend, nullptr);
    uint64_t h = svc.registerTable("weapons", OL_TABLE_COMPILED, 1, 3,
                                   sizeof(TestRow), 3);

    openloader::gamedata::v1::TableEntry::Column col;
    col.type = OL_COLUMN_UINT32;
    col.index = 0;
    col.offset = offsetof(TestRow, id);
    col.width = 4;
    col.name = "id";
    svc.addColumn(h, col);

    col.type = OL_COLUMN_INT16;
    col.index = 1;
    col.offset = offsetof(TestRow, damage);
    col.width = 2;
    col.name = "damage";
    svc.addColumn(h, col);

    col.type = OL_COLUMN_UINT8;
    col.index = 2;
    col.offset = offsetof(TestRow, flags);
    col.width = 1;
    col.name = "flags";
    svc.addColumn(h, col);

    ol_plugin self = {1};
    ol_table tbl = {h};

    // By name
    ol_column_info ci{};
    ci.structSize = sizeof(ci);
    CHECK(svc.getColumn(self, tbl, "damage", 0, &ci) == OL_OK);
    CHECK(ci.type == OL_COLUMN_INT16);
    CHECK(ci.index == 1);
    CHECK(ci.offset == offsetof(TestRow, damage));
    CHECK(std::string(ci.name) == "damage");

    // By index
    ol_column_info ci2{};
    ci2.structSize = sizeof(ci2);
    CHECK(svc.getColumn(self, tbl, nullptr, 2, &ci2) == OL_OK);
    CHECK(ci2.type == OL_COLUMN_UINT8);
    CHECK(std::string(ci2.name) == "flags");
}

void test_readRows() {
    using namespace openloader::gamedata::v1;
    DataService svc;
    svc.bindBackend(&g_backend, nullptr);
    uint64_t h = svc.registerTable("weapons", OL_TABLE_COMPILED, 1, 3,
                                   sizeof(TestRow), 3);

    ol_plugin self = {1};
    ol_table tbl = {h};
    TestRow buf[3]{};
    uint64_t rev = 0;
    CHECK(svc.readRows(self, tbl, 0, 3, buf, sizeof(buf), &rev) == OL_OK);
    CHECK(buf[0].id == 1);
    CHECK(buf[1].damage == 25);
    CHECK(buf[2].flags == 0x07);
    CHECK(rev >= 1);

    // Buffer too small
    TestRow small[1]{};
    CHECK(svc.readRows(self, tbl, 0, 3, small, sizeof(small), nullptr) ==
          OL_ERR_BUFFER_TOO_SMALL);

    // Out of range
    CHECK(svc.readRows(self, tbl, 2, 2, buf, sizeof(buf), nullptr) ==
          OL_ERR_INVALID_ARG);
}

void test_readInt() {
    using namespace openloader::gamedata::v1;
    DataService svc;
    svc.bindBackend(&g_backend, nullptr);
    uint64_t h = svc.registerTable("weapons", OL_TABLE_COMPILED, 1, 3,
                                   sizeof(TestRow), 3);

    TableEntry::Column col;
    col.type = OL_COLUMN_UINT32;
    col.index = 0;
    col.offset = offsetof(TestRow, id);
    col.width = 4;
    col.name = "id";
    svc.addColumn(h, col);

    col.type = OL_COLUMN_INT16;
    col.index = 1;
    col.offset = offsetof(TestRow, damage);
    col.width = 2;
    col.name = "damage";
    svc.addColumn(h, col);

    ol_plugin self = {1};
    ol_table tbl = {h};

    int64_t val = 0;
    CHECK(svc.readInt(self, tbl, 0, 0, &val) == OL_OK);
    CHECK(val == 1);

    CHECK(svc.readInt(self, tbl, 1, 1, &val) == OL_OK);
    CHECK(val == 25);
}

void test_readText_compiled() {
    using namespace openloader::gamedata::v1;
    DataService svc;
    svc.bindBackend(&g_backend, nullptr);
    uint64_t h = svc.registerTable("weapons", OL_TABLE_COMPILED, 1, 3,
                                   sizeof(TestRow), 3);

    TableEntry::Column col;
    col.type = OL_COLUMN_UINT32;
    col.index = 0;
    col.offset = offsetof(TestRow, id);
    col.width = 4;
    col.name = "id";
    svc.addColumn(h, col);

    ol_plugin self = {1};
    ol_table tbl = {h};

    char buf[32]{};
    size_t len = 0;
    CHECK(svc.readText(self, tbl, 0, 0, buf, sizeof(buf), &len) == OL_OK);
    CHECK(std::string(buf) == "1");
    CHECK(len == 1);
}

void test_text_table() {
    using namespace openloader::gamedata::v1;
    DataService svc;
    uint64_t h = svc.registerTable("custom", OL_TABLE_TEXT, 0, 0, 0, 2);

    std::vector<std::vector<std::string>> rows = {
        {"alpha", "100"},
        {"beta",  "200"},
        {"gamma", "300"},
    };
    svc.setTextRows(h, rows);

    ol_plugin self = {1};
    ol_table tbl = {h};

    ol_table_info info{};
    info.structSize = sizeof(info);
    CHECK(svc.getTableInfo(self, tbl, &info) == OL_OK);
    CHECK(info.kind == OL_TABLE_TEXT);
    CHECK(info.rowCount == 3);

    // findRow by key (first column)
    uint32_t row = 0;
    CHECK(svc.findRow(self, tbl, "beta", &row) == OL_OK);
    CHECK(row == 1);

    CHECK(svc.findRow(self, tbl, "missing", &row) == OL_ERR_NOT_FOUND);

    // readInt on a text table
    int64_t val = 0;
    CHECK(svc.readInt(self, tbl, 1, 1, &val) == OL_OK);
    CHECK(val == 200);

    // readText
    char buf[32]{};
    size_t len = 0;
    CHECK(svc.readText(self, tbl, 2, 0, buf, sizeof(buf), &len) == OL_OK);
    CHECK(std::string(buf) == "gamma");
}

void test_patchRow() {
    using namespace openloader::gamedata::v1;
    DataService svc;
    svc.bindBackend(&g_backend, nullptr);
    uint64_t h = svc.registerTable("weapons", OL_TABLE_COMPILED, 1, 3,
                                   sizeof(TestRow), 3);

    ol_plugin self = {1};
    ol_table tbl = {h};

    uint8_t newDamage[] = {0x64, 0x00}; // 100 as int16
    ol_table_patch_desc desc{};
    desc.structSize = OL_TABLE_PATCH_DESC_V1_SIZE;
    desc.table = tbl;
    desc.row = 0;
    desc.offset = offsetof(TestRow, damage);
    desc.length = 2;
    desc.priority = 10;
    desc.bytes = newDamage;

    ol_table_patch patch{};
    CHECK(svc.patchRow(self, &desc, &patch) == OL_OK);
    CHECK(patch.value != 0);

    // Table should be flagged as patched
    ol_table_info info{};
    info.structSize = sizeof(info);
    CHECK(svc.getTableInfo(self, tbl, &info) == OL_OK);
    CHECK((info.flags & OL_TABLE_FLAG_PATCHED) != 0);

    // Revert
    CHECK(svc.revertPatch(self, patch) == OL_OK);

    CHECK(svc.getTableInfo(self, tbl, &info) == OL_OK);
    CHECK((info.flags & OL_TABLE_FLAG_PATCHED) == 0);

    // Double revert fails
    CHECK(svc.revertPatch(self, patch) == OL_ERR_NOT_FOUND);
}

void test_customTable() {
    using namespace openloader::gamedata::v1;
    DataService svc;

    ol_plugin self = {1};
    ol_table tbl{};
    CHECK(svc.registerCustomTable(self, "myplugin.stats", "/data/stats.txt",
                                  &tbl) == OL_OK);
    CHECK(tbl.value != 0);

    // Duplicate name
    ol_table tbl2{};
    CHECK(svc.registerCustomTable(self, "myplugin.stats", "/data/stats.txt",
                                  &tbl2) == OL_ERR_CONFLICT);

    // Can find it
    ol_table found{};
    CHECK(svc.findTable(self, "myplugin.stats", &found) == OL_OK);
    CHECK(found.value == tbl.value);

    // Unregister
    CHECK(svc.unregisterCustomTable(self, tbl) == OL_OK);
    CHECK(svc.findTable(self, "myplugin.stats", &found) == OL_ERR_NOT_FOUND);

    // Double unregister
    CHECK(svc.unregisterCustomTable(self, tbl) == OL_ERR_NOT_FOUND);
}

void test_tableDigest() {
    using namespace openloader::gamedata::v1;
    DataService svc;
    svc.bindBackend(&g_backend, nullptr);
    uint64_t h = svc.registerTable("weapons", OL_TABLE_COMPILED, 1, 3,
                                   sizeof(TestRow), 3);

    ol_plugin self = {1};
    ol_table tbl = {h};

    uint8_t digest[32]{};
    CHECK(svc.getTableDigest(self, tbl, digest) == OL_OK);
    CHECK(std::memcmp(digest, g_weaponsDigest, 32) == 0);
}

void test_dataDigest() {
    using namespace openloader::gamedata::v1;
    DataService svc;
    svc.bindBackend(&g_backend, nullptr);
    svc.registerTable("weapons", OL_TABLE_COMPILED, 1, 3, sizeof(TestRow), 3);

    ol_plugin self = {1};
    uint8_t digest[32]{};
    CHECK(svc.getDataDigest(self, digest) == OL_OK);

    // Should be non-zero (the weapons digest is hashed)
    bool allZero = true;
    for (int i = 0; i < 32; ++i)
        if (digest[i] != 0) { allZero = false; break; }
    CHECK(!allZero);
}

void test_fillApi() {
    using namespace openloader::gamedata::v1;
    DataService svc;
    svc.bindBackend(&g_backend, nullptr);
    svc.registerTable("weapons", OL_TABLE_COMPILED, 1, 3, sizeof(TestRow), 3);
    setCurrentDataService(&svc);

    ol_data_api api{};
    svc.fillApi(&api);
    CHECK(api.structSize == OL_DATA_API_V1_SIZE);
    CHECK(api.version == OL_DATA_VERSION);
    CHECK(api.findTable != nullptr);
    CHECK(api.getTableInfo != nullptr);
    CHECK(api.getColumn != nullptr);
    CHECK(api.readRows != nullptr);
    CHECK(api.readInt != nullptr);
    CHECK(api.readText != nullptr);
    CHECK(api.findRow != nullptr);
    CHECK(api.patchRow != nullptr);
    CHECK(api.revertPatch != nullptr);
    CHECK(api.registerCustomTable != nullptr);
    CHECK(api.unregisterCustomTable != nullptr);
    CHECK(api.getTableDigest != nullptr);
    CHECK(api.getDataDigest != nullptr);

    // Call through the C API
    ol_plugin self = {1};
    ol_table tbl{};
    CHECK(api.findTable(self, "weapons", &tbl) == OL_OK);
    CHECK(tbl.value != 0);

    setCurrentDataService(nullptr);
}

void test_revertAllPatches() {
    using namespace openloader::gamedata::v1;
    DataService svc;
    svc.bindBackend(&g_backend, nullptr);
    uint64_t h = svc.registerTable("weapons", OL_TABLE_COMPILED, 1, 3,
                                   sizeof(TestRow), 3);

    ol_plugin owner1 = {1};
    ol_plugin owner2 = {2};
    ol_table tbl = {h};

    uint8_t data[] = {0xFF};
    ol_table_patch_desc desc{};
    desc.structSize = OL_TABLE_PATCH_DESC_V1_SIZE;
    desc.table = tbl;
    desc.row = 0;
    desc.offset = 0;
    desc.length = 1;
    desc.priority = 0;
    desc.bytes = data;

    ol_table_patch p1{}, p2{};
    CHECK(svc.patchRow(owner1, &desc, &p1) == OL_OK);
    CHECK(svc.patchRow(owner2, &desc, &p2) == OL_OK);

    // Revert all patches of owner1
    svc.revertAllPatches(owner1);

    // owner1's patch should be gone
    CHECK(svc.revertPatch(owner1, p1) == OL_ERR_NOT_FOUND);
    // owner2's patch should still be active
    CHECK(svc.revertPatch(owner2, p2) == OL_OK);
}


// --- structSize, overlays, ownership, overflow, digests, re-entrancy ---

uint64_t setupWeapons(openloader::gamedata::v1::DataService& svc) {
    using namespace openloader::gamedata::v1;
    svc.bindBackend(&g_backend, nullptr);
    const uint64_t h = svc.registerTable("weapons", OL_TABLE_COMPILED, 1, 3,
                                         sizeof(TestRow), 3);
    TableEntry::Column col;
    col.type = OL_COLUMN_UINT32; col.index = 0; col.offset = offsetof(TestRow, id);
    col.width = 4; col.name = "id";
    svc.addColumn(h, col);
    col.type = OL_COLUMN_INT16; col.index = 1; col.offset = offsetof(TestRow, damage);
    col.width = 2; col.name = "damage";
    svc.addColumn(h, col);
    col.type = OL_COLUMN_UINT8; col.index = 2; col.offset = offsetof(TestRow, flags);
    col.width = 1; col.name = "flags";
    svc.addColumn(h, col);
    return h;
}

ol_table_patch_desc damagePatch(ol_table tbl, uint32_t row, int16_t value,
                                int32_t priority, uint8_t (&storage)[2]) {
    std::memcpy(storage, &value, sizeof(value));
    ol_table_patch_desc desc{};
    desc.structSize = OL_TABLE_PATCH_DESC_V1_SIZE;
    desc.table = tbl;
    desc.row = row;
    desc.offset = offsetof(TestRow, damage);
    desc.length = 2;
    desc.priority = priority;
    desc.bytes = storage;
    return desc;
}

// ASan regression: an older caller's 16-byte ol_table_info must not be
// written past its 16 bytes.
void test_structSize_small() {
    using namespace openloader::gamedata::v1;
    DataService svc;
    const uint64_t h = setupWeapons(svc);
    ol_plugin self = {1};
    ol_table tbl = {h};

    auto* raw = static_cast<uint8_t*>(std::malloc(16));
    CHECK(raw != nullptr);
    std::memset(raw, 0xCD, 16);
    const uint32_t callerSize = 16;
    std::memcpy(raw, &callerSize, sizeof(callerSize));
    CHECK(svc.getTableInfo(self, tbl, reinterpret_cast<ol_table_info*>(raw)) == OL_OK);
    uint32_t written = 0, kind = 0, rowCount = 0;
    std::memcpy(&written, raw, 4);
    std::memcpy(&kind, raw + offsetof(ol_table_info, kind), 4);
    std::memcpy(&rowCount, raw + offsetof(ol_table_info, rowCount), 4);
    CHECK(written == 16);
    CHECK(kind == OL_TABLE_COMPILED);
    CHECK(rowCount == 3);
    std::free(raw);

    // Same for ol_column_info through the C table.
    setCurrentDataService(&svc);
    ol_data_api api{};
    svc.fillApi(&api);
    auto* rawCol = static_cast<uint8_t*>(std::malloc(12));
    CHECK(rawCol != nullptr);
    const uint32_t colSize = 12;
    std::memcpy(rawCol, &colSize, sizeof(colSize));
    CHECK(api.getColumn(self, tbl, "damage", 0, reinterpret_cast<ol_column_info*>(rawCol)) == OL_OK);
    uint32_t colWritten = 0, colIndex = 0;
    std::memcpy(&colWritten, rawCol, 4);
    std::memcpy(&colIndex, rawCol + offsetof(ol_column_info, index), 4);
    CHECK(colWritten == 12);
    CHECK(colIndex == 1);
    std::free(rawCol);
    setCurrentDataService(nullptr);

    // A larger (newer) struct: only sizeof(ol_table_info) bytes are written.
    struct Bigger { ol_table_info info; uint32_t tail; } big{};
    big.info.structSize = sizeof(big);
    big.tail = 0x5A5A5A5Au;
    CHECK(svc.getTableInfo(self, tbl, &big.info) == OL_OK);
    CHECK(big.info.structSize == sizeof(ol_table_info));
    CHECK(big.tail == 0x5A5A5A5Au);
    CHECK(std::string(big.info.name) == "weapons");

    // structSize below 4 is rejected.
    ol_table_info zero{};
    CHECK(svc.getTableInfo(self, tbl, &zero) == OL_ERR_BAD_STRUCT_SIZE);
    ol_column_info zc{};
    CHECK(svc.getColumn(self, tbl, "id", 0, &zc) == OL_ERR_BAD_STRUCT_SIZE);
}

void test_patchOverlay() {
    using namespace openloader::gamedata::v1;
    DataService svc;
    const uint64_t h = setupWeapons(svc);
    ol_plugin p1 = {1};
    ol_plugin p2 = {2};
    ol_table tbl = {h};

    uint64_t rev0 = 0;
    TestRow rows[3]{};
    CHECK(svc.readRows(p1, tbl, 0, 3, rows, sizeof(rows), &rev0) == OL_OK);
    CHECK(rows[1].damage == 25);

    uint8_t lowBytes[2], highBytes[2], tieBytes[2];
    ol_table_patch_desc low = damagePatch(tbl, 1, 100, 5, lowBytes);
    ol_table_patch_desc high = damagePatch(tbl, 1, 200, 10, highBytes);
    ol_table_patch_desc tie = damagePatch(tbl, 1, 300, 5, tieBytes);

    ol_table_patch pHigh{}, pLow{}, pTie{};
    CHECK(svc.patchRow(p2, &high, &pHigh) == OL_OK);
    CHECK(svc.patchRow(p1, &low, &pLow) == OL_OK);

    // Higher priority wins even though it was applied first.
    uint64_t rev1 = 0;
    CHECK(svc.readRows(p1, tbl, 0, 3, rows, sizeof(rows), &rev1) == OL_OK);
    CHECK(rows[1].damage == 200);
    CHECK(rows[0].damage == 10);   // other rows untouched
    CHECK(rows[1].id == 2);        // other bytes of the row untouched
    CHECK(rev1 > rev0);

    int64_t v = 0;
    CHECK(svc.readInt(p1, tbl, 1, 1, &v) == OL_OK);
    CHECK(v == 200);
    char text[16]{};
    size_t len = 0;
    CHECK(svc.readText(p1, tbl, 1, 1, text, sizeof(text), &len) == OL_OK);
    CHECK(std::string(text) == "200");

    // Reverting the winner exposes the next one.
    CHECK(svc.revertPatch(p2, pHigh) == OL_OK);
    CHECK(svc.readInt(p1, tbl, 1, 1, &v) == OL_OK);
    CHECK(v == 100);

    // Equal priority: the later patch wins.
    CHECK(svc.patchRow(p2, &tie, &pTie) == OL_OK);
    CHECK(svc.readInt(p1, tbl, 1, 1, &v) == OL_OK);
    CHECK(v == 300);

    // Revert is owner-checked.
    CHECK(svc.revertPatch(p2, pLow) == OL_ERR_DENIED);
    CHECK(svc.revertPatch(p1, pLow) == OL_OK);
    CHECK(svc.revertPatch(p2, pTie) == OL_OK);

    // Everything reverted: the original value again.
    CHECK(svc.readInt(p1, tbl, 1, 1, &v) == OL_OK);
    CHECK(v == 25);
    ol_table_info info{};
    info.structSize = sizeof(info);
    CHECK(svc.getTableInfo(p1, tbl, &info) == OL_OK);
    CHECK((info.flags & OL_TABLE_FLAG_PATCHED) == 0);
}

void test_patchDigest() {
    using namespace openloader::gamedata::v1;
    DataService svc;
    const uint64_t h = setupWeapons(svc);
    ol_plugin self = {1};
    ol_table tbl = {h};

    uint8_t before[32]{}, during[32]{}, after[32]{};
    CHECK(svc.getTableDigest(self, tbl, before) == OL_OK);
    uint8_t bytes[2];
    ol_table_patch_desc d = damagePatch(tbl, 0, 77, 0, bytes);
    ol_table_patch p{};
    CHECK(svc.patchRow(self, &d, &p) == OL_OK);
    CHECK(svc.getTableDigest(self, tbl, during) == OL_OK);
    CHECK(std::memcmp(before, during, 32) != 0);
    CHECK(svc.revertPatch(self, p) == OL_OK);
    CHECK(svc.getTableDigest(self, tbl, after) == OL_OK);
    CHECK(std::memcmp(before, after, 32) == 0);
}

void test_customTableOwner() {
    using namespace openloader::gamedata::v1;
    DataService svc;
    const uint64_t compiled = setupWeapons(svc);
    ol_plugin owner = {1};
    ol_plugin other = {2};
    ol_table tbl{};
    CHECK(svc.registerCustomTable(owner, "p1.loot", "/data/loot.txt", &tbl) == OL_OK);
    CHECK(svc.unregisterCustomTable(other, tbl) == OL_ERR_DENIED);
    CHECK(svc.unregisterCustomTable(owner, ol_table{compiled}) == OL_ERR_DENIED);
    CHECK(svc.unregisterCustomTable(owner, tbl) == OL_OK);
    CHECK(svc.registerCustomTable(owner, "", "/x", &tbl) == OL_ERR_INVALID_ARG);
}

void test_overflowGuards() {
    using namespace openloader::gamedata::v1;
    DataService svc;
    const uint64_t h = setupWeapons(svc);
    ol_plugin self = {1};
    ol_table tbl = {h};

    TestRow buf[3]{};
    // firstRow + rowCount wraps in 32 bits.
    CHECK(svc.readRows(self, tbl, UINT32_MAX, 2, buf, sizeof(buf), nullptr) == OL_ERR_INVALID_ARG);
    CHECK(svc.readRows(self, tbl, 2, UINT32_MAX, buf, sizeof(buf), nullptr) == OL_ERR_INVALID_ARG);

    // offset + length wraps in 32 bits.
    uint8_t bytes[2] = {1, 2};
    ol_table_patch_desc desc{};
    desc.structSize = OL_TABLE_PATCH_DESC_V1_SIZE;
    desc.table = tbl;
    desc.row = 0;
    desc.offset = UINT32_MAX;
    desc.length = 2;
    desc.bytes = bytes;
    ol_table_patch p{};
    CHECK(svc.patchRow(self, &desc, &p) == OL_ERR_INVALID_ARG);
    desc.offset = 1;
    desc.length = UINT32_MAX;
    CHECK(svc.patchRow(self, &desc, &p) == OL_ERR_INVALID_ARG);

    // Patch descriptors are input structs: below V1 size is rejected.
    desc.offset = 0;
    desc.length = 1;
    desc.structSize = 8;
    CHECK(svc.patchRow(self, &desc, &p) == OL_ERR_BAD_STRUCT_SIZE);
}

void test_dataDigestError() {
    using namespace openloader::gamedata::v1;
    DataService svc;
    svc.bindBackend(&g_backend, nullptr);
    svc.registerTable("weapons", OL_TABLE_COMPILED, 1, 3, sizeof(TestRow), 3);
    // The backend does not know table 99: its error reaches the caller.
    svc.registerTable("ghost", OL_TABLE_COMPILED, 99, 1, sizeof(TestRow), 3);
    ol_plugin self = {1};
    uint8_t digest[32]{};
    CHECK(svc.getDataDigest(self, digest) == OL_ERR_NOT_FOUND);

    // Custom tables are not part of the join manifest digest.
    DataService svc2;
    svc2.bindBackend(&g_backend, nullptr);
    svc2.registerTable("weapons", OL_TABLE_COMPILED, 1, 3, sizeof(TestRow), 3);
    uint8_t d1[32]{}, d2[32]{};
    CHECK(svc2.getDataDigest(self, d1) == OL_OK);
    ol_table custom{};
    CHECK(svc2.registerCustomTable(self, "p.custom", "/c.txt", &custom) == OL_OK);
    CHECK(svc2.getDataDigest(self, d2) == OL_OK);
    CHECK(std::memcmp(d1, d2, 32) == 0);

    // No backend: compiled-table digests are unavailable, not silently empty.
    DataService svc3;
    const uint64_t h3 = svc3.registerTable("weapons", OL_TABLE_COMPILED, 1, 3, sizeof(TestRow), 3);
    CHECK(svc3.getTableDigest(self, ol_table{h3}, digest) == OL_ERR_UNAVAILABLE);
}

// The backend calls back into the service while a read is in flight: this
// deadlocks if the service holds its mutex across backend calls.
int g_reentrantCalls = 0;
uint64_t g_reentrantTable = 0;

int32_t OL_CALL reentrantReadRow(uint32_t tableId, uint32_t rowIndex,
                                 ol_data_row* out, void* userData) noexcept {
    using namespace openloader::gamedata::v1;
    auto* svc = static_cast<DataService*>(userData);
    ol_table_info info{};
    info.structSize = sizeof(info);
    if (svc->getTableInfo(ol_plugin{9}, ol_table{g_reentrantTable}, &info) == OL_OK)
        g_reentrantCalls++;
    return fakeReadRow(tableId, rowIndex, out, nullptr);
}

int32_t OL_CALL reentrantDigest(uint32_t tableId, uint8_t outSha256[32],
                                void* userData) noexcept {
    using namespace openloader::gamedata::v1;
    auto* svc = static_cast<DataService*>(userData);
    ol_table t{};
    if (svc->findTable(ol_plugin{9}, "weapons", &t) == OL_OK) g_reentrantCalls++;
    return fakeTableDigest(tableId, outSha256, nullptr);
}

void test_backendReentrancy() {
    using namespace openloader::gamedata::v1;
    static ol_data_items_backend reentrant = g_backend;
    reentrant.readRow = reentrantReadRow;
    reentrant.tableDigest = reentrantDigest;

    DataService svc;
    svc.bindBackend(&reentrant, &svc);
    const uint64_t h = svc.registerTable("weapons", OL_TABLE_COMPILED, 1, 3,
                                         sizeof(TestRow), 3);
    TableEntry::Column col;
    col.type = OL_COLUMN_INT16; col.index = 1; col.offset = offsetof(TestRow, damage);
    col.width = 2; col.name = "damage";
    svc.addColumn(h, col);
    g_reentrantTable = h;
    g_reentrantCalls = 0;

    ol_plugin self = {1};
    ol_table tbl = {h};
    TestRow rows[3]{};
    CHECK(svc.readRows(self, tbl, 0, 3, rows, sizeof(rows), nullptr) == OL_OK);
    int64_t v = 0;
    CHECK(svc.readInt(self, tbl, 2, 1, &v) == OL_OK);
    CHECK(v == 50);
    uint8_t digest[32]{};
    CHECK(svc.getTableDigest(self, tbl, digest) == OL_OK);
    CHECK(svc.getDataDigest(self, digest) == OL_OK);
    CHECK(g_reentrantCalls == 3 + 1 + 1 + 1);
}

void test_registerEntryPoints() {
    using namespace openloader::gamedata::v1;
    const ol_data_api* api = register_data_service(&g_backend, nullptr);
    CHECK(api != nullptr);
    CHECK(api->structSize == OL_DATA_API_V1_SIZE);
    DataService& svc = data_service_instance();
    svc.registerTable("armor", OL_TABLE_COMPILED, 1, 3, sizeof(TestRow), 3);
    ol_table t{};
    CHECK(api->findTable(ol_plugin{1}, "armor", &t) == OL_OK);
    unregister_data_service();
    CHECK(api->findTable(ol_plugin{1}, "armor", &t) == OL_ERR_UNAVAILABLE);
}

} // namespace

int main() {
    initWeaponsDigest();
    test_findTable();
    test_getTableInfo();
    test_getColumn();
    test_readRows();
    test_readInt();
    test_readText_compiled();
    test_text_table();
    test_patchRow();
    test_customTable();
    test_tableDigest();
    test_dataDigest();
    test_fillApi();
    test_revertAllPatches();
    test_structSize_small();
    test_patchOverlay();
    test_patchDigest();
    test_customTableOwner();
    test_overflowGuards();
    test_dataDigestError();
    test_backendReentrancy();
    test_registerEntryPoints();

    std::fprintf(stderr, "data_items contract: %d passed, %d failed\n",
                 g_passed, g_failed);
    return g_failed > 0 ? 1 : 0;
}
