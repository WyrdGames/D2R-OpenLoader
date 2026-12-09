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
 * <openloader/research.h> - Open API v1: the RESEARCH-ONLY escape hatch
 * (OL_SERVICE_RESEARCH).
 *
 * RESEARCH ONLY. Not for released plugins, never used by samples, no
 * stability promise beyond the v1 layout. It exposes raw addresses: the
 * module base and the address a manifest name resolves to, plus guarded
 * memory access and hooks by base-relative offset. Everything a plugin needs
 * for shipping belongs in the named APIs (hooks.h and the service tables);
 * research findings should become manifest entries and named hook points.
 *
 * Gate: queryService answers OL_ERR_UNSUPPORTED when the loader settings do
 * not enable research for the session (OL_CAP_RESEARCH clear), and
 * OL_ERR_DENIED when research is enabled but the plugin's manifest lacks
 * OL_PLUGIN_FLAG_RESEARCH. The core logs a warning per plugin at first use.
 *
 * Every write and hook is owner-tracked and restored when the plugin
 * unloads (or the host detaches). The do-not-write map [LH-24] applies to
 * every write and hook here: a covered range gives OL_ERR_DENIED. Ranges are
 * always checked against the module's mapped bounds, never against in-image
 * headers.
 */

#ifndef OPENLOADER_SDK_RESEARCH_H
#define OPENLOADER_SDK_RESEARCH_H

#include <openloader/api.h>
#include <openloader/hooks.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_RESEARCH_VERSION OL_MAKE_VERSION(1, 0)

OL_DEFINE_HANDLE(ol_research_patch);

/* A hook by offset from a module's base. Same chain engine and rules as
 * ol_hook_desc (placement, priority, exclusive, in-flight tracking). */
typedef struct ol_raw_hook_desc {
    uint32_t structSize;
    uint32_t placement;   /* OL_HOOK_* */
    int32_t priority;
    uint32_t flags;       /* OL_HOOK_FLAG_* */
    const char* module;   /* NULL or "" = the hosted image */
    uint64_t offset;      /* from the module base; must lie inside the module */
    ol_proc_fn detour;
    void* nextSlot;       /* as ol_hook_desc.nextSlot */
} ol_raw_hook_desc;

typedef struct ol_research_api {
    uint32_t structSize;
    uint32_t version; /* OL_RESEARCH_VERSION */

    /* ANY. Base and mapped size of a module (NULL = the hosted image). */
    ol_result (OL_CALL *getModuleRange)(ol_plugin self, const char* module, uintptr_t* outBase,
                                        size_t* outSize) OL_NOEXCEPT_TYPE;
    /* ANY. The address and length a verified manifest entry names. */
    ol_result (OL_CALL *resolveSite)(ol_plugin self, const char* module, const char* site, uintptr_t* outAddress,
                                     uint32_t* outLength) OL_NOEXCEPT_TYPE;
    /* ANY. OL_OK when [address, address + length) lies in a module and no
     * do-not-write entry covers it; OL_ERR_DENIED (detail names the entry). */
    ol_result (OL_CALL *checkWritable)(ol_plugin self, uintptr_t address, size_t length) OL_NOEXCEPT_TYPE;
    /* ANY. Fault-safe copy from a mapped module range. */
    ol_result (OL_CALL *readMemory)(ol_plugin self, uintptr_t address, void* buffer, size_t length) OL_NOEXCEPT_TYPE;
    /* OL_PHASE_ATTACH or the game thread. Write length bytes (copied); the
     * original bytes and protection are restored by revertWrite or unload. */
    ol_result (OL_CALL *writeMemory)(ol_plugin self, uintptr_t address, const void* data, size_t length,
                                     ol_research_patch* outPatch) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *revertWrite)(ol_plugin self, ol_research_patch patch) OL_NOEXCEPT_TYPE;
    /* ANY. Install a link; remove it with ol_hooks_api.remove. */
    ol_result (OL_CALL *installRawHook)(ol_plugin self, const ol_raw_hook_desc* desc, ol_hook* outLink) OL_NOEXCEPT_TYPE;
} ol_research_api;

#define OL_RAW_HOOK_DESC_V1_SIZE \
    ((uint32_t)(offsetof(ol_raw_hook_desc, nextSlot) + sizeof(void*)))
#define OL_RESEARCH_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_research_api, installRawHook) + sizeof(void (*)(void))))

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(OL_RAW_HOOK_DESC_V1_SIZE == 48u, "ol_raw_hook_desc v1 layout changed");
OL_STATIC_ASSERT(OL_RESEARCH_API_V1_SIZE == 64u, "ol_research_api v1 layout changed");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_RESEARCH_H */
