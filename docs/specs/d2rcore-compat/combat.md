# D2RCore compatibility spec, group 07: Skills, missiles and combat

Scope: 28 exports. Implementation target: `compat/d2rcore/combat/` inside `OpenLoaderCompatCore.dll`.

## 0. How to read this spec

- **Platform and calling convention.** x64 Windows only; every export uses the Microsoft x64 calling convention. The game image calls these exports through its import table, so each export keeps the exact argument list given here, including arguments it only forwards.
- **Forwarding.** Most exports replace a game function and call the original (`game.fn.orig_<export>`). "Forward" means: call the original with exactly the export's own arguments, unchanged and in order, and return its result unchanged unless stated otherwise.
- **Game-side names.** Game dependencies are named only through the binding registry: `game.fn.*` (a game function), `game.var.*` (a game global), `game.field.*` (a field of a game object, written `game.field.<object>.<field>`), `game.const.*` (a game-defined constant or flag). The host fills every binding from its own manifest. §5 lists them. A flag field is tested with its flag constant, e.g. "`game.field.monster_data.type_flags` has `game.const.monster_flag_champion`".
- **Core interfaces.** `core.*` names are interfaces of the compat core that other parts of it provide (§0.2). Tests replace them with the stand-ins described there.
- **Exceptions.** No C++ exception escapes an export; an export that catches one returns its failure value (0, null, false) or does nothing.
- **Bank.** Every data-table lookup takes the game-version selector of the unit (`game.field.unit.game_version`) or game (`game.field.game.game_version`), written `bank`.

### 0.1 Shared rules

**Rule switches.** Two D2RLoader settings in the mod configuration table `[d2rcore.game_rules]`:

| Key | Values | Flag used below |
|---|---|---|
| `aura_enchanted_selection` | `"3.1"`, `"3.2"` | `AuraRules32` = value is `"3.2"` |
| `bind_demon_curse_selection` | `"3.1"`, `"3.2"` | `BindRules32` = value is `"3.2"` |

They are read through `core.settings.aura_rules_32()` and `core.settings.bind_rules_32()`.

**Seed arithmetic.** `hash(x) = (x * game.const.seed_multiplier + game.const.seed_increment) mod 2^32`. A *seed state* `s` is a non-negative integer below 2^64; one *step* is `s' = (s mod 2^32) * game.const.seed_multiplier + floor(s / 2^32)` and the *draw* is `s' mod 2^32`. Unit random draws are made in our own code (`unit_inline::rng_next`, see Inline unit helpers): one step on the 64-bit seed at `game.field.unit.seed`, written back, and the draw returned. There is no game function for it.

**Level clamp.** `clampLevel(x, max)`: `x < 1` gives 1; then `x > max` gives `max`.

**Unit predicates.** "is a monster" means `game.field.unit.kind == game.const.unit_kind_monster`; likewise player, missile and item. "with data" means `game.field.unit.data` is non-null.

### 0.2 Core interfaces (stubbable)

| Interface | Contract | Test stand-in |
|---|---|---|
| `core.settings.aura_rules_32()`, `core.settings.bind_rules_32()` | current rule switches | fixed booleans |
| `core.monpet.table(bank)` | the loaded MonPet table for a bank, or null: `row_count`, `row(i)`, `code_length` | in-memory rows |
| `core.monpet.evaluate(bank, offset, resolvers)` | evaluates the MonPet calc expression that starts at code offset `offset`; returns a value or "failed". Fails when `offset >= code_length`. Calls `resolvers.param(id)` and `resolvers.func(id, args)`, each returning a value or "unhandled"; an unhandled term fails the evaluation. | a scripted evaluator: each offset maps to one expression of the forms `const v`, `param p`, `func f(a…)`, `add e1 e2`; anything else fails |
| `core.encounters.applied_policy(game, monster)` | the PluginSDK `ModifierPolicy` the Encounter service recorded for a monster that received encounter tier modifiers, or none | table keyed by unit id |
| `core.encounters.consume_pending_herald(game, missile)` | see `HitSpawnHerald` | scripted result |
| `stash.note_tab_body(unitId)`, `stash.detach_entity(handle)` | the stash group's shared-stash tab state (`stash-tabs.md` §2): remember a tab body; mark an instance handle as detached (null is ignored). Direct calls into the stash group, not bindings | the stash group's own state, read back with `is_tab_body` and `is_detached` |
| `core.debug.mod_disabled_debug()` | true while the active mod contains `data/global/.DISABLE_DEBUG` | fixed boolean |
| `core.log.info(text)` | one `INFO` line in the core log | captured lines |
| `core.strings.lookup(key)` | localized text for `key` in the game's `d2r` string namespace; missing keys give the game's missing-string text or an empty string | map |

**Missing core table.** The host passes these as one table, `core.combat`. When the table is missing, registration logs one ERROR; a missing entry is not logged. Where the table or an entry is missing, each call takes the vanilla answer:
- the rule switches and `mod_disabled_debug` are false;
- there is no pending herald, no applied policy and no string;
- `log.info` writes nothing;
- the MonPet table and evaluation are absent (§1.1).

No export calls through a missing entry.

**MonPet row (neutral fields).** `formula_slot[0..4]` (code offsets, `-1` = none; slot 1 is also the bind-validation formula), `bound_stat[0..4]` (stat ids), `bound_stat_formula[0..4]` (code offsets), `bindable` (`-1` = not bindable).

## 1. Shared definitions

### 1.1 `MonPetRowOf(bank, unit)`

No row when: `unit` is null, not a monster, or without data. If the monster data's type flags have `game.const.monster_flag_superunique`, the link is `game.field.superunique_record.monpet_link` of SuperUnique row `game.field.monster_data.superunique_id` (no row if that table is missing or the id is out of range). Otherwise it is `game.field.monstats_record.monpet_link` of MonStats row `game.field.unit.class_id` (no row if the table is missing or the id is negative or out of range). `game.const.monpet_link_none` means no row. Otherwise the row is `core.monpet.table(bank).row(link)` when the table exists and `link < row_count`.

### 1.2 `EvalMonPet(bank, subject, other, offset)`

Returns an integer; 0 on any failure.

1. Fail if `core.monpet.table(bank)` is null, has no rows, or `offset >= code_length`.
2. Build a calc context: the game calc-function context with `game.field.calc_context.header` = `game.var.calc_context_header`, `game.field.calc_context.subject` = `subject`, `game.field.calc_context.other` = `other`, and `game.field.calc_context.level` = the subject's level stat (`game.fn.get_unit_stat(subject, game.const.stat_level, 0)`, 0 without a subject). Start a visited-offset list holding `offset`.
3. Return `core.monpet.evaluate(bank, offset, resolvers)`, or 0 if it failed.

**Parameter resolver** (handled for ids 0–8 only):

| Id | Value |
|---|---|
| 0 | life percent: `l = life >> 8`, `m = max_life >> 8` (stats `game.const.stat_life`, `game.const.stat_max_life`); `l * 100 / m`; 0 if `m == 0` or no subject |
| 1 | tier index; 0 unless the subject is a monster with data. If the monster data has `game.field.monster_data.fixed_tier_set`: `game.field.monster_data.fixed_tier + 1` when `fixed_tier <= 2`, else 0. Otherwise the first `k` in 0, 1, 2 for which `game.fn.monster_matches_tier(bank, game.const.tier_query_kind, subject, 0, k)` is true gives `k + 1`; none gives 0 |
| 2 | the subject's level stat; 0 without subject |
| 3 | monster rank; 0 unless monster with data; the first flag present wins: champion → 2, superunique → 3, minion → 4, `game.const.monster_flag_rank_a` → 5, `game.const.monster_flag_rank_b` → 6, unique → 1; none → 0 |
| 4–8 | nested formula `formula_slot[id - 4]` of the subject's MonPet row. 0 if there is no row, the offset is not below `code_length`, the offset is already in the visited list, or the list already holds 32 offsets. Otherwise add the offset, evaluate it with the same context and resolvers, remove it, and use the value (0 if evaluation failed) |

