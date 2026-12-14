# D2RCore-compat Group 04: wide stats, effects and charges

Scope: 103 exports. Calling convention for every export: Microsoft x64 (`__fastcall`). The first four integer or pointer arguments go in registers and the rest on the stack. `bool` returns are one byte (0 or 1).

All game-side dependencies are named by neutral binding names (§2): `game.fn.*` (game functions), `game.var.*` (game globals), `game.field.*` (fields of game objects and table rows), and `game.const.*` (game-defined constants, including every bit width, mask, flag and threshold of a game-owned format). No game struct layout is implied: an implementation reaches every game field through a binding accessor supplied by the game-data layer. `row.<name>` is shorthand for `game.field.ItemStatCost.<name>` of the row in context.

Stat ids used in this spec (6, 7, 8, 9, 10, 11, 12, 13, 14, 21–24, 31, 70, 72, 73, 83, 92, 97, 107, 126, 127, 152, 172, 185, 188, 204, 254, 326, 348, 359, 363, 367) are ItemStatCost table indices, kept as numeric literals deliberately; the game defines their meaning and an implementation indexes the same table.

Allocation failure (`bad_alloc`) is a C++ exception; no export in this group catches it. It propagates to the caller.

---

## 1. Shared model

### 1.1 Wide stat entry (D2RLoader format)

A wide stat entry is a 16-byte record. Bytes 0–7 are a 64-bit **key**. Bytes 8–11 are a signed 32-bit **value**. Bytes 12–15 are reserved: write zero, ignore on read.

- `key = (statId << 32) | layer`. Both halves are unsigned 32-bit.
- A valid `statId` is below 32768. Key bit 47 (statId bit 15) is a marker: "never auto-expire" (§5.3). Only ReadWidePoisonStat accepts statIds up to 65535.
- Composite layers: some families pack a 2-bit class or hand selector into `layer >> 14` and an item-type id into `layer & 16383`.
- Arrays of entries are kept **sorted ascending by key** with no duplicate keys. Lookup is a lower-bound binary search. All entries of one statId (every layer) are therefore contiguous.

### 1.2 Stat list (game object, accessed via bindings)

A stat list exposes these properties through `game.field.StatList.*`:
- `list.flags`, with the named bits in §2.3;
- `list.ownerType` (unit type of the owner);
- `list.ownerUnit` (may be null);
- `list.unit` (the unit the list is attached to);
- `list.parent`;
- the modifier chain: `list.firstModifier`, `list.secondModifierHead`, `list.next`, `list.prev`;
- `list.stateId`;
- `list.remainingTime` (float);
- `list.expireCallback`, `list.removeCallback`;
- `list.statChangeCallback` with its context;
- `list.baseStats` (entry array);
- `list.fullStats` (entry array; only on *extended* lists);
- `list.changedKeys` (a sorted set of u64 keys);
- `list.poisonSources`: buckets of {sourceUnitId, wide entry vector};
- `list.skill` (the skill object associated with this modifier, when it represents a timed state);
- `list.level` (the level of the timed effect that created this list).

`dataCtx` is a byte taken from the unit (`game.field.Unit.dataCtx(unit)`). It is passed to every table lookup.

The head of the unit's effect chain (§6) is `game.field.Unit.effects(unit)`: the chain belongs to the unit, so a unit with no stat list can hold effects.

### 1.3 Reads

- **Base read** `base(list, s, l)`: the value at key (s, l) in `list.baseStats`, else 0.
- **Effective read** `eff(list, s, l)`: search `list.fullStats` if the list is extended, otherwise `list.baseStats`.
- **fMin rule**, applied by every read export unless stated otherwise:
  - Applies only when an entry is present in the searched array (a missing key returns 0 without clamping), the list is extended, the ItemStatCost row for `s` has `fMin`, `list.ownerUnit` is non-null with type ≤ `game.const.UnitTypeMonster`, and value < `row.minAccr`.
  - Then the result is `row.minAccr << row.valShift`.
- **Guards**, common to all reads: statId ≥ 32768, a null list, or a missing ItemStatCost row each return 0 (or null for pointer-returning reads).

### 1.4 Op engine (`computeOp(list, statId, layer)`)

`computeOp` brings the `list.fullStats` entry of a stat up to date. It is built from `aggregate(list, statId, layer)` (steps 1 and 2), which changes nothing, and from the recompute and write rules (steps 3 and 4).

- Table rows are looked up with the dataCtx of `list.ownerUnit`, or with the dataCtx of the calling operation when the list has no owner unit.
- In a stat id field of a row, 65535 means none.
- For stats 6–11, sums and products saturate at the int32 bounds. For other stats they are 32-bit and wrap.

**1. Aggregate.** A stat with no row aggregates to 0. Otherwise start from `base(list, s, l)`, the list's own base even when it is extended. Then add the value of each list on the `list.firstModifier` chain: its full entry if that list is extended, else its base entry, without the fMin rule.
- Lists on the `list.secondModifierHead` chain are not counted.
- Skip damage-related stats when the modifier carries `inactive`.

**2. Op inputs.** Applies only when the row has `hasOpInputs`.

The sum from step 1 is saved as the **percentage base**, before any op input is added. Then the row's op-input records {opBase, inputStat, op, param} are walked in order (at most 16). A record with op 0 ends the walk, and an op above 13 is skipped. `input` is `aggregate(list, inputStat, 0)`.

| op | Requirement | Term added |
|---|---|---|
| 1, 11, 13 | `list.ownerUnit` exists; 11 needs a player or monster owner; 13 needs an item owner | `percent(input, percentage base)`, when the percentage base is not 0 |
| 2, 3 | `list.ownerType` is player or monster | `b = eff(list, opBase, 0)`, without fMin. `m = b >> valShift` of the opBase row (arithmetic). When m > 0, `t = (input * m) >> param`. Op 2 adds `t`; op 3 adds `percent(t, percentage base)`. |
| 4, 5 | `list.unit` exists and is a player or monster | As 2 and 3, but `b` is read with `eff` from the stat list of `list.unit`, with the fMin rule when the entry is present. A missing list, row or entry gives `b = 0`. |
| 6, 7 | `list.ownerUnit` exists; `input` is not 0 | `t` is the by-time value of `input` at the current time of the owner's act (`game.field.Unit.act`), from `game.fn.TimeOfDay` and then `game.fn.TimeBasedStatValue`. With no act, `t = 0`. Op 6 adds `t`; op 7 adds `percent(t, aggregate so far)`, not of the percentage base. |
| 8, 9 | the owner unit is a player with a CharStats row | `t = factor * (input − base(list, inputStat, 0)) * 64`. The factor is `manaPerMagic` for op 8. For op 9 it is `lifePerVit`, or `staminaPerVit` when the target is stat 11. |
| 10, 12 | none | no effect |

- Ops 2–5 are skipped when opBase is none or has no row.
- For ops 1 and 13 on an item owner, the record first replaces the percentage base with the item's own base value of the target stat at layer 0, taken through the fMin rule on the item's list. If the item has no stat list or no such entry, the percentage base becomes 0. The replaced value also serves the records that follow.

**Percent math.** `percent(x, base)` is x percent of base:
- For stats 6–11, compute `x * base / 100` in 64-bit and clamp to int32.
- For other stats: when base > 1048576, `x * (base / 100)`; else when x > 65536, `(x / 100) * base`; else `(x * base) / 100`.

**3. Recompute (`computeOp`).** Take `sum = aggregate(list, s, l)`; it is also the return value. Every write below passes on the caller's source unit.

If the row has no `hasOpSource`, write `sum` and stop. Otherwise:
1. If `sum` is 0, write 0.
2. For each of the row's three `opStat` targets, up to the first none, skipping a target with no row: run `computeOp` for the target at layer 0, then write the returned value to the target. When that value is not 0, apply the keep rule below to the source stat.
3. When `sum` is not 0 and the source is still kept, write `sum`. Then run `computeOp` at layer 0 for each of the row's `dependents` (at most 64, up to the first none, skipping those with no row) and write each result.

A source with a non-zero `sum` that is not kept is not written, so an older full entry of it stays. Its dependents are not recomputed. There is no recursion limit.

**Keep rule.** The source starts as kept. Each target with a non-zero value applies the line for the source row's op, and a source that is no longer kept stays that way. `B` is the opBase of the source row's op-input record at the same position as the target in `opStat`; it is not the row's own opBase.

| Source op | The source stops being kept |
|---|---|
| 0, 8, 9, 10, 11 | never |
| 1, 12 | always |
| 2, 3 | when `list.ownerType` is player or monster and `eff(list, B, 0)` is present with a value of 1 or more |
| 4, 5 | when `list.unit` is a player or monster and its stat list holds `B` with a value, after fMin, of 1 or more |
| 6, 7 | when `list.ownerType` is player or monster |
| 13 | when `list.ownerType` is item |
| above 13 | always |

For ops 2–5, `B` being none, or a missing list, row or entry, leaves the source as it was.

**4. Writing a full entry.**
- Writing 0 to a key with no entry does nothing: no insert, no flag, no callback.
- A non-zero value, or any value when the row has `keepZero`, is stored, inserting the entry if needed. If the row has `recomputeOnChange`, set list flag `needsRecompute`, whatever the sign of the value. The plain-delta path of §1.5 sets the flag only when the new value is above 0.
- Otherwise the entry is removed.
- When the value changed and the row has `fCallback`, call `list.statChangeCallback(ctx, ownerUnit, sourceUnit, key, oldValue, newValue)`. This is the `StatChangedCb` shape used by §8.

**5. Recompute pass.** The pass acts only on an extended list flagged `needsRecompute`. It first collects, in key order, the keys of `list.fullStats` whose row has `recomputeOnChange`, looking these rows up with the dataCtx of the calling operation. It then runs `computeOp` for each, with no source unit. The flag is not cleared.

It runs on a list that is not disabled:
- on attach, after the list is linked and before `inactive` is set and its entries are handed up;
- on detach, after the list is unlinked and before its negated entries are handed down.

### 1.5 Core mutations

**`listSet(dataCtx, list, s, l, value, source)` → bool**
1. Look up the key. If `value == 0` and there is no entry, return false.
2. Insert a sorted entry if needed.
3. If the value is unchanged, return false.
4. If the value is 0, remove the entry; otherwise store it.
5. Unless the list is flagged `disabledOrRemoved`, propagate the delta: start at the list if it is extended, else at its parent, and walk up the `list.parent` chain. A list takes the delta first and then ends the walk if it is flagged `disabledOrRemoved`, or `inactive` while the stat is damage-related. At each list above the one being set:
   - For poison stats 57, 58, 59 and 326 on player-owned lists, update the bucket for the source id: the contributing list's `ownerUnit.id`, or −1.
   - If the row has no op flags, add the delta to the parent's full entry. Drop the entry when it reaches 0 (unless `keepZero`), and fire `fCallback` as in §1.4.4.
   - Otherwise call `computeOp` for the parent.
6. If the list is extended, ownerType is `game.const.UnitTypePlayer`, `s ∉ {6, 8, 10, 13, 14}`, an ItemStatCost row exists for `s`, and the row has `queueChanged`, insert the key into `list.changedKeys`. This changed-key gate is shared by every set path; a stat with no row is never queued.
7. Return true.

**`unitSet(unit, s, l, value)` → bool**
1. A null unit, a unit with no stat list, or `s ≥ 32768` → false. A missing ItemStatCost row does not stop the set.
2. `old` is the entry's value in the effective array (full when the list is extended, else base) with the row's fMin applied. It is 0 when the stat has no row or no entry, and no minimum is applied in that case.
3. If `value < old` and `game.fn.BlockStatDecrease(s, unit.type)` returns a non-zero byte, return false.
4. `listSet(value)`; if it returns false, return false.
5. For a player unit only, after the successful set:
   - apply the changed-key gate from §1.5 step 6 (it requires a row);
   - if `value > old`, push a stat-gain record (below) with `delta = value − old`, computed with 32-bit wraparound.
6. Return true.

**`unitAdd(unit, s, l, delta)`**
1. A null unit, `delta == 0` or `s ≥ 32768` → nothing. A missing ItemStatCost row does not stop the add.
2. If the unit has a stat list:
   - a negative delta on an extended list is vetoed when `BlockStatDecrease(s, list.ownerType)` returns a non-zero byte;
   - otherwise `listSet(base + delta)`, where `base` is the entry's value in the base array (not the effective value, so modifier bonuses never move into the base), summed with 32-bit wraparound.
3. A positive delta pushes a stat-gain record for any unit type, including a unit with no stat list.

**Stat-gain push.** The game keeps a stat-gain queue inside its event hub. A push does nothing when the hub or the queue is absent. Otherwise it hands the queue a record `{unit: pointer, statId: u32, delta: i32}` by pointer.

**`BlockStatDecrease(statId, unitType)`** returns a single byte; non-zero means the decrease is vetoed.

**`attach(list, parent, unit, active)`**

Does nothing unless the parent is extended.

1. Detach the list first.
2. Refuse (do nothing) if the list is already in the parent's ancestor chain.
3. If the list has `game.const.StatListFlagHasDamage`, set `game.const.StatListFlagParentHasDamage` on the parent. This happens whether or not the list is disabled or active, and nothing ever clears it (detach leaves it). Either constant unbound: the parent is left alone.
4. Link the list as head of the parent's modifier chain. The chain head is chosen by the list's `disabledOrRemoved` bit: clear selects the first head, set selects the second.
5. Set `list.parent` and `list.unit`.
6. If the list is not disabled:
   - recompute its own op stats;
   - set `inactive` = !active;
   - propagate every entry from the parent up, as in listSet step 5. An extended list hands up its full stats with its `ownerUnit` as source; a plain list hands up its base stats with no source. When the list is inactive, propagate only non-damage-related entries.

**`detach(dataCtx, list)`**
1. Unlink the list, and clear `list.parent` and `list.unit`, keeping the old unit for step 3.
2. If it is not disabled, recompute and propagate the negated values. An inactive list propagates only its non-damage-related entries: its damage-related entries were removed when it went inactive.
3. Then, if the list is not disabled and had a unit, call `list.removeCallback(dataCtx, oldUnit, stateId, list)` if it is set.

---

## 2. Neutral bindings

### 2.1 Game functions

