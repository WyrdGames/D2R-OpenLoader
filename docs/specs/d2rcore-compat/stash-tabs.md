# D2RCore compatibility spec — Stash group: extra shared-stash tabs

Exports: 8 (ordinals 135, 136, 138, 139, 140, 141, 142, 143). Target directory: `compat/d2rcore/src/stash/`.

The group also owns the `add_shared_tabs` setting and the shared tab state that three exports of other groups feed: 1027 (combat), 1028 and 1029 (world). Ordinals 108 and 111 (noname) call into it at game creation and after the launch-parameter parse.

## 0. Conventions

- **Calling convention.** Every export uses the Microsoft x64 calling convention. They are unnamed (NONAME) ordinals that the game binds through its import table, so each export keeps the argument list given in §4, including arguments it only forwards.
- **Game-side names.** The group reaches the game only through the binding registry: `game.fn.*` (a game function), `game.slot.*` (the game function an export replaces), `game.field.<object>.<field>` (a field offset), `game.const.*` (a game constant). §7 lists every name.
- **Forward.** "Forward" means: call the export's `game.slot.*` original with the export's own arguments, unchanged and in order, and return its result.
- **Unbound bindings.** No export crashes when a binding is missing. When an export needs a binding the host did not provide, it logs `<Export>: <binding> is unbound; falling back to the game's behaviour.` at `ERROR` once per export and binding, then does the safe thing that section names: it forwards without its own behaviour. The original itself is a required binding (fallback-to-original.md §6): while it is unbound the host refuses to attach, and a null original at call time is a host defect that follows the fault ruling, never a returned 0 or null.
- **Exceptions.** No C++ exception leaves an export.
- **Logging.** `core.log.info`, `core.log.warn` and `core.log.error` each take one line; without them the line goes to `stderr`. Developer lines are written only while `d2rloader.devlog("models")` returns true.
- **Threads.** All hooks run on the client. The shared state of §2 is per process and guarded by one lock; no game function is called while it is held.

## 1. What the hooks are for

Diablo II: Resurrected keeps every shared-stash tab, the vanilla ones included, as a hidden player-type unit owned by the player: a **tab body**. A tab body is in the game's `sharedstash` state (`game.const.state_shared_stash`), its stat 184 holds the tab number and its stat 15 the tab's gold. The game itself already supports more tabs than vanilla shows. Its count of normal tabs is 3, plus `add_shared_tabs` when that is above 0, plus 2 in a Reign of the Warlock game. With the largest setting a Reign of the Warlock game has 1,000 normal tabs.

The game loads, pads and saves the extra tabs on its own; the saves group only validates the pages (`saves.md`). Extra tabs are ordinary normal pages in the shared-stash file, so this group never reads or writes save files.

Every tab body, and every item stored in one, would otherwise get its own render entity: a model, a skeleton and an entity each, for up to 1,000 tabs. The hooks of this group stop that:

- tab bodies load a placeholder definition instead of the player's (143) and never get a model (136, 1027–1029);
- items create render entities only while their tab is the one on screen (139), and OpenLoader keeps the game from releasing an entity it detached itself (140);
- the shared-tab list drops empty tabs (141), and the stash panel's tab stepping is tracked so the hooks know which tab is on screen (135, 138).

D2RLoader called tab bodies "shared stash proxies"; log lines keep that word for parity.

## 2. Shared state

Per process, any representation:

- **Known tab bodies**: a set of unit ids. A unit id is added whenever a hook of this group, or 1027–1029, sees that unit in the shared-stash state.
- **Detached entities**: a set of render-entity handles that OpenLoader detached on purpose (139 and 1027–1029). The game must not release these itself (140).
- **Shown tab**, exactly one of:
  - *none*: no shared tab is on screen. This is the state at start and after every game creation;
  - *unresolved*: a shared tab is on screen but its body is not known;
  - *body X*: the stash panel shows the tab whose body has unit id X.