**Function resolver** (ids above 8 unhandled):

- id 8 called with two arguments whose first is 8 ("has monster modifier"): the tested unit is the subject, or the other unit when the subject is a missile or an item. Value 1 if the tested unit is a monster with data, the second argument is in 1…255, and that value is among `game.field.monster_data.modifier_ids`; else 0.
- any other id: the game calc-function table `game.var.calc_function_table` gives, per id, a function and its arity. Unhandled if the table or function is missing, or if the arity is not "any" and differs from the argument count. Otherwise call the function with `(bank, first three arguments, missing ones 0, calc context)` and use its result.

### 1.3 Stat-list helpers used below

- *find by state*: `game.fn.statlist_find_by_state(unit, state)`.
- *new timed list*: `game.fn.statlist_create(game.const.statlist_kind_timed, expiry, owner kind, owner id)`, then `game.fn.statlist_attach(unit, list, game.const.statlist_attach_mode)`.
- *aura list*: `game.fn.statlist_find_by_flag(unit, game.const.statlist_flag_aura)`; if none, `game.fn.statlist_create(game.const.statlist_kind_plain, 0, owner kind, owner id)` attached as above; if one exists, `game.fn.statlist_refresh(bank, list)`. Then `game.fn.statlist_set_stat(bank, list, game.const.stat_aura, level, skill)` (value `level`, layer `skill`).
- stat reads and writes on a list: `game.fn.statlist_get_stat(bank, list, stat, 0)`, `game.fn.statlist_set_stat(bank, list, stat, value, 0)`.

## 2. Export table

| Ordinal | Name | Signature |
|---|---|---|
| 1027 | `CreateMirroredUnitInstance` | `void* (void* a1, MirrorResult* out, void* a3, void* a4, uint32 a5, Unit* source)` |
| 1069 | `SendDebugMissileUpdateToObservers` | `int64 (int64 a1, int64 a2, int64 a3, int64 a4)` |
| 1074 | `EvaluateMonPetCalc` | `int32 (uint8 bank, Unit* subject, Unit* other, uint32 offset)` |
| 1076 | `ValidateBindDemonTarget` | `bool (uint8 bank, Unit* caster, Unit* target, SkillRecord* skill, uint8 requireCheck)` |
| 1077 | `ServerSkillStartBindDemon` | `int64 (Game* game, Unit* caster, int32 skillId, int32 skillLevel)` |
| 1078 | `ApplyBindDemonBoundStats` | `void (Unit* owner, Unit* monster)` |
| 1079 | `ClientSkillStartBindDemon` | `int64 (Unit* caster, int32 skillId, int32 arg3)` |
| 1083 | `FinalizeMissileLinkSpawn` | `uint64 (LinkSpawnContext* ctx, Unit** spawned, int64 a3, int64 a4)` |
| 1084 | `HitSpawnHerald` | `int64 (Game* game, Unit* missile)` |
| 1085 | `ClientDoHerald` | `int64 (Unit* missile, float arg2)` |
| 1086 | `DamageSoaringStrike` | `int64 (Game* game, Unit* missile, Unit* target, DamageInfo* damage)` |
| 1087 | `GetMonPetRecordForUnit` | `MonPetRow* (Unit* unit)` |
| 1088 | `GetMonPetRecordForClass` | `MonPetRow* (uint8 bank, int16 classId)` |
| 1089 | `GetMonPetRecordForSuperUnique` | `MonPetRow* (uint8 bank, uint32 superUniqueId)` |
| 1090 | `ValidateBindDemonTargetRuntime` | `bool (Unit* caster, Unit* target, SkillRecord* skill)` |
| 1091 | `ApplyAuraEnchanted` | `void (Unit* monster, uint32 modifierId, int32 apply)` |
| 1092 | `PrepareBindDemonRules` | `void (Unit* unit, uint16_t value)` |
| 1093 | `ReconstructCreatedMissile` | `Unit* (void* a1, void* a2, void* a3, MissileCreateParams* params, uint32 a5)` |
| 1095 | `ServerSkillDoHexBane` | `int64 (Game* game, Unit* caster, int32 skillId, int32 skillLevel)` |
| 1096 | `ProcessMonsterSpecialEndDeath` | `void (Game* game, Unit* monster)` |
| 1127 | `ResolveMiasmaChainCollisionTarget` | `int64 (CollisionContext* ctx, Unit* missile)` |
| 1128 | `ApplyResistanceComponentWithPrimeEvilThreat` | `int32 (DamageContext* dc, ResistComponent* comp, int32 flag)` |
| 1129 | `ScoreBaalTargetWithPrimeEvilThreat` | `int64 (Unit* boss, Unit* target, int64 a3, int64 a4)` |
| 1130 | `ScoreAiThink4TargetWithPrimeEvilThreat` | `int64 (Game* game, Unit* boss, Unit* target, void* targetInfo)` |
| 1131 | `ServerSkillDoSigilDeath` | `int64 (Game* game, Unit* caster, int32 skillId, int32 skillLevel)` |
| 1132 | `ProgressClientLeapWithLandingRecovery` | `int32 (Unit* unit, LeapProgress* leap, int32 arg3)` |
| 1133 | `FormatItemDamageWithChronicleRanges` | `size_t (uint8 bank, Unit* item, char* text, int64 a4)` |
| 1153 | `RemoveRemHitStates` | `void (Unit* unit)` |

`Unit`, `Game`, `SkillRecord`, `MonPetRow`, `MirrorResult`, `LinkSpawnContext`, `CollisionContext`, `DamageContext`, `ResistComponent`, `DamageInfo`, `MissileCreateParams` and `LeapProgress` are opaque; their members are reached only through `game.field.*` bindings (or `core.monpet` for `MonPetRow`).

## 3. Export behaviour

### 1074 `EvaluateMonPetCalc`

Returns `EvalMonPet(bank, subject, other, offset)` (§1.2). Errors: table missing, empty, or `offset >= code_length` → 0. A null subject is allowed.

### 1087 `GetMonPetRecordForUnit`

Returns `MonPetRowOf(unit's bank, unit)` or null.

### 1088 `GetMonPetRecordForClass`

The MonStats branch of §1.1 for `classId`: null when `classId < 0`, the table is missing, `classId` is out of range, the link is none, or the link is out of range.

### 1089 `GetMonPetRecordForSuperUnique`

The SuperUnique branch of §1.1 for `superUniqueId`: null when the id is negative as a signed value, the table is missing, the id is out of range, the link is none, or the link is out of range.

### 1076 `ValidateBindDemonTarget`

True only when, in order:

1. `caster`, `target`, `skill` are non-null and `game.fn.get_data_tables(bank)` is non-null.
2. `game.field.skill_record.state_id` is a valid state id (0 ≤ id < `game.field.data_tables.state_count`).
3. `target` is a monster; `game.fn.unit_is_dying(target)` is 0; `game.fn.monster_has_type_flags(target, game.const.monster_flags_unbindable)` is false.
4. `MonPetRowOf(bank, target)` exists and its `bindable != -1`.
5. `game.fn.monster_is_bind_immune(target)` is 0.
6. `r = game.fn.unit_can_be_targeted(target, 1, 0, 0, 0)`. If `requireCheck == 0`, return `r != 0`. If `r == 0`, return false.
7. If the row's `formula_slot[1] != -1`, return `EvalMonPet(bank, target, caster, formula_slot[1]) != 0`; else true.

No side effects.

### 1090 `ValidateBindDemonTargetRuntime`

Null caster → false. Else `ValidateBindDemonTarget(caster's bank, caster, target, skill, 0)`.

### 1092 `PrepareBindDemonRules`

