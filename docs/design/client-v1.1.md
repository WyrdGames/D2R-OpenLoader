# Open API client v1.1

Client v1.1 is the Wave 2 seam. It is an **additive** extension of Open API v1
([open-api-v1.md](open-api-v1.md)) for the client side: extended UI, stash tabs,
tooltips and strings, chat and WebSockets, rendering and audio, controller input,
and the automap and world view. It adds seven plugin-facing MIT headers under
`sdk/include/openloader/client/`, an umbrella header, seven host backend headers
under `sdk/include/openloader/host/backend/`, and the v1.1 additions to `net.h`
(ServerPolicy extension block, type 18). The wire half is specified in
[lua-ui-push.md](lua-ui-push.md).

Nothing in v1.1 changes a v1 field, value, size or meaning. Every v1 layout assert
still holds.

## Headers, services and lanes

| Header | Service ids | Capability bit | Events | Lane | Gap IDs |
|---|---|---|---|---|---|
| `client/ui_ext.h` | `OL_SERVICE_UI_EXT` 1000 | `OL_CAP_UI_EXT` (20) | 1000..1002 | W2-L1 | UI-01, UI-03, UI-04, UI-06..11, UI-15, TT-06 |
| `client/stash_ui.h` | `OL_SERVICE_STASH_UI` 1100 | `OL_CAP_STASH_UI` (21) | 1100..1102 | W2-L1 | SH-01, SH-05, SH-06, SH-12, IT-20 |
| `client/strings_ui.h` | `OL_SERVICE_STRINGS_UI` 1200 | `OL_CAP_STRINGS_UI` (22) | 1200..1201 | W2-L2 | TT-01..05, TT-08, TT-11, TT-12, UI-02, UI-12, UI-13, DT-06, WU-09, IT-16, IT-17, IT-24 |
| `client/chat.h` | `OL_SERVICE_CHAT` 1300, `OL_SERVICE_WEBSOCKET` 1301 | `OL_CAP_CHAT` (23), `OL_CAP_WEBSOCKET` (24) | 1300..1301 | W2-L3 | CH-01..08, NW-04 |
| `client/render_audio.h` | `OL_SERVICE_RENDER` 1400, `OL_SERVICE_AUDIO` 1401 | `OL_CAP_RENDER` (25), `OL_CAP_AUDIO` (26) | 1400..1402 | W2-L4 | RC-01..08, RC-10..12, AU-01..05, AU-07 |
| `client/controller.h` | `OL_SERVICE_CONTROLLER` 1500 | `OL_CAP_CONTROLLER` (27) | 1500..1503 | W2-L5 | IN-01..10, UI-05 |
| `client/world_view.h` | `OL_SERVICE_WORLD_VIEW` 1600, `OL_SERVICE_AUTOMAP` 1601 | `OL_CAP_WORLD_VIEW` (28), `OL_CAP_AUTOMAP` (29) | 1600..1602 | W2-L6 | WU-10, WU-11, LG-03..07, UI-16, TT-07, IT-11 |
| `client/client.h` | — (umbrella) | — | — | — | — |
| `net.h` (v1.1 part) | `OL_SERVICE_NET` 400, table v1.1 | `OL_CAP_SERVER_POLICY` (v1) | 405 | W2-L7 | — (Lua policy, type 18) |

W2-L8's LH-19 (`server_ref`) has no client header. That makes 79 client gap IDs in
headers plus LH-19, which is the 80 Wave 2 rows of the plan's traceability matrix.

### Number ranges

- **Service ids 1000..1699** belong to client v1.1: one hundred per header, with the
  second table of a header at `+1`. 600..899 stay free for later areas. Event ids
  use the same hundreds as the header's first service id (api.h rule).
- **Capability bits 20..29** (api.h reserves 20..47 for later Open API areas). A
  clear bit means `queryService` answers `OL_ERR_UNSUPPORTED` with a detail line.
- **Internal ComponentIds and Capabilities 264..270** for the client backends
  (`core/include/openloader_internal/host_backends.h`); 271..279 stay free.
- **Layers** extend presentation.h's `OL_LAYER_*` (0..4) with 5..7; **widget kinds**
  extend `OL_WIDGET_KIND_*` (0..6) with 7..14; **panel flags** add bits from 0x100.

