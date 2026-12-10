/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef OL_PARITY_PROTOCOL_H
#define OL_PARITY_PROTOCOL_H

#include <stddef.h>
#include <stdint.h>
#include <wchar.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OLPAR_DRIVER_ABI 1u
#define OLPAR_ARENA_BASE 0x0000060000000000ull
#define OLPAR_ARENA_SIZE (64ull << 20)

#define OLPAR_FLAG_CORE_ONLY 0x1u

/* The handoff exports, resolved by ordinal: PrepareGame(base, size, gamePath, tlsDirRva) and InitializeGame(). */
#define OLPAR_ORD_PREPARE    2042u
#define OLPAR_ORD_INITIALIZE 2040u

#define OLPAR_EXIT_OK            0
#define OLPAR_EXIT_USAGE         60
#define OLPAR_EXIT_IMAGE_BASE    61
#define OLPAR_EXIT_ARENA         62
#define OLPAR_EXIT_IMAGE_SHA     63
#define OLPAR_EXIT_DRIVER_LOAD   64
#define OLPAR_EXIT_PHASE_FAILED  65
#define OLPAR_EXIT_TIMEOUT       66

enum olpar_phase { OLPAR_LOAD, OLPAR_MAP, OLPAR_HOST, OLPAR_PREPARE, OLPAR_INITIALIZE, OLPAR_SETTLE, OLPAR_PHASE_COUNT };
enum olpar_status { OLPAR_OK, OLPAR_RETURNED_ZERO, OLPAR_EXCEPTION, OLPAR_TIMEOUT, OLPAR_SKIPPED };

typedef struct olpar_ctx {
    uint32_t structSize, flags;
    void* imageBase; uint64_t imageSize; uint32_t tlsDirRva, reserved;
    const wchar_t* imagePath; const wchar_t* gamePath; const wchar_t* gameDir;
    void* coreModule;
    const char* driverConfig;
} olpar_ctx;

typedef struct olpar_driver_api {
    uint32_t structSize, abi; const char* name;
    int32_t (*load)(olpar_ctx*, const wchar_t* corePath, char* err, size_t cap);
    int32_t (*host)(olpar_ctx*, char* err, size_t cap);
    int32_t (*prepare)(olpar_ctx*, int64_t* ret, char* err, size_t cap);
    int32_t (*initialize)(olpar_ctx*, int64_t* ret, char* err, size_t cap);
} olpar_driver_api;

typedef const olpar_driver_api* (*olpar_get_driver_fn)(uint32_t abi);

#define OLPAR_GET_DRIVER_EXPORT "olpar_get_driver"

static inline const char* olpar_phase_name(enum olpar_phase p) {
    static const char* const names[OLPAR_PHASE_COUNT] = {"load", "map", "host", "prepare", "initialize", "settle"};
    return (unsigned)p < (unsigned)OLPAR_PHASE_COUNT ? names[p] : "?";
}

static inline const char* olpar_status_name(enum olpar_status s) {
    static const char* const names[] = {"ok", "returned_zero", "exception", "timeout", "skipped"};
    return (unsigned)s <= (unsigned)OLPAR_SKIPPED ? names[s] : "?";
}

#ifdef __cplusplus
}
#endif

#endif