At every game creation (ordinal 108, before the game's native game-creation task is built) `reset_tab_tracking()` resets three things: the known tab bodies are forgotten, the detached entities are forgotten (nothing is released through the game), and the shown tab becomes *none*. The `add_shared_tabs` setting is kept, and each stash panel keeps its own tab index fields.

Other groups reach the state through `stash_state.hpp`: `note_tab_body(unitId)`, `detach_entity(handle)` (null is ignored), `reset_tab_tracking()`, `apply_shared_tabs(launchParams)`, and the read-backs `is_tab_body(unitId)` and `is_detached(handle)`.

## 3. The `add_shared_tabs` setting

- **Key.** `[d2rcore.stash] add_shared_tabs`, an integer, default 0. The same key D2RLoader uses, so existing mod configs keep working. The host reads the config and serves the raw value through `core.settings.add_shared_tabs()`.
- **Range.** 0 to 995. A value outside it is rejected: the group logs `[d2rcore.stash] add_shared_tabs must be an integer from 0 to 995; keeping <n>.` at `ERROR`, where `<n>` is the last accepted value (0 when none was accepted), and keeps using that value.
- **Warning.** A value above 500 is accepted, with `[d2rcore.stash] add_shared_tabs = <v>: retail D2R may crash with more than about 500 shared stash tabs.` at `WARN`.
- **Once per change.** Validation and its log line happen when the served value differs from the previous one, so a value is reported once, not at every game.
- **Where it goes.** The value is written as a signed 32-bit integer into the game's launch parameters (`game.field.launch_params.extra_shared_tabs`). It is written:
  - by 111, right after the game parses its launch parameters, into the parameters it parsed. The setting therefore overrides any value from the command line, and the field holds it before any character loads;
  - by 108, at every game creation, into `game.fn.get_launch_parameters()`. A config reload therefore applies live, without a restart warning, from the next game on. The game reads the count when a character's stash loads.
- **Lowering the value** never drops tabs that are already in a stash file: the game turns every normal page in the file into a body and only pads less.
- **Fallbacks.** Without `core.settings.add_shared_tabs`, the launch-parameter field binding, or a launch-parameter block, nothing is written (the game keeps its own value) and the missing binding is logged once. With a value above 0 and the field unbound, the saves group also refuses to save (`saves.md` §1.7).

## 4. Exports

| Ordinal | Name | Signature | Section |
|-|-|-|-|
| 143 | `LoadUnitDefinition` | `intptr_t (void* a1, void* a2, const char* assetPath, void* a4, uint64_t a5, Unit* unit, int32_t a7, uint64_t a8, bool a9, uint64_t a10)` | 4.1 |
| 136 | `CreateModelComponent` | `void* (void* ctx, void* modelRef, uint32_t entityId)` | 4.2 |
| 139 | `TranslateClientUnit` | `void (void* ctx, void* outHandle, void* record, bool a4)` | 4.3 |
| 140 | `ReleaseRenderEntity` | `void (void* ctx, void* handle, int32_t a3, bool a4)` | 4.4 |
| 141 | `BuildSharedTabList` | `void* (TabList* list, void* inventory)` | 4.5 |
| 142 | `SharedStashForward142` | `intptr_t (intptr_t a1, intptr_t a2, intptr_t a3)` | 4.6 |
| 138 | `SelectStashPanelUnit` | `intptr_t (void* panel, Unit* unit)` | 4.7 |
| 135 | `StepSharedStashTab` | `void (void* panel, bool direction, bool wrap)` | 4.8 |

A unit is **in the shared-stash state** when `game.fn.unit_has_state(unit, game.const.state_shared_stash)` is non-zero. **Track** a unit means: if it is in that state, add its `game.field.unit.id` to the known tab bodies.

### 4.1 `LoadUnitDefinition` (143)

The game calls this when it loads a unit's model definition by asset path. The asset path is the third argument and the unit is the sixth; the other eight arguments are passed through untouched at their own widths.

1. If `unit` (the sixth argument) is in the shared-stash state: track it, and replace `assetPath` (the third argument) with OpenLoader's placeholder path from `core.paths.stash_placeholder_definition()` (§5).
2. Forward all ten arguments, with `assetPath` possibly replaced and the other nine unchanged, and return the original's result.

When the placeholder path cannot be had (binding missing, null or empty), log once at `ERROR` `LoadUnitDefinition: OpenLoader's shared stash tab placeholder definition cannot be served (core.paths.stash_placeholder_definition is <unbound|empty>); tab bodies keep the game's own definition.` and forward the game's own path. Without the original, return 0.

### 4.2 `CreateModelComponent` (136)

The game calls this to create a model component for a render entity. Despite its old coverage name it is not a save function.

`modelRef` is not the component itself: it points at the caller's shared pointer to the model. `asset` is `game.fn.model_component_asset_name(modelRef)` (none when either is null). `entityId` is 0xFFFFF when the component has no entity; that value, and 0, are never a tab body. Return null, without calling the original, when either holds:

- the entity is a tab body: `entityId` is a known tab body, or `game.fn.client_find_unit(entityId, game.const.unit_kind_player)` is a unit in the shared-stash state (which is then tracked);
- `asset` ends with `objects/dummy/ambient_sound/model/torso.model` or with OpenLoader's placeholder path, compared case-insensitively with `\` read as `/`.

Otherwise forward. With developer logs on (`models`), the export writes at `INFO`:

- `[MODEL] create skipped hidden shared stash proxy entity=<id> component=<ptr> asset=<asset>` for a tab body (`component` prints `modelRef`);
- `[MODEL] create skipped shared stash proxy placeholder entity=<id> component=<ptr> asset=<asset>` for a placeholder asset;
- `[MODEL] create begin entity=<id> component=<ptr> asset=<asset>` before the forward and `[MODEL] create end entity=<id> component=<ptr> asset=<asset> result=<ptr>` after it.

Without the original, return null.

### 4.3 `TranslateClientUnit` (139)

The game calls this to translate a client unit into its render entity. `outHandle` is a 16-byte handle the game reads back, or null; `record` is the translation record, whose `game.field.unit_translation.unit` is the unit; `a4` is a flag the game passes and the export only forwards.

Without `game.field.unit.instance_key` the export has no behaviour of its own and only forwards: it could not mark a hidden item's entity as detached.

1. If the record has a unit, track it.
2. Decide whether the unit is a **hidden item**. Only an item (`game.field.unit.kind` = `game.const.unit_kind_item`) in mode 0 (`game.field.unit.mode`, stored in an inventory) can be hidden. Its item data is `game.field.unit.data`. The item is:
   - **in a tab** when the owner (`game.field.inventory.owner`) of its inventory (`game.field.item_data.owner_inventory`) is in the shared-stash state;
   - **on the shared-stash page** when `game.field.item_data.page` is 4.

   It is hidden when the shown tab is *none* and it is in a tab or on the shared-stash page; when the shown tab is *unresolved* and it is in a tab; or when the shown tab is *body X* and it is in a tab whose body id is not X.
3. **Hidden:** the unit's current render-entity handle (`game.field.unit.instance_key`, if non-null) becomes a detached entity; the 16 bytes of `outHandle` (if given) are zeroed; the record's unit is set to null; return without calling the original.
4. **Not hidden:** the unit's handle (if any) stops being a detached entity, because the unit is visible again; forward.

Without the original, do nothing more.

### 4.4 `ReleaseRenderEntity` (140)

The game calls this to release or detach a render-entity handle. If `handle` is a detached entity, it stops being one and the call is swallowed: OpenLoader detached it and the game must not release it a second time. Any other handle, including null, is forwarded with all four arguments. Without the original, do nothing.

### 4.5 `BuildSharedTabList` (141)

The game builds the list of the player's shared-tab entries into `list` from `inventory`. The export forwards both arguments first, then filters the list in place and returns `list` (the original's result is not used). The list has `game.field.shared_tab_list.entries` (pointer to an array of pointers to tab nodes), `game.field.shared_tab_list.count` (u64), and array slots `game.const.shared_tab_entry_size` bytes apart (which must be at least `sizeof(void*)`). Each non-null tab node pointer holds `game.field.shared_tab_entry.unit_id` (u32) at that offset inside the pointed-to node. The list also holds a capacity, which the filter never changes.

