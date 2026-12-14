# Host-attach interface (v1, frozen at Sm-MVP-R)

`OpenLoaderCore.dll` is a plugin host that does not know which program hosts it. A **host** process
maps an image, loads the core with a plain `LoadLibrary`, describes the image, hands over a table of
services and calls `ol_host_attach`. The public header is
[`sdk/include/openloader/host/attach.h`](../../sdk/include/openloader/host/attach.h) (MIT). The only
host in this repository is `ol_fakehost.exe` with the fakegame. The integration guide for host
authors is `docs/integration/host-attach.md` (M-L1).

After the freeze the interface only grows: new trailing struct fields, new status codes, new exports.
Field order, meaning and existing values never change.

## Sequence

1. `LoadLibrary("OpenLoaderCore.dll")`; `GetProcAddress` for `ol_host_get_interface_version`,
   `ol_host_attach`, `ol_host_detach`.
2. `ol_host_get_interface_version()` → highest version the core implements. The host passes
   `min(its version, core version)` as `interfaceVersion`.
3. Fill `ol_host_attach_info`, `ol_host_services`; set `ol_core_callbacks.structSize`.
4. `ol_host_attach(&info, &services, &callbacks)`. The core validates (fail closed), composes its
   parts, loads and verifies the manifest, installs attach-time hooks, loads plugins and returns the
   callbacks. Hooks are in place before the host starts its game.
5. The host runs its game and calls the callbacks.
6. Shutdown: stop frame callbacks → `onShutdown` → run or discard queued tasks → `ol_host_detach()`
   → `FreeLibrary`.

## The structs

| Struct | Fields (frozen order) | v1 size (x64) |
|---|---|---|
| `ol_host_attach_info` | `structSize`, `interfaceVersion`, `moduleBase`, `moduleSize`, `imageKey`, `manifestPath`, `configPath`, `pluginDir`, `imageHash`; appended: `gameVersion`, `gameBuild`, `dataBuildNumber`, `launchPlatform`, `runtimeFlags`, `reserved0` (0), `manifestBuffers`, `manifestBufferCount`, `reserved1` (0) | 64 |
| `ol_host_services` | `structSize`, `reserved` (0), `userData`, `logSink`, `postToGameThread`, `vfsRead`; appended: `resolveGameSymbol` | 40 |
| `ol_core_callbacks` | `structSize`, `reserved`, `onFrame`, `onUiFrame`, `onGameCreate`, `onGameDestroy`, `onShutdown`; appended: `onOverlayFrame`, `onKeyEvent`, `onUiMessage`, `onItemGridEvent`, `onPluginPacket` | 48 |

`OL_HOST_ATTACH_INFO_V1_SIZE`, `OL_HOST_SERVICES_V1_SIZE` and `OL_CORE_CALLBACKS_V1_SIZE` are the
v1 sizes; the header asserts them on 64-bit targets. `imageHash` is new compared with the Wave 0
draft; it closes [LH-22] (host-supplied key + hash).

`ol_core_callbacks::onUiMessage(void* nativeMessage)` accepts **only** native D2R `UIMessage`
structs (from the UI message post hook) and must never be wired to `NONAME_192` /
`core.fn.is_loader_plugin_message` (which receives a 16-byte network `PluginPacketSpan`).

## Rule 1: structSize growth

- Input structs (`info`, `services`): `structSize >= V1_SIZE`, else `OL_ERR_BAD_STRUCT_SIZE`. The core
  reads only fields it knows that lie inside `structSize`. A field past `structSize` counts as absent
  (null / unavailable). A host built against a newer header (larger structs) works with an older core;
  a struct smaller than v1 is refused.
- Output struct (`callbacks`): the host sets `structSize` to its buffer size (>= v1). The core writes
  only `min(host size, core size)` bytes, zero-filled first, and sets `structSize` to the bytes
  written; a host treats fields past it as null. On error the callbacks are null.
- `OL_STRUCT_HAS_FIELD(ptr, type, field)` tells either side whether a field is inside `structSize`.
- Executable form: `core/include/openloader_internal/attach_contract.h`
  (`checkAttachInputs`, `snapshotServices`, `writeCallbacks`, `clearCallbacks`); M-L1 calls these.

## Rule 2: no C++ exception crosses the ABI

Every export is declared `noexcept` in C++. A definition without `noexcept` no longer compiles against
the header, so the rule is enforced by the compiler. The attach entry catches everything, rolls the
session back (the "attached" flag included) and returns `OL_ERR_INTERNAL`. Callback and task
function-pointer types are `noexcept` (C++17 and later), so the core can only hand out non-throwing
functions. Host services are host code: they must not let an exception, `longjmp` or SEH unwind escape.