Null `unit` → return without calling the original. Else forward `(unit, value)` (the original stores `value` in the monster data); then, if `unit` is a monster with data and `AuraRules32 or BindRules32`, add `game.const.monster_flag_bind_rules` to its monster-data type flags.

### 1079 `ClientSkillStartBindDemon`

1. Null caster → 0.
2. `skill = game.fn.get_skill_record(caster's bank, skillId)`; null → 0.
3. `target = game.fn.client_skill_target(caster)`. If non-null and `ValidateBindDemonTarget(caster's bank, caster, target, skill, 1)` holds, forward `(caster, skillId, arg3)` and return the result.
4. Otherwise, if the caster is not a monster, `game.fn.client_skill_fail(caster, game.const.skill_fail_reason_bind)`. Return 0.

### 1077 `ServerSkillStartBindDemon`

Never calls the original. Returns 1 when a bind starts or is refreshed, else 0.

1. Null game or caster, or caster not a player → 0.
2. `skill = game.fn.get_skill_record(game's bank, skillId)`, `target = game.fn.server_skill_target(game, caster)`; both non-null and `ValidateBindDemonTarget(game's bank, caster, target, skill, 1)` true; else 0.
3. `list = find by state(caster, game.const.state_bind_demon)`.

**Starting a bind** (no list). Effects, all observable after the call:
- a new timed stat list on the caster that expires 20 frames after `game.field.game.frame`, carrying the bind-demon state, with stats `game.const.stat_bound_skill` = `skillId`, `game.const.stat_bind_refreshes` = 1 and `game.const.stat_bound_target` = the target's `game.field.unit.id`, and with the expiry callback `BindExpired`;
- an expiry event `game.fn.schedule_unit_event(game, caster, game.const.event_statlist_expire, expiry, 0, 0, 0)`;
- the caster in state `game.const.state_bind_demon` (`game.fn.set_unit_state(caster, state, 1)`);
- a tether missile when the skill has a server missile (below), recorded on the list.
If the list cannot be created, return 0 with no effects.

**Refreshing** (list exists and its bound-target stat equals the target id): the list's expiry becomes 7 frames after the current frame (`game.fn.statlist_set_expiry`) and a matching expiry event is scheduled; `game.fn.unit_set_action_flag(caster, game.const.action_flag_channel)` and `game.fn.unit_update_flags(game, caster, game.const.unit_flag_channel_refresh, 0)` are applied; the refresh stat increases by 1; the recorded tether is extended (below).

**Other target** (list exists, different id): `game.fn.set_unit_state(caster, game.const.state_bind_demon, 0)`; return 0.

**Tether.** If `game.field.skill_record.server_missile < 0`, there is none. Otherwise `game.fn.create_server_missile(game, …)` with owner = caster, target = target, missile class = `server_missile`, position = target position (`game.fn.unit_position_xy`, one pointer to a pair of 32-bit integers), skill id and level, and create flags `game.const.missile_create_default`. When created, the list records the tether kind and id (stats `game.const.stat_tether_kind`, `game.const.stat_tether_id`), and the missile data gets `game.const.missile_flag_has_link` with link kind/id fields (`game.field.missile_data.link_kind`, `.link_id`) set to the target's.

**Extending the tether.** The tether is found when the list's tether kind is missile and its tether id is neither 0 nor the all-ones value (`game.fn.find_unit(game, kind, id)`). With missile data: `t = ceil(life_value / 40)` where `life_value = game.field.missile_data.life_value`; if `t < game.field.missile_data.life_total - t + 7`, set `life_value = (t + 7) * 40`.

**`BindExpired(unit, state, list)`** (expiry callback): clear `state` on `unit`; if the unit's game and the list exist and the list names a missile tether (as above) that is found with data, set its `life_value` to 40.

### 1078 `ApplyBindDemonBoundStats`

1. Null owner or monster → return.
2. If the monster is a monster with data and `AuraRules32 or BindRules32`, add `game.const.monster_flag_bind_rules`.
3. Forward.
4. **Bound stats.** When the monster has a MonPet row, its stat list exists (`game.fn.unit_statlist(monster)` non-null), its game (`game.fn.unit_game`) and the data tables exist: for each `k` in 0…4 whose `bound_stat[k]` is below the 64-bit count `game.field.data_tables.itemstatcost_count` (its row is the entry of the array behind `game.field.data_tables.itemstatcost_rows`, `game.const.itemstatcost_row_size` bytes apart), the monster's base stat `bound_stat[k]` becomes `EvalMonPet(bank, monster, owner, bound_stat_formula[k])`, shifted left by 8 when the stat is in one of the two fixed-point ranges (`game.const.stats_fixed_point_low_first` for `_low_count` ids, and `_high_first` for `_high_count` ids); the change is written with `game.fn.set_unit_base_stat(monster, stat, value, 0)` and announced with `game.fn.broadcast_stat_change(game, monster, stat, game.const.stat_change_kind, game.fn.stat_update_token(monster), row, game.const.stat_change_mode)` where `row` is the stat's ItemStatCost row.
5. If `AuraRules32`, the monster is a monster with data, and `game.const.monumod_aura_enchanted` is among its modifier ids, call `ApplyAuraEnchanted(monster, game.const.monumod_aura_enchanted, 1)`.

### 1095 `ServerSkillDoHexBane`

Forward and keep `r`. If game and caster are non-null, `r > 0` and `game.fn.get_skill_record(game's bank, skillId)` is non-null, `game.fn.set_unit_state_synced(caster, skill state_id, 1)`. Return `r`.

### 1131 `ServerSkillDoSigilDeath`

1. Null game or caster → 0.
2. `(x, y) = game.fn.server_skill_target_point(game, caster)`.
3. If `x != 0` and `y != 0`: `(cx, cy) = game.fn.unit_position_xy(caster, &xy)`, `dx = |x − cx|`, `dy = |y − cy|`, `d = max(dx, dy) + floor(min(dx, dy) / 2)`. If `d <= 100`, forward and return.
4. Otherwise add `game.const.unit_flag_skill_aborted` to `game.field.unit.flags` and return 0.

### 1153 `RemoveRemHitStates`

1. Null unit → return. Do nothing unless the data tables of `game.fn.unit_data_context(unit)` exist, the unit has a state set (`game.field.unit.state_set`), the table state count (a 64-bit value) is at most `game.const.max_state_count`, and the table's remove-on-hit bitset (`game.field.data_tables.remhit_states`) exists.
2. Take the state ids whose bit is set both in the unit's state bitset (`game.field.state_set.bits`) and in the remove-on-hit bitset, over `(count + 31) / 32` 32-bit words (`unit_inline::remhit_states_set_on`, see Inline unit helpers). For every such id, in ascending order: if a stat list carries that state (find by state), detach it (`game.fn.statlist_detach(unit, list)`) and free it (`game.fn.statlist_free(context, list)`); then clear the state (`game.fn.set_unit_state(unit, state, 0)`).

The ids are collected before the first removal, so a state cleared as a side effect of an earlier removal is still visited.

### 1132 `ProgressClientLeapWithLandingRecovery`

The original takes the same three arguments.

1. `leap` null: forward and return.
2. If `unit` is non-null and `game.field.leap.landed` and `game.field.leap.recovery_armed` are both set: `game.fn.client_complete_landing(unit, 1)`, then clear `recovery_armed`.
3. `r` = forward. Set `recovery_armed` to `r == 0`. Returns `r`, which the game tests; with `leap` null the forwarded result is returned as is, and 0 when the original is unbound.

### 1086 `DamageSoaringStrike`

Never calls the original. Returns 0 if a precondition fails, else 1.

