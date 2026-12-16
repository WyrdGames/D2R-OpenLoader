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
 * <openloader/api.h> - OpenLoader Open API v1: the plugin-facing core.
 *
 * An Open API plugin is a shared library exporting three C functions
 * (ol_plugin_query, ol_plugin_load, ol_plugin_unload). At load it receives an
 * ol_core_api table; every other area (hooks.h, presentation.h,
 * client_world.h, net.h, gameplay.h, research.h) is a further table the
 * plugin asks for with ol_core_api.queryService. Plugins never link against
 * OpenLoaderCore.dll, so any host that vends these tables (the core, a test
 * host, a game server) runs the same plugin binary.
 * Design notes: docs/design/open-api-v1.md.
 *
 * FROZEN at v1 (D1-FREEZE). Later minor versions may only ADD: trailing struct
 * fields, trailing table functions, new constants, new service and event ids.
 * Field order, meaning and existing values never change.
 *
 * Conventions shared by every Open API header:
 *
 *  1. structSize first. Every struct that crosses the ABI starts with
 *     uint32_t structSize.
 *     - Input structs: the caller sets structSize = sizeof the struct it
 *       compiled; it must be at least the documented OL_*_V1_SIZE, else
 *       OL_ERR_BAD_STRUCT_SIZE. The callee ignores fields past structSize.
 *     - Output structs: the caller sets structSize = sizeof its buffer. The
 *       callee zero-fills, writes only the fields that fit, and stores the
 *       number of bytes it wrote back into structSize.
 *     - Arrays of structs: the caller sets structSize of element 0 only; the
 *       callee uses it as the element stride for the whole array.
 *     - Service tables: structSize = bytes the provider filled. A caller
 *       checks OL_STRUCT_HAS_FIELD(table, type, fn) before calling a function
 *       added after the version it requested.
 *  2. Results. Every function returning ol_result returns OL_OK (0) or a
 *     negative code: the host-attach codes -1..-9 (<openloader/host/attach.h>,
 *     same meaning) or the OL_ERR_* codes below (-100 and lower; -10..-99 stay
 *     free for host-attach growth). A failing call records a detail line for
 *     (plugin, thread) that ol_core_api.getLastDetail returns [LH-23].
 *  3. Handles are 64-bit integers wrapped in a struct per kind. 0 is the null
 *     handle. A handle value is never reused within a session, so a stale
 *     handle fails with OL_ERR_STALE_HANDLE and never aliases a new object.
 *     Handles are never pointers into the core, the host or the game.
 *  4. Strings are NUL-terminated UTF-8. Strings passed in are copied when the
 *     callee keeps them. Text copy-out uses (char* buffer, size_t capacity,
 *     size_t* outLength): on success the text plus NUL is written and
 *     *outLength = length without NUL; when it does not fit the call returns
 *     OL_ERR_BUFFER_TOO_SMALL with *outLength = the length needed (without
 *     NUL). buffer may be NULL when capacity is 0 (a size query).
 *  5. Array copy-out uses (T* out, uint32_t capacity, uint32_t* outCount):
 *     the first min(capacity, total) entries are written, *outCount = total,
 *     and OL_ERR_BUFFER_TOO_SMALL is returned when total > capacity.
 *  6. Threads. Each function names the thread(s) it may be called on with a
 *     thread tag: OL_THREAD_GAME, OL_THREAD_UI or OL_THREAD_ANY. A call from
 *     the wrong thread fails with OL_ERR_WRONG_THREAD and changes nothing.
 *     The game and UI threads are the threads the host drives its frame
 *     callbacks on; they may be one thread.
 *  7. No exception crosses the ABI. Table functions are noexcept; plugin
 *     callbacks must be noexcept and must not longjmp or let an SEH unwind
 *     escape. A fault in a plugin callback counts against that plugin's fault
 *     budget [LH-12].
 *  8. Ownership. Everything a plugin registers (hooks, subscriptions,
 *     services, workers, commands, panels, overlays, strings, patches,
 *     channels) is owned by that plugin and is removed by the core, in
 *     reverse order, when the plugin unloads, even when the plugin did not
 *     remove it itself.
 */

#ifndef OPENLOADER_SDK_API_H
#define OPENLOADER_SDK_API_H

#include <openloader/host/attach.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Version ------------------------------------------------------------- */

#define OL_API_VERSION_MAJOR 1u
#define OL_API_VERSION_MINOR 0u
#define OL_API_VERSION_PATCH 0u

/* major.minor packed in one word. A core loads a plugin when the majors are
 * equal and the plugin's minor is not newer than the core's. The patch level
 * never changes the ABI and is not packed. */