| Binding | Purpose |
|---|---|
| `game.fn.ItemStatCostRow(dataCtx, statId)` | ItemStatCost row or null |
| `game.fn.StatesRow(dataCtx, stateId)` | States row or null |
| `game.fn.MonStats2RowOfClass(dataCtx, monClass)` | MonStats2 row of a monster class, or null |
| `game.fn.get_data_tables(dataCtx)` | the data-table block; its `game.field.data_tables.itemstatcost_count` is the ItemStatCost row count used by every "row count" check below, and `game.field.data_tables.monstats_count` is the MonStats row count |
| `game.fn.SkillRow(dataCtx, skillId)`, `game.fn.SkillDescRow(dataCtx, skillId)` | the skill row, and the skill-description row of that skill |
| `game.fn.UnitPlayerClass(unit)` | the player class a flagged monster counts as; ≥ `game.const.PlayerClassCount` when it has none |
| `game.fn.ItemsRow(dataCtx, classId)`, `game.fn.ItemTypesRow(dataCtx, typeId)` | item rows |
| `game.fn.CharStatsRow(dataCtx, class)` | per-class factors |
| `game.fn.UniqueRow(dataCtx, id)`, `game.fn.SetRow(dataCtx, id)`, `game.fn.AffixRow(dataCtx, id)` | requirement sources |
| `game.fn.MaxSkillLevel(dataCtx, 0)`, `game.fn.MaxCharLevel(dataCtx)` | caps |
| `game.fn.SkillReqLevel(dataCtx, skill)` | skill level requirement |
| `game.fn.SkillMaxLevel(dataCtx, skill)` | skill level cap |
| `game.fn.SkillManaCost(dataCtx, skillId, level)` | mana cost |
| `game.fn.UnitSkillLevel(unit, skill, withBonus, unused)` | effective skill level |
| `game.fn.ChargeLayerShift(dataCtx)`, `game.fn.ChargeLayerMask(dataCtx)` | split of the stat-204 layer into skill and level; valid only if shift ∈ 1..8 and mask == 2^shift − 1 |
| `game.fn.BlockStatDecrease(statId, unitType)` | decrease veto; returns a byte, non-zero = veto |
| `game.fn.EventHub()`, `game.fn.StatGainQueue.push(queue, record)` | gain notification: the hub's stat-gain queue receives a `{unit, statId, delta}` record by pointer |
| `game.fn.CreateStatList(flags, frame, ownerType, ownerId)`, `game.fn.FreeStatList(dataCtx, list)` | list lifetime |
| `game.fn.FindStateList(unit, stateId)` | find the modifier list with the given stateId |
| `game.fn.FindStateListAlt(unit, stateId)` | alternate form for states that `game.fn.StateUsesAltList` marks |
| `game.fn.FindStateListFlagged(unit, stateId, flags)` | find a modifier list matching both stateId and flags |
| `game.fn.FindModifierList(unit, stateId, flags)` | find a modifier list by stateId and flags (§10.6) |
| `game.fn.StateUsesAltList(dataCtx, stateId)` | whether a state uses the alternate list form |
| `game.fn.SetStatListExpiry(list, expiryFrame)` | update a stat list's remaining-time |
| `game.fn.UnitHasState(unit, stateId)`, `game.fn.SetUnitState(unit, stateId, on)` | states |
| `game.fn.StatePersistsOnDeath(unit, stateId)` | death filter |
| `game.fn.UnitPendingRemoval(unit, type, class)` | cooldown guard |
| `game.fn.UnitUsedSkill(unit)` | the skill currently in use |
| `game.fn.SkillId(sk)` | the skill's id |
| `game.fn.SkillOwnerItemId(sk)` | the item id that grants the skill, or −1 |
| `game.fn.FindUnitSkill(unit, skillId, unused)` | find a skill on a unit |
| `game.fn.AddUnitSkill(unit, skillId, a, b, file, line)` | grant a skill |
| `game.fn.RemoveUnitSkill(unit, skillId, file, line)` | remove a skill |
| `game.fn.ItemBodyLocation(item)` | equipped body-location slot |
| `game.fn.IsWeapon(item)`, `game.fn.ItemMatchesType(item, typeId)` | item predicates |
| `game.fn.ItemTypeIs(dataCtx, typeId, parentTypeId)` | item-type hierarchy test |
| `game.fn.ItemLevel(item)` | item's internal level |
| `game.fn.ItemOwner(item, unused)` | the owner unit of an item |
| `game.fn.ItemIsSelfRepairing(item)` | self-repair predicate |
| `game.fn.PassiveWeaponMatch(unit, ctxFlag, left, right, hand, typeId)` | passive bonus filter |
| `game.fn.MonsterTypeIsA(dataCtx, monType, wanted)` | monster bonus filter |
| `game.fn.EquippedItemAt(inventory, bodyLoc)` | body locations 0..`game.const.EquippedBodyLocCount − 1` |
| `game.fn.ItemRepairCost(unit, item, arg, cbCtx, mode, kind)` | the game's per-item repair price: `arg` and `mode` are the 1340 arguments, `cbCtx` is passed through, `mode` is the sign-extended i16 as a full i32, `kind` is `game.const.RepairPriceKind`; returns the price as i32 |
| `game.fn.FindUnit(id, type)`, `game.fn.FindClientUnit(id, type)`, `game.fn.FindServerUnit(game, type, id)` | unit lookup |
| `game.fn.UnitClient(unit)`, `game.fn.UnitGame(unit)` | associated client / game |
| `game.fn.client_local_player_index()`, `game.fn.client_player_by_index(index)` | the local player's unit on the client, or null |
| `game.fn.get_launch_parameters()` | the launch parameters block; `game.field.launch_params.data_ctx` is its data-context byte |
| `game.var.CurrentGame`, `game.var.CurrentClient` | ambient context |
| `game.fn.send_to_client(client, bytes, len)` | packet out (the same game function the world group binds) |
| `game.fn.BitWriter.*`, `game.fn.BitReader.*` | bit stream: init(buf, len), write(v, bits), read(bits), bitPosition, error flag |
| `game.fn.ItemAppearanceChanged(item)` | notify client of appearance change |
| `game.fn.ItemNotify(item, game.const.ItemNotifyStackRefresh, 0)` | stack refresh notification |
| `game.fn.ClientSetLightRadius(unit, value)` | stat 89 handler |
| `game.fn.ClientUnitLight(unit)` | light object for a unit |
| `game.fn.ClientSetLightColor(light, r, g)` | set light colour channels |
| `game.fn.ClientAlignmentChanged(unit, oldValue, newByte)` | alignment hook |
| `game.fn.ClientRefreshUnit(unit)` | unit refresh |
| `game.fn.ClientStateBegin(unit, stateId)`, `game.fn.ClientStateEnd(unit, stateId)` | state hooks |
| `game.fn.SendStateOff(client, unitType, unitId, stateId)` | state-off packet |
| `game.fn.MonsterStatGate(unit, key)` | monster stat visibility gate |
| `game.fn.SetClientMonsterValue(unit, value)` | client-side monster stat |
| `game.fn.ConvertMonsterValue(raw)` | raw → display value |
| `game.fn.SetItemGrantedSkill(unit, itemId, skillId, level, charges, remove)` | charge-based skill grant/revoke |
| `game.fn.AdvanceUnitSeed(unit)` | advance the unit's random seed; returns the new state |
| `game.fn.AdvanceItemSeed(item)` | advance the item's seed; return its new 32-bit state |
| `game.fn.CombatTrace(game, attacker, defender, label)` | diagnostic combat trace |
| `game.fn.EvalSkillCalc(dataCtx, unit, calcId, skillId, level)` | evaluate a skill calculation expression |
| `game.fn.CostWaiverCheck(unit, flag)` | cost waiver predicate |
| `game.fn.UiText.*`, `game.fn.UiTextFilter(name)` | text output |
| `game.fn.Log(category, module, text)` | game log |
| `game.fn.VisitorVisit(visitor, entry)` | invoke the visitor's entry-visit method |
| `game.fn.ReleaseVisitor(visitor)` | release a visitor; returns the visitor's result |
| `game.fn.TimeOfDay` | the current time of day of an act; ops 6 and 7 |
| `game.fn.TimeBasedStatValue` | the value of a packed by-time stat at that time of day; ops 6, 7 and property-price mode 4 |
| `game.var.FreeSkillCost` | when set, resource consumption is waived |
| `game.var.EffectCallbackTable` | the game's own effect-callback table (§2.6): 41 pointers of 8 bytes, entry `i` at index `i`; the forwarding entries call through it |
| `game.fn.default_allocator()` | the game allocator; effect records are allocated and freed through it (§2.6 "Fail closed") |
| `game.fn.SkillFlags(sk)` | the skill's flag word |
| `game.fn.StatListSkill(list)` | the skill object associated with a modifier list |
| `game.fn.RecalcUnitSkills(unit)` | recalculate the unit's full skill set after a class-skill or tab-skill change |
| `game.fn.RecalcSkillBonuses(unit)` | recalculate all skill bonuses on the unit |
| `game.fn.NotifyTimedStatExpiry(game, unit, stateId)` | notify clients of a timed-stat expiry or duration update |
| `game.fn.SendSkillSync(client, unit, skillId)` | resend a skill to the owning player's client after a server-side grant or removal |
| `game.fn.PushCooldownReport(vector, record)` | append a 16-byte cooldown record to the game's cooldown report vector |
| `game.fn.ReadLegacyItemStatGroup(reader, statId, version, dataCtx)` | read a legacy item-bitstream stat group starting at statId and return the decoded entries; handles the game-owned group membership, widths and slot arithmetic |
| `game.fn.DecodeLegacySkillWord(raw)` | extract skill id and level from a legacy packed skill word |
| `game.fn.DecodeLegacyTabWord(raw)` | extract tab index and level from a legacy packed tab word |
| `game.fn.DecodeLegacyEventWord(raw)` | extract layer and value from a legacy packed event word |
| `game.fn.DecodeLegacyChargeWord(raw, shift, mask)` | extract skill, level and charge value from a legacy packed charge word |

**Shorthand conventions.** `game.field.Skill.baseLevel(sk)` is written `sk.baseLevel`; `game.field.Skill.quantity(sk)` is `sk.quantity`; `game.field.Skill.row(sk)` is `sk.row`. Likewise `unit.type` for `game.field.Unit.type(unit)`, `unit.classId` for `game.field.Unit.classId(unit)`, `unit.id` for `game.field.Unit.id(unit)`, `unit.statList` for `game.field.Unit.statList(unit)`. `item.*` follows the same pattern for item units. `e.*` abbreviates `game.field.TimedStatEffect.*` fields. `g.dataCtx` abbreviates `game.field.Game.dataCtx(g)`, `g.frame` abbreviates `game.field.Game.frame(g)`. All other fields use the full `game.field.*` form.

`coreSourceTag` is a D2RLoader-owned string constant (a source-module identifier) passed to `game.fn.AddUnitSkill` and `game.fn.RemoveUnitSkill`. The corresponding line-number arguments are D2RLoader-defined integer constants.

The `game.const.Legacy*` names are a family prefix: each member (e.g. `LegacySkillBits`, `LegacyChargeBits[version]`) is a distinct game constant whose numeric value comes from the binding layer.

### 2.2 ItemStatCost row (neutral field names)

Fields accessed by this group via `game.field.ItemStatCost.*` (or via the shorthand `row.*`):

- `flags`: a four-byte dword. "The row is `Signed`" below means `flags & game.const.isc_flag_signed` is non-zero. The game image has no `Signed` field of its own; the bit stands in for it.
- `Damagerelated`, `queueChanged`, `fMin`, `fCallback`, `sendOther`, `clientRefresh`: bits of `flags`, tested with `game.const.isc_flag_damagerelated`, `isc_flag_queuechanged`, `isc_flag_fmin`, `isc_flag_fcallback`, `isc_flag_send_other` (include in monster sections) and `isc_flag_client_refresh` (refresh the unit after a received state stat)
- `valShift`, `minAccr`
- `keepZero`, `hasOpSource`, `hasOpInputs`, `recomputeOnChange`, `op`: one byte each
- `opStat[3]` and `dependents[64]`: 16-bit stat ids
- `opInputs[16]`: records of {opBase, stat (both 16-bit), op, param (both one byte)}; the record stride and field positions are supplied by the binding layer
- `priceMultiply`, `priceAdd`
- `priceMode`: 0 plain; 1, 2 and 3 skill-based; 4 two-field packed average
- `name`
- `itemEvent` (§8.2): non-negative when the stat links an effect-type event
- Save and send widths (`saveBits`, `valShift`, `sendBits` and `sendParamBits` are one byte each in the game image): `saveBits`, `saveAdd`, `saveParamBits`, `legacySaveBits`, `legacySaveAdd`, `sendBits`, `sendParamBits`

The numeric bit positions of every flag above are supplied by the binding layer.

**StatesRow fields** accessed by this group: `game.field.StatesRow.flags` (u8; bit `game.const.states_flag_nosend` marks a state that is never sent, §10.4), `game.field.StatesRow.onStartCallback` and `game.field.StatesRow.onEndCallback` (§6.2).

**Other game-field accessors** used by this group: `game.field.Unit.dataCtx`, `.act` (pointer, §1.4); `game.field.CharStatsRow.lifePerVit`, `.staminaPerVit`, `.manaPerMagic` (one byte each, §1.4); `game.field.Skill.bonusLevel` (i32, the stored bonus); `game.field.SkillRow.charClass` (i8), `.elemental` (u8, the element id); `game.field.SkillDescRow.tab` (i8); `game.field.unit.flags` (u32), `game.field.unit.flags2` (u32, with bitmask constants `game.const.UnitFlagClientFrozen` and `game.const.UnitFlagClientRefreshPending`); `game.field.SkillRow.calcA`, `.calcB`, `.lifeFloor`, `.lvlMana`, `.mana`, `.manaShift`, `.serverFunc`; `game.field.StatList.activeStates` (an inline array of u32 words, §10.4).

### 2.3 Stat list flag names

| Name | Meaning |
|---|---|
| `extended` | has fullStats |
| `tracked` | owner marker cleared by ClearWideTrackedStats |
| `trackedMarker` | on modifiers |
| `disabledOrRemoved` | |
| `timed` | |
| `callbackExpire` | |
| `inactive` | |
| `needsRecompute` | |
| `skipDamageRelated` | |
| `deathKeep` | union of three game bits; a list with any of them set survives death |
| `chargeHolder` | modifier list that holds an item's charged-skill entries (§9) |

### 2.4 Game constants

| Binding | Purpose |
|---|---|
| `game.const.UnitTypePlayer` | unit type: player |
| `game.const.UnitTypeMonster` | unit type: monster |
| `game.const.UnitTypeObject` | unit type: object |
| `game.const.UnitTypeMissile` | unit type: missile |
| `game.const.UnitTypeItem` | unit type: item |
| `game.const.UnitTypeMaxForStateSend` | highest unit type accepted by state-stat send |
| `game.const.InventoryTag` | inventory-tag value that identifies an item's own socket inventory |
| `game.const.ItemNotifyStackRefresh` | flag passed to `game.fn.ItemNotify` for a stack refresh |
| `game.const.DefaultLightColor` | default light colour when stat 90 is zero |
| `game.const.ItemTypeWeapon` | parent type id for weapons |
| `game.const.ItemTypeThrowable` | parent type id for throwable weapons |
| `game.const.StatListCreateCooldown` | flags for `CreateStatList` when making a cooldown list |
| `game.const.StatListCreateMonsterSection` | flags for `CreateStatList` when making a monster-section list |
| `game.const.states_flag_nosend` | the no-send bit of `StatesRow.flags` |
| `game.const.StateBitsetMaxWords` | maximum u32 words per inline state bitset in `StatList` |
| `game.const.StatListCreateTimed` | flags for `CreateStatList` when making a timed-state list (§6.2) |
| `game.const.MaxStackQuantity` | maximum representable stack quantity |
| `game.const.MonsterStatKey` | composite wide-stat key passed to `MonsterStatGate` by ord 1300 |
| `game.const.CooldownFrameDivisor` | D2RLoader constant: frame-to-seconds divisor for client cooldown display (§5.4) |
| `game.const.DamageFlagMissile` | DamageBlock flag: missile |
| `game.const.DamageFlagCritical` | DamageBlock flag: critical hit |
| `game.const.AddSkillLine97` | line-number argument for `AddUnitSkill` in the stat-97/107 handler |
| `game.const.RemoveSkillLine97` | line-number argument for `RemoveUnitSkill` in the stat-97/107 handler |
| `game.const.WideStatSectionMaxBytes` | byte-cursor threshold for the writer precondition |
| `game.const.WideStatSectionWriterMargin` | writer bit-length margin added to `WideStatSectionMaxBits` |
| `game.const.StatListFlagMonsterSection` | flag value identifying a monster-stat-section modifier list |
| `game.const.StatListFlagHasDamage` | stat-list flag set on a list that carries damage stats; attach marks the parent with `StatListFlagParentHasDamage` |
| `game.const.StatListFlagParentHasDamage` | stat-list flag set on a parent when a list with `StatListFlagHasDamage` is attached to it |
| `game.const.MirroredBladesAltMode` | mode value that selects the alternate calcA index in §6.1 |
| `game.const.ItemTypeSkipSkillPrice` | item-type value that causes AddWideItemSkillPrices to skip |
| `game.const.CostWaiverFlag` | flag argument for `game.fn.CostWaiverCheck` |
| `game.const.ItemQualityMagic` | item quality: magic |
| `game.const.ItemQualityRare` | item quality: rare |
| `game.const.ItemQualitySet` | item quality: set |
| `game.const.ItemQualityUnique` | item quality: unique |
| `game.const.ItemQualityCrafted` | item quality: crafted |
| `game.const.PlayerClassCount` | number of player classes |
| `game.const.UnitFlagPlayerClassMonster` | `unit.flags` bit of a monster that counts as a player class |
| `game.const.UnitFlagClientFrozen` | `unit.flags2` bit indicating client-side stat updates are frozen (§8.1) |
| `game.const.UnitFlagClientRefreshPending` | `unit.flags2` bit marking a pending client-side unit refresh (§8.1) |
| `game.const.EquippedBodyLocCount` | number of equipped body-location slots (body locations 0..count−1) |
| `game.const.RepairPriceKind` | kind argument for `game.fn.ItemRepairCost` |
| `game.const.EffectTypeImmediate` | effect type that triggers immediate invocation instead of registration |
| `game.const.CostWaiverSkillFunc` | serverFunc value that waives resource cost |
| `game.const.StateLifeForMana` | state id: life-for-mana mode |
| `game.const.SkillChargePending` | skill-flag bit: charge consumption pending |
| `game.const.CrushingBlowPlayerDivisor` | crushing-blow divisor for player defenders |
| `game.const.CrushingBlowHireDivisor` | crushing-blow divisor for hireling defenders |
| `game.const.CrushingBlowMonsterDivisor` | crushing-blow divisor for other defenders |
| `game.const.LegacyItemVersionLimit` | version threshold below which item data uses legacy encoding |
| `game.const.ItemStatIdBits` | bit width of a stat id in the game's native item format |
| `game.const.ItemStatTerminator` | terminator value in the game's native stat-id encoding |
| `game.const.LegacyGroupWidth[member]` | per-member bit widths for legacy stat groups below `game.const.LegacyGroupWidthVersion` |
| `game.const.LegacyGroupWidthVersion` | version below which legacy group widths apply |
| `game.const.LegacyResourceVersion` | version below which explicit life/mana entries follow stats 3 and 1 |
| `game.const.LegacyClassSkillBits` | bit width for legacy class-skill stats |
| `game.const.LegacyElementalBits` | bit width for legacy elemental stat |
| `game.const.LegacyStat134Version` | version below which stat 134 is encoded explicitly |
| `game.const.LegacyStat134Bits` | bit width of the legacy stat-134 field (read and discarded) |
| `game.const.LegacySkillBits` | bit width for legacy skill stats (107–109, 181–187) |
| `game.const.LegacyTabBits` | bit width for legacy tab stats (188–193) |
| `game.const.LegacyEventBits` | bit width for legacy event stats (195–203) |
| `game.const.LegacyChargeBits[version]` | bit width for legacy charge stats (204–213), by version |
| `game.const.LegacyClassSlotMap` | mapping from legacy stat id (83–87, 179, 180) to class-skill slot index |
| `game.const.MonsterSpawnPacketId` | packet id byte for monster-spawn packets |
| `game.const.MonsterSpawnMinLength` | minimum valid length of a monster-spawn packet |
| `game.const.MonsterSpawnMaxLength` | maximum valid length of a monster-spawn packet |
| `game.const.MonsterSpawnClassOffset` | byte offset of the monster class field in the spawn packet |
| `game.const.MonsterSpawnClassWidth` | byte width of the monster class field |
| `game.const.MonsterSpawnLengthOffset` | byte offset of the total-length field |
| `game.const.MonsterSpawnHeaderStart` | byte offset where the header begins |
| `game.const.WideStatSectionMaxBits` | bit-length cap for a wide stat section in the monster-spawn context |
| `game.const.WideStatSectionMaxRecords` | decode-buffer record limit for a wide stat run |

### 2.5 Fixed stat ids

| Stat id | Meaning |
|---|---|
| 6/7 | life / maxlife |
| 8/9 | mana / maxmana |
| 10/11 | stamina / maxstamina |
| 12 | level |
| 13 | experience |
| 14 | gold |
| 21/22 | one-hand min/max damage |
| 23/24 | two-hand min/max damage |
| 31 | defense |
| 70 | quantity |
| 72 | durability |
| 73 | maxdurability |
| 83 | class skills |
| 92 | level requirement bonus |
| 97 | oskill |
| 107 | single skill |
| 126 | elemental skills |
| 127 | all skills |
| 152 | indestructible |
| 172 | alignment |
| 185 | cooldown state |
| 188 | tab skills |
| 204 | charged skill |
| 254 | bonus max quantity |
| 348 | passive weapon block |
| 359 | skill cooldown |
| 363 | channeling tick |
| 367 | client monster stat |

Fixed states: 105 alignment, 134 skill bonus +2, 185 cooldown.

### 2.6 D2RLoader definitions

**Types owned by D2RLoader:**