An entry is kept when its tab node pointer is non-null, its node's unit id is non-zero, `game.fn.client_find_unit(id, game.const.unit_kind_player)` finds a unit, and that unit either:

- has an inventory (`game.fn.unit_get_inventory`) whose `game.field.Inventory.tag` is the game's inventory tag 16909060 and whose `game.field.inventory.first_item` is non-null; or
- has base stat 15 (gold, `game.fn.unit_get_base_stat(unit, 15, 0)`) above 0.

Kept pointer entries stay in order and move to the front; the count becomes the number kept. The effect is that empty tabs drop out of the list. This is kept for parity with D2RLoader (owner decision D4).

Without the original, the list is returned untouched. When any binding the filter needs is missing, or `game.const.shared_tab_entry_size < sizeof(void*)`, the missing binding is logged once and the game's list is returned unfiltered.

### 4.6 `SharedStashForward142` (142)

A pure forward with no behaviour of its own. Without the original, return 0.

### 4.7 `SelectStashPanelUnit` (138)

The game calls this when the stash panel refreshes its displayed unit (`(panel, playerUnit)`). Before forwarding, the export updates the shown tab from `panel`:

1. Set the shown tab to *unresolved*. If `panel` is null, stop.
2. If any of `game.fn.stash_panel_category`, `game.fn.stash_panel_selected_tab`, or `game.field.shared_tab_entry.unit_id` is unbound, log the first missing binding once and leave the shown tab *unresolved*.
3. When `game.fn.stash_panel_category(panel)` equals `1` (shared stash) and `game.fn.stash_panel_selected_tab(panel)` returns a non-null tab node whose `game.field.shared_tab_entry.unit_id` is non-zero, set the shown tab to *body* with that id.