#define OL_MAKE_VERSION(major, minor) ((uint32_t)(((uint32_t)(major) << 16) | ((uint32_t)(minor) & 0xFFFFu)))
#define OL_VERSION_MAJOR_OF(v) ((uint32_t)(v) >> 16)
#define OL_VERSION_MINOR_OF(v) ((uint32_t)(v) & 0xFFFFu)
#define OL_API_VERSION OL_MAKE_VERSION(OL_API_VERSION_MAJOR, OL_API_VERSION_MINOR)

/* ---- Results [LH-23] ----------------------------------------------------- */

typedef int32_t ol_result;

#define OL_SUCCEEDED(r) ((ol_result)(r) >= 0)
#define OL_FAILED(r) ((ol_result)(r) < 0)

/* Open API codes. -1..-9 come from ol_status_t in <openloader/host/attach.h>:
 * OL_ERR_INVALID_ARG, OL_ERR_BAD_STRUCT_SIZE, OL_ERR_UNSUPPORTED_VERSION,
 * OL_ERR_ALREADY_ATTACHED, OL_ERR_NOT_ATTACHED, OL_ERR_INTERNAL,
 * OL_ERR_NOT_FOUND, OL_ERR_BUFFER_TOO_SMALL, OL_ERR_UNAVAILABLE. */
typedef enum ol_api_status {
    OL_ERR_WRONG_THREAD = -100,  /* called on a thread the function does not allow */
    OL_ERR_DENIED = -101,        /* refused by capability, policy, approval or the do-not-write map */
    OL_ERR_CONFLICT = -102,      /* name taken, exclusive link held, second replace link, key exists */
    OL_ERR_BUSY = -103,          /* calls or leases still in flight when the timeout ran out */
    OL_ERR_STALE_HANDLE = -104,  /* the object behind the handle is gone */
    OL_ERR_LIMIT = -105,         /* a documented cap was reached */
    OL_ERR_UNSUPPORTED = -106,   /* this host or core does not provide the feature */
    OL_ERR_WRONG_PHASE = -107,   /* not allowed in the current session phase */
    OL_ERR_TYPE_MISMATCH = -108, /* a typed value of another type */
    OL_ERR_TIMEOUT = -109,       /* a bounded wait ended without the condition */
    OL_ERR_FAULTED = -110        /* the plugin was disabled after faults [LH-12] */
} ol_api_status_t;

#define OL_DETAIL_TEXT_MAX 256u

/* The last failure recorded for (calling plugin, calling thread). */
typedef struct ol_detail {
    uint32_t structSize;
    ol_result code;     /* the failing call's result */
    uint32_t serviceId; /* OL_SERVICE_* of the table the call belongs to */
    uint32_t reserved;
    char text[OL_DETAIL_TEXT_MAX]; /* one line, UTF-8, no secrets, never image bytes */
} ol_detail;

/* ---- Handles ------------------------------------------------------------- */

#define OL_DEFINE_HANDLE(name) typedef struct name { uint64_t value; } name
#define OL_HANDLE_IS_NULL(h) ((h).value == 0u)

OL_DEFINE_HANDLE(ol_plugin);       /* a plugin (the caller's own: "self") */
OL_DEFINE_HANDLE(ol_service);      /* a service a plugin published */
OL_DEFINE_HANDLE(ol_lease);        /* one acquisition of a published service */
OL_DEFINE_HANDLE(ol_subscription); /* one event subscription */
OL_DEFINE_HANDLE(ol_worker);       /* one plugin worker thread */
OL_DEFINE_HANDLE(ol_command);      /* one console command */

/* ---- Threads [LH-21] ----------------------------------------------------- */

/* Thread tags. As a call rule: where a function may be called. As a delivery
 * choice: where a callback runs (ANY = on the thread that raised it). As the
 * result of currentThread: a mask of the roles of the calling thread (0 = a
 * thread with no role, such as a worker). */
typedef enum ol_thread_tag {
    OL_THREAD_ANY = 0,
    OL_THREAD_GAME = 1,
    OL_THREAD_UI = 2
} ol_thread_tag_t;

/* ---- Session phase ------------------------------------------------------- */

typedef enum ol_phase {
    OL_PHASE_ATTACH = 1,   /* inside ol_host_attach: the image is quiesced, plugins load */
    OL_PHASE_RUNNING = 2,  /* attach returned; the host runs the image */
    OL_PHASE_SHUTDOWN = 3  /* onShutdown or detach began; plugins unload */
} ol_phase_t;

/* ---- Capabilities [LH-20] ------------------------------------------------ */

/* What this session can do. A service whose capability bit is clear answers
 * queryService with OL_ERR_UNSUPPORTED and a detail line naming the reason. */
