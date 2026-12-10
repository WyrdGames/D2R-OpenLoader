# D2RCore compatibility spec, group 13: World, levels and units

Scope: 18 exports. Implementation target: `compat/d2rcore/world/` inside `OpenLoaderCompatCore.dll`.

## 0. How to read this spec

- **Platform and calling convention.** x64 Windows only. Every export uses the Microsoft x64 calling convention and is exported by its undecorated C name at the ordinal in §1. The game image binds all 18 through its import table, so each export keeps the exact argument list given here, including arguments it only forwards.
- **Forwarding.** Several exports replace a game function and call it. `game.fn.orig_<export>` is the game function the export replaces. "Forward" means: call it with exactly the export's own arguments, unchanged and in order (stack arguments included), and return its result unchanged.
- **Game-side names.** Game dependencies are named only through the binding registry, with the same naming scheme as the group 07 spec: `game.fn.*` (a game function), `game.var.*` (a game global), `game.field.<object>.<field>` (a field of a game object), `game.const.*` (a game-defined id, flag, mask or count). The host fills every binding from its own manifest. §9 lists them. An implementation uses only the names; this spec carries no game-data values.
- **Core interfaces.** `core.*` names are interfaces of the compat core that other groups provide, reached through the cross-group dispatch table (§0.2). Tests replace them with the stand-ins described there.
- **Exceptions.** No C++ exception escapes an export. The only ways an export of this group stops the process are the outdoor fatal path (§0.1.3) and allocation failure in `InitializeGameMonsterRegions`.
- **Preconditions.** Where a section says "precondition", the game guarantees it at every call site. The export does not check it, and its behaviour when it is violated is undefined. Tests must not exercise a violated precondition, and an implementation must not add a silent fallback for one.
- **Threads.** The outdoor exports (1350–1354), the region and room exports (1156, 1157, 1166, 1167), 1154 and 1160 run on the game-server thread of the game they act on. The message handlers 1159 and 1161, 1158 when the client calls it, 1028 and 1029 run on the client thread. 1122 runs on the client main thread. Apart from the `core.*` providers and the stash group's tab state, none of them keeps state of its own between calls.

### 0.1 Shared definitions

#### 0.1.1 Level seed draws