Then forward `(panel, playerUnit)` to `game.slot.select_stash_panel_unit`. Without the original, return 0.

### 4.8 `StepSharedStashTab` (135)

The game's previous/next shared-tab step. It replaces the game function and calls no original of its own.

1. A null `panel` does nothing. If any of `game.fn.stash_panel_tab_count`, `game.fn.stash_panel_prev_ladder`, `game.field.stash_panel.active_tab_index`, `game.field.stash_panel.prev_ladder_tab_index`, `game.fn.client_local_player_index`, `game.fn.client_player_by_index`, or `game.slot.select_stash_panel_unit` is unbound, log the missing binding once and return without mutating `panel`.
2. Read `count = game.fn.stash_panel_tab_count(panel)`. If `count` is 0, return.
3. Select `game.field.stash_panel.prev_ladder_tab_index` when `game.fn.stash_panel_prev_ladder(panel)` is true, otherwise `game.field.stash_panel.active_tab_index`. Read its u64 current index; if `>= count`, clamp it to `count - 1`.
4. Step size: with `wrap` non-zero always 1; otherwise 10 while Ctrl is held, else 5 while Shift is held, else 1. A key is held when `core.fn.get_async_key_state(vk)` has bit 15 set (Ctrl = virtual key 17, Shift = 16).
5. `direction` non-zero steps forward, zero steps back. Without wrap the index stops at the ends; with wrap it rolls over at both ends.
6. If the index changed: write the new index to the selected panel field, update the shown tab from `panel` as in 138, resolve `localPlayer = game.fn.client_player_by_index(game.fn.client_local_player_index())`, and refresh the panel by calling `game.slot.select_stash_panel_unit(panel, localPlayer)`.

The game's own call site passes `(panel, 0, 0)`.

### 4.9 Instances of tab bodies (1027, 1028, 1029)

`CreateMirroredUnitInstance` (combat), `CreateUnitClone` and `ReinstanceUnit` (world) give a unit in the shared-stash state no client instance: its id becomes a known tab body and its `game.field.unit.instance_key` a detached entity, through `note_tab_body` and `detach_entity`. Their sections in `combat.md` and `world.md` have the details.

## 5. The placeholder definition (owner decision D1)

- OpenLoader ships its own placeholder `UnitDefinition`, written for OpenLoader, at `data/stash/openloader_stash_tab_body.json` in its own data directory. The release package carries it under `data/`, next to `OpenLoader.toml`, and the build copies it next to the compat core.
- It defines one root entity carrying only a minimal `UnitRootComponent` (no model, no state machine) and depends on no asset, so `UnitDefinition::PostDeserializationInitialize` resolves a root entity while drawing nothing and referencing nothing outside itself. 136 suppresses tab-body models anyway; the placeholder only keeps the definition load cheap and free of errors.
- The host serves it: `core.paths.stash_placeholder_definition()` returns the path the game's loader opens for it, and the host answers that path from OpenLoader's data directory. 143 passes that path to the game.
- OpenLoader never writes into the game's install folder for this feature, and it neither reads, ships nor writes D2RLoader's own placeholder file.
- If the placeholder cannot be served, 143 logs once and tab bodies load the game's own definition (§4.1).

## 6. Coverage and side effects

8 of 8: 135, 136, 138, 139, 140, 141, 142, 143. None of them reads or writes files, the registry or the network, and none touches any login, Battle.net, licence or DRM path. The setting is read through a core binding; the group writes only to the game's launch parameters, to the out-handles and records the game passes in, to the shared-tab list it is handed, and to the stash panel's tab index fields.