#define OL_CAP_MANIFEST       (UINT64_C(1) << 0)  /* the manifest loaded and every site verified */
#define OL_CAP_HOOKS          (UINT64_C(1) << 1)  /* named hooks may be installed (needs MANIFEST) */
#define OL_CAP_IMAGE_HASH     (UINT64_C(1) << 2)  /* the host supplied an image hash */
#define OL_CAP_GAME_THREAD    (UINT64_C(1) << 3)  /* the game thread is known */
#define OL_CAP_UI_THREAD      (UINT64_C(1) << 4)  /* the UI thread is known */
#define OL_CAP_POST_TASK      (UINT64_C(1) << 5)  /* tasks can be posted to the game thread */
#define OL_CAP_HOST_VFS       (UINT64_C(1) << 6)  /* the host supplied a virtual file system */
#define OL_CAP_CONSOLE        (UINT64_C(1) << 7)
#define OL_CAP_UI             (UINT64_C(1) << 8)  /* presentation.h panels and widgets */
#define OL_CAP_OVERLAY        (UINT64_C(1) << 9)
#define OL_CAP_INPUT          (UINT64_C(1) << 10)
#define OL_CAP_LOCALIZATION   (UINT64_C(1) << 11)
#define OL_CAP_DATA_TABLES    (UINT64_C(1) << 12) /* client_world.h data */
#define OL_CAP_WORLD          (UINT64_C(1) << 13) /* client_world.h units, items, inventory */
#define OL_CAP_ITEM_ACTIONS   (UINT64_C(1) << 14)
#define OL_CAP_NET_CHANNEL    (UINT64_C(1) << 15) /* net.h plugin channel */
#define OL_CAP_DIRECT_JOIN    (UINT64_C(1) << 16) /* net.h Direct Join via the host's net backend */
#define OL_CAP_SERVER_POLICY  (UINT64_C(1) << 17)
#define OL_CAP_GAMEPLAY       (UINT64_C(1) << 18) /* gameplay.h: an authoritative game runs in this process */
#define OL_CAP_RESEARCH       (UINT64_C(1) << 19) /* research.h enabled by the loader settings */
/* Bits 20..47 are reserved for later Open API areas; 48..63 for hosts. */

/* ---- Service ids --------------------------------------------------------- */

/* Tables a plugin asks for with queryService. Ids are never reused. */
#define OL_SERVICE_CORE          1u   /* ol_core_api itself (also passed at load) */
#define OL_SERVICE_HOOKS         100u /* <openloader/hooks.h> */
#define OL_SERVICE_UI            200u /* <openloader/presentation.h> */
#define OL_SERVICE_OVERLAY       201u
#define OL_SERVICE_INPUT         202u
#define OL_SERVICE_LOCALIZATION  203u
#define OL_SERVICE_DATA          300u /* <openloader/client_world.h> */
#define OL_SERVICE_WORLD         301u
#define OL_SERVICE_ITEM_ACTIONS  302u
#define OL_SERVICE_NET           400u /* <openloader/net.h> */
#define OL_SERVICE_GAMEPLAY      500u /* <openloader/gameplay.h>; 501..599 for its area headers */
#define OL_SERVICE_RESEARCH      900u /* <openloader/research.h> */
#define OL_SERVICE_DEV_SESSION   901u /* <openloader/dev_session.h> */

/* ---- Events -------------------------------------------------------------- */

/* Event ids. 1..99 core (below), 100.. per area header (same hundreds as the
 * service ids), 65536.. ids handed out by registerEvent for named plugin
 * events. */
#define OL_EVENT_READY             1u /* ol_event: once per session, see below */
#define OL_EVENT_ALL_LOADED        2u /* ol_event_all_loaded [LH-06] */
#define OL_EVENT_SHUTDOWN          3u /* ol_event: once, at the start of shutdown */
#define OL_EVENT_CONFIG_CHANGED    4u /* ol_event_config_changed [CF-01] */
#define OL_EVENT_SERVICE_PUBLISHED 5u /* ol_event_service */
#define OL_EVENT_SERVICE_WITHDRAWN 6u /* ol_event_service [LH-08] */
#define OL_EVENT_GAME_FRAME        7u /* ol_event_frame: the host's onFrame, game thread */
#define OL_EVENT_SESSION_CREATE    8u /* ol_event_session: the host's onGameCreate */
#define OL_EVENT_SESSION_DESTROY   9u /* ol_event_session: the host's onGameDestroy */
#define OL_EVENT_CUSTOM_FIRST      65536u

/* OL_EVENT_ALL_LOADED fires once, after the load of the last plugin returned
 * (loaded, failed or skipped alike). OL_EVENT_READY fires once, at the start
 * of the first frame callback after ALL_LOADED: hooks are in place, every
 * plugin finished loading and the host is running the image. A subscriber
 * that subscribes after an event already fired does not receive it; use
 * getPhase. */

/* The first member of every event payload. The payload is valid only during
 * the callback. */
typedef struct ol_event {
    uint32_t structSize; /* size of the whole payload */
    uint32_t eventId;
    ol_plugin source;    /* emitting plugin; null for the core and the host */
    uint64_t sequence;   /* per session, increasing across all events */
} ol_event;

