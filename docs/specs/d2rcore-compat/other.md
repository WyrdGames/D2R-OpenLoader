# D2RCore compatibility spec — Group 14: Other

Exports: 2. Target directory: `compat/d2rcore/other/`.

## 0. Conventions

- **Calling convention.** Both exports use the Microsoft x64 calling convention. Names are undecorated C names exported at the listed ordinals.
- **Bindings.** An implementation reaches the game only through the binding registry: `game.fn.<name>` (game function), `game.var.<name>` (game global), `game.field.<struct>.<name>` (field of a game structure, through the registry accessor) and `game.const.<name>` (host-supplied game constant).
- **Game random step.** `Step(seed)` advances a game seed pair `{lo, hi}`: `x = lo * game.const.seed_multiplier + hi` (unsigned 64-bit). It stores `lo = x mod 2^32` and `hi = x div 2^32` and returns the new `lo`. This matches group 13's neutral seed recurrence.
- **Bool returns.** Only the low 8 bits of a `bool` return value are defined.

## 1. Export index

| Ordinal | Name | Section |
|-|-|-|
| 1229 | `ReadPlayerFormatStatId` | 2 |
| 1355 | `PlaceSecondaryBorderGroup` | 3 |

## 2. `ReadPlayerFormatStatId` (1229)

`uint32_t ReadPlayerFormatStatId(BitReader* reader, uint32_t bits, uint64_t passthrough1, uint64_t passthrough2)`

The game calls this to read one stat id from the player-stats section of a character save. D2RLoader's **wide player format** stores those ids in 16 bits, with 65535 as the terminator. The stock format uses `game.const.player_stat_id_bits` bits and the terminator `game.const.player_stat_id_terminator`.