## Versioning and discovery

- Every client v1.1 table reports `OL_CLIENT_API_VERSION` = `OL_MAKE_VERSION(1, 1)`.
  A plugin asks for a table with `queryService(self, id, OL_CLIENT_API_VERSION, &t)`.
- A **v1.0 core does not know ids 1000..1699** and answers `OL_ERR_NOT_FOUND`. A
  plugin that uses v1.1 optionally keeps `ol_plugin_manifest.apiVersion =
  OL_API_VERSION` (1.0), so a v1.0 core still loads it, and falls back when the
  query fails. A plugin that cannot work without a table sets its capability bit
  in `requiredCaps` instead; a v1.0 core never sets bits 20..29, so it skips
  the plugin cleanly.
- `api.h` is not edited by this seam. The minor bump of `OL_API_VERSION_MINOR`
  (and the matching load rule) is left to the D2-FREEZE merge, if the owner wants it.
- `net.h`: `OL_NET_VERSION` stays 1.0. `OL_NET_VERSION_1_1` names the table with
  the four trailing functions (`getServerPolicyBody`, `getLuaPolicy`,
  `checkLuaScript`, `getEndpoint`). A provider that does not fill them reports
  1.0 and sets `structSize = OL_NET_API_V1_SIZE`; callers check
  `OL_STRUCT_HAS_FIELD(t, ol_net_api, getLuaPolicy)` before calling.
- Later client minors follow v1's rule: trailing fields, trailing functions, new
  constants and ids only.

## Conventions

All of api.h's conventions 1..8 apply unchanged: `structSize` first (convention 1;
every input struct has an `OL_*_V1_SIZE`, every output struct and table has a
64-bit layout assert), negative `ol_result` codes with a detail line, 64-bit handles
that are never pointers and never reused, UTF-8 text copy-out, array copy-out,
thread tags, `noexcept` across the ABI, and plugin ownership with reverse-order
cleanup on unload.

v1.1 adds three shared rules, defined once in `client/ui_ext.h`:

1. **Text sinks** (`ol_uix_text_sink`) [TT-05]. Wherever text can be long
   (tooltips, formatted stats, hover text, chat rewrites, labels), the core hands a
   sink instead of a fixed buffer. A sink takes at least 65 536 bytes
   (`maxBytes`); past that, `append` returns `OL_ERR_LIMIT` and keeps what fit.
   A sink is valid only during the call that hands it out.
2. **Decisions** (`OL_DECIDE_PASS`, `OL_DECIDE_HANDLED`, `OL_DECIDE_CONSUME`).
   Every filter, provider and hook is one link of a per-decision-point chain.
   Lower priority runs first, ties in registration order. `HANDLED` keeps what the
   callback wrote and stops the chain. `CONSUME` suppresses the action, where the
   decision point allows it (each header says where); elsewhere it counts as
   `PASS` and logs one line. Callbacks run inline and must not block.
3. **Overrides compose** (render camera, visuals, aspect; votes for ranges and
   show-items). Each plugin's override is a record. Per field, the highest-priority
   record wins (ties: the newest). Removing a record, or unloading, restores what
   lies below, down to the user's own settings. Votes: a `HIDE`/`OFF` vote beats
   `SHOW`/`ON`, and the user's key still toggles.

