# Open API v1 (frozen at D1-FREEZE)

The Open API is the plugin-facing C ABI of OpenLoader. It is seven MIT headers under
`sdk/include/openloader/`. They sit on top of the host-attach interface
([host-attach.md](host-attach.md)) and do not change it.

| Header | Service ids | What it covers | Gap IDs |
|---|---|---|---|
| `api.h` | `OL_SERVICE_CORE` (1) | versions, conventions, results + detail, handles, thread tags, capability bits, plugin entry + manifest, plugin registry, events (all-loaded, ready, config, services, frames), service publish/acquire/unpublish, workers, typed config + loader settings, VFS read, console, image identity | LH-05..08, LH-12, LH-14, LH-16, LH-18, LH-20..23, CF-01..03, SP-01 |
| `hooks.h` | 100 | named hook points, chains (before/after/replace, priority, exclusive), per-link owner, chain query, in-flight tracking, modules, loader-replaced list, do-not-write map, attach-time phase | LH-01..04, LH-13, LH-15, LH-24 |
| `presentation.h` | 200..203 | panels and widgets, UI modes, UI-thread frame listener, overlays (shapes, text, images, ImGui), key and pointer hooks, hotkeys, localization key → id, run-time strings with rollback | RC-09, TT-09, TT-10 |
| `client_world.h` | 300..302 | data tables (copy-out reads, column metadata, reversible row patches, custom text tables, digests for the join manifest), units, stats, states, areas, items, inventory grids, encounters, handle registry, item interactions; session (mode, frame, difficulty, act, area, town, hardcore); state and cooldown timers; client events for state set/cleared, cooldowns, hits, player death and skill cost; client cost-prediction switch | W1-L6: DT-01..05, DT-07, WU-01..03, WU-06, WU-12..15, NW-05, IT-18, IT-19 · W1-L4: WU-04, WU-05, WU-07, WU-08, UI-14, CB-03, CB-11, CB-14 |
| `net.h` | 400 | the frozen `0xd0` envelope type table and `D2EM` v3 constants, plugin channel, Direct Join through the host's net backend, handshake result, ServerPolicy, wire profile, declared-facts receiver, must-match settings, local manifest / environment hash / group digests | W1-L4: NW-01, NW-06 |
| `gameplay.h` | 500 (501..599 for area headers) | X6 core: game handles, unit refs, the five shapes, core game events, game/player views, relations, per-plugin random stream, deferred actions | SG-01..03, SG-06 |
| `research.h` | 900 | research-only escape hatch: module base, address of a manifest name, guarded read/write, hooks by base-relative offset | — |

## Plugin model

A plugin exports `ol_plugin_query` (returns an `ol_plugin_manifest`), `ol_plugin_load` and
`ol_plugin_unload`. `load` receives `ol_load_params`, which carries the plugin's handle (`self`) and the
`ol_core_api` table. The plugin asks for every other table with
`queryService(self, id, minVersion, &table)`. Plugins never link against the core. Any host that
vends the tables can run the same binary: the core, a test host, or a game server vending only
`gameplay.h`. A host that does not implement a function still fills its slot; the function returns
`OL_ERR_UNSUPPORTED`. A missing capability makes `queryService` answer `OL_ERR_UNSUPPORTED` and record a
detail line.

The load order comes from the manifest's dependencies (`REQUIRES`, `AFTER`, `BEFORE`), then
`priority`, then discovery order. A cycle skips every plugin in it. A plugin whose `requiredCaps` are
missing is `SKIPPED`. `OL_EVENT_ALL_LOADED` fires once after the last load returned.
`OL_EVENT_READY` fires at the first frame after that. Unload runs in reverse order. Lease holders unload
before the services they hold.

### What OpenLoaderCore serves today

OpenLoaderCore loads Open API plugins from the same plugin folder as ABI 2..5 plugins. A DLL without the
PluginSDK manifest resource whose export table names `ol_plugin_query` is an Open API plugin. The core
reads the export table from a resource-only mapping, so no plugin code runs until the core calls
`ol_plugin_query`. It refuses the plugin, with one warning line naming the reason and the file, when:

- the query returns NULL, faults, or returns a manifest smaller than `OL_PLUGIN_MANIFEST_V1_SIZE`;
- the id breaks the id rule or is reserved (`d2rloader`, `d2rloader.*`);
- the API major differs, or the minor is newer than the core's;
- the dependency array is malformed: missing, an entry stride under `OL_DEPENDENCY_V1_SIZE` or over 256 bytes,
  more than 32 entries, or an entry with an unknown kind or a bad id;
