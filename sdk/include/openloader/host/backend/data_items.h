/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2026 WyrdGames / D2R-OpenLoader contributors
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

/*
 * <openloader/host/backend/data_items.h> - host backend: data tables and items
 * (optional).
 *
 * The host supplies this backend to give the core copy-out reads of data
 * tables, item records, game-rule lookups and encounter data. When absent the
 * core answers OL_ERR_UNSUPPORTED for client_world.h data and item queries.
 *
 * Every read function produces a snapshot: the data is copied into the
 * caller's buffer and is valid after the call returns. Write functions apply
 * during OL_PHASE_ATTACH or on the game thread.
 *
 * Threading: read functions are ANY. Write functions (applyRowPatch) are
 * game-thread or attach-phase only.
 */

#ifndef OPENLOADER_SDK_HOST_BACKEND_DATA_ITEMS_H
#define OPENLOADER_SDK_HOST_BACKEND_DATA_ITEMS_H

#include <openloader/host/attach.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A data-table row, as copied out by the host. The host's format is opaque;
 * the core reads fields by column index (client_world.h column metadata). */
typedef struct ol_data_row {
    uint32_t structSize;
    uint32_t tableId;
    uint32_t rowIndex;
    uint32_t columnCount;
    const void* columns; /* array of column values, host-defined layout */
} ol_data_row;

#define OL_DATA_ROW_V1_SIZE \
    ((uint32_t)(offsetof(ol_data_row, columns) + sizeof(const void*)))

/* Read one row (copy-out). Returns OL_OK and fills *out, or
 * OL_ERR_NOT_FOUND. ANY thread. */
typedef int32_t (OL_CALL *ol_data_read_row_fn)(
    uint32_t tableId, uint32_t rowIndex, ol_data_row* out,
    void* userData) OL_NOEXCEPT_TYPE;

/* Row count for a table. OL_ERR_NOT_FOUND for unknown tables. */
typedef int32_t (OL_CALL *ol_data_row_count_fn)(
    uint32_t tableId, uint32_t* outCount,
    void* userData) OL_NOEXCEPT_TYPE;

/* Table digest (SHA-256 of the table's contents). Used for the EXCEL_TABLE
 * group of the join manifest. OL_ERR_NOT_FOUND for unknown tables. */
typedef int32_t (OL_CALL *ol_data_table_digest_fn)(
    uint32_t tableId, uint8_t outSha256[32],
    void* userData) OL_NOEXCEPT_TYPE;

/* Item lookup by unit id. Returns OL_OK and fills `buffer` up to
 * `capacity` bytes with a copy of the item record, setting *outSize to the
 * total record size. OL_ERR_NOT_FOUND when no such item. */
typedef int32_t (OL_CALL *ol_data_read_item_fn)(
    uint32_t unitId, void* buffer, uint32_t capacity,
    uint32_t* outSize, void* userData) OL_NOEXCEPT_TYPE;

/* Game-rule value lookup by rule id. */
typedef int32_t (OL_CALL *ol_data_game_rule_fn)(
    uint32_t ruleId, int32_t* outValue,
    void* userData) OL_NOEXCEPT_TYPE;

typedef struct ol_data_items_backend {
    uint32_t structSize;
    uint32_t reserved; /* must be 0 */
    ol_data_read_row_fn readRow;         /* NULL = unavailable */
    ol_data_row_count_fn rowCount;       /* NULL = unavailable */
    ol_data_table_digest_fn tableDigest; /* NULL = unavailable */
    ol_data_read_item_fn readItem;       /* NULL = unavailable */
    ol_data_game_rule_fn gameRule;        /* NULL = unavailable */
} ol_data_items_backend;

#define OL_DATA_ITEMS_BACKEND_V1_SIZE \
    ((uint32_t)(offsetof(ol_data_items_backend, gameRule) + sizeof(ol_data_game_rule_fn)))

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(OL_DATA_ROW_V1_SIZE == 24u, "ol_data_row v1 layout changed");
OL_STATIC_ASSERT(OL_DATA_ITEMS_BACKEND_V1_SIZE == 48u, "ol_data_items_backend v1 layout changed");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_HOST_BACKEND_DATA_ITEMS_H */