typedef struct ol_event_all_loaded {
    ol_event header;
    uint32_t loadedCount;
    uint32_t notLoadedCount; /* failed, skipped or disabled */
} ol_event_all_loaded;

typedef struct ol_event_frame {
    ol_event header;
    uint64_t frameIndex; /* as the host passed it */
} ol_event_frame;

typedef struct ol_event_session {
    ol_event header;
    uint32_t sessionId;  /* as the host passed it */
    uint32_t reserved;
} ol_event_session;

typedef struct ol_event_config_changed {
    ol_event header;
    uint32_t scope;      /* OL_CONFIG_* */
    uint32_t reserved;
    char key[128];       /* the changed key; "" = the whole table reloaded */
} ol_event_config_changed;

typedef struct ol_event_service {
    ol_event header;
    ol_service service;
    uint32_t version;
    uint32_t reserved;
    char name[64];
} ol_event_service;

/* A named plugin event (registerEvent/emitEvent). data is valid only during
 * the callback; for a queued delivery it is the core's copy. */
typedef struct ol_event_custom {
    ol_event header;
    const void* data;
    uint32_t size;
    uint32_t reserved;
} ol_event_custom;

#define OL_EVENT_DATA_MAX 4096u

typedef void (OL_CALL *ol_event_fn)(const ol_event* event, void* userData) OL_NOEXCEPT_TYPE;

/* ---- Plugin registry [LH-05] --------------------------------------------- */

typedef enum ol_plugin_state {
    OL_PLUGIN_STATE_LOADED = 1,
    OL_PLUGIN_STATE_FAILED = 2,   /* load returned an error or faulted */
    OL_PLUGIN_STATE_SKIPPED = 3,  /* dependency, capability, approval or version refused */
    OL_PLUGIN_STATE_DISABLED = 4, /* turned off by configuration */
    OL_PLUGIN_STATE_FAULTED = 5,  /* disabled at run time after faults [LH-12] */
    OL_PLUGIN_STATE_UNLOADED = 6
} ol_plugin_state_t;

typedef enum ol_plugin_kind {
    OL_PLUGIN_KIND_OPEN = 1, /* this API */
    OL_PLUGIN_KIND_ABI4 = 4, /* PluginSDK ABI 4, through the compat layer */
    OL_PLUGIN_KIND_ABI5 = 5  /* PluginSDK ABI 5, through the compat layer */
} ol_plugin_kind_t;

typedef struct ol_plugin_record {
    uint32_t structSize;
    uint32_t state;      /* OL_PLUGIN_STATE_* */
    ol_plugin handle;    /* null when it never loaded */
    uint32_t kind;       /* OL_PLUGIN_KIND_* */
    uint32_t loadIndex;  /* position in the load order; UINT32_MAX when not loaded */
    uint32_t faultCount;
    ol_result reason;    /* why it failed, was skipped or disabled; OL_OK otherwise */
    char id[64];
    char name[64];
    char version[32];
} ol_plugin_record;

/* ---- Plugin manifest and entry points ------------------------------------ */

#define OL_PLUGIN_ID_MAX 63u /* [A-Za-z0-9_.-], 1..63 bytes, unique per session */

/* Dependency kinds. REQUIRES: the other plugin must load, and loads first;
 * missing or failed -> this plugin is skipped. AFTER / BEFORE: ordering only,
 * when the other plugin is present. Cycles skip every plugin in the cycle
 * with a detail line [LH-07]. */
#define OL_DEP_REQUIRES 1u
#define OL_DEP_AFTER    2u
#define OL_DEP_BEFORE   3u

typedef struct ol_dependency {
    uint32_t structSize;
    uint32_t kind;          /* OL_DEP_* */
    const char* id;         /* the other plugin's id */
    const char* minVersion; /* REQUIRES only; NULL or "" = any. Dotted numeric compare. */
} ol_dependency;

/* Declared intent; the core logs it and uses it for approval prompts. */
#define OL_PLUGIN_FLAG_HOOKS    0x1u  /* uses hooks.h */
#define OL_PLUGIN_FLAG_RESEARCH 0x2u  /* uses research.h; without it OL_ERR_DENIED */
#define OL_PLUGIN_FLAG_GAMEPLAY 0x4u  /* uses gameplay.h */
#define OL_PLUGIN_FLAG_NETWORK  0x8u  /* uses net.h */
#define OL_PLUGIN_FLAG_DEV_TOOL 0x10u /* dev/test tool; skipped before load when allowDevTools == 0 or OL_POLICY_ALLOW_DEV_PLUGINS is clear */