- `ol_plugin_load` is missing.

A plugin whose `requiredCaps` the session lacks is `SKIPPED`. A load that returns an error or faults is
reported with its code. The core then removes what the plugin registered and does not call `ol_plugin_unload`.

| Part of the core table | State in OpenLoaderCore |
|---|---|
| `log` | Served. Lines go to the plugin's own log. |
| `getPath` | Served. `DATA_DIR` is `<plugin folder>/<id>`. `CONFIG_FILE` is `NOT_FOUND` and `GAME_DIR` is `UNAVAILABLE`. |
| `queryService` | Answers `OL_SERVICE_CORE` and `OL_SERVICE_NET`, and `OL_SERVICE_UI` and `OL_SERVICE_UI_EXT` once the host bound their backends. An id the API never assigned is `NOT_FOUND`. Every other assigned id is `UNSUPPORTED` for now, as are the UI ids without a backend. |
| `OL_SERVICE_NET` (v1.1) | Offline. The core has no net backend and opens no socket. `getJoinStatus` is `IDLE`, `getLuaPolicy` is `NONE`, and `checkScript` / `checkLuaScript` allow every local script (not joined: local rules only). `requestDirectJoin` is `UNSUPPORTED`. Channels, `leave`, the handshake, the wire profile and facts are `UNAVAILABLE`. Server policy, its body and endpoints are `NOT_FOUND`. Must-match settings and the join manifest are `UNSUPPORTED`. |
| `OL_SERVICE_UI`, `OL_SERVICE_UI_EXT` | Served by the v1 UI and UI-ext services once the host binds a UI backend (`Core::BindOpenUi`, `Core::BindOpenUiExt`). Without one, `queryService` answers `UNSUPPORTED`, as `presentation.h` promises. Their calls answer `WRONG_THREAD` off the UI thread the host named. |
| events, named events, service leases | Served. `OL_EVENT_ALL_LOADED` fires once per session, after the first load round. A callback that faults loses its subscription and is logged. |
| `enumPlugins`, `findPlugin` | Served for Open API plugins that loaded. After teardown they stay listed as `UNLOADED`. |
| console commands | Kept among Open API plugins (`runCommand`). They are not on the game console yet. |
| configuration, workers, `postTask`, `vfsRead` | Not served yet (`UNSUPPORTED`). |
| capabilities, phase | Capabilities are 0, and the phase stays `OL_PHASE_ATTACH`. |

`REQUIRES` dependencies order a plugin-folder load (`LoadPluginDirectory`). The startup scope paths
(`LoadStartupPlugins` over the mod and global plugin folders) ignore `REQUIRES`: they load in discovery
or load-order sequence, and a plugin whose required plugin is missing still loads. `AFTER`, `BEFORE`,
`priority` and a REQUIRES `minVersion` are not used yet.

## ABI stability: additive only

- **`structSize` first.** Input structs must be at least `OL_*_V1_SIZE`, and the callee ignores fields
  past `structSize`. Output structs are zero-filled; the callee writes what fits and stores the size it
  wrote. Arrays of structs take their stride from element 0's `structSize`. Tables report their filled
  size; callers check `OL_STRUCT_HAS_FIELD` before using a later function.
- **Versions.** `OL_API_VERSION` = `major << 16 | minor`; each table has its own version (`OL_HOOKS_VERSION`,
  ...). A minor version only adds trailing fields, trailing functions, constants, service ids and event
  ids. A new major version would be a new set of headers.
- **Never reused.** Field order, meaning, numeric values, service ids, event ids and `0xd0` types are never
  changed or reused. Reserved ranges are documented in each header.
- **Layout checks.** Every struct and table has `static_assert`s for 64-bit targets. LP64 and LLP64 agree
  because no field is a `long`.

## Results and errors

