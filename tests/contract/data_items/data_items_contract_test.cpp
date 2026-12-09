/* SPDX-License-Identifier: MIT
 * Contract tests for the data-items service (ol_data_api).
 * Covers DT-01..05, DT-07: findTable, getTableInfo, getColumn, readRows,
 * readInt, readText, findRow, patchRow/revertPatch, registerCustomTable,
 * getTableDigest, getDataDigest.
 */
#include <openloader/gamedata/data_service.h>

#include <cassert>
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
    using namespace openloader::gamedata;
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
    using namespace openloader::gamedata;
    DataService svc;
    svc.bindBackend(&g_backend, nullptr);
    uint64_t h = svc.registerTable("weapons", OL_TABLE_COMPILED, 1, 3,
                                   sizeof(TestRow), 3);

    ol_plugin self = {1};
    ol_table tbl = {h};
    ol_table_info info{};
    CHECK(svc.getTableInfo(self, tbl, &info) == OL_OK);
    CHECK(info.kind == OL_TABLE_COMPILED);
    CHECK(info.rowCount == 3);
    CHECK(info.rowSize == sizeof(TestRow));
    CHECK(info.columnCount == 3);
    CHECK(std::string(info.name) == "weapons");
    CHECK(info.revision >= 1);
}

void test_getColumn() {
    using namespace openloader::gamedata;
    DataService svc;
    svc.bindBackend(&g_backend, nullptr);
    uint64_t h = svc.registerTable("weapons", OL_TABLE_COMPILED, 1, 3,
                                   sizeof(TestRow), 3);

    openloader::gamedata::TableEntry::Column col;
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
    CHECK(svc.getColumn(self, tbl, "damage", 0, &ci) == OL_OK);
    CHECK(ci.type == OL_COLUMN_INT16);
    CHECK(ci.index == 1);
    CHECK(ci.offset == offsetof(TestRow, damage));
    CHECK(std::string(ci.name) == "damage");

    // By index
    ol_column_info ci2{};
    CHECK(svc.getColumn(self, tbl, nullptr, 2, &ci2) == OL_OK);
    CHECK(ci2.type == OL_COLUMN_UINT8);
    CHECK(std::string(ci2.name) == "flags");
}

void test_readRows() {
    using namespace openloader::gamedata;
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
    using namespace openloader::gamedata;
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
    using namespace openloader::gamedata;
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
    using namespace openloader::gamedata;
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
    using namespace openloader::gamedata;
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
    using namespace openloader::gamedata;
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
    using namespace openloader::gamedata;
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
    using namespace openloader::gamedata;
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
    using namespace openloader::gamedata;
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
    using namespace openloader::gamedata;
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

    std::fprintf(stderr, "data_items contract: %d passed, %d failed\n",
                 g_passed, g_failed);
    return g_failed > 0 ? 1 : 0;
}