typedef struct ol_plugin_manifest {
    uint32_t structSize;
    uint32_t apiVersion;      /* OL_API_VERSION the plugin was built with */
    const char* id;           /* OL_PLUGIN_ID_MAX rule */
    const char* name;         /* display name; NULL = id */
    const char* version;      /* dotted numeric, e.g. "1.4.0" */
    uint32_t flags;           /* OL_PLUGIN_FLAG_* */
    int32_t priority;         /* tie-break in the load order: lower loads first */
    uint64_t requiredCaps;    /* OL_CAP_* that must be present, else SKIPPED */
    const ol_dependency* dependencies; /* stride = dependencies[0].structSize */
    uint32_t dependencyCount;
    uint32_t reserved;
} ol_plugin_manifest;

typedef struct ol_core_api ol_core_api;

typedef struct ol_load_params {
    uint32_t structSize;
    uint32_t apiVersion;      /* the core's OL_API_VERSION */
    ol_plugin self;           /* pass to every call */
    const ol_core_api* api;   /* valid until ol_plugin_unload returns */
    const char* pluginPath;   /* the plugin library; valid during the call */
    const char* dataDir;      /* the plugin's own writable directory; valid during the call */
    uint32_t phase;           /* OL_PHASE_ATTACH, or OL_PHASE_RUNNING for a late load */
    uint32_t reserved;
} ol_load_params;

/* ol_plugin_query: no side effects; may be called before load and without a
 * load. The manifest and everything it points to stay valid while the
 * library is mapped. */
typedef const ol_plugin_manifest* (OL_CALL *ol_plugin_query_fn)(void) OL_NOEXCEPT_TYPE;
/* ol_plugin_load: register and set up. OL_OK, or a negative code to refuse;
 * the core then removes whatever the plugin registered and does not call
 * unload. Runs on the attach thread during OL_PHASE_ATTACH (the image is
 * quiesced: attach-time hooks go in here). */
typedef ol_result (OL_CALL *ol_plugin_load_fn)(const ol_load_params* params) OL_NOEXCEPT_TYPE;
/* ol_plugin_unload: once, after the plugin's last callback (none runs once
 * unload starts), in reverse load order. Workers are already stopped.
 * Registrations left over are removed by the core after it returns. Not
 * called when another plugin still leases one of its services once the
 * core's wait ends; the library then stays mapped. */
typedef void (OL_CALL *ol_plugin_unload_fn)(ol_plugin self) OL_NOEXCEPT_TYPE;

#define OL_PLUGIN_QUERY_SYMBOL  "ol_plugin_query"
#define OL_PLUGIN_LOAD_SYMBOL   "ol_plugin_load"
#define OL_PLUGIN_UNLOAD_SYMBOL "ol_plugin_unload"

#if defined(_WIN32)
#  define OL_PLUGIN_EXPORT __declspec(dllexport)
#elif defined(__GNUC__) || defined(__clang__)
#  define OL_PLUGIN_EXPORT __attribute__((visibility("default")))
#else
#  define OL_PLUGIN_EXPORT
#endif

/* ---- Workers [LH-14] ----------------------------------------------------- */

/* Runs on a thread the core creates. It should return soon after
 * waitForStop reports a stop request. */
typedef void (OL_CALL *ol_worker_fn)(ol_worker worker, void* userData) OL_NOEXCEPT_TYPE;

typedef struct ol_worker_desc {
    uint32_t structSize;
    uint32_t flags;      /* 0 */
    const char* name;    /* for logs and thread names */
    ol_worker_fn run;
    void* userData;
} ol_worker_desc;

/* ---- Configuration [CF-01..03] ------------------------------------------- */

typedef enum ol_config_scope {
    OL_CONFIG_PLUGIN = 0, /* the plugin's own table in OpenLoader.toml; read and write */
    OL_CONFIG_LOADER = 1  /* the loader's settings; read only [CF-03] */
} ol_config_scope_t;

/* ---- Console [LH-18] ----------------------------------------------------- */

typedef void (OL_CALL *ol_console_write_fn)(void* sink, const char* text) OL_NOEXCEPT_TYPE;

/* Where a command writes its output: the console, or a capture buffer when
 * the command runs through runCommand. Valid only during the command call. */
typedef struct ol_console_output {
    uint32_t structSize;
    uint32_t reserved;
    void* sink;
    ol_console_write_fn write; /* write(sink, text); text need not end in a newline */
} ol_console_output;

typedef ol_result (OL_CALL *ol_command_fn)(
    const char* args, const ol_console_output* output, void* userData) OL_NOEXCEPT_TYPE;

typedef struct ol_command_desc {
    uint32_t structSize;
    uint32_t thread;     /* OL_THREAD_* the handler runs on */
    const char* name;    /* 1..32 of [a-z0-9_.-]; unique per session */
    const char* help;    /* one line */
    ol_command_fn handler;
    void* userData;
} ol_command_desc;

/* ---- Environment and image identity [LH-22] ------------------------------ */

