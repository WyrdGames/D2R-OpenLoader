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
 * <openloader/host/attach.h> - the OpenLoader host-attach interface, v1.
 *
 * A host process loads OpenLoaderCore.dll with a plain LoadLibrary, describes
 * the image it has mapped (ol_host_attach_info), hands the core a table of
 * host services (ol_host_services) and calls ol_host_attach. The core returns
 * the callbacks the host drives (ol_core_callbacks). At exit the host calls
 * ol_host_detach. Design notes: docs/design/host-attach.md.
 *
 * FROZEN at v1. Later versions may only ADD: new trailing struct fields, new
 * status codes, new exports. Field order, field meaning and existing values
 * never change.
 *
 * Contracts every host and the core rely on (details in the design doc):
 *
 *  1. structSize growth. Every struct starts with uint32_t structSize. A
 *     struct the host passes in must have structSize >= its OL_*_V1_SIZE,
 *     else the call fails with OL_ERR_BAD_STRUCT_SIZE. The core reads only
 *     the fields it knows that lie inside structSize; a field past structSize
 *     is treated as absent (null / unavailable). A host built against a newer
 *     header (larger struct) therefore works with an older core.
 *
 *  2. No exception crosses this ABI. Every exported ol_host_* function is
 *     noexcept; an internal failure returns OL_ERR_INTERNAL and leaves the
 *     core detached. Callbacks and tasks the core hands out are noexcept.
 *     Host services must not let a C++ exception, longjmp or SEH unwind
 *     escape into the core.
 *
 *  3. No PE header is required at moduleBase. moduleBase and moduleSize are
 *     the authoritative bounds of the hosted image; the core never reads
 *     outside them and never derives a size from in-image headers. A host may
 *     clear or rewrite the image's headers before attaching. Header
 *     inspection by the core is advisory (log only). Image identity is the
 *     host's imageKey, the optional imageHash and the manifest's per-site
 *     hashes.
 *
 *  4. Strings are UTF-8. Every const char* in this header is a
 *     NUL-terminated UTF-8 string; paths are UTF-8 and never interpreted in
 *     the ANSI code page. Strings the core passes to a host service are valid
 *     only during that call.
 *
 *  5. Null service = unavailable. A null function pointer in
 *     ol_host_services (or one past structSize) makes that capability
 *     unavailable; it is never an error and never a crash. userData is passed
 *     unchanged to every host service.
 *
 *  6. Threading. ol_host_get_interface_version may be called from any thread
 *     at any time. ol_host_attach and ol_host_detach are called from one
 *     thread (the host's control thread), never concurrently. The host calls
 *     the core callbacks only after attach returned OL_OK and before it calls
 *     detach; no callback may be running or start once detach is called.
 *     onFrame, onGameCreate and onGameDestroy run on the game thread; onUiFrame
 *     runs on the UI thread (which may be the game thread); each is always
 *     called from the same thread. onShutdown runs once, on the control or
 *     game thread, after the last frame callback. The core may call host
 *     services from any thread, concurrently, from attach until detach
 *     returns.
 *
 *  7. Lifetimes. The core copies what it needs during ol_host_attach: the
 *     ol_host_attach_info struct, every string it points to and the manifest
 *     buffers with their names and bytes, the
 *     ol_host_services struct and the ol_core_callbacks buffer need only live
 *     until ol_host_attach returns. userData (and whatever the host services
 *     use) and the whole range [moduleBase, moduleBase + moduleSize) must stay
 *     valid and mapped until ol_host_detach returns.
 *
 *  8. Quiescence and patching. No thread may execute code of the hosted image
 *     while ol_host_attach or ol_host_detach runs (the host starts the image
 *     after attach returns and stops it before detach). Inside
 *     [moduleBase, moduleBase + moduleSize) the core may change page
 *     protections and write and later restore hook bytes, pointer slots and
 *     import slots named by the verified manifest; it restores the original
 *     bytes and protections before ol_host_detach returns.
 */

/* The Wave 0 draft header used the guard OPENLOADER_HOST_ATTACH_H and has a
 * different ol_host_attach_info layout. Seeing both in one translation unit
 * is always a build error, never a silent mix. */
#if defined(OPENLOADER_HOST_ATTACH_H)
#  error "the Wave 0 draft attach.h (core/attach/include) and the v1 <openloader/host/attach.h> (sdk/include) must not be mixed"
#endif

#ifndef OPENLOADER_SDK_HOST_ATTACH_H
#define OPENLOADER_SDK_HOST_ATTACH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <openloader/session_policy.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
#  if defined(OPENLOADER_CORE_EXPORTS)
#    define OL_HOST_API __declspec(dllexport)
#  else
#    define OL_HOST_API __declspec(dllimport)
#  endif
#  define OL_CALL __cdecl
#else
#  define OL_HOST_API
#  define OL_CALL
#endif

/* OL_NOEXCEPT: noexcept on functions in C++, empty in C.
 * OL_NOEXCEPT_TYPE: noexcept on function-pointer typedefs, which C++ allows
 * from C++17 (where it is part of the type); empty in C and older C++. */
#if defined(__cplusplus)
#  define OL_NOEXCEPT noexcept
#  if (defined(_MSVC_LANG) && _MSVC_LANG >= 201703L) || __cplusplus >= 201703L
#    define OL_NOEXCEPT_TYPE noexcept
#  else
#    define OL_NOEXCEPT_TYPE
#  endif
#else
#  define OL_NOEXCEPT
#  define OL_NOEXCEPT_TYPE
#endif

#if defined(__cplusplus)
#  define OL_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#else
#  define OL_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#endif

/* The interface version this header describes. A host passes the version it
 * was built against, never above ol_host_get_interface_version(). */
#define OL_HOST_ATTACH_INTERFACE_VERSION 1u

/* Status codes. 0..-6 are the original set; -7..-9 complete v1. */
typedef enum ol_status {
    OL_OK = 0,
    OL_ERR_INVALID_ARG = -1,
    OL_ERR_BAD_STRUCT_SIZE = -2,
    OL_ERR_UNSUPPORTED_VERSION = -3,
    OL_ERR_ALREADY_ATTACHED = -4,
    OL_ERR_NOT_ATTACHED = -5,
    OL_ERR_INTERNAL = -6,
    OL_ERR_NOT_FOUND = -7,        /* vfsRead: no such virtual path */
    OL_ERR_BUFFER_TOO_SMALL = -8, /* vfsRead: *outBytesRead holds the size */
    OL_ERR_UNAVAILABLE = -9       /* service present but cannot serve now */
} ol_status_t;

typedef enum ol_log_level {
    OL_LOG_TRACE = 0,
    OL_LOG_DEBUG = 1,
    OL_LOG_INFO = 2,
    OL_LOG_WARN = 3,
    OL_LOG_ERROR = 4
} ol_log_level_t;

/* ---- Host services (implemented by the host, called by the core) -------- */

/* A log line from the core. level is an ol_log_level_t (a host treats an
 * unknown level as OL_LOG_ERROR). subsystem and message are UTF-8 and valid
 * only during the call. Called from any thread, concurrently. */
typedef void (OL_CALL *ol_log_fn)(int32_t level, const char* subsystem, const char* message, void* userData);

/* A core task. Implemented by the core; the host runs it on the game thread. */
typedef void (OL_CALL *ol_task_fn)(void* taskContext) OL_NOEXCEPT_TYPE;

/* Queue `task` to run later, exactly once, on the game thread. The host never
 * runs it inside this call. Returns OL_OK when accepted, OL_ERR_UNAVAILABLE
 * when the host cannot accept tasks now. The host runs or discards every
 * accepted task before it calls ol_host_detach, and never runs one after.
 * Called from any thread. */
typedef int32_t (OL_CALL *ol_post_game_thread_fn)(ol_task_fn task, void* taskContext, void* userData);

/* Read the whole file `virtualPath` (UTF-8, '/'-separated, relative) from the
 * host's virtual file system.
 *  - fits:        copy it, *outBytesRead = size, return OL_OK;
 *  - too small:   *outBytesRead = size, return OL_ERR_BUFFER_TOO_SMALL
 *                 (buffer contents unspecified; buffer may be NULL when
 *                 bufferCapacity is 0, which is a size query);
 *  - missing:     return OL_ERR_NOT_FOUND.
 * outBytesRead is never NULL. Called from any thread, concurrently. */
typedef int32_t (OL_CALL *ol_vfs_read_fn)(
    const char* virtualPath,
    void* buffer,
    size_t bufferCapacity,
    size_t* outBytesRead,
    void* userData);

typedef enum ol_symbol_kind {
    OL_SYM_FN = 1,    /* address of a game function */
    OL_SYM_FIELD = 2, /* position of a member inside a game object */
    OL_SYM_CONST = 3, /* a game constant */
    OL_SYM_VAR = 4    /* address of a game global */
} ol_symbol_kind_t;

typedef enum ol_symbol_status {
    OL_SYM_OK = 0,        /* *outValue is set */
    OL_SYM_NOT_FOUND = 1, /* no `name` of this kind; *outValue is untouched */
    OL_SYM_BAD_ARGS = 2   /* null name or outValue, or unknown kind */
} ol_symbol_status_t;

/* Returns an ol_symbol_status_t; called from any thread, and a name's answer is fixed for the session. */
typedef int32_t (OL_CALL *ol_resolve_game_symbol_fn)(const char* name, uint32_t kind, uint64_t* outValue, void* userData);

/* ---- Attach input -------------------------------------------------------- */

/* One manifest section held in host memory; it replaces the file of the same name. */
typedef struct ol_host_manifest_buffer {
    const char* name;  /* "<section>.toml", non-null, non-empty, unique */
    const char* bytes; /* UTF-8 TOML; non-null when byteLength > 0; NUL not required */
    size_t byteLength; /* exact length of bytes */
} ol_host_manifest_buffer;

typedef struct ol_host_attach_info {
    uint32_t structSize;       /* >= OL_HOST_ATTACH_INFO_V1_SIZE */
    uint32_t interfaceVersion; /* 1..ol_host_get_interface_version() */
    void* moduleBase;          /* hosted image base; non-null; authoritative */
    size_t moduleSize;         /* bytes readable from moduleBase; > 0 */
    const char* imageKey;      /* host-chosen key, 1..64 of [A-Za-z0-9_.-];
                                  must equal the manifest's [image] key */
    const char* manifestPath;  /* a schema-v2 section file, or a directory
                                  whose *.toml section files are merged */
    const char* configPath;    /* OpenLoader.toml; NULL or "" = none */
    const char* pluginDir;     /* plugin directory; NULL or "" = none */
    const char* imageHash;     /* SHA-256 identifying the hosted image, as 64
                                  lowercase hex digits; NULL or "" = none.
                                  Host-supplied; the core never computes it. */
    const char* gameVersion;      /* Detected game data version string (e.g. from .build.info) or profile fallback; NULL or "" = unknown */
    const char* gameBuild;        /* Detected game data build name string or profile fallback; NULL or "" = unknown */
    uint32_t dataBuildNumber;     /* Numeric active game/data build number; 0 = unknown */
    uint32_t launchPlatform;      /* Launch platform identifier; 0 = unspecified */
    uint32_t runtimeFlags;        /* Runtime flag bitmask; 0 = none */
    uint32_t reserved0;           /* must be 0; pads trailing fields to 8-byte boundary */
    /* Non-empty = the whole manifest; manifestPath is then never read. Pass it NULL, so a core without these fields refuses. */
    const ol_host_manifest_buffer* manifestBuffers; /* NULL = load manifestPath */
    uint32_t manifestBufferCount; /* 0 exactly when manifestBuffers is NULL */
    uint32_t reserved1;           /* must be 0 */
    /* NULL or omitted (structSize smaller than offset end) defaults to OL_SESSION_MODE_SINGLE_PLAYER, allowDevTools=1, serverManaged=0, policyFlags=OL_POLICY_ALLOW_ALL_DEV. */
    const ol_session_policy* sessionPolicy;
} ol_host_attach_info;

/* Defined in <openloader/host/backend/render_audio.h> and <openloader/host/backend/ui_ext.h>; including them here would be circular. */
struct ol_render_audio_backend;
struct ol_ui_ext_backend;

typedef struct ol_host_services {
    uint32_t structSize; /* >= OL_HOST_SERVICES_V1_SIZE */
    uint32_t reserved;   /* must be 0 */
    void* userData;      /* passed unchanged to every service below */
    ol_log_fn logSink;                       /* NULL = core logs to stderr */
    ol_post_game_thread_fn postToGameThread; /* NULL = unavailable */
    ol_vfs_read_fn vfsRead;                  /* NULL = plain files only */
    ol_resolve_game_symbol_fn resolveGameSymbol; /* NULL = no game symbols */
    const struct ol_render_audio_backend* renderAudio; /* NULL = render/audio backend unavailable */
    const struct ol_ui_ext_backend* uiExt; /* NULL = UI extension backend unavailable */
    /* Later versions append optional per-area backends here. */
} ol_host_services;

/* ---- Core callbacks (implemented by the core, called by the host) -------- */

typedef void (OL_CALL *ol_frame_cb)(uint64_t frameIndex) OL_NOEXCEPT_TYPE;
typedef void (OL_CALL *ol_ui_frame_cb)(uint64_t frameIndex) OL_NOEXCEPT_TYPE;
typedef void (OL_CALL *ol_game_lifecycle_cb)(uint32_t sessionId) OL_NOEXCEPT_TYPE;
typedef void (OL_CALL *ol_shutdown_cb)(void) OL_NOEXCEPT_TYPE;

/* An item activated in a game grid; the host sets structSize (>= V1 size). */
typedef struct ol_item_grid_event {
    uint32_t structSize;
    uint32_t flags;
    void* player;         /* the game's player unit */
    void* item;           /* the game's item unit */
    uint32_t action;      /* the plugin SDK's ItemInteractions action value */
    uint32_t inputSource; /* the plugin SDK's ItemInteractions input source value */
    uint32_t modifiers;
    uint32_t container;   /* the plugin SDK's item container value */
    int32_t inventoryPage;
    int32_t cellX;
    int32_t cellY;
} ol_item_grid_event;

/* Game events. A nonzero result means the core consumed the event and the host must not pass it on to the game. */
typedef void (OL_CALL *ol_overlay_frame_cb)(void) OL_NOEXCEPT_TYPE;
typedef int32_t (OL_CALL *ol_key_event_cb)(uint32_t virtualKey, uint32_t down) OL_NOEXCEPT_TYPE;
typedef int32_t (OL_CALL *ol_ui_message_cb)(void* nativeMessage) OL_NOEXCEPT_TYPE;
typedef int32_t (OL_CALL *ol_item_grid_event_cb)(const ol_item_grid_event* event) OL_NOEXCEPT_TYPE;
/* clientId == OL_PLUGIN_PACKET_FROM_HOST means host->client; any other value is client->host. */
#define OL_PLUGIN_PACKET_FROM_HOST 0xFFFFFFFFu
typedef void (OL_CALL *ol_plugin_packet_cb)(uint32_t clientId, const uint8_t* packet, size_t size) OL_NOEXCEPT_TYPE;
typedef void* (OL_CALL *ol_saved_page_load_begin_cb)(void* game, void* player) OL_NOEXCEPT_TYPE;
typedef int32_t (OL_CALL *ol_saved_page_place_cb)(void* token, void* game, void* player, void** item, void** parentSlot) OL_NOEXCEPT_TYPE;
typedef int32_t (OL_CALL *ol_saved_page_load_end_cb)(void* token, int32_t loadSucceeded) OL_NOEXCEPT_TYPE;
typedef int32_t (OL_CALL *ol_native_page_grid_dimensions_cb)(uint32_t* width, uint32_t* height) OL_NOEXCEPT_TYPE;
typedef int32_t (OL_CALL *ol_read_plugin_resource_cb)(
    const char* virtualPath,
    void* buffer,
    size_t bufferCapacity,
    size_t* outBytesRead) OL_NOEXCEPT_TYPE;

typedef struct ol_page_use {
    uint64_t handle;
    uint64_t revision;
    uint32_t width;
    uint32_t height;
} ol_page_use;

typedef struct ol_grid_claim {
    uint64_t ownerToken;
    uint64_t page;
    void* grid;
    uint8_t isSet;
    uint8_t reserved[7];
} ol_grid_claim;

typedef struct ol_resolved_page {
    void* player;
    uint32_t width;
    uint32_t height;
} ol_resolved_page;

typedef struct ol_item_tooltip_contribution {
    uint32_t structSize;
    uint32_t placement; /* ItemTooltipPosition: 0=Top, 1=Bottom, 2=AboveAnchor, 3=BelowAnchor */
    int32_t priority;
    uint32_t reserved;
    const char* text;
    const char* anchor;
    uint32_t region;   /* ItemTooltipRegion: 0=Description, 1=Attributes, 2=ActionFooter */
    uint32_t anchorId; /* ItemTooltipAnchor: 0..10 */
    uint32_t fallback; /* ItemTooltipFallback: 0=Omit, 1=RegionTop, 2=RegionBottom */
    int32_t slot;
} ol_item_tooltip_contribution;

typedef void (OL_CALL *ol_item_tooltip_contribution_visitor_fn)(
    const ol_item_tooltip_contribution* contribution,
    void* userData);

typedef bool (OL_CALL *ol_check_inventory_page_cb)(intptr_t owner) OL_NOEXCEPT_TYPE;
typedef void (OL_CALL *ol_dispatch_monster_death_cb)(const void* eventData, uint32_t eventSize) OL_NOEXCEPT_TYPE;
typedef uint32_t (OL_CALL *ol_inventory_resolve_page_cb)(
    uint64_t ownerToken,
    uint64_t page,
    ol_resolved_page* out) OL_NOEXCEPT_TYPE;
typedef uint32_t (OL_CALL *ol_inventory_local_page_move_cb)(
    uint64_t ownerToken,
    uint64_t page,
    uint32_t kind,
    uint32_t x,
    uint32_t y) OL_NOEXCEPT_TYPE;
typedef uint32_t (OL_CALL *ol_inventory_move_page_to_stock_cb)(
    uint64_t ownerToken,
    uint64_t page,
    int32_t x,
    int32_t y) OL_NOEXCEPT_TYPE;
typedef uint32_t (OL_CALL *ol_inventory_move_stock_to_page_cb)(
    uint64_t ownerToken,
    uint64_t page,
    int32_t x,
    int32_t y) OL_NOEXCEPT_TYPE;
typedef bool (OL_CALL *ol_inventory_acquire_page_use_cb)(ol_page_use* out) OL_NOEXCEPT_TYPE;
typedef void (OL_CALL *ol_inventory_release_page_use_cb)(const ol_page_use* use) OL_NOEXCEPT_TYPE;
typedef bool (OL_CALL *ol_inventory_page_use_valid_cb)(const ol_page_use* use) OL_NOEXCEPT_TYPE;
typedef bool (OL_CALL *ol_inventory_page_cell_of_cb)(
    void* item,
    const ol_page_use* use,
    int32_t* outX,
    int32_t* outY) OL_NOEXCEPT_TYPE;
typedef bool (OL_CALL *ol_inventory_page_snapshot_cb)(
    void* inventory,
    const ol_page_use* use,
    void** outItems,
    uint32_t capacity,
    uint32_t* outCount) OL_NOEXCEPT_TYPE;
typedef bool (OL_CALL *ol_inventory_page_snapshot_consistent_cb)(
    void* inventory,
    void* const* items,
    uint32_t count) OL_NOEXCEPT_TYPE;
typedef bool (OL_CALL *ol_inventory_charm_container_active_cb)(uint8_t page) OL_NOEXCEPT_TYPE;
typedef uint32_t (OL_CALL *ol_inventory_inactive_charm_tint_cb)(void) OL_NOEXCEPT_TYPE;
typedef uint32_t (OL_CALL *ol_inventory_evaluate_item_policy_cb)(
    uint64_t page,
    void* item,
    uint32_t reason,
    uint32_t* outDecision) OL_NOEXCEPT_TYPE;
typedef uint32_t (OL_CALL *ol_panel_classify_grid_widget_cb)(void* grid, ol_grid_claim* out) OL_NOEXCEPT_TYPE;
typedef uint32_t (OL_CALL *ol_panel_apply_page_grid_cb)(void* grid, const ol_resolved_page* page) OL_NOEXCEPT_TYPE;
typedef bool (OL_CALL *ol_panel_grid_accepts_page_cb)(void* grid, const ol_resolved_page* page) OL_NOEXCEPT_TYPE;
typedef bool (OL_CALL *ol_panel_player_page_open_with_stock_inventory_cb)(void) OL_NOEXCEPT_TYPE;
typedef bool (OL_CALL *ol_shared_event_run_item_tooltip_listeners_cb)(
    void* item,
    ol_item_tooltip_contribution_visitor_fn visitor,
    void* userData) OL_NOEXCEPT_TYPE;

typedef void (OL_CALL *ol_panel_child_layout_visitor_fn)(
    const char* fullName,
    void* userData);

typedef uint8_t (OL_CALL *ol_panel_visit_child_layouts_cb)(
    void* userData,
    uint32_t stockPanel,
    uint8_t controllerLayout,
    ol_panel_child_layout_visitor_fn visitor,
    void* visitorUserData) OL_NOEXCEPT_TYPE;

typedef void (OL_CALL *ol_keybind_action_visitor_fn)(
    int32_t actionId,
    const char* category,
    const char* displayName,
    void* userData);

typedef uint32_t (OL_CALL *ol_keybind_enum_actions_cb)(
    void* userData,
    ol_keybind_action_visitor_fn visitor,
    void* visitorUserData) OL_NOEXCEPT_TYPE;

typedef uint8_t (OL_CALL *ol_keybind_assign_cb)(
    void* userData,
    int32_t actionId,
    int32_t slot,
    uint32_t encodedKey,
    const char** errOut) OL_NOEXCEPT_TYPE;

typedef uint8_t (OL_CALL *ol_keybind_clear_cb)(
    void* userData,
    int32_t actionId,
    int32_t slot) OL_NOEXCEPT_TYPE;

typedef const char* (OL_CALL *ol_keybind_action_name_cb)(
    void* userData,
    int32_t actionId) OL_NOEXCEPT_TYPE;

typedef const char* (OL_CALL *ol_keybind_key_text_cb)(
    void* userData,
    int32_t actionId,
    int32_t slot) OL_NOEXCEPT_TYPE;

typedef uint8_t (OL_CALL *ol_keybind_is_bound_cb)(
    void* userData,
    int32_t actionId,
    int32_t slot) OL_NOEXCEPT_TYPE;

typedef enum ol_keybind_panel_event_kind {
    OL_KEYBIND_PANEL_EVENT_CAPTURE_STATE = 0,
    OL_KEYBIND_PANEL_EVENT_RESET_DEFAULTS = 1,
    OL_KEYBIND_PANEL_EVENT_SAVE_CUSTOM_DEFAULTS = 2,
    OL_KEYBIND_PANEL_EVENT_RESTORE_CUSTOM_DEFAULTS = 3,
    OL_KEYBIND_PANEL_EVENT_DELETE_CUSTOM_DEFAULTS = 4,
} ol_keybind_panel_event_kind;

typedef void (OL_CALL *ol_keybind_panel_event_cb)(
    void* userData,
    uint32_t eventKind,
    uint32_t arg) OL_NOEXCEPT_TYPE;

typedef struct ol_panel_controller_route {
    uint32_t structSize;
    uint32_t placement; /* 1 = AfterPlayerInventory */
    uint32_t flags;     /* 1 = PairWithPlayerInventory */
    uint32_t reserved;
    const char* panelName;
    const char* labelKey;
    uint8_t dirty;
    uint8_t applied;
    uint8_t active; /* 1 = Published/Active, 0 = Staged */
    uint8_t reserved2[5];
} ol_panel_controller_route;

typedef void (OL_CALL *ol_panel_controller_route_visitor_fn)(
    const ol_panel_controller_route* route,
    void* userData);

typedef uint8_t (OL_CALL *ol_panel_visit_controller_routes_cb)(
    void* userData,
    uint8_t clearDirty,
    ol_panel_controller_route_visitor_fn visitor,
    void* visitorUserData) OL_NOEXCEPT_TYPE;

typedef uint8_t (OL_CALL *ol_panel_set_controller_route_active_cb)(
    void* userData,
    uint8_t active) OL_NOEXCEPT_TYPE;

/* TCP/IP environment handshake; clientId is the game's server-side client id. Without these callbacks a host refuses TCP/IP joins. */
typedef enum ol_tcpenv_outgoing {
    OL_TCPENV_OUT_FORWARD = 0,    /* send the packet now */
    OL_TCPENV_OUT_QUEUED = 1,     /* the core copied it and sends it after admission */
    OL_TCPENV_OUT_NO_SESSION = 2, /* no environment session: end the TCP/IP session */
    OL_TCPENV_OUT_OVERFLOW = 3    /* the pre-admission queue is full: end the TCP/IP session */
} ol_tcpenv_outgoing;

/* Client: sends the local environment manifest to the host; 0 on transport failure. */
typedef uint8_t (OL_CALL *ol_tcpenv_deliver_client_manifest_cb)(void* userData) OL_NOEXCEPT_TYPE;
/* Client: classifies an outgoing game packet; returns an ol_tcpenv_outgoing value. */
typedef int32_t (OL_CALL *ol_tcpenv_classify_outgoing_cb)(
    void* userData,
    const uint8_t* packet,
    uint32_t size) OL_NOEXCEPT_TYPE;
/* Host: 1 when the client's manifest matched the host environment. */
typedef uint8_t (OL_CALL *ol_tcpenv_admit_cb)(void* userData, uint32_t clientId) OL_NOEXCEPT_TYPE;
/* Host: 1 while the client holds a current, admitted environment record. */
typedef uint8_t (OL_CALL *ol_tcpenv_is_admitted_cb)(void* userData, uint32_t clientId) OL_NOEXCEPT_TYPE;
/* Host: drops the client's environment record and its plugin-channel peers. */
typedef void (OL_CALL *ol_tcpenv_forget_client_cb)(void* userData, uint32_t clientId) OL_NOEXCEPT_TYPE;
/* Clears every environment record, reassembly buffer and queued packet. */
typedef void (OL_CALL *ol_tcpenv_reset_cb)(void* userData) OL_NOEXCEPT_TYPE;
/* Returns 1 when levelId is a plugin-registered custom town level, 0 otherwise.
 * Lock-free on the hot path; safe to call from any thread while attached. */
typedef uint8_t (OL_CALL *ol_is_custom_town_level_cb)(uint32_t levelId) OL_NOEXCEPT_TYPE;

/* The host sets structSize to the size of its buffer (>= V1 size) before the
 * call. On OL_OK the core zero-fills and fills the fields it knows that fit,
 * and sets structSize to the number of bytes it wrote; on any error every
 * field the core wrote is null. A null callback is simply not called. */
typedef struct ol_core_callbacks {
    uint32_t structSize;
    uint32_t reserved; /* written as 0 */
    ol_frame_cb onFrame;
    ol_ui_frame_cb onUiFrame;
    ol_game_lifecycle_cb onGameCreate;
    ol_game_lifecycle_cb onGameDestroy;
    ol_shutdown_cb onShutdown;
    ol_overlay_frame_cb onOverlayFrame;    /* once per rendered overlay frame */
    ol_key_event_cb onKeyEvent;            /* down is 1 on press, 0 on release */
    ol_ui_message_cb onUiMessage;          /* a UI message the game is about to handle */
    ol_item_grid_event_cb onItemGridEvent; /* before the game acts on the item */
    ol_plugin_packet_cb onPluginPacket;    /* a plugin-channel packet; `packet` is valid during the call */
    ol_saved_page_load_begin_cb onSavedPageLoadBegin;
    ol_saved_page_place_cb onSavedPagePlace;
    ol_saved_page_load_end_cb onSavedPageLoadEnd;
    ol_native_page_grid_dimensions_cb onNativePageGridDimensions;
    ol_read_plugin_resource_cb readPluginResource; /* reads a published plugin resource by virtual path */
    ol_check_inventory_page_cb onCheckInventoryPage;
    ol_dispatch_monster_death_cb onDispatchMonsterDeath;
    ol_inventory_resolve_page_cb onInventoryResolvePage;
    ol_inventory_local_page_move_cb onInventoryLocalPageMove;
    ol_inventory_move_page_to_stock_cb onInventoryMovePageToStock;
    ol_inventory_move_stock_to_page_cb onInventoryMoveStockToPage;
    ol_inventory_acquire_page_use_cb onInventoryAcquirePageUse;
    ol_inventory_release_page_use_cb onInventoryReleasePageUse;
    ol_inventory_page_use_valid_cb onInventoryPageUseValid;
    ol_inventory_page_cell_of_cb onInventoryPageCellOf;
    ol_inventory_page_snapshot_cb onInventoryPageSnapshot;
    ol_inventory_page_snapshot_consistent_cb onInventoryPageSnapshotConsistent;
    ol_inventory_charm_container_active_cb onInventoryCharmContainerActive;
    ol_inventory_inactive_charm_tint_cb onInventoryInactiveCharmTint;
    ol_inventory_evaluate_item_policy_cb onInventoryEvaluateItemPolicy;
    ol_panel_classify_grid_widget_cb onPanelClassifyGridWidget;
    ol_panel_apply_page_grid_cb onPanelApplyPageGrid;
    ol_panel_grid_accepts_page_cb onPanelGridAcceptsPage;
    ol_panel_player_page_open_with_stock_inventory_cb onPanelPlayerPageOpenWithStockInventory;
    ol_shared_event_run_item_tooltip_listeners_cb onSharedEventRunItemTooltipListeners;
    ol_panel_visit_child_layouts_cb onPanelVisitChildLayouts;
    ol_keybind_enum_actions_cb onKeybindEnumActions;
    ol_keybind_assign_cb onKeybindAssign;
    ol_keybind_clear_cb onKeybindClear;
    ol_keybind_action_name_cb onKeybindActionName;
    ol_keybind_key_text_cb onKeybindKeyText;
    ol_keybind_is_bound_cb onKeybindIsBound;
    ol_keybind_panel_event_cb onKeybindPanelEvent;
    ol_panel_visit_controller_routes_cb onPanelVisitControllerRoutes;
    ol_panel_set_controller_route_active_cb onPanelSetControllerRouteActive;
    ol_tcpenv_deliver_client_manifest_cb tcpenvDeliverClientManifest;
    ol_tcpenv_classify_outgoing_cb tcpenvClassifyOutgoing;
    ol_tcpenv_admit_cb tcpenvAdmit;
    ol_tcpenv_is_admitted_cb tcpenvIsAdmitted;
    ol_tcpenv_forget_client_cb tcpenvForgetClient;
    ol_tcpenv_reset_cb tcpenvReset;
    ol_is_custom_town_level_cb isCustomTownLevel;
} ol_core_callbacks;

/* ---- v1 sizes and the growth rule ---------------------------------------- */

#define OL_HOST_ATTACH_INFO_V1_SIZE \
    ((uint32_t)(offsetof(ol_host_attach_info, imageHash) + sizeof(const char*)))
#define OL_HOST_SERVICES_V1_SIZE \
    ((uint32_t)(offsetof(ol_host_services, vfsRead) + sizeof(ol_vfs_read_fn)))
#define OL_CORE_CALLBACKS_V1_SIZE \
    ((uint32_t)(offsetof(ol_core_callbacks, onShutdown) + sizeof(ol_shutdown_cb)))
#define OL_ITEM_GRID_EVENT_V1_SIZE \
    ((uint32_t)(offsetof(ol_item_grid_event, cellY) + sizeof(int32_t)))
#define OL_ITEM_TOOLTIP_CONTRIBUTION_V1_SIZE \
    ((uint32_t)(offsetof(ol_item_tooltip_contribution, anchor) + sizeof(const char*)))

/* True when `field` of the struct at `ptr` (of type `type`) lies inside the
 * struct's structSize, i.e. the writer knew about it. */
#define OL_STRUCT_HAS_FIELD(ptr, type, field) \
    ((size_t)(ptr)->structSize >= offsetof(type, field) + sizeof(((type*)0)->field))

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(OL_HOST_ATTACH_INFO_V1_SIZE == 64u, "ol_host_attach_info v1 layout changed");
OL_STATIC_ASSERT(offsetof(ol_host_attach_info, sessionPolicy) == 112u, "ol_host_attach_info sessionPolicy offset changed");
OL_STATIC_ASSERT(sizeof(ol_host_attach_info) == 120u, "ol_host_attach_info layout changed");
OL_STATIC_ASSERT(OL_HOST_SERVICES_V1_SIZE == 40u, "ol_host_services v1 layout changed");
OL_STATIC_ASSERT(OL_CORE_CALLBACKS_V1_SIZE == 48u, "ol_core_callbacks v1 layout changed");
OL_STATIC_ASSERT(OL_ITEM_GRID_EVENT_V1_SIZE == 52u, "ol_item_grid_event v1 layout changed");
OL_STATIC_ASSERT(OL_ITEM_TOOLTIP_CONTRIBUTION_V1_SIZE == 32u, "ol_item_tooltip_contribution v1 layout changed");
#endif

/* ---- Exports of OpenLoaderCore.dll --------------------------------------- */

typedef uint32_t (OL_CALL *ol_host_get_interface_version_fn)(void) OL_NOEXCEPT_TYPE;
typedef int32_t (OL_CALL *ol_host_attach_fn)(
    const ol_host_attach_info* info,
    const ol_host_services* services,
    ol_core_callbacks* outCallbacks) OL_NOEXCEPT_TYPE;
typedef int32_t (OL_CALL *ol_host_detach_fn)(void) OL_NOEXCEPT_TYPE;

/* The highest interface version this core implements. Any thread, any time,
 * attached or not. */
OL_HOST_API uint32_t OL_CALL ol_host_get_interface_version(void) OL_NOEXCEPT;

/* Validates every input first and fails closed without side effects:
 *   null pointer, moduleBase null, moduleSize 0, malformed imageKey or
 *   imageHash, empty manifestPath without manifest
 *   buffers, inconsistent manifest buffers, nonzero
 *   reserved                                         -> OL_ERR_INVALID_ARG
 *   structSize below V1                              -> OL_ERR_BAD_STRUCT_SIZE
 *   interfaceVersion 0 or above the core's           -> OL_ERR_UNSUPPORTED_VERSION
 *   already attached                                 -> OL_ERR_ALREADY_ATTACHED
 *   internal failure (state rolled back)             -> OL_ERR_INTERNAL
 * Then it loads the manifest, checks every site's hash against moduleBase,
 * applies attach-time hooks, loads plugins and fills outCallbacks. A manifest
 * that fails to load or verify is NOT an attach failure: the call returns
 * OL_OK with zero hooks installed and the failure logged at OL_LOG_ERROR. */
OL_HOST_API int32_t OL_CALL ol_host_attach(
    const ol_host_attach_info* info,
    const ol_host_services* services,
    ol_core_callbacks* outCallbacks) OL_NOEXCEPT;

/* Unloads plugins in reverse load order, removes every hook, stops core
 * workers and stops calling host services before it returns. Returns
 * OL_ERR_NOT_ATTACHED when not attached. A later ol_host_attach starts a
 * fresh session. The host calls it before FreeLibrary of the core. */
OL_HOST_API int32_t OL_CALL ol_host_detach(void) OL_NOEXCEPT;

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_HOST_ATTACH_H */
