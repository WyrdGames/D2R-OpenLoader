/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include <openloader/gamedata/v1/data_service.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <string>

namespace openloader::gamedata::v1 {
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


namespace {

// Output-struct convention (api.h, rule 1): the caller's structSize is the
// size of its buffer; it must at least hold structSize itself.
bool outSizeOk(const void* out) noexcept {
    uint32_t callerSize = 0;
    std::memcpy(&callerSize, out, sizeof(callerSize));
    return callerSize >= sizeof(uint32_t);
}

// Copy min(callerSize, sizeof(T)) bytes of `full` into `out` and store the
// number of bytes written back into out->structSize.
template <class T>
void copyOut(T* out, const T& full) noexcept {
    uint32_t callerSize = 0;
    std::memcpy(&callerSize, out, sizeof(callerSize));
    const uint32_t n = std::min<uint32_t>(callerSize, static_cast<uint32_t>(sizeof(T)));
    std::memcpy(out, &full, n);
    std::memcpy(out, &n, sizeof(n));
}

template <size_t N>
void copyName(char (&dst)[N], const std::string& src) noexcept {
    const size_t len = std::min(src.size(), N - 1);
    std::memcpy(dst, src.data(), len);
    dst[len] = '\0';
}

const TableEntry::Column* columnByIndex(const TableEntry& e, uint32_t index) {
    for (const auto& c : e.columns)
        if (c.index == index) return &c;
    return nullptr;
}

bool isTextKind(ol_table_kind_t kind) {
    return kind == OL_TABLE_TEXT || kind == OL_TABLE_CUSTOM;
}

// Decode one numeric cell from a full row buffer of rowSize bytes.
ol_result decodeColumn(const TableEntry::Column& col, const uint8_t* row,
                       uint32_t rowSize, int64_t* outValue) {
    uint32_t bytes = 0;
    switch (col.type) {
    case OL_COLUMN_INT8: case OL_COLUMN_UINT8: case OL_COLUMN_BIT: bytes = 1; break;
    case OL_COLUMN_INT16: case OL_COLUMN_UINT16: bytes = 2; break;
    case OL_COLUMN_INT32: case OL_COLUMN_UINT32: case OL_COLUMN_CODE4:
    case OL_COLUMN_STRING_ID: bytes = 4; break;
    default: return OL_ERR_TYPE_MISMATCH;
    }
    if (static_cast<uint64_t>(col.offset) + bytes > rowSize) return OL_ERR_INTERNAL;
    const uint8_t* p = row + col.offset;
    switch (col.type) {
    case OL_COLUMN_INT8: *outValue = static_cast<int8_t>(*p); break;
    case OL_COLUMN_UINT8: *outValue = *p; break;
    case OL_COLUMN_BIT:
        if (col.width >= 8) return OL_ERR_INTERNAL;
        *outValue = (*p >> col.width) & 1;
        break;
    case OL_COLUMN_INT16: { int16_t v; std::memcpy(&v, p, 2); *outValue = v; break; }
    case OL_COLUMN_UINT16: { uint16_t v; std::memcpy(&v, p, 2); *outValue = v; break; }
    case OL_COLUMN_INT32: { int32_t v; std::memcpy(&v, p, 4); *outValue = v; break; }
    default: { uint32_t v; std::memcpy(&v, p, 4); *outValue = static_cast<int64_t>(v); break; }
    }
    return OL_OK;
}

void hashTextRows(Sha256& sha, const TableEntry& e) {
    for (const auto& row : e.textRows) {
        for (const auto& cell : row) {
            sha.update(cell.data(), cell.size());
            const uint8_t tab = '\t';
            sha.update(&tab, 1);
        }
        const uint8_t nl = '\n';
        sha.update(&nl, 1);
    }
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

ol_result DataService::snapshotLocked(uint64_t tableHandle,
                                      ReadSnapshot& out) const {
    const auto* entry = findEntry(tableHandle);
    if (entry == nullptr) return OL_ERR_NOT_FOUND;
    out.backend = backend_;
    out.userData = backendUserData_;
    out.entry = *entry;
    out.patches.clear();
    for (const auto& p : patches_)
        if (p.active && p.tableHandle == tableHandle) out.patches.push_back(p);
    // Apply order: ascending priority, ties in creation order, so the
    // higher priority (or, on a tie, the later patch) is written last and wins.
    std::stable_sort(out.patches.begin(), out.patches.end(),
                     [](const PatchRecord& a, const PatchRecord& b) {
                         return a.priority < b.priority;
                     });
    return OL_OK;
}

// Read one compiled row through the backend into dst (rowSize bytes) and
// overlay the snapshot's patches. Called without mutex_ held.
ol_result DataService::readPatchedRow(const ReadSnapshot& snap, uint32_t row,
                                      uint8_t* dst) {
    const auto* b = snap.backend;
    if (b == nullptr || b->readRow == nullptr) return OL_ERR_UNAVAILABLE;
    ol_data_row dataRow{};
    dataRow.structSize = OL_DATA_ROW_V1_SIZE;
    const int32_t rc = b->readRow(snap.entry.backendTableId, row, &dataRow,
                                  snap.userData);
    if (rc != OL_OK) return rc;
    if (dataRow.columns == nullptr) return OL_ERR_UNAVAILABLE;
    const uint32_t rowSize = snap.entry.rowSize;
    std::memcpy(dst, dataRow.columns, rowSize);
    for (const auto& p : snap.patches) {
        if (p.row != row) continue;
        // patchRow validated offset + length <= rowSize.
        std::memcpy(dst + p.offset, p.bytes.data(), p.bytes.size());
    }
    return OL_OK;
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
    if (!outSizeOk(out)) return OL_ERR_BAD_STRUCT_SIZE;
    ol_table_info full{};
    {
        std::lock_guard lock(mutex_);
        const auto* entry = findEntry(table.value);
        if (entry == nullptr) return OL_ERR_NOT_FOUND;
        full.kind = static_cast<uint32_t>(entry->kind);
        full.flags = entry->flags;
        full.rowCount = entry->rowCount;
        full.rowSize = entry->rowSize;
        full.columnCount = entry->columnCount;
        full.revision = entry->revision;
        copyName(full.name, entry->name);
    }
    copyOut(out, full);
    return OL_OK;
}

ol_result DataService::getColumn(ol_plugin /*self*/, ol_table table,
                                 const char* name, uint32_t index,
                                 ol_column_info* out) {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    if (!outSizeOk(out)) return OL_ERR_BAD_STRUCT_SIZE;
    ol_column_info full{};
    {
        std::lock_guard lock(mutex_);
        const auto* entry = findEntry(table.value);
        if (entry == nullptr) return OL_ERR_NOT_FOUND;

        const TableEntry::Column* col = nullptr;
        if (name != nullptr) {
            for (const auto& c : entry->columns) {
                if (caseInsensitiveEqual(c.name, name)) { col = &c; break; }
            }
        } else {
            col = columnByIndex(*entry, index);
        }
        if (col == nullptr) return OL_ERR_NOT_FOUND;

        full.type = static_cast<uint32_t>(col->type);
        full.index = col->index;
        full.offset = col->offset;
        full.width = col->width;
        copyName(full.name, col->name);
    }
    copyOut(out, full);
    return OL_OK;
}

ol_result DataService::readRows(ol_plugin /*self*/, ol_table table,
                                uint32_t firstRow, uint32_t rowCount,
                                void* buffer, size_t capacity,
                                uint64_t* outRevision) {
    if (buffer == nullptr && capacity > 0) return OL_ERR_INVALID_ARG;
    ReadSnapshot snap;
    {
        std::lock_guard lock(mutex_);
        const ol_result rc = snapshotLocked(table.value, snap);
        if (rc != OL_OK) return rc;
    }
    const TableEntry& entry = snap.entry;
    if (entry.kind != OL_TABLE_COMPILED) return OL_ERR_UNSUPPORTED;
    if (static_cast<uint64_t>(firstRow) + rowCount > entry.rowCount)
        return OL_ERR_INVALID_ARG;
    if (entry.rowSize == 0) return OL_ERR_UNSUPPORTED;

    const uint64_t needed = static_cast<uint64_t>(rowCount) * entry.rowSize;
    if (capacity < needed) return OL_ERR_BUFFER_TOO_SMALL;
    if (rowCount == 0) {
        if (outRevision != nullptr) *outRevision = entry.revision;
        return OL_OK;
    }

    // Stage into a scratch buffer so a failed row leaves the caller's buffer
    // untouched.
    std::vector<uint8_t> staged(static_cast<size_t>(needed));
    for (uint32_t i = 0; i < rowCount; ++i) {
        const ol_result rc = readPatchedRow(
            snap, firstRow + i, staged.data() + static_cast<size_t>(i) * entry.rowSize);
        if (rc != OL_OK) return rc;
    }
    std::memcpy(buffer, staged.data(), staged.size());
    if (outRevision != nullptr) *outRevision = entry.revision;
    return OL_OK;
}

ol_result DataService::readInt(ol_plugin /*self*/, ol_table table,
                               uint32_t row, uint32_t column,
                               int64_t* outValue) {
    if (outValue == nullptr) return OL_ERR_INVALID_ARG;
    ReadSnapshot snap;
    {
        std::lock_guard lock(mutex_);
        const auto* entry = findEntry(table.value);
        if (entry == nullptr) return OL_ERR_NOT_FOUND;
        if (row >= entry->rowCount) return OL_ERR_NOT_FOUND;

        // Text tables: parse the cell as a decimal integer.
        if (isTextKind(entry->kind)) {
            if (row >= entry->textRows.size()) return OL_ERR_NOT_FOUND;
            const auto& rowData = entry->textRows[row];
            if (column >= rowData.size()) return OL_ERR_NOT_FOUND;
            const std::string& cell = rowData[column];
            if (cell.empty()) return OL_ERR_TYPE_MISMATCH;
            char* end = nullptr;
            errno = 0;
            const long long v = std::strtoll(cell.c_str(), &end, 10);
            if (errno != 0 || end == nullptr || *end != '\0')
                return OL_ERR_TYPE_MISMATCH;
            *outValue = static_cast<int64_t>(v);
            return OL_OK;
        }
        const ol_result rc = snapshotLocked(table.value, snap);
        if (rc != OL_OK) return rc;
    }

    const auto* col = columnByIndex(snap.entry, column);
    if (col == nullptr) return OL_ERR_NOT_FOUND;
    if (snap.entry.rowSize == 0) return OL_ERR_UNSUPPORTED;
    std::vector<uint8_t> rowBuf(snap.entry.rowSize);
    const ol_result rc = readPatchedRow(snap, row, rowBuf.data());
    if (rc != OL_OK) return rc;
    return decodeColumn(*col, rowBuf.data(), snap.entry.rowSize, outValue);
}

ol_result DataService::readText(ol_plugin self, ol_table table,
                                uint32_t row, uint32_t column, char* buffer,
                                size_t capacity, size_t* outLength) {
    if (outLength == nullptr) return OL_ERR_INVALID_ARG;
    if (buffer == nullptr && capacity > 0) return OL_ERR_INVALID_ARG;

    std::string text;
    bool isText = false;
    {
        std::lock_guard lock(mutex_);
        const auto* entry = findEntry(table.value);
        if (entry == nullptr) return OL_ERR_NOT_FOUND;
        if (row >= entry->rowCount) return OL_ERR_NOT_FOUND;
        if (isTextKind(entry->kind)) {
            if (row >= entry->textRows.size()) return OL_ERR_NOT_FOUND;
            const auto& rowData = entry->textRows[row];
            if (column >= rowData.size()) return OL_ERR_NOT_FOUND;
            text = rowData[column];
            isText = true;
        }
    }
    if (!isText) {
        // Compiled table: the patched numeric value, in decimal.
        int64_t v = 0;
        const ol_result rc = readInt(self, table, row, column, &v);
        if (rc != OL_OK) return rc;
        text = std::to_string(v);
    }

    *outLength = text.size();
    if (buffer == nullptr) return OL_OK; // size query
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

    // Text/custom tables: the first column is the key column.
    if (isTextKind(entry->kind)) {
        for (uint32_t r = 0; r < entry->textRows.size(); ++r) {
            if (!entry->textRows[r].empty() && entry->textRows[r][0] == key) {
                *outRow = r;
                return OL_OK;
            }
        }
        return OL_ERR_NOT_FOUND;
    }

    // Compiled tables: the backend exposes no key index.
    return OL_ERR_UNSUPPORTED;
}

ol_result DataService::patchRow(ol_plugin self,
                                const ol_table_patch_desc* desc,
                                ol_table_patch* outPatch) {
    if (desc == nullptr || outPatch == nullptr) return OL_ERR_INVALID_ARG;
    if (desc->structSize < OL_TABLE_PATCH_DESC_V1_SIZE)
        return OL_ERR_BAD_STRUCT_SIZE;
    if (desc->bytes == nullptr || desc->length == 0)
        return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    auto* entry = findEntry(desc->table.value);
    if (entry == nullptr) return OL_ERR_NOT_FOUND;
    if (entry->kind != OL_TABLE_COMPILED) return OL_ERR_UNSUPPORTED;
    if (entry->rowSize == 0) return OL_ERR_UNSUPPORTED;
    if (desc->row >= entry->rowCount) return OL_ERR_INVALID_ARG;
    if (static_cast<uint64_t>(desc->offset) + desc->length > entry->rowSize)
        return OL_ERR_INVALID_ARG;

    PatchRecord rec;
    rec.handle = nextPatchHandle_++;
    rec.owner = self;
    rec.tableHandle = desc->table.value;
    rec.row = desc->row;
    rec.offset = desc->offset;
    rec.priority = desc->priority;
    rec.bytes.assign(static_cast<const uint8_t*>(desc->bytes),
                     static_cast<const uint8_t*>(desc->bytes) + desc->length);
    patches_.push_back(std::move(rec));

    entry->flags |= OL_TABLE_FLAG_PATCHED;
    entry->revision++;
    outPatch->value = patches_.back().handle;
    return OL_OK;
}

void DataService::deactivatePatchLocked(PatchRecord& patch) {
    patch.active = false;
    auto* entry = findEntry(patch.tableHandle);
    if (entry == nullptr) return;
    entry->revision++;
    for (const auto& p : patches_)
        if (p.tableHandle == patch.tableHandle && p.active) return;
    entry->flags &= ~OL_TABLE_FLAG_PATCHED;
}

ol_result DataService::revertPatch(ol_plugin self, ol_table_patch patch) {
    std::lock_guard lock(mutex_);
    for (auto& p : patches_) {
        if (p.handle == patch.value && p.active) {
            if (p.owner.value != self.value) return OL_ERR_DENIED;
            deactivatePatchLocked(p);
            return OL_OK;
        }
    }
    return OL_ERR_NOT_FOUND;
}

ol_result DataService::registerCustomTable(ol_plugin self,
                                           const char* name,
                                           const char* /*virtualPath*/,
                                           ol_table* outTable) {
    if (name == nullptr || name[0] == '\0' || outTable == nullptr)
        return OL_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    for (const auto& t : tables_) {
        if (caseInsensitiveEqual(t.name, name)) return OL_ERR_CONFLICT;
    }

    // The table starts empty; the VFS loader fills it through setTextRows.
    const uint64_t handle =
        registerTableLocked(std::string(name), OL_TABLE_CUSTOM, 0, 0, 0, 0);
    tables_.back().owner = self.value;
    outTable->value = handle;
    return OL_OK;
}

ol_result DataService::unregisterCustomTable(ol_plugin self,
                                             ol_table table) {
    std::lock_guard lock(mutex_);
    for (auto it = tables_.begin(); it != tables_.end(); ++it) {
        if (it->handle != table.value) continue;
        if (it->kind != OL_TABLE_CUSTOM) return OL_ERR_DENIED;
        if (it->owner != self.value) return OL_ERR_DENIED;
        tables_.erase(it);
        return OL_OK;
    }
    return OL_ERR_NOT_FOUND;
}

// Digest of one table snapshot. Called without mutex_ held.
ol_result DataService::digestOf(const ReadSnapshot& snap,
                                uint8_t outSha256[32]) const {
    if (isTextKind(snap.entry.kind)) {
        Sha256 sha;
        hashTextRows(sha, snap.entry);
        sha.final(outSha256);
        return OL_OK;
    }
    const auto* b = snap.backend;
    if (b == nullptr || b->tableDigest == nullptr) return OL_ERR_UNAVAILABLE;
    uint8_t base[32]{};
    const int32_t rc = b->tableDigest(snap.entry.backendTableId, base, snap.userData);
    if (rc != OL_OK) return rc;
    if (snap.patches.empty()) {
        std::memcpy(outSha256, base, 32);
        return OL_OK;
    }
    // Patched: fold the active overlays (apply order) into the digest so it
    // follows the table's current content.
    Sha256 sha;
    sha.update(base, sizeof(base));
    for (const auto& p : snap.patches) {
        const uint32_t hdr[3] = {p.row, p.offset, static_cast<uint32_t>(p.bytes.size())};
        sha.update(hdr, sizeof(hdr));
        sha.update(p.bytes.data(), p.bytes.size());
    }
    sha.final(outSha256);
    return OL_OK;
}

ol_result DataService::getTableDigest(ol_plugin /*self*/, ol_table table,
                                      uint8_t outSha256[32]) {
    if (outSha256 == nullptr) return OL_ERR_INVALID_ARG;
    ReadSnapshot snap;
    {
        std::lock_guard lock(mutex_);
        const ol_result rc = snapshotLocked(table.value, snap);
        if (rc != OL_OK) return rc;
    }
    return digestOf(snap, outSha256);
}

ol_result DataService::getDataDigest(ol_plugin /*self*/,
                                     uint8_t outSha256[32]) {
    if (outSha256 == nullptr) return OL_ERR_INVALID_ARG;
    // The join manifest covers the game's tables (compiled and text), not
    // plugin custom tables.
    std::vector<ReadSnapshot> snaps;
    {
        std::lock_guard lock(mutex_);
        for (const auto& t : tables_) {
            if (t.kind == OL_TABLE_CUSTOM) continue;
            snaps.emplace_back();
            const ol_result rc = snapshotLocked(t.handle, snaps.back());
            if (rc != OL_OK) return rc;
        }
    }
    Sha256 sha;
    for (const auto& s : snaps) {
        uint8_t tableDigest[32]{};
        const ol_result rc = digestOf(s, tableDigest);
        if (rc != OL_OK) return rc;
        sha.update(tableDigest, sizeof(tableDigest));
    }
    sha.final(outSha256);
    return OL_OK;
}

void DataService::revertAllPatches(ol_plugin owner) {
    std::lock_guard lock(mutex_);
    for (auto& p : patches_) {
        if (p.owner.value == owner.value && p.active) deactivatePatchLocked(p);
    }
}

// C API thunks: never let an exception (allocation failure) cross the ABI.
namespace {

template <class Fn>
ol_result guarded(Fn&& fn) noexcept {
    auto* svc = currentDataService();
    if (svc == nullptr) return OL_ERR_UNAVAILABLE;
    try {
        return fn(*svc);
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
}

ol_result OL_CALL api_findTable(ol_plugin self, const char* name, ol_table* out) OL_NOEXCEPT_TYPE {
    return guarded([&](DataService& s) { return s.findTable(self, name, out); });
}

ol_result OL_CALL api_getTableInfo(ol_plugin self, ol_table table, ol_table_info* out) OL_NOEXCEPT_TYPE {
    return guarded([&](DataService& s) { return s.getTableInfo(self, table, out); });
}

ol_result OL_CALL api_getColumn(ol_plugin self, ol_table table, const char* name, uint32_t index,
                                ol_column_info* out) OL_NOEXCEPT_TYPE {
    return guarded([&](DataService& s) { return s.getColumn(self, table, name, index, out); });
}

ol_result OL_CALL api_readRows(ol_plugin self, ol_table table, uint32_t firstRow, uint32_t rowCount,
                               void* buffer, size_t capacity, uint64_t* outRevision) OL_NOEXCEPT_TYPE {
    return guarded([&](DataService& s) {
        return s.readRows(self, table, firstRow, rowCount, buffer, capacity, outRevision);
    });
}

ol_result OL_CALL api_readInt(ol_plugin self, ol_table table, uint32_t row, uint32_t column,
                              int64_t* outValue) OL_NOEXCEPT_TYPE {
    return guarded([&](DataService& s) { return s.readInt(self, table, row, column, outValue); });
}

ol_result OL_CALL api_readText(ol_plugin self, ol_table table, uint32_t row, uint32_t column,
                               char* buffer, size_t capacity, size_t* outLength) OL_NOEXCEPT_TYPE {
    return guarded([&](DataService& s) {
        return s.readText(self, table, row, column, buffer, capacity, outLength);
    });
}

ol_result OL_CALL api_findRow(ol_plugin self, ol_table table, const char* key, uint32_t* outRow) OL_NOEXCEPT_TYPE {
    return guarded([&](DataService& s) { return s.findRow(self, table, key, outRow); });
}

ol_result OL_CALL api_patchRow(ol_plugin self, const ol_table_patch_desc* desc,
                               ol_table_patch* outPatch) OL_NOEXCEPT_TYPE {
    return guarded([&](DataService& s) { return s.patchRow(self, desc, outPatch); });
}

ol_result OL_CALL api_revertPatch(ol_plugin self, ol_table_patch patch) OL_NOEXCEPT_TYPE {
    return guarded([&](DataService& s) { return s.revertPatch(self, patch); });
}

ol_result OL_CALL api_registerCustomTable(ol_plugin self, const char* name, const char* virtualPath,
                                          ol_table* outTable) OL_NOEXCEPT_TYPE {
    return guarded([&](DataService& s) { return s.registerCustomTable(self, name, virtualPath, outTable); });
}

ol_result OL_CALL api_unregisterCustomTable(ol_plugin self, ol_table table) OL_NOEXCEPT_TYPE {
    return guarded([&](DataService& s) { return s.unregisterCustomTable(self, table); });
}

ol_result OL_CALL api_getTableDigest(ol_plugin self, ol_table table, uint8_t outSha256[32]) OL_NOEXCEPT_TYPE {
    return guarded([&](DataService& s) { return s.getTableDigest(self, table, outSha256); });
}

ol_result OL_CALL api_getDataDigest(ol_plugin self, uint8_t outSha256[32]) OL_NOEXCEPT_TYPE {
    return guarded([&](DataService& s) { return s.getDataDigest(self, outSha256); });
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

} // namespace openloader::gamedata::v1