typedef enum ol_path_kind {
    OL_PATH_PLUGIN_DIR = 1,  /* the host's plugin directory */
    OL_PATH_CONFIG_FILE = 2, /* OpenLoader.toml; OL_ERR_NOT_FOUND when none */
    OL_PATH_PLUGIN_FILE = 3, /* the calling plugin's library */
    OL_PATH_DATA_DIR = 4,    /* the calling plugin's writable directory */
    OL_PATH_GAME_DIR = 5,    /* OL_ERR_UNAVAILABLE when the host does not say */
    OL_PATH_MOD_DIR = 6      /* OL_ERR_UNAVAILABLE when no mod is active */
} ol_path_kind_t;

typedef enum ol_manifest_state {
    OL_MANIFEST_NOT_LOADED = 0,
    OL_MANIFEST_VERIFIED = 1,
    OL_MANIFEST_REFUSED = 2  /* zero hooks; attach still succeeded */
} ol_manifest_state_t;

#define OL_IMAGE_HASH_PRESENT 0x1u /* the host supplied an image hash */
#define OL_IMAGE_HASH_PINNED  0x2u /* the manifest pinned a hash and it matched */

/* What the host said about the hosted image. The core never derives any of it
 * from image bytes. */
typedef struct ol_image_identity {
    uint32_t structSize;
    uint32_t manifestState; /* OL_MANIFEST_* */
    uint32_t flags;         /* OL_IMAGE_HASH_* */
    uint32_t siteCount;     /* verified manifest sites */
    char key[72];           /* the host's image key */
    char hash[72];          /* 64 lowercase hex digits, or "" */
} ol_image_identity;

/* ---- The core table ------------------------------------------------------ */