**Thread-local context** (owned by the saves group's player-stats reader, which sets it for the duration of a read):

- `tls.player_format`: a pointer, possibly null, to `{ wide: bool, failed: bool }`;
- `tls.player_stats_read_failed`: a bool.

**Behaviour**

1. If `tls.player_format` is non-null and its `wide` is true: `n = 16`, `term = 65535`. Otherwise: `n = bits` (the caller's value, unchanged) and `term = game.const.player_stat_id_terminator`.
2. `v = game.fn.bit_reader_read(reader, n, passthrough1, passthrough2)`.
3. If `game.field.bit_reader.overflow` of `reader` is 0 and (`v == term` or `v < 32768`): return 65535 when `v == term`, else `v`.
4. Otherwise: set `tls.player_stats_read_failed = true`; if `tls.player_format` is non-null, set its `failed = true`; return 65535.

## 3. `PlaceSecondaryBorderGroup` (1355)

`bool PlaceSecondaryBorderGroup(uint8_t placementFlag, OutdoorContext* ctx, BorderGroup* group, BorderPreset* preset)`

This replaces the game's placement of a secondary border group during outdoor level generation. It visits every candidate cell in a seeded random order and stops after the group's last placement.

### 3.1 Fatal errors

`OutdoorFatal(reason, detail)` formats `Outdoor map generation stopped because <reason> (detail=<detail as unsigned decimal>).` into 256 bytes, passes it to the core's fatal-error reporter, and then terminates the process fail-fast. It never returns.

### 3.2 Behaviour

Let `level = game.field.outdoor_ctx.level`, `grid = game.field.outdoor_ctx.grid` and `mode = game.field.outdoor_ctx.mode`.

1. If `ctx`, `group` or `preset` is null: `OutdoorFatal("a secondary-border argument is null", 0)`.
2. If `level` or `grid` is null, or `game.field.level.layout_flags` (a pointer) is null: `OutdoorFatal("the secondary-border layout is null", 0)`.
3. Let `span = game.field.border_group.span`, `pw = game.field.border_preset.width` and `ph = game.field.border_preset.height` (signed 32-bit). If `span ≤ 0`, `pw ≤ 0` or `ph ≤ 0`: `OutdoorFatal("a secondary-border dimension is invalid", 0)`.
4. `adjust = 1`. If `mode == game.const.outdoor_ctx_mode_adjusted`, `adjust` is `+1` when `(layout_flags & game.const.border_layout_adjust_mask) == 0` and `−1` otherwise, where `layout_flags` is the bound flag value read from `game.field.level.layout_flags`.
5. Using signed 64-bit arithmetic, compute `cols = game.field.outdoor_grid.width − pw·span + adjust` and `r1 = game.field.outdoor_grid.height − ph·span`, then `rows = r1 + 1`. If `cols < −2^31` or `r1 < −2^31 − 1`: `OutdoorFatal("the secondary-border dimensions are outside the game's range", 0)`.
6. If `cols == 0`, `rows == 0`, or `cols` and `rows` have opposite signs: if `pw == 2147483647`, `OutdoorFatal("the secondary-border variant width would overflow", pw)`. Otherwise return false.
7. If `cols < 0` (so both are negative): `OutdoorFatal("the secondary-border area is negative", 0)`.
8. `count = rows · cols`. If the product overflows 64 bits: `OutdoorFatal("the secondary-border coordinate count is too large", cols)`. If `count ≥ 2^32`: `OutdoorFatal("the secondary-border coordinate storage size would overflow", count)`. If `pw == 2147483647`: `OutdoorFatal("the secondary-border variant width would overflow", pw)`.
9. Allocate `count` cells of `(x, y)` (two unsigned 32-bit values each). On failure: `OutdoorFatal("coordinate storage could not be allocated", count)`. Fill row-major: `cell[y·cols + x] = (x, y)` for `y` in `[0, rows)` and `x` in `[0, cols)`.
10. **Shuffle.** Repeat `count` times: `a = Step(seed) mod count`, then `b = Step(seed) mod count`, then swap `cell[a]` and `cell[b]`. `seed` is the level's seed pair, `game.field.level.seed`.
11. **Place.** For `i` from 0 to `count − 1`, with `(x, y) = cell[i]`:
    1. If `mode == game.const.outdoor_ctx_mode_adjusted`, `cols ≤ 5`, `game.field.level.drlg_type` is in `[game.const.border_skip_drlg_min, game.const.border_skip_drlg_max]`, `r1 ≤ 4` and `(x, y) == (2, 2)`: skip this cell.
    2. If `game.fn.outdoor_border_can_place(placementFlag, x, y, ctx, preset, group)` returns false: continue with the next cell.
    3. Let `k = game.field.border_preset.variant_count`. `variant = pw + 1` when `k ≤ 0`; otherwise `variant = ((Step(seed) mod k) + 1) · (pw + 1)`, computed in 64 bits. If `variant > 2147483647`: `OutdoorFatal("the secondary-border variant is too large", 0)`.
    4. `game.fn.outdoor_border_place(placementFlag, x, y, ctx, preset, group, variant)`.
    5. If `game.field.border_group.remaining < 2` (unsigned): release the cells and return true.
12. Release the cells and return false.

`placementFlag` is passed through and not interpreted.

## 4. D2RLoader's own data

- **Wide player format:** player-stats ids are 16-bit, the terminator is 65535 and valid ids are below 32768. The saves group decides when `wide` is set.
- **Fixed texts:** the fatal-error template and reasons in §3, byte for byte.

## 5. Game-side bindings

| Kind | Names |
|-|-|
| `game.fn` | `bit_reader_read`, `outdoor_border_can_place`, `outdoor_border_place` |
| `game.var` | none |
| `game.field` | `bit_reader.overflow`; `outdoor_ctx.level`, `outdoor_ctx.grid`, `outdoor_ctx.mode`; `outdoor_grid.width`, `outdoor_grid.height`; `level.layout_flags`, `level.seed`, `level.drlg_type`; `border_group.span`, `border_group.remaining`; `border_preset.width`, `border_preset.height`, `border_preset.variant_count` |
| `game.const` | `player_stat_id_bits`, `player_stat_id_terminator`, `seed_multiplier`, `outdoor_ctx_mode_adjusted`, `border_layout_adjust_mask`, `border_skip_drlg_min`, `border_skip_drlg_max` |

## 6. Synthetic test vectors (fakegame)

The fakegame uses synthetic constants `player_stat_id_terminator = 511` (`bits = 9`), `outdoor_ctx_mode_adjusted = 9`, `border_layout_adjust_mask = 0x30`, `border_skip_drlg_min = 10`, `border_skip_drlg_max = 15`.

| # | Export | Setup | Call | Expected |
|-|-|-|-|-|
| V1 | 1229 | no context; reader yields 42 | `(r, 9, 0, 0)` | reader asked for 9 bits; returns 42 |
| V2 | 1229 | no context; reader yields 511 | `(r, 9, 0, 0)` | 65535 |
| V3 | 1229 | context wide; reader yields 700 | `(r, 9, 0, 0)` | reader asked for 16 bits; returns 700 |
| V4 | 1229 | context wide; reader yields 65535 | call | 65535; no failure flags |
| V5 | 1229 | context wide; reader yields 40000 | call | 65535; both failure flags set |
| V6 | 1229 | context narrow; reader overflow set; yields 3 | call | 65535; both failure flags set |
| V7 | 1355 | `group` null | call | fatal "a secondary-border argument is null", detail 0 |
| V8 | 1355 | span 0 | call | fatal "a secondary-border dimension is invalid" |
| V9 | 1355 | mode 0; grid 4×4; span 1; preset 4×4 | call | `cols = 1`, `rows = 1`; one candidate (0,0); returns per stubs |
| V10 | 1355 | mode 0; grid 3×3; span 1; preset 4×4 | call | `cols = 0`; returns false; no stub calls |
| V11 | 1355 | mode 0; grid 6×5; span 1; preset 4×4; seed {1, 0}; `can_place` always false | call | 6 cells (`cols 3`, `rows 2`) visited once each; returns false |
| V12 | 1355 | as V11; `can_place` true; `variant_count 0`; `remaining` 1 after first place | call | one `place(…, variant 5)`; returns true |
| V13 | 1355 | as V12; `variant_count 3`; seed giving `Step mod 3 = 1` at that point | call | `place(…, variant 10)` |
| V14 | 1355 | `mode = outdoor_ctx_mode_adjusted`; layout flags 0; `drlg_type` in `[border_skip_drlg_min, border_skip_drlg_max]`; grid gives `cols 5`, `r1 4` | call | cell (2,2) never offered to `can_place` |
| V15 | 1355 | as V14, `layout_flags & border_layout_adjust_mask != 0` | call | `adjust −1`; `cols 3` |