1. Preconditions: game, missile and damage non-null; missile is a missile with class id ≥ 0; `rec = game.fn.get_missile_record(game's bank, class id)` non-null.
2. `owner` = `game.fn.find_unit(game, game.field.unit.owner_kind, game.field.unit.owner_id)` when the second flags dword (`game.field.unit.flags2`) has `game.const.unit_flag_has_owner`, else null.
3. Add `game.field.missile_record.damage_flags` to `game.field.damage_info.flags` and `game.field.missile_record.damage_flags2` to `game.field.damage_info.flags2`.
4. No missile data → return 1. Otherwise:
   - first hit: if the missile-data flags lack `game.const.missile_flag_first_hit_done`: when there is an owner, `game.fn.run_skill_hit_event(game, game.const.skill_event_hit, owner, target, damage)`; then add the flag.
   - owner follow-up: if `game.field.missile_record.owner_follow_up != 0`, the missile-data flags lack `game.const.missile_flag_follow_up_done`, the owner is a player, and `game.field.missile_data.state_flags` lack `game.const.missile_state_follow_up_blocked`: `x = game.fn.owner_follow_up(owner)`; if non-null, `game.fn.apply_owner_follow_up(game, owner, x)` and add the done flag.
   - bonus roll: only when `game.field.missile_data.flags2` has `game.const.missile_flag_bonus_enabled` and `game.field.missile_record.bonus_calc != 0`: `c = game.fn.eval_missile_calc(game's bank, missile, owner, bonus_calc, class id, game.field.missile_data.level)`; if `c >= 1`, `r = game.fn.unit_rng_next(missile) mod 100`; if `r < c`, add `game.const.damage_flag_bonus_hit` to `flags2`.

### 1093 `ReconstructCreatedMissile`

`m` = forward (all five arguments). If `params` and `m` are non-null and `m` is a missile with data, copy `game.field.missile_create_params.carried_a/carried_b` into `game.field.missile_data.carried_a/carried_b`. Return `m`.

### 1083 `FinalizeMissileLinkSpawn`

1. `r` = forward (four arguments); `r` is returned unless step 4 replaces it.
2. Continue only if `ctx`, `spawned` and `*spawned` are non-null, `game.field.link_spawn.missile` and `game.field.link_spawn.owner` are non-null, and `game = game.fn.unit_game(owner)` is non-null.
3. `rec = game.fn.get_missile_record(game's bank, missile class)`; continue only if non-null and `game.field.missile_record.link_calc != 0`.
4. `v = game.fn.eval_missile_calc(game's bank, missile, owner, link_calc, class, game.fn.missile_level(missile))`. If `v > 0`, return `game.fn.attach_missile_link(owner, *spawned, v, game.const.missile_link_kind, f, f + game.fn.missile_lifetime(*spawned), game.var.missile_link_callback, closure)` as 0 or 1, where `f = game.field.game.frame` and `closure` pairs `game.var.missile_link_closure_fn` with the game.

### 1084 `HitSpawnHerald`

Always returns 1. Never calls the original.

1. If `core.encounters.consume_pending_herald(game, missile)` is true, return.
2. Require game; missile is a missile with a path (`game.field.unit.path`) and class id ≥ 0; `rec = game.fn.get_missile_record(game's bank, class)` with `game.field.missile_record.herald_calc != 0`.
3. `owner = game.fn.missile_owner(game, missile)`; `v = game.fn.eval_missile_calc(game's bank, missile, owner, herald_calc, class, game.fn.missile_level(missile))`. Continue only for `1 <= v <= 32767`.
4. `room = game.fn.unit_room(missile)`; null → return. During one call to `game.fn.spawn_herald_at(game, game.fn.path_x(path), game.fn.path_y(path), v, room)`, `game.field.game.herald_tier` holds `game.field.missile_record.herald_tier_override` when that is above 0; the previous tier is restored afterwards.

