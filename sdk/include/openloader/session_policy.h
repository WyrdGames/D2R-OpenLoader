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

/* <openloader/session_policy.h> - Lightweight session dev-tool policy ABI shared by attach.h, dev_session.h, and compat/lifecycle_v2.hpp. */

#ifndef OPENLOADER_SDK_SESSION_POLICY_H
#define OPENLOADER_SDK_SESSION_POLICY_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum ol_session_policy_mode {
    OL_SESSION_MODE_SINGLE_PLAYER = 0,
    OL_SESSION_MODE_LAN_HOST = 1,
    OL_SESSION_MODE_SERVER_MANAGED = 2
} ol_session_policy_mode_t;

#define OL_POLICY_ALLOW_CONSOLE_EXEC 0x00000001u
#define OL_POLICY_ALLOW_DEBUG_MODE   0x00000002u
#define OL_POLICY_ALLOW_DEV_PLUGINS  0x00000004u
#define OL_POLICY_ALLOW_ALL_DEV \
    (OL_POLICY_ALLOW_CONSOLE_EXEC | OL_POLICY_ALLOW_DEBUG_MODE | OL_POLICY_ALLOW_DEV_PLUGINS)

typedef struct ol_session_policy {
    uint32_t structSize;    /* offset 0: >= OL_SESSION_POLICY_V1_SIZE (16) */
    uint32_t sessionMode;   /* offset 4: ol_session_policy_mode_t */
    uint8_t  allowDevTools; /* offset 8: 1 = allowed, 0 = denied */
    uint8_t  serverManaged; /* offset 9: 0 = local/LAN, 1 = server/realm-managed */
    uint8_t  reserved[2];   /* offset 10: must be 0 */
    uint32_t policyFlags;   /* offset 12: OL_POLICY_ALLOW_* bitmask (0 when allowDevTools == 0) */
} ol_session_policy;

#define OL_SESSION_POLICY_V1_SIZE \
    ((uint32_t)(offsetof(ol_session_policy, policyFlags) + sizeof(uint32_t)))

#if defined(__cplusplus)
static_assert(OL_SESSION_POLICY_V1_SIZE == 16u, "ol_session_policy v1 layout changed");
static_assert(sizeof(ol_session_policy) == 16u, "ol_session_policy size changed");
#else
_Static_assert(OL_SESSION_POLICY_V1_SIZE == 16u, "ol_session_policy v1 layout changed");
_Static_assert(sizeof(ol_session_policy) == 16u, "ol_session_policy size changed");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_SESSION_POLICY_H */
