/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include <cstdio>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "ol_parity/protocol.h"

namespace ol::parity {

namespace {

using PrepareFn = int32_t (*)(void* imageBase, uint64_t imageSize, const wchar_t* gamePath, uint32_t tlsDirRva);
using InitializeFn = int32_t (*)();

FARPROC exportByOrdinal(const olpar_ctx* ctx, uint32_t ordinal, char* err, size_t cap) {
    FARPROC fn = ctx->coreModule
                     ? GetProcAddress(static_cast<HMODULE>(ctx->coreModule), MAKEINTRESOURCEA(ordinal))
                     : nullptr;
    if (!fn) std::snprintf(err, cap, "core has no export at ordinal %u", ordinal);
    return fn;
}

int32_t handoffLoad(olpar_ctx* ctx, const wchar_t* corePath, char* err, size_t cap) {
    HMODULE core = LoadLibraryW(corePath);
    if (!core) {
        std::snprintf(err, cap, "LoadLibrary of the core failed (error %lu)", GetLastError());
        return OLPAR_RETURNED_ZERO;
    }
    ctx->coreModule = core;
    return OLPAR_OK;
}

int32_t handoffHost(olpar_ctx*, char*, size_t) { return OLPAR_SKIPPED; }

int32_t handoffPrepare(olpar_ctx* ctx, int64_t* ret, char* err, size_t cap) {
    auto fn = reinterpret_cast<PrepareFn>(exportByOrdinal(ctx, OLPAR_ORD_PREPARE, err, cap));
    if (!fn) return OLPAR_RETURNED_ZERO;
    *ret = fn(ctx->imageBase, ctx->imageSize, ctx->gamePath, ctx->tlsDirRva);
    return OLPAR_OK;
}

int32_t handoffInitialize(olpar_ctx* ctx, int64_t* ret, char* err, size_t cap) {
    auto fn = reinterpret_cast<InitializeFn>(exportByOrdinal(ctx, OLPAR_ORD_INITIALIZE, err, cap));
    if (!fn) return OLPAR_RETURNED_ZERO;
    *ret = fn();
    return OLPAR_OK;
}

const olpar_driver_api kHandoff = {
    sizeof(olpar_driver_api), OLPAR_DRIVER_ABI, "handoff",
    handoffLoad, handoffHost, handoffPrepare, handoffInitialize,
};

} // namespace

// The built-in "handoff" driver: loads the core and calls its handoff exports by ordinal.
const olpar_driver_api* handoffDriver() { return &kHandoff; }

} // namespace ol::parity
