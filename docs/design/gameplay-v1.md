# Gameplay API v1 — X6 contract (frozen at D1-EXIT)

The Gameplay API is the server-side counterpart to `gameplay.h`. Twelve area headers
under `sdk/include/openloader/gameplay/` split the 100 server rows that `gameplay.h`
does not cover (the core covers SG-01..03, SG-06 for a total of 104).

## Headers and gap coverage

| Header | Service ID | Rows | Gap IDs |
|---|---|---|---|
| `gameplay.h` (core) | 500 | 4 | SG-01..03, SG-06 |
| `gameplay/stats.h` | 501 | 8 | ST-01..08 |
| `gameplay/combat.h` | 502 | 14 | CB-01..02, CB-07..10, CB-12..13, CB-15..19, SG-17 |
| `gameplay/registries.h` | 503 | 5 | CB-04..06, IT-01..02 |
| `gameplay/items.h` | 504 | 17 | IT-03..10, IT-12..15, IT-21..23, IT-25, SG-19 |
| `gameplay/stash.h` | 505 | 8 | SH-02..04, SH-07..11 |
| `gameplay/monsters.h` | 506 | 7 | AI-01..07 |
| `gameplay/pets.h` | 507 | 8 | PS-01..08 |
| `gameplay/world.h` | 508 | 11 | AU-06, SG-07..16 |
| `gameplay/host.h` | 509 | 7 | NW-02..03, NW-07, SG-04..05, SG-18, SG-20 |
| `gameplay/levelgen.h` | 510 | 3 | LG-01..02, LG-08 |
| `gameplay/npc.h` | 511 | 8 | NV-01..08 |
| `gameplay/saves.h` | 512 | 4 | SV-01..04 |
| **Total** | | **104** | |

## d2rgs alignment

The events in ids 6..14 (the reserved slots from `gameplay.h`) carry the same payloads
as `d2rgs_sdk.h` events 6..14: byte-exact struct sizes and field offsets.

| Event ID | d2rgs event | OL header | Struct sizes |
|---|---|---|---|
| 6 | `d2rgs_ev_chat` | `host.h` | 296 (ev), 272 (out) |
| 7 | `d2rgs_ev_item_roll` | `items.h` | 64 (ev), 16 (out) |
| 8 | `d2rgs_ev_monster_spawn` | `monsters.h` | 64 (ev) |
| 9 | `d2rgs_ev_monster_kill` | `monsters.h` | 64 (ev) |
| 10 | `d2rgs_ev_damage` | `combat.h` | 80 (ev), 40 (out) |
| 11 | `d2rgs_ev_skill_cast` | `combat.h` | 56 (ev), 8 (out) |
| 12 | `d2rgs_ev_quest_step` | `world.h` | 48 (ev) |
| 13 | `d2rgs_ev_npc_interact` | `npc.h` | 48 (ev), 8 (out) |
| 14 | `d2rgs_ev_vendor_stock` | `npc.h` | 56 (ev), 16 (out) |

The view and action structs are also byte-exact:

| d2rgs struct | OL struct | Header | Size |
|---|---|---|---|
| `d2rgs_unit_view` | `ol_unit_view` | `monsters.h` | 64 |
| `d2rgs_item_view` | `ol_item_view` | `items.h` | 48 |
| `d2rgs_spawn_item` | `ol_spawn_item` | `items.h` | 24 |
| `d2rgs_spawn_monster` | `ol_spawn_monster` | `monsters.h` | 24 |
| `d2rgs_player_view` | `ol_player_view` | `gameplay.h` (core) | 72 |

## Shapes

The five shapes from `gameplay.h` are the only patterns the area headers use:

- **EVENT** (notify): a handler sees a host copy and cannot change anything.
- **DECISION** (modify/veto): a priority-ordered chain; each handler may observe, modify
  the `out` struct, or veto.
- **REGISTRY**: named entries a plugin registers during `ol_plugin_load`.
- **QUERY**: a copy-out read into a struct the plugin owns.
- **ACTION**: a request queued now and applied at the host's next safe point.

Events and decisions use `ol_gameplay_api.subscribe`. Actions use
`ol_gameplay_api.submitAction`. Queries are functions in the area API table the plugin
retrieves with `queryService(OL_SERVICE_*, version, &table)`. Registries are functions
in `registries.h` (`OL_SERVICE_REGISTRIES`).

## Event ID numbering

| Range | Meaning |
|---|---|
| 1..5 | Core events (gameplay.h) |
| 6..14 | Aligned-SDK events (payloads in area headers) |
| 15..255 | Reserved for the core |
| 256*n .. 256*n+255 | Area header n (service 500 + n) |

## Threading

Each game is owned by one thread. All gameplay API functions that name a game must run
on that game's thread. `enumGames` and `unsubscribe` are ANY. Event handlers run on the
owning thread of the event's game. This is the same rule as the core (`gameplay.h`).

## Backend interface

`<openloader/host/backend/gameplay.h>` defines `ol_gameplay_backend`: one table that
`server_ref`, `d2rgs` and any host's gameplay backend supply. The core queries it when
`OL_CAP_GAMEPLAY` is set, and every area API function dispatches through it. The backend
is not plugin-facing.

## Constraints

- **Handles + integers only.** No `<windows.h>`, no engine pointer, no engine type.
- **Host-neutral.** The same plugin source builds and runs against any host.
- **Additive only after D1-EXIT.** The 104 rows and their struct layouts are frozen.
