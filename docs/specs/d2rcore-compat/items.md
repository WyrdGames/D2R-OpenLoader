# D2RCore compatibility spec — Group 08: Items, inventory and tooltips

Exports: 28. Target directory: `compat/d2rcore/items/`.

## 0. Conventions

- **Calling convention.** Every export uses the Microsoft x64 calling convention (the only Windows x64 convention). Names are undecorated C names exported at the listed ordinals.
- **Types.** `Unit*`, `Item*`, `Widget*`, `Panel*`, `Tables*`, `GameString*`, `Packet*`, `StringView*` are opaque game pointers. `Item*` is a `Unit*` whose unit type is Item. An implementation never reads game memory except through the binding registry:
  - `game.fn.<name>` — a game function, called with the arguments shown;
  - `game.var.<name>` — a game global;
  - `game.field.<struct>.<name>` — a field of a game structure, read or written through the registry accessor;
  - `game.const.<name>` — a game constant (enum value, mask, capacity, record size) supplied by the host.
- **Original.** Many exports replace a game routine and fall back to it. `game.fn.original_<export>` is the routine the export replaces; "call original" means call it with the export's own arguments, unchanged, and return its result.
- **Forwarded unchanged.** The export takes the same register and stack arguments as the named callee and forwards all of them bit-for-bit, including stack arguments.
- **Game values.** Every game enum value, id or capacity is a `game.const` binding; §10 lists them. Short names in the text: unit types `Player`, `Item`; item modes `Stored`, `OnGround`, `Dropping`; item qualities `Normal`, `Superior`, `Set`, `Unique`; storage pages `InventoryPage`, `CustomPage`; data versions use the SDK names `GameVersionClassic`, `GameVersionLod`, `GameVersionRotw`.
- **Localization.** `TryLocalize(key)` calls `game.fn.string_lookup_by_key("d2r", key, true)` and returns null when the binding is absent, `key` or the result is null/empty, or the result equals `*game.var.missing_string_text` (by pointer or string comparison). `Localize(key)` returns `TryLocalize(key)` when found; otherwise `*game.var.missing_string_text` when `string_lookup_by_key` is bound and missing text is non-null, else `""`. Keys beginning `d2rloader:` are D2RLoader's own string resources (§9.2); other keys are the game's.
- **Local player.** `LocalPlayer()` = `game.fn.client_player_by_index(game.fn.client_local_player_index())` (null when none).
- **Input source.** `InputSource()` is Controller when `*game.var.root_ui` is non-null and `game.field.root_ui.input_source` equals `game.const.input_source_controller`; otherwise KeyboardMouse.
- **Custom page record id.** D2RLoader reports the custom player page's grid to the game as grid record id `INT32_MIN` (−2147483648). Read as an unsigned 32-bit value this is `2147483648`.

**Unbound fields.** No export reads or writes through an unbound field: it skips its added work, or calls only the original, and logs one error per export and binding. Start-up requires the bindings of §2.2 and the fields `string_view.data`, `unique_record.carry_one_group` and `item_data.flags`.

## 1. Export index

| Ordinal | Name | Section |
|-|-|-|
| 1006 | `GetItemName` | 2.1 |
| 1042 | `OpenLootFilterItemPanel` | 6.1 |
| 1045 | `RelocateItemInLocationModel` | 3.6 |
| 1046 | `ResolveInventoryGridInfo` | 3.4 |
| 1048 | `ActivateInventoryGridWidget` | 3.1 |
| 1049 | `PutItemInInventoryGridWidget` | 3.2 |
| 1050 | `PickupItemFromInventoryGridWidget` | 3.3 |
| 1053 | `CheckInventoryItemRequirementsForDisplay` | 4.1 |
| 1054 | `IsCharmUsable` | 4.2 |
| 1055 | `ResolveCustomPlayerPageInventoryRecordId` | 3.5 |
| 1056 | `DrawInventoryGridItemPlacement` | 4.3 |
| 1057 | `ResolveInventoryItemTooltipDropText` | 7.6 |
| 1080 | `CanEquipItemPairTargetDefault` | 4.5 |
| 1081 | `CanEquipItemPairTargetLocationModel` | 4.5 |
| 1082 | `CheckInventorySlotItemRequirements` | 4.6 |
| 1094 | `UniqueItemsShareCarryOneGroup` | 4.4 |
| 1097 | `PersistChronicleRewardSelection` | 5.2 |
| 1098 | `ReceiveChronicleUpdateWithRewardRestore` | 5.3 |
| 1099 | `BuildItemTooltipWithStatRanges` | 7.1 |
| 1100 | `DispatchWidgetTooltipWithStatRangeHint` | 7.3 |
| 1101 | `IsChronicleRunewordPreview` | 5.4 |
| 1102 | `UpdateInventoryItemControllerLegend` | 7.5 |
| 1109 | `FormatItemPropertiesWithTooltipOverlay` | 7.2 |
| 1115 | `BuildComparedItemTooltipWithStatRanges` | 7.4 |
| 1126 | `IsPlayerItemRecipient` | 5.5 |
| 1223 | `BuildItemStatDescriptionOrder` | 2.2 |
| 1359 | `FormatItemEligibilityNotice` | 5.1 |
| 1371 | `ActivateBeltItem` | 3.7 |

## 2. Names and table order

### 2.1 `GetItemName` (1006)

`void GetItemName(Item* item, char* name)` — `name` is the game's item-name buffer; its capacity in characters, terminator included, is `N = game.const.item_name_capacity`.

1. Call original with both arguments (always, first, even when either is null).
2. Stop unless `name` and `item` are non-null and setting `ShowGroundSockets` (§9.1) is on.
3. Stop unless the unit is an Item, its item data (`game.fn.item_get_data(item)`) exists, its mode (`game.fn.unit_get_mode`) is OnGround or Dropping, its quality (`game.field.item_data.quality`) is Normal or Superior, and its flags (`game.field.item_data.flags`) do not include `game.const.item_flag_runeword`.
4. `n = game.fn.unit_get_base_stat(item, game.const.stat_num_sockets, 0)`; stop unless `n > 0`.
5. Stop unless the text already in `name` is shorter than `N − 1` characters.
6. `fmt = TryLocalize("d2rloader:D2RLoaderGroundSocketCount")`. If `fmt` is a valid single-integer format string (literal text and `%%` plus exactly one `%[flags][width][d|i|u]` specifier, allowing `-`/`0` flags plus `+`/` ` on signed `d`/`i` only, no `#`, decimal width `<= 64`, and no `*`, precision, or length modifiers), format `n` with `fmt` into a 128-character buffer; otherwise fall back to `" <esc>0[<esc>4+%d<esc>0]"` using the UTF-8 encoding of `game.const.text_color_escape` (default `0xE07E` when unbound; plain `" [+%d]"` when bound to `0` or a non-scalar code point).
7. Append the formatted suffix to `name`, clamped to `N − 1` characters (`strncat` / `strncat_s` truncation semantics).

No errors are reported; any failed precondition leaves the original text.

### 2.2 `BuildItemStatDescriptionOrder` (1223)

`void BuildItemStatDescriptionOrder(Tables* tables)` — called once the ItemStatCost table has loaded.