## 7. Binding registry entries needed

| Name | Kind | Meaning |
|---|---|---|
| `game.slot.load_unit_definition` | function | original of 143 |
| `game.slot.create_model_component` | function | original of 136 |
| `game.slot.translate_client_unit` | function | original of 139 |
| `game.slot.release_render_entity` | function | original of 140 |
| `game.slot.build_shared_tab_list` | function | original of 141 |
| `game.slot.shared_stash_142` | function | original of 142 |
| `game.slot.select_stash_panel_unit` | function | original of 138, also called by 135 to refresh the panel |
| `game.fn.unit_has_state(unit, state)` | function | state test (shared) |
| `game.fn.client_find_unit(id, kind)` | function | client unit lookup (shared) |
| `game.fn.unit_get_inventory(unit)` | function | a unit's inventory (shared) |
| `game.fn.unit_get_base_stat(unit, stat, layer)` | function | base stat value (shared) |
| `game.fn.model_component_asset_name(modelRef)` | function | the asset name of the model behind 136's `modelRef` (a pointer to a shared pointer to the model), as a C string |
| `game.fn.stash_panel_tab_count(panel)` | function | number of shared tabs available on the stash panel (`uint64_t`) |
| `game.fn.stash_panel_prev_ladder(panel)` | function | whether the stash panel is showing previous-ladder tabs (`bool`) |
| `game.fn.stash_panel_category(panel)` | function | active stash panel category (`uint8_t`; `1` = shared stash) |
| `game.fn.stash_panel_selected_tab(panel)` | function | pointer to the currently selected tab node, or null |
| `game.fn.client_local_player_index()` | function | local player index (`int32_t`) |
| `game.fn.client_player_by_index(index)` | function | client player unit for the given index (`void*`) |
| `game.fn.get_launch_parameters()` | function | the game's launch-parameter block (shared) |
| `game.field.unit.kind`, `.id`, `.mode`, `.data`, `.instance_key` | fields | unit kind, id, mode, data and render-entity handle (shared) |
| `game.field.item_data.owner_inventory`, `game.field.item_data.page` | fields | an item's inventory and its storage page byte (shared) |
| `game.field.inventory.owner`, `game.field.Inventory.tag` | fields | an inventory's owner unit and its tag (shared) |
| `game.field.inventory.first_item` | field | an inventory's first stored item, null when empty |
| `game.field.unit_translation.unit` | field | the unit of a client unit-translation record |
| `game.field.shared_tab_list.entries`, `game.field.shared_tab_list.count` | fields | the shared-tab list's pointer-entry array and count (u64) |
| `game.field.shared_tab_entry.unit_id` | field | a pointed-to tab node's tab-body unit id (u32) |
| `game.field.stash_panel.active_tab_index`, `.prev_ladder_tab_index` | fields | the stash panel's active and previous-ladder tab index (u64) |
| `game.field.launch_params.extra_shared_tabs` | field | the launch parameters' extra shared tabs count (signed 32-bit) |
| `game.const.state_shared_stash` | constant | the `sharedstash` state, row 186 of states.txt (shared with 1027–1029) |
| `game.const.unit_kind_player`, `game.const.unit_kind_item` | constants | unit kinds (shared) |
| `game.const.shared_tab_entry_size` | constant | bytes between two shared-tab list pointer entries (must be `>= sizeof(void*)`) |
| `core.settings.add_shared_tabs()` | core function | the configured `[d2rcore.stash] add_shared_tabs`, unvalidated |
| `core.paths.stash_placeholder_definition()` | core function | the path the host serves the placeholder under (§5) |
| `core.fn.get_async_key_state(vk)` | core function | key state, bit 15 set while held (shared) |
| `d2rloader.devlog(category)` | core function | developer-log switch (shared) |
| `core.log.info`, `core.log.warn`, `core.log.error` | core functions | log sinks (shared) |

## 8. Synthetic test vectors

All objects are fakegame structures and every constant is fake. The suite is `compat/d2rcore/tests/stash/test_stash.cpp`; 1027–1029 are covered by the combat and world suites.

