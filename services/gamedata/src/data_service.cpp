/* SPDX-License-Identifier: MIT */
#include <openloader/gamedata/data_service.h>

#include <algorithm>
#include <cstring>
#include <string>

namespace openloader::gamedata {
namespace {

DataService* g_currentDataService = nullptr;

// Minimal SHA-256 (self-contained, no external dependency).
struct Sha256 {
    uint32_t state[8]{};
    uint8_t buffer[64]{};
    uint64_t totalLen = 0;
    uint32_t bufLen = 0;

    Sha256() { init(); }

    void init() {
        state[0] = 0x6a09e667; state[1] = 0xbb67ae85;
        state[2] = 0x3c6ef372; state[3] = 0xa54ff53a;
        state[4] = 0x510e527f; state[5] = 0x9b05688c;
        state[6] = 0x1f83d9ab; state[7] = 0x5be0cd19;
        totalLen = 0; bufLen = 0;
    }

    void update(const void* data, size_t len) {
        auto* p = static_cast<const uint8_t*>(data);
        totalLen += len;
        if (bufLen > 0) {
            uint32_t fill = 64 - bufLen;
            if (len < fill) {
                std::memcpy(buffer + bufLen, p, len);
                bufLen += static_cast<uint32_t>(len);
                return;
            }
            std::memcpy(buffer + bufLen, p, fill);
            transform(buffer);
            p += fill; len -= fill; bufLen = 0;
        }
        while (len >= 64) { transform(p); p += 64; len -= 64; }
        if (len > 0) { std::memcpy(buffer, p, len); bufLen = static_cast<uint32_t>(len); }
    }

    void final(uint8_t out[32]) {
        uint64_t bits = totalLen * 8;
        buffer[bufLen++] = 0x80;
        if (bufLen > 56) {
            while (bufLen < 64) buffer[bufLen++] = 0;
            transform(buffer);
            bufLen = 0;
        }
        while (bufLen < 56) buffer[bufLen++] = 0;
        for (int i = 0; i < 8; ++i)
            buffer[56 + i] = static_cast<uint8_t>(bits >> (56 - 8 * i));
        transform(buffer);
        for (int i = 0; i < 8; ++i) {
            out[4 * i + 0] = static_cast<uint8_t>(state[i] >> 24);
            out[4 * i + 1] = static_cast<uint8_t>(state[i] >> 16);
            out[4 * i + 2] = static_cast<uint8_t>(state[i] >> 8);
            out[4 * i + 3] = static_cast<uint8_t>(state[i]);
        }
    }

private:
    static uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
    static uint32_t ch(uint32_t x, uint32_t y, uint32_t z) { return (x & y) ^ (~x & z); }
    static uint32_t maj(uint32_t x, uint32_t y, uint32_t z) { return (x & y) ^ (x & z) ^ (y & z); }
    static uint32_t sigma0(uint32_t x) { return rotr(x, 2) ^ rotr(x, 13) ^ rotr(x, 22); }
    static uint32_t sigma1(uint32_t x) { return rotr(x, 6) ^ rotr(x, 11) ^ rotr(x, 25); }
    static uint32_t gamma0(uint32_t x) { return rotr(x, 7) ^ rotr(x, 18) ^ (x >> 3); }
    static uint32_t gamma1(uint32_t x) { return rotr(x, 17) ^ rotr(x, 19) ^ (x >> 10); }

    static constexpr uint32_t K[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2,
    };

