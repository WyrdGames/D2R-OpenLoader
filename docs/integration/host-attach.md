# Attaching a host to OpenLoaderCore

This guide is for the author of a host: a process that maps an executable image and wants OpenLoader's hooks, plugins and
lifecycle in it. It covers everything a host needs; it never requires reading the core's source. The binding contract is the
frozen v1 header `<openloader/host/attach.h>` (`sdk/include`); the reasoning is in `docs/design/host-attach.md`.

## 1. The sequence

```
LoadLibrary("OpenLoaderCore.dll")
ol_host_get_interface_version()            -> 1
ol_host_attach(&info, &services, &callbacks)   OL_OK  -> start the image
  ... the image runs; call the core callbacks from your hooks or loop ...
  callbacks.onShutdown()                   once, after the last frame
  stop the image
ol_host_detach()                           returns with every hook restored
FreeLibrary
```

Resolve the three exports with `GetProcAddress` (`ol_host_get_interface_version`, `ol_host_attach`, `ol_host_detach`); all
are `__cdecl` and `noexcept`. `ol_host_get_stats` (`<openloader/host/diagnostics.h>`) is a diagnostic aid for test hosts and
is not part of the frozen interface.

Call `ol_host_get_interface_version` first and pass `info.interfaceVersion = min(your header's version, the core's)`. A
core older than your header still works: it reads only the fields it knows.

## 2. What you fill in

**`ol_host_attach_info`** (set `structSize = sizeof(ol_host_attach_info)`):

| Field | Meaning |
| --- | --- |
| `interfaceVersion` | `1`..`ol_host_get_interface_version()`. `0` or higher is refused. |
| `moduleBase`, `moduleSize` | The hosted image's bounds. Authoritative: the core never reads outside them and never derives a size from headers. Non-null, `> 0`, no address overflow. |
| `imageKey` | Your name for this image, 1..64 of `[A-Za-z0-9_.-]`. It must equal the manifest's `[image] key`. |
| `manifestPath` | A schema-v2 section file, or a directory whose `*.toml` section files are merged. NULL when you pass `manifestBuffers`. |
| `manifestBuffers`, `manifestBufferCount` | Optional: manifest sections you already hold (and verified) in memory, each `{name = "<section>.toml", bytes, byteLength}` with unique names. They replace `manifestPath`, which is then never read. NULL / `0` to load from the path. |
| `configPath` | `OpenLoader.toml`, or NULL / `""` for none. A missing file is not an error. |
| `pluginDir` | Plugin directory, or NULL / `""`. |
| `imageHash` | Optional: 64 lowercase hex digits (SHA-256) identifying the image. The core never computes it. Required when the manifest pins `[image] sha256`. |
| `sessionPolicy` | Optional append-only `const ol_session_policy*` (`<openloader/session_policy.h>`, offset `112` on x64, `sizeof(ol_host_attach_info) == 120`, `structSize`-gated). NULL or omitted defaults to `OL_SESSION_MODE_SINGLE_PLAYER`, `allowDevTools = 1`, `serverManaged = 0`, `policyFlags = OL_POLICY_ALLOW_ALL_DEV`. |

**`ol_session_policy`** (`<openloader/session_policy.h>`, `OL_SESSION_POLICY_V1_SIZE == 16`, `sizeof == 16`):

* `structSize`: must be `>= OL_SESSION_POLICY_V1_SIZE` (`16`), else `OL_ERR_BAD_STRUCT_SIZE`.
* `sessionMode`: `ol_session_policy_mode_t` — `OL_SESSION_MODE_SINGLE_PLAYER` (`0`), `OL_SESSION_MODE_LAN_HOST` (`1`), or `OL_SESSION_MODE_SERVER_MANAGED` (`2`).
* `allowDevTools`: `1` = allowed, `0` = denied.
* `serverManaged`: `0` = local/LAN (`SINGLE_PLAYER` or `LAN_HOST`), `1` = server/realm-managed (`SERVER_MANAGED`).
* `reserved[2]`: must be `{0, 0}`.
* `policyFlags`: bitmask of `OL_POLICY_ALLOW_CONSOLE_EXEC` (`0x1u`), `OL_POLICY_ALLOW_DEBUG_MODE` (`0x2u`), `OL_POLICY_ALLOW_DEV_PLUGINS` (`0x4u`) (`OL_POLICY_ALLOW_ALL_DEV == 0x7u`); must be `0` when `allowDevTools == 0` (nonzero `policyFlags` with `allowDevTools == 0` is rejected by `checkAttachInputs` with `OL_ERR_INVALID_ARG`).