| Type | Shape |
|---|---|
| `WideEntry` | 16-byte stat entry (§1.1) |
| `Vec<T>` | {data: T*, count: i64, capacity: i64}, 24 bytes. A negative capacity marks storage the array does not own (an inline buffer in the record that holds it); its low 63 bits are the size. Grows 1.5×, and by at least one element, into a block from the game allocator; the old block is freed only when owned. Raises `bad_alloc` on failure |
| `ParamBlock` | {first: i32, third: i32}: the source unit's type and id (`game.field.Unit.type`, `game.field.Unit.id`), or {6, −1} when there is no source unit |
| `PoisonBucket` | {sourceUnitId: i32, reserved: i32, entries: Vec\<WideEntry\>, inline: WideEntry[8]}, 160 bytes. `entries` starts in `inline` (not owned, size 8). The bucket array grows by half, and by at least one; a moved bucket keeps an owned block by pointer and copies inline entries into its own buffer |

The wide arrays sit inside game stat lists (`game.field.StatList.baseStats`, `.fullStats`, `.changedKeys`,
`.poisonSources`), and the game frees them, so every block they use comes from the game allocator returned by
`game.fn.default_allocator`: entry 1 of its table allocates `(bytes, 16)`, entry 4 frees. The C heap is never
used for them.

**Fail closed.** Registration checks `game.fn.default_allocator`, the four array fields, `game.field.StatList.flags`,
`game.field.Unit.statList` and `game.field.Unit.dataCtx`. If one is missing it logs, once:
"Wide stats are disabled: <name> is not bound. Stat values will not be stored or read." From then on every list
write is refused and every list read sees an empty array, so nothing is read from or written to an unbound offset.
While blocked, list flags read as 0 and are never written, a unit's stat list reads as null and its data context as 0, and attaching, detaching and writing aggregate entries do nothing. This holds for every export, not only the list writers: each one gets an empty scratch array of the right type,
writes into it are dropped, and the scratch keeps its block, so repeated writes do not leak.

**Unbound fields and functions.** Any other game field the bindings do not name resolves to a sentinel offset
outside every real object. Reading it gives zero, writing it is dropped, the address of an unbound array field is null (so the array reads as empty), and the first touch logs
"Wide stats: <name> is not bound. Reads of it give 0 and writes to it are dropped." Any unbound game function is
replaced by a stub of the same type that does nothing and returns zero, logging
"Wide stats: <name> is not bound. Calls to it do nothing and return 0." on its first call. Registration logs how
many fields and functions are unbound. Nothing is ever called through a null pointer or accessed at offset zero
because a binding is missing. A constant that divides (the crushing-blow divisors) is checked: zero gives no damage.

Array growth saturates at the largest block an element count and a byte size can both describe; a request past it
throws instead of wrapping to a small allocation. Searches return 64-bit positions.

| Vector | Check |
|---|---|
| V-WL-1 | `Vec` is 24 bytes with count at +8 and capacity at +16; `PoisonBucket` is 160 bytes |
| V-WL-2 | 1246 fills a not-owned two-entry buffer in place, then moves to a 3-entry block from the allocator (alignment 16) without freeing the buffer; the next growths are 4 and 6, and each frees the previous owned block |
| V-WL-3 | lookups search the whole 64-bit count |
| V-WL-4 | the changed-key set grows through the allocator and stays sorted |
| V-WL-5 | growing the bucket array keeps inline entries in each bucket's own buffer and moves owned blocks by pointer |
| V-WL-6 | with `game.field.StatList.baseStats` unbound, registration logs the name once and 1246 returns 0 without touching the list |
| V-WL-7 | an unbound field reads as zero, a write to it is dropped, the object is unchanged, and its name is logged once |
| V-WL-8 | an unbound function is a non-null stub: it returns zero or does nothing, and its name is logged once however often it is called |
| V-WL-9 | with the layout blocked, 1248 and 1251 leave the list unchanged, and the scratch key set keeps one block across uses |
| V-WL-10 | growth saturates at the element limit, a request past it throws, and `find` returns a 64-bit position |
| V-WL-11 | with `game.field.StatList.flags` or `game.field.Unit.statList` unbound, 1249, 1250, 1252, 1254 and 1255 leave the unit and every list unchanged |
| V-WL-12 | growing an array whose count is negative throws and allocates nothing |
| V-WL-13 | 1295 on a magic item with `game.field.ItemData.affixes` unbound returns the base item's requirement, leaves the item data unchanged, and logs the field once |

**Types owned by the game (accessed through bindings):**

| Type | Access pattern |
|---|---|
| `DamageBlock` | `game.field.DamageBlock.*` for each stat ↔ field pair |
| `Property` | `game.field.Property.param`, `.min`, `.max` |
| `TimedStatEffect` | `game.field.TimedStatEffect.unit`, `.source`, `.stateId`, `.skillId`, `.level`, `.duration`, `.statCount`, `.statIdAt(i)`, `.statValAt(i)` |
| `Visitor` | game interface; dispatch through `game.fn.VisitorVisit` |
| Cooldown report vector | game object; records appended via `game.fn.PushCooldownReport` |
| `StatRenderOut` | 16-byte optional count `game.field.StatRenderOut.count(out)` (u64) and `game.field.StatRenderOut.done(out)` (u8 "present"); size `game.const.StatRenderOutSize` |

**Thread-local state (D2RLoader-owned):**

| Name | Type | Purpose |
|---|---|---|
| `wideItemFormat` | u8 | set by the saves group's 1211 and 1212 for one item (saves.md §2); controls wide vs native stat-id widths in §9.1 |
| `itemReadFailed` | u8 | set to 1 when `readProps` returns false |
| `itemReadContext` | pointer | when non-null, its failure byte is set on read failure |

**Effect-callback table (41 entries).**
The compat core owns a table of 41 function pointers indexed by callback index (0..0x28); index 0 is null. `RegisterWideSkillEffect` (1308) takes the index from its seventh argument, not from the effect type, and looks the entry up in this table. An index above 0x28 (compared unsigned, so a negative index too) makes the registration return false without a lookup. The table is read-only.

Every callback has the shape `(game, event, unit, target, hit, u64 ownerParam, i32 a, i32 b, ParamBlock* params) → i32`. The game's own table has the same indices but takes `ownerParam` as an i32, so it is never handed out: it is reached only through `game.var.EffectCallbackTable`.

| Indices | Behaviour |
|---|---|
| 0 | null |
| 1–5, 22–27, 29, 32–40 (21 entries) | Forwarding: when `ownerParam` has a bit set above bit 31 the entry returns 0. Otherwise it calls the game's entry of the same index with `ownerParam` as an i32 and every other argument unchanged, and returns its result. A null game entry, or an unbound `game.var.EffectCallbackTable` (logged once), gives 0. |
| 6–21, 28, 30, 31 (19 entries) | Wide behaviour keyed by a wide `ownerParam`: stat id in bits 32–47, layer in bits 0–31. None is implemented yet; each returns 0 and logs once, and none calls the game. |

---

## 3. Read family (25 exports)

All of these exports return `int32` unless noted. `L` denotes the layer argument.

| Ord | Export | Signature | Behaviour |
|---|---|---|---|
| 1241 | ReadWideListStat | `(u8 dataCtx, StatList* list, u32 statId, u32 L)` | `base` + fMin |
| 1242 | ReadWideUnitBaseStat | `(Unit* u, u32 statId, u32 L)` | `base(u.statList)` + fMin |
| 1243 | ReadWideUnitStat | `(Unit* u, u32 statId, u32 L)` | `eff(u.statList)` + fMin |
| 1244 | ReadWideItemEventStat | same as 1243 | identical to 1243 |
| 1245 | FindWideUnitStat | `(Unit*, u32 statId, u32 L)` → `WideEntry*` | pointer to the effective entry, or null; no fMin |
| 1264 | ReadWideStatEntry | `(u8 dataCtx, StatList*, const WideEntry* e)` | e.value + fMin, statId taken from e.key |
| 1267 | ReadWideMaxDurability | `(Unit* item)` | if `base(73, 0)` after fMin is 0, return 0; else `eff(73, 0)` |
| 1268 | ReadWideMaxLife | `(Unit*)` | `eff(7, 0)` |
| 1269 | ReadWideMaxMana | `(Unit*)` | `eff(9, 0)` |
| 1270 | ReadWideMaxStamina | `(Unit*)` | `eff(11, 0)` |
| 1271 | ReadWideItemDefense | `(Unit*)` | `eff(31, 0)` |
| 1274 | ReadWidePoisonStat | `(PoisonBucket* b, u32 statId)` | value at key (statId, 0) in the bucket's vector; −1 when absent or b is null; statId < 65536 |
| 1275 | ReadWideUnitStatContribution | `(Unit*, u32 statId, u32 L)` | `eff − base`, both with fMin |
| 1276 | ReadWideUnitAlignment | `(Unit*)` | unit.type > `game.const.UnitTypeMonster` → 2. Else, if the list is extended and the state-105 modifier list exists: `eff(172, 0)` of that list, with fMin judged by its owner. Else 0. |
| 1277 | ReadWideUnitStatCallback | `(void* unused, Unit*, u32 statId)` | `ReadWideUnitStat(u, statId, 0)` |
| 1278 | ReadWideMaximumWeaponDamage | `(Unit*, bool twoHand)` | `eff(twoHand ? 24 : 22, 0)` |
| 1279 | ReadWideMinimumWeaponDamage | `(Unit*, bool twoHand)` | `eff(twoHand ? 23 : 21, 0)` |
| 1280 | ReadWideChannelingTick | `(u8 dataCtx, StatList*)` | `eff(363, 0)` |
| 1281 | ReadWideEffectiveStatZero | `(u8 dataCtx, StatList*, u32 statId)` | `eff(statId, 0)` + fMin; the game passes no layer, so the layer is fixed at 0 |
| 1282 | ReadWideEffectiveStat | `(u8 dataCtx, StatList*, u32 statId, u32 L)` | `eff` + fMin |
| 1314 | ReadWideMonsterTypeBonus | `(u8 dataCtx, Unit*, u32 statId, i32 monType)` | sum of the values of every entry of statId whose layer satisfies `game.fn.MonsterTypeIsA(dataCtx, layer, monType)` |
| 1272 | CopyWideBaseStats | `(StatList*, WideEntry* out, i32 max)` → i32 | copy the first `min(count, max)` base entries; return the number copied. Returns 0 if max ≤ 0 or a pointer is null. |
| 1273 | CopyWideListStat | `(StatList*, u32 statId, WideEntry* out, i32 max)` → i32 | copy the contiguous entries of statId (all layers, effective array), at most `max`; return the count |
| 1302 | VisitWideStatTableValue | `(void* ctx, const WideEntry* e)` → void | Format `"<name> "`, or `"<name> (<layer>) "` when layer ≠ 0, followed by `value >> valShift` (signed if the row has `Signed`, else unsigned). Emit through `game.fn.UiText` only when `game.fn.UiTextFilter(name)` accepts. |
| 1356 | AppendWideUnitStatContributions | `(Unit*, u32 statId, Vec<{i32 stateId, i32 value}>* out)` → void | For each modifier list with a nonzero `base(statId, 0)`, append {stateId, value}. |

**Test vectors**

| ID | Setup | Call | Expected |
|---|---|---|---|
| R1 | entries {(7,0)=320, (7,5)=1, (9,0)=50} | effective-read (7, 5) | 1 |
| R2 | as R1 | read (8, 0) | 0 |
| R3 | statId 32768 | any read | 0 |
| R4 | row(39) fMin, minAccr 2, valShift 8; extended list, player owner, value 1 | read (39, 0) | 512 |
| R5 | as R4 but monster owner | read | still 512 |
| R6 | as R4 but item owner | read | 1 |
| R7 | entries (204, 1) and (204, 9) | CopyWideListStat(204, out, 1) | 1, out = first entry |
| R8 | bucket {(57, 0)=40} | ReadWidePoisonStat(57) | 40 |
| R9 | as R8 | ReadWidePoisonStat(58) | −1 |
| R10 | stat 188 values: layers matching MonsterTypeIsA = {3: 10, 5: 7} | ReadWideMonsterTypeBonus(..., monType) | 17 |
| R11 | player unit, state 105 modifier list exists with (172, 0)=3 | ReadWideUnitAlignment | 3 |
| R12 | unit.type == game.const.UnitTypeObject | ReadWideUnitAlignment | 2 |
| R13 | entry at (107, 5) with value 3 | FindWideUnitStat(107, 5) | non-null WideEntry* with value 3 |
| R14 | entry (0, 0) = 7, row `name` = "strength", no valShift, `UiTextFilter` accepts | VisitWideStatTableValue | emits "strength 7" |
| R15 | entry (0, 5) = 7, same row | VisitWideStatTableValue | emits "strength (5) 7" |
| R16 | player with modifier lists: stateId 10 base(31,0)=5, stateId 20 base(31,0)=3 | AppendWideUnitStatContributions(unit, 31) | out = [{10, 5}, {20, 3}] |

## 4. Write / list family (22 exports)

| Ord | Export | Signature | Behaviour |
|---|---|---|---|
| 1246 | SetWideListStat | `(u8 dataCtx, StatList*, u32 statId, i32 value, u32 L)` → bool | `listSet`, source = none. Guards: statId ≥ 32768 or null list → false. An ItemStatCost row is not required: the base value is written even for a stat with no row. |
| 1247 | SetWideListStatFromSource | same as 1246 plus `Unit* source` → void | `listSet` with the given source; no row required |
| 1248 | AddWideListStat | `(u8 dataCtx, StatList*, u32 statId, i32 delta, u32 L)` → void | delta 0 → nothing. A negative delta on an extended list is vetoed by `BlockStatDecrease(statId, list.ownerType)`. Otherwise `listSet(base + delta)`; no row required. |
| 1249 | SetWideUnitStat | `(Unit*, u32 statId, i32 value, u32 L)` → bool | `unitSet`; no row required, but the changed-key gate (§1.5 step 6) needs one |
| 1250 | AddWideUnitStat | `(Unit*, u32 statId, i32 delta, u32 L)` → void | `unitAdd`; no row required |
| 1251 | ClearWideListStats | `(u8 dataCtx, StatList*)` → void | repeatedly `listSet` the first base entry to 0 until baseStats is empty (each removal propagates) |
| 1252 | ClearWideTrackedStats | `(Unit*)` → void | Clear `tracked` on the unit's list. If extended, find the first modifier with `trackedMarker` and clear all its stats as in 1251. |
| 1253 | ClampWideUnitResources | `(Unit*)` → void | Null unit or no stat list → nothing. For the pairs (10, 11), (8, 9), (6, 7) in that order: `cur = eff(cur, 0)`, `max = eff(max, 0)`, both with fMin; an absent entry reads 0. If `max − cur < 0` (signed compare), call `unitAdd(cur, layer 0, max − cur)`. A unit with a current value but no max entry is therefore clamped to 0. |
| 1254 | AttachWideStatList | `(Unit* parent, StatList*, bool active)` → void | `attach(list, parent.statList, parent, active)` with dataCtx from the parent |
| 1255 | DetachWideStatList | `(u8 dataCtx, StatList*)` → void | `detach` |
| 1256 | SuppressWideStateStats | `(Unit*, i32 stateId, bool suppress)` → bool | Find the modifier with that stateId. If its `disabledOrRemoved` bit ≠ suppress: detach, set the bit to suppress, attach (active), return true. Else return false. A missing list returns false. |
| 1257 | AttachWideUnitStats | `(Unit* parent, Unit* child, bool active)` → void | If child is an item in a weapon-swap slot, that is its body location (as a byte) is `game.const.EquippedBodyLocCount − 2` or `− 1`: detach the child's list. Any other body location, including 0 when `game.fn.ItemBodyLocation` is unbound, goes on to the next step. Else, if the child list's `list.unit` already equals parent: toggle the damage stats (§4.1) on the parent unit's list with `active` as the request, whatever list the child list sits under. Detach clears `list.unit`, so a detached list is not in this case and is attached again. Else attach to parent and set the child list's `list.unit = parent`. |
| 1258 | RemoveWideDeathStats | `(Unit*)` → void | Only when the unit's list is extended. Walk modifiers. Remove a modifier when it is not item-owned, has none of the `deathKeep` bits, is not extended, and `game.fn.StatePersistsOnDeath(unit, stateId)` is 0. To remove: detach, set `disabledOrRemoved`, `game.fn.FreeStatList`, then restart the walk from the head. |
| 1259 | ExpireWideUnitStats | `(Unit*, i32 frame, float elapsed)` → void | See §4.2 |
| 1260 | VisitWideUnitStats | `(Unit*, Visitor* v)` → void | Call `game.fn.VisitorVisit(v, entry)` for each effective entry in key order. When the visitor pointer carries a tag bit (the lowest bit set), the caller has requested automatic release: clear the tag, dispatch as normal, then return the result of `game.fn.ReleaseVisitor(v)`. |
| 1261 | RefreshWideTimeStats | `(Unit*, StatList* list)` → void | Target = list if extended, else list.parent; nothing unless the target is extended. Take the keys of `list`'s effective array (not the target's) whose row has `recomputeOnChange`. For each whose row has `hasOpSource` or `hasOpInputs` and `opStat[0]` ≠ none: if the key is absent from target.fullStats, write `aggregate(target, s, l)` there (§1.4.4, no source). |
| 1262 | RefreshWideTimeDependencies | `(Unit* owner, Unit* source)` → void | Requires owner.type ≤ `game.const.UnitTypeMonster`, an owner stat list, and an extended source stat list with full entries. For each of those entries whose row op is 6 or 7, and each `opStat` target up to the first none that has a row: write `aggregate(ownerList, t, 0)` to the owner's list (§1.4.4, source = owner). The targets are not run through `computeOp`. |
| 1263 | AddWideListStats | `(u8 dataCtx, StatList* dst, StatList* src)` → void | For each nonzero src base entry, `AddWideListStat(dst, s, value, l)` |
| 1265 | VisitWideQueuedStat | `(Unit*, void* ctx, u32 statId, Callback cb)` → void | If key (statId, 0) is in changedKeys and present in baseStats: `cb(unit, statId, value, ctx, 0)` |
| 1266 | VisitWideChangedStats | `(Unit*, void* ctx, Callback cb)` → void | For each changed key: `cb(unit, statId, base value or 0, ctx, 0)` |
| 1283 | PublishWideUnitDamageStats | `(Unit* unit, Unit* child)` → bool | §4.1, activate |
| 1284 | UnpublishWideUnitDamageStats | `(Unit* unit, Unit* child)` → bool | §4.1, deactivate |