**`consume_pending_herald` contract.** Returns false unless the Encounter service holds a pending test spawn for this missile (matched by the missile's level and unit id). When one exists it: stops the missile path (`game.fn.path_set_flags(path, 0)`); if the pending monster index is below 32768, spawns the Herald at the missile position with the pending tier in `game.field.game.herald_tier` for the duration of the spawn; on success counts it, reports "spawned" to the test-spawn requester and drops the pending entry; on failure, or for an index of 32768 or more, reports "failed" and keeps a placeholder that no longer matches any missile; returns true.

### 1085 `ClientDoHerald`

1. Null → 0.
2. Not a missile, no data, no path, or class id < 0 → forward and return.
3. `rec = game.fn.get_missile_record(unit's bank, class)`; null → 0, without forwarding.
4. `frame = game.fn.missile_frame(missile)`; when `frame == 0`, `game.fn.path_set_flags(path, game.const.path_flag_client_herald)`. `ctx = game.fn.client_missile_context(missile)`; `(x, y)` = path position.
5. **Burst**: if `game.field.missile_record.burst_missile >= 0` and `frame == game.field.missile_record.burst_frame`: create one client missile (`game.fn.create_client_missile`) of class `burst_missile` at `(x, y)` with context `ctx`, the missile data's skill id and level, owner key `game.field.unit.client_owner_key`, and create flags `game.const.missile_create_default`. Forward and return.
6. **Trail**: if `game.field.missile_record.trail_missile < 0` or `ShouldSpawnTrail(frame)` is false, forward and return.
7. Up to 3 attempts: `nx = x + 3 − (game.fn.unit_rng_next(missile) mod 6)`, then `ny = y + 3 − (game.fn.unit_rng_next(missile) mod 6)`; stop at the first attempt where `room = game.fn.unit_room(missile)` is non-null and `game.fn.room_check_collision(room, nx, ny, game.const.collision_mask_trail) == 0`. The last `(nx, ny)` is used even when every attempt collides.
8. Create a client missile of class `trail_missile` at `(nx, ny)` as in step 5 but with flags `game.const.missile_create_trail`; if created, `game.fn.client_missile_init(m)`. Forward and return.

`ShouldSpawnTrail(frame)`: `n = game.fn.eval_missile_calc(unit's bank, missile, ctx, game.field.missile_record.trail_calc, class, level)`. If `n >= 1`: true when `frame mod n == 0`. Otherwise `count = game.field.missile_record.trail_count × game.field.missile_data.trail_multiplier`, `total = game.field.missile_data.life_total`; if `0 < count < 2^31`, `frame > 0`, `total > 0` and `frame < total`: `step = total / (count + 1)` (floating point), `k = round(frame / step)`; when `1 <= k <= count` the result is `frame == round(step × k)`; otherwise false.

### 1091 `ApplyAuraEnchanted`

1. Null monster: if `AuraRules32` return; else forward and return.
2. **Encounter path.** If the unit is a monster with data, `apply != 0`, and `p = core.encounters.applied_policy(game.fn.unit_game(monster), monster)` exists:
   - unit game null → return. `L = game.fn.get_unit_stat_signed(monster, game.const.stat_level, 0)`, `Lc = max(L, 1)`.
   - `mask = p.allowedAuraMask`, without bit 6 when `L < 20`; `maxLevel = p.maxAuraLevel`, or 99 when 0.
   - `s = (game.field.game.init_seed XOR game.field.unit.id) × seed_multiplier + seed_increment`, as a seed state. `count = p.minAuras + ((s mod 2^32) mod (p.maxAuras − p.minAuras + 1))` (no addition when the divisor is 0), then `count = min(count, popcount(mask))`.
   - Each pick: step `s`; `i = draw mod popcount(mask)`; `b` = the `i`-th set bit of `mask` counted from bit 0; `skill = AuraSkillIds[b]`, `level = clampLevel(Lc / Divisor[b], maxLevel)`; clear bit `b`. Pick 0 is the primary aura, pick 1 the secondary.
   - Primary: `game.fn.add_unit_skill(monster, skill, level, 1)` and `game.fn.set_active_skill(monster, 0, skill, -1)`. Secondary: aura list (§1.3) with `skill`, `level`.
   - Log `Encounter auras: unit <id>, class <class>, primary <skill> level <level>, secondary <skill> level <level>.` through `core.log.info`; a missing pick prints skill `-1` and level `0`. Return; the native path does not run.
3. Otherwise, if not `AuraRules32`: forward and return.
4. **3.2 native path** (monster with data and `apply != 0`, else return):
   - class id equal to `SpecialClass`: add `SpecialSkill` at `SpecialLevel` and make it active; return.
   - `L`, `Lc` as above; `h = game.fn.monster_aura_seed(monster)`; `base = game.fn.monster_base_id(monster)`.
   - entry: `base == FanaticBase` gives E5; otherwise `E = PrimaryTable[hash(h) mod (L >= 20 ? 7 : 6)]`.
   - when the monster has `game.const.monster_flag_bind_rules` and `E` has an alternate, use the alternate skill and divisor. `level = clampLevel(Lc / div, 99)`. Add the skill and make it active.
   - if the monster has `game.const.monster_flag_rank_a`: `S = SecondaryTable[hash(h) mod 3]`, `level = clampLevel(Lc / S.div, 99)`, aura list (§1.3) with `S.skill`, `level`.

**D2RLoader rule data.** `AuraSkillIds` = PluginSDK `encounters.h` `AuraSkillIds` (98, 368, 108, 365, 123, 122, 369, 113, 115, 428). `Divisor` = 6, 6, 5, 7, 8, 8, 8, 6, 6, 10. `SpecialClass` 704, `SpecialSkill` 123, `SpecialLevel` 20, `FanaticBase` 37.

| Primary entry | skill / divisor | alternate skill / divisor |
|---|---|---|
| E0 | 98 / 6 | 113 / 6 |
| E1 | 368 / 6 | 115 / 6 |
| E2 | 108 / 5 | 103 / 10 |
| E3 | 365 / 7 | none |
| E4 | 123 / 8 | 122 / 8 |
| E5 | 122 / 8 | none |
| E6 | 369 / 8 | 115 / 6 |

`SecondaryTable`: S0 113 / 6, S1 115 / 6, S2 428 / 10.

### 1096 `ProcessMonsterSpecialEndDeath`

1. `kind3` is true when game and monster are non-null, the class id is ≥ 0, and the MonStats row (`game.fn.get_monstats_record(game's bank, class)`) has `game.field.monstats_record.special_end_death == game.const.special_end_death_kind3`.
2. Forward `(game, monster)`.
3. If `kind3`: `game.fn.end_death_room_cleanup(game.fn.unit_room(monster), monster kind, monster id)`, then `game.fn.end_death_unit_cleanup(game, monster)`.

### 1127 `ResolveMiasmaChainCollisionTarget`

Never calls the original. Null ctx, null missile, or null `game.field.collision_ctx.game` → 0. `key = game.field.missile_data.chain_key` for a missile with data, else 0. `t = game.fn.find_collision_target(game, missile, key, missile, 0)`. If `t`: `game.fn.missile_set_target(missile, t)`, `game.fn.missile_mark_hit(missile, t)`, return 1. Else 0.

### 1128 `ApplyResistanceComponentWithPrimeEvilThreat`

Forward first, passing all three arguments unchanged (the original reads `flag`, a 32-bit int); its int32 result `r` is always returned. The game ignores the result.

Threat is recorded only when: `dc`, `comp` and `game.field.resist_component.value` are non-null; `game.field.damage_ctx.game` and `game.field.damage_ctx.defender` are non-null; the defender is a monster with class id ≥ 0 whose MonStats row has `game.const.monstats_flag_prime_evil`; and the attacker (`game.field.damage_ctx.attacker`) is a player, or is a missile with an owner that is found and is a player. That player is the *holder*; the defender is the *boss*.

Effects, with `dmg` = the component value and the threat window ending 250 frames after the current frame:
- The holder carries exactly one threat list per boss: a timed stat list in state `game.const.state_prime_evil_threat` whose source fields (`game.field.statlist.source_id`, `.source_class`) equal the boss's id and class id. It is found by walking the holder's stat lists (`unit_inline::statlist_find_by_state_and_source`, see Inline unit helpers) for the state and the source id and class, so two Prime Evil bosses on one player keep separate lists. A new one starts with `game.const.stat_threat` = 1 and a no-op expiry callback; for an existing one, the first pending event on the holder (walk `game.field.unit.events`, then `game.field.event.next`) whose `game.field.event.kind` is `game.const.event_statlist_expire`, `game.field.event.state` is the threat state, and `game.field.event.source_id` / `.source_class` equal the boss's id and class id is cancelled (`game.fn.cancel_event(game, event)`), and the list's expiry moves to the new window end.
- An expiry event is scheduled: `game.fn.schedule_unit_event(game, holder, game.const.event_statlist_expire, end, state, boss id, boss class)`.
- The threat stat becomes `min(threat + trunc(dmg / 256), 2147483647)`, truncating toward zero.

### 1129 `ScoreBaalTargetWithPrimeEvilThreat`

`r` = forward (four arguments). Return `r + ThreatBonus(game.fn.unit_game(boss), boss, target)` when `boss` is non-null, else `r`.

### 1130 `ScoreAiThink4TargetWithPrimeEvilThreat`

`r` = forward of all four arguments; the fourth is a pointer the original reads and the bonus does not use. Return `r + ThreatBonus(game, boss, target)`.

`ThreatBonus(game, boss, target)` is 0 unless: boss and target are non-null; target is a player without `game.const.unit_flag_threat_excluded`; the target's mode (`game.field.unit.mode`) is neither `game.const.player_mode_death` nor `game.const.player_mode_dead`; the target holds a threat list for this boss (`unit_inline::statlist_find_by_state_and_source(target, game.const.state_prime_evil_threat, boss id, boss class id)`) with threat (`game.const.stat_threat`) ≠ 0; game is non-null; `game.field.game.difficulty` is below 3; the boss class id is ≥ 0 and its MonStats row exists. Then `range = game.field.monstats_record.threat_range` for that difficulty, `dist = game.fn.unit_distance_to(boss, target x, target y)`. If `range == 0`, `f = 100`; else `p = 0` when `dist > range`, otherwise `p = (range − max(dist, 0)) × 100 / range`, and `f = clamp(p × 100 / (295 − 2p), 0, 100)`. Result `f × threat / 100` (integer division throughout).

### 1133 `FormatItemDamageWithChronicleRanges`

`text` is the game's damage-text buffer of `game.const.damage_text_capacity` characters including the terminator.

1. `n` = forward; it fills `text`. `n` is returned unless step 4 rewrites the text.
2. The rest applies only to a Chronicle preview item: item and text non-null, item data present, the item flags have `game.const.item_flag_chronicle_preview` and lack `game.const.item_flag_chronicle_excluded`, the quality is set or unique, and `game.field.item_data.file_index >= 0`.
3. Build a second preview of the same item with `game.fn.chronicle_build_preview(&pv, quality, class id, file index, 1, game.field.item_data.item_level, 0)`; stop if it yields no item. If the preview item has data, give it `game.const.item_flag_range_variant`, refresh its stats (`game.fn.item_refresh_preview_stats(game.fn.context_derive(game.fn.context_current()))`), and format its damage the same way into a separate text `alt`.
4. **Result.** For each damage line, the one-hand (`ItemStats1l`), two-hand (`ItemStats1m`) and throw (`strItemStatThrowDamageRange`) labels in that order, each label being `core.strings.lookup(key)` cut before its first `%`: when both `text` and `alt` contain the line with exactly two numbers, each number of `text` that is smaller than the matching number of `alt` is replaced by `ChronicleModifierRange` formatted with the two numbers' original spellings (`text` first, `alt` second). Lines without two numbers, numbers that are already at least as large, and an empty format leave the text unchanged. The result replaces `text`, truncated to fit the buffer, and its length is returned.
5. The preview is released with `game.fn.chronicle_release_preview(&pv)` when that binding exists.

**Line and number rules.** A line starts after its label and ends at the next `core.strings.lookup("newline")` text, else the next line feed, else the end. A number is an optional `+` or `-` immediately followed by digits, or digits alone; digits immediately after a colour code (`ÿc` and its other encodings) are not numbers; a value outside the 32-bit signed range is ignored; `-` makes it negative.

### 1027 `CreateMirroredUnitInstance`

If `source` is non-null and in state `game.const.state_shared_stash` (`game.fn.unit_has_state`), it is a shared-stash tab body: `stash.note_tab_body(game.field.unit.id)`; `stash.detach_entity(game.field.unit.instance_key)`; set `*out` to the empty result (`game.fn.mirror_result_clear(out)`) and return `out`, or null when `out` is null. The original is not called. Otherwise forward all six arguments.

### 1069 `SendDebugMissileUpdateToObservers`

If `core.debug.mod_disabled_debug()` is false and the one-byte `game.var.debug_disabled` is 0, forward and return. Otherwise return 0 without calling the original.

### Inline unit helpers

The game does these steps inline, with no function to bind, so the group does them in `d2rcore_unit_inline.hpp` (`ol::cr::unit_inline`). Each helper reports failure when a binding it needs is absent, and the group's required list (`ol_cr_combat_required`) names all of them, so the host does not attach with one unbound.

| Helper | What it does |
|---|---|
| `position` | calls `game.fn.unit_position_xy(unit, int32_t xy[2])`: one pointer, one pair written |
| `rng_next` | `n = (seed mod 2^32) * game.const.seed_multiplier + (seed >> 32)` on the 64-bit seed at `game.field.unit.seed`; stores `n`, returns its low 32 bits |
| `mirror_result_clear` | zeroes the 16-byte mirror result (also used by group 13) |
| `flag2` | tests a flag constant against `game.field.unit.flags2`; the has-owner, dead and pending-removal flags all live there, not in `game.field.unit.flags` |
| `statlist_find_by_state_and_source`, `statlist_set_source` | walk `game.field.unit_statlist.first_list` through `game.field.statlist.next` comparing `.state`, `.source_id` and `.source_class`; the setter writes the source fields |
| `calc_entry` | the calc table lives inline at `game.var.calc_function_table`; entries are `{function, int64 argument count}` and ids above `game.const.calc_function_last_id` are refused; a negative count accepts any |
| `itemstatcost_row` | `stat` below the 64-bit count, then the row at `rows + stat * game.const.itemstatcost_row_size` |
| `stat_is_fixed_point` | the two id ranges bound as `game.const.stats_fixed_point_*` |
| `remhit_states_set_on` | the bitset intersection of 1153 |

## 4. Coverage

28 of 28: 1027, 1069, 1074, 1076, 1077, 1078, 1079, 1083, 1084, 1085, 1086, 1087, 1088, 1089, 1090, 1091, 1092, 1093, 1095, 1096, 1127, 1128, 1129, 1130, 1131, 1132, 1133, 1153. None of them touches files, the registry, the network, or any login, Battle.net, licence or DRM path.

## 5. Binding registry entries needed (neutral names)

| Name | Kind | Meaning |
|---|---|---|
| `game.fn.orig_<export>` | function | the original game function each forwarding export replaces |
| `game.field.unit.kind`, `.id`, `.class_id`, `.game_version`, `.data`, `.path`, `.flags`, `.mode`, `.owner_kind`, `.owner_id`, `.state_set`, `.events`, `.instance_key`, `.client_owner_key` | fields | unit identity, links and flags |
| `game.const.unit_kind_player`, `_monster`, `_missile`, `_item` | constants | unit kinds |
| `game.const.unit_flag_has_owner`, `unit_flag_skill_aborted`, `unit_flag_threat_excluded`, `unit_flag_channel_refresh`, `action_flag_channel` | constants | unit flags |
| `game.const.player_mode_death`, `player_mode_dead` | constants | player modes |
| `game.field.game.game_version`, `.frame`, `.init_seed`, `.herald_tier`, `.difficulty` | fields | game state |
| `game.fn.get_data_tables`, `game.field.data_tables.state_count`, `.remhit_states`, `game.const.max_state_count` | function, fields, constant | data tables |
| `game.fn.get_skill_record`, `game.field.skill_record.state_id`, `.server_missile` | function, fields | skills |
| `game.fn.get_missile_record`, `game.field.missile_record.damage_flags`, `.damage_flags2`, `.owner_follow_up`, `.bonus_calc`, `.link_calc`, `.herald_calc`, `.herald_tier_override`, `.burst_missile`, `.burst_frame`, `.trail_missile`, `.trail_calc`, `.trail_count` | function, fields | missiles |
| `game.field.missile_data.flags`, `.flags2`, `.state_flags`, `.level`, `.skill_id`, `.life_value`, `.life_total`, `.trail_multiplier`, `.link_kind`, `.link_id`, `.carried_a`, `.carried_b`, `.chain_key` | fields | missile data |
| `game.const.missile_flag_first_hit_done`, `_follow_up_done`, `_bonus_enabled`, `_has_link`, `missile_state_follow_up_blocked`, `damage_flag_bonus_hit`, `missile_create_default`, `missile_create_trail`, `missile_link_kind`, `path_flag_client_herald`, `collision_mask_trail`, `skill_event_hit`, `skill_fail_reason_bind` | constants | missile and skill flags |
| `game.fn.get_monstats_record`, `game.field.monstats_record.monpet_link`, `.special_end_death`, `.threat_range`, `game.const.monstats_flag_prime_evil`, `game.const.special_end_death_kind3` | function, fields, constants | MonStats |
| `game.field.superunique_record.monpet_link`, `game.const.monpet_link_none` | field, constant | SuperUniques |
| `game.field.monster_data.type_flags`, `.superunique_id`, `.modifier_ids`, `.fixed_tier_set`, `.fixed_tier` | fields | monster data |
| `game.const.monster_flag_champion`, `_superunique`, `_minion`, `_unique`, `_rank_a`, `_rank_b`, `_bind_rules`, `monster_flags_unbindable`, `monumod_aura_enchanted`, `tier_query_kind` | constants | monster flags and ids |
| `game.const.stat_life`, `stat_max_life`, `stat_level`, `stat_threat`, `stat_aura`, `stat_bound_skill`, `stat_bound_target`, `stat_tether_kind`, `stat_tether_id`, `stat_bind_refreshes`, `stats_fixed_point`, `stat_change_kind`, `stat_change_mode` | constants | stat ids and modes |
| `game.const.state_shared_stash`, `state_bind_demon`, `state_prime_evil_threat`, `event_statlist_expire` | constants | states and events |
| `game.const.statlist_kind_timed`, `statlist_kind_plain`, `statlist_attach_mode`, `statlist_flag_aura`, `game.field.statlist.source_id`, `.source_class` | constants, fields | stat lists |
| `game.const.seed_multiplier`, `seed_increment` | constants | seed arithmetic |
| `game.const.item_flag_chronicle_preview`, `_chronicle_excluded`, `_range_variant`, `damage_text_capacity`, `game.field.item_data.flags`, `.quality`, `.file_index`, `.item_level` | constants, fields | Chronicle items |
| `game.field.calc_context.header`, `.subject`, `.other`, `.level`; `game.var.calc_context_header`, `game.var.calc_function_table` | fields, globals | calc evaluation |
| `game.field.data_tables.itemstatcost_count`, `.itemstatcost_rows`, `game.const.itemstatcost_row_size`, `game.fn.unit_statlist` | fields, constant, function | ItemStatCost rows and unit stat list (1078) |
| `game.const.stats_fixed_point_low_first`, `_low_count`, `_high_first`, `_high_count` | constants | the two fixed-point stat id ranges (1078) |
| `game.field.state_set.bits` | field | the unit's state bitset (1153) |
| `game.field.event.next`, `.kind`, `.state`, `.source_id`, `.source_class` | fields | pending unit events (1128) |
| `game.field.unit_statlist.first_list`, `game.field.statlist.state`, `.source_id`, `.source_class`, `.next` | fields | per-boss threat list walk (1128, `ThreatBonus`) |
| `game.field.unit.seed`, `game.field.unit.flags2` | fields | inline random step and the second flags dword |
| `game.const.calc_function_last_id`, `game.var.calc_function_table` | constant, global | calc function table (an inline array of function and argument count) |
| `game.var.debug_disabled`, `game.var.missile_link_callback`, `game.var.missile_link_closure_fn` | globals | debug gate, link callbacks |
| `game.field.leap.landed`, `.recovery_armed`; `game.field.link_spawn.missile`, `.owner`; `game.field.collision_ctx.game`; `game.field.damage_ctx.game`, `.attacker`, `.defender`; `game.field.resist_component.value`; `game.field.damage_info.flags`, `.flags2`; `game.field.missile_create_params.carried_a`, `.carried_b` | fields | call contexts |
| `game.fn.get_unit_stat`, `get_unit_stat_signed`, `set_unit_base_stat`, `broadcast_stat_change`, `stat_update_token` | functions | stats |
| `game.fn.statlist_find_by_state`, `statlist_find_by_flag`, `statlist_create`, `statlist_attach`, `statlist_detach`, `statlist_free`, `statlist_refresh`, `statlist_get_stat`, `statlist_set_stat`, `statlist_set_expiry`, `statlist_set_state`, `statlist_set_expire_callback` | functions | stat lists |
| `game.fn.set_unit_state`, `set_unit_state_synced`, `unit_has_state`, `schedule_unit_event`, `cancel_event` | functions | states and events |
| `game.fn.unit_game`, `unit_room`, `unit_position_xy`, `unit_distance_to`, `find_unit`, `unit_data_context`, `unit_is_dying`, `unit_can_be_targeted`, `unit_set_action_flag`, `unit_update_flags` | functions | units |
| `game.fn.monster_has_type_flags`, `monster_is_bind_immune`, `monster_matches_tier`, `monster_aura_seed`, `monster_base_id`, `add_unit_skill`, `set_active_skill` | functions | monsters and skills |
| `game.fn.server_skill_target`, `server_skill_target_point`, `client_skill_target`, `client_skill_fail`, `client_complete_landing`, `run_skill_hit_event`, `owner_follow_up`, `apply_owner_follow_up` | functions | skill flow |
| `game.fn.create_server_missile`, `create_client_missile`, `client_missile_init`, `client_missile_context`, `eval_missile_calc`, `missile_level`, `missile_lifetime`, `missile_frame`, `missile_owner`, `attach_missile_link`, `find_collision_target`, `missile_set_target`, `missile_mark_hit`, `path_x`, `path_y`, `path_set_flags`, `room_check_collision`, `spawn_herald_at` | functions | missiles and paths |
| `game.fn.end_death_room_cleanup`, `end_death_unit_cleanup` | functions | special end death |
| `game.fn.chronicle_build_preview`, `chronicle_release_preview`, `item_refresh_preview_stats`, `context_current`, `context_derive` | functions | Chronicle preview |

## 6. Synthetic behaviour test vectors

All inputs are synthetic fakegame objects and scripted `core.*` stand-ins. Unless a row says otherwise: `game.const.seed_multiplier` = 5, `seed_increment` = 7, the MonPet table has 3 rows and code length 100, and every fake constant has a distinct arbitrary value.

| ID | Export | Input | Expected |
|---|---|---|---|
| V-1074-1 | `EvaluateMonPetCalc` | offset 10 = `param 0`; life 12800, max life 25600 | 50 |
| V-1074-2 | `EvaluateMonPetCalc` | as V-1074-1, max life 0 | 0 |
| V-1074-3 | `EvaluateMonPetCalc` | offset 10 = `param 4`; subject row `formula_slot[0] = 10` | 0 (cycle) |
| V-1074-4 | `EvaluateMonPetCalc` | offset 100 | 0 |
| V-1074-5 | `EvaluateMonPetCalc` | offset 10 = `func 8(8, 30)`; subject monster with modifier ids {30} | 1; with `func 8(8, 256)` → 0 |
| V-1074-6 | `EvaluateMonPetCalc` | offset 10 = `param 3`; monster flags {champion, unique} | 2 |
| V-1074-7 | `EvaluateMonPetCalc` | MonPet table missing | 0 |
| V-1087-1 | `GetMonPetRecordForUnit` | monster class 5, MonStats[5] link 2 | row 2 |
| V-1087-2 | `GetMonPetRecordForUnit` | superunique flag, superunique id 1, SuperUniques[1] link 0, MonStats link 2 | row 0 |
| V-1087-3 | `GetMonPetRecordForUnit` | player unit; link none; null | null |
| V-1088-1 | `GetMonPetRecordForClass` | class 5, link 2 | row 2 |
| V-1088-2 | `GetMonPetRecordForClass` | class −1; class ≥ MonStats count; link 3 (≥ row count) | null |
| V-1089-1 | `GetMonPetRecordForSuperUnique` | id 1, link 0 | row 0 |
| V-1089-2 | `GetMonPetRecordForSuperUnique` | id 4294967295; SuperUniques table missing | null |
| V-1076-1 | `ValidateBindDemonTarget` | monster, `bindable` 0, slot 1 = −1, `can_be_targeted` 1, `requireCheck` 1 | true |
| V-1076-2 | `ValidateBindDemonTarget` | as V-1076-1, `bindable` −1 | false |
| V-1076-3 | `ValidateBindDemonTarget` | target is a player | false |
| V-1076-4 | `ValidateBindDemonTarget` | `requireCheck` 0, `can_be_targeted` 0 | false |
| V-1076-5 | `ValidateBindDemonTarget` | slot 1 = offset 20 = `const 0` | false; `const 3` → true |
| V-1076-6 | `ValidateBindDemonTarget` | skill state id ≥ state count | false |
| V-1090-1 | `ValidateBindDemonTargetRuntime` | caster null | false |
| V-1090-2 | `ValidateBindDemonTargetRuntime` | V-1076-1 inputs, `can_be_targeted` 1 | true, with `requireCheck` 0 (slot 1 not evaluated: slot 1 = `const 0` still gives true) |
| V-1092-1 | `PrepareBindDemonRules` | unit null | original not called |
| V-1092-2 | `PrepareBindDemonRules` | monster, `BindRules32` | original called, then `monster_flag_bind_rules` set |
| V-1092-3 | `PrepareBindDemonRules` | monster, both rules 3.1 | original called, flags unchanged |
| V-1079-1 | `ClientSkillStartBindDemon` | valid target | original called with `(caster, skillId, arg3)`; its result returned |
| V-1079-2 | `ClientSkillStartBindDemon` | player caster, no target | `client_skill_fail` called; 0 |
| V-1079-3 | `ClientSkillStartBindDemon` | monster caster, invalid target | no failure call; 0 |
| V-1077-1 | `ServerSkillStartBindDemon` | caster is a monster | 0, no effects |
| V-1077-2 | `ServerSkillStartBindDemon` | fresh bind at frame 1000, skill 7, target id 55 | 1; list expiry 1020; event at 1020; stats bound skill 7, refreshes 1, bound target 55; caster in bind state |
| V-1077-3 | `ServerSkillStartBindDemon` | V-1077-2 then same target at frame 1010 | 1; expiry 1017; refreshes 2 |
| V-1077-4 | `ServerSkillStartBindDemon` | refresh with tether `life_value` 200, `life_total` 30 | `life_value` 480 |
| V-1077-5 | `ServerSkillStartBindDemon` | existing list, other target | 0; bind state cleared |
| V-1078-1 | `ApplyBindDemonBoundStats` | `bound_stat` {stat_max_life (in a fixed-point range), 1000, …}, ItemStatCost count 400, formula 0 = `const 40` | base max life 10240; stat 1000 skipped; original called once |
| V-1078-2 | `ApplyBindDemonBoundStats` | `AuraRules32`, monster with Aura Enchanted modifier | aura logic of 1091 runs after the bound stats |
| V-1095-1 | `ServerSkillDoHexBane` | original returns 0 | 0, no state change |
| V-1095-2 | `ServerSkillDoHexBane` | original returns 1, skill state id 99 | 1; state 99 set on caster |
| V-1131-1 | `ServerSkillDoSigilDeath` | caster (100,100), target (160,180) | 0; skill-aborted flag set |
| V-1131-2 | `ServerSkillDoSigilDeath` | target (150,160) | original's result |
| V-1131-3 | `ServerSkillDoSigilDeath` | target (0,50) | 0; flag set |
| V-1153-1 | `RemoveRemHitStates` | state count 40; remove-on-hit {3, 9, 34}; active {3, 34, 35}; list on state 3 | list on 3 detached and freed; states 3, 34 cleared in that order; 9, 35 untouched |
| V-1153-2 | `RemoveRemHitStates` | state count above `max_state_count` | no change |
| V-1132-1 | `ProgressClientLeapWithLandingRecovery` | landed 1, armed 1, original returns 1 | landing completed once; armed 0 |
| V-1132-2 | `ProgressClientLeapWithLandingRecovery` | landed 0, original returns 0 | no landing call; armed 1 |
| V-1132-3 | `ProgressClientLeapWithLandingRecovery` | leap null | original called with `(unit, null, arg3)`; its result is returned |
| V-1132-4 | `ProgressClientLeapWithLandingRecovery` | original returns a nonzero negative value | the same value is returned |
| V-1086-1 | `DamageSoaringStrike` | `bonus_calc` gives 70, rng draws 69 | 1; bonus-hit flag set |
| V-1086-2 | `DamageSoaringStrike` | calc 69, draw 69 | not set |
| V-1086-3 | `DamageSoaringStrike` | calc 0 | rng not called |
| V-1086-4 | `DamageSoaringStrike` | no missile record | 0; damage flags unchanged |
| V-1093-1 | `ReconstructCreatedMissile` | params carried 7 / 9, original returns missile with data | missile carried 7 / 9; that missile returned |
| V-1093-2 | `ReconstructCreatedMissile` | params null | missile unchanged; returned |
| V-1083-1 | `FinalizeMissileLinkSpawn` | `link_calc` 0, original returns 5 | 5; no link |
| V-1083-2 | `FinalizeMissileLinkSpawn` | calc gives 3, frame 100, lifetime 50, `attach_missile_link` returns true | link attached with value 3, start 100, end 150; returns 1 |
| V-1083-3 | `FinalizeMissileLinkSpawn` | `*spawned` null | original's result |
| V-1084-1 | `HitSpawnHerald` | pending test spawn consumed | 1; `spawn_herald_at` not called |
| V-1084-2 | `HitSpawnHerald` | calc 12, tier override 3, game tier 1 | spawn called with value 12 and tier 3 visible during it; tier 1 afterwards; 1 |
| V-1084-3 | `HitSpawnHerald` | calc 0; calc 40000 | no spawn; 1 |
| V-1085-1 | `ClientDoHerald` | frame = burst frame 4, burst missile 9 | one client missile of class 9 at the path position; original called |
| V-1085-2 | `ClientDoHerald` | missile record missing | 0; original not called |
| V-1085-3 | `ClientDoHerald` | not a missile | original's result |
| V-1085-4 | `ClientDoHerald` | path (50,60), trail calc 0, trail count × multiplier 3, life total 40, frame 10, rng draws 10, 3, no collision | trail missile at (49,60) |
| V-1085-5 | `ClientDoHerald` | as V-1085-4, frame 15 | no trail; original called |
| V-1091-1 | `ApplyAuraEnchanted` | `AuraRules32`, no policy, `h` 1, L 10 | E0: skill 98 level 1 added and active |
| V-1091-2 | `ApplyAuraEnchanted` | `h` 2, L 25, `rank_a` | E3: 365 level 3; aura stat layer 428 = 2 |
| V-1091-3 | `ApplyAuraEnchanted` | `h` 7, L 30, `bind_rules` flag | E0 alternate: 113 level 5 |
| V-1091-4 | `ApplyAuraEnchanted` | `h` 4, L 30 | E6: 369 level 3 |
| V-1091-5 | `ApplyAuraEnchanted` | class 704 | 123 level 20 |
| V-1091-6 | `ApplyAuraEnchanted` | base 37, L 16 | 122 level 2 |
| V-1091-7 | `ApplyAuraEnchanted` | policy: init seed XOR id = 2, min 1, max 2, mask bits {0, 5}, level 0, L 40 | primary 122 level 5; secondary aura stat layer 98 = 6; one log line |
| V-1091-8 | `ApplyAuraEnchanted` | as V-1091-7, max aura level 4 | levels 4 and 4 |
| V-1091-9 | `ApplyAuraEnchanted` | policy mask {6}, L 15 | no auras; log line `… primary -1 level 0, secondary -1 level 0.` |
| V-1091-10 | `ApplyAuraEnchanted` | rules 3.1, no policy; monster null with rules 3.2 | original called; nothing (original not called) |
| V-1096-1 | `ProcessMonsterSpecialEndDeath` | special end death = kind 3 | original, then room cleanup, then unit cleanup |
| V-1096-2 | `ProcessMonsterSpecialEndDeath` | other kind; class −1 | original only |
| V-1127-1 | `ResolveMiasmaChainCollisionTarget` | target found | 1; target set and hit marked |
| V-1127-2 | `ResolveMiasmaChainCollisionTarget` | none found; context game null | 0 |
| V-1128-1 | `ApplyResistanceComponentWithPrimeEvilThreat` | new holder, dmg 2560 | threat 11; event scheduled; original's result |
| V-1128-2 | `ApplyResistanceComponentWithPrimeEvilThreat` | existing threat 100 with a pending event, dmg −300 | event cancelled and rescheduled; threat 99 |
| V-1128-3 | `ApplyResistanceComponentWithPrimeEvilThreat` | boss not Prime Evil; `comp` null; component value null | original's result; no threat change |
| V-1129-1 | `ScoreBaalTargetWithPrimeEvilThreat` | original 7, range 20, dist 10, threat 40 | 17 |
| V-1130-1 | `ScoreAiThink4TargetWithPrimeEvilThreat` | (range, dist, threat) (0,5,40), (20,0,40), (20,25,40), (30,6,1000) | original + 40, + 40, + 0, + 590 |
| V-1130-2 | `ScoreAiThink4TargetWithPrimeEvilThreat` | target in death mode | original only |
| V-1130-3 | `ScoreAiThink4TargetWithPrimeEvilThreat` | four arguments | the original receives all four; its result is returned |
| V-1133-1 | `FormatItemDamageWithChronicleRanges` | label `Damage: `, format `%s (%s)`, text `Damage: 10 to 20`, alt `Damage: 15 to 20` | `Damage: 10 (15) to 20`; length 21 |
| V-1133-2 | `FormatItemDamageWithChronicleRanges` | alt `Damage: 15 to 25` | `Damage: 10 (15) to 20 (25)` |
| V-1133-3 | `FormatItemDamageWithChronicleRanges` | alt `Damage: 5 to 20` | unchanged |
| V-1133-4 | `FormatItemDamageWithChronicleRanges` | item without the preview flag | original text and length |
| V-1027-1 | `CreateMirroredUnitInstance` | source in the shared-stash state, id 9, instance key K | 9 is a tab body and K is detached; `out` cleared and returned; original not called |
| V-1027-2 | `CreateMirroredUnitInstance` | same, `out` null | null |
| V-1027-3 | `CreateMirroredUnitInstance` | source not in the state | original's result |
| V-1069-1 | `SendDebugMissileUpdateToObservers` | marker false, debug flag 0 | original's result |
| V-1069-2 | `SendDebugMissileUpdateToObservers` | debug flag 1; marker true | 0; original not called |
