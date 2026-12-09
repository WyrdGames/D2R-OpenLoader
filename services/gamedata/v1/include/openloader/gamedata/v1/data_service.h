/* SPDX-License-Identifier: LGPL-3.0-or-later */
// Open API v1 data service: the ol_data_api implementation over the host's
// ol_data_items_backend. Lives beside the MVP game-data services
// (openloader::gamedata) in its own namespace so no symbol collides.
#pragma once

#include <openloader/client_world.h>
#include <openloader/host/backend/data_items.h>

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace openloader::gamedata::v1 {

struct TableEntry {
    uint64_t handle = 0;
    ol_table_kind_t kind = OL_TABLE_COMPILED;
    std::string name;
    uint32_t rowCount = 0;
    uint32_t rowSize = 0;
    uint32_t columnCount = 0;
    uint64_t revision = 1;
    uint32_t flags = 0;
    uint64_t owner = 0; // registering plugin for OL_TABLE_CUSTOM; 0 = core

    struct Column {
        ol_column_type_t type = OL_COLUMN_INT32;
        uint32_t index = 0;
        uint32_t offset = 0;
        uint32_t width = 0;
        std::string name;
    };
    std::vector<Column> columns;

    // For text/custom tables: row data as strings per cell
    std::vector<std::vector<std::string>> textRows;

    uint32_t backendTableId = 0;
};

struct PatchRecord {
    uint64_t handle = 0;
    ol_plugin owner = {};
    uint64_t tableHandle = 0;
    uint32_t row = 0;
    uint32_t offset = 0;
    int32_t priority = 0;
    std::vector<uint8_t> bytes;
    bool active = true;
};

class DataService {
public:
    DataService() = default;
    ~DataService() = default;
    DataService(const DataService&) = delete;
    DataService& operator=(const DataService&) = delete;

    void bindBackend(const ol_data_items_backend* backend, void* userData) noexcept;
    void unbindBackend() noexcept;

    uint64_t registerTable(const std::string& name, ol_table_kind_t kind,
                           uint32_t backendTableId, uint32_t rowCount,
                           uint32_t rowSize, uint32_t columnCount);
    void addColumn(uint64_t tableHandle, const TableEntry::Column& col);
    void setTextRows(uint64_t tableHandle,
                     std::vector<std::vector<std::string>> rows);

    // Plugin-facing API implementations
    ol_result findTable(ol_plugin self, const char* name, ol_table* outTable);
    ol_result getTableInfo(ol_plugin self, ol_table table, ol_table_info* out);
    ol_result getColumn(ol_plugin self, ol_table table, const char* name,
                        uint32_t index, ol_column_info* out);
    ol_result readRows(ol_plugin self, ol_table table, uint32_t firstRow,
                       uint32_t rowCount, void* buffer, size_t capacity,
                       uint64_t* outRevision);
    ol_result readInt(ol_plugin self, ol_table table, uint32_t row,
                      uint32_t column, int64_t* outValue);
    ol_result readText(ol_plugin self, ol_table table, uint32_t row,
                       uint32_t column, char* buffer, size_t capacity,
                       size_t* outLength);
    ol_result findRow(ol_plugin self, ol_table table, const char* key,
                      uint32_t* outRow);
    ol_result patchRow(ol_plugin self, const ol_table_patch_desc* desc,
                       ol_table_patch* outPatch);
    ol_result revertPatch(ol_plugin self, ol_table_patch patch);
    ol_result registerCustomTable(ol_plugin self, const char* name,
                                  const char* virtualPath,
                                  ol_table* outTable);
    ol_result unregisterCustomTable(ol_plugin self, ol_table table);
    ol_result getTableDigest(ol_plugin self, ol_table table,
                             uint8_t outSha256[32]);
    ol_result getDataDigest(ol_plugin self, uint8_t outSha256[32]);

    // Build the C function table
    void fillApi(ol_data_api* api) noexcept;

    // Revert all patches owned by a plugin
    void revertAllPatches(ol_plugin owner);

private:
    // Copy of what a compiled-table read needs, taken under mutex_ so the
    // backend can be called without holding it.
    struct ReadSnapshot {
        const ol_data_items_backend* backend = nullptr;
        void* userData = nullptr;
        TableEntry entry;
        std::vector<PatchRecord> patches; // active patches of the table, apply order
    };

    TableEntry* findEntry(uint64_t handle);
    const TableEntry* findEntry(uint64_t handle) const;
    uint64_t registerTableLocked(const std::string& name, ol_table_kind_t kind,
                                 uint32_t backendTableId, uint32_t rowCount,
                                 uint32_t rowSize, uint32_t columnCount);
    void deactivatePatchLocked(PatchRecord& patch);
    ol_result snapshotLocked(uint64_t tableHandle, ReadSnapshot& out) const;
    static ol_result readPatchedRow(const ReadSnapshot& snap, uint32_t row,
                                    uint8_t* dst);
    ol_result digestOf(const ReadSnapshot& snap, uint8_t outSha256[32]) const;

    mutable std::mutex mutex_;
    const ol_data_items_backend* backend_ = nullptr;
    void* backendUserData_ = nullptr;
    std::vector<TableEntry> tables_;
    std::vector<PatchRecord> patches_;
    uint64_t nextTableHandle_ = 1;
    uint64_t nextPatchHandle_ = 1;
};

DataService* currentDataService() noexcept;
void setCurrentDataService(DataService* service) noexcept;

} // namespace openloader::gamedata::v1
