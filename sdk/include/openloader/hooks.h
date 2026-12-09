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
 * <openloader/hooks.h> - Open API v1: named hook points (OL_SERVICE_HOOKS).
 *
 * A hook point is a manifest entry, addressed by its NAME (1..64 of
 * [A-Za-z0-9_.-]); this header never takes or returns an address. A host's
 * manifest maps each name to a place in the image it hosts and pins the
 * expected bytes by hash; the core installs a hook only on a verified entry.
 * Raw addresses exist only in <openloader/research.h>.
 *
 * Chains [LH-01..03]. Several plugins may hook one site. From the outermost
 * link to the original code the order is:
 *     BEFORE links -> AFTER links -> the REPLACE link (at most one) -> original
 * Within a band a lower priority runs further out; ties go to the earlier
 * install. BEFORE and AFTER links must call through `next` exactly once (they
 * observe: BEFORE works ahead of the inner chain, AFTER on its result). A
 * REPLACE link may skip `next`. An EXCLUSIVE link must be the only link at its
 * site. Every link has an owner (the installing plugin, the core or the host)
 * and the chain can be queried. Removing a link from the middle re-links its
 * neighbours; each link's `next` slot is kept current by the core.
 *
 * In-flight tracking [LH-13]. The core counts calls inside each link. Removal
 * (explicit or at unload) unlinks first, then waits for the count to reach
 * zero before the plugin's code may go away; a timeout gives OL_ERR_BUSY and
 * the link stays unlinked but its code pinned.
 *
 * Attach-time phase. Hooks installed while the phase is OL_PHASE_ATTACH (from
 * ol_plugin_load) are in place before the host runs a single instruction of
 * the image. OL_HOOK_FLAG_ATTACH_TIME makes an install fail with
 * OL_ERR_WRONG_PHASE outside that phase instead of installing on a live image.
 *
 * Thread rules: install and remove may be called on ANY thread; a call from
 * inside a detour of the same site fails with OL_ERR_WRONG_THREAD. Queries
 * are ANY.
 */

#ifndef OPENLOADER_SDK_HOOKS_H
#define OPENLOADER_SDK_HOOKS_H

#include <openloader/api.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_HOOKS_VERSION OL_MAKE_VERSION(1, 0)

OL_DEFINE_HANDLE(ol_hook); /* one link in one chain */

/* A plugin function of any signature, for detours. Cast to the site's real
 * function type before calling; never call it as declared. */
typedef void (OL_CALL *ol_proc_fn)(void);

typedef enum ol_hook_placement {
    OL_HOOK_BEFORE = 0,
    OL_HOOK_AFTER = 1,
    OL_HOOK_REPLACE = 2
} ol_hook_placement_t;

#define OL_HOOK_FLAG_EXCLUSIVE   0x1u /* the only link at the site, or OL_ERR_CONFLICT */
#define OL_HOOK_FLAG_ATTACH_TIME 0x2u /* only during OL_PHASE_ATTACH */

#define OL_SITE_NAME_MAX 64u

typedef struct ol_hook_desc {
    uint32_t structSize;
    uint32_t placement;   /* OL_HOOK_* */
    int32_t priority;
    uint32_t flags;       /* OL_HOOK_FLAG_* */
    const char* module;   /* NULL or "" = the hosted image; else an ol_module_info name */
    const char* site;     /* manifest entry name */
    ol_proc_fn detour;    /* has the site's signature */
    void* nextSlot;       /* address of a function-pointer variable of the site's
                             type; the core stores the next link (or the original)
                             there before the link goes live and keeps it current */
} ol_hook_desc;

/* ---- Sites --------------------------------------------------------------- */

typedef enum ol_site_kind {
    OL_SITE_FUNCTION = 0,     /* inline hook at a function entry */
    OL_SITE_IMPORT_SLOT = 1,  /* an import table slot */
    OL_SITE_POINTER_SLOT = 2  /* a function-pointer table slot */
} ol_site_kind_t;