`game.field.level.seed` is the level's seed state `s`, a non-negative integer below 2^64. One **draw** performs one step `s' = (s mod 2^32) * game.const.seed_multiplier + floor(s / 2^32)` (computed modulo 2^64), stores `s'` back into `game.field.level.seed`, and yields `s' mod 2^32`. This is the same step as the group 07 spec's seed arithmetic. `draw(level)` below always means this.

#### 0.1.2 Outdoor grids

`game.field.level.outdoor` is the level's outdoor layout (null when the level has none). It has two cell grids. Both are stored inline in the layout: the export passes the address `layout + game.field.outdoor.main_grid` or `layout + game.field.outdoor.mark_grid` to the game's grid functions, and the field holds no pointer. The grid size in cells is `game.field.outdoor.width_cells` by `game.field.outdoor.height_cells`. Cells are addressed `(x, y)` with `0 ≤ x < width`, `0 ≤ y < height`.

- `cell(grid, x, y)` = `game.fn.outdoor_grid_get(grid, x, y)`, a flag word.
- `mark(grid, x, y, bits)` = `game.fn.outdoor_grid_alter(grid, x, y, bits, game.const.grid_op_or)`, which ORs `bits` into the cell.
- A cell is **free** when `cell(main_grid, x, y) AND game.const.grid_blocked_mask` is 0.

#### 0.1.3 `OutdoorFatal(reason, detail)`

This path never returns:

1. Format `Outdoor map generation stopped because <reason> (detail=<detail>).` with `detail` as an unsigned 64-bit decimal. The output is truncated to 255 characters. A null `reason` becomes `an unknown error occurred`.
2. `core.log.error(text)`.
3. `RaiseFailFastException(NULL, NULL, 0)`. If that returns, `TerminateProcess(GetCurrentProcess(), 13)`.

The reason strings below are D2RLoader's own and must be reproduced exactly. Where a step says "detail unspecified", any value is allowed, so tests must not compare it.

#### 0.1.4 `OutdoorDims(level)` → `{W, H, C}`

1. `level` null → `OutdoorFatal("the level is null", 0)`.
2. `game.field.level.outdoor` null → `OutdoorFatal("the outdoor layout is null", 0)`.
3. `H = height_cells`, `W = width_cells`, compared as signed values. Unless `H > 1` and `W > 1`: `OutdoorFatal("the outdoor dimensions are too small to contain the map border", 0)`.
4. Unless `H < 2^30` and `W·H ≤ Bound(H)` (both computed as unsigned 64-bit): `OutdoorFatal("the game grid allocation would overflow", detail unspecified)`. `Bound(h)`, computed on `h` as an unsigned 32-bit value, is `((0xFFFFFFFF − h) >> 1) AND 0x1FFFFFFF`.
5. `C = (W − 2)·(H − 2)` (unsigned 64-bit). If `C ≥ 2^32`: `OutdoorFatal("the outdoor coordinate count is outside the game's random-number range", detail unspecified)`.
6. Return `{W, H, C}`. `C` is the number of **interior cells**: those with `1 ≤ x ≤ W−2` and `1 ≤ y ≤ H−2`. `C` is 0 when `W = 2` or `H = 2`.

#### 0.1.5 `ShuffledInterior(level, dims)` → list of `C` cells

Precondition: `C > 0`.

1. Reserve storage for `C` coordinate pairs. If it cannot be obtained: `OutdoorFatal("coordinate storage could not be allocated", C)`.
2. Fill it row by row: for `y = 1 … H−2`, for `x = 1 … W−2`, append `(x, y)`. If the number appended is not `C`: `OutdoorFatal("the coordinate fill count does not match", appended)`. This cannot happen when step 6 of `OutdoorDims` holds, but it must be checked.
3. Shuffle. Repeat `C` times: `i = draw(level) mod C`, then `j = draw(level) mod C`, then swap entries `i` and `j`. Every shuffle uses exactly `2·C` draws.
4. The caller releases the storage before it returns, on every path.

#### 0.1.6 `PlacePresetAnywhere(ctx, level, presetId, a4, a5, a6, dims)` → 0 or 1

Used by 1352 and 1353. `ctx` is passed to the game as a single byte (its low byte).

1. If `C = 0`: return 0. No draws and no game calls happen.
2. `list = ShuffledInterior(level, dims)`.
3. For each `(x, y)` in list order: if `game.fn.outdoor_test_preset(ctx, level, x, y, presetId, a5, a6)` is true, call `game.fn.outdoor_place_preset(ctx, level, x, y, presetId, a4, false)` (the last argument is a byte-sized false) and return 1.
4. If no cell passes: return 0.

### 0.2 Core interfaces (stubbable)

| Interface | Contract | Test stand-in |
|---|---|---|
| `core.log.error(text)` | one `ERROR` line in the core log | captured lines |
| `core.debug.mod_disabled_debug()` | true while the active mod contains the marker file `data/global/.DISABLE_DEBUG` (shared with group 07) | fixed boolean |
| `stash.note_tab_body(unitId)`, `stash.detach_entity(handle)` | the shared-stash tab state owned by the stash group (`stash-tabs.md` §2): remember a unit id as a tab body; mark an instance handle as detached by OpenLoader (null is ignored). Shared with group 07 (`CreateMirroredUnitInstance`). These are direct calls into the stash group, not bindings. | the stash group's own state, read back with `is_tab_body` and `is_detached` |
| `core.reload.on_game_created(game)` | Reload restore hook, see §3.3 | recorder |
| `core.reload.on_regions_releasing(regions)` | Reload capture/reset hook, see §3.3 | recorder |
| `core.reload.room_flags(act, room, flags)` → flags | Reload restore query, see §4.3 | scripted mapping |
| `core.reload.suppress_room_population(game, activeRoom)` → bool | Reload restore query, see §4.3 | scripted result |
| `core.herald.forget_game(regionsKey)` | removes every Herald loot-tracking entry recorded under this key. It never throws: on an internal failure the provider logs `Herald loot tracking could not be cleared at game end.` at error level and returns. | recorder |

## 1. Export index

| Ordinal | Name | Signature | Section |
|-|-|-|-|
| 1028 | `CreateUnitClone` | `InstanceResult* (void* a1, InstanceResult* out, void* a3, void* a4, Unit* source, uint8_t a6)` | 7.1 |
| 1029 | `ReinstanceUnit` | `InstanceResult* (void* a1, InstanceResult* out, Unit* source, void* a4, void* a5)` | 7.1 |
| 1122 | `ToggleTranslatedUnitPaths` | `bool (void)` | 7.3 |
| 1154 | `FindGroundDropPosition` | `void* (void* ctx, Point* out, const Point* hint, int32_t a4, uint16_t flagsA, uint16_t flagsB, int32_t a7)` | 7.2 |
| 1155 | `GetActFromLevelId` | `uint8_t (uint64_t bankArg, int32_t levelId)` | 2.1 |
| 1156 | `InitializeGameMonsterRegions` | `void (Game* game)` | 3.1 |
| 1157 | `FreeMonsterRegions` | `void (uint32_t a1, void* regions)` | 3.2 |
| 1158 | `SetObjectInteraction16` | `void (Unit* object, uint64_t value)` | 6.2 |
| 1159 | `HandleSetWarpDestination16` | `void (const uint8_t* message)` | 6.3 |
| 1160 | `SendLinkTownPortal16` | `void (Game* game, void* client, uint32_t portalId, uint32_t twinId, uint16_t destLevel, uint16_t twinX, uint16_t twinY)` | 6.4 |
| 1161 | `HandleLinkTownPortal16` | `void (const uint8_t* message)` | 6.5 |
| 1166 | `AllocateActiveRoom` | `void* (void* act, void* room, void* a3, void* a4, uint32_t a5, uint32_t flags)` | 4.1 |
| 1167 | `PopulateRoomSpecialMonsters` | `void (Game* game, void* activeRoom)` | 4.2 |
| 1350 | `GenerateOutdoorLevel` | `void (void* a1, Level* level)` | 5.1 |
| 1351 | `PlaceOutdoorShrines` | `void (Level* level, int32_t count)` | 5.2 |
| 1352 | `PlaceRandomOutdoorPreset` | `uint32_t (uint8_t ctx, Level* level, int32_t presetId, int32_t a4)` | 5.3 |
| 1353 | `PlaceOutdoorPresetGroup` | `uint32_t (uint32_t ctx, Level* level, int32_t presetId, int32_t a4, int32_t a5, int32_t a6)` | 5.4 |
| 1354 | `PlaceOutdoorWaypoint` | `void (uint32_t ctx, Level* level)` | 5.5 |

`Game*`, `Level*`, `Unit*`, `InstanceResult*` and `Point*` are opaque game pointers. A `Point` is the game's position pair (`x`, `y`); the export only reads `hint.x` and `hint.y` and copies whole points. `bool` is a one-byte 0/1 result in `AL`.

No export reads or writes through an unbound field. Start-up requires the fields of 1155, 1156 and 1158 to 1161, except `game.field.game.superunique_spawned` (§3) and `game.field.player_data.name`, which are checked at run time only. Should a field these exports need still be unbound at run time, the export returns without effect (1155 returns 0) and logs one error per export and binding.

**Purpose of the group.** D2RLoader widens level ids from 8 to 16 bits (65,536 level ids). That covers the act lookup, the per-level monster-region array, and the portal and warp destinations carried on objects and in two portal messages. The group also replaces the outdoor-level placement passes so that they work on outdoor layouts of any size, with bounds checks that stop the process cleanly. It adds four hooks that let the Reload feature restore a level after a data-table reload. Finally, it gives shared-stash tab bodies no client instance, finds a nearby free spot for ground drops whose spot is blocked, and gates one debug toggle.

## 2. Levels and acts

### 2.1 `GetActFromLevelId` (1155)

`uint8_t GetActFromLevelId(uint64_t bankArg, int32_t levelId)`

1. If `levelId` is outside `1 … 65535`, return 0 without any game call. That includes 0, negative ids and ids of 65536 or more.
2. `rec = game.fn.get_level_record(bankArg, levelId)`. `bankArg` is forwarded unchanged.
3. Return 0 if `rec` is null. Otherwise `act = game.field.level_record.act`. Return `act` if `act < game.const.act_count`, else 0.

No side effects.

## 3. Monster regions

### 3.1 `InitializeGameMonsterRegions` (1156)

`void InitializeGameMonsterRegions(Game* game)`. Precondition: `game` is non-null. It replaces the game's region-array setup at game creation.

1. Allocate a zero-filled array of 65,536 pointer-sized entries, one per 16-bit level id, from the core's C runtime heap (`operator new`/`malloc` family). If the allocation fails, the process terminates.
2. Store its address in `game.field.game.monster_regions`.
3. `game.fn.build_monster_regions(game)`: the game fills the per-level region entries and consumes its own seed draws.
4. `n = game.field.data_tables.superunique_count` of `game.fn.get_data_tables(game.field.game.game_version)` (one byte). If `n > 0`, clear the first `n` bits of the game's superunique-spawned bitset, rounded up to whole bytes (that is, zero `ceil(n / 8)` bytes from its start). The bitset is stored inline in the game object: it starts at `game + game.field.game.superunique_spawned`, and the field holds no pointer. The host guarantees the bitset can hold `n` bits. If the field is unbound, leave the game object untouched and log one error through `core.log.error` per registration (once, even when several game-server threads create games at the same time). The released launch-session addendum sums 1156 up as clearing "one bit per level". The game's own superunique spawn code indexes this bitset by superunique id: it looks up the SuperUniques record for the id, tests that bit, and sets it after the spawn. So the clear covers the SuperUniques row count, and the addendum's one-line summary does not match.
5. `core.reload.on_game_created(game)`.

### 3.2 `FreeMonsterRegions` (1157)

`void FreeMonsterRegions(uint32_t a1, void* regions)`. `regions` is an array allocated by 3.1 (or null).

In this order:

1. `core.reload.on_regions_releasing(regions)`.
2. `core.herald.forget_game(regions)`. The array address identifies the game to the Herald loot tracker.
3. `game.fn.free_monster_regions(a1, regions)`: the game releases each per-level region. `a1` is forwarded unchanged.
4. If `regions` is non-null, release the array with the deallocator that matches step 1 of 3.1.

The two hooks must run before step 3, while the regions are still intact.

### 3.3 Reload hook contracts (provided elsewhere; informative for this group)

The Reload feature saves the current level, quits the game, reloads the data tables, starts the same offline character again, and restores the saved level. It is not part of this group. This group only calls it, and relies on this contract:

- `on_game_created(game)`: when a restore is waiting for its new game, and this game's map seed, difficulty and game-version selector equal the saved game's, the provider adopts `game` as the restore target and raises the game's unit-id counters to at least the saved values. When they differ, it abandons the restore. In every other state it does nothing.
- `on_regions_releasing(regions)`: when `regions` belongs to the adopted restore game, the provider resets its restore state. When a capture is armed for the game that owns `regions`, it captures the level snapshot (units, room flags, id counters) before teardown. Otherwise it does nothing.

Neither hook may throw. Both serialize on the provider's own lock.

## 4. Active rooms

### 4.1 `AllocateActiveRoom` (1166)

`void* AllocateActiveRoom(void* act, void* room, void* a3, void* a4, uint32_t a5, uint32_t flags)`

1. `flags2 = core.reload.room_flags(act, room, flags)`.
2. Return `game.fn.orig_AllocateActiveRoom(act, room, a3, a4, a5, flags2)`. Every other argument is unchanged, and the original's result is returned.

### 4.2 `PopulateRoomSpecialMonsters` (1167)

`void PopulateRoomSpecialMonsters(Game* game, void* activeRoom)`

1. If `core.reload.suppress_room_population(game, activeRoom)` is true: return, without calling the original.
2. Otherwise forward `(game, activeRoom)` to `game.fn.orig_PopulateRoomSpecialMonsters`.

### 4.3 Reload query contracts (provided elsewhere)

- `room_flags(act, room, flags)` returns `flags` unless every one of these holds: a restore is active (adopted or restoring); `act` is the restore game's act object for the saved act; and `room`'s level (`game.field.drlg_room.level`, then `game.field.level.id`) is the saved level id. When they all hold and the level has not yet been applied, the provider first applies the saved level to the game. If that fails, it abandons the restore, logs `Reload could not restore this level. Its room layout changed or memory was unavailable.` at error level, and returns `flags`. After that, when the snapshot holds a record for this room (matched by the room's position, size and identity), the provider returns `flags` OR that record's saved room flags.
- `suppress_room_population(game, activeRoom)` is true only while the provider is restoring units, `game` is the restore game, the active room's DRLG room is in the saved level, and the snapshot's record for that room has non-zero saved room flags. In every other case it is false.

## 5. Outdoor level generation

All five exports act on a level whose outdoor layout the game is building. They change only the level seed (§0.1.1) and the two outdoor grids (§0.1.2), and they place presets through the game.

Start-up requires every layout field and constant these exports read: `game.field.level.{outdoor,seed,size_x,size_y,id,generator}`, `game.field.level_links.target`, `game.field.outdoor.{width_cells,height_cells,main_grid,mark_grid}` and the constants of §9. Should one still be unbound at run time, 1350 only forwards to the original, 1351 and 1354 return without effect, 1352 and 1353 return 0, and one error naming the binding is logged per registration.

### 5.1 `GenerateOutdoorLevel` (1350)

`void GenerateOutdoorLevel(void* a1, Level* level)`. This is a bounds guard in front of the game's outdoor generator.

1. `level` null → `OutdoorFatal("the level is null", 0)`.
2. `game.field.level.outdoor` null → `OutdoorFatal("the outdoor layout is null", 0)`.
3. `sx = game.field.level.size_x`, `sy = game.field.level.size_y`, compared as signed values. Unless both `sy` and `sx` are greater than `game.const.outdoor_min_level_size`: `OutdoorFatal("the outdoor dimensions are too small to contain the map border", 0)`.
4. `W = sx >> game.const.outdoor_cell_shift`, `H = sy >> game.const.outdoor_cell_shift` (unsigned shifts). If `W·H > Bound(H)` (64-bit, §0.1.4): `OutdoorFatal("the game grid allocation would overflow", W·H)`.
5. `C = (H − 2)·(W − 2)` (64-bit). If `C ≥ 2^32`: `OutdoorFatal("the outdoor coordinate count is outside the game's random-number range", C)`.
6. Forward `(a1, level)` to `game.fn.orig_GenerateOutdoorLevel`.

### 5.2 `PlaceOutdoorShrines` (1351)

`void PlaceOutdoorShrines(Level* level, int32_t count)`. Marks up to `count` free interior cells as shrine spots, rotating through the four shrine marks `game.const.mark_shrine_0..3`.

1. `dims = OutdoorDims(level)`.
2. `k = draw(level) AND 3`. This draw happens even when `C = 0`.
3. If `C = 0`: return.
4. `list = ShuffledInterior(level, dims)`. `remaining = count`.
5. For every `(x, y)` in list order, read `f = cell(main_grid, x, y)` (every listed cell is read, even after `remaining` reaches 0). If `remaining > 0` and the cell is free (`f AND grid_blocked_mask = 0`):
   - `mark(mark_grid, x, y, game.const.mark_shrine_k)`,
   - `mark(main_grid, x, y, game.const.grid_shrine_taken)`,
   - `k = (k + 1) AND 3`, then `remaining = remaining − 1`.
6. Release the list.

`count ≤ 0` places nothing but still consumes `1 + 2·C` draws.

### 5.3 `PlaceRandomOutdoorPreset` (1352)

`uint32_t PlaceRandomOutdoorPreset(uint8_t ctx, Level* level, int32_t presetId, int32_t a4)`. It places preset `presetId` next to a preset anchor cell, or anywhere if no anchor works. It returns 1 when the preset was placed, else 0.

1. `dims = OutdoorDims(level)`.
2. Call `game.fn.get_level_preset_record(ctx, presetId)` once and ignore its result (the game validates the id).
3. If `C = 0`: return 0.
4. `list = ShuffledInterior(level, dims)`.
5. For each `(x, y)` in list order, if `cell(main_grid, x, y) AND game.const.grid_preset_anchor` is non-zero, try the eight neighbours in this fixed order of `(dx, dy)`: (−1, 0), (0, −1), (0, 1), (1, 0), (−1, −1), (1, 1), (1, −1), (−1, 1). For the neighbour `(nx, ny) = (x + dx, y + dy)`: if `game.fn.outdoor_test_preset(ctx, level, nx, ny, presetId, 0, 0)` is true, call `game.fn.outdoor_place_preset(ctx, level, nx, ny, presetId, a4, false)`, release the list and return 1. Neighbours are not bounds-checked here; the game's test function handles cells outside the grid.
6. If nothing was placed: `r = PlacePresetAnywhere(ctx, level, presetId, a4, 0, game.const.preset_anywhere_flags, dims)`. This builds and shuffles a second list, so it uses `2·C` more draws. Release the first list, then return `r`.

### 5.4 `PlaceOutdoorPresetGroup` (1353)

`uint32_t PlaceOutdoorPresetGroup(uint32_t ctx, Level* level, int32_t presetId, int32_t a4, int32_t a5, int32_t a6)`

`dims = OutdoorDims(level)`, then return `PlacePresetAnywhere(ctx, level, presetId, a4, a5, a6, dims)`. The game's callers may ignore the result.

### 5.5 `PlaceOutdoorWaypoint` (1354)

`void PlaceOutdoorWaypoint(uint32_t ctx, Level* level)`. Marks one cell as the level's waypoint spot.

1. `dims = OutdoorDims(level)`.
2. **Linked-exit placement.** This step applies only when `game.field.level.id` equals `game.const.level_special_waypoint`.
   1. `gen = game.field.level.generator`. If it is null: `OutdoorFatal("the special waypoint has no level generator", 0)`.
   2. `links = game.fn.get_level_links(ctx, gen, game.const.level_special_waypoint)`, the level's exit links. If it is null: `OutdoorFatal("the special waypoint has no visibility data", 0)`. `target(e)` is entry `e` of the id array at `game.field.level_links.target`, the level id that exit `e` leads to, for `e = 0 … game.const.exit_link_count − 1`.
   3. `e` = the first exit index whose `target(e)` equals `game.const.level_special_waypoint_link`. `bit = 1 << (game.const.mark_exit_link_base + e)` when one exists, else `bit = game.const.mark_exit_link_default`.
   4. Scan `y = 0 … H−1` (outer) and `x = 0 … W−1` (inner). Take the first cell where `cell(mark_grid, x, y) AND bit` and `cell(main_grid, x, y) AND game.const.grid_waypoint_ground` are both non-zero. Clamp it into the interior:
      - `x1 = x + 1` if `x = 0`, else `x`; then `x2 = x1 − 1` if `x1 = W − 1`, else `x1`.
      - `y1 = max(y, 1)`; then `y2 = y1 − 1` if `y1 = H − 1`, else `y1`.
   5. If such a cell exists: `mark(mark_grid, x2, y2, game.const.mark_waypoint_linked)`, `mark(main_grid, x2, y2, game.const.grid_waypoint_taken)`, and return. No seed draws happen on this path.
   6. If none exists, continue with step 3.
3. **Random placement.** If `C = 0`, return. Otherwise `list = ShuffledInterior(level, dims)`. Take the first free cell in list order and mark it: `mark(mark_grid, x, y, game.const.mark_waypoint)` and `mark(main_grid, x, y, game.const.grid_waypoint_taken)`. If no listed cell is free, nothing is marked. Release the list.

## 6. Portals and warps with 16-bit levels

### 6.1 D2RLoader's 16-bit portal messages (wire formats)

The 14-byte and 81-byte portal messages below are D2RLoader's own wire formats: its 16-bit-widened forms of the game's set-warp-destination and link-town-portal messages. Both travel on the game's own server-to-client stream. Only D2RLoader code writes them (6.4) and reads them (6.3, 6.5). All integers are little-endian and unaligned. Byte positions are decimal, counted from the start of the message.

**Set warp destination, 14 bytes** (message id 96), read by 1159:

| Bytes | Type | Meaning |
|-|-|-|
| 0 | u8 | message id (not checked by the handler) |
| 1 | u8 | portal state bits |
| 2–3 | u16 | destination level (16-bit interact value) |
| 4–7 | u32 | object unit id |
| 8–9 | u16 | twin x |
| 10–11 | u16 | twin y |
| 12–13 | u16 | warp destination level; 0 means "no twin position" |

**Link town portal, 81 bytes** (message id 130), written by 1160 and read by 1161:

| Bytes | Type | Meaning |
|-|-|-|
| 0 | u8 | 130 |
| 1–4 | u32 | owner (player) unit id |
| 5–65 | char[61] | owner name: at most 60 bytes of text, zero-padded. Byte 65 is always 0. |
| 66–69 | u32 | portal object unit id |
| 70–73 | u32 | twin portal object unit id; 4294967295 means none |
| 74–75 | u16 | destination level |
| 76–77 | u16 | twin x |
| 78–79 | u16 | twin y |
| 80 | u8 | portal flag (0 unless set as in 6.4 step 4) |

### 6.2 `SetObjectInteraction16` (1158)

`void SetObjectInteraction16(Unit* object, uint64_t value)`. Precondition: `object` and its `game.field.unit.data` are non-null.

Let `data = game.field.unit.data`. Store bits 0–7 of `value` in `game.field.object_data.interact_type` and bits 8–15 in `game.field.object_data.interact_type_high`. Higher bits are ignored. Together the two hold a 16-bit interact value: `interact_type` holds the lower half and `interact_type_high` the upper half. For portals the value is the destination level id.

### 6.3 `HandleSetWarpDestination16` (1159)

`void HandleSetWarpDestination16(const uint8_t* message)`. Precondition: `message` points to at least 14 readable bytes laid out as in 6.1.

1. `obj = game.fn.client_find_unit(u32 at 4, game.const.unit_kind_object)`. If it is null, return.
2. Set the object's 16-bit interact value to `u16 at 2`, exactly as 6.2 does.
3. OR `(u8 at 1) AND game.const.portal_state_mask` into `game.field.object_data.portal_state`. The bits are ORed in and never cleared.
4. `game.field.unit.warp_dest_level = u16 at 12`.
5. If `u16 at 12` is non-zero: `game.field.unit.warp_target_x = u16 at 8` and `game.field.unit.warp_target_y = u16 at 10`. Otherwise both stay unchanged.

### 6.4 `SendLinkTownPortal16` (1160)

`void SendLinkTownPortal16(Game* game, void* client, uint32_t portalId, uint32_t twinId, uint16_t destLevel, uint16_t twinX, uint16_t twinY)`. Precondition: `game` is non-null.

1. `portal = game.fn.server_find_unit(game, game.const.unit_kind_object, portalId)`. If it is null, return without sending.
2. `ownerId = game.fn.portal_owner_id(portal)`, then `owner = game.fn.server_find_unit(game, game.const.unit_kind_player, ownerId)`. If it is null, return without sending.
3. `name` is the NUL-terminated string stored inline at `game.field.player_data.name` in `game.fn.get_player_data(owner)`; the field is the characters themselves, not a pointer.
4. Build the 81-byte message of 6.1, zero-filled first:
   - the owner id is `game.field.unit.id` of `owner`;
   - the name is the bytes of `name` before its NUL, at most 60; nothing past the 60th byte is read;
   - `portalId`, `twinId`, `destLevel`, `twinX` and `twinY` go in their fields;
   - the portal flag: if `game.fn.unit_has_state(owner, game.const.state_portal_flag)` is non-zero and `list = game.fn.get_state_stat_list(owner, game.const.state_portal_flag)` is non-null, the flag is the low byte of `game.fn.get_stat_in_list(game.field.game.game_version, list, game.const.stat_portal_flag, 0)`. Otherwise it is 0.
5. `game.fn.send_to_client(client, message, 81)`.

### 6.5 `HandleLinkTownPortal16` (1161)

`void HandleLinkTownPortal16(const uint8_t* message)`. Precondition: `message` points to at least 81 readable bytes laid out as in 6.1. The export returns nothing.

1. `p = game.fn.client_find_unit(u32 at 66, game.const.unit_kind_object)`. If it is non-null:
   - `game.fn.set_portal_owner_name(p, message + 5)`;
   - `game.field.unit.warp_target_x = u16 at 76`, `warp_target_y = u16 at 78`, `warp_dest_level = u16 at 74`;
   - `game.field.unit.portal_flag = u8 at 80`.
2. If `u32 at 70` is 4294967295: return.
3. `t = game.fn.client_find_unit(u32 at 70, game.const.unit_kind_object)`. If it is non-null: `game.fn.set_portal_owner_name(t, message + 5)` and `game.field.unit.portal_flag = u8 at 80`. The twin's position and destination fields are not written.
4. Call `game.fn.client_link_portal_owner(u32 at 1, u32 at 66, u32 at 70)`, whether or not `p` or `t` was found. Its result, if any, is ignored.

## 7. Units

### 7.1 `CreateUnitClone` (1028) and `ReinstanceUnit` (1029)

`InstanceResult* CreateUnitClone(void* a1, InstanceResult* out, void* a3, void* a4, Unit* source, uint8_t a6)`
`InstanceResult* ReinstanceUnit(void* a1, InstanceResult* out, Unit* source, void* a4, void* a5)`

Both replace the game's routines that build a client-side instance for a unit, and both return the result through `out` (returned in `RAX`). They behave like group 07's `CreateMirroredUnitInstance`. A unit in the shared-stash state is a shared-stash tab body (`stash-tabs.md`), which never gets a client instance:

1. If `source` is non-null and `game.fn.unit_has_state(source, game.const.state_shared_stash)` is non-zero:
   - `stash.note_tab_body(game.field.unit.id of source)`;
   - `stash.detach_entity(game.field.unit.instance_key of source)` (a null key is ignored);
   - if `out` is non-null, set it to the empty result (`game.fn.mirror_result_clear(out)`) and return `out`; otherwise return null;
   - the original is not called.
2. Otherwise forward all arguments (six for 1028, five for 1029) to the original and return its result.

### 7.2 `FindGroundDropPosition` (1154)

`void* FindGroundDropPosition(void* ctx, Point* out, const Point* hint, int32_t a4, uint16_t flagsA, uint16_t flagsB, int32_t a7)`. It returns the game's non-null result on success, else null. When the requested spot is blocked, it extends the game's drop-spot search with a nearby-free-spot search.

1. If `ctx` or `out` is null: return null without any game call.
2. If `hint` is null: return `game.fn.orig_FindGroundDropPosition(ctx, out, null, a4, flagsA, flagsB, a7)`.
3. `blocked = game.fn.collision_at(ctx, hint.x, hint.y, flagsB OR game.const.drop_extra_collision_mask)`.
4. If `blocked` is 0: return `game.fn.orig_FindGroundDropPosition(ctx, out, hint, a4, flagsA, flagsB, a7)`.
5. Otherwise: `p = *hint` (a local copy) and `r = game.fn.find_free_spot_near(ctx, &p, 0, 1, flagsA OR game.const.drop_extra_collision_mask, flagsB, 0, 50, 1)`. If `r` is non-null, `*out = p`. Return `r`. `*out` is not written when `r` is null.

### 7.3 `ToggleTranslatedUnitPaths` (1122)

`bool ToggleTranslatedUnitPaths(void)`. This is the game's developer toggle for drawing translated unit paths, gated by D2RLoader's debug switches.

1. If `core.debug.mod_disabled_debug()` is true: return false, with no change.
2. If the binding `game.var.translated_unit_paths` is not provided by the host, or `game.var.debug_disabled` is non-zero: return false, with no change.
3. `v = (game.var.translated_unit_paths == 0) ? 1 : 0`. Store `v` and return `v == 1`.

`game.var.debug_disabled` is required. `game.var.translated_unit_paths` is optional, and when it is absent the export only ever returns false.

## 8. Coverage and side-effect summary

18 of 18: 1028, 1029, 1122, 1154, 1155, 1156, 1157, 1158, 1159, 1160, 1161, 1166, 1167, 1350, 1351, 1352, 1353, 1354.

None of these exports reads or writes files or the registry, starts a process, or opens a network connection. 1160 hands one message to the game's own client stream; 1159 and 1161 read the matching messages. The only D2RLoader data formats involved are the two portal messages (6.1) and, indirectly through `core.debug`, the `data/global/.DISABLE_DEBUG` marker file. No export touches any login, Battle.net, licence or DRM path.

## 9. Binding registry entries needed (neutral names)

| Name | Kind | Meaning |
|---|---|---|
| `game.fn.orig_AllocateActiveRoom`, `orig_PopulateRoomSpecialMonsters`, `orig_GenerateOutdoorLevel`, `orig_FindGroundDropPosition`, `orig_CreateUnitClone`, `orig_ReinstanceUnit` | functions | the game functions these exports replace |
| `game.fn.get_level_record(bankArg, levelId)` | function | Levels table record, or null |
| `game.field.level_record.act`, `game.const.act_count` | field, constant | the level's act; number of acts |
| `game.fn.get_data_tables(gameVersion)`, `game.field.data_tables.superunique_count` | function, field | data tables; SuperUniques row count |
| `game.field.game.monster_regions` | field | the per-level monster-region array |
| `game.field.game.superunique_spawned` | field | start of the superunique "already spawned" bitset, stored inline in the game object |
| `game.field.game.game_version` | field | game-version selector byte (data bank) |
| `game.fn.build_monster_regions(game)`, `game.fn.free_monster_regions(a1, regions)` | functions | the game's per-level region build and release |
| `game.field.drlg_room.level`, `game.field.level.id` | fields | the room's level; the level id (used by `core.reload` providers and by 5.5) |
| `game.field.level.seed` | field | the level seed state |
| `game.const.seed_multiplier` | constant | seed step multiplier (shared with group 07) |
| `game.field.level.outdoor`, `game.field.level.size_x`, `game.field.level.size_y`, `game.field.level.generator` | fields | outdoor layout; level size; the level's generator object |
| `game.const.outdoor_min_level_size`, `game.const.outdoor_cell_shift` | constants | level size a valid outdoor level must exceed; shift from level size to grid cells |
| `game.field.outdoor.width_cells`, `game.field.outdoor.height_cells` | fields | outdoor grid size in cells |
| `game.field.outdoor.main_grid`, `game.field.outdoor.mark_grid` | fields | offset of each inline grid in the outdoor layout |
| `game.fn.outdoor_grid_get(grid, x, y)`, `game.fn.outdoor_grid_alter(grid, x, y, bits, op)`, `game.const.grid_op_or` | functions, constant | cell read; cell update; the OR operation code |
| `game.const.grid_blocked_mask` | constant | main-grid bits that make a cell not free |
| `game.const.grid_preset_anchor` | constant | main-grid preset anchor bit |
| `game.const.grid_shrine_taken`, `game.const.mark_shrine_0..3` | constants | main-grid shrine bit; the four mark-grid shrine bits |
| `game.const.grid_waypoint_ground`, `game.const.grid_waypoint_taken` | constants | main-grid waypoint ground and taken bits |
| `game.const.mark_waypoint`, `game.const.mark_waypoint_linked` | constants | mark-grid waypoint bits (random and linked placement) |
| `game.const.mark_exit_link_base`, `game.const.mark_exit_link_default` | constants | bit index of exit 0's mark-grid exit bit; the mark bit used when no exit matches |
| `game.const.level_special_waypoint`, `game.const.level_special_waypoint_link` | constants | level that places its waypoint by an exit link; the linked level id searched for |
| `game.fn.get_level_links(ctx, generator, levelId)`, `game.field.level_links.target`, `game.const.exit_link_count` | function, field, constant | the level's exit links, or null; the level id exit `e` leads to; number of exits |
| `game.fn.get_level_preset_record(ctx, presetId)` | function | preset record lookup (result unused) |
| `game.fn.outdoor_test_preset(ctx, level, x, y, presetId, a, b)`, `game.fn.outdoor_place_preset(ctx, level, x, y, presetId, a4, flag)`, `game.const.preset_anywhere_flags` | functions, constant | can the preset go here; place it; the test flags of the anywhere fallback in 5.3 |
| `game.fn.server_find_unit(game, kind, id)`, `game.fn.client_find_unit(id, kind)` | functions | unit lookup on server and client |
| `game.const.unit_kind_player`, `game.const.unit_kind_object` | constants | unit kinds |
| `game.field.unit.id`, `game.field.unit.data`, `game.field.unit.instance_key` | fields | unit id; unit data; client instance key (shared with group 07) |
| `game.field.unit.warp_dest_level`, `.warp_target_x`, `.warp_target_y`, `game.field.unit.portal_flag` | fields | a portal unit's warp destination level, twin position and flag |
| `game.field.object_data.interact_type`, `.interact_type_high`, `.portal_state`, `game.const.portal_state_mask` | fields, constant | lower and upper halves of the 16-bit interact value; portal state bits; the state bits a set-warp message may set |
| `game.fn.portal_owner_id(portal)`, `game.fn.get_player_data(unit)`, `game.field.player_data.name` | functions, field | portal owner; character name (inline C string) |
| `game.fn.unit_has_state(unit, state)`, `game.fn.get_state_stat_list(unit, state)`, `game.fn.get_stat_in_list(gameVersion, list, stat, layer)` | functions | state test; state stat list; stat value in a list |
| `game.const.state_portal_flag`, `game.const.stat_portal_flag` | constants | state and stat that supply the portal flag |
| `game.const.state_shared_stash` | constant | the shared-stash state of tab bodies, which get no client instance (shared with group 07 and the stash group) |
| `game.fn.mirror_result_clear(out)` | function | set an instance result to empty (shared with group 07) |
| `game.fn.send_to_client(client, bytes, length)` | function | queue a server-to-client message |
| `game.fn.set_portal_owner_name(unit, name)`, `game.fn.client_link_portal_owner(ownerId, portalId, twinId)` | functions | client-side portal ownership |
| `game.fn.collision_at(ctx, x, y, mask)`, `game.fn.find_free_spot_near(ctx, point, a, b, mask, flagsB, c, d, e)`, `game.const.drop_extra_collision_mask` | functions, constant | point collision test; nearby free-spot search; extra mask ORed into both searches |
| `game.var.translated_unit_paths` (optional), `game.var.debug_disabled` | globals | developer path-drawing toggle; the game's debug lock (shared with group 07) |

## 10. Synthetic behaviour test vectors

All inputs are synthetic fakegame objects and scripted `core.*` stand-ins. All constants are fake.

**Defaults** (unless a row says otherwise):
- `game.const.seed_multiplier` = 3, and the level seed starts at `{low 1, high 0}`, so the draws are 3, 9, 27, 81, … (powers of 3);
- `outdoor_min_level_size` = 7, `outdoor_cell_shift` = 2, `act_count` = 4, `portal_state_mask` = 1;
- grids are 4×4 cells, so the interior is (1,1), (2,1), (1,2), (2,2) and `C` = 4, and every grid cell starts at 0;
- every other fake constant has a distinct arbitrary value and is written by name.

"Shuffled order" means the interior list after `ShuffledInterior`. With these defaults the 2·C draws always swap entries 1 and 3 an even number of times, so the shuffled order is the row order (1,1), (2,1), (1,2), (2,2).

| ID | Export | Input | Expected |
|---|---|---|---|
| V-1155-1 | `GetActFromLevelId` | levelId 0; 65536; −1 | 0, with no record lookup |
| V-1155-2 | `GetActFromLevelId` | levelId 1, record act 2 | 2; lookup called with `(bankArg, 1)` |
| V-1155-3 | `GetActFromLevelId` | levelId 65535, record act 4 | 0 |
| V-1155-4 | `GetActFromLevelId` | levelId 7, record null | 0 |
| V-1156-1 | `InitializeGameMonsterRegions` | superunique count 66; the inline bitset pre-filled with 255 | `monster_regions` = new 65,536-entry zeroed array; builder called once after it is stored; the builder sees the stored array and the bitset not yet cleared; bitset bytes 0–8 zero, bytes 9 onward still 255, other game fields unchanged; then `on_game_created(game)`, which sees the bitset already cleared |
| V-1156-2 | `InitializeGameMonsterRegions` | superunique count 0 | bitset untouched; hooks called in the same order |
| V-1156-3 | `InitializeGameMonsterRegions` | superunique count 66; `game.field.game.superunique_spawned` unbound; called twice | the game object past `monster_regions` untouched; regions built and `on_game_created` called each time; one error logged |
| V-1156-4 | `InitializeGameMonsterRegions` | field unbound; 8 threads each create a game at once | every game past `monster_regions` untouched; 8 `on_game_created` calls; exactly one error logged |
| V-1157-1 | `FreeMonsterRegions` | a1 7, regions R | calls in order: `on_regions_releasing(R)`, `forget_game(R)`, `free_monster_regions(7, R)`; then R released |
| V-1157-2 | `FreeMonsterRegions` | regions null | the three calls with null; no release |
| V-1166-1 | `AllocateActiveRoom` | flags 1; `room_flags` returns 5; original returns P | original gets `(act, room, a3, a4, a5, 5)`; returns P |
| V-1167-1 | `PopulateRoomSpecialMonsters` | `suppress_room_population` true | original not called |
| V-1167-2 | `PopulateRoomSpecialMonsters` | false | original called with `(game, activeRoom)` |
| V-1350-1 | `GenerateOutdoorLevel` | size 64×48 | original called with `(a1, level)` |
| V-1350-2 | `GenerateOutdoorLevel` | size_x 7 | fatal: `Outdoor map generation stopped because the outdoor dimensions are too small to contain the map border (detail=0).`; process stops; original not called |
| V-1350-3 | `GenerateOutdoorLevel` | outdoor null | fatal text ends `the outdoor layout is null (detail=0).` |
| V-1350-4 | `GenerateOutdoorLevel` | size_x 2^31−1, size_y 2^31−1 | fatal `the game grid allocation would overflow`, detail = (2^29−1)^2 = 288230375077969921 |
| V-1351-1 | `PlaceOutdoorShrines` | count 2; all cells free | first draw 3 → k = 3; (1,1): mark `mark_shrine_3` and main `grid_shrine_taken`; (2,1): `mark_shrine_0` and `grid_shrine_taken`; no others; seed low word 19683 after 9 draws |
| V-1351-2 | `PlaceOutdoorShrines` | count 2; main (1,1) has a `grid_blocked_mask` bit | shrines at (2,1) with `mark_shrine_3` and at (1,2) with `mark_shrine_0` |
| V-1351-3 | `PlaceOutdoorShrines` | grid 2×5 (C = 0) | one draw; no grid writes |
| V-1351-4 | `PlaceOutdoorShrines` | count 0 | no grid writes; 9 draws; every interior cell read once |
| V-1351-5 | `PlaceOutdoorShrines` | width_cells 1 | fatal `the outdoor dimensions are too small to contain the map border` |
| V-1352-1 | `PlaceRandomOutdoorPreset` | main (1,1) has `grid_preset_anchor`; test true only at (1,0) | test calls (0,1) then (1,0), each with args `(presetId, 0, 0)`; place at (1,0) with `(presetId, a4, false)`; returns 1; 8 draws |
| V-1352-2 | `PlaceRandomOutdoorPreset` | no anchor; test true only at (2,2) with `(presetId, 0, preset_anywhere_flags)` | fallback: second shuffled list; place at (2,2); returns 1; 16 draws |
| V-1352-3 | `PlaceRandomOutdoorPreset` | grid 5×2 | preset record looked up once; returns 0; no draws |
| V-1353-1 | `PlaceOutdoorPresetGroup` | a5 4, a6 9; test true only at (2,1) | test (1,1) then (2,1) with `(presetId, 4, 9)`; place at (2,1) with `(presetId, a4, false)`; returns 1 |
| V-1353-2 | `PlaceOutdoorPresetGroup` | test never true | returns 0; 8 draws; nothing placed |
| V-1354-1 | `PlaceOutdoorWaypoint` | ordinary level id; main (1,1) blocked | (2,1): mark `mark_waypoint`, main `grid_waypoint_taken`; 8 draws |
| V-1354-2 | `PlaceOutdoorWaypoint` | every interior cell blocked | no grid writes; 8 draws |
| V-1354-3 | `PlaceOutdoorWaypoint` | special level; grid 5×4; `exit_link_count` 8; targets {7, `level_special_waypoint_link`, 0, 0, 0, 0, 0, 0}; mark (0,2) has bit `1 << (mark_exit_link_base + 1)` and main (0,2) has `grid_waypoint_ground` | marks at (1,2): `mark_waypoint_linked` and `grid_waypoint_taken`; no draws |
| V-1354-4 | `PlaceOutdoorWaypoint` | as V-1354-3 but the match is at (4,3) | marks at (3,2) |
| V-1354-5 | `PlaceOutdoorWaypoint` | special level; no target matches; `mark_exit_link_default` set on mark (2,0) with ground | marks at (2,1) |
| V-1354-6 | `PlaceOutdoorWaypoint` | special level; no qualifying cell | random placement as V-1354-1 |
| V-1354-7 | `PlaceOutdoorWaypoint` | special level; generator null | fatal `the special waypoint has no level generator (detail=0).` |
| V-1354-8 | `PlaceOutdoorWaypoint` | special level; links null | fatal `the special waypoint has no visibility data (detail=0).` |
| V-1158-1 | `SetObjectInteraction16` | value 4660 (bits 8–15 = 18, bits 0–7 = 52); also value 4660 + 65536 | interact_type 52, interact_type_high 18 (both cases) |
| V-1159-1 | `HandleSetWarpDestination16` | message {96, 7, u16 300, u32 41, u16 10, u16 20, u16 300}; object 41 exists, portal_state 4 | interact 300 (44 / 1); portal_state 5; warp_dest_level 300; target (10, 20) |
| V-1159-2 | `HandleSetWarpDestination16` | as V-1159-1 with bytes 12–13 = 0 and target previously (5, 6) | warp_dest_level 0; target stays (5, 6) |
| V-1159-3 | `HandleSetWarpDestination16` | object not found | no writes |
| V-1160-1 | `SendLinkTownPortal16` | portal 41 → owner 9 named "Abc", no portal-flag state; args twin 42, level 300, (10, 20) | one 81-byte message: [0]=130, owner 9, name "Abc" + zeros to byte 65, 41, 42, 300, 10, 20, flag 0 |
| V-1160-2 | `SendLinkTownPortal16` | owner name of 70 characters | bytes 5–64 hold the first 60 characters; byte 65 = 0 |
| V-1160-3 | `SendLinkTownPortal16` | owner in `state_portal_flag`; list stat `stat_portal_flag` = 513 | flag byte 1 |
| V-1160-4 | `SendLinkTownPortal16` | portal missing; or owner missing | nothing sent |
| V-1160-5 | `SendLinkTownPortal16` | 60 name bytes without a NUL, followed by unreadable memory | bytes 5–64 hold them; byte 65 = 0; no fault |
| V-1161-1 | `HandleLinkTownPortal16` | the V-1160-1 message; portal 41 and twin 42 exist | 41: owner name "Abc", target (10, 20), level 300, flag 0; 42: name and flag only; then `client_link_portal_owner(9, 41, 42)` |
| V-1161-2 | `HandleLinkTownPortal16` | twin field 4294967295 | portal 41 updated; no twin lookup; no link call |
| V-1161-3 | `HandleLinkTownPortal16` | neither unit found, twin 42 | no writes; `client_link_portal_owner(9, 41, 42)` still called |
| V-1028-1 | `CreateUnitClone` | source with id 77 in `state_shared_stash`, instance key K; out non-null | 77 is a tab body and K is detached; out cleared; returns out; original not called |
| V-1028-2 | `CreateUnitClone` | as V-1028-1, key null, out null | 77 is a tab body, nothing is detached; returns null |
| V-1028-3 | `CreateUnitClone` | source not in the state | original called with all six arguments; its result returned |
| V-1029-1 | `ReinstanceUnit` | as V-1028-1 with the unit as the third argument | same as V-1028-1 |
| V-1029-2 | `ReinstanceUnit` | source null | original called with all five arguments |
| V-1154-1 | `FindGroundDropPosition` | ctx null | null; no game calls |
| V-1154-2 | `FindGroundDropPosition` | hint null | original called with `(ctx, out, null, a4, flagsA, flagsB, a7)` |
| V-1154-3 | `FindGroundDropPosition` | hint (5,6); collision 0 | `collision_at(ctx, 5, 6, flagsB OR drop_extra_collision_mask)`; original called with the hint |
| V-1154-4 | `FindGroundDropPosition` | hint (5,6); collision 1; search moves the point to (7,6) and returns R | `find_free_spot_near(ctx, &p, 0, 1, flagsA OR drop_extra_collision_mask, flagsB, 0, 50, 1)`; `*out` = (7,6); returns R; original not called |
| V-1154-5 | `FindGroundDropPosition` | as V-1154-4 but the search returns null | null; `*out` unchanged |
| V-1122-1 | `ToggleTranslatedUnitPaths` | mod debug disabled | false; toggle unchanged |
| V-1122-2 | `ToggleTranslatedUnitPaths` | `debug_disabled` 1 | false; unchanged |
| V-1122-3 | `ToggleTranslatedUnitPaths` | toggle 0 | true; toggle 1 |
| V-1122-4 | `ToggleTranslatedUnitPaths` | toggle 5 | false; toggle 0 |
| V-1122-5 | `ToggleTranslatedUnitPaths` | toggle binding absent | false |

## 11. Out of scope

The Reload feature itself, Herald loot tracking, the debug-disable marker handling (owned by the debug and console code), and the game functions named in §9. Nothing in this group involves any login, Battle.net, licence, DRM or identity path.
