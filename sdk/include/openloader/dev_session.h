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

/* <openloader/dev_session.h> - Open API v1: session state, policy query, and policy-gated console execution (OL_SERVICE_DEV_SESSION). */

#ifndef OPENLOADER_SDK_DEV_SESSION_H
#define OPENLOADER_SDK_DEV_SESSION_H

#include <openloader/api.h>
#include <openloader/session_policy.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_DEV_SESSION_VERSION OL_MAKE_VERSION(1, 0)
#define OL_DEV_CONSOLE_COMMAND_MAX 512u

typedef struct ol_dev_session_api {
    uint32_t structSize;
    uint32_t version; /* OL_DEV_SESSION_VERSION */

    /* ANY. Sets *outInGame to 1 in an active game, 0 otherwise. */
    ol_result (OL_CALL *isInGame)(ol_plugin self, uint8_t* outInGame) OL_NOEXCEPT_TYPE;
    /* ANY. Sets *outEnabled to 1 iff debug mode is active and policy allows (allowDevTools != 0 and OL_POLICY_ALLOW_DEBUG_MODE); forced 0 when denied. */
    ol_result (OL_CALL *isDebugModeEnabled)(ol_plugin self, uint8_t* outEnabled) OL_NOEXCEPT_TYPE;
    /* UI only (OL_THREAD_UI). Returns OL_ERR_DENIED if allowDevTools == 0 or OL_POLICY_ALLOW_CONSOLE_EXEC is clear, OL_ERR_INVALID_ARG on null/empty/>512/whitespace-only, OL_ERR_WRONG_THREAD off UI thread, OL_ERR_UNAVAILABLE if backend unavailable. */
    ol_result (OL_CALL *executeConsoleCommand)(ol_plugin self, const char* command) OL_NOEXCEPT_TYPE;
    /* ANY. Output-struct convention (outPolicy->structSize >= OL_SESSION_POLICY_V1_SIZE). */
    ol_result (OL_CALL *getSessionPolicy)(ol_plugin self, ol_session_policy* outPolicy) OL_NOEXCEPT_TYPE;
} ol_dev_session_api;

#define OL_DEV_SESSION_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_dev_session_api, getSessionPolicy) + sizeof(void (*)(void))))

OL_STATIC_ASSERT(OL_DEV_SESSION_API_V1_SIZE <= sizeof(ol_dev_session_api), "ol_dev_session_api v1 size exceeds struct");
#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(OL_DEV_SESSION_API_V1_SIZE == 40u, "ol_dev_session_api v1 layout changed");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_DEV_SESSION_H */