## Rule 3: no PE header needed at `moduleBase`

`moduleBase` + `moduleSize` are the authoritative bounds. The core never reads outside them and never
derives a size or bounds from headers in the image; a host may clear or rewrite the image's headers
before it attaches. Header inspection is advisory: the core may log what it finds and goes on when it
finds nothing. Identity comes from `imageKey`, the optional `imageHash` and the per-site hashes of the
manifest. The fakehost's `pe-header-cleared` mode (v1 header) zeroes the mapped headers before attach
and expects a normal session.

## Rule 4: manifest input (schema v2) and image identity

- `manifestPath` names one schema-v2 section file **or a directory**; every `*.toml` directly in the
  directory is a section, merged in byte order of file name. See [manifest-schema.md](manifest-schema.md).
- `manifestBuffers` / `manifestBufferCount`: a host that already verified the manifest bytes in memory
  passes them as `ol_host_manifest_buffer {name, bytes, byteLength}` entries, so nothing is read from
  disk twice. They are then the whole manifest: `manifestPath` is never read and may be NULL. Pass NULL,
  so a core that predates the fields refuses the attach instead of reading the path. Each `name` is
  `<section>.toml`; entries merge in byte order of `name` under the same rules as a directory, including
  the 4 MiB section limit. A null pointer with a count, a zero count with a pointer, a missing name,
  missing bytes, a repeated name or `reserved1 != 0` → `INVALID_ARG`.
- `imageKey`: 1..64 of `[A-Za-z0-9_.-]`; must equal every section's `[image] key`.
- `imageHash`: NULL/"" or 64 lowercase hex digits (anything else = `OL_ERR_INVALID_ARG`). The host
  decides what it hashes (the fakehost hashes the fakegame file); the core never computes it. When a
  manifest pins `[image] sha256`, the host must supply the same value.
- A manifest that fails to load or verify is **not** an attach failure: attach returns `OL_OK`, the
  hook capability is `Refused`, zero hooks are installed and every failing check gets an `ERROR` line.

## Other input rules

In check order: null argument → `INVALID_ARG`; struct sizes → `BAD_STRUCT_SIZE`; `interfaceVersion`
0 or above the core's → `UNSUPPORTED_VERSION`; `services.reserved != 0`, null `moduleBase`, zero
`moduleSize`, base + size overflow, bad `imageKey`, bad manifest buffers, empty `manifestPath`
without buffers, bad `imageHash` → `INVALID_ARG`; already attached → `ALREADY_ATTACHED`. A failed attach has no side effects and may be
retried. After `ol_host_detach` a new attach starts a fresh session.

## Host services

`userData` goes unchanged to every service. A null entry (or one past `structSize`) means
"unavailable": never an error, never a crash.

| Service | Contract |
|---|---|
| `logSink` | Any thread, concurrently. `subsystem`/`message` are UTF-8, valid during the call. Unknown level = error. Null: the core writes to stderr. |
| `postToGameThread` | Any thread. Queue the core task, run it later on the game thread exactly once, never inside the post call. `OL_OK` = accepted; `OL_ERR_UNAVAILABLE` = not accepted. Run or discard every accepted task before `ol_host_detach`; never run one after. After `onShutdown` returns the core posts nothing new. |
| `resolveGameSymbol` | Any thread. Looks a name of one kind (`ol_symbol_kind_t`) up in the host's binding table: `OL_SYM_OK` + value; `OL_SYM_NOT_FOUND`, value untouched; `OL_SYM_BAD_ARGS` for a null name or output or an unknown kind. A name's answer is fixed for the session. Null: the core has no game symbols. |
| `vfsRead` | Any thread. Whole file or nothing: fits → `OL_OK` + size; too small → `OL_ERR_BUFFER_TOO_SMALL` + size (capacity 0 with a null buffer is a size query); missing → `OL_ERR_NOT_FOUND`. `outBytesRead` is never null. |

Later versions append optional per-area backends to `ol_host_services` (S1B, S1G); an older host simply
lacks them and those capabilities report unavailable.

## Threading