#define OL_SITE_VERIFIED        0x1u  /* the expected-bytes hash matched */
#define OL_SITE_EXCLUSIVE_HELD  0x2u
#define OL_SITE_REPLACE_HELD    0x4u
#define OL_SITE_LOADER_REPLACED 0x8u  /* the core or the host replaced it [LH-04] */
#define OL_SITE_DO_NOT_WRITE    0x10u /* plugins may not hook it [LH-24] */

typedef struct ol_hook_site_info {
    uint32_t structSize;
    uint32_t kind;       /* OL_SITE_* kind */
    uint32_t flags;      /* OL_SITE_* flags */
    uint32_t linkCount;
    char name[72];
    char section[40];    /* the manifest section file it came from */
    char module[72];     /* "" = the hosted image */
} ol_hook_site_info;

/* ---- Links [LH-03] ------------------------------------------------------- */

#define OL_LINK_EXCLUSIVE  0x1u
#define OL_LINK_CORE_OWNED 0x2u /* owner is the core (guards, compat) */
#define OL_LINK_HOST_OWNED 0x4u /* owner is the host */
#define OL_LINK_LEGACY     0x8u /* installed through the PluginSDK ABI 4/5 compat layer */

typedef struct ol_hook_link_info {
    uint32_t structSize;
    uint32_t placement;  /* OL_HOOK_* */
    ol_hook link;
    ol_plugin owner;     /* null for the core and the host */
    int32_t priority;
    uint32_t flags;      /* OL_LINK_* */
    uint32_t inFlight;   /* calls inside this link right now [LH-13] */
    uint32_t reserved;
    char ownerId[64];    /* plugin id, "core" or "host" */
} ol_hook_link_info;

/* ---- Modules [LH-15] ----------------------------------------------------- */

#define OL_MODULE_HOSTED_IMAGE 0x1u /* the image the host attached */
#define OL_MODULE_HAS_SITES    0x2u /* the manifest names sites in it */

typedef struct ol_module_info {
    uint32_t structSize;
    uint32_t flags;      /* OL_MODULE_* */
    uint64_t size;       /* bytes mapped */
    uint32_t siteCount;
    uint32_t reserved;
    char name[72];       /* "" for the hosted image (its key is in ol_image_identity) */
} ol_module_info;

/* ---- Loader-replaced sites [LH-04] --------------------------------------- */

/* A site the core or the host replaced for its own reasons (a guard, a fix,
 * a compat shim). To wrap it, install a BEFORE or AFTER link on the same
 * site: `next` then reaches the loader's replacement, which keeps working. */
typedef struct ol_replaced_site {
    uint32_t structSize;
    uint32_t flags;      /* OL_LINK_CORE_OWNED or OL_LINK_HOST_OWNED */
    char site[72];
    char module[72];
    char owner[64];      /* "core", "host" or the core component name */
    char reason[128];    /* one line */
} ol_replaced_site;

/* ---- Do-not-write map [LH-24] -------------------------------------------- */

typedef enum ol_dnw_reason {
    OL_DNW_HOST_OWNED = 1,   /* the host patches or watches it */
    OL_DNW_INTEGRITY = 2,    /* writing it would break a check the host relies on */
    OL_DNW_CORE_OWNED = 3,   /* the core's own patch lives there */
    OL_DNW_UNSAFE = 4        /* known to crash or desync when changed */
} ol_dnw_reason_t;

/* A named entry of the do-not-write map: a site or a named region. Plugins
 * may not hook or (with research.h) write it. The ranges themselves are only
 * visible through research.h checkWritable. */
typedef struct ol_dnw_entry {
    uint32_t structSize;
    uint32_t reason;     /* OL_DNW_* */
    char name[72];       /* site or region name */
    char module[72];
    char owner[64];
} ol_dnw_entry;

/* ---- The hooks table ----------------------------------------------------- */