1. `rows = game.field.tables.item_stat_cost_count`, an unsigned 64-bit count. If `rows > 32768` (D2RLoader's own limit): report the fatal message `Cannot load ItemStatCost: the table exceeds 32,768 rows.` through the core's fatal-error path and terminate the process (`abort`).
2. Collect, in ascending row order, every stat id whose `game.field.item_stat_cost.desc_func` byte is non-zero.
3. Stable-sort the ids ascending by their `game.field.item_stat_cost.desc_priority`, a signed 16-bit value. Ties keep row order.
4. The description order is a vector of 16-bit ids, `{data, size, capacity}`, embedded in the tables object at `game.field.tables.item_stat_desc_order`. Pass its address to `game.fn.stat_desc_order_resize(&list, count)`, which sizes it with the game's own storage, then copy the ids in order into `list.data`. The core never allocates or frees that storage.

Start-up requires every binding these steps use. Should one still be unbound at run time, the export logs one error and leaves the list alone, without reading the tables.

## 3. Inventory grids, custom player page and belt

The custom player page is the single plugin-registered page of the Inventory service (SDK `PlayerPageRegistration`). Items on it use storage page `CustomPage`, and its grid uses the custom page record id (§0).

### 3.1 `ActivateInventoryGridWidget` (1048)

`void ActivateInventoryGridWidget(Widget* grid, uint64_t cell)` — `cell` packs `x` (low 32 bits) and `y` (high 32 bits), both signed.

1. `item = game.fn.ui_item_at_grid_cell(grid, &cell)`.
2. If `item` is non-null and `svc.item_interaction.dispatch_inventory_use(grid, cell, item)` reports consumed: return.
3. If `CustomPageGridActivate(grid, cell)` (§8.2) returns handled: return.
4. Else call original.

### 3.2 `PutItemInInventoryGridWidget` (1049)

`bool PutItemInInventoryGridWidget(Widget* grid, const int32_t* cell)` (`cell[0] = x`, `cell[1] = y`).

`k = svc.panel.classify_grid_widget(grid, &claim)`:
- `Bound`: return `PageGridMove(&claim, grid, cell, CursorToPage) == Success` (§8.3).
- `Orphan`: return `false`; nothing else is called.
- `Native` or `NativeWhileBound`: return original.

### 3.3 `PickupItemFromInventoryGridWidget` (1050)

`void PickupItemFromInventoryGridWidget(Widget* grid, const int32_t* cell)`. Same classification as 3.2: `Bound` → `PageGridMove(&claim, grid, cell, PageToCursor)` (result ignored); `Orphan` → nothing; otherwise call original.

### 3.4 `ResolveInventoryGridInfo` (1046)

`uint64_t ResolveInventoryGridInfo(void* context, int32_t gridRecordId, void* variant, GridInfo* out)`.

- `gridRecordId` is not the custom page record id: return original.
- Custom page record id and `out` non-null: clear the whole record (`game.const.grid_info_size` bytes); `ok = svc.inventory.native_grid_dimensions(&w, &h)`; when `ok`, set `game.field.grid_info.columns = w` and `game.field.grid_info.rows = h`; return 1 when `ok`, else 0.
- Custom page record id and `out` null: return `2147483648`; no side effects.

### 3.5 `ResolveCustomPlayerPageInventoryRecordId` (1055)

`int64_t ResolveCustomPlayerPageInventoryRecordId(Unit* unit, uint32_t page, uint32_t variant)` — `page` is compared as a byte.

If `unit` is a Player, `page` is `CustomPage`, `unit` is the local player (same `game.field.unit.id` as `LocalPlayer()`), and `svc.inventory.native_grid_dimensions` succeeds: return `2147483648`. Otherwise return original.

### 3.6 `RelocateItemInLocationModel` (1045)

`uint32_t RelocateItemInLocationModel(void* model, Item* item, const ItemLocation* location, bool commit)`. `commit` is a byte flag: the game writes only its low byte, so the upper register bits are garbage, and the original receives the same low byte.

If `model` is non-null and `ConfirmCustomPagePlacement(item, location, commit)` is true, return 1 without calling the game. Otherwise return original.

`ConfirmCustomPagePlacement` confirms that a relocation request only restates where an item already sits on the custom page. It is true only when every condition below holds (any failure gives false):
1. **The request.** `item` is an Item with item data, `location` is non-null, and `commit` is true.
2. **The item.** It is stored (mode Stored), not on a body location (the byte `game.field.item_data.body_location` is `game.const.body_loc_none`), and on the custom page (`game.field.item_data.page` is `CustomPage`).
3. **The owner.** Its owner inventory (`game.field.item_data.owner_inventory`) exists, is valid (`game.field.inventory.is_valid`), and does not hold `item` as its cursor item (`game.field.inventory.cursor_item`). If the inventory has a node list (`game.field.inventory.node_list`), its first node (`game.field.inventory.first_node`) exists. The inventory's owner (`game.field.inventory.owner`) is a Player whose own inventory (`game.fn.unit_get_inventory`) is this inventory.
4. **The player state.** The owner is not dead (`game.const.unit_flag_dead` absent from the second flag word, `game.field.unit.flags2`) and does not have the state `game.const.state_relocation_blocked` (`game.fn.unit_has_state`). Its data version (`game.field.unit.data_version`) is Classic, Lod or Rotw. The session, stored inline at `game.var.session`, is offline: `game.field.session.role` with `game.const.session_role_listen_bit` removed equals `game.const.session_role_offline`.
5. **The page.** A page use (`svc.inventory.acquire_page_use`) is held and valid, with width and height each between 1 and 16.
6. **The location.** `location` names the custom page (`game.field.item_location.kind` is `game.const.item_location_kind_stored`, `.page` is `CustomPage`, `.body_location` is `game.const.body_loc_none`; `.x` and `.y` are 16-bit, `.body_location` one byte) at a cell inside the page, and it equals the item's current location from `game.fn.item_get_location(&current, item)` (written into a cleared record of `game.const.item_location_size` bytes) in kind, page, x, y and body location.
7. **The grid.** `svc.inventory.page_cell_of(item, use, &cx, &cy)` succeeds; `svc.inventory.page_snapshot(inventory, use, &list)` succeeds and lists `item` exactly once; `svc.inventory.page_snapshot_consistent(inventory, &list)` holds; the owner is not marked `game.const.unit_flag_pending_removal`.
8. **The placement.** `game.fn.inventory_find_placement(inventory, cx, cy, &px, &py, INT32_MIN, CustomPage)` returns `item` itself at `px == cx`, `py == cy`, and the page use is still valid.

Once a page use is acquired it is always released (`svc.inventory.release_page_use`) before returning.

### 3.7 `ActivateBeltItem` (1371)

`void ActivateBeltItem(void* context, uint32_t beltSlot, uint8_t flag)`.

1. `player = game.fn.client_local_player_unit(context)`. The game routine reads the local player's id and unit type from the object it is given, and D2RCore hands it 1371's own `context`, so the core passes `context` through unchanged.
2. If `player` is non-null and `beltSlot < game.const.belt_slot_count`: `item = game.fn.inventory_get_belt_item(game.fn.unit_get_inventory(player), beltSlot)`; if `item` is non-null and `svc.item_interaction.dispatch_belt_use(player, item, beltSlot)` reports consumed: return.
3. Else call original.

## 4. Requirements, charms and equip pairs

The game's requirement check has the signature `int32_t game.fn.item_check_requirements(Item* item, Unit* unit, void* context, void* detail, uint64_t extra1, uint64_t extra2, int32_t bodyLocation)`.

### 4.1 `CheckInventoryItemRequirementsForDisplay` (1053)

Signature: forwarded unchanged to `game.fn.item_check_requirements`.

1. Clear `tls.inactive_charm_pending`.
2. `r = game.fn.item_check_requirements(...)` with all arguments.
3. If `item` is non-null, `r` is non-zero, the item is on `InventoryPage` (`game.fn.item_get_page`), it is a charm (`game.fn.item_is_type(item, game.const.item_type_charm)`), and charms in the stock inventory are inactive (`svc.inventory.charm_container_active(InventoryPage)` is false): set `tls.inactive_charm_pending` and return 0.
4. Return `r`.

### 4.2 `IsCharmUsable` (1054)

`int32_t IsCharmUsable(Item* item, Unit* unit)`.

Return 0 unless the item is usable (`game.fn.item_is_usable`), is a charm (`game.fn.item_is_type(item, game.const.item_type_charm)`), and charms on its page are active (`svc.inventory.charm_container_active(game.fn.item_get_page(item))`). Then return `game.fn.item_check_requirements(item, unit, null, null, 0, 0, 0)`.

`charm_container_active(page)`: with an Active player page and policy `StockInventoryAndPlayerPage` → `page` is `InventoryPage` or `CustomPage`; policy `PlayerPageOnly` → `page` is `CustomPage`; otherwise (no active page, or `StockInventoryOnly`) → `page` is `InventoryPage`.

### 4.3 `DrawInventoryGridItemPlacement` (1056)

`void DrawInventoryGridItemPlacement(Widget* grid, void* drawContext, Item* item, uint32_t highlight)` — `highlight` is a game grid highlight code. `Red` (`game.const.grid_highlight_red`) marks a cell where the item cannot go; `Green` (`game.const.grid_highlight_green`) marks a cell where it can.

1. If `tls.inactive_charm_pending` is set, clear it. If it was set and `highlight` is `Red`, replace `highlight` by the highlight for the page's inactive-charm tint (`svc.inventory.inactive_charm_tint()`, SDK `PlayerPageInactiveCharmTint`):

   | Tint | Highlight |
   |-|-|
   | Red | `game.const.grid_highlight_red` |
   | Green | `game.const.grid_highlight_green` |
   | Blue | `game.const.grid_highlight_blue` |
   | Yellow | `game.const.grid_highlight_yellow` |
   | PaleRed | `game.const.grid_highlight_pale_red` |
   | Default, or any value not listed | `game.const.grid_highlight_yellow` |

2. If `highlight` is now `Green`: `k = svc.panel.classify_grid_widget(grid, &claim)`:
   - `Native`, `NativeWhileBound`: stays `Green`;
   - `Orphan`: `Red`;
   - `Bound` with no item: `Red`;
   - `Bound` with an item: `Green` only when `svc.inventory.evaluate_item_policy(claim.page, item, LocalMove, &d)` returns Success with `d == Allow`; else `Red`.
3. Call original with `(grid, drawContext, item, highlight)`.

### 4.4 `UniqueItemsShareCarryOneGroup` (1094)

`bool UniqueItemsShareCarryOneGroup(const UniqueRecord* first, const UniqueRecord* second)`. True only when charms in the stock inventory are active (`svc.inventory.charm_container_active(InventoryPage)`), both records are non-null, and `game.field.unique_record.carry_one_group` of `first` is non-zero and equal to that of `second`.

### 4.5 `CanEquipItemPairTargetDefault` (1080), `CanEquipItemPairTargetLocationModel` (1081)

`int32_t (void* unit, void* firstItem, void* secondItem, int32_t bodyLocation)`. The game passes four arguments. Each forwards them to the Group 02 export `CanEquipItemPair` (ordinal 2003, taken from the export table when this group registers) with a `flags` word of its own, and returns the result as a 32-bit 1 or 0, because the game tests all of `eax`:

| Ordinal | `flags` passed to `CanEquipItemPair` |
|---|---|
| 1080 | `CanEquipItemPairEnforceCharStatsOffHandRestriction` |
| 1081 | 0 |

### 4.6 `CheckInventorySlotItemRequirements` (1082)

Signature: forwarded unchanged to `game.fn.item_check_requirements`.

1. `r = game.fn.item_check_requirements(...)` with all arguments.
2. If `unit` and `r` are non-zero, `bodyLocation` is a weapon slot, and the unit has an inventory (`game.fn.unit_get_inventory`): `other` = the item equipped in the opposite weapon slot (`game.fn.inventory_get_equipped_item(inventory, opposite)`, may be null), where the opposite slots are `body_loc_right_hand` ↔ `body_loc_left_hand` and `body_loc_right_hand_alt` ↔ `body_loc_left_hand_alt` (all `game.const`). If `CanEquipItemPair(unit, item, other, bodyLocation, CanEquipItemPairEnforceCharStatsOffHandRestriction)` (SDK flag) is false, return 0.
3. Return `r`.

## 5. Chronicle and recipients

The Chronicle reward table is D2RLoader data:

| Entry | Category | Game state | Profile key |
|-|-|-|-|
| Uniques | `game.const.chronicle_category_uniques` | `game.const.state_chronicle_uniques_reward` | `Uniques Reward` |
| Sets | `game.const.chronicle_category_sets` | `game.const.state_chronicle_sets_reward` | `Sets Reward` |
| Runewords | `game.const.chronicle_category_runewords` | `game.const.state_chronicle_runewords_reward` | `Runewords Reward` |

The entries are visited in the order Uniques, Sets, Runewords. A Chronicle panel tab selects the entry whose category value equals the tab value; the panel has exactly these three tabs. Profile keys are read with `game.fn.profile_read_int(key, &out)` and written with `game.fn.profile_write_int(key, value)`.

`RewardState(state, category)` = `game.fn.chronicle_reward_state(state, category)` converted to an integer by truncation toward zero (the game function takes the reward-state pointer and a category byte and returns a float). Both call sites (5.2, 5.3) use this one signature.

### 5.1 `FormatItemEligibilityNotice` (1359)

`void FormatItemEligibilityNotice(void* out, Item* item, Unit* player, void* context)`.

Return without calling anything when `out`, `player` or `item` is null, `player` is not a Player or has no unit data (`game.field.unit.data`), `item` is not an Item or has no item data, or the item is identified (`game.const.item_flag_identified` in `game.field.item_data.flags`).

If the quality is Set or Unique, the item's record index (`game.field.item_data.file_index`) is not negative, the player's Chronicle tracker (`game.fn.chronicle_get_tracker(player)`) exists, and it already holds that record (`game.fn.chronicle_find_entry(tracker, category, fileIndex)` non-null, with `category` = Sets for Set and Uniques for Unique): return without calling the game. In every other case call original.

### 5.2 `PersistChronicleRewardSelection` (1097)

`uint64_t PersistChronicleRewardSelection(Panel* panel, void* event, void* contextA, void* contextB)`.

1. If `panel` is non-null, its owner (`game.field.chronicle_panel.owner`) is non-null, and its tab (the byte `game.field.chronicle_panel.tab`) is one of the three tabs:
   - `selected` = `RewardState(game.field.chronicle_panel.reward_state, tab) != 0`;
   - if `LocalPlayer()` exists: `e` = the entry for the tab; `value` = the owner's toggle (`game.field.chronicle_owner.reward_toggle`, a one-byte boolean); `changed` = `value` differs from whether the local player has `e`'s game state (`game.fn.unit_has_state`).
2. `r` = original with all arguments.
3. If `e` was found, `selected` and `changed`: `game.fn.profile_write_int(e.key, value)`.
4. Return `r`. Callers use only its boolean value.

### 5.3 `ReceiveChronicleUpdateWithRewardRestore` (1098)

`void ReceiveChronicleUpdateWithRewardRestore(const Packet* message)` — the game's handler for its Chronicle update message.

1. Call original with `message` first.
2. Stop unless `message` is non-null and its kind byte (`game.field.chronicle_update.kind`) is `game.const.chronicle_update_kind_reward`.
3. `player = game.fn.client_find_unit(game.field.chronicle_update.unit_id, Player)`; stop unless it is a Player whose data-version byte (`game.field.unit.data_version`) is `GameVersionRotw`.
4. Stop unless `LocalPlayer()` is null or is `player`.
5. `rewards` is the reward state stored inline in the player's unit data (`game.field.unit.data`), at `data + game.field.player_data.chronicle_reward_state`. For each entry in table order, when `RewardState(rewards, entry.category) != 0`:
   - `stored = 0; game.fn.profile_read_int(entry.key, &stored)`; `current = game.fn.unit_has_state(player, entry.state)`;
   - if `stored != current`: build the game's set-reward-state client command in a cleared buffer of `game.const.cmd_chronicle_reward_size` bytes, setting `game.field.cmd_chronicle_reward.opcode = game.const.cmd_chronicle_reward_opcode`, `.state = entry.state`, `.value = stored`, `.flag = (stored != 0 and entry is Runewords)`, and send it with `game.fn.client_send_command(buffer, game.const.cmd_chronicle_reward_size)`;
   - if `stored == 0`: `game.fn.profile_write_int(entry.key, 0)` (after the comparison above, whether or not a command was sent).

The inbound message and the outbound command are game wire formats; every field is a registry binding. When a binding of steps 2 to 5 is unbound, the export only calls the original and logs one error.

### 5.4 `IsChronicleRunewordPreview` (1101)

`bool IsChronicleRunewordPreview(const Unit* unit)`. True only when `unit` is an Item with item data whose flags (`game.field.item_data.flags`) include `game.const.item_flag_runeword` and `game.const.item_flag_chronicle_preview` and do not include `game.const.item_flag_range_preview`.

### 5.5 `IsPlayerItemRecipient` (1126)

`bool IsPlayerItemRecipient(const Unit* player, const Unit* item)`. False unless `player` is a non-null Player and `item` is a non-null Item with item data `data`. `id = game.fn.client_local_recipient_id()` must be non-zero. Return true when some recipient of the item equals `id` (`game.fn.item_data_recipient_at(data, i)` for `i < game.fn.item_data_recipient_count(data)`); else false, including when there are no recipients.

## 6. Loot filter panel

### 6.1 `OpenLootFilterItemPanel` (1042)

`void OpenLootFilterItemPanel(Panel* owner, uint32_t mode)` — `mode` 0 or 1 selects one of two views.

This export reads two D2RLoader tables: the **twin table**, up to four records `{equipmentPanel, twinPanel, dirty}`, and the **view table**, up to four records `{viewHost, view[2], layout[2]}` (one view and layout per mode). This group never fills them. They are filled by the D2RLoader UI code that adds its `LootFilterMiscItemPanel` (controller `LootFilterItemPanelMiscController`) next to the game's `LootFilterEquipmentPanel`; that code is outside this group and is reached through the cross-group dispatch table as `svc.ui.loot_filter_twin_table()` and `svc.ui.loot_filter_view_table()`. When no provider is present both tables are empty: step 8 skips the twin copy, and step 9 skips the view selection and treats `dirty` as clear, but the refresh rule in step 9 still applies.

1. Return if `mode > 1` or `owner` is null.
2. `rootPanel` = the panel `LootFilterItemPanel` under the root UI (`game.fn.ui_find_panel(*game.var.root_ui, "LootFilterItemPanel")`), or null when the root UI is null. This lookup happens before the message.
3. Set `game.field.loot_filter_owner.mode = mode`.
4. Post the UI message target `PanelManager`, command `OpenPanel`, argument `LootFilterItemPanel`. The target and command are game name tokens, not raw strings: each is built with `game.fn.ui_name_token_init(token, name)` into a buffer of `game.const.ui_name_token_size` bytes, the message is built with `game.fn.ui_message_build(message, targetToken, commandToken)` into a buffer of `game.const.ui_message_size` bytes, the argument is set with `game.fn.ui_message_set_argument(message, text)`, and the message is posted with `game.fn.ui_message_post`. The argument string the message then holds (at `game.field.ui_message.argument`) is freed with `game.fn.ui_free_block`. When a binding is missing or the layout constants exceed the buffers, nothing is posted. The names this export reads are also in the group's required list (`ol_cr_items_required`), so the host does not attach when one is unbound.
5. `panel = rootPanel`; when that is null and the root UI exists, look the panel up again after the message.
6. `entry = game.field.loot_filter_owner.entry`. If non-null: deactivate each child widget of the entry (`game.fn.loot_filter_entry_children`, `game.fn.widget_set_active(child, false)`), deactivate its preview widget (`game.field.loot_filter_entry.preview`) when present and clear that field, then call `game.fn.loot_filter_entry_set_mode(entry, mode)`.
7. Return if `panel` is null.
8. `previous = game.field.loot_filter_panel.entry`. If `previous` is non-null and differs from `entry`, deactivate its children and preview as in step 6. Set `game.field.loot_filter_panel.owner = owner` and `game.field.loot_filter_panel.entry = entry`; when the panel's controller (`game.field.loot_filter_panel.controller`) exists, set its `game.field.loot_filter_controller.entry = entry`. If `panel` is an `equipmentPanel` in the twin table with a twin, copy owner, entry and controller onto the twin.
9. If `entry`, the panel's view host (`game.field.loot_filter_panel.view_host`), the entry's widget (`game.field.loot_filter_entry.widget`) and the entry's root (`game.field.loot_filter_entry.root`) are all non-null:
   - **View selection.** When the view host is in the view table, its `view[mode]` is non-null, the view host's slot and context (`game.field.loot_filter_view.view_slot`, `.view_context`) are non-null, and the view host's current view (`.current_view`), current mode (`.mode`) or slot content differ from `view[mode]` and `mode`: if a different current view exists, call `game.fn.widget_leave(current, 0)` then `game.fn.widget_detach(current, 0)`; then set the slot content and `.current_view` to `view[mode]`, `.mode` to `mode`, and `.layout` to `layout[mode]`.
   - **Refresh.** If `rootPanel` was null, or the twin record's `dirty` is set, or `previous` differs from `entry`: call `game.fn.loot_filter_view_refresh(viewHost)` (which does nothing when the view host has no refresh handler), and clear `dirty` when `panel` is in the twin table.

## 7. Tooltips and stat ranges

### 7.1 `BuildItemTooltipWithStatRanges` (1099)

`GameString* BuildItemTooltipWithStatRanges(void* builderContext, char* textBuffer, GameString* out, Item* item, uint32_t builderFlags, uint8_t builderOptionA, uint8_t builderOptionB, void* compareSource, const CompareState* compare)` — the game's item-description builder signature.

1. If neither `ItemStatRanges` nor `MaximumSockets` is on: `r` = original; `TooltipCacheRecord(item, r, false)`; return `r`.
2. `identified` = `item` is non-null and its flags include `game.const.item_flag_identified`.
3. `rangeInfo = {false, null}` and `showRanges = false`. When `compareSource` is null, `ItemStatRanges` is on, `identified`, and `compare` is null or not active (the byte `game.field.compare_state.active`): `rangeInfo = AnalyseItemRanges(item)` (§7.7) and `showRanges = IsStatRangeModifierHeld()` (§7.7).
4. Scope `tls.property_overlay`: when `rangeInfo.has_ranges`, `showRanges`, `item`, and `rangeInfo.overlay_item` are all set, set `tls.property_overlay = {item, rangeInfo.overlay_item}`; otherwise clear it. Call `r` = original with all arguments, then unconditionally clear `tls.property_overlay` on scope exit.
5. `TooltipCacheRecord(item, r, identified and ItemStatRanges and InputSource() == KeyboardMouse and rangeInfo.has_ranges and not showRanges and game.fn.ui_show_modifier_hints())`; return `r`.

The default clean-room range analyzer returns `{false, null}`, adding no range lines or socket sections; when a range overlay item is supplied, `FormatItemPropertiesWithTooltipOverlay` (§7.2) redirects property formatting for `item` to `overlay_item` while the modifier is held.

### 7.2 `FormatItemPropertiesWithTooltipOverlay` (1109)

`uint64_t FormatItemPropertiesWithTooltipOverlay(Item* item, a2 … a10)`: the game passes ten arguments, and `a2` … `a10` are forwarded as pointer-sized values. If `tls.property_overlay` is set, its `from` is `item` and its `to` is non-null, use `to` instead of `item`. Return `game.fn.item_format_properties(item, a2, …, a10)`.

### 7.3 `DispatchWidgetTooltipWithStatRangeHint` (1100)

`uint64_t DispatchWidgetTooltipWithStatRangeHint(const char* text, void* placement, TooltipOptions* options, const char* footer)` — the game's show-tooltip call. `options` is the game's option block (`game.const.tooltip_options_size` bytes) or null.

1. `text` null → return original with `(null, placement, options, footer)`.
2. Copy `text` and `footer` (a null footer becomes `""`).
3. `(found, item, hint) = TooltipCacheLookup(text)`. If found, run the item-tooltip listeners: `svc.shared_event.run_item_tooltip_listeners(item, &contributions)` (SDK `ItemTooltipEvent`; a 65536-byte text capacity including the terminator; a failing listener logs `Plugin <id> failed in its item-tooltip listener.` and faults its owner).
4. If `found` and `hint`: `h = TryLocalize("d2rloader:D2RLoaderItemTooltipRangeHint")`; validate and format `h` in a single pass allowing only `%%` (unescaped to `%` identically for 0 or 1 `%s`) and at most one `%s` specifier (optional `-` and non-zero decimal width `<= 64`; no `*`, precision, length modifiers, or other conversions), substituting `Localize("holdShift")` for `%s` and truncating to 512 bytes. If valid and non-empty: `nl = TryLocalize("newline")` (null → `"\n"`) and prepend `formatted + nl` to `footer`. The footer is now changed.
5. If there are contributions, place each by the SDK contract (`region`, `position`, `anchor`, `fallback`, then `slot`, `priority`, registration order). Description and Attributes contributions edit `text` and start in neutral white; ActionFooter contributions edit `footer` without a neutral-white color prefix because the game renders footer text literally.
   - **Anchor lines.** An anchor's line is the first line of `text` that begins with the part before the first `%` of one of its game strings: Defense `ItemStats1h`; Damage `ItemStats1l`, `ItemStats1m`, `strItemStatThrowDamageRange`; ChanceToBlock `ItemStats1r`; Durability `ItemStats1d`; Quantity `ItemStats1i`; RequiredStrength `ItemStats1e`; RequiredDexterity `ItemStats1f`; RequiredLevel `ItemStats1p`; Sockets `Socketable`, `strItemModEtherealSocketed`.
   - **Regions.** Description `Top` is before the first line of `text`; Attributes `Bottom` is after its last line. Description `Bottom` and Attributes `Top` are both immediately after the last anchor line found, or after the item name line when no anchor line exists. AboveAnchor and BelowAnchor insert next to the anchor line, or follow `fallback` when the line is absent.
   - `text` or `footer` counts as changed when its bytes differ after placement.
6. Neither changed → return original with the original arguments. Otherwise call original with the edited text, `placement`, and an option block: a copy of `*options` (or a cleared block when `options` is null) with the byte `game.field.tooltip_options.has_footer` set when the final footer is non-empty. If that field is unbound, return the original with the original arguments. When `options` is null and the final footer is empty, pass null instead.

### 7.4 `BuildComparedItemTooltipWithStatRanges` (1115)

Arguments forwarded unchanged to `game.fn.item_build_compared_tooltip`; returns its result.

### 7.5 `UpdateInventoryItemControllerLegend` (1102)

`void UpdateInventoryItemControllerLegend(Widget* widget)`.

1. Call original with `widget`; `item = game.fn.ui_hovered_item(widget, null)`. The second parameter of `ui_hovered_item` is an optional out pointer for the hovered grid cell; the function writes through it whenever it is non-null, so it must be passed explicitly.
2. Stop unless `ItemStatRanges` is on.
3. Continue only when `item` is identified, `AnalyseRanges(item)` is true, and `InputSource()` is Controller.
4. `legend = game.fn.ui_controller_legend()`; stop if null. `t = TryLocalize("d2rloader:D2RLoaderControllerPromptItemRanges")`; stop if null. `controller = game.fn.input_current_controller()`; stop if null. `glyph = game.fn.input_button_glyph(controller, game.const.button_right_trigger)`; stop if 0.
5. Build a legend entry in a cleared buffer of `game.const.legend_entry_size` bytes: `game.field.legend_entry.button = glyph` and the 64-bit `game.field.legend_entry.count = 1`. The game string at `game.field.legend_entry.text` starts empty on its own inline buffer: `game.field.string.data` points at `game.field.string.inline_buffer`, `game.field.string.size` is 0, and `game.field.string.capacity` is `game.const.string_inline_capacity` with the top bit set (not owned). Assign with `game.fn.string_assign(&string, t, length of t)` and call `game.fn.ui_legend_add(legend, &entry)`. If the top capacity bit is now clear, release the string's data through slot `game.const.allocator_free_slot` of the virtual table of `game.fn.default_allocator()`. When a binding of this step is unbound, add no entry and log one error.

### 7.6 `ResolveInventoryItemTooltipDropText` (1057)

`const char* ResolveInventoryItemTooltipDropText(const StringView* key)` — `key` is the game's string view (`game.field.string_view.data`, `game.field.string_view.size`).

If `svc.panel.player_page_open_with_stock_inventory()`: look up `"InventoryItemTooltipAppenderMove"`. Otherwise, if `key` and its data are non-null, look up `key`. Return the string when found; otherwise `*game.var.missing_string_text` when non-null, else `""`.

### 7.7 Section 7 internals (internal to this group)

- `TooltipCacheRecord(item, text, hint)` stores `{text, item, hint}` in a per-thread cache; a later record for the same text replaces the older one.
- `TooltipCacheLookup(displayed)` returns the newest record whose text is a prefix of `displayed`, or not found.
- `AnalyseItemRanges(item)` returns `{bool has_ranges, Item* overlay_item}`; the default clean-room stub returns `{false, null}`. `AnalyseRanges(item)` returns `AnalyseItemRanges(item).has_ranges`.
- `IsControllerRightTriggerHeld()` resolves optional bindings `game.fn.input_controller_button_down`, `game.fn.input_current_controller`, `game.fn.client_local_player_index`, and `game.const.button_right_trigger` (failing closed to `false` if any is unbound, if the controller manager is null, if the local player index is outside `0..7`, or if the button mask is `0`), then returns `input_controller_button_down(ctrl, uint32_t(idx), button_right_trigger)`.
- `IsKeyboardShiftHeld()` resolves optional bindings `game.fn.input_key_down` and `game.const.vk_shift` (failing closed to `false` if either is unbound or `vk_shift == 0`), then returns `input_key_down(vk_shift)`.
- `IsStatRangeModifierHeld()` returns `IsControllerRightTriggerHeld()` when `InputSource() == Controller`, and `IsKeyboardShiftHeld()` otherwise.

## 8. Helpers and ownership

**Implemented in this group** (`compat/d2rcore/items/`): `Localize`, `LocalPlayer`, `InputSource`, `tls.inactive_charm_pending`, `tls.property_overlay`, the tooltip cache and `AnalyseRanges` (§7.7), contribution placement (§7.3 step 5), the Chronicle table (§5), `ConfirmCustomPagePlacement` (§3.6), and `CustomPageGridActivate` and `PageGridMove` (below).

**Provided by open services** (OpenLoaderCore, through the cross-group dispatch table), with the contracts below: `svc.inventory.*` (Inventory service 5), `svc.panel.*` (Panel service 4), `svc.shared_event.*` (SharedEvent service 9), `svc.item_interaction.*` (ItemInteraction service 17), `svc.ui.*` (§6.1 tables) and `svc.settings.items`. Group 02 `CanEquipItemPair` comes from the export table. Tests stub each of them on the fakegame.

Types: `InvResult` = SDK `Inventory::Result` (Success 0, InvalidArgument 1, Unsupported 2, Unavailable 3, Conflict 4, NotFound 5, Busy 6, OwnerInactive 7, OwnerMismatch 8, StaleHandle 9, CallbackFault 10, PolicyRejected 11). `PageUse` = `{handle, revision, w, h}` (all zero = none). `OwnerKey` = the host's plugin-owner key (opaque, copyable). `PageHandle` = SDK `PageRegistrationHandle`. `ResolvedPage` = `{Unit* player, w, h}`. `GridClaim` = `{OwnerKey owner, PageHandle page, Widget* grid, bool set}`. `GridClass` = Native 0, Bound 1, NativeWhileBound 2, Orphan 3. `ItemList` = an ordered list of `Item*` with a count. `Contribution` = `{ItemTooltipRegion region, ItemTooltipPosition position, ItemTooltipAnchor anchor, ItemTooltipFallback fallback, int32 priority, int32 slot, uint64 sequence, string text}` (SDK enums; `sequence` = registration order).

| Helper | Signature | Behaviour and results |
|-|-|-|
| `svc.inventory.acquire_page_use` | `PageUse ()` | A use of the Active, Configured page; all zero when none. Each non-zero use must be released. |
| `svc.inventory.page_use_valid` | `bool (PageUse)` | True while the page named by the use is still the active configured page at the same revision. |
| `svc.inventory.release_page_use` | `void (PageUse)` | Ends a use; a zero use or another page's use is ignored. |
| `svc.inventory.native_grid_dimensions` | `bool (uint32* w, uint32* h)` | True and both written when the page is Active, Configured and each dimension is 1..16; marks the native grid used. False otherwise, outputs untouched. |
| `svc.inventory.page_cell_of` | `bool (Item* item, PageUse use, int32* x, int32* y)` | True with the item's top-left page cell when the item is stored in the use's page. |
| `svc.inventory.page_snapshot` | `bool (void* inventory, PageUse use, ItemList* out)` | Lists each item placed on the page (one entry per item, at its top-left cell, row-major, at most `w*h` entries). False when the inventory or use is invalid. |
| `svc.inventory.page_snapshot_consistent` | `bool (void* inventory, const ItemList* list)` | True when every listed item is still stored in `inventory` on `CustomPage` and occupies only cells inside the page. |
| `svc.inventory.resolve_page` | `InvResult (OwnerKey owner, PageHandle page, ResolvedPage* out)` | Success with the local player and page size; NotFound, OwnerMismatch, Busy (not Active), Unavailable (no valid use or player), Unsupported (size or native grid mismatch). |
| `svc.inventory.local_page_move` | `InvResult (OwnerKey owner, PageHandle page, LocalPlayerPageMoveKind kind, uint32 x, uint32 y)` | Moves between cursor and page cell like SDK `executeLocalPlayerMove`; PolicyRejected when the page item policy rejects; Busy, Unavailable, InvalidArgument, NotFound otherwise. |
| `svc.inventory.move_stock_to_page` | `InvResult (OwnerKey owner, PageHandle page, int32 x, int32 y)` | Moves the stock-inventory item at grid cell `x,y` to the first free page cell; same result set as `local_page_move`. |
| `svc.inventory.move_page_to_stock` | `InvResult (OwnerKey owner, PageHandle page, int32 x, int32 y)` | Moves the page item at `x,y` to the first free stock-inventory cell; same result set. |
| `svc.inventory.evaluate_item_policy` | `InvResult (PageHandle page, Item* item, ItemPlacementReason reason, ItemPolicyDecision* decision)` | Success with Allow when no policy callback; otherwise the callback's decision. InvalidArgument (null or bad reason), NotFound, Busy, CallbackFault. |
| `svc.inventory.charm_container_active` | `bool (uint8 page)` | As in §4.2. |
| `svc.inventory.inactive_charm_tint` | `uint32 ()` | Configured `PlayerPageInactiveCharmTint` of the Active page, else Default. |
| `svc.panel.classify_grid_widget` | `GridClass (Widget* grid, GridClaim* out)` | Native: stock grid, no bound page grid present. Bound: `grid` is an Active panel's bound page grid. NativeWhileBound: stock grid while a bound page grid is present (the claim names that grid). Orphan: null grid, or a page-mode grid no binding claims. `out` (may be null) is filled for Bound and NativeWhileBound and cleared otherwise. |
| `svc.panel.apply_page_grid` | `uint32 (Widget* grid, const ResolvedPage* page)` | Sizes `grid` to the page and sets page mode; 0 on success, non-zero otherwise. |
| `svc.panel.grid_accepts_page` | `bool (Widget* grid, const ResolvedPage* page)` | True when `grid` is a stock grid whose owner unit is `page.player`. |
| `svc.panel.player_page_open_with_stock_inventory` | `bool ()` | True when panel `PlayerInventoryExpansionLayout` or `PlayerInventoryOriginalLayout` is visible and active and some Active panel's bound page grid is present. |
| `svc.shared_event.run_item_tooltip_listeners` | `bool (Item* item, std::vector<Contribution>* out)` | Runs every active item-tooltip listener for `item` per SDK `ItemTooltipEvent` (65536-byte buffer); appends one contribution per non-empty result; false when `item` is null. A faulting listener is logged and its owner faulted; the others still run. |
| `svc.item_interaction.dispatch_inventory_use` | `bool (Widget* grid, uint64 cell, Item* item)` | Builds SDK `ItemInteractionEvent` (Activate; container and page from the item location; cell) and runs listeners highest priority first; true when one returns Consume. |
| `svc.item_interaction.dispatch_belt_use` | `bool (Unit* player, Item* item, uint32 beltSlot)` | Same, container Belt, cell `beltSlot, 0`. |
| `svc.ui.loot_filter_twin_table` | `span<TwinRecord> ()` | The twin table of §6.1; empty when no provider. |
| `svc.ui.loot_filter_view_table` | `span<ViewRecord> ()` | The view table of §6.1; empty when no provider. |
| `svc.settings.items` | `ItemSettings ()` | `{bool show_ground_sockets, display_item_levels, item_stat_ranges, maximum_sockets}` (§9.1). |

1. `native_grid_dimensions(&w, &h)` succeeds only when the page is Active and Configured with each dimension 1..16; it writes both and marks the native grid used.
2. `CustomPageGridActivate(grid, cell)`: `k = svc.panel.classify_grid_widget(grid, &claim)`; `ctrl = game.fn.input_key_down(game.const.vk_control)`.
   - `Native` → not handled.
   - `Orphan` → handled; nothing done.
   - `Bound` → always handled. It acts only when `grid` is non-null, both cell coordinates are non-negative, the page resolves (`svc.inventory.resolve_page(claim.owner, claim.page) → page`), the cell is inside the page, and `svc.panel.apply_page_grid(grid, &page) == 0`. Then: with `ctrl` and the claim set, `svc.inventory.move_page_to_stock(claim.owner, claim.page, x, y)`; otherwise `r = svc.inventory.local_page_move(claim.owner, claim.page, kind, x, y)` with `kind = PageToCursor` when the player has no inventory (`game.fn.unit_get_inventory(page.player)`) or no cursor item (`game.fn.inventory_get_cursor_item`), else `CursorToPage`. When `r` is PolicyRejected, raise the refusal feedback `game.fn.client_unit_feedback(game.field.unit.id of page.player, game.fn.unit_get_type(page.player), game.const.unit_feedback_refused)`.
   - `NativeWhileBound` → handled only when `ctrl`, `grid` is non-null, both cell coordinates are non-negative, the claim is set with a non-null `claim.grid`, the cell is inside `grid` (`game.field.grid_widget.columns`, `game.field.grid_widget.rows`), the page resolves, `svc.panel.grid_accepts_page(grid, &page)` holds and `svc.panel.apply_page_grid(claim.grid, &page) == 0`. Then `r = svc.inventory.move_stock_to_page(claim.owner, claim.page, x, y)`, raising the refusal feedback when `r` is PolicyRejected. In every other case not handled.
3. `PageGridMove(claim, grid, cell, kind)` returns Unavailable for a null grid, a null cell, negative coordinates, an unresolved page, a cell outside the page, or `svc.panel.apply_page_grid(grid, &page) != 0`; otherwise the `local_page_move` result, raising the refusal feedback when it is PolicyRejected.

## 9. D2RLoader's own data

### 9.1 Settings (`d2rloader.toml`, `[d2rcore.items]`; a mod may override)

| Key | Default | Name in this spec |
|-|-|-|
| `show_ground_sockets` | `false` | `ShowGroundSockets` |
| `display_item_levels` | `false` | not used by this group; handled in `tables` via `ItemsTxt.ShowLevel` |
| `item_stat_ranges` | `true` | `ItemStatRanges` |
| `maximum_sockets` | `true` | `MaximumSockets` |
| `floor_item_display_limit` | `32` | not used by this group; noname §12.2 (ordinal 217). An integer from 32 to 128, applied on config reload; anything else is rejected with "… an integer from 32 to 128" and the previous value stays |

### 9.2 String resources (namespace `d2r`)

`d2rloader:D2RLoaderGroundSocketCount` (one integer), `d2rloader:D2RLoaderItemTooltipRangeHint` (one string: the hold-key name), `d2rloader:D2RLoaderControllerPromptItemRanges`, `d2rloader:D2RLoaderItemTooltipStaffModPossibility`, `d2rloader:D2RLoaderItemTooltipPossibleBaseRolls`.

### 9.3 Profile keys

`Uniques Reward`, `Sets Reward`, `Runewords Reward` (integers 0 or 1).

## 10. Game-side bindings

`game.fn`: `original_<export>` for every export except 1042, 1053, 1054, 1057, 1080, 1081, 1082, 1094, 1101, 1109, 1115, 1126 and 1223; `string_lookup_by_key`, `string_assign`, `default_allocator`, `stat_desc_order_resize`, `unit_get_type`, `unit_get_mode`, `unit_get_base_stat`, `unit_get_inventory`, `unit_has_state`, `item_get_data`, `item_get_page`, `item_get_location`, `item_is_type`, `item_is_usable`, `item_check_requirements`, `item_format_properties`, `item_build_compared_tooltip`, `item_data_recipient_count`, `item_data_recipient_at`, `inventory_get_belt_item`, `inventory_get_equipped_item`, `inventory_get_cursor_item`, `inventory_find_placement`, `client_local_player_index`, `client_player_by_index`, `client_local_player_unit`, `client_find_unit`, `client_send_command`, `client_local_recipient_id`, `client_unit_feedback`, `chronicle_get_tracker`, `chronicle_find_entry`, `chronicle_reward_state`, `profile_read_int`, `profile_write_int`, `ui_item_at_grid_cell`, `ui_hovered_item`, `ui_find_panel`, `ui_name_token_init`, `ui_message_build`, `ui_message_set_argument`, `ui_message_post`, `ui_free_block`, `ui_controller_legend`, `ui_legend_add`, `ui_show_modifier_hints`, `widget_set_active`, `widget_leave`, `widget_detach`, `loot_filter_entry_children`, `loot_filter_entry_set_mode`, `loot_filter_view_refresh`, `input_key_down`, `input_current_controller`, `input_button_glyph`, `input_controller_button_down`.

`game.var`: `missing_string_text`, `root_ui`, `session` (the inline session object: the address is the session, nothing is read through it).

`game.field`: `root_ui.input_source`; `session.role`; `string_view.data`, `string_view.size`; `unit.id`, `unit.data`, `unit.flags2`, `unit.data_version`, `ui_message.argument`; `player_data.chronicle_reward_state`; `item_data.quality`, `item_data.flags`, `item_data.file_index`, `item_data.body_location`, `item_data.page`, `item_data.owner_inventory`; `inventory.owner`, `inventory.cursor_item`, `inventory.is_valid`, `inventory.node_list`, `inventory.first_node`; `item_location.kind`, `item_location.page`, `item_location.x`, `item_location.y`, `item_location.body_location`; `tables.item_stat_cost_count`, `tables.item_stat_desc_order`; `item_stat_cost.desc_func`, `item_stat_cost.desc_priority`; `unique_record.carry_one_group`; `grid_info.columns`, `grid_info.rows`; `grid_widget.columns`, `grid_widget.rows`; `compare_state.active`; `tooltip_options.has_footer`; `legend_entry.button`, `legend_entry.count`, `legend_entry.text`; `string.data`, `string.size`, `string.capacity`, `string.inline_buffer`; `chronicle_panel.owner`, `chronicle_panel.tab`, `chronicle_panel.reward_state`; `chronicle_owner.reward_toggle`; `chronicle_update.kind`, `chronicle_update.unit_id`; `cmd_chronicle_reward.opcode`, `cmd_chronicle_reward.state`, `cmd_chronicle_reward.value`, `cmd_chronicle_reward.flag`; `loot_filter_owner.mode`, `loot_filter_owner.entry`; `loot_filter_entry.preview`, `loot_filter_entry.widget`, `loot_filter_entry.root`; `loot_filter_panel.owner`, `loot_filter_panel.entry`, `loot_filter_panel.controller`, `loot_filter_panel.view_host`; `loot_filter_controller.entry`; `loot_filter_view.view_slot`, `loot_filter_view.view_context`, `loot_filter_view.current_view`, `loot_filter_view.mode`, `loot_filter_view.layout`.

`game.const`:
- unit and item values: `unit_type_player`, `unit_type_item`, `item_mode_stored`, `item_mode_on_ground`, `item_mode_dropping`, `item_quality_normal`, `item_quality_superior`, `item_quality_set`, `item_quality_unique`, `item_page_inventory`, `item_page_custom`, `item_type_charm`, `stat_num_sockets`, `state_relocation_blocked`, `item_location_kind_stored`;
- body locations: `body_loc_none`, `body_loc_right_hand`, `body_loc_left_hand`, `body_loc_right_hand_alt`, `body_loc_left_hand_alt`;
- data versions: `data_version_classic`, `data_version_lod`, `data_version_rotw` (equal to the SDK `GameVersion*` values);
- flags and masks: `item_flag_identified`, `item_flag_runeword`, `item_flag_chronicle_preview`, `item_flag_range_preview`, `ui_name_token_size`, `ui_message_size`, `unit_flag_dead`, `unit_flag_pending_removal`, `session_role_listen_bit`, `session_role_offline`;
- capacities and record sizes: `item_name_capacity`, `belt_slot_count`, `grid_info_size`, `item_location_size`, `tooltip_options_size`, `legend_entry_size`, `string_inline_capacity`, `allocator_free_slot`, `cmd_chronicle_reward_size`;
- input and UI: `input_source_controller`, `button_right_trigger`, `vk_control`, `vk_shift`, `grid_highlight_red`, `grid_highlight_green`, `grid_highlight_blue`, `grid_highlight_yellow`, `grid_highlight_pale_red`, `unit_feedback_refused`, `text_color_escape` (optional; defaults to `0xE07E`);
- Chronicle: `chronicle_category_uniques`, `chronicle_category_sets`, `chronicle_category_runewords`, `state_chronicle_uniques_reward`, `state_chronicle_sets_reward`, `state_chronicle_runewords_reward`, `chronicle_update_kind_reward`, `cmd_chronicle_reward_opcode`.

## 11. Synthetic test vectors (fakegame)

Vectors use the fakegame's own constant values; names below are the `game.const` names.

| # | Export | Setup | Call | Expected |
|-|-|-|-|-|
| V1 | 1006 | `ShowGroundSockets` on; item Normal, OnGround, base sockets 3; original writes `"Test Blade"`; key text `" (%d)"` | `GetItemName(item, buf)` | `buf == "Test Blade (3)"` |
| V2 | 1006 | as V1, quality Magic | same | `buf == "Test Blade"` |
| V3 | 1006 | as V1, setting off | same | `buf == "Test Blade"` |
| V4 | 1223 | 5 rows; desc_func `[1,0,1,1,1]`; desc_priority `[5,9,2,5,-1]` | build | resize gets the embedded list's address and 4; data holds `[4,2,0,3]` |
| V4b | 1223 | row 0: priority 1, function 1, next byte 0x40; row 1: function 0, next byte 0x7f; row 2: priority 2, function 1 | build | row 1 left out; order `[0,2]` |
| V4c | 1223 | no rows | build | resize gets 0; no id is written |
| V5 | 1223 | 32769 rows | build | fatal message; process aborts |
| V6 | 1054 | charm on InventoryPage; policy PlayerPageOnly active; requirements 1 | call | 0 |
| V7 | 1054 | charm on CustomPage; same policy | call | 1 |
| V8 | 1054 | no page registered; charm on InventoryPage | call | 1 |
| V9 | 1053 | as V6 | call | 0; pending set |
| V10 | 1056 | pending; tint Red; highlight Red | call | original gets Red; pending cleared |
| V11 | 1056 | pending; tint Default; highlight Red | call | original gets Yellow |
| V12 | 1056 | pending; tint Green; highlight Red; grid Bound; item; policy Reject | call | original gets Red |
| V13 | 1056 | pending; tint Green; highlight Red; grid Native | call | original gets Green |
| V14 | 1056 | pending; tint value 6; highlight Red | call | original gets Yellow |
| V15 | 1056 | no pending; highlight Green; grid Orphan | call | original gets Red |
| V16 | 1094 | groups 7 and 7; stock charms active | call | true |
| V17 | 1094 | groups 0 and 0 | call | false |
| V18 | 1046 | custom page record id; page 4×3 active | call with out | 1; columns 4, rows 3, rest cleared |
| V19 | 1046 | custom page record id; out null | call | `2147483648` |
| V20 | 1046 | id 2 | call | original result |
| V21 | 1055 | local player; CustomPage; page 4×3 active | call | `2147483648` |
| V22 | 1055 | CustomPage; page not active | call | original result |
| V23 | 1045 | model null | call | original result |
| V24 | 1045 | item on InventoryPage | call | original result |
| V25 | 1045 | item stored in cell 1,2 of an active 4×3 custom page; location equal; placement returns the item at 1,2; offline session | call | 1; original not called; page use released |
| V26 | 1048 | item at cell; interaction listener consumes | call | original not called |
| V27 | 1048 | no item; grid Native | call | original called |
| V28 | 1048 | no item; grid Orphan | call | original not called |
| V29 | 1049 | grid Orphan | put | false; original not called |
| V30 | 1049 | grid Native | put | original result |
| V31 | 1050 | grid Bound; page 4×3; cell 1,1 | pickup | `local_page_move(..., PageToCursor, 1, 1)`; original not called |
| V32 | 1050 | grid Native | pickup | original called |
| V33 | 1080 | `CanEquipItemPair` stub returns true | call with args A..D and junk in a fifth slot | stub got A..D and the enforce flag; result 1 |
| V34 | 1081 | stub returns false | call with args A..D and junk in a fifth slot | stub got A..D and flags 0; result 0 |
| V35 | 1371 | slot equal to `belt_slot_count` | call | original called |
| V36 | 1371 | slot 2; belt item; listener consumes | call | original not called |
| V37 | 1082 | bodyLocation right hand; left hand holds X; `CanEquipItemPair` false; requirements 1 | call | 0; stub got `(unit, item, X, right hand, EnforceCharStatsOffHandRestriction)` |
| V38 | 1082 | bodyLocation not a weapon slot; requirements 1 | call | 1 |
| V39 | 1101 | runeword + chronicle preview, no range preview | call | true |
| V40 | 1101 | all three flags | call | false |
| V41 | 1126 | recipients `[11, 22]`; local id 22 | call | true |
| V42 | 1126 | no recipients; local id 22 | call | false |
| V43 | 1359 | identified Unique | call | original not called |
| V44 | 1359 | unidentified Unique, record 5 in tracker | call | original not called |
| V45 | 1359 | unidentified Rare | call | original called |
| V46 | 1098 | reward kind; Rotw player without Uniques state; `Uniques Reward` = 1; reward state non-zero for Uniques only | call | one command: Uniques state, value 1, flag 0; no profile write |
| V47 | 1098 | as V46, stored 0, Uniques state present | call | command: Uniques state, value 0, flag 0; `Uniques Reward` written 0 |
| V48 | 1098 | a message kind other than reward | call | original only |
| V49 | 1097 | Uniques tab; reward state non-zero; toggle on; Uniques state absent | call | original first; `Uniques Reward` written 1 |
| V50 | 1057 | player page panel open with stock inventory | call(key `"x"`) | lookup of `InventoryItemTooltipAppenderMove` |
| V51 | 1057 | null key; nothing open | call | missing text, else `""` |
| V52 | 1109 | overlay `{A, B}` | call(A) | `item_format_properties(B)` |
| V53 | 1109 | overlay `{A, B}` | call(C) | `item_format_properties(C)` |
| V54 | 1100 | no cache record | call | original with identical arguments |
| V55 | 1100 | cache record hint true; hint `"Hold %s"`; `holdShift` `"Shift"`; footer `"F"`; no listeners | call | original receives footer `"Hold Shift\nF"`, options with has_footer set |
| V56 | 1099 | both range settings off | call | original result; cache record hint false |
| V57 | 1099 | `ItemStatRanges` on; Ctrl held; item identified | call | original result; cache record hint false |
| V58 | 1102 | `ItemStatRanges` off | call | original only; no legend entry |
| V59 | 1102 | `ItemStatRanges` on; controller input; identified item | call | original only; no legend entry |
| V60 | 1115 | compared-tooltip stub | call with args A..I | stub got A..I; result passed back |
| V61 | 1042 | mode 2 | call | no effect |
| V62 | 1042 | mode 1; owner without entry; panel found before message | call | owner mode 1; one `PanelManager`/`OpenPanel`/`LootFilterItemPanel` message; panel owner set; no refresh |
