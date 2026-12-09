# server_ref

`server_ref` is the Linux-native reference host for the X6 Gameplay API
(`[LH-19]`). It is a small authoritative game simulation with a plugin host
around it, plus the reference d2rgs wire layer: the 0xd0 handshake, declared
facts, the ServerPolicy with its Lua extension, and pushed UI.

It is not a game server. The world is synthetic, and the driver (a test, a
d2rgs bridge or a tool) decides what is in it. What `server_ref` gets right is
the contract a plugin sees: the tables, the event and decision chains, the
action queue, the result codes, the detail lines and the threading rules.
It holds no engine type, engine pointer, game address or build number.

| Part | Header | Sources |
|---|---|---|
| Plugin host, game model and driver API | `include/openloader/server_ref/server.h` | `core_api.cpp`, `gameplay.cpp`, `areas.cpp`, `model.cpp`, `simulation.cpp` |
| d2rgs wire layer | `include/openloader/server_ref/d2rgs.h` | `d2rgs.cpp` |
| SHA-256 and Ed25519 | `include/openloader/server_ref/crypto.h` | `crypto.cpp` |

The library target is `ol_server_ref` (alias `OpenLoader::ServerRef`). It
builds on every platform with a C++20 compiler and needs only the SDK
headers. `loadLibrary` uses `dlopen` where it exists; elsewhere, plugins are
loaded from their entry points with `loadPlugin`.

## What plugins get

`Server::coreApi()` is a complete `ol_core_api`: results and detail lines,
capabilities, services, events, config, tasks and plugin records. Through
`queryService`, a plugin gets these tables:

| Service | Table | Area |
|---|---|---|
| `OL_SERVICE_GAMEPLAY` | `ol_gameplay_api` | core: subscriptions, actions, games, players |
| `OL_SERVICE_STATS` | `ol_stats_api` | 1 |
| `OL_SERVICE_COMBAT` | `ol_combat_api` | 2 |
| `OL_SERVICE_REGISTRIES` | `ol_registries_api` | 3 |
| `OL_SERVICE_ITEMS` | `ol_items_api` | 4 |
| `OL_SERVICE_STASH` | `ol_stash_api` | 5 |
| `OL_SERVICE_MONSTERS` | `ol_monsters_api` | 6 |
| `OL_SERVICE_PETS` | `ol_pets_api` | 7 |
| `OL_SERVICE_WORLD_GAMEPLAY` | `ol_world_gameplay_api` | 8 |
| `OL_SERVICE_HOST_GAMEPLAY` | `ol_host_gameplay_api` | 9 |
| `OL_SERVICE_LEVELGEN` | `ol_levelgen_api` | 10 |
| `OL_SERVICE_NPC` | `ol_npc_api` | 11 |
| `OL_SERVICE_SAVES` | `ol_saves_api` | 12 |

`Options::areas` takes a bit mask of served areas. An area that is not served
answers `OL_ERR_NOT_FOUND` from `queryService` and `OL_ERR_UNSUPPORTED` for
its events. `Options::gameplay = false` acts like a host with no authoritative
game: `OL_CAP_GAMEPLAY` is clear, and plugins that require it are skipped.

`Server::backend()` is the host side, `ol_gameplay_backend`
(`<openloader/host/backend/gameplay.h>`). It is what a core queries when it
runs on top of a host. The conformance suite checks it like any other table.

## The rules it implements

- **Shapes.** EVENT handlers observe. DECISION handlers may modify or veto
  when the event's flags allow it. REGISTRY calls work only while the plugin
  loads; afterwards they return `OL_ERR_WRONG_PHASE`. QUERY reads the current
  state. ACTION is queued and applied at the next safe point, and an action
  queued in a vetoed chain is still applied.
- **Order.** Handlers run by priority (lower first), then by plugin load
  order, then by subscription order.
- **Limits.** A plugin can hold 64 subscriptions. A single `submitActions`
  call takes up to 16 actions. A game holds at most 64 pending actions and 8
  pending spawns. Above a limit, the call returns `OL_ERR_LIMIT`.
- **Conventions.** Output structs follow `structSize` (fewer than 4 bytes is
  `OL_ERR_BAD_STRUCT_SIZE`). Arrays and text are copied out with
  `OL_ERR_BUFFER_TOO_SMALL` and the full count or length. Handles are never
  reused, so a released handle answers `OL_ERR_STALE_HANDLE`. Each game is
  owned by one thread, and a call from another thread returns
  `OL_ERR_WRONG_THREAD`. Every failing call leaves a detail line.