`ol_result` is `int32_t`: `OL_OK`, the host-attach codes −1..−9 with the same meaning, or the Open API codes
−100..−110 (`WRONG_THREAD`, `DENIED`, `CONFLICT`, `BUSY`, `STALE_HANDLE`, `LIMIT`, `UNSUPPORTED`,
`WRONG_PHASE`, `TYPE_MISMATCH`, `TIMEOUT`, `FAULTED`). −10..−99 stay free for the host-attach interface.
Every failure records a one-line detail per (plugin, thread), which `getLastDetail` returns [LH-23].
Failing calls change nothing. No exception, `longjmp` or SEH unwind crosses the ABI, either way. A fault in
a plugin callback counts against that plugin's fault budget, and the plugin is disabled when the budget runs
out [LH-12].

## Threads

The tags are `OL_THREAD_GAME`, `OL_THREAD_UI` and `OL_THREAD_ANY`. The game and UI threads are the threads
the host drives `onFrame` and `onUiFrame` on, and they may be the same thread. Each function documents its tag,
and a wrong-thread call fails with `OL_ERR_WRONG_THREAD`.

- Core functions are ANY, except `waitForStop`, which runs on the worker's own thread.
- Hooks: install, remove and queries are ANY, but not from inside a detour of the same site.
- Presentation: UI thread. Localization lookups and registration: ANY.
- Client world: world and item actions run on the UI thread. Data reads are ANY (copy-out snapshots).
  Data patches run during `OL_PHASE_ATTACH` or on the game thread.
- Net: ANY. Events are delivered on the thread the subscriber chose.
- Gameplay: each game is owned by one thread, and calls naming a game must run on that thread.
  `enumGames` and `unsubscribe` are ANY.

Event subscribers pick `deliverOn`. GAME and UI deliveries run inline on that thread, or are queued to its
next frame. ANY deliveries run inline on the thread that raised the event. Removing a subscription, hook or
worker returns only when its callback is no longer running.

## Ownership and teardown

Everything a plugin registers is owned by that plugin and is removed in reverse order when it unloads. This
covers hooks (unlinked, then in-flight calls drained), subscriptions, services (lease-aware), workers
(stop requested, then joined), commands, panels, overlays, input hooks, string batches (rolled back), table
patches (reverted), channels and research patches. A worker that never returns marks the plugin faulted,
and its library stays mapped. Shutdown starts with `OL_EVENT_SHUTDOWN` and a stop request to every worker.

An unload runs in this order:

1. The plugin's event callbacks, console commands, widget listeners and hover providers stop, and the calls
   running on other threads finish, including a callback that already unsubscribed or removed itself.
2. Its services are withdrawn (no new leases), and the core waits for other plugins to release theirs.
3. `ol_plugin_unload` runs.
4. The core sweeps what is left (panels, UI-ext registrations, services, commands).

Nothing calls into the plugin once its unload export starts. From then on `subscribe`, `registerCommand`,
`publishService` and the UI-ext register calls answer `OL_ERR_STALE_HANDLE`, and after the sweep
`createPanel` does too, so a plugin reloaded in the same session never meets its old registrations
(`OL_ERR_CONFLICT`).

A service still leased when the wait ends keeps its provider whole: the core logs `OL-LEASE-BUSY`, does not
call `ol_plugin_unload`, keeps the provider's own leases, and leaves its library mapped. The same holds when a
refused load is rolled back. UI backend cleanup runs on the UI thread; an unload on another thread posts it
there.

## Hooks by name

`hooks.h` takes and returns only manifest names. The manifest (schema v2, hash-only) is the only place a
name is mapped to a location, and only verified entries can be hooked. The chain order from outside in is
BEFORE → AFTER → REPLACE (at most one) → original, with lower priority further out. An exclusive link must
be alone at its site. Each link's `nextSlot` stays current while neighbours come and go. Sites the loader
replaced are listed and can be wrapped with BEFORE or AFTER links. The do-not-write map lists named
entries; the address ranges behind them are visible only through `research.h`. Hooks installed from
`ol_plugin_load` are in place before the host runs the image (`OL_PHASE_ATTACH`).

## Network: frozen wire table

The byte-level rules are in S1B's documents: `d2rl-envelope.md`, `d2em-manifest.md`,
`facts-wire.md` and `wire-profiles.md` (all under `docs/design/`, added by S1B).