All strings are NUL-terminated **UTF-8**, paths included; the core never interprets them in the ANSI code page.

**`ol_host_services`** (`structSize = sizeof(ol_host_services)`, `reserved = 0`): `userData` is passed unchanged to every
service. A NULL service is *unavailable*, never an error:

* `logSink(level, subsystem, message, userData)`: NULL sends core logs to stderr. Any thread, concurrently.
* `postToGameThread(task, context, userData)`: queue `task` to run once on the game thread, never inside this call. Run or
  discard every accepted task before `ol_host_detach`. NULL disables core features that need the game thread.
* `vfsRead(path, buffer, capacity, &bytesRead, userData)`: read a whole virtual file (`/`-separated, UTF-8). Fits: copy, set
  `bytesRead`, `OL_OK`. Too small: set `bytesRead` to the size, `OL_ERR_BUFFER_TOO_SMALL` (capacity 0 is a size query).
  Missing: `OL_ERR_NOT_FOUND`. NULL means plain files only.

**`ol_core_callbacks`**: set `structSize` to the size of your buffer (`>= OL_CORE_CALLBACKS_V1_SIZE`) before the call. On
`OL_OK` the core fills `onFrame`, `onUiFrame`, `onGameCreate`, `onGameDestroy`, `onShutdown` and sets `structSize` to the bytes
it wrote. On any error every field the core wrote is NULL.

## 3. Growth, validation, errors

Every struct starts with `structSize`. Pass a struct larger than v1 (built against a newer header) and the core reads only the
fields it knows; a field beyond `structSize` is absent. A struct below the v1 size is `OL_ERR_BAD_STRUCT_SIZE`.

`ol_host_attach` validates **every** input before it changes anything, so a refused attach leaves no state behind:

| Status | Cause |
| --- | --- |
| `OL_ERR_INVALID_ARG` | null pointer, null `moduleBase`, zero `moduleSize`, bad `imageKey` / `imageHash`, empty `manifestPath` without buffers, inconsistent manifest buffers, nonzero `reserved`, or invalid `sessionPolicy` (unknown `sessionMode` enum, unknown `policyFlags` bits or nonzero `policyFlags` with `allowDevTools == 0`, nonzero `reserved`, invalid boolean byte, or contradictory `sessionMode` vs `serverManaged`) |
| `OL_ERR_BAD_STRUCT_SIZE` | a struct smaller than its v1 size (including a non-NULL `sessionPolicy` with `structSize < OL_SESSION_POLICY_V1_SIZE`) |
| `OL_ERR_UNSUPPORTED_VERSION` | `interfaceVersion` 0 or above the core's |
| `OL_ERR_ALREADY_ATTACHED` | a session is attached (callbacks are NULLed, the live session is untouched) |
| `OL_ERR_INTERNAL` | an internal failure; everything was rolled back and no exception crossed the ABI |

A manifest that fails to load or verify is **not** an attach failure: attach returns `OL_OK`, installs zero hooks and logs the
reason at ERROR (`OL-MANIFEST state=refused`). Read the log, or the ready line, to learn it.

`ol_host_detach` returns `OL_OK`, or `OL_ERR_NOT_ATTACHED` when nothing is attached.

## 4. No PE header needed

The image at `moduleBase` may have its headers cleared or rewritten; attach never reads them. Identity comes from `imageKey`,
the optional `imageHash`, and the manifest's per-site hashes (see section 8).

## 5. Lifetimes

* The attach structs, their strings, `sessionPolicy` and the callbacks buffer need only live until `ol_host_attach` returns; the core copies
  what it needs.
* `userData` and everything your services touch, and the whole range `[moduleBase, moduleBase + moduleSize)`, must stay valid
  until `ol_host_detach` returns. Detach to tear down: do not free your service state first. When detach returns no host
  service call is running or will start.

## 6. Quiescence and patching

No thread may execute code of the hosted image while `ol_host_attach` or `ol_host_detach` runs: start the image after attach
returns, stop it before detach. Inside the image bounds the core changes page protections and writes hook bytes, pointer
slots and import slots *named by the verified manifest*, and restores the original bytes and protections before detach
returns. Hooks configured for attach time are in place before `ol_host_attach` returns, so the image's first instruction
already runs hooked.

## 7. Threading and callbacks

* `ol_host_get_interface_version`: any thread. `ol_host_attach` / `ol_host_detach`: your control thread, never concurrently.
* Call the callbacks only after attach returned `OL_OK` and before detach; none may be running or start once detach is called.
* `onFrame`, `onGameCreate`, `onGameDestroy` run on the game thread; `onUiFrame` on the UI thread (which may be the same
  thread). Each role must always be called from the same thread: the core latches the first caller and, on a later mismatch,
  logs `OL-THREAD-VIOLATION game|ui` once per role and skips that callback.