typedef struct ol_hooks_api {
    uint32_t structSize;
    uint32_t version; /* OL_HOOKS_VERSION */

    /* ANY [LH-01..02]. OL_ERR_NOT_FOUND (no verified site of that name),
     * OL_ERR_UNSUPPORTED (manifest refused: OL_CAP_HOOKS clear),
     * OL_ERR_CONFLICT (exclusive held, site not empty for an exclusive link,
     * second REPLACE), OL_ERR_DENIED (do-not-write), OL_ERR_WRONG_PHASE. */
    ol_result (OL_CALL *install)(ol_plugin self, const ol_hook_desc* desc, ol_hook* outLink) OL_NOEXCEPT_TYPE;
    /* ANY [LH-13]. Unlink, then wait up to timeoutMs for in-flight calls.
     * OL_ERR_BUSY on timeout (unlinked, still pinned; the core keeps waiting
     * and frees it later). Only the owner may remove a link. */
    ol_result (OL_CALL *remove)(ol_plugin self, ol_hook link, uint32_t timeoutMs) OL_NOEXCEPT_TYPE;

    /* ANY. One site by name. */
    ol_result (OL_CALL *getSite)(ol_plugin self, const char* module, const char* site,
                                 ol_hook_site_info* out) OL_NOEXCEPT_TYPE;
    /* ANY. Every verified site of a module (NULL = hosted image), by name. */
    ol_result (OL_CALL *enumSites)(ol_plugin self, const char* module, ol_hook_site_info* out,
                                   uint32_t capacity, uint32_t* outCount) OL_NOEXCEPT_TYPE;
    /* ANY [LH-03]. The links of a site, outermost first. */
    ol_result (OL_CALL *queryChain)(ol_plugin self, const char* module, const char* site,
                                    ol_hook_link_info* out, uint32_t capacity, uint32_t* outCount) OL_NOEXCEPT_TYPE;
    /* ANY [LH-13]. Calls inside one of the caller's links right now. */
    ol_result (OL_CALL *getInFlight)(ol_plugin self, ol_hook link, uint32_t* outCount) OL_NOEXCEPT_TYPE;
    /* ANY [LH-13]. Wait up to timeoutMs until the link has no call in
     * flight; OL_ERR_TIMEOUT otherwise. Not from inside the link. */
    ol_result (OL_CALL *waitIdle)(ol_plugin self, ol_hook link, uint32_t timeoutMs) OL_NOEXCEPT_TYPE;

    /* ANY [LH-15]. */
    ol_result (OL_CALL *enumModules)(ol_plugin self, ol_module_info* out, uint32_t capacity,
                                     uint32_t* outCount) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *getModule)(ol_plugin self, const char* module, ol_module_info* out) OL_NOEXCEPT_TYPE;

    /* ANY [LH-04]. */
    ol_result (OL_CALL *enumReplaced)(ol_plugin self, ol_replaced_site* out, uint32_t capacity,
                                      uint32_t* outCount) OL_NOEXCEPT_TYPE;

    /* ANY [LH-24]. */
    ol_result (OL_CALL *enumDoNotWrite)(ol_plugin self, ol_dnw_entry* out, uint32_t capacity,
                                        uint32_t* outCount) OL_NOEXCEPT_TYPE;
    /* ANY [LH-24]. OL_OK when a plugin may hook the site, OL_ERR_DENIED (with
     * a detail line naming the reason) when it may not. */
    ol_result (OL_CALL *checkSite)(ol_plugin self, const char* module, const char* site) OL_NOEXCEPT_TYPE;
} ol_hooks_api;

#define OL_HOOK_DESC_V1_SIZE \
    ((uint32_t)(offsetof(ol_hook_desc, nextSlot) + sizeof(void*)))
#define OL_HOOKS_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_hooks_api, checkSite) + sizeof(void (*)(void))))

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(OL_HOOK_DESC_V1_SIZE == 48u, "ol_hook_desc v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_hook_site_info) == 200u, "ol_hook_site_info v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_hook_link_info) == 104u, "ol_hook_link_info v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_module_info) == 96u, "ol_module_info v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_replaced_site) == 344u, "ol_replaced_site v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_dnw_entry) == 216u, "ol_dnw_entry v1 layout changed");
OL_STATIC_ASSERT(OL_HOOKS_API_V1_SIZE == 104u, "ol_hooks_api v1 layout changed");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_HOOKS_H */