| Type | Direction | Meaning |
|---|---|---|
| 1–5 | both, joined only | plugin channel messages (sub-assignment in S1B's `d2rl-envelope.md`) |
| 6 | — | reserved, never assigned |
| 7 | both | `D2EM` v3 manifest fragment (≤ 216 data bytes, total ≤ 65536) |
| 8 | S→C | handshake accepted (empty body) |
| 9 | S→C | handshake refused (code `0x12` = manifest mismatch; group, expected, actual) |
| 10 | S→C | save-environment notice |
| 11–15 | — | reserved |
| 16 | S→C (C→S: client capabilities) | ServerPolicy |
| 17 | S→C, joined | declared-facts frames |
| 18 | S→C, joined | policy-gated UI script updates |
| 19–255 | — | reserved |

- **Direct Join** is a request to the host's net backend. The core opens no socket of its own for it.
  Progress arrives as `OL_EVENT_JOIN_STATE`.
- **ServerPolicy trust is local.** A signing key (Ed25519) is trusted only when its fingerprint is pinned
  in `OpenLoader.toml`, and no key server is ever contacted. Each script has an entry in a hot-reload
  list (name + SHA-256). The server admin's unlock is honoured only when the signature verified with a
  trusted key.
- **Wire profile** (`VANILLA` or `ALIGNED_VITALS`) is selected by the handshake only. The client offers
  one profile per join (`ol_direct_join_request.wireProfile`), encoded in the CONTRACT group of the
  `D2EM` manifest it sends in type 7. A type 8 accept selects that profile, and a type 9 refusal naming
  the `contract` group rejects it. Type 8 has no body, and a type 16 policy only echoes the profile; a
  differing echo ends the join. The encoding is in S1B's `wire-profiles.md`. Values are never clamped:
  a message that does not fit the selected profile ends the join.
- **Declared facts** (type 17) [NW-01]. The core's receiver validates each frame and applies its records
  to the client world: state and cooldown timers, declared stats, skill costs, hits and deaths. The
  `client_world.h` events then carry the DECLARED flags, and `OL_EVENT_FACT` fires per record. A bad frame
  is dropped and counted; it never ends the join.
- **Must-match settings** [NW-06]. Plugins declare keys of their own configuration table during load, and
  those values feed the SETTING digest group. `buildManifest`, `getEnvironmentHash` and `getGroupDigest`
  return the local manifest exactly as the handshake would send it. Tools use them to build a server's
  reference manifest, as an `--emit-manifest` equivalent.

## Gameplay (X6) alignment

`gameplay.h` is host-neutral. It uses only `<stddef.h>`, `<stdint.h>` and OpenLoader headers: no platform
header, no engine type and no engine pointer. Games are 64-bit handles that are never reused in a process
(the reuse-safe token); units are `(type, id)`. It follows the game server SDK it is aligned with: the
same layouts for the core event header, the decision `out` header, the game-create/destroy/frame/join/leave
payloads and the player view. It also uses the same event ids 1–5 (6–14 are reserved for that SDK's other
events), the same handler return codes, unit type numbers, 4CC item codes, fixed-point ×256 for damage
amounts only, and action caps (16 per call, 64 pending, 8 spawns). Gameplay views report life, mana and
stamina in **whole points**, as that SDK's unit view does. `client_world.h`'s `ol_unit_info.life` is fixed
point on purpose (client precision), and S1G must not copy that into gameplay views. Each plugin gets its own deterministic random
stream that never draws from the host's streams. The S1G area headers add events, decisions, registries,
queries and actions in this core's shapes, in id ranges of 256 per area.

## Research escape hatch

`research.h` is research-only. Samples and released plugins never use it. `queryService` answers
`OL_ERR_UNSUPPORTED` when the loader settings do not enable research (`OL_CAP_RESEARCH` clear), and
`OL_ERR_DENIED` when research is enabled but the plugin's manifest lacks `OL_PLUGIN_FLAG_RESEARCH`. Every write and raw hook is owner-tracked and restored on unload. The
do-not-write map applies to all of them. Bounds come from the module's mapped size, never from in-image
headers.

## Behaviour constraints (DC-1..DC-4)

- **DC-1.** No Open API function registers with a game browser or registry. Nothing here sends anything
  off-host unless a plugin or the user asks for it, and Direct Join connects only where the user points it.
- **DC-2.** The Open API has no update check and no download-and-run path.
- **DC-3.** No table hosts a game or maps router ports. The plugin channel rides an existing join only.
- **DC-4.** The Open API opens no listener. A host that runs an image keeps that image's listeners bound to
  loopback, suppresses LAN broadcast and neutralises off-host crash reports. That is host behaviour, and no
  header here names the sites.