- `ol_host_get_interface_version`: any thread, any time.
- `ol_host_attach`, `ol_host_detach`: one host control thread, never concurrently.
- Callbacks only between a successful attach and the detach call. `onFrame`, `onGameCreate`,
  `onGameDestroy` on the game thread; `onUiFrame` on the UI thread (may be the game thread); each
  always from the same thread. The core latches each thread on its first callback ([LH-21],
  `thread_queue.h`); a call from another thread later is logged once as `OL-THREAD-VIOLATION` and
  skipped.
- `onShutdown` once, on the control or game thread, after the last frame callback.
- Game events (`onOverlayFrame`, `onKeyEvent`, `onUiMessage`, `onItemGridEvent`, `onPluginPacket`): the
  host calls each from the game path that raises it; the core delivers it on that thread and latches
  none. A nonzero result consumes the event, so the host does not pass it on to the game. The host
  calls one only when `OL_STRUCT_HAS_FIELD` says the core wrote it. `onUiMessage(void* nativeMessage)`
  accepts **only** native D2R `UIMessage` structs from the UI message post hook — never wire it to
  `NONAME_192` / `core.fn.is_loader_plugin_message`, which receives a 16-byte network
  `PluginPacketSpan` instead.
- **Detach must not race callbacks**: when the host calls `ol_host_detach`, no callback is running and
  none will start. The core's detach stops workers and makes its last host-service call before it
  returns.

## Lifetimes

| What | Must stay valid until |
|---|---|
| `ol_host_attach_info` and every string it points to | `ol_host_attach` returns (the core copies them) |
| `ol_host_services` struct | `ol_host_attach` returns (the core copies the whole fields inside `structSize`) |
| `ol_core_callbacks` buffer | `ol_host_attach` returns (the host keeps its own copy of the pointers) |
| `userData` and whatever the host services use | `ol_host_detach` returns |
| the image range `[moduleBase, moduleBase + moduleSize)`, mapped and readable | `ol_host_detach` returns |
| the callback function pointers | `ol_host_detach` is called; the core DLL must not be freed before detach returns |

## Quiescence and patching

- No thread may execute code of the hosted image while `ol_host_attach` or `ol_host_detach` runs. The
  host starts the image after attach returns and stops it before it calls detach. This is what lets the
  core install and remove inline hooks without racing the image.
- Inside `[moduleBase, moduleBase + moduleSize)` the core may change page protections and write hook
  bytes, pointer-table slots and import slots that the verified manifest names. It restores the
  original bytes and protections before `ol_host_detach` returns. It never writes outside the range.
- Hooks installed later (plugins during a session) are made safe by the hook engine itself; the host
  needs no extra pause for them.

## Strings

All `const char*` are NUL-terminated UTF-8. Paths are UTF-8; the core converts them to UTF-16 for
Windows file APIs and never uses the ANSI code page.

## Diagnostics (not frozen)

`<openloader/host/diagnostics.h>` holds `ol_host_stats` and `ol_host_get_stats`, the counters the
fakehost tests read. It follows the same `structSize` rule but is outside the freeze: its fields may
change in any release and production hosts must not rely on it.

## Logs and privacy

The core logs the host's `imageKey`, the manifest path and, at most, advisory facts about the image
(for example a build time stamp if a readable header is present). These lines go to the host's log
sink or stderr and stay on the user's machine. A log posted in public therefore carries the user's
image key and possibly their build stamp; user docs should say so.

## Wave 0 draft → v1

| Draft (`core/attach/include`) | v1 |
|---|---|
| exact `structSize ==` | `>= V1_SIZE`, growth rule |
| no `imageHash` | `imageHash` appended (info grows 56 → 64 bytes) |
| `ol_host_get_stats` in `attach.h` | `diagnostics.h`, not frozen |
| no version query | `ol_host_get_interface_version` |
| exports may throw | exports and callback types `noexcept` |
| PE64 headers required at `moduleBase` | advisory only |
| `manifestPath` = one schema-1 file | file or directory of schema-v2 sections |
| new codes | `OL_ERR_NOT_FOUND`, `OL_ERR_BUFFER_TOO_SMALL`, `OL_ERR_UNAVAILABLE` |

The v1 header uses the include guard `OPENLOADER_SDK_HOST_ATTACH_H` and stops with `#error` when the
draft's guard `OPENLOADER_HOST_ATTACH_H` is already defined, so the two can never mix silently in one
translation unit (draft after v1 fails on redefined types). M-L1 deletes `core/attach/include/` and
points `ol_attach_headers` at `sdk/include` in the same change that makes the core implement v1. `ol_fakehost.exe` already builds against both headers
(`ol_fakehost_v1` in `core/compose/` proves the v1 build).
