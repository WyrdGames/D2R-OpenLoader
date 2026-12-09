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
 * <openloader/host/diagnostics.h> - DIAGNOSTIC host surface. NOT FROZEN.
 *
 * Counters for test hosts (ol_fakehost.exe) and bring-up. This header is not
 * part of the frozen host-attach interface: its field set may change in any
 * release, and a production host must not depend on it. It follows the same
 * structSize rule as <openloader/host/attach.h>: structSize must be at least
 * OL_HOST_STATS_V1_SIZE; the core fills only the fields that fit.
 *
 * The values describe the core's own state only (no image bytes). Logs and
 * counters may still reveal the image key a host chose; see
 * docs/design/host-attach.md "Logs and privacy".
 */

#ifndef OPENLOADER_SDK_HOST_DIAGNOSTICS_H
#define OPENLOADER_SDK_HOST_DIAGNOSTICS_H

#include <openloader/host/attach.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ol_host_stats {
    uint32_t structSize;
    uint32_t attached;         /* 1 while a session is attached */
    uint32_t manifestVerified; /* 1 when every manifest site matched */
    uint32_t sitesChecked;
    uint32_t sitesMatched;
    uint32_t hooksInstalled;   /* hooks currently installed */
    uint64_t hookHitCount;     /* diagnostic counter-hook hits */
    uint64_t frameCount;
    uint64_t uiFrameCount;
    uint64_t gameCreateCount;
    uint64_t gameDestroyCount;
    uint64_t shutdownCount;
    uint32_t postedTasks;      /* tasks the core saw run via postToGameThread */
    uint32_t vfsProbes;        /* successful host VFS reads */
} ol_host_stats;

#define OL_HOST_STATS_V1_SIZE \
    ((uint32_t)(offsetof(ol_host_stats, vfsProbes) + sizeof(uint32_t)))

typedef int32_t (OL_CALL *ol_host_get_stats_fn)(ol_host_stats* outStats) OL_NOEXCEPT_TYPE;

/* Fills *outStats. Any thread; attached or not. NULL -> OL_ERR_INVALID_ARG;
 * structSize below OL_HOST_STATS_V1_SIZE -> OL_ERR_BAD_STRUCT_SIZE. */
OL_HOST_API int32_t OL_CALL ol_host_get_stats(ol_host_stats* outStats) OL_NOEXCEPT;

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_HOST_DIAGNOSTICS_H */