### 4.1 Damage-stat toggle

- **Toggle.** On the unit's list, with the request as `active`: if `inactive` already matches the request, return false. Otherwise flip `inactive` and propagate only damage-related entries, adding values on activate and negating them on deactivate. Return true. No other check on `inactive` applies: only attach and detach skip damage entries of an inactive list.
- **1257.** When `list.unit` is the unit, always the toggle above, wherever the child list sits.
- **1283, 1284.** If `list.unit` is the unit, the toggle when the unit's list is extended (otherwise return false). If it is not, run the 1257 body with the request and return false.

### 4.2 Expiry

The walk covers the unit's modifier lists.

**frame == 0 (time mode).** For each `timed` modifier:
1. Subtract `elapsed` from its remaining time.
2. If remaining ≤ 0:
   - with `callbackExpire`: remove only when `expireCallback(listUnit, stateId, list)` returns true;
   - without it: remove.

**frame ≠ 0 (frame mode).** A modifier is due when remaining ≤ frame. A due modifier is removed when:
- it has `callbackExpire`, a callback and a unit: the callback's result is true;
- otherwise: its `timed` bit is set.

**In both modes:** extended lists are never removed. Remove = detach, mark, free.

**Test vectors**

| ID | Setup | Call | Expected |
|---|---|---|---|
| W1 | empty list | SetWideListStat(s=0, value=5, L=0) | true, base {(0,0)=5} |
| W2 | after W1 | repeat the same set | false |
| W3 | after W1 | value 0 | true, entry gone |
| W4 | | SetWideListStat(value 0) on an absent key | false, no insert |
| W5 | child list {(0,0)=5} attached to parent P | read P.full(0, 0) | 5. Detach → 0 |
| W6 | `BlockStatDecrease(31, 0)` true; player has 31 = 100 | SetWideUnitStat(31, 90) | false, unchanged |
| W7 | player 12 = 1 | AddWideUnitStat(12, +1) | gain record {u, 12, 1} pushed to the event hub's stat-gain queue; changedKeys gains (12, 0) if the row has `queueChanged` |
| W8 | life 500, maxlife 400 | ClampWideUnitResources | life 400 |
| W9 | modifier with damage stat 21 = 10, attached active to P | Unpublish | true, P.full(21) drops by 10. A second Unpublish → false |
| W10 | two timed modifiers with remaining 0.5 and 2.0 | Expire(frame 0, elapsed 1.0) | first removed, second has 1.0 |
| W11 | life 300, no maxlife entry | ClampWideUnitResources | life entry removed (0) |
| W12 | player, trackedMarker modifier with entries (31,0)=10, (21,0)=5 | ClearWideTrackedStats | both entries cleared; `tracked` cleared on unit's list |
| W13 | modifier with stateId 50, `disabledOrRemoved` = false; suppress = true | SuppressWideStateStats | true; modifier detached, bit set, reattached |
| W14 | player, 3 modifiers; first item-owned, second has `deathKeep`, third timed non-item no-persist | RemoveWideDeathStats | third removed; first two kept |
| W15 | player, effective entries in key order: (6,0)=100, (7,0)=200, (8,0)=50 | VisitWideUnitStats(visitor) | visitor called 3 times in order (6,0), (7,0), (8,0) |
| W16 | plain list L under extended parent P; L.base (0,0) = 5, P.base empty, P.fullStats lacks (0,0); row 0 has `recomputeOnChange`, `hasOpInputs` with no records, `opStat[0]` = 31; L is P's only modifier | RefreshWideTimeStats(unit, L) | P.full(0,0) = 5; (31,0) not recomputed |
| W17 | player owner; source's full stats hold (s,0) with row op 6 and `opStat` = {31, none}; `aggregate(owner list, 31, 0)` = 7 | RefreshWideTimeDependencies | owner list full (31,0) = 7; the targets and dependents of 31 are not recomputed |

## 5. Skills, cooldowns, masteries, requirements, prices (18 exports)

| Ord | Export | Signature | Behaviour |
|---|---|---|---|
| 1285 | ReadWideSkillLevel | `(Unit*, Skill* sk, i32 withBonus, bool storedBonusOnly)` → i32 | Null unit or skill → 0. `lvl = sk.baseLevel`. If withBonus and `game.fn.SkillOwnerItemId(sk) == −1`, add `ReadWideSkillBonusLevel(u, sk, storedBonusOnly)`. Clamp to [0, `game.fn.MaxSkillLevel(dataCtx, 0)`]. |
| 1286 | ReadWideSkillBonusLevel | `(Unit*, Skill* sk, bool storedBonusOnly)` → i32 | §5.1 |
| 1287 | SetWideSkillCooldown | `(Unit*, i32 expiryFrame, i32 skillId, ExpireCb cb)` → i32 | §5.2. Returns 0, 1 or 2. |
| 1288 | ExpireWideSkillCooldowns | `(Unit*, StatList* cd, i32 frame)` → i32 | §5.3 |
| 1317 | AppendWideClientCooldowns | `(u8 dataCtx, Unit*)` → void | §5.4 |
| 1318 | AppendWideServerCooldowns | `(u8 dataCtx, Unit*, i32 frame)` → void | §5.4 |
| 1289 | ReadWideWeaponMastery | `(Unit*, Unit* item, Skill*, i32 kind)` → i32 | §5.5 |
| 1290 | ReadWideThrowingMastery | `(Unit*, Unit* item, Skill*, i32 kind, i32* outMatched)` → i32 | §5.5, throwing variant |
| 1291 | ReadWidePassiveWeaponBonus | `(Unit*, u32 statId)` → i32 | statId < 65536. Sum the values of the statId entries where `game.fn.PassiveWeaponMatch(unit, ctxFlag, left, right, layer >> 14, layer & 16383)`. Left and right are the unit's hand items. |
| 1292 | ReadWidePassiveWeaponBlock | `(Unit*)` → i32 | Stat 348: start from the layer-0 value. For each layered entry (layer < 32768) whose item type matches the left or right weapon (`game.fn.ItemMatchesType`), take the maximum. |
| 1293 | IsWideItemRepairable | `(Unit* item)` → bool | §5.6 |
| 1294 | WideItemUsesDurability | `(Unit* item)` → bool | True when the items row has no `noDurability`, has `durability` > 0, `ReadWideMaxDurability(item) ≠ 0`, and `eff(152, 0) < 1`. |
| 1295 | ReadWideItemLevelRequirement | `(Unit* item, Unit* player or null)` → i32 | §5.7 |
| 1296 | AddWideItemSkillPrices | `(Unit* item, i32* outA, i32* outB, i32* outC, i32 divisor)` → void | §5.8 |
| 1297 | AddWideItemPropertyPrices | `(Unit* item, i32* outA, i32* outB, i32* outC, u32 divisor)` → void | §5.8 |
| 1325 | ReadWideChargeRepairCost | `(Unit* item, i32 multiplier)` → i32 | §5.9 |
| 1340 | ReadWideEquippedRepairCost | `(void* priceCtx, Unit* unit, i16 mode, i32 arg, void* cbCtx, AfterCb after)` → i32 | §5.9 |
| 1373 | CanAffordWideUsedSkill | `(Unit*)` → bool | §5.10 |

### 5.1 Skill bonus

Only the low byte of `storedBonusOnly` is defined.

1. Return 0 when the unit, the skill or `sk.row` is null, or skillId < 0 or out of range.
2. If `storedBonusOnly`, return `game.field.Skill.bonusLevel(sk)`.
3. Otherwise start from `game.field.Skill.bonusLevel(sk)` and add:
   - +2 if the unit has state 134;
   - `eff(127)`;
   - the class terms. A **class monster** is a monster whose `unit.flags` has `game.const.UnitFlagPlayerClassMonster`; its `class` is `game.fn.UnitPlayerClass(unit)`, any other unit's is `unit.classId`. The unit **has a player class** when class < `game.const.PlayerClassCount` and it is a player or a class monster. It is on its **own class** when it also has `class == sk.row.charClass`.
     - Own class: add `eff(83, class)`, plus `eff(188, class*8 + tab − 1)` when the skill-description row's tab ≠ 0.
     - Add `eff(97, skillId)`. Cap this term at 3 on the unit's own class, and for a unit without a player class when `sk.baseLevel > 0`. A player class that is not the skill's is not capped.
   - `eff(126, element)` when the skill row's element ≠ 0;
   - `eff(107, skillId)`.

A unit without a stat list has every `eff` term 0.

### 5.2 Set cooldown

1. Return 0 and do nothing when the unit is null, `expiryFrame == 0`, or the unit is not a player (type `game.const.UnitTypePlayer`).
2. Find the modifier with stateId 185 (`game.fn.FindStateList(unit, 185)`). If absent:
   - create it with `game.fn.CreateStatList(game.const.StatListCreateCooldown, expiryFrame, game.const.UnitTypePlayer, unit.id)`; on failure return 0 with no other effect;
   - set stateId 185 and `list.expireCallback = cb`;
   - attach it active.
   Result = 2.
3. Otherwise, take the minimum (fMin-applied) value over every base entry of that list (`INT32_MAX` when empty). Result = 1 when `expiryFrame < minimum`, else 0.
4. `game.fn.SetUnitState(unit, 185, on)`, then `listSet(list, 359, skillId) = expiryFrame`.
5. Return the result.

### 5.3 Expire cooldowns

1. If the list is non-null and `game.fn.UnitPendingRemoval(unit, type, class) == 0`:
   - remove every stat-359 entry with value ≤ frame, except keys with bit 47 set;
   - track the minimum of the remaining values.
2. If any entries remain: keep state 185 and return the minimum.
3. Otherwise: clear state 185 and return −1.

### 5.4 Cooldown report

Both exports append records to the game cooldown report vector (appended via `game.fn.PushCooldownReport`). Each record is 16 bytes:
- u8 kind = 1;
- 3 zero bytes;
- u32 skillId;
- i32 remaining;
- i32 reserved 0.

| Variant | `remaining` |
|---|---|
| Client | `(value − currentFrame) / game.const.CooldownFrameDivisor`, integer division |
| Server | `value − frame` |

The server variant updates an existing record for the same skill rather than appending.

### 5.5 Mastery

D2RLoader constant tables:

| Table | Stat ids by kind | Valid kinds |
|---|---|---|
| A | 0: 345, 1: 346, 2: 347, 3: 166, 4: 206, 5: 207, 6: 203 | 0–6 |
| B | 0: 342, 1: 343, 2: 344, 6: 203, 7: 209 | 0, 1, 2, 6, 7 |

**Selection rule:** ReadWideWeaponMastery (1289) uses Table A. ReadWideThrowingMastery (1290) uses Table B. Kind 6 maps to stat 203 in both tables.

Steps:
1. Look up the stat id from the export's table by kind; an out-of-range kind yields no entries.
2. Consider each entry of the chosen stat. Layer → (hand selector `layer >> 14`, item type `layer & 16383`).
3. An entry matches when the item satisfies:
   - `game.fn.IsWeapon(item)`;
   - `game.fn.ItemMatchesType(item, type)`;
   - the hand/town predicate (a game-side predicate that checks the hand selector against the item's body location and hand).
   For the throwing variant, the item type must additionally satisfy `game.fn.ItemTypeIs(dataCtx, type, game.const.ItemTypeThrowable)`.
4. Return the maximum matching value, or 0. The throwing variant writes 1 to `*outMatched` on any match.

### 5.6 Repairable

The item must be type `game.const.UnitTypeItem` with item data, and its quality flags must give the "repairable class" bit without the "excluded" bit (two game flag bits).

1. If any stat-204 entry has current < max → true.
2. Else, if the items row is in range and its item-type row has `repair`:
   - `game.fn.ItemIsSelfRepairing(item)` → true;
   - otherwise → `WideItemUsesDurability`.
3. Else → false.

### 5.7 Level requirement

Take the maximum over the following sources, then add the bonuses at the end.

**Affixes**
- Magic (`game.const.ItemQualityMagic`): the 2 affixes.
- Rare (`game.const.ItemQualityRare`) and crafted (`game.const.ItemQualityCrafted`): the 6 affixes.
- Rare and magic also use the auto-affix.
- Each affix contributes its `levelReq`, or its `classLevelReq` when the affix class equals `player.classId`.
- Crafted: also `10 + 3 × affixCount`, clamped to `game.fn.MaxCharLevel(dataCtx) − 1`.

**Rows**
- Set (`game.const.ItemQualitySet`) and unique (`game.const.ItemQualityUnique`) row `levelReq`. Unique is skipped when evaluated on the client for an unidentified item.
- Items row `levelReq`.

**Socketed children**
- Every item in the item's own inventory (inventory tag value `game.const.InventoryTag`), recursively.

**Skills**
- Each stat-107 skill → the skill's `reqLevel`.
- Each stat-97 skill → `reqLevel + 6`, unless its class (< `game.const.PlayerClassCount`) matches the player's class.

**Bonuses**
- Add `eff(92)`.
- With a player: add the kind-7 mastery percentage of the result.

The result is clamped to ≥ 0.

### 5.8 Prices

**AddWideItemSkillPrices**
1. Skip when the item-type row's value equals `game.const.ItemTypeSkipSkillPrice`.
2. For each stat-107 entry with skill `s` and level `n`:
   - a-term = `((row.costMult × a) >> 10 + row.costAdd) × (2n − 1)`;
   - b-term uses `>> 12`;
   - c-term matches a.
   When `a ≥ 65536`, divide before multiplying to avoid overflow.
3. Add `sum / divisor` to each of *outA, *outB, *outC.

**AddWideItemPropertyPrices**
1. Return without modifying `*outA`, `*outB` or `*outC` if `item`, `outA`, `outB` or `outC` is null, `divisor == 0`, or the item has no extended stat list.
2. Snapshot the initial `{*outA, *outB, *outC}` as `inA`, `inB`, `inC`. For each entry `(s, layer)` in the item's `fullStats`, skip when `s ≥ 32768`, the ItemStatCost row is missing, or `d = eff − base` (both with fMin on the item's own stat list) is 0.
3. Compute `v = d >> valShift` (arithmetic shift).
4. Choose a multiplier, addend and b-component scale by the row's `priceMode`:

| Mode | Multiplier / addend | Scale (`outB`) |
|---|---|---|
| 1, 2, 3 | from the skill row (`costMult` / `costAdd`) | 4096 |
| 0, ≥ 4 | `priceMultiply` / `priceAdd` | 1024 |

   - Mode 1: the skill id is the layer. Skip when skill id ≥ 32768 or the skill row is missing.
   - Modes 2 and 3: split the layer with the charge layer split. Skip on an invalid split, skill id ≥ 32768 or a missing skill row; `v` becomes `layer & mask` and the skill id `layer >> shift`.
   - Mode 4: decode `(min, max)` with `game.fn.TimeBasedStatValue(v, 0, 0, &period, &min, &max)` and replace `v` with `(min + max) / 2` rounded toward zero.
5. Accumulate into `sums[0..2]` with signed integer division truncating toward zero, testing `inA × v > 65535 && mult ≠ 0` once for all three components:
   - when true (divide before multiplying): `addend + (inA × v / 1024) × mult`, `addend + (inB × v / scaleB) × mult`, `addend + (inC × v / 1024) × mult`;
   - otherwise: `addend + (inA × v × mult) / 1024`, `addend + (inB × v × mult) / scaleB`, `addend + (inC × v × mult) / 1024`.
6. Add `static_cast<u32>(sums[k]) / divisor` (unsigned 32-bit division) in place to `*outA`, `*outB`, `*outC`.

### 5.9 Repair costs

**ReadWideChargeRepairCost.** For each stat-204 entry with current < max:
- split the layer into skill and level with the charge layer split; return 0 on an invalid split;
- add `((skillId + (level / 6) × 2 + 2) × multiplier × skill.costMult >> 10 + skill.costAdd) × missing / max`.

The stat-204 value packs `(max << 8) | current`.

**ReadWideEquippedRepairCost**
1. Requires a unit with an inventory. The export takes six arguments; any seventh stack slot is ignored, and no price callback is ever read from the caller.
2. For each body location 0..`game.const.EquippedBodyLocCount − 1`, take the equipped item. The item **needs service** when any of these holds:
   - **Durability:** it repairs (§5.6 class test), is type `game.const.UnitTypeItem`, its items row is durable and not indestructible-flagged, `WideItemUsesDurability`, `eff(152) < 1`, and `eff(72) ≠ maxdurability`.
   - **Quantity:** when the game is in a stackable-refill context, `eff(70) < min(itemsRow.maxStack + eff(254), game.const.MaxStackQuantity)`.
   - **Charges:** any stat-204 entry has current < max.
3. For each item that needs service: `total += game.fn.ItemRepairCost(unit, item, arg, cbCtx, (i32)mode, game.const.RepairPriceKind)` with `mode` sign-extended to a full i32, then `after(priceCtx, item, unit)` if `after` is non-null. `after` takes three arguments: the price context, the item, and the unit.
4. Return the total.

### 5.10 Can afford used skill

`CanAffordWideUsedSkill(unit)`:
1. Null unit → false. Non-player unit → true.
2. `sk = game.fn.UnitUsedSkill(unit)`; null → false.
3. **Item-granted skill.** If `game.fn.SkillOwnerItemId(sk) ≠ −1`: return `sk.quantity > 0`.
4. **Resource cost.** `row = sk.row`; null → false.
   - `lvl = max(1, game.fn.UnitSkillLevel(unit, sk, 1, 0))`.
   - `cost = (game.field.SkillRow.lvlMana(row) × (lvl − 1) + game.field.SkillRow.mana(row)) << game.field.SkillRow.manaShift(row)`.
   - If `game.field.SkillRow.serverFunc(row) == game.const.CostWaiverSkillFunc` and `game.fn.CostWaiverCheck(unit, game.const.CostWaiverFlag) ≠ 0` → true.
   - Pool: life (stat 6) when `game.fn.UnitHasState(unit, game.const.StateLifeForMana)`, else mana (stat 8).
   - Return `cost ≤ eff(pool, 0)` (fMin applied).

**Test vectors**