* `onShutdown` runs once, after the last frame callback. If you never call it, detach runs it for you.
* The core may call your services from any thread, concurrently, from attach until detach returns. A host service must not let
  a C++ exception, `longjmp` or SEH unwind escape into the core.
* Tasks accepted by `postToGameThread` are noexcept; run them on the game thread, outside the call that posted them.

## 8. Manifests (schema v2)

Hooks are only installed at sites a manifest names, and only when the bytes at the site hash to the manifest's value. A
manifest is a TOML file (or a directory of sections, merged) holding no game bytes, only hashes:

```toml
schema_version = 2

[image]
key = "my-host-image-x64"   # equals ol_host_attach_info.imageKey
# sha256 = "<64 lowercase hex>"   # optional pin; equals info.imageHash when present

[[entry]]
name = "site_frame"        # [A-Za-z0-9_.-], unique across all sections
side = "fakegame"          # which build this entry belongs to
kind = "function"
rva = 256                  # offset from moduleBase
length = 24                # bytes hashed (and relocated by a hook)
sha256 = "<64 lowercase hex of those bytes>"
```

Rules: verification is all-or-nothing, so one bad entry, an `[image] key` that differs from `imageKey`, a pinned hash that
differs from `imageHash` (or a pin with no `imageHash`), an unknown key or an out-of-range site refuses the whole manifest and
installs no hook. `tests/fakegame/gen_manifest.py` generates a manifest from an image and a list of site names; use it as a
reference for producing one for your own host.

## 9. Logs and the ready signal

The core reports through stable one-line records (`docs/integration/log-lines.md`). Two matter to a host:

