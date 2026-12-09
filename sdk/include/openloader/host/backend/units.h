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
 * <openloader/host/backend/units.h> - host backend: units and world (optional).
 *
 * The host supplies this backend to give the core access to live unit state:
 * enumeration, stat queries, area information and handle resolution. When
 * absent the core answers OL_ERR_UNSUPPORTED for client_world.h unit and
 * world queries.
 *
 * Every read is a snapshot: the host copies the value into the caller's
 * buffer. A unit that becomes invalid between queries gives OL_ERR_NOT_FOUND
 * or OL_ERR_STALE_HANDLE, never a crash.
 *
 * Threading: read functions are ANY (copy-out snapshots). The host must be
 * prepared for concurrent reads from any thread.
 */

#ifndef OPENLOADER_SDK_HOST_BACKEND_UNITS_H
#define OPENLOADER_SDK_HOST_BACKEND_UNITS_H

#include <openloader/host/attach.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A unit snapshot. Life, mana and stamina are in client fixed-point (x256)
 * for client_world.h (not gameplay.h whole points). */
typedef struct ol_unit_snapshot {
    uint32_t structSize;
    uint32_t unitType;  /* OL_UNIT_* */
    uint32_t unitId;
    uint32_t classId;
    int32_t x;
    int32_t y;
    int32_t life;       /* fixed point (x256) */
    int32_t lifeMax;    /* fixed point (x256) */
    int32_t mana;       /* fixed point (x256) */
    int32_t manaMax;    /* fixed point (x256) */
    int32_t stamina;    /* fixed point (x256) */
    int32_t staminaMax; /* fixed point (x256) */
    uint32_t areaId;
    uint32_t flags;
} ol_unit_snapshot;

#define OL_UNIT_SNAPSHOT_V1_SIZE \
    ((uint32_t)(offsetof(ol_unit_snapshot, flags) + sizeof(uint32_t)))

/* Read one unit (copy-out). OL_ERR_NOT_FOUND if the unit is gone. */
typedef int32_t (OL_CALL *ol_units_get_unit_fn)(
    uint32_t unitType, uint32_t unitId,
    ol_unit_snapshot* out, void* userData) OL_NOEXCEPT_TYPE;

/* Enumerate units of a given type mask. Writes unit ids into outIds up to
 * capacity, sets *outCount to the total. OL_ERR_BUFFER_TOO_SMALL when
 * capacity < total (entries up to capacity are still written). */
typedef int32_t (OL_CALL *ol_units_enum_fn)(
    uint32_t typeMask, uint32_t* outIds, uint32_t capacity,
    uint32_t* outCount, void* userData) OL_NOEXCEPT_TYPE;

/* Read one stat value (copy-out). statId and layer identify the stat. */
typedef int32_t (OL_CALL *ol_units_get_stat_fn)(
    uint32_t unitType, uint32_t unitId,
    uint32_t statId, uint32_t layer,
    int32_t* outValue, void* userData) OL_NOEXCEPT_TYPE;

/* Area info: level id, act, town flag. Named ol_units_area_info so this header
 * can be included beside openloader/client_world.h (which defines the
 * plugin-facing ol_area_info). */
typedef struct ol_units_area_info {
    uint32_t structSize;
    uint32_t areaId;
    uint32_t act;       /* 0..4 */
    uint32_t level;
    uint32_t flags;     /* bit 0: isTown */
    uint32_t reserved;
} ol_units_area_info;

#define OL_UNITS_AREA_INFO_V1_SIZE \
    ((uint32_t)(offsetof(ol_units_area_info, reserved) + sizeof(uint32_t)))

typedef int32_t (OL_CALL *ol_units_get_area_fn)(
    uint32_t areaId, ol_units_area_info* out,
    void* userData) OL_NOEXCEPT_TYPE;

/* Resolve a handle registry entry by name, returning (type, id). */
typedef int32_t (OL_CALL *ol_units_resolve_handle_fn)(
    const char* name, uint32_t* outType, uint32_t* outId,
    void* userData) OL_NOEXCEPT_TYPE;

typedef struct ol_units_backend {
    uint32_t structSize;
    uint32_t reserved; /* must be 0 */
    ol_units_get_unit_fn getUnit;           /* NULL = unavailable */
    ol_units_enum_fn enumUnits;             /* NULL = unavailable */
    ol_units_get_stat_fn getStat;           /* NULL = unavailable */
    ol_units_get_area_fn getArea;           /* NULL = unavailable */
    ol_units_resolve_handle_fn resolveHandle; /* NULL = unavailable */
} ol_units_backend;

#define OL_UNITS_BACKEND_V1_SIZE \
    ((uint32_t)(offsetof(ol_units_backend, resolveHandle) + sizeof(ol_units_resolve_handle_fn)))

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(OL_UNIT_SNAPSHOT_V1_SIZE == 56u, "ol_unit_snapshot v1 layout changed");
OL_STATIC_ASSERT(OL_UNITS_AREA_INFO_V1_SIZE == 24u, "ol_units_area_info v1 layout changed");
OL_STATIC_ASSERT(OL_UNITS_BACKEND_V1_SIZE == 48u, "ol_units_backend v1 layout changed");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_HOST_BACKEND_UNITS_H */