| Vector | Export | Input | Expected |
|-|-|-|-|
| V200 | setting | `core.settings.add_shared_tabs` unbound; field holds 7 | field stays 7; one `ERROR` naming the binding over two calls |
| V201 | setting | value 0; field holds 7 (command line) | field 0; no log |
| V202 | setting | value 995 | field 995; one `WARN`; no `ERROR` |
| V203 | setting | 500, then 501 | 500 without a warning; 501 with one `WARN` |
| V204 | setting | 2, then 996 | field stays 2; `ERROR` `… from 0 to 995; keeping 2.` |
| V205 | setting | 3, then −1 | field stays 3; one range `ERROR` |
| V206 | setting | via `get_launch_parameters`, 2 then 4 (reload) | field 2, then 4; no log |
| V207 | setting | 700 three times, then 1000 three times | one `WARN`, one `ERROR`; field 700 |
| V208 | setting | launch field unbound | nothing written; one `ERROR` naming the field |
| V210 | 143 | unit in the state, id 41 | original gets the placeholder path as its third argument and the other nine arguments unchanged; 41 is a tab body |
| V211 | 143 | unit not in the state | original gets the game's path |
| V212 | 143 | placeholder binding unbound, called twice | game's path forwarded twice; one `ERROR`; unit is a tab body |
| V213 | 143 | original unbound | the host refuses to attach; in record mode the export records `unbound` and returns the neutral value |
| V215 | 136 | entity id is a known tab body | null; original not called |
| V216 | 136 | client unit with that id is in the state | null; id becomes a tab body |
| V217 | 136 | asset `Data\HD\Objects\Dummy\Ambient_Sound\Model\TORSO.model` | null |
| V218 | 136 | asset ends with the placeholder path, other case and `\` | null |
| V219 | 136 | ordinary asset; developer log off, then on | forwarded both times; no log, then one `create begin` and one `create end` |
| V220 | 136 | developer log on; tab body; dummy torso | one `skipped hidden shared stash proxy` and one `skipped shared stash proxy placeholder` line |
| V222 | 139 | shown *none*; stored item in a tab | handle detached, out-handle zeroed, record unit null, original not called |
| V223 | 139 | shown *none*; item on page 4 outside any tab | hidden |
| V224 | 139 | shown *none*; ordinary item whose handle was detached | forwarded with the same arguments; handle no longer detached |
| V225 | 139 | shown *unresolved* | page-4 item outside a tab visible; item in a tab hidden |
| V226 | 139 | shown *body A* | item in A visible; item in B hidden; page-4 item outside a tab visible |
| V227 | 139 | item not in mode 0 | forwarded |
| V228 | 139 | record unit is a tab body | forwarded; unit becomes a tab body |
| V230 | 140 | detached handle, released twice | first call swallowed and handle no longer detached; second forwarded |
| V231 | 140 | other handle; null handle | both forwarded with all arguments |
| V232 | 141 | pointer entries: id 0 node, null pointer, unknown id node, unit with an item, empty unit, unit with gold 5 | original gets the inventory; count 2: pointer to the item node, then pointer to the gold node |
| V233 | 141 | inventory with a wrong tag | entry dropped |
| V234 | 141 | original unbound | list returned untouched |
| V282 | 141 | `game.const.shared_tab_entry_size` smaller than `sizeof(void*)` | list returned untouched; one `ERROR` naming the binding over two calls |
| V235 | 142 | arguments 1, 2, 3; then original unbound | forwarded in order; then 0 |
| V236 | 138 | shared-category panel selects tab node for body B | forwarded with `(panel, playerUnit)`; B's items visible, A's hidden |
| V237 | 138 | panel with null selected node | forwarded; shown *unresolved* |
| V283 | 138 | non-shared category; then each panel helper/field unbound | shown *unresolved*; unbound binding logged once and call still forwarded |
| V238 | 135 | null panel; panel with 0 tabs | nothing selected |
| V239 | 135 | 12 tabs, no modifiers, no wrap | back at 0 stays 0; steps of 1; stops at 11 |
| V240 | 135 | Ctrl then Shift held | +10, clamped to 11; −5, −5, clamped to 0 |
| V241 | 135 | wrap with Ctrl held | step 1; 0 back to 11, 11 on to 0 |
| V242 | 135 | step changes the tab, then a step that does not | 138's original called once per change with `(panel, localPlayer)`; the shown tab follows |
| V243 | 135 | two panels | each updates its own index field |
| V284 | 135 | `prev_ladder` panel; then out-of-range index | updates `prev_ladder_tab_index` without touching `active_tab_index`; out-of-range clamps before stepping |
| V285 | 135 | each required helper/field/slot unbound | panel indices untouched, original not called, one `ERROR` per missing binding |
| V245 | state | game creation after bodies, a detached handle and a shown tab | bodies forgotten; handle no longer detached; shown *none* |
| V246 | registration | register the group | exactly the eight ordinals; 137 absent |
| V247 | 136 | entity id 0xFFFFF, even when that id is noted as a tab body and finds a unit in the state; developer log on | forwarded with `modelRef` unchanged; the asset is read through `modelRef`; no skip line |
| V248 | 143 | unit not in the state; all ten arguments distinct, with a 64-bit value in 5th, 8th and 10th, a negative 32-bit 7th and a set bool 9th | all ten forwarded unchanged at their own widths |
| V281 | 143 | a tab body passed as the first, second and fourth arguments, another unit as the sixth | the sixth argument decides: neither unit is tracked, the game's path is forwarded |
| V249 | 139 | visible item, 4th argument true then false | forwarded with that flag each time |
| V271 | 139 | `game.field.unit.instance_key` unbound; an item that would be hidden, and a tab body | both forwarded untouched; nothing detached or tracked |
| V272 | 135 | panel 1 at index 5 steps next and back; panel 2 starts at 0 | 6, then 4; panel 2 steps to 1 |
| V273 | state, 135 | panel at index 5; game creation; next | 6 |
| V274 | 139, state, 140 | a handle detached by 139; game creation; release; detach again and release | forwarded; then swallowed |
| V275 | 143, state, 136 | a body seen by 143; game creation; 136 with its id; 143 again, then 136 | forwarded; then no model |
| V276 | 138, state, 139, 135 | a shown tab; game creation; items in that tab and on page 4; then 135 | both hidden; after the step the page-4 item is visible |
| V277 | setting, 108 | `add_shared_tabs` = 3; game creation | the game's launch parameters hold 3 |
| V278 | 135 | both flags with stale upper register bits: low bytes 0 and 0 from tab 5; then 1 and 0 with Ctrl held | tab 4; then tab 11 |
| V279 | 139 | 4th argument with stale upper bits, low byte 1 then 0 | the original gets all four; the flag is set, then clear |
| V280 | 140 | 3rd argument with its top bit set, 4th with low byte 1 then 0, stale upper bits | the original gets all four; 32 bits of the 3rd, the flag set, then clear |

## 9. Choices where the source was silent

- **Signatures** (§4) follow the game's call sites, checked against the game image by the bindings work; where the image disagreed with an earlier reading, the image won:
  - 135, 139 and 140: the game reads no return value, and writes only the low byte of a bool argument (only the low 32 bits of 140's 3rd).
  - 136: the 3rd argument is the entity id (confirmed), and 0xFFFFF means no entity. The 2nd argument is a pointer to the caller's shared pointer to the model, not the component object; `game.fn.model_component_asset_name` takes that pointer.
  - 139: the out-handle is 2nd and the record 3rd (confirmed); the call sites pass a 4th argument, a bool, which is forwarded.
  - 143: the game passes ten arguments (four in registers, six on the stack); the asset path is the 3rd and the unit the 6th. All ten are forwarded, and the original's result is returned as is.
  - 140: the call sites pass `(ctx, handle, 1, 1)`; the handle is 2nd (confirmed); all four are forwarded.
  - 138 takes two arguments, 141 two (`list`, `inventory`, returning `list`) and 142 three.
  - 135 has no original: it replaces the game function, whose call site passes `(panel, 0, 0)`.
- **The 141 list layout and 135/138 panel state** are reached through the bindings in §7, not through fixed offsets. The list count and panel tab indices are 8 bytes wide.
- **141's entry to unit.** Each shared-tab list entry stores a pointer to a tab node (`game.const.shared_tab_entry_size >= sizeof(void*)`), and `game.field.shared_tab_entry.unit_id` is read from the pointed-to node; null node pointers are dropped. 138 and 135 query the stash panel through `game.fn.stash_panel_*` helpers and update its own `active_tab_index` / `prev_ladder_tab_index` fields directly.
- **Game creation forgets detached entities,** so a handle the game reuses in the next game is never swallowed by 140.
- **The placeholder is served by the host** (`core.paths.stash_placeholder_definition`); the group never opens it.
- **Setting validation is done here**, once per changed value, because core settings reach the compat core as plain values.