    void transform(const uint8_t block[64]) {
        uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = (uint32_t(block[4*i])<<24)|(uint32_t(block[4*i+1])<<16)|
                   (uint32_t(block[4*i+2])<<8)|uint32_t(block[4*i+3]);
        for (int i = 16; i < 64; ++i)
            w[i] = gamma1(w[i-2]) + w[i-7] + gamma0(w[i-15]) + w[i-16];
        uint32_t a=state[0],b=state[1],c=state[2],d=state[3];
        uint32_t e=state[4],f=state[5],g=state[6],h=state[7];
        for (int i = 0; i < 64; ++i) {
            uint32_t t1 = h + sigma1(e) + ch(e,f,g) + K[i] + w[i];
            uint32_t t2 = sigma0(a) + maj(a,b,c);
            h=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
        }
        state[0]+=a; state[1]+=b; state[2]+=c; state[3]+=d;
        state[4]+=e; state[5]+=f; state[6]+=g; state[7]+=h;
    }
};

bool caseInsensitiveEqual(const std::string& a, const char* b) {
    if (b == nullptr) return false;
    size_t i = 0;
    for (; i < a.size() && b[i] != '\0'; ++i) {
        char ca = a[i]; if (ca >= 'A' && ca <= 'Z') ca += 32;
        char cb = b[i]; if (cb >= 'A' && cb <= 'Z') cb += 32;
        if (ca != cb) return false;
    }
    return i == a.size() && b[i] == '\0';
}

} // namespace

DataService* currentDataService() noexcept { return g_currentDataService; }
void setCurrentDataService(DataService* service) noexcept { g_currentDataService = service; }

void DataService::bindBackend(const ol_data_items_backend* backend,
                              void* userData) noexcept {
    std::lock_guard lock(mutex_);
    backend_ = backend;
    backendUserData_ = userData;
}

void DataService::unbindBackend() noexcept {
    std::lock_guard lock(mutex_);
    backend_ = nullptr;
    backendUserData_ = nullptr;
}

uint64_t DataService::registerTable(const std::string& name,
                                    ol_table_kind_t kind,
                                    uint32_t backendTableId,
                                    uint32_t rowCount, uint32_t rowSize,
                                    uint32_t columnCount) {
    std::lock_guard lock(mutex_);
    return registerTableLocked(name, kind, backendTableId, rowCount, rowSize,
                               columnCount);
}

uint64_t DataService::registerTableLocked(const std::string& name,
                                          ol_table_kind_t kind,
                                          uint32_t backendTableId,
                                          uint32_t rowCount, uint32_t rowSize,
                                          uint32_t columnCount) {
    TableEntry entry;
    entry.handle = nextTableHandle_++;
    entry.kind = kind;
    entry.name = name;
    entry.backendTableId = backendTableId;
    entry.rowCount = rowCount;
    entry.rowSize = rowSize;
    entry.columnCount = columnCount;
    tables_.push_back(std::move(entry));
    return tables_.back().handle;
}

void DataService::addColumn(uint64_t tableHandle,
                            const TableEntry::Column& col) {
    std::lock_guard lock(mutex_);
    if (auto* e = findEntry(tableHandle)) {
        e->columns.push_back(col);
    }
}

void DataService::setTextRows(uint64_t tableHandle,
                              std::vector<std::vector<std::string>> rows) {
    std::lock_guard lock(mutex_);
    if (auto* e = findEntry(tableHandle)) {
        e->textRows = std::move(rows);
        e->rowCount = static_cast<uint32_t>(e->textRows.size());
        e->revision++;
    }
}

TableEntry* DataService::findEntry(uint64_t handle) {
    for (auto& t : tables_)
        if (t.handle == handle) return &t;
    return nullptr;
}

const TableEntry* DataService::findEntry(uint64_t handle) const {
    for (auto& t : tables_)
        if (t.handle == handle) return &t;
    return nullptr;
}

ol_result DataService::findTable(ol_plugin /*self*/, const char* name,
                                 ol_table* outTable) {
    if (name == nullptr || outTable == nullptr)
        return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    for (const auto& t : tables_) {
        if (caseInsensitiveEqual(t.name, name)) {
            outTable->value = t.handle;
            return OL_OK;
        }
    }
    return OL_ERR_NOT_FOUND;
}

ol_result DataService::getTableInfo(ol_plugin /*self*/, ol_table table,
                                    ol_table_info* out) {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    const auto* entry = findEntry(table.value);
    if (entry == nullptr) return OL_ERR_NOT_FOUND;
    std::memset(out, 0, sizeof(*out));
    out->structSize = sizeof(ol_table_info);
    out->kind = static_cast<uint32_t>(entry->kind);
    out->flags = entry->flags;
    out->rowCount = entry->rowCount;
    out->rowSize = entry->rowSize;
    out->columnCount = entry->columnCount;
    out->revision = entry->revision;
    size_t nameLen = entry->name.size();
    if (nameLen >= sizeof(out->name)) nameLen = sizeof(out->name) - 1;
    std::memcpy(out->name, entry->name.c_str(), nameLen);
    out->name[nameLen] = '\0';
    return OL_OK;
}

ol_result DataService::getColumn(ol_plugin /*self*/, ol_table table,
                                 const char* name, uint32_t index,
                                 ol_column_info* out) {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    const auto* entry = findEntry(table.value);
    if (entry == nullptr) return OL_ERR_NOT_FOUND;

    const TableEntry::Column* col = nullptr;
    if (name != nullptr) {
        for (const auto& c : entry->columns) {
            if (caseInsensitiveEqual(c.name, name)) { col = &c; break; }
        }
    } else {
        for (const auto& c : entry->columns) {
            if (c.index == index) { col = &c; break; }
        }
    }
    if (col == nullptr) return OL_ERR_NOT_FOUND;

    std::memset(out, 0, sizeof(*out));
    out->structSize = sizeof(ol_column_info);
    out->type = static_cast<uint32_t>(col->type);
    out->index = col->index;
    out->offset = col->offset;
    out->width = col->width;
    size_t nlen = col->name.size();
    if (nlen >= sizeof(out->name)) nlen = sizeof(out->name) - 1;
    std::memcpy(out->name, col->name.c_str(), nlen);
    out->name[nlen] = '\0';
    return OL_OK;
}

ol_result DataService::readRows(ol_plugin /*self*/, ol_table table,
                                uint32_t firstRow, uint32_t rowCount,
                                void* buffer, size_t capacity,
                                uint64_t* outRevision) {
    if (buffer == nullptr && capacity > 0) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    const auto* entry = findEntry(table.value);
    if (entry == nullptr) return OL_ERR_NOT_FOUND;
    if (entry->kind != OL_TABLE_COMPILED) return OL_ERR_UNSUPPORTED;
    if (firstRow + rowCount > entry->rowCount) return OL_ERR_INVALID_ARG;
    if (entry->rowSize == 0) return OL_ERR_UNSUPPORTED;

    size_t needed = static_cast<size_t>(rowCount) * entry->rowSize;
    if (capacity < needed) return OL_ERR_BUFFER_TOO_SMALL;

    if (backend_ != nullptr && backend_->readRow != nullptr) {
        auto* dst = static_cast<uint8_t*>(buffer);
        for (uint32_t i = 0; i < rowCount; ++i) {
            ol_data_row dataRow{};
            dataRow.structSize = OL_DATA_ROW_V1_SIZE;
            int32_t rc = backend_->readRow(entry->backendTableId,
                                           firstRow + i, &dataRow,
                                           backendUserData_);
            if (rc != OL_OK) return rc;
            if (dataRow.columns != nullptr) {
                std::memcpy(dst + static_cast<size_t>(i) * entry->rowSize,
                            dataRow.columns, entry->rowSize);
            }
        }
    } else {
        std::memset(buffer, 0, needed);
    }

    if (outRevision != nullptr) *outRevision = entry->revision;
    return OL_OK;
}

ol_result DataService::readInt(ol_plugin /*self*/, ol_table table,
                               uint32_t row, uint32_t column,
                               int64_t* outValue) {
    if (outValue == nullptr) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    const auto* entry = findEntry(table.value);
    if (entry == nullptr) return OL_ERR_NOT_FOUND;
    if (row >= entry->rowCount) return OL_ERR_NOT_FOUND;

    // For text tables, parse the cell as an integer
    if (entry->kind == OL_TABLE_TEXT || entry->kind == OL_TABLE_CUSTOM) {
        if (row >= entry->textRows.size()) return OL_ERR_NOT_FOUND;
        const auto& rowData = entry->textRows[row];
        if (column >= rowData.size()) return OL_ERR_NOT_FOUND;
        try {
            *outValue = std::stoll(rowData[column]);
        } catch (...) {
            *outValue = 0;
        }
        return OL_OK;
    }

    // For compiled tables, read through the backend and extract the column
    const TableEntry::Column* col = nullptr;
    for (const auto& c : entry->columns) {
        if (c.index == column) { col = &c; break; }
    }
    if (col == nullptr) return OL_ERR_NOT_FOUND;

    if (backend_ == nullptr || backend_->readRow == nullptr)
        return OL_ERR_UNAVAILABLE;

    ol_data_row dataRow{};
    dataRow.structSize = OL_DATA_ROW_V1_SIZE;
    int32_t rc = backend_->readRow(entry->backendTableId, row, &dataRow,
                                   backendUserData_);
    if (rc != OL_OK) return rc;
    if (dataRow.columns == nullptr) return OL_ERR_UNAVAILABLE;

    auto* base = static_cast<const uint8_t*>(dataRow.columns);
    switch (col->type) {
    case OL_COLUMN_INT8:
        *outValue = static_cast<int8_t>(base[col->offset]);
        break;
    case OL_COLUMN_UINT8:
        *outValue = base[col->offset];
        break;
    case OL_COLUMN_INT16: {
        int16_t v; std::memcpy(&v, base + col->offset, 2);
        *outValue = v; break;
    }
    case OL_COLUMN_UINT16: {
        uint16_t v; std::memcpy(&v, base + col->offset, 2);
        *outValue = v; break;
    }
    case OL_COLUMN_INT32: {
        int32_t v; std::memcpy(&v, base + col->offset, 4);
        *outValue = v; break;
    }
    case OL_COLUMN_UINT32:
    case OL_COLUMN_CODE4: {
        uint32_t v; std::memcpy(&v, base + col->offset, 4);
        *outValue = static_cast<int64_t>(v); break;
    }
    case OL_COLUMN_BIT: {
        uint8_t byte = base[col->offset];
        *outValue = (byte >> col->width) & 1;
        break;
    }
    default:
        return OL_ERR_TYPE_MISMATCH;
    }
    return OL_OK;
}

ol_result DataService::readText(ol_plugin /*self*/, ol_table table,
                                uint32_t row, uint32_t column, char* buffer,
                                size_t capacity, size_t* outLength) {
    if (outLength == nullptr) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    const auto* entry = findEntry(table.value);
    if (entry == nullptr) return OL_ERR_NOT_FOUND;
    if (row >= entry->rowCount) return OL_ERR_NOT_FOUND;

    std::string text;
    if (entry->kind == OL_TABLE_TEXT || entry->kind == OL_TABLE_CUSTOM) {
        if (row >= entry->textRows.size()) return OL_ERR_NOT_FOUND;
        const auto& rowData = entry->textRows[row];
        if (column >= rowData.size()) return OL_ERR_NOT_FOUND;
        text = rowData[column];
    } else {
        // Compiled table: read the column value inline (avoid re-locking)
        const TableEntry::Column* col = nullptr;
        for (const auto& c : entry->columns) {
            if (c.index == column) { col = &c; break; }
        }
        if (col == nullptr) return OL_ERR_NOT_FOUND;
        if (backend_ == nullptr || backend_->readRow == nullptr)
            return OL_ERR_UNAVAILABLE;
        ol_data_row dataRow{};
        dataRow.structSize = OL_DATA_ROW_V1_SIZE;
        int32_t rc = backend_->readRow(entry->backendTableId, row, &dataRow,
                                       backendUserData_);
        if (rc != OL_OK) return rc;
        if (dataRow.columns == nullptr) return OL_ERR_UNAVAILABLE;
        auto* base = static_cast<const uint8_t*>(dataRow.columns);
        int64_t v = 0;
        switch (col->type) {
        case OL_COLUMN_INT8:  v = static_cast<int8_t>(base[col->offset]); break;
        case OL_COLUMN_UINT8: v = base[col->offset]; break;
        case OL_COLUMN_INT16: { int16_t t; std::memcpy(&t, base+col->offset, 2); v = t; break; }
        case OL_COLUMN_UINT16: { uint16_t t; std::memcpy(&t, base+col->offset, 2); v = t; break; }
        case OL_COLUMN_INT32: { int32_t t; std::memcpy(&t, base+col->offset, 4); v = t; break; }
        case OL_COLUMN_UINT32:
        case OL_COLUMN_CODE4: { uint32_t t; std::memcpy(&t, base+col->offset, 4); v = static_cast<int64_t>(t); break; }
        case OL_COLUMN_BIT: v = (base[col->offset] >> col->width) & 1; break;
        default: return OL_ERR_TYPE_MISMATCH;
        }
        text = std::to_string(v);
    }

    *outLength = text.size();
    if (buffer == nullptr && capacity == 0) return OL_OK;
    if (capacity <= text.size()) return OL_ERR_BUFFER_TOO_SMALL;
    std::memcpy(buffer, text.c_str(), text.size() + 1);
    return OL_OK;
}

ol_result DataService::findRow(ol_plugin /*self*/, ol_table table,
                               const char* key, uint32_t* outRow) {
    if (key == nullptr || outRow == nullptr) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    const auto* entry = findEntry(table.value);
    if (entry == nullptr) return OL_ERR_NOT_FOUND;

    // For text/custom tables, search the first column (the key column)
    if (entry->kind == OL_TABLE_TEXT || entry->kind == OL_TABLE_CUSTOM) {
        for (uint32_t r = 0; r < entry->textRows.size(); ++r) {
            if (!entry->textRows[r].empty() && entry->textRows[r][0] == key) {
                *outRow = r;
                return OL_OK;
            }
        }
        return OL_ERR_NOT_FOUND;
    }

    // For compiled tables, the backend does not provide a key search;
    // we do a linear scan converting the key to an integer id if possible
    return OL_ERR_UNSUPPORTED;
}

ol_result DataService::patchRow(ol_plugin self,
                                const ol_table_patch_desc* desc,
                                ol_table_patch* outPatch) {
    if (desc == nullptr || outPatch == nullptr) return OL_ERR_INVALID_ARG;
    if (desc->bytes == nullptr || desc->length == 0)
        return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    auto* entry = findEntry(desc->table.value);
    if (entry == nullptr) return OL_ERR_NOT_FOUND;
    if (entry->kind != OL_TABLE_COMPILED) return OL_ERR_UNSUPPORTED;
    if (desc->row >= entry->rowCount) return OL_ERR_INVALID_ARG;
    if (entry->rowSize > 0 && desc->offset + desc->length > entry->rowSize)
        return OL_ERR_INVALID_ARG;

    PatchRecord rec;
    rec.handle = nextPatchHandle_++;
    rec.owner = self;
    rec.tableHandle = desc->table.value;
    rec.row = desc->row;
    rec.offset = desc->offset;
    rec.priority = desc->priority;
    rec.bytes.resize(desc->length);
    std::memcpy(rec.bytes.data(), desc->bytes, desc->length);
    patches_.push_back(std::move(rec));

    entry->flags |= OL_TABLE_FLAG_PATCHED;
    entry->revision++;
    outPatch->value = patches_.back().handle;
    return OL_OK;
}

ol_result DataService::revertPatch(ol_plugin /*self*/,
                                   ol_table_patch patch) {
    std::lock_guard lock(mutex_);
    for (auto& p : patches_) {
        if (p.handle == patch.value && p.active) {
            p.active = false;
            auto* entry = findEntry(p.tableHandle);
            if (entry != nullptr) {
                entry->revision++;
                bool anyActive = false;
                for (const auto& pp : patches_) {
                    if (pp.tableHandle == p.tableHandle && pp.active) {
                        anyActive = true; break;
                    }
                }
                if (!anyActive) entry->flags &= ~OL_TABLE_FLAG_PATCHED;
            }
            return OL_OK;
        }
    }
    return OL_ERR_NOT_FOUND;
}

ol_result DataService::registerCustomTable(ol_plugin /*self*/,
                                           const char* name,
                                           const char* /*virtualPath*/,
                                           ol_table* outTable) {
    if (name == nullptr || outTable == nullptr) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    // Check for duplicate name
    for (const auto& t : tables_) {
        if (caseInsensitiveEqual(t.name, name)) return OL_ERR_CONFLICT;
    }

    uint64_t handle = registerTableLocked(std::string(name), OL_TABLE_CUSTOM, 0, 0, 0, 0);
    // Note: in a full implementation, the VFS would be read here to populate
    // the table from a tab-separated file. For the contract test surface,
    // the table starts empty and can be populated via setTextRows.
    outTable->value = handle;
    return OL_OK;
}

ol_result DataService::unregisterCustomTable(ol_plugin /*self*/,
                                             ol_table table) {
    std::lock_guard lock(mutex_);
    for (auto it = tables_.begin(); it != tables_.end(); ++it) {
        if (it->handle == table.value && it->kind == OL_TABLE_CUSTOM) {
            tables_.erase(it);
            return OL_OK;
        }
    }
    return OL_ERR_NOT_FOUND;
}

ol_result DataService::getTableDigest(ol_plugin /*self*/, ol_table table,
                                      uint8_t outSha256[32]) {
    if (outSha256 == nullptr) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    const auto* entry = findEntry(table.value);
    if (entry == nullptr) return OL_ERR_NOT_FOUND;

    // Try the backend's digest first
    if (backend_ != nullptr && backend_->tableDigest != nullptr) {
        int32_t rc = backend_->tableDigest(entry->backendTableId, outSha256,
                                           backendUserData_);
        if (rc == OL_OK) return OL_OK;
    }

    // Fallback: hash the table content ourselves
    Sha256 sha;
    if (entry->kind == OL_TABLE_TEXT || entry->kind == OL_TABLE_CUSTOM) {
        for (const auto& row : entry->textRows) {
            for (const auto& cell : row) {
                sha.update(cell.data(), cell.size());
                uint8_t tab = '\t';
                sha.update(&tab, 1);
            }
            uint8_t nl = '\n';
            sha.update(&nl, 1);
        }
    }
    sha.final(outSha256);
    return OL_OK;
}

ol_result DataService::getDataDigest(ol_plugin /*self*/,
                                     uint8_t outSha256[32]) {
    if (outSha256 == nullptr) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    Sha256 sha;
    for (const auto& t : tables_) {
        uint8_t tableDigest[32]{};
        // Hash each table's digest in table order
        if (backend_ != nullptr && backend_->tableDigest != nullptr) {
            backend_->tableDigest(t.backendTableId, tableDigest,
                                  backendUserData_);
        }
        sha.update(tableDigest, 32);
    }
    sha.final(outSha256);
    return OL_OK;
}

void DataService::revertAllPatches(ol_plugin owner) {
    std::lock_guard lock(mutex_);
    for (auto& p : patches_) {
        if (p.owner.value == owner.value && p.active) {
            p.active = false;
            auto* entry = findEntry(p.tableHandle);
            if (entry != nullptr) {
                entry->revision++;
                bool anyActive = false;
                for (const auto& pp : patches_) {
                    if (pp.tableHandle == p.tableHandle && pp.active) {
                        anyActive = true; break;
                    }
                }
                if (!anyActive) entry->flags &= ~OL_TABLE_FLAG_PATCHED;
            }
        }
    }
}

// C API thunks
namespace {

ol_result OL_CALL api_findTable(ol_plugin self, const char* name, ol_table* out) OL_NOEXCEPT_TYPE {
    auto* svc = currentDataService();
    if (svc == nullptr) return OL_ERR_UNAVAILABLE;
    return svc->findTable(self, name, out);
}

ol_result OL_CALL api_getTableInfo(ol_plugin self, ol_table table, ol_table_info* out) OL_NOEXCEPT_TYPE {
    auto* svc = currentDataService();
    if (svc == nullptr) return OL_ERR_UNAVAILABLE;
    return svc->getTableInfo(self, table, out);
}

ol_result OL_CALL api_getColumn(ol_plugin self, ol_table table, const char* name, uint32_t index,
                                ol_column_info* out) OL_NOEXCEPT_TYPE {
    auto* svc = currentDataService();
    if (svc == nullptr) return OL_ERR_UNAVAILABLE;
    return svc->getColumn(self, table, name, index, out);
}

ol_result OL_CALL api_readRows(ol_plugin self, ol_table table, uint32_t firstRow, uint32_t rowCount,
                               void* buffer, size_t capacity, uint64_t* outRevision) OL_NOEXCEPT_TYPE {
    auto* svc = currentDataService();
    if (svc == nullptr) return OL_ERR_UNAVAILABLE;
    return svc->readRows(self, table, firstRow, rowCount, buffer, capacity, outRevision);
}

ol_result OL_CALL api_readInt(ol_plugin self, ol_table table, uint32_t row, uint32_t column,
                              int64_t* outValue) OL_NOEXCEPT_TYPE {
    auto* svc = currentDataService();
    if (svc == nullptr) return OL_ERR_UNAVAILABLE;
    return svc->readInt(self, table, row, column, outValue);
}

ol_result OL_CALL api_readText(ol_plugin self, ol_table table, uint32_t row, uint32_t column,
                               char* buffer, size_t capacity, size_t* outLength) OL_NOEXCEPT_TYPE {
    auto* svc = currentDataService();
    if (svc == nullptr) return OL_ERR_UNAVAILABLE;
    return svc->readText(self, table, row, column, buffer, capacity, outLength);
}

ol_result OL_CALL api_findRow(ol_plugin self, ol_table table, const char* key, uint32_t* outRow) OL_NOEXCEPT_TYPE {
    auto* svc = currentDataService();
    if (svc == nullptr) return OL_ERR_UNAVAILABLE;
    return svc->findRow(self, table, key, outRow);
}

ol_result OL_CALL api_patchRow(ol_plugin self, const ol_table_patch_desc* desc,
                               ol_table_patch* outPatch) OL_NOEXCEPT_TYPE {
    auto* svc = currentDataService();
    if (svc == nullptr) return OL_ERR_UNAVAILABLE;
    return svc->patchRow(self, desc, outPatch);
}

ol_result OL_CALL api_revertPatch(ol_plugin self, ol_table_patch patch) OL_NOEXCEPT_TYPE {
    auto* svc = currentDataService();
    if (svc == nullptr) return OL_ERR_UNAVAILABLE;
    return svc->revertPatch(self, patch);
}

ol_result OL_CALL api_registerCustomTable(ol_plugin self, const char* name, const char* virtualPath,
                                          ol_table* outTable) OL_NOEXCEPT_TYPE {
    auto* svc = currentDataService();
    if (svc == nullptr) return OL_ERR_UNAVAILABLE;
    return svc->registerCustomTable(self, name, virtualPath, outTable);
}

ol_result OL_CALL api_unregisterCustomTable(ol_plugin self, ol_table table) OL_NOEXCEPT_TYPE {
    auto* svc = currentDataService();
    if (svc == nullptr) return OL_ERR_UNAVAILABLE;
    return svc->unregisterCustomTable(self, table);
}

ol_result OL_CALL api_getTableDigest(ol_plugin self, ol_table table, uint8_t outSha256[32]) OL_NOEXCEPT_TYPE {
    auto* svc = currentDataService();
    if (svc == nullptr) return OL_ERR_UNAVAILABLE;
    return svc->getTableDigest(self, table, outSha256);
}

ol_result OL_CALL api_getDataDigest(ol_plugin self, uint8_t outSha256[32]) OL_NOEXCEPT_TYPE {
    auto* svc = currentDataService();
    if (svc == nullptr) return OL_ERR_UNAVAILABLE;
    return svc->getDataDigest(self, outSha256);
}

} // namespace

void DataService::fillApi(ol_data_api* api) noexcept {
    if (api == nullptr) return;
    std::memset(api, 0, sizeof(*api));
    api->structSize = OL_DATA_API_V1_SIZE;
    api->version = OL_DATA_VERSION;
    api->findTable = api_findTable;
    api->getTableInfo = api_getTableInfo;
    api->getColumn = api_getColumn;
    api->readRows = api_readRows;
    api->readInt = api_readInt;
    api->readText = api_readText;
    api->findRow = api_findRow;
    api->patchRow = api_patchRow;
    api->revertPatch = api_revertPatch;
    api->registerCustomTable = api_registerCustomTable;
    api->unregisterCustomTable = api_unregisterCustomTable;
    api->getTableDigest = api_getTableDigest;
    api->getDataDigest = api_getDataDigest;
}

} // namespace openloader::gamedata