typedef struct ol_core_api {
    uint32_t structSize;
    uint32_t version; /* OL_API_VERSION of the core */

    /* -- results, environment --------------------------------------------- */

    /* ANY. The last failure of the calling plugin on the calling thread.
     * OL_ERR_NOT_FOUND when nothing failed yet. */
    ol_result (OL_CALL *getLastDetail)(ol_plugin self, ol_detail* out) OL_NOEXCEPT_TYPE;
    /* ANY. OL_CAP_* of this session; bits may be added while running (thread
     * latches), never removed before shutdown. */
    ol_result (OL_CALL *getCapabilities)(ol_plugin self, uint64_t* outCaps) OL_NOEXCEPT_TYPE;
    /* ANY. OL_PHASE_*. */
    ol_result (OL_CALL *getPhase)(ol_plugin self, uint32_t* outPhase) OL_NOEXCEPT_TYPE;
    /* ANY. [LH-22] */
    ol_result (OL_CALL *getImageIdentity)(ol_plugin self, ol_image_identity* out) OL_NOEXCEPT_TYPE;
    /* ANY. OL_PATH_*; text copy-out. */
    ol_result (OL_CALL *getPath)(ol_plugin self, uint32_t kind, char* buffer, size_t capacity,
                                 size_t* outLength) OL_NOEXCEPT_TYPE;
    /* ANY. level = ol_log_level_t. Lines carry the plugin id; a core may
     * rate-limit a plugin. */
    void (OL_CALL *log)(ol_plugin self, int32_t level, const char* text) OL_NOEXCEPT_TYPE;

    /* -- services ---------------------------------------------------------- */

    /* ANY. The table for serviceId (OL_SERVICE_*) at version >= minVersion
     * (OL_MAKE_VERSION). OL_ERR_UNSUPPORTED (the service's capability bit
     * is clear), OL_ERR_DENIED (the capability is present but the plugin's
     * manifest lacks the flag the service requires, e.g. research),
     * OL_ERR_UNSUPPORTED_VERSION (core's table older) or OL_ERR_NOT_FOUND
     * (unknown id). The table lives for the session. */
    ol_result (OL_CALL *queryService)(ol_plugin self, uint32_t serviceId, uint32_t minVersion,
                                      const void** outTable) OL_NOEXCEPT_TYPE;
    /* ANY. Publish a plugin table under a name (1..63 of [A-Za-z0-9_.-]).
     * table must stay valid until unpublishService returned OL_OK or the
     * plugin unloaded. OL_ERR_CONFLICT when the name is taken,
     * OL_ERR_STALE_HANDLE once the plugin's unload started. */
    ol_result (OL_CALL *publishService)(ol_plugin self, const char* name, uint32_t version,
                                        const void* table, ol_service* outService) OL_NOEXCEPT_TYPE;
    /* ANY [LH-08]. Withdraw: no new acquisitions; every lease holder gets
     * OL_EVENT_SERVICE_WITHDRAWN; waits up to timeoutMs for every lease to be
     * released. OL_OK when none is left (the table may be freed); OL_ERR_BUSY
     * when leases remain (the service stays withdrawn; call again). Unload
     * waits for leases the same way, after unloading the holders first.
     * Plugins that lease from each other have no such order and stay loaded. */
    ol_result (OL_CALL *unpublishService)(ol_plugin self, ol_service service, uint32_t timeoutMs) OL_NOEXCEPT_TYPE;
    /* ANY. Acquire a published service at version >= minVersion. */
    ol_result (OL_CALL *acquireService)(ol_plugin self, const char* name, uint32_t minVersion,
                                        ol_lease* outLease, const void** outTable) OL_NOEXCEPT_TYPE;
    /* ANY. The table must not be used after this returns. */
    ol_result (OL_CALL *releaseService)(ol_plugin self, ol_lease lease) OL_NOEXCEPT_TYPE;

    /* -- plugin registry [LH-05] ------------------------------------------ */

    /* ANY. Every plugin the core discovered, in load order then discovery
     * order. Array copy-out. */
    ol_result (OL_CALL *enumPlugins)(ol_plugin self, ol_plugin_record* out, uint32_t capacity,
                                     uint32_t* outCount) OL_NOEXCEPT_TYPE;
    /* ANY. By id. OL_ERR_NOT_FOUND when never discovered. */
    ol_result (OL_CALL *findPlugin)(ol_plugin self, const char* id, ol_plugin_record* out) OL_NOEXCEPT_TYPE;

    /* -- events ------------------------------------------------------------ */

    /* ANY. deliverOn = OL_THREAD_*: GAME/UI deliver on that thread (inline
     * when raised there, else queued to its next frame); ANY delivers inline
     * on the raising thread. Lower priority runs first; ties in subscription
     * order. OL_ERR_STALE_HANDLE once the plugin's unload started. */
    ol_result (OL_CALL *subscribe)(ol_plugin self, uint32_t eventId, uint32_t deliverOn, int32_t priority,
                                   ol_event_fn callback, void* userData,
                                   ol_subscription* outSubscription) OL_NOEXCEPT_TYPE;
    /* ANY. Returns once the callback is not running on another thread and
     * will not run again. Called from inside the subscription's own callback
     * it returns at once; that call still completes. */
    ol_result (OL_CALL *unsubscribe)(ol_plugin self, ol_subscription subscription) OL_NOEXCEPT_TYPE;
    /* ANY. The id for a named plugin event (1..63 of [A-Za-z0-9_.-]); the same
     * name gives the same id to every plugin for the session. */
    ol_result (OL_CALL *registerEvent)(ol_plugin self, const char* name, uint32_t* outEventId) OL_NOEXCEPT_TYPE;
    /* ANY. Raise a named event (id >= OL_EVENT_CUSTOM_FIRST) with up to
     * OL_EVENT_DATA_MAX bytes, delivered as ol_event_custom. */
    ol_result (OL_CALL *emitEvent)(ol_plugin self, uint32_t eventId, const void* data, uint32_t size) OL_NOEXCEPT_TYPE;

    /* -- threads [LH-21] --------------------------------------------------- */

    /* ANY. Mask of OL_THREAD_GAME / OL_THREAD_UI for the calling thread. */
    uint32_t (OL_CALL *currentThread)(ol_plugin self) OL_NOEXCEPT_TYPE;
    /* ANY. Run task once on thread (OL_THREAD_GAME or OL_THREAD_UI), never
     * inside this call. Tasks still queued when the plugin unloads are
     * dropped without running. */
    ol_result (OL_CALL *postTask)(ol_plugin self, uint32_t thread, ol_task_fn task,
                                  void* taskContext) OL_NOEXCEPT_TYPE;

    /* -- workers [LH-14] --------------------------------------------------- */

    /* ANY. Start desc->run on a new core-owned thread. */
    ol_result (OL_CALL *startWorker)(ol_plugin self, const ol_worker_desc* desc, ol_worker* outWorker) OL_NOEXCEPT_TYPE;
    /* ANY except the worker itself. Request a stop and wait up to timeoutMs
     * for run to return. OL_ERR_BUSY when it did not (the request stays).
     * Shutdown requests a stop for every worker and waits before unload; a
     * plugin whose worker never returns is marked faulted and its library is
     * not unmapped. */
    ol_result (OL_CALL *stopWorker)(ol_plugin self, ol_worker worker, uint32_t timeoutMs) OL_NOEXCEPT_TYPE;
    /* The worker's own thread. Blocks up to timeoutMs (event-driven, not a
     * poll): OL_OK as soon as a stop is requested, OL_ERR_TIMEOUT otherwise. */
    ol_result (OL_CALL *waitForStop)(ol_plugin self, ol_worker worker, uint32_t timeoutMs) OL_NOEXCEPT_TYPE;

    /* -- typed configuration [CF-01..03] ----------------------------------- */

    /* ANY. scope = OL_CONFIG_*. key is a dotted path inside the scope's table.
     * OL_ERR_NOT_FOUND (absent), OL_ERR_TYPE_MISMATCH (other type). */
    ol_result (OL_CALL *configGetBool)(ol_plugin self, uint32_t scope, const char* key, int32_t* outValue) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *configGetInt)(ol_plugin self, uint32_t scope, const char* key, int64_t* outValue) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *configGetFloat)(ol_plugin self, uint32_t scope, const char* key, double* outValue) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *configGetString)(ol_plugin self, uint32_t scope, const char* key, char* buffer,
                                         size_t capacity, size_t* outLength) OL_NOEXCEPT_TYPE;
    /* ANY. The plugin's own table only. The file is rewritten atomically; then
     * OL_EVENT_CONFIG_CHANGED fires. A set never changes a value's type
     * (OL_ERR_TYPE_MISMATCH). */
    ol_result (OL_CALL *configSetBool)(ol_plugin self, const char* key, int32_t value) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *configSetInt)(ol_plugin self, const char* key, int64_t value) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *configSetFloat)(ol_plugin self, const char* key, double value) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *configSetString)(ol_plugin self, const char* key, const char* value) OL_NOEXCEPT_TYPE;

    /* -- virtual file system [LH-16] --------------------------------------- */

    /* ANY. Same contract as the host's ol_vfs_read_fn: plugin archives and the
     * active mod first, then the host's VFS, then plain files. */
    ol_result (OL_CALL *vfsRead)(ol_plugin self, const char* virtualPath, void* buffer, size_t capacity,
                                 size_t* outBytesRead) OL_NOEXCEPT_TYPE;

    /* -- console [LH-18] --------------------------------------------------- */

    /* ANY. OL_ERR_CONFLICT when the name is taken, OL_ERR_STALE_HANDLE once
     * the plugin's unload started. */
    ol_result (OL_CALL *registerCommand)(ol_plugin self, const ol_command_desc* desc, ol_command* outCommand) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *unregisterCommand)(ol_plugin self, ol_command command) OL_NOEXCEPT_TYPE;
    /* Run one console line and capture its output (text copy-out). Runs
     * inline when the caller is on the command's thread (or it is ANY), else
     * OL_ERR_WRONG_THREAD; the command's own result is returned. */
    ol_result (OL_CALL *runCommand)(ol_plugin self, const char* line, char* outputBuffer, size_t capacity,
                                    size_t* outLength) OL_NOEXCEPT_TYPE;
} ol_core_api;