**No engine pointers.** Every object a plugin sees is an `OL_DEFINE_HANDLE`
handle, a numeric data-table id, or a plain value. Units and items are
`client_world.h` `ol_unit` handles. The only `void*` fields are plugin `userData`,
sink and editor `context` (opaque core state), the `const void*` payload of
`ol_event_ui_push` (bytes, like v1's `ol_event_custom.data`), and v1's `imguiContext`.

**Threads.** UI-thread only unless a function says ANY. The exceptions are:
`sendPlayerLine` (game thread of a process that runs the game), WebSocket calls
(ANY, callbacks on the `deliverOn` thread), and copy-out reads marked ANY
(`getLimits`, `getDrawApi`, `enumOverlays`, `getRowAssetName`, `getStringToSink`,
render stats and settings, volumes, the sound table, level exits and presets, the
map seed, the automap limits, terror zones).

## Header notes

### ui_ext.h (W2-L1)

- Child layouts attach to twelve stock panels (`OL_STOCK_PANEL_*`);
  `canAttachToStockPanel` says which ones this host supports [UI-01].
- Layout patches are op lists (`ADD`, `MOVE`, `HIDE`, `REMOVE`, `SET`, `REPARENT`)
  against a stock layout. They are checked first (all or nothing unless
  `OL_PATCH_FLAG_OPTIONAL`). Every plugin's ops are applied in priority order on
  each build, and rollback is a rebuild without the removed patch [UI-03]. The core
  merges the ops; the host's backend only rebuilds from the merged list.
- The panel cap is documented through `getLimits` (at least 1 024 panels per
  plugin), not hard-coded at 64 [UI-10].
- Settings pages are declared, not drawn [UI-09]. Values live in the plugin's own
  config table, so `configGet*` reads them, `OL_EVENT_CONFIG_CHANGED` fires, and
  apply and reset raise `OL_EVENT_SETTINGS_APPLIED`.

### stash_ui.h (W2-L1)

This header is presentation only. Tabs show pages; moving an item is still an
`ITEM_ACTIONS` request or an authoritative `gameplay/stash.h` rule. Plugin tabs
show an `OL_ITEM_LOC_CUSTOM` page. Removing a tab never moves or deletes items.

### strings_ui.h (W2-L2)

- **TT-11 rule (loader fix).** The loader adds at most one range line per stat line.
  It marks that line `OL_LINE_FLAG_LOADER_RANGE` and adds none when the tooltip
  already has a stock base-roll line for the stat. W2-L2's contract test checks a
  fakegame tooltip with and without the stock line.
- Plugin stat description ids start at `OL_STAT_DESC_PLUGIN_FIRST` (1000). A
  stock id may be overridden by one plugin at a time (`OL_ERR_CONFLICT` otherwise).

### chat.h (W2-L3) and DC-1

The WebSocket client follows **DC-1** by construction:

- `ol_ws_connect_desc` has **no free URL** for remote hosts. The endpoint comes
  from one of three sources:
  - `USER_CONFIG`: a string the user put in the plugin's own config table, read by
    the core at `configKey`.
  - `SERVER`: a named entry of the joined server's `ENDPOINTS` record
    ([lua-ui-push.md](lua-ui-push.md) §2.4). It closes when the join ends.
  - `LOOPBACK`: 127.0.0.0/8 or ::1 only.
- Any other URL is `OL_ERR_DENIED`, with one log line. There is no default
  endpoint, no game browser, no lobby list, no registry and no registration. Unlisted
  hosting sends nothing.
- `wss://` is required for every remote endpoint (`USER_CONFIG` and `SERVER`).
  Plain `ws://` is allowed only for `LOOPBACK` with `OL_WS_FLAG_ALLOW_PLAINTEXT`;
  the flag on any other source is `OL_ERR_DENIED`. Certificates are always verified with the system
  trust store, and no flag turns that off. Session-state headers and the handshake headers cannot
  be set.
- Chat text leaves the machine only through the game's own chat path, when the
  player (or a plugin, through `send`) sends it. Filters see outgoing lines first.
- The rule is applied in the **core**, before any transport (the host's optional
  one or the core's own) is asked to connect.

### render_audio.h (W2-L4)

The loader settings behind RC-04, RC-10, RC-11 and RC-12 are per-mod `[render]`
keys. Plugins only read them (`getSettings`). W2-L4 documents the keys in its lane
docs. AU-07 is a loader rule: the mod's sound table loads on every start path.
`OL_SOUND_TABLE_STOCK_COPY` reports a stock snapshot found at load, which is a
load error with a log line. Plugin sounds are rate-limited per plugin
(`OL_ERR_LIMIT`).

### controller.h (W2-L5)

Rewrites and synthetic input go through the game's own input path. Test input
[IN-09] is refused (`OL_ERR_DENIED`) unless the user's loader settings say
`[testing] allow_test_input = true`.

### world_view.h (W2-L6)

`revealArea` reveals what the client already knows; it is presentation, not a
map hack against a server. LG-05 is a loader fix: the automap's level-type capacity
is sized from the data tables (`getLimits().levelTypeCapacity`), never a fixed
stock count. UI-16's waypoint panel is sized from data the same way.

## Host backends

| Backend header | Struct | Core hooks | ComponentId / Capability |
|---|---|---|---|
| `host/backend/ui_ext.h` | `ol_ui_ext_backend` | `ol_ui_ext_core_hooks` | 264 |
| `host/backend/stash_ui.h` | `ol_stash_ui_backend` | `ol_stash_ui_core_hooks` | 265 |
| `host/backend/strings_ui.h` | `ol_strings_ui_backend` | `ol_strings_ui_core_hooks` | 266 |
| `host/backend/chat.h` | `ol_chat_backend` | `ol_chat_core_hooks`, `ol_chat_ws_events` | 267 |
| `host/backend/render_audio.h` | `ol_render_audio_backend` | `ol_render_audio_core_hooks` | 268 |
| `host/backend/controller.h` | `ol_controller_backend` | `ol_controller_core_hooks` | 269 |
| `host/backend/world_view.h` | `ol_world_view_backend` | `ol_world_view_core_hooks` | 270 |

The shape follows the Wave 1 client backends (`ui.h`, `input.h`, `units.h`):

- `structSize`, then `reserved` (must be 0).
- Function pointers declared `OL_NOEXCEPT_TYPE`, each taking the host's `userData`
  last.
- A `NULL` slot means unavailable, and the matching plugin call answers
  `OL_ERR_UNSUPPORTED`.

v1.1 adds one element: **`bindCore`**. During attach, the owning lane's service
hands the host an `ol_<area>_core_hooks` table and a `coreContext`. The host calls
those hooks at its decision points. `setActiveHooks` tells the host which decision
points have plugins at all, so an unused hook costs nothing.

The split of work:

- **The core keeps:** plugin ownership, handles, priority chains, rollback, votes,
  merged override records and settings values.
- **The host gets:** host ids (`uint64_t`), `(type, id)` unit pairs
  (`ol_unit_ref`), effective values and merged lists. It never sees a plugin handle.

Backends that need host-side variants of plugin structs name them
`ol_<area>_be_*`, so no backend struct collides with a plugin-facing one.

How a host hands the backends over follows Wave 1. `ol_host_services` ("later
versions append optional per-area backends here") is owned by Sm-MVP/S1B's
`host/attach.h`. This seam does not append to it. The Boot composer publishes each
backend it is given as the matching `*BackendService`, and the fakegame host
supplies test backends.

## Coexistence

`tests/contract/client_v1_1/` compiles the following, as C11 (`-std=c11 -Wall
-Wextra -Wshadow -Werror -pedantic`) and as C++20 (same flags):

- each new header on its own;
- the umbrella `client.h`;
- every client header in one translation unit with `api.h`, `hooks.h`,
  `research.h`, `presentation.h`, `client_world.h`, `net.h`, `gameplay.h`,
  `host/attach.h`, `host/diagnostics.h`, every Wave 1 host backend and every v1.1
  host backend.

The C++ build also compiles `openloader_internal/host_backends.h`. The test then
checks the v1 layouts again next to the v1.1 ones.

**Known Wave 1 limit (not changed here).** `client_world.h` and the X6 area
headers `gameplay/stats.h`, `gameplay/world.h`, `gameplay/combat.h` and
`gameplay/items.h` cannot share a translation unit. Both define `ol_stat_entry`,
`ol_area_info`, `ol_world_api`, `OL_ITEMF_*`, `OL_HIT_*` and `OL_DEATH_HARDCORE`
with different values. Client v1.1 includes `client_world.h`, so a plugin cannot
include `client.h` together with those four area headers. A client plugin has no
need to: those area headers are server-side X6. The clash is recorded for the
owner of the v1 headers. Fixing it needs a v1 rename and is outside this seam.

## DC-1 compliance summary

- No v1.1 header, backend or doc adds a game browser, lobby list, registry,
  telemetry or update check.
- Remote endpoints come only from the user's config or the joined server (chat.h,
  the policy `ENDPOINTS` record). Loopback is the only other target.
- ServerPolicy trust stays local. Keys are trusted only by a fingerprint pinned in
  `OpenLoader.toml`; no key server is contacted ([lua-ui-push.md](lua-ui-push.md)).
- Server-pushed Lua UI is off unless the user turns it on. When on, it runs in a
  read-only sandbox with no network, file or config write access.