| ID | Setup | Call | Expected |
|---|---|---|---|
| S1 | skill baseLevel 5; stat 127 = 1; player class 1 matches; 83[1] = 2; tab 2 → 188[9] = 1; 97[skill] = 0; 107[skill] = 1 | bonus | 5 |
| S2 | as S1, the skill is not owned by an item | ReadWideSkillLevel(withBonus) | 10. With max level 20 and baseLevel 18 → 20 |
| S2a | as S2, but owned by an item (`sk.quantity` = −1) | ReadWideSkillLevel(withBonus) | baseLevel only |
| S2b | stored bonus 4, state 134, 127 = 2 | bonus; bonus(storedBonusOnly) | 8; 4 |
| S2c | 97 = 5 | own class; another class's player; non-player with baseLevel > 0; with baseLevel 0 | 3; 5; 3; 5 |
| S2d | 126[0] = 7, 126[2] = 1, element 2 | bonus | 1 |
| S2e | class monster counting as the skill's class; 83, 188 and 97 = 2, 1, 5 | bonus | 6 |
| S2f | null unit | ReadWideSkillLevel | 0 |
| S3 | no cooldown list | SetWideSkillCooldown(f = 500, skill 9) | returns 2; list (359, 9) = 500; state 185 on |
| S3b | after S3 | SetWideSkillCooldown(f = 400, skill 12) | returns 1; then f = 600 for skill 13 → 0 |
| S3c | monster unit, or f = 0 | SetWideSkillCooldown | returns 0; no list created |
| S4 | entries {9: 500, 12: 900}; UnitPendingRemoval == 0 | Expire(frame 600) | returns 900; 9 removed |
| S5 | as S4; UnitPendingRemoval == 0 | Expire(frame 1000) | −1; state off |
| S6 | client frame 100, entry 9 = 500 | AppendWideClientCooldowns | record {1, 9, 10, 0} |
| S7 | stat 204 at skill 5, level 3, value (20 << 8) \| 10; costMult 1024, costAdd 0; multiplier 1 | ReadWideChargeRepairCost | (5 + 0 + 2) × 1 × 1024 >> 10 = 7 → 7 × 10 / 20 = 3 |
| S8 | magic item, affix levelReqs 12 and 30; items row 5; stat 92 = 0 | ReadWideItemLevelRequirement | 30 |
| S9 | player, mana 100, skill row mana 10, lvlMana 2, manaShift 0, level 5 | CanAffordWideUsedSkill | cost 18 → true; with mana 17 → false |
| S10 | used skill granted by an item, quantity 0 | CanAffordWideUsedSkill | false |
| S11 | life 500 mana 0, unit has the life-for-mana state, cost 18 | CanAffordWideUsedSkill | true |
| S12 | weapon mastery kind 2, Table A stat 347; matching entry value 15, non-matching entry value 20 | ReadWideWeaponMastery | 15 |
| S13 | throwing mastery kind 7, Table B stat 209; matching throwable entry value 8 | ReadWideThrowingMastery | 8, *outMatched = 1 |
| S14 | passive weapon bonus stat 345; two entries match, values 10 and 7 | ReadWidePassiveWeaponBonus | 17 |
| S15 | price mode 0, priceMultiply 1024, priceAdd 0, `*outA = 100`, `*outB = 200`, `*outC = 300`, divisor 1; one entry with d = 10, valShift 0 | AddWideItemPropertyPrices | `*outA = 1100`, `*outB = 2200`, `*outC = 3300`; item header fields untouched; divisor 0, null pointer or non-extended stat list leaves outputs unchanged |
| S15b | price mode 4, priceMultiply 1024, priceAdd 0, `TimeBasedStatValue` yields min 6, max 14; `*outA = 100`, `*outB = 200`, `*outC = 300`, divisor 1 | AddWideItemPropertyPrices | v = (6 + 14) / 2 = 10; `*outA = 1100`, `*outB = 2200`, `*outC = 3300` (scale 1024 for all three) |
| S15c | modes 1, 2 and 3 with skill row costMult 2048, costAdd 20–40; overflow-split with `*outA = 70000`, `*outB = 500`, `*outC = 1000`, v = 1, mult 1024, add 10 | AddWideItemPropertyPrices | modes 1–3 use scale 4096 for `*outB` and 1024 for `*outA`/`*outC`; single overflow-split predicate on `*outA × v > 65535` divides before multiplying for all three components |
| S16 | item-type row value = `game.const.ItemTypeSkipSkillPrice` | AddWideItemSkillPrices | skipped, outA/B/C unchanged |
| S17 | item-type row value ≠ `game.const.ItemTypeSkipSkillPrice`; stat 107 entries: skill 5 level 2, costMult 512, costAdd 10; a = 100, divisor 2 | AddWideItemSkillPrices | a-term = ((512 × 100) >> 10 + 10) × (4 − 1) = (50 + 10) × 3 = 180; *outA += 180 / 2 = 90 |
| S18 | player, stat 348 layer-0 = 5; layer 1 value 10 matches left weapon; layer 2 value 3 matches right | ReadWidePassiveWeaponBlock | max(5, 10, 3) = 10 |
| S19 | body loc 0..12; item at loc 3 has eff(72)=50, maxdurability=100, WideItemUsesDurability true, eff(152)=0, repairable; `game.fn.ItemRepairCost` returns 25 for `game.const.RepairPriceKind` | ReadWideEquippedRepairCost | 25 |
| S19b | the same item; the export is called with a seventh stack argument that is a price callback, and `mode` = −3 | ReadWideEquippedRepairCost | 25; the seventh argument is never called; `game.fn.ItemRepairCost` sees `mode` = −3 as a full i32; `after` receives (priceCtx, item, unit); a null unit or inventory returns 0 |

## 6. Effects (9 exports)

**Effect record (D2RLoader-owned).** Allocated from the game allocator (`game.fn.default_allocator`: 0x40 bytes, alignment 16) and freed through it. Fields:
- `type` (u8);
- `state` (u8: bit 0 dispatching, bit 1 pending-delete);
- `kind` (i32);
- `ownerKey` (u64);
- `ownerParam` (u64);
- `a`, `b` (i32);
- `paramBlock`: ParamBlock, taken from the source unit passed to the registration (type and id), {6, −1} when there is none;
- `callback`;
- `prev`, `next`.

The records form a doubly-linked chain headed at `game.field.Unit.effects(unit)`. New records go at the head. With `game.field.Unit.effects` unbound (or the layout blocked), 1303 returns 0 and allocates nothing, and 1304 to 1307 find no records; the first touch logs "Wide stats: game.field.Unit.effects is not bound. Reads of it give 0 and writes to it are dropped." An allocation failure makes 1303 return 0.

| Ord | Export | Signature | Behaviour |
|---|---|---|---|
| 1303 | RegisterWideEffect | `(void* ctx, Unit*, u8 type, u64 ownerParam, i32 a, i32 b, void* owner, i32 kind, u64 key, Unit* srcUnit)` → bool | Requires unit and owner. Allocate and push, with `paramBlock` = {srcUnit type, srcUnit id}, or {6, −1} for a null `srcUnit`. The last argument is a unit pointer, not a two-dword block. Returns false on allocation failure. |
| 1304 | UnregisterWideEffects | `(void* ctx, Unit*, i32 kind, u64 key)` → void | For each matching record (kind and key): if it is dispatching, set pending-delete; else unlink and free it |
| 1305 | HasWideEffect | `(void* ctx, Unit*, i32 kind, u64 key, u64 ownerParam)` → bool | true if a record that is not pending-delete matches all three |
| 1306 | FreeWideEffects | `(void* ctx, Unit*)` → void | If no record is dispatching, free all of them and null the head; else do nothing |
| 1307 | DispatchWideEffects | `(Game* g, i32 event, Unit* unit, i64 arg4, void* arg5, void* hookHolder)` → i32 | §6.0 |
| 1308 | RegisterWideSkillEffect | `(void* ctx, Unit* unit, i32 type, u64 ownerParam, i32 a, i32 b, i32 cbIndex, i32 kind, u64 key, Unit* srcUnit)` → i32 | Arguments 5–8 are dwords; argument 4 is `ownerParam`; argument 7 is the effect-callback index. `cbIndex` above 0x28 (unsigned) → 0 with no lookup. `cb` is the entry of the effect-callback table (§2.6) at `cbIndex`; index 0 → 0. `type` is compared as a full i32: `game.const.EffectTypeImmediate` calls `cb(ctx, type, unit, srcUnit, 0u64, ownerParam, a, b, &paramBlock)` (`paramBlock` as for 1303) instead of registering, and returns the callback's i32 result; no unit is required. Any other type registers a record the way 1303 does (type truncated to u8, requires unit and cb) and returns 1. |
| 1309 | InvokeWideMirroredBladesEffect | `(Game* g, Unit** pUnit, i32* pSkillId, Unit** pAttacker, Unit** pDefender, u64* pStatKey, u64* pExtra, i32* pMode, i32* pArg, u64 flags, EffectCb* pCb)` → u64 | Pointer form of 1310: `cb = *pCb`. Return 0 when cb is null, or when cb is the core's own crushing-blow callback and `*pUnit` is null. Otherwise dereference every pointer argument and run §6.1 with the game context taken from `g`. `flags` is forwarded to the callback but not interpreted by this export. |
| 1310 | ApplyWideMirroredBladesEffect | `(Game* g, Unit* unit, i32 skillId, Unit* attacker, Unit* defender, u64 statKey, u64 extra, i32 mode, i32 arg, u64 flags, EffectCb cb)` → u64 | Null g → 0. Same guard on cb as 1309. Otherwise §6.1. `flags` is forwarded to the callback. |
| 1311 | ApplyWideTimedStatEffect | `(TimedStatEffect* e)` → i64 | Requires e, `e.unit` and `e.source`; `game.fn.UnitGame(e.source)` must be non-null; else 0. Otherwise §6.2. |

### 6.0 Event dispatch

The export replaces the game's unit-event dispatcher, so its arguments are the dispatcher's. `arg4` and `arg5` are passed through untouched.

Null unit or no records → 0. Walk the records from the head. For each record whose type equals `event` (compared as 32 bits) and that is not dispatching:
1. Set dispatching.
2. Without a hook object, call `callback(g, event, unit, arg4, arg5, u64 ownerParam, i32 a, i32 b, ParamBlock* params)`, where `params` points to a local copy of the record's `paramBlock` that is not written back.
3. With a hook object, call slot 1 of its vtable instead: `(self, Game**, i32* event, Unit**, i64* arg4, void** arg5, u64* ownerParam, i32* a, i32* b, ParamBlock* params, EffectCb* callback)`. Every pointer except `self` refers to a local copy. The record callback is not called by the export.
4. Read the record's `next` after the call, because the callback may unregister other records.
5. Clear dispatching. Free the record if it is pending-delete or `kind == 0` (one-shot).

Step 5 also runs when the call throws. The exception then leaves the export, and no further records are visited.

Return the last call's result, or 0.

**Hook holder.** `hookHolder` is an input that the export never writes. It is null, or points to a qword:
- bit 0 set: the hook object is the qword with bit 0 cleared; when that is null there is no hook;
- bit 0 clear: the hook object is the holder itself.

The game's callers own the holder and release any object in it after the call.

**Registration argument layout (1303, 1308).** The last argument is a unit pointer. The game reads the unit's type and id from it with its own getters (null gives {6, −1}); D2RCore reads the dwords at offsets 0 and 8 of the same unit. The previous two-dword `ParamBlock*` read offsets 0 and 4, which are the unit's type and class id. Arguments 5–8 of 1308 (`a`, `b`, `cbIndex`, `kind`) are 32-bit stack slots, and the 16 bytes after them are `key` and the unit pointer. The game's own call sites of this function never write the `key` slot, so a skill effect registered through 1308 carries a stale key; nothing should look one up by key. 1308 returns 1 for a registered record, where the game returns the new record's pointer; the game ignores the result. The forwarding entries of the effect-callback table need `game.var.EffectCallbackTable`; the other entries need no binding.

### 6.1 Mirrored Blades proc

Inputs: the forwarded argument set {unit, skillId, attacker, defender, mode, statKey, …} and the callback.
1. If `cb` is not the core's own crushing-blow callback, call `cb` with the forwarded arguments and return its result.
2. Otherwise require attacker and defender. `row = game.fn.SkillRow(g.dataCtx, skillId)`.
3. `chance = eff(attacker, statKey)` with fMin. If `chance ≤ 0` → 0.
4. Advance the attacker's seed with `game.fn.AdvanceUnitSeed(attacker)`. `roll = (u32)seed mod 100`.
5. Emit `game.fn.CombatTrace(g, attacker, defender, "ApplyMirroredBladesCrushingBlow")`.
6. If `roll < chance`: evaluate two terms with `game.fn.EvalSkillCalc(dataCtx, attacker, calcId, skillId, arg)` (the forwarded `arg` is the level) using `game.field.SkillRow.calcA[mode == game.const.MirroredBladesAltMode ? 1 : 0]` and `game.field.SkillRow.calcB`, pass them in the damage block to §7.3, and return its result. Else return 0.

### 6.2 Timed stat effect

**Fail closed.** With `game.const.StatListCreateTimed` unbound, 1311 returns 0 before it touches the unit or creates a list, and logs once: "Wide stats: Timed stat effects is disabled: game.const.StatListCreateTimed is not bound. Calls to it do nothing and return 0." A timed list built with flags 0 would never expire, so a silent default is worse than doing nothing.

1. `e.stateId` must be below the States row count, else 0.
2. Locate the state's existing modifier list on `e.unit` (`game.fn.FindStateList`, or `game.fn.FindStateListAlt` for states that `game.fn.StateUsesAltList(dataCtx, stateId)` marks).
3. When that list has the same stateId and skill, and `e.level` equals its level:
   - If `e.duration ≠ 0`, set its expiry to `e.duration + g.frame` with `game.fn.SetStatListExpiry(list, expiry)` and notify clients of the new expiry.
   - Return the existing list.
4. When a matching list exists but `e.level` is **higher** than the list's level: detach and free the old list, then fall through to step 6 (create a new list at the higher level).
5. When a matching list exists and `e.level` is **lower**: return 0 (the weaker effect does not replace the stronger one).
6. **New list.** Create with `game.fn.CreateStatList(game.const.StatListCreateTimed, e.duration + g.frame, e.unit.type, e.unit.id)`. On failure return 0. Set `list.stateId = e.stateId`, `list.skill` from the effect's source skill, `list.level = e.level`, and `list.expireCallback` from `game.field.StatesRow.onStartCallback(stateRow)` / `list.removeCallback` from `game.field.StatesRow.onEndCallback(stateRow)`. Populate the list's base entries: for `i` in `0 .. e.statCount − 1`, write `listSet(list, e.statIdAt(i), 0, e.statValAt(i))`. Attach active, `game.fn.SetUnitState(e.unit, e.stateId, 1)`, then `game.fn.NotifyTimedStatExpiry(g, e.unit, e.stateId)`. Return the new list.

**Test vectors**

| ID | Setup | Call | Expected |
|---|---|---|---|
| E1 | | register (kind 3, key 7), then HasWideEffect(3, 7, p) | true |
| E2 | after E1 | Unregister, then Has | false |
| E3 | | dispatch a kind-0 record | callback runs once; record freed |
| E4 | | Unregister from inside its own callback | record survives until the dispatch returns, then is freed |
| E5 | | FreeWideEffects during a dispatch | no-op |
| E6 | effect type = `game.const.EffectTypeImmediate` (stub value 14), callback index 3, source unit of type monster, id 77 | RegisterWideSkillEffect | callback invoked once with (ctx, 14, unit, srcUnit, 0, ownerParam, a, b, {monster, 77}); its result is returned; no record is registered; a null source unit gives {6, −1} |
| E7 | callback index 0x29 and −1; then index 0x28 with type 200 | RegisterWideSkillEffect | the first two return 0 with no lookup; index 0x28 registers a type-200 record, looked up by index not by type; a null callback returns 0 |
| E7b | ownerParam, key and source unit with unit id above 2³¹ and a different class id | RegisterWideSkillEffect | record holds each argument at its own width: type, kind, ownerParam, key, a, b, {unit type, unit id}, callback |
| E7c | RegisterWideEffect with a source unit whose class id differs from its id | RegisterWideEffect | paramBlock = {type, id}, not {type, class id} |
| E8 | existing state at level 5, incoming level 7, duration 100 | ApplyWideTimedStatEffect | old list freed; new list at level 7 with expiry = duration + frame |
| E9 | existing state at level 5, incoming level 3 | ApplyWideTimedStatEffect | 0, existing list unchanged |
| E10 | existing state at level 5, same skill, incoming level 5, duration 200 | ApplyWideTimedStatEffect | expiry updated, same list returned |
| E11 | unit with 3 entries: type 2 record A, type 2 record B (kind 0), type 3 record C | DispatchWideEffects(type=2) | A and B dispatched; B freed (kind 0 one-shot); C untouched; returns B's callback result |
| E12 | holder null, or a holder word of 1 | DispatchWideEffects | the record callback receives the nine arguments at full width; the holder is unchanged |
| E13 | hook object inline in the holder, or behind a tagged pointer | DispatchWideEffects | vtable slot 1 receives pointers to every callback argument and to the callback; the callback is not called; the holder is unchanged |
| E14 | a callback unregisters the following record | DispatchWideEffects | the unregistered record is not visited |
| E15 | a callback dispatches the same event again | DispatchWideEffects | the record is flagged dispatching during its call, so the nested dispatch skips it |
| E16 | the callback or the hook object throws | DispatchWideEffects | the record is no longer dispatching: it dispatches again, and FreeWideEffects frees it |
| E17 | the call throws on a record that is pending-delete or one-shot | DispatchWideEffects | the record is freed |
| E18 | a unit with a null stat list | RegisterWideEffect | 1; the record is on `Unit.effects` |
| E19 | the game allocator is a counting stand-in | RegisterWideEffect, then UnregisterWideEffects | one allocation of 0x40 bytes at alignment 16; one free through the allocator |
| E20 | the allocator fails | RegisterWideEffect | 0; the chain is unchanged |
| E21 | `game.field.Unit.effects` unbound | 1303 to 1307, twice each | 1303 returns 0 with no allocation; no callback runs; exactly one log line names the field |
| E22 | `game.const.StatListCreateTimed` unbound | ApplyWideTimedStatEffect, twice | 0; no list is created; one log line |
| E23 | one of `UnitTypePlayer`, `UnitTypeMonster`, `CrushingBlowPlayerDivisor`, `CrushingBlowMonsterDivisor` unbound | ApplyWideCrushingBlow, twice | 0; the defender's life is unchanged; one log line names the binding |