- **Faults.** A handler that faults is counted. At `Options::faultLimit`
  faults, the plugin is marked faulted and its calls return `OL_ERR_FAULTED`.
- **Service leases** (`[LH-08]`). Each lease belongs to the plugin that
  acquired it, and only that plugin can release it. When a holder unloads,
  its leases are released. `unpublishService` withdraws the service: there
  are no new acquisitions, and every holder gets
  `OL_EVENT_SERVICE_WITHDRAWN` once. It then waits up to `timeoutMs` for the
  leases to go and returns `OL_ERR_BUSY` if any remain. When a publisher
  unloads, its services are withdrawn the same way, and the plugins holding
  leases on them are unloaded first, newest first. A library is never closed
  while a lease on its tables is live.
- **Unload.** Unloading reverses the load. The plugin's `unload` runs, then
  its subscriptions, registrations, pending actions and tasks are removed.

## The driver

The driver API plays the game's part. Each call runs the same chains a real
host runs, then applies the outcome:

- `createGame` and `destroyGame`, `stepFrame`, `joinPlayer` and `leavePlayer`
- stats and states, damage and casts, experience and regeneration
- item rolls, drops, use, equip and move, transmutes, runewords, gambling
- stash layout, monsters and their AI, hirelings and summons
- areas, waypoints and portals, chat, NPC dialog, saves

`stepFrame` does its work in a fixed order:

1. Expire states and cooldowns, and declare their end facts.
2. Run the tasks plugins posted.
3. Apply the queued actions (the safe point).
4. Raise `EV_GAME_FRAME`.
5. Apply the actions its handlers queued.
6. Raise the core `OL_EVENT_GAME_FRAME`.
7. Call `Observer::onFrameEnd`.

`joinPlayer` creates the player before `EV_CLIENT_JOIN`, so a join handler's
actions can target the joining player. If the join is vetoed, the player is
removed and the call returns `OL_ERR_DENIED`.

The default world (`GameConfig::defaultWorld`) has five areas:

| Area | Act | Town |
|---|---|---|
| 1 | 0 | yes |
| 2 | 0 | no |
| 3 | 0 | no |
| 10 | 1 | yes |
| 11 | 1 | no |

The item catalog has ten entries: `hp1`, `mp1`, `rin`, `amu`, `cap`, `lsd`,
`buc`, `jew`, `box` and `tbk`. These ids are local to `server_ref`. They are
not game data.

`Observer` receives every declared fact (`onFact`) and the end of every frame
(`onFrameEnd`). `chatLines`, `markers`, `logLines` and `pendingActions` let
a test check what plugins did.

## The d2rgs layer

`d2rgs.h` covers the four server-side parts of the d2rgs protocol. The
integration guide is [docs/d2rgs/README.md](../../docs/d2rgs/README.md).

| Part | API |
|---|---|
| 0xd0 handshake (types 7, 8, 9) | `ServerSession`, `parseManifest`, `contractDigest`, `refuseBody` |
| Declared facts (type 17) | `encodeFactsBody`, `encodeFactsBodies`, `ServerSession::sendFacts`, `FactsRelay` |
| ServerPolicy with Lua TLVs (type 16) | `PolicyConfig`, `buildPolicyBody`, `scriptSignedMessage` |
| Pushed UI (type 18) | `UiUpdate`, `buildUiPushBodies`, `ConstantsBuilder`, `ServerSession::pushUi` |

The encoders produce the byte-exact test vectors of
[lua-ui-push.md](../../docs/design/lua-ui-push.md) §6. The suite feeds their
output to the real client receivers: `JoinSession` in `services/net` and
`ReplicationService` in `services/replication`.

## Tests

| Suite | Path | Cases |
|---|---|---|
| Core semantics: shapes, order, limits, conventions, faults, leases, unload | `tests/conformance/gameplay/core_semantics_test.cpp` | 32 |
| The 12 areas | `tests/conformance/gameplay/areas_test.cpp` | 18 |
| d2rgs emitters and test vectors | `tests/conformance/gameplay/d2rgs_wire_test.cpp` | 15 |
| Emitter to receiver round trips | `tests/conformance/gameplay/roundtrip_test.cpp` | 6 |
| `samples/gameplay` loaded into `server_ref` | `tests/contract/runner_server_ref/runner_server_ref_test.cpp` | 8 |
| `samples/client` against a stub client core | `tests/contract/runner_server_ref/client_hud_test.cpp` | 8 |

Each case is its own CTest test, labelled `CONFORMANCE` and `GAMEPLAY`.
To run them all:

```sh
cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build -L GAMEPLAY
```