/* ---- v1 sizes ------------------------------------------------------------ */

#define OL_PLUGIN_MANIFEST_V1_SIZE \
    ((uint32_t)(offsetof(ol_plugin_manifest, reserved) + sizeof(uint32_t)))
#define OL_DEPENDENCY_V1_SIZE \
    ((uint32_t)(offsetof(ol_dependency, minVersion) + sizeof(const char*)))
#define OL_LOAD_PARAMS_V1_SIZE \
    ((uint32_t)(offsetof(ol_load_params, reserved) + sizeof(uint32_t)))
#define OL_WORKER_DESC_V1_SIZE \
    ((uint32_t)(offsetof(ol_worker_desc, userData) + sizeof(void*)))
#define OL_COMMAND_DESC_V1_SIZE \
    ((uint32_t)(offsetof(ol_command_desc, userData) + sizeof(void*)))
#define OL_CORE_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_core_api, runCommand) + sizeof(void (*)(void))))

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(sizeof(ol_plugin) == 8u, "ol handles are 8 bytes");
OL_STATIC_ASSERT(sizeof(ol_detail) == 272u, "ol_detail v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_event) == 24u, "ol_event v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_event_all_loaded) == 32u, "ol_event_all_loaded v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_event_frame) == 32u, "ol_event_frame v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_event_session) == 32u, "ol_event_session v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_event_config_changed) == 160u, "ol_event_config_changed v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_event_service) == 104u, "ol_event_service v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_event_custom) == 40u, "ol_event_custom v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_plugin_record) == 192u, "ol_plugin_record v1 layout changed");
OL_STATIC_ASSERT(OL_DEPENDENCY_V1_SIZE == 24u, "ol_dependency v1 layout changed");
OL_STATIC_ASSERT(OL_PLUGIN_MANIFEST_V1_SIZE == 64u, "ol_plugin_manifest v1 layout changed");
OL_STATIC_ASSERT(OL_LOAD_PARAMS_V1_SIZE == 48u, "ol_load_params v1 layout changed");
OL_STATIC_ASSERT(OL_WORKER_DESC_V1_SIZE == 32u, "ol_worker_desc v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_console_output) == 24u, "ol_console_output v1 layout changed");
OL_STATIC_ASSERT(OL_COMMAND_DESC_V1_SIZE == 40u, "ol_command_desc v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_image_identity) == 160u, "ol_image_identity v1 layout changed");
OL_STATIC_ASSERT(OL_CORE_API_V1_SIZE == 280u, "ol_core_api v1 layout changed");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_API_H */