## 7. Combat and missile (4 exports)

| Ord | Export | Signature | Behaviour |
|---|---|---|---|
| 1298 | AssignWideMissileDamage | `(Unit* owner, Unit* missile, DamageBlock* d, i32 level)` → i32 | §7.1 |
| 1312 | ApplyWideCrushingBlow | `(Unit* attacker, void* unused, Unit* defender, DamageBlock* d)` → u64 | Null attacker, defender or d → 0. Otherwise §7.3. |
| 1313 | LogWideCrushingBlow | `(void* unused, Unit* attacker, Unit* defender, i32 divisor, i32 base, i32 resistPct, i32 dmg, bool fixedPoint)` → void | §7.2 |
| 1315 | CaptureWideStatSnapshot | `(Game* g, void* out, u64 selector)` → i32 | §7.4 |

### 7.1 Missile damage

Requires `missile.type == game.const.UnitTypeMissile`; otherwise return 0.

1. Set missile flag bits from `game.field.DamageBlock.flags(d)`: the missile bit (`game.const.DamageFlagMissile`) and the critical bit (`game.const.DamageFlagCritical`).
2. Set the missile stats, each at layer 0:
   - 12 = level;
   - 21, 22, 48, 49, 315;
   - 50–59, then 326.
3. If `game.field.DamageBlock.copyPoisonSources(d)`, copy the owner's poison buckets.
4. Set 332, 60–66, 316, 317, 315, 121, 122, 120, then 25 = 0.
5. Set the missile flag stats from the block's flag fields: 103 from `game.field.DamageBlock.blockOverride(d)`, 104 from `game.field.DamageBlock.thorns(d)`, 106 from `game.field.DamageBlock.lifeSteal(d)`, 141 from `game.field.DamageBlock.knockback(d)`.
6. Copy every stat-180 entry (all layers) from the owner to the missile.
7. Return 1.

Each set uses `listSet` with the corresponding `DamageBlock` field. The field ↔ stat pairing is part of the DamageBlock binding.

### 7.2 Crushing-blow log

1. Active only when `base ≠ 0` and the core debug level (a D2RLoader global set at initialisation, 0 = off, 1 = all, 2 = player only) is 1 or 2.
2. `dmgShown = fixedPoint ? dmg >> 8 : dmg`; `baseShown = fixedPoint ? base >> 8 : base`; `pct = divisor ≠ 0 ? 100 / divisor : 0`.
3. Line 1: `"CRUSH: <attacker> -> <defender> dmg=<dmgShown> (<pct>%)"`. When `resistPct ≠ 0`, append directly (no separator) `"[base=<baseShown> <100 − resistPct>% <tag> = <dmgShown>]"`; tag is `"(vuln)"` when `100 − resistPct > 100`, else `"(resist)"`.
4. Line 2: `"HP: <defender>: <life >> 8>/<maxlife >> 8><dead>"` from `eff(defender, 6)` and `eff(defender, 7)`; `<dead>` is `" [DEAD]"` when `life >> 8 < 1`.
5. A line is emitted when the debug level is 1, or when it is 2 and the line's unit (attacker for line 1, defender for line 2) is null or a player. Emitting appends to the core ring buffer (128 lines × 1023 characters; CR and LF become spaces; when full, the oldest line is overwritten) and calls `game.fn.Log("Combat", "D2Game/Debug", line)`.

### 7.3 Crushing blow

**Fail closed.** With `game.const.UnitTypePlayer`, `UnitTypeMonster`, `CrushingBlowPlayerDivisor` or `CrushingBlowMonsterDivisor` unbound, 1312 returns 0 without reading or writing the defender, and logs once: "Wide stats: Crushing blow is disabled: <name> is not bound. Calls to it do nothing and return 0." The compat routine is a simplification of the game's: it takes the monster divisor for hirelings and reads the resist from the damage block.

Contract: apply the crushing-blow life reduction for `d` to `defender` through `unitSet(defender, 6, …)` and log it through §7.2.

1. Only player (`game.const.UnitTypePlayer`) and monster (`game.const.UnitTypeMonster`) defenders are eligible; other types → 0.
2. Read the defender's current life: `hp = eff(defender, 6)`.
3. Choose the divisor by defender context: `game.const.CrushingBlowPlayerDivisor` for players, `game.const.CrushingBlowHireDivisor` for hirelings (determined by a game-side hireling predicate), `game.const.CrushingBlowMonsterDivisor` for other monsters.
4. `base = hp / divisor`. Read `resistPct = game.field.DamageBlock.physResist(d)`. Apply: `dmg = base − base × resistPct / 100`. When `game.field.DamageBlock.floorFlag(d)` is set and `dmg < 256`, set `dmg = 256` (the fixed-point minimum of 1).
5. `newLife = hp − dmg`. `unitSet(defender, 6, 0, newLife)`.
6. Log through §7.2: `LogWideCrushingBlow(null, attacker, defender, divisor, base, resistPct, dmg, true)`.
7. Return `dmg` (as u64).

### 7.4 Stat snapshot

`out` is the game's own serialiser object. The stats are written into it as labelled values through the game's
writer, and 1316 reads them back through the game's reader; the snapshot is never a buffer this core allocates or
frees. Until that writer and reader are bound, both exports fail closed:

1. 1315 returns 0 and leaves `out` untouched. It allocates nothing and calls nothing.
2. 1316 shows "Unable to read stat snapshot." through `game.fn.UiText` and reads neither argument.

**Test vectors**

| ID | Setup | Call | Expected |
|---|---|---|---|
| M1 | missile type, DamageBlock with level 5, stats 21=10, 22=20 | AssignWideMissileDamage | 1; missile stats set |
| M2 | non-missile unit | AssignWideMissileDamage | 0 |
| M3 | player defender hp 1024 (fixed-point), CrushingBlowPlayerDivisor = stub value 4, physResist 0, floorFlag off | ApplyWideCrushingBlow | base = 1024 / 4 = 256; dmg = 256 − 0 = 256; newLife = 1024 − 256 = 768; returns 256 |
| M4 | null attacker | ApplyWideCrushingBlow | 0 |
| M5 | debug level 0, base ≠ 0 | LogWideCrushingBlow | nothing emitted |
| M6 | debug level 2, attacker is monster, defender is monster | LogWideCrushingBlow | line 1 not emitted (level 2, non-player attacker); line 2 not emitted (non-player defender) |
| M7 | game with stats 6 = 100 and 7 = 200; `out` is a filled object | CaptureWideStatSnapshot | 0; `out` byte for byte unchanged |
| M8 | any `before` and `after` | DrawWideStatSnapshotComparison | one line, "Unable to read stat snapshot."; neither argument changed |
| M9 | null g | CaptureWideStatSnapshot | 0 |

## 8. Client and server notifications (5 exports)

| Ord | Export | Signature | Behaviour |
|---|---|---|---|
| 1299 | OnWideClientStatChanged | `StatChangedCb`: `(void* ctx, Unit* unit, Unit* source, u64 key, i32 oldValue, i32 newValue)` → void | §8.1 |
| 1300 | OnWideClientMonsterStatChanged | `StatChangedCb` | If `(key >> 32) & 0xFFFF == 367`, the unit is non-null and `game.fn.MonsterStatGate(unit, game.const.MonsterStatKey)` passes: return the result of `game.fn.SetClientMonsterValue(unit, game.fn.ConvertMonsterValue(newValue))`. Otherwise nothing. |
| 1301 | OnWideServerStatChanged | `StatChangedCb` | Null unit → nothing. Otherwise §8.2. |
| 1316 | DrawWideStatSnapshotComparison | `(void* ctx, void* before, void* after)` → void | §7.4: shows "Unable to read stat snapshot." through `game.fn.UiText` until the game's snapshot reader is bound. |
| 1319 | AppendWideItemStatReport | `(void* ctx, Unit* item, char* buf, size_t bufSize)` → bool | Finds the NUL terminator in `buf[0..bufSize)`. Returns false when there is none, or when any argument is null. Appends the item's stat report text (a human-readable listing of the item's wide-stat entries) starting at the found NUL, truncating to fit with NUL termination. Returns true when the entire report fit. |

### 8.1 Client stat changed

Let `s = (key >> 32) & 0xFFFF` and `l = (u32)key`. Null unit → nothing.

| s | Action |
|---|---|
| 89 | Return the result of `game.fn.ClientSetLightRadius(unit, newValue)`. |
| 90 | When unit.type ≤ `game.const.UnitTypeMonster` and `light = game.fn.ClientUnitLight(unit)` is non-null: `c = newValue ≠ 0 ? newValue : game.const.DefaultLightColor`; return the result of `game.fn.ClientSetLightColor(light, c >> 16, c >> 8)`. |
| 97, 107 | Players only, and `game.fn.SkillRow(dataCtx, l)` must exist. `sk = game.fn.FindUnitSkill(unit, l, −1)`. **newValue == 0:** when sk exists and `clamp(sk.baseLevel, 0, MaxSkillLevel) < 1`, compute `own = (unit.classId == row.charClass) ? eff(107, l) : 0` and `total = eff(97, l) + own`; when `total < 1`, `game.fn.RemoveUnitSkill(unit, l, coreSourceTag, game.const.RemoveSkillLine97)`. **newValue ≠ 0:** when sk is absent and (s == 97 or unit.classId == row.charClass), `game.fn.AddUnitSkill(unit, l, 0, 0, coreSourceTag, game.const.AddSkillLine97)`. `coreSourceTag` is a D2RLoader-owned string identifying the source module. |
| 203, 209 | When both `game.const.UnitFlagClientFrozen` and `game.const.UnitFlagClientRefreshPending` are non-zero, unless `game.field.unit.flags2(unit)` has `game.const.UnitFlagClientFrozen` set, set `game.const.UnitFlagClientRefreshPending` in `game.field.unit.flags2(unit)`. |
| 204 | Requires a non-null source (the item), a player unit and a valid charge split. `skillId = l >> shift`; its skill row must exist. `cur = eff(source, 204, l) & 255`. If `cur == 0`, or `game.fn.ItemOwner(source, 0) ≠ unit`: `charges = 0`, `remove = true`; else `charges = cur`, `remove = false`. Call `game.fn.SetItemGrantedSkill(unit, source.id, skillId, l & mask, charges, remove)`. |
| other | nothing |

### 8.2 Server stat changed

Let `s = (key >> 32) & 0xFFFF` and `l = (u32)key`.

**Item-event linkage.** When `game.field.ItemStatCost.itemEvent(row) ≥ 0` for the stat's row:
- `newValue == 0`: unlink and free every effect record of kind 2 whose key matches `source` (§6 rules; records being dispatched are only marked pending-delete).
- `newValue ≠ 0`: register a kind-2 effect for the event through the effect-type table (§2.6).

**Per-stat server reactions:**

| s | Action |
|---|---|
| 97, 107 | **Skill grant.** When `newValue` becomes positive and no skill exists for `l`: `game.fn.AddUnitSkill(unit, l, 0, 0, coreSourceTag, game.const.AddSkillLine97)`. When `newValue == 0` and no bonus remains (mirror of §8.1 logic): `game.fn.RemoveUnitSkill(unit, l, coreSourceTag, game.const.RemoveSkillLine97)`. After either, `game.fn.SendSkillSync(client, unit, l)`. |
| 98 | **State toggle.** When `(i32)l > 0`: `newValue ≠ 0` → `game.fn.SetUnitState(unit, (i32)l, 1)`; `newValue == 0` → `game.fn.SetUnitState(unit, (i32)l, 0)`. |
| 83, 188 | **Skill-set refresh.** `game.fn.RecalcUnitSkills(unit)` to reflect the changed class-skill or tab-skill bonus. |
| 126, 127 | **Skill-bonus refresh.** `game.fn.RecalcSkillBonuses(unit)` to reflect the changed all-skills or elemental-skills bonus. |
| 7, 9, 11 | **Current vital rescale.** When `oldValue != newValue` and `oldValue > 0`: read the current stat `c = s - 1` (6, 8 or 10) at layer 0 through the effective read with fMin; when it is positive, compute in f32 `scaled = f32(cur) * (f32(newValue) / f32(max(oldValue, 256)))`. The result is `trunc(scaled)` when `2 <= scaled < 2^31`, otherwise 1, then capped at `newValue`. Write it with unitSet(unit, c, 0, result), so the decrease veto, the change-queue rule and the stat-gain push apply. |
| other | No additional server reaction beyond the item-event linkage. |

## 9. Charges and item properties (11 exports)

The stat-204 encoding: `layer = (skillId << shift) | level`, using the charge layer split. `value = (max << 8) | current`, with current and max in 0..255.

| Ord | Export | Signature | Behaviour |
|---|---|---|---|
| 1320 | ReadWideItemProperties | `(Unit* item, StatList* list, BitReader* r, u32 version)` → bool | §9.1. The game treats false as an item read error. |
| 1321 | AssignWideChargedProperty | `PropertyFn`: `(u8 dataCtx, void* unused1, Unit* host, Unit* item, const Property* p, i32 unused2, i16 statId, i32 unused3, i32 unused4, i32 stateId, u32 listFlags)` → i32 | §9.2. Returns the charge maximum written, or 0. |
| 1322 | AssignWideChargedPropertyDirect | `(u8 dataCtx, void* unused1, Unit* host, Unit* item, const Property* p, i32 statId, i32 unused2, i32 stateId, u32 listFlags)` → bool | §9.2; returns `result > 0`. |
| 1323 | SetWideItemCharges | `(Unit* item, u32 skillId, u32 level, i32 current)` → bool | §9.3 |
| 1324 | FindWideItemCharges | `(Unit* item, u32 skillId, u32 level, u32* outCurrent, StatList** outList)` → bool | §9.3 |
| 1326 | HasWideItemCharges | `(Unit* item, bool* outAllFull)` → bool | Returns whether any stat-204 entry exists. `*outAllFull` = 1 unless some entry has current < max. |
| 1327 | AssignWideTriggeredProperty | `PropertyFn` (as 1321; unused2 is the set-mode flag) | §9.4; returns the chance written, or 0. |
| 1328 | ConsumeWideSkillResource | `(Game* g, Unit* unit, i32 skillId, i32 level)` → bool | §9.5. Null g → false. |
| 1329 | ClearWideDepletedItemSkill | `(Unit* unit)` → void | §9.5 |
| 1332 | RefillWideItemCharges | `(Game* g, Unit* unit, Unit* item)` → bool | §9.6. Null g → false. |
| 1341 | RenderWideItemStatList | `(u8 dataCtx, char* text, i32 capacity, Unit* unit, StatList* statList, i32 lineMode, i32* emitted, const PropertyRecord* props, StatRenderOut* out, u8 bullet)` → void | §9.7. Null `statList` → write the byte `game.field.StatRenderOut.done(out) = 0` when out is non-null, and return. Otherwise render every wide stat entry of the list as text lines through the game's own formatters. |