* `OL-READY core=... manifest=verified|refused ...`: logged exactly once per session, after the manifest, attach-time hooks
  and plugins are done and just before `ol_host_attach` returns. Wait for it (or attach's return) before starting the image.
* With `[boot] ready_file = "path"` in `OpenLoader.toml` the core also writes that file at the same moment and removes it at
  detach, for launchers that wait on the filesystem.

`[core] no_dialogs = true` (or the environment `OPENLOADER_NO_DIALOGS=1`) with `[boot] dialog_sites = [...]` replaces the
named manifest sites so a modal dialog returns `[boot] dialog_result` immediately instead of blocking an unattended run. It
can never block attach and the environment variable can only turn it on.

## 10. Minimal host

```cpp
HMODULE core = LoadLibraryW(L"OpenLoaderCore.dll");
auto attach = (ol_host_attach_fn)GetProcAddress(core, "ol_host_attach");
auto detach = (ol_host_detach_fn)GetProcAddress(core, "ol_host_detach");

ol_host_attach_info info{};  info.structSize = sizeof info;  info.interfaceVersion = 1;
info.moduleBase = image;  info.moduleSize = imageSize;  info.imageKey = "my-host-image-x64";
info.manifestPath = u8"manifest";  info.configPath = u8"OpenLoader.toml";  info.pluginDir = u8"plugins";
ol_host_services services{};  services.structSize = sizeof services;  services.logSink = myLog;
ol_core_callbacks callbacks{};  callbacks.structSize = sizeof callbacks;

if (attach(&info, &services, &callbacks) != OL_OK) { /* fail closed: run without OpenLoader */ }
// ... run the image, calling callbacks.onFrame(n) from the game thread ...
callbacks.onShutdown();
detach();
```

## 11. Mod-facing dev-session and policy SDK surfaces

Mods and plugins query runtime session state and dev-tool policy through versioned OpenLoader SDK services rather than
looking up host modules via `GetModuleHandleA`:

* **Native OpenLoader SDK (`<openloader/dev_session.h>`, `<openloader/session_policy.h>`, `<openloader/api.h>`):**
  * Call `ol_core_api::queryService(self, OL_SERVICE_DEV_SESSION, OL_DEV_SESSION_VERSION, &table)` (`OL_SERVICE_DEV_SESSION == 901u`,
    `OL_DEV_SESSION_VERSION == OL_MAKE_VERSION(1, 0)`) to obtain `const ol_dev_session_api*` (`OL_DEV_SESSION_API_V1_SIZE == 40` on x64):
    * `isInGame(self, uint8_t* outInGame)` (`OL_THREAD_ANY`): sets `*outInGame` to `1` in an active game, `0` otherwise.
    * `isDebugModeEnabled(self, uint8_t* outEnabled)` (`OL_THREAD_ANY`): sets `*outEnabled` to `1` only when debug mode is active
      and policy allows (`allowDevTools != 0` and `OL_POLICY_ALLOW_DEBUG_MODE`); forced `0` when denied.
    * `executeConsoleCommand(self, const char* command)` (`OL_THREAD_UI`, up to `OL_DEV_CONSOLE_COMMAND_MAX == 512u` bytes): returns
      `OL_ERR_DENIED` when `allowDevTools == 0` or `OL_POLICY_ALLOW_CONSOLE_EXEC` is clear, `OL_ERR_WRONG_THREAD` off the UI thread,
      `OL_ERR_INVALID_ARG` on null/empty/whitespace-only/overlong input, or `OL_ERR_UNAVAILABLE` if the backend is unavailable.
    * `getSessionPolicy(self, ol_session_policy* outPolicy)` (`OL_THREAD_ANY`): fills the effective session policy using the standard
      output-struct convention (`outPolicy->structSize >= OL_SESSION_POLICY_V1_SIZE`).
  * Set `OL_PLUGIN_FLAG_DEV_TOOL` (`0x10u`) in `ol_plugin_manifest::flags` on dev/test plugins so the core skips them before load
    (`OL_PLUGIN_STATE_SKIPPED`) at plugin activation/load time whenever effective `allowDevTools == 0` or
    `OL_POLICY_ALLOW_DEV_PLUGINS` is clear. Because dev-plugin skipping runs at activation/load time, server-managed realms should
    pass `ol_host_attach_info::sessionPolicy` (`OL_SESSION_MODE_SERVER_MANAGED`, `allowDevTools = 0`) at attach time so dev plugins
    never load; a mid-session `d2rgs` join immediately locks down `isDebugModeEnabled` and `executeConsoleCommand` for the duration
    of the joined session (already-loaded plugins remain loaded until restart/unload).
* **D2RL ABI 4/5 compat adapter (`<openloader/compat/lifecycle_v2.hpp>`):**
  * Request `D2RL::LifecycleServiceV2` via `QueryService(D2RL::ServiceId::Lifecycle, 2, ...)` (`LifecycleServiceV2::AbiVersion == 2`,
    `sizeof == 88` on x64). It appends `isInGame` (offset 56), `isDebugModeEnabled` (offset 64), `executeConsoleCommand` (offset 72),
    and `getSessionPolicy` (offset 80) after the frozen `D2RL::LifecycleService` v1 prefix (56 bytes), preserving 100% binary
    compatibility with v1 callers. `D2RL::Lifecycle::SessionPolicy` (16 bytes) matches `ol_session_policy` field-for-field.
    `D2RL::LifecycleServiceV2::getSessionPolicy` fails closed (returns `false`) when no policy provider is bound.
* **Production compat backend wiring (clean 91923 hosts):**
  * On clean 91923 hosts, `hostdll` publishes `compat.fn.execute_console_command` and `compat.fn.set_dev_session_policy` from
    `OpenLoaderCompatCore.dll`, wiring production console execution and enforcing the same resolved `SessionPolicy` across both the
    new SDK surfaces (`OL_SERVICE_DEV_SESSION`, `D2RL::LifecycleServiceV2`) and the legacy ABI 4/5 `PluginApi`
    `ExecuteConsoleCommand` / `IsDebugModeEnabled` entry points without `GetModuleHandleA`.
* **Policy defaults and tighten-only enforcement:**
  * `SinglePlayer` (`OL_SESSION_MODE_SINGLE_PLAYER`) and `LanHost` (`OL_SESSION_MODE_LAN_HOST`) default ON (`allowDevTools = 1`,
    `policyFlags = OL_POLICY_ALLOW_ALL_DEV`).
  * `ServerManaged` (`OL_SESSION_MODE_SERVER_MANAGED`) defaults OFF (`allowDevTools = 0`, `policyFlags = 0`) unless the server
    operator explicitly sets `OL_POLICY_CAP_DEV_TOOLS` (`1ULL << 6`) in `ServerPolicy` or the host attach policy explicitly grants it.
  * Hosts using `olnet::JoinSession` bind it with `Core::BindJoinSession(session)` (or `JoinSession::setDevToolsPolicyCallback(...)`)
    so join, `ServerPolicy`, and leave transitions propagate directly to `Core::SetServerPolicyOverride(...)` (offline
    `OL_SERVICE_NET` serves `OfflineNetTable()`).
  * Local configuration in `OpenLoader.toml` (`[core] allow_dev_tools`, `[core] test_harness`) is strictly tighten-only: it can
    disable or narrow dev tools locally, and can never weaken a server operator's or host attach policy's OFF setting.