Shared rules for §9:
- **Charge split.** `shift = game.fn.ChargeLayerShift(dataCtx)`, `mask = game.fn.ChargeLayerMask(dataCtx)`; valid only when shift ∈ 1..8 and `mask == 2^shift − 1`. Every export that needs it returns its failure value on an invalid split.
- **Charge-holder search** `findCharges(item, skillId, level)`: requires item.type == `game.const.UnitTypeItem` and the item's list extended. Walk the item's modifier lists in chain order; consider lists flagged `chargeHolder` (§2.3). In each, look up key `(204, (skillId << shift) | (level & mask))` in baseStats (fMin judged by that list's owner). The first nonzero value wins → {value, list}. If none, recurse in order over the items in the item's own inventory (inventory tag `game.const.InventoryTag`); stop at the first non-item child.
- **Packet sender.** `send(client, item, statId, value, layer)` = SendWideItemStatUpdate(client, item, 1, statId, value, layer) (§10), skipped when client or item is null.

### 9.1 Read item properties

The export reads the thread-local `wideItemFormat` byte and calls `readProps(item, list, r, version, wideItemFormat)`. When it returns false: if r is non-null set `r.error = 1`; set the thread-local `itemReadFailed` byte to 1; if the thread-local item-read context is non-null, set its failure byte to 1. The export returns what `readProps` returned.

`readProps`:
1. False when item, r or list is null, item.type ≠ `game.const.UnitTypeItem`, r is in error, r's bit cursor ≥ 8, or the cursor is past the end.
2. Decoding runs twice over a copy of r: a validation pass, then an apply pass. The caller's reader position is committed only when the apply pass succeeds. Each pass succeeds only when it ends on the terminator.
3. **Modern items** (`version ≥ game.const.LegacyItemVersionLimit`):
   - statId width: 16 bits with terminator 65535 when `wideItemFormat` is set (D2RLoader format); otherwise `game.const.ItemStatIdBits` with terminator `game.const.ItemStatTerminator`.
   - Stop (fail) when statId > 32767, statId ≥ the ItemStatCost row count, or a statId 0 follows a statId 0.
   - **Value-only groups.** The modern path uses these stat-id groupings, which are public ItemStatCost table-index ranges used by D2RLoader's own wide-item codec: statIds 0–3 carry one value; statId 17 starts {17, 18}; 48 {48, 49}; 50 {50, 51}; 52 {52, 53}; 54 {54, 55, 56}; 57 {57, 58, 59}. The whole group must fit below the row count. Each member reads `row.saveBits` bits (≤ 32) and is written `listSet(list, (member, 0), raw − row.saveAdd)` without valShift. For group 17, before each member's write, run the weapon base fixup (below). After group 57, write `(326, 0) = 1`.
   - **Other stats.** Param width: 32 bits when `wideItemFormat` is set and `row.saveParamBits ≥ 1`, else `row.saveParamBits` (0 when < 1; > 32 fails). Read the param (the layer; masked to 16 bits unless wide), then `row.saveBits` bits (≤ 32). `value = (raw − row.saveAdd) << row.valShift` (valShift ≤ 31). `SetWideListStat(list, statId, value, layer)`.
4. **Legacy items** (`version < game.const.LegacyItemVersionLimit`): requires a valid charge split. statIds use `game.const.ItemStatIdBits` with `game.const.ItemStatTerminator`. The decoder starts from the item's current `(83, 0..7)` values as an 8-slot class-skill array (`slots[0..7]`). For each stat id read from the stream, `game.fn.ReadLegacyItemStatGroup(reader, statId, version, dataCtx)` handles the game-owned group membership (which stats form a group, which widths and adds apply, and the slot arithmetic for class-skill, tab, event and charge stats). It returns a set of `{statId, layer, value}` entries that the decoder writes with `listSet`; it also populates the decoder's local `slots[0..7]` buffer for class-skill stats so the end-of-stream rule can read `slots[0]` and `slots[1..4]`. The modern-format value-only groups (0–3, 17/18, 48–59, 57→326) and the weapon base fixup apply identically to the entries returned by the legacy decoder.
   - On the terminator: when `slots[0] > 0` and `slots[1..4]` all equal `slots[0]`, write `(83, 0..7) = 0` and `(127, 0) = slots[0]`.
5. **Weapon base fixup** (group 17, members 17 and 18): only for items whose type is a weapon (`game.fn.ItemTypeIs(dataCtx, itemTypeId, game.const.ItemTypeWeapon)`) and whose base Items row exists. For member 17 use (22, `maxDamage`), (24, `twoHandMaxDamage`), (160, `missileMaxDamage`); for 18 use (21, `minDamage`), (23, `twoHandMinDamage`), (159, `missileMinDamage`) (fields of `game.field.ItemsRow`; the missile pair only when the item type is throwable via `game.fn.ItemTypeIs(dataCtx, itemTypeId, game.const.ItemTypeThrowable)`). For each pair whose row value v ≠ 0 and `eff(item, stat) < v`: `unitSet(item, stat, v)`.

### 9.2 Charged property

1. Return 0 unless host-or-item is valid: item non-null and type `game.const.UnitTypeItem` with item data, p non-null, statId < 32768, `game.field.Property.param(p)` (the skill id) < 32768 with an existing skill row, and a valid charge split.
2. **Level** = `game.field.Property.max(p)`. When ≤ 0, let `req = game.fn.SkillReqLevel(dataCtx, skill)` and `ilvl = game.fn.ItemLevel(item)`, `d = ilvl − req`:
   - `max == 0`: `cap = game.fn.SkillMaxLevel(dataCtx, skill)`, or 20 when ≤ 0. Level = 1 when d ≤ −4, else `min(trunc(d / 4) + 1, cap)`.
   - `max < 0`: `span = 99 − req`, or 1 when that is < 2. `step = span / (−max)` (unsigned), or 1 when span < −max. Level = `max(trunc(d / step), 1)`.
3. **Max charges** = `game.field.Property.min(p)`. 0 → 5. Negative → `trunc(−level × min / 8) − min`. Clamp the non-zero cases to 1..255.
4. Advance the item seed: `r = game.fn.AdvanceItemSeed(item)`.
5. `host = host ?? item`. `list = game.fn.FindStateListFlagged(host, stateId, listFlags)`; when absent, create `game.fn.CreateStatList(listFlags, 0, game.const.UnitTypeItem, host.id)` (failure → 0), attach it active, and set its stateId.
6. `current = r mod (max − max / 8) + max / 8 + 1`. `SetWideListStat(list, statId, (max << 8) + current, (skill << shift) | (level & mask))`. Return max.

### 9.3 Set and find charges

**FindWideItemCharges.** Zero the outputs first. False when the item is null, `level ∉ 1..63`, skillId > 32767, item.type ≠ `game.const.UnitTypeItem`, the skill row is missing, or the split is invalid. Otherwise run `findCharges`; on success write `*outCurrent = value & 255` and `*outList = list`, and return true.

**SetWideItemCharges.** False when the item is null, skillId > 32767, item.type ≠ `game.const.UnitTypeItem` or the split is invalid; there is no level range check. Run `findCharges`. At the first nonzero value: `max = value >> 8` must be 1..255, else return false and stop. `new = (value & ~255) + clamp(current, 0, max)`; when 0 return false. `listSet(list, key, new, source = item)` and return true, even when unchanged.

### 9.4 Triggered property

As §9.2 steps 1–2 and 5, with these differences:
- `chance = game.field.Property.min(p) > 0 ? game.field.Property.min(p) : 5`. statId must be below the ItemStatCost row count. `value = chance << row(statId).valShift`. Layer as §9.2.
- **Add mode** (set-mode flag == 0): `AddWideListStat(list, statId, value, layer)`. When statId is 58, also write `(326, 0)` = existing raw base value + 1, or 1 when absent.
- **Set mode** (set-mode flag ≠ 0): `listSet(list, (statId, layer), value)`. When statId is 58 and `(326, 0)` (fMin applied) is 0 or absent, write `(326, 0) = 1`.
- Return chance (or 0 on a guard failure).

### 9.5 Consume and clear

**ConsumeWideSkillResource(g, unit, skillId, level).** Null unit → false.
1. **Charges first.** If unit is a player, `sk = game.fn.UnitUsedSkill(unit)` exists, `game.fn.SkillId(sk) == skillId` and `guid = game.fn.SkillOwnerItemId(sk) ≠ −1`: `item = game.fn.FindServerUnit(g, game.const.UnitTypeItem, guid)`; null → false. `lvl = clamp(sk.baseLevel, 0, MaxSkillLevel)`. Decrement (below) with `client = game.fn.UnitClient(unit)` and return its result.
2. **Resource.** `cost = game.fn.SkillManaCost(g.dataCtx, skillId, level)`; `cost < 1` → false. Non-players → true. Players with `game.fn.UnitHasState(unit, game.const.StateLifeForMana)` → the life path (below). Otherwise `eff(8) < cost` → false; unless `game.var.FreeSkillCost` is set, `unitAdd(unit, 8, 0, −cost)`; → true.
3. **Decrement** (item, skillId, lvl, client): `findCharges` must yield current ≥ 1 and a valid split. Re-read the value (fMin): `max = value >> 8` must be 1..255. `new = (value & ~255) + clamp(current − 1, 0, max)`; 0 → false. `listSet(list, key, new, source = item)`, then `send(client, item, 204, new, layer)` → true.
4. **Life path:** `list = game.fn.FindStateList(unit, game.const.StateLifeForMana)`; null → false. `src = game.fn.StatListSkill(list)`. If `cost ≤ eff(6)`: `unitAdd(unit, 6, 0, −cost)`; `floor = game.field.SkillRow.lifeFloor(src) << 8` (0 when no row); when `eff(6) < floor`, remove the state list (below) → true. Else remove the state list, `unitSet(unit, 6, 0, 256)` → false. Remove = (only when the list is not extended) detach, set `disabledOrRemoved`, `game.fn.FreeStatList`.

**ClearWideDepletedItemSkill(unit).** Null unit or no used skill → nothing. `flags = game.fn.SkillFlags(sk)`; nothing unless `game.const.SkillChargePending` is set. If `guid == −1`, clear the flag and return. Otherwise `lvl = clamp(sk.baseLevel, 0, MaxSkillLevel)`, `item = game.fn.FindServerUnit(game.fn.UnitGame(unit), game.const.UnitTypeItem, guid)`, and `FindWideItemCharges(item, game.fn.SkillId(sk), lvl, &cur, &list)`. Clear the flag in every case. When found and `cur < 1`, call `game.fn.SetItemGrantedSkill(unit, guid, game.fn.SkillId(sk), lvl, 0, true)`.

### 9.6 Refill

1. item.type must be `game.const.UnitTypeItem`, else false. `client = unit is a player ? game.fn.UnitClient(unit) : null`. Valid split required.
2. Snapshot the contiguous stat-204 entries of the item's own fullStats (extended list required).
3. For each snapshot entry with `current < max`: `SetWideItemCharges(item, layer >> shift, layer & mask, max)`; mark result true; `send(client, item, 204, (value & ~255) | max, layer)`.
4. Return the result (true when anything was refilled).

**Test vectors**

| ID | Setup | Call | Expected |
|---|---|---|---|
| C1 | shift 6, mask 63; skill 54 level 9 → layer 3465; value (15 << 8) \| 3 | HasWideItemCharges | true, outAllFull 0 |
| C2 | as C1 | RefillWideItemCharges | value (15 << 8) \| 15 |
| C3 | as C2 | HasWideItemCharges | true, outAllFull 1 |
| C4 | shift 9 | any charge op | treated as an invalid split (no-op or 0) |
| C5 | as C1, charge-holder list carries the entry | FindWideItemCharges(54, 9) | true, outCurrent 3, outList = that list |
| C6 | as C1 | FindWideItemCharges(54, 0) or (54, 64) | false, outputs zeroed |
| C7 | as C1 | SetWideItemCharges(54, 9, 40) | true, value (15 << 8) \| 15 |
| C8 | as C1, player used skill 54 granted by this item, base level 9 | ConsumeWideSkillResource(g, unit, 54, 9) | true, value (15 << 8) \| 2; one packet {204, value, layer 3465, flag 1} to the player's client |
| C9 | as C8 with current 0 | ConsumeWideSkillResource | false, nothing sent |
| C10 | player, not item skill, mana cost 10, mana 25 | ConsumeWideSkillResource | true, mana 15; with mana 5 → false |
| C11 | property {param 54, min 0, max 9}; `game.fn.AdvanceItemSeed(item)` returns 42 (stubbed) | AssignWideChargedProperty | max = 5; current = 42 mod (5 − 0) + 0 + 1 = 42 mod 5 + 1 = 3; value = (5 << 8) \| 3 = 1283; returns 5 |
| C12 | property {param 54, min −8, max 4} | AssignWideChargedProperty | max = 4 + 8 = 12 |
| C13 | wide property stream, wideItemFormat set: stat 204 (16 bits), param 32 bits = 3465, value bits per row; then 65535 | ReadWideItemProperties | true; (204, 3465) written; reader committed |
| C14 | as C13 without the terminator | ReadWideItemProperties | false; list unchanged; r.error = 1; reader not advanced |
| C15 | null item | RenderWideItemStatList | the one byte out.done = 0; its neighbours are unchanged |
| C16 | item with stat-204 entries; player, used skill 54 granted by item, base level 9, charge pending flag set, current 0 | ClearWideDepletedItemSkill | flag cleared; SetItemGrantedSkill called with remove=true |
| C17 | property {param 10, min 5}, set-mode flag 0, statId < row count, valShift 3 | AssignWideTriggeredProperty | chance = 5; value = 5 << 3 = 40; AddWideListStat(list, statId, 40, layer); returns 5 |
| C18 | item with stat report "str 10\nlife 50"; buf = "prefix\\0padding", size 30 | AppendWideItemStatReport | buf = "prefix\\0str 10\\nlife 50\\0"; returns true |
| C19 | null buf | AppendWideItemStatReport | false |

### 9.7 Item stat line renderer

The export replaces the game's item stat-line routine so that the wide stat entries of the list, not the game's own per-stat collection, supply the values. Everything after a value is found (property matching, formatting, separators) is the game's own logic, called in the game's own order. The renderer is one function with nested loops; it does not recurse and none of its callees call back into it.

**Arguments.** `dataCtx` selects the data tables. `text` and `capacity` are the output buffer and its size. `unit` is the item; `statList` is its stat list. `lineMode` nonzero gives every line a trailing newline token; zero joins lines with separators. `emitted` points at a flag that is read and set to 1 once a line has been written. `props` is an optional array of property records, and `out` holds how many records it has (`count`, valid when `done` is set). `bullet` prefixes each line with the bullet token.

**Bindings used.** `game.fn.get_data_tables`, `game.fn.ItemStatCostRow`, `game.fn.ItemPropertyRangeCollect(unit, statList, rangeTable, props, optCount)`, `game.fn.LookupStringByName(&{ptr, len})`, `game.fn.StringAppendBounded(dst, cap, src)`, `game.fn.PropertyAssignsStat(dataCtx, propId, statId)`, `game.fn.PropertyFunction(dataCtx, propId)`, `game.fn.FormatGroupedRangeLine(rangeTable, statId, text, cap, bullet)`, `game.fn.FormatStatPairLine(unit, statList, statId, layer, a, b, line, kind)`, `game.fn.ScaleStatDisplayValue(unit, statId, value, row, opt, 0)`, `game.fn.StatGroupCheck(unit, statList, statId, scaled, row, &last)`, `game.fn.FormatStatLine(unit, row, scaled, layer, grouped, line, kind)`. Fields: the wide arrays `StatList.baseStats` and `StatList.fullStats` (§1.1 layout), `data_tables.stat_order`, `.stat_order_count`, `.itemstatcost_count`, `.layer_shift_word`, `StatPropertyRecord.id/.match/.min/.max`, `StatRenderOut.count/.done`. Constants: `StatRenderOutSize`, `StatRangeTableSize`, `StatPropertyRecordSize`, `StatListFlagExtended`. The stat reads use §3 `read_with_fmin` (base values). Registration checks every binding above, and the layout bindings of §2, once: when any is missing the export draws nothing and reads no stat list. It still clears `out.done` first when `out` is non-null.

**Algorithm.**
1. `out` null: return. Copy the 16-byte `out` to a local `optCopy`; `hasProps = props != null && optCopy.done`; then **clear `out.done`**. This happens before any other check, so the caller always sees the byte cleared.
2. Return (no output) when `unit`, `statList`, `text` or `emitted` is null, or `capacity ≤ 0`. `tables = get_data_tables(dataCtx)`; null: return.
3. `ItemPropertyRangeCollect(unit, statList, rangeTable, props, &optCopy)` with a zeroed range table. Its table is opaque here; it is handed back to the grouped-range hook.
4. Look up, in this order, the strings `newline`, `KeyComma` and `space`; when `bullet` is set also `ChroniclePropertyGroupListBullet` (otherwise the bullet token is empty). A missing string is empty.
5. `span = statList.flags has StatListFlagExtended ? fullStats : baseStats`. Walk the data tables' stat order list (i16 ids). A zero count returns here. Skip an id that is negative or `≥ itemstatcost_count`. Find the first span entry with key `≥ id << 32` (an empty or negative-count span finds nothing) and visit entries while `(u16)(key >> 32) == id`. For each entry, `layer = (u32)key`, `value` = the entry's i32; skip `value == 0`.
6. **Match.** `!hasProps`: `a = b = 0`, `kind = 4`, found. `hasProps` with a zero record count: not found. Otherwise `shifted = (i32)layer >> (layer_shift_word & 31)`, and the records are scanned in order; a record is skipped when its `id > 32767`, when `PropertyAssignsStat` is false, or when `PropertyFunction` is negative. With `k` the function: `k == 6` needs `match == shifted`, and gives `a = b = 0` when `max != 0`, else `a = min, b = max`; `k == 5` needs `match == (i32)layer` and gives `a = min, b = max`; `k` in 2..4 gives `a = b = 0`; any other `k` gives `a = min, b = max`. The first record that matches ends the scan (found, `kind = k`).
7. **Grouped-range hook.** For every entry that passed step 5 (found or not) call `FormatGroupedRangeLine(rangeTable, id, text, capacity, bullet)`. A nonzero result, or not found: next entry.
8. **Format.** Zero a 256-byte line. If `a != b`: `FormatStatPairLine(.., a, b, line, kind)`. If that did not format and `kind == 1`: `FormatStatPairLine(.., value, value, line, 1)`. If still unformatted: when `a != b` next entry; else `row = ItemStatCostRow(dataCtx, id)` (null: next entry), `scaled = ScaleStatDisplayValue(unit, id, value, row, &zeroQword, 0)`, `last = 1`, `grouped = StatGroupCheck(unit, statList, id, scaled, row, &last)`; `grouped != 0 && last == 0` is skipped (a later group member prints it); `FormatStatLine(unit, row, scaled, layer, grouped != 0, line, kind)` must return nonzero.
9. **Folded damage.** Stat 24 is skipped when the base value of stat 22 is nonzero, and stat 23 when the base value of stat 21 is nonzero.
10. **Emit.** `lineMode`: append the newline token to `line`. Otherwise, when `*emitted != 0`, append the comma and then the space token to `text`. With `bullet`, append the bullet token to `text`. Set `*emitted = 1` and append `line` to `text`. Text appends use the caller's `capacity`; the line append uses 256.

**Test vectors** (the render tests, `test_render.cpp`; every game function is a fake that logs its arguments, so each vector checks call order and arguments)

| ID | Setup | Expected |
|---|---|---|
| P1–P7 | one plain stat; inline, joined, line mode, bullet, missing bullet string, small capacity, data selector 200 | exact call order of §9.7 steps 3–10, separators and token order, capacity and data selector forwarded to every call |
| M1–M2 | records given but `done` clear or no array; records enabled with zero count | plain path; not found (grouped hook only) |
| M3–M8 | kinds 5 (match and mismatch), 6 (hit, `max != 0`, top-bit layer, shift mask), 2..4, 0/1/7/9, equal range ends | arguments to the pair formatter and the plain path as in step 6 |
| M9 | kind 1: retry succeeds; equal ends with retry failing; unequal ends with both failing; first attempt succeeding | step 8 attempts, in order, with no extra calls |
| M10 | records with an id past 32767, a non-assigning id, a negative kind, a layer mismatch, then a match | the scan order of step 6; records after the match are not consulted |
| F1–F4 | grouped-range hook handles a stat; group check (flag and deferral); missing row; failing line; stats 23/24 with and without the primary stat | steps 7–9 |
| W1 | one stat over layers `0`, `2` (value 0), 2147483649 (value `INT32_MIN`), 4294967295 | zero skipped; layers and values pass through as unsigned/32-bit |
| W2 | order list with `-1`, `-32768`, count, count + 1, count − 1 | ids outside `0 ≤ id < count` skipped without a call |
| W3–W6 | extended flag; empty and negative-count span; a stat in the middle of 39; zero order count | second vector only with the flag; nothing found; search finds the run; return after the token lookups |
| G1–G4 | null unit, list, text, emitted, capacity 0 and −4; null tables; null out; a missing or oversized binding | `out.done` cleared and its neighbours unchanged (null out excepted); no callee runs, except the table lookup; nothing drawn |

## 10. Wire formats (9 exports)

All bit fields are written least-significant-first through `game.fn.BitWriter`.

### 10.1 Item stat update packet (D2RLoader format)

| Bytes | Content |
|---|---|
| 0 | id 62 (`'>'`) |
| 1 | total length in bytes, 2..32 |
| 2+ | bit stream |

The bit stream, in order:
1. **varuint** `unitId`;
2. `flag`: 1 bit;
3. `statId`: 16 bits, must be < 32768;
4. **varuint** `value`;
5. `layer`: 32 bits;
6. padding to a byte boundary, with zero bits.

The **varuint** encoding:
- 1 bit "> 255". If 0, 8 bits follow.
- If 1, a further 1 bit "> 65535". 0 → 16 bits follow; 1 → 32 bits follow.

| Ord | Export | Signature | Behaviour |
|---|---|---|---|
| 1330 | SendWideItemStatUpdate | `(Client* c, Unit* item, u8 flag, u32 statId, i32 value, u32 layer)` → i32 | Null c or item → 0. Encode with unitId = item.id into a 32-byte buffer. On encode failure → 0. Else return `game.fn.send_to_client(c, buf, len)`. |
| 1331 | AssignAndSendWideItemStatUpdate | `(Unit* item, Client* c, bool flag, u32 statId, i32 value, u32 layer)` → i32 | Requires item.type == `game.const.UnitTypeItem` and statId < 32768, else 0. `unitSet(item, statId, layer, value)`. Then, if c is non-null, encode and send as in 1330. |
| 1333 | ReceiveWideItemStatPacket | `(const u8* pkt)` → void | Null → ignore. Length = pkt[1]. Decode strictly (§10.2), then apply (§10.3). |

### 10.2 Strict decode

The decoder rejects the packet when any of these holds:
- the length is outside 2..32;
- byte 0 ≠ 62, or byte 1 ≠ the length;
- a bit read overruns;
- statId > 32767;
- more than 7 bits are left over;
- the leftover bits are nonzero.

### 10.3 Apply

1. statId must be < 32768.
2. `item = game.fn.FindUnit(unitId, game.const.UnitTypeItem)`. A missing item → reject.
3. **statId 204:** requires a current client and a valid charge split. skillId = `layer >> shift` must be < 32768. Call SetWideItemCharges(item, skillId, `layer & mask`, value byte) and return its result.
4. **Otherwise**, if flag is 1: `unitSet(item, statId, layer, value)`.
5. Then, if a current client exists:
   - statId 72 with flag set: call `game.fn.ItemAppearanceChanged(item)` only if the broken state (durability < 1) changed;
   - statId 70 with value > 0 and the item's "stack notify" flag: call `game.fn.ItemNotify(item, game.const.ItemNotifyStackRefresh, 0)`;
   - any other stat: call `game.fn.ItemAppearanceChanged(item)`.
6. Return 1.

| Ord | Export | Signature | Behaviour |
|---|---|---|---|
| 1334 | SendAllWideStateStats | `(Unit* unit, Client* c)` → bool | §10.4 with all = true |
| 1335 | SendChangedWideStateStats | `(Unit* unit, Client* c)` → bool | §10.4 with all = false |
| 1336 | ReceiveWideStateStatPacket | `(const u8* pkt)` → void | Null pkt or pkt[0] ≠ 168 → ignore. Length = pkt[2]. §10.5. |
| 1337 | ValidateWideMonsterSpawnPacket | `(const u8* pkt)` → bool | Null pkt or pkt[0] ≠ `game.const.MonsterSpawnPacketId` → false. §10.7. |
| 1338 | AppendWideMonsterStatSection | `(Unit* unit, BitWriter* w)` → bool | §10.6 (writer) |
| 1339 | ReadWideMonsterStatSection | `(Unit* unit, BitReader* r)` → bool | §10.6 (reader); commits r only on success |

**Bit cursors.** A BitWriter or BitReader exposes {buffer, `bitLen`, `byteCursor`, `bitCursor`, `error`}; the absolute position is `byteCursor × 8 + bitCursor`. The game advances `buffer` together with `byteCursor`, so `buffer` points at the byte under the cursor and the stream starts at `buffer − byteCursor`. Reading bits indexes from that start. Committing a cursor writes `byteCursor`, `bitCursor` and `buffer` = start + `byteCursor`, so a game routine that reads the stream next starts at the committed byte.

**Wide stat run (D2RLoader format).** Shared by §10.4–§10.6. A run is a sequence of records ended by a 16-bit 65535:
- statId: 16 bits; must be < 32768 and below the ItemStatCost row count;
- layer: 32 bits, present only when `row.sendParamBits ≠ 0`;
- value: `row.sendBits` bits.
Decoding rules: `sendBits` must be 1..32 and `sendParamBits` ≤ 32; when `sendBits < 32` and the row is `Signed`, sign-extend from bit `sendBits − 1`; at most `game.const.WideStatSectionMaxRecords` records. The decoded entry is the 16-byte wide entry with key `(statId << 32) | layer`.

### 10.4 State-stat send (D2RLoader wire format)

`send(unit, c, all)`:
1. Null unit or c, missing `StatesRow.flags` / `states_flag_nosend` / `StateBitsetMaxWords` binding, no stat list, or no data tables → false. With `n` = States row count: `n <= 0`, `n > 32768`, `StateBitsetMaxWords <= 0`, or `ceil(n / 32) > StateBitsetMaxWords` → false.
2. The visit set is the unit's active-state bitset when all, else its changed-state bitset. Both live inline in the stat list as arrays of `ceil(n / 32)` u32 words: the active set starts at `game.field.StatList.activeStates`, and the changed set follows it directly. Bit `s` is bit `s % 32` of word `s / 32`. The send only reads them; it never clears the changed set.
3. For each visited stateId (ascending) below n whose States row does not have the `game.const.states_flag_nosend` bit set in `game.field.StatesRow.flags`:
   - **Inactive** (bit clear in the active set): `game.fn.SendStateOff(c, unit.type, unit.id, stateId)`.
   - **Active:** unit.type must be ≤ `game.const.UnitTypeMaxForStateSend`, else return false. Take the base entries of `game.fn.FindStateList(unit, stateId)` (none when absent). Build the packet: byte 0 = 168; byte 1 = unit.type; byte 2 = total length; bytes 3–4 = stateId (u16 LE); bytes 5–8 = unit.id (u32 LE); a run from byte 9 (244 bytes available). For each entry: statId ≥ 32768 or ≥ row count → return false. Skip entries whose `sendBits` is 0. Write as the run format; before writing, clamp a value when `sendBits < 32`: Signed → `[−2^(b−1), 2^(b−1) − 1]`; unsigned → `≤ 0 → 0`, else `min(value, 2^b − 1)`. Append the terminator. Length = bytes used + 9. `game.fn.send_to_client(c, pkt, length)`.
4. Return true. A failure part-way returns false; packets already sent stay sent.

### 10.5 State-stat receive

1. Length must be 11..253 and equal pkt[2]; pkt[0] == 168; pkt[1] (unit type) ≤ `game.const.UnitTypeMaxForStateSend`; stateId = u16 at bytes 3–4, < 32768. `unit = game.fn.FindClientUnit(u32 at bytes 5–8, pkt[1])`; null → ignore. stateId must be below the States row count.
2. Decode the run from byte 9. After the terminator, fewer than 8 bits may remain and they must be zero.
3. `game.fn.ClientStateBegin(unit, stateId)`.
4. For each decoded entry, in order:
   - First entry only: `list = game.fn.FindStateList(unit, stateId)`. If found, `old` = that list's current value for the key (fMin; 0 when absent). If absent, create `game.fn.CreateStatList(0, 0, unit.type, unit.id)` (failure → stop), set its stateId and attach it active.
   - For a later entry, or a created list, `old` = 4 when the statId is 172, else 0 (only the low byte of `old` is defined in these cases).
   - When key bit 47 is clear: `listSet(list, key & 0x7FFFFFFFFFFF, value)`.
   - statId 172: `game.fn.ClientAlignmentChanged(unit, old, (u8)value)`; then if row 172 is flagged `clientRefresh`, `game.fn.ClientRefreshUnit(unit)`.
   - Other statIds: if the row is flagged `clientRefresh`, `game.fn.ClientRefreshUnit(unit)`.
5. `game.fn.ClientStateEnd(unit, stateId)`.

### 10.6 Monster stat section

Source and target list: `game.fn.FindModifierList(unit, 0, game.const.StatListFlagMonsterSection)`.

**Writer (1338).** Preconditions: unit and w non-null, w has a buffer, no error, `bitLen < game.const.WideStatSectionMaxBits + game.const.WideStatSectionWriterMargin`, `byteCursor < game.const.WideStatSectionMaxBytes`, `bitCursor < 8`, position ≤ bitLen. Return false otherwise.
1. Entries = the list's base entries (none when the list is absent). For each entry: statId ≥ 32768 or ≥ row count → false. Include it only when the row is flagged `sendOther` and `sendBits ≠ 0`; then `sendBits ≤ 32`, `sendParamBits ≤ 32`, and a nonzero layer requires `sendParamBits ≠ 0`, else false.
2. Size: with no included entry the section is 1 bit; otherwise 1 + Σ(16 + (sendParamBits ≠ 0 ? 32 : 0) + sendBits) + 16. The size must fit in `bitLen − position`, and `position + size ≤ game.const.WideStatSectionMaxBits`; else false.
3. Write: no included entry → a single 0 bit. Otherwise a 1 bit, each included entry as a run record (value written raw, low `sendBits` bits), then the 65535 terminator.

**Reader (1339).** Preconditions as the writer, with `bitLen < game.const.WideStatSectionMaxBits` as its threshold.
1. Read 1 bit. 0 → an empty section. 1 → decode a run.
2. After the section, fewer than 8 bits may remain before `bitLen`, and they must be zero.
3. Apply: with zero entries, succeed without changes. Otherwise validate every statId (< 32768, below row count). Use the list, or create `game.fn.CreateStatList(game.const.StatListCreateMonsterSection, 0, unit.type, unit.id)` (failure → false). When the list is not attached, set stateId 0 and attach it active. Write each entry with key bit 47 clear: `listSet(list, key & 0x7FFFFFFFFFFF, value)`. Entries missing from the section are left as they are.
4. On success copy the advanced cursor back to r and return true.

### 10.7 Monster spawn validation

1. The packet starts with `game.const.MonsterSpawnPacketId`. Total length = `pkt[game.const.MonsterSpawnLengthOffset]`; it must be within `[game.const.MonsterSpawnMinLength, game.const.MonsterSpawnMaxLength]` (both inclusive; the game accepts at most 243 bytes) and must not be at or before `game.const.MonsterSpawnHeaderStart`.
2. dataCtx: the data context of the unit `game.fn.client_player_by_index(game.fn.client_local_player_index())`. With no local player, the byte at `game.field.launch_params.data_ctx` of `game.fn.get_launch_parameters()`. Neither → false.
3. `monClass` = the signed integer at `pkt[game.const.MonsterSpawnClassOffset]` of width `game.const.MonsterSpawnClassWidth`; it must be ≥ 0 and below `game.field.data_tables.monstats_count`. The 16 component counts are the bytes at `game.field.MonStats2Row.componentCounts` of `game.fn.MonStats2RowOfClass(dataCtx, monClass)`; with no row there are no counts.
4. Read the spawn header yourself, from a bit reader over the bytes from `game.const.MonsterSpawnHeaderStart` to the total length (cursor 0, least significant bit first, any overrun fails):
   - 4 bits.
   - 1 bit A. When A is set, the counts must exist (else false); read 16 fields, field `i` being `bitlength(counts[i] − 1)` bits when `counts[i] > 2`, else 1 bit.
   - 1 bit B. When B is set: 7 one-bit reads, the third being flag D, then 16 bits if D is set; then up to 10 reads of 8 bits that stop at the first zero (ten non-zero reads fail); then 16 bits; then 1 bit E, and 32 bits if E is set.
   - 1 bit F. When F is set: 2, 2, 4 and 1 bits.
   - 1 bit G. When G is set: 31 bits.
5. Read the §10.6 section from there without applying it: the stream's bit length must be below `game.const.WideStatSectionMaxBits` and its byte cursor below `game.const.WideStatSectionMaxBytes`. Return its result.

**Test vectors**

| ID | Setup | Call | Expected |
|---|---|---|---|
| P1 | encode {unitId 5, flag 1, stat 72, value 40, layer 0} | SendWideItemStatUpdate | bits `0 00000101(lsb-first) 1 stat16 0 value8 layer32` = 1+8+1+16+1+8+32 = 67 bits → 9 bytes, so total length 11. Byte 0 = 62, byte 1 = 11. |
| P2 | encode with unitId 70000 | SendWideItemStatUpdate | uses the 1+1+32 bit varuint form |
| P3 | decode P1's bytes with the last padding bit set | ReceiveWideItemStatPacket | reject |
| P4 | decode with byte 1 = 12 while the buffer is 11 bytes | ReceiveWideItemStatPacket | reject |
| P5 | encode stat 32768 | SendWideItemStatUpdate | length 0 (failure) |
| P6 | decode a valid packet for stat 72 flag 1 value 0 on an item with durability 5 | ReceiveWideItemStatPacket | durability set to 0; appearance refresh fired |
| P7 | state-stat send: one entry (0, 0) = 5, row sendBits 8, no param bits; unit type 1, id 7, state 9 | SendAllWideStateStats | bytes `A8 01 0E 09 00 07 00 00 00 00 00 05 FF FF`, total length 14 |
| P8 | P7 with Signed row, sendBits 4, value −20 | SendAllWideStateStats | value clamped to −8 |
| P9 | receive P7 | ReceiveWideStateStatPacket | state list 9 on unit gets (0, 0) = 5; begin and end hooks run once |
| P10 | state-stat send: one entry (0, 0) = 5, row sendBits 7, no param bits; unit type 1, id 7, state 9. Total run bits = 16+7+16 = 39 → 5 bytes with 1 padding bit. Receive with that padding bit set to 1. | ReceiveWideStateStatPacket | rejected, no hooks run |
| P11 | monster writer, no included entries | AppendWideMonsterStatSection | 1 bit (0) written |
| P12 | monster writer, entry layer 3 with sendParamBits 0 | AppendWideMonsterStatSection | false, nothing written |
| P13 | monster reader of P11's output | ReadWideMonsterStatSection | true, no list created |
| P14 | monster spawn packet with valid header, empty §10.6 section | ValidateWideMonsterSpawnPacket | true |
| P15 | monster spawn packet with pkt[0] ≠ game.const.MonsterSpawnPacketId | ValidateWideMonsterSpawnPacket | false |
| P16 | monster spawn packet with monClass negative or ≥ MonStats row count | ValidateWideMonsterSpawnPacket | false |
| P16a | header with flag A set and no MonStats2 row | ValidateWideMonsterSpawnPacket | false |
| P16b | header whose optional blocks A, B, D, E, F and G are set, the byte list holding 9 non-zero bytes | ValidateWideMonsterSpawnPacket | true; with 10 non-zero bytes, false |
| P16c | no local player; launch parameters give dataCtx 5 | ValidateWideMonsterSpawnPacket | true, and the MonStats2 lookup uses dataCtx 5 |
| P17 | player; active bitset has bit 9; changed bitset has bits 9 and 10; state 10 row has the no-send bit; state 9 modifier list has base entry (31, 0) = 50, row sendBits 8, no param bits | SendChangedWideStateStats | one state-stat packet for state 9 containing (31, 0) = 50; nothing for state 10; both bitsets unchanged |
| P18 | item with stat 72 value 100; encode flag 1, stat 72, value 100, layer 0 | AssignAndSendWideItemStatUpdate | unitSet(item, 72, 0, 100); packet sent to client |
| N1 | player unit, stat 89, newValue 50 | OnWideClientStatChanged | ClientSetLightRadius(unit, 50) called |
| N2 | player unit, stat 90, newValue 0 | OnWideClientStatChanged | ClientSetLightColor(light, DefaultLightColor >> 16, DefaultLightColor >> 8) |
| N3 | server, stat 97, l = 5, newValue 1 → 0 bonus remaining | OnWideServerStatChanged | RemoveUnitSkill(unit, 5, ...) called; skill resent |
| N4 | server, stat 98, l = 42, newValue 3 then 0 | OnWideServerStatChanged | SetUnitState(unit, 42, 1) then SetUnitState(unit, 42, 0) |
| N5 | server, stat 83, newValue changes | OnWideServerStatChanged | RecalcUnitSkills(unit) called |
| N6 | server cooldown report, frame 100, entry skill 9 value 500 | AppendWideServerCooldowns | record {1, 9, 400, 0} pushed via game.fn.PushCooldownReport |
| N7 | server, player life 1000, stat 7 changes 1000 → 1030; mana 100, stat 9 changes 100 → 200; stamina 50, stat 11 changes 40 → 45 (life and stamina in 1/256 units) | OnWideServerStatChanged | life 1030; mana 78 (old below 256 divides by 256); stamina capped at 45; old 0 or old == new leaves the current value |
| N8 | server, current life 0, stat 7 doubles; stamina 3, stat 11 changes 1000 → 100 | OnWideServerStatChanged | life stays 0; stamina 1 |
| N9 | server, stat 7 halves while BlockStatDecrease vetoes stat 6 | OnWideServerStatChanged | current life unchanged |

## 11. Export coverage checklist (103)

| Section | Count | Ordinals |
|---|---|---|
| §3 | 25 | 1241, 1242, 1243, 1244, 1245, 1264, 1267, 1268, 1269, 1270, 1271, 1272, 1273, 1274, 1275, 1276, 1277, 1278, 1279, 1280, 1281, 1282, 1302, 1314, 1356 |
| §4 | 22 | 1246–1263 (18), 1265, 1266, 1283, 1284 |
| §5 | 18 | 1285–1297 (13), 1317, 1318, 1325, 1340, 1373 |
| §6 | 9 | 1303–1311 |
| §7 | 4 | 1298, 1312, 1313, 1315 |
| §8 | 5 | 1299, 1300, 1301, 1316, 1319 |
| §9 | 11 | 1320–1324, 1326–1329, 1332, 1341 |
| §10 | 9 | 1330, 1331, 1333–1339 |

Total: 25 + 22 + 18 + 9 + 4 + 5 + 11 + 9 = **103**. The ordinal set is 1241–1341 (101), plus 1356 and 1373.

No export touches login, Battle.net, licence or DRM paths.
