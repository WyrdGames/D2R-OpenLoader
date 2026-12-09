# D2RCore compatibility spec — Group 09: Frontend and character launch

Exports: 3. Target directory: `compat/d2rcore/frontend/`.

## 0. Conventions

- **Calling convention.** Every export uses the Microsoft x64 calling convention. Names are undecorated C names exported at the listed ordinals.
- **Bindings.** An implementation reaches the game only through the binding registry: `game.fn.<name>` (game function), `game.var.<name>` (game global), `game.field.<struct>.<name>` (field of a game structure, through the registry accessor) and `game.const.<name>` (host-supplied game constant).
- **Original.** `game.fn.original_<export>` is the game routine that the export replaces. The originals are called only where this spec says so, with the arguments it lists.
- **Scope.** These exports add D2RLoader's character-environment check in front of the game's offline character launch. They have no online, sign-in or account path. Any such path in the game stays with the original routines, and this group neither changes nor examines it. Any login, Battle.net, licence or DRM path is **unsupported** here.
- **Settings and log.** `DevLog(category)` is true when both `[d2rloader.developer.logs] enabled` and `[d2rloader.developer.logs] <category>` are true in `d2rloader.toml`. `Log(level, text)` writes one line to D2RLoader's own log through the seam.
- **Bool returns.** Only the low 8 bits of a `bool` return value are defined.

## 1. Export index

| Ordinal | Name | Route | Section |
|-|-|-|-|
| 1103 | `PrepareFrontendCharacterLaunchWithEnvironmentWarning` | `prepare` (1) | 3.1 |
| 1066 | `LaunchFrontendCharacterWithEnvironmentWarning` | `direct` (2) | 3.2 |
| 1067 | `LaunchSelectedFrontendCharacterWithEnvironmentWarning` | `selected` (3) | 3.3 |

## 2. Model

### 2.1 Game-side terms

- **Character reference** (`CharRef`): the game's opaque reference to a frontend character, `game.const.char_ref_size` bytes, copied whole. It has the fields `game.field.char_ref.kind` and `game.field.char_ref.index`. A reference whose kind is `game.const.char_ref_kind_list` indexes the frontend character list.
- **Frontend list**: `game.var.frontend_character_list`, a game vector (`.data`, `.count`) of entry pointers. An entry may be null.
- **Entry fields**: `game.field.frontend_character.name` (NUL-terminated), `.source`, `.tag`, `.progress_flags`, `.mode`.
- `EntryAt(ref) = game.fn.frontend_character_at(ref)`, which may return null.
- `NeedsDifficultyChoice(e)` is true when `(e.progress_flags & game.const.progress_difficulty_mask) ≥ T`, where `T = game.const.progress_difficulty_choice_classic` if `e.mode == game.const.frontend_mode_classic`, else `game.const.progress_difficulty_choice_other`.
- `FindByName(name)` returns the position of the first non-null list entry whose name equals `name` ignoring ASCII case. It returns "none" when there is no such entry or the position is ≥ 2^31.
- `DifficultyPanelActive()` is true when `*game.var.root_ui` is non-null, `p = game.fn.ui_find_panel(*game.var.root_ui, "CharacterDifficultyModal")` is non-null and `game.field.panel.active` of `p` is non-zero.

### 2.2 D2RLoader's own launch context

`LaunchContext` = `{ ref: CharRef, name: char[256], tag, arg: uint64, launchArg: uint32, route: uint8 }`. `route` 0 means empty. Names copy at most 255 bytes and are always NUL-terminated. Names compare with `strncmp(…, 256)`.

The core keeps these process-wide slots:

| Slot | Set by | Meaning |
|-|-|-|
| `Pending` | §3.1 waiting path | The character chosen before the game's difficulty modal opened |
| `Approved` | §4.2 Continue, route 1 | A character that passed the warning and is waiting for its launch |
| `Warning` | §4.1 | The launch held behind the warning modal |
| `RememberedName[256]` | §4.3 | The character re-selected after a cancelled warning |
| `DifficultyPanelOpen` | §3.1 | The game's difficulty modal is open for `Pending` |
| `FrontendRefreshRequested` | §2.4 `AbortLaunch` | The frontend should reload its character list (consumed by the frontend tick in another group) |

"Take X" means: copy the slot, then clear it (all bytes zero) before using the copy.

`ClearRemembered(name)`: if `RememberedName` is non-empty and equals `name` ignoring ASCII case, zero it.

### 2.3 Interfaces owned by other groups

These are called through the seam's cross-group dispatch.

- `charenv.resolve(ref, nameHint, label) → R{ ref, record, status }` (saves, group 05). It refreshes the offline summary of the character from disk. `record` is that character's frontend entry. `status` is one of 0 `reloaded`, 1 `added`, 2 `online`, 3 `invalid-character`, 4 `character-changed`, 5 `disk-read-failed`, 6 `cache-file-not-found`, 7 `save-container-unavailable`, 8 `record-add-failed`. **Usable** means `record` is non-null and `status ≤ 2`. When a list-kind reference is not usable, resolve itself logs `WARN` `Offline character launch cancelled: route=<label> result=<status name>.` and may call `AbortLaunch` (§2.4).
- `charenv.check(record) → { sidecar_status: uint8, issues: uint32 }` (saves, group 05; the `.d2rl` sidecar comparison). **Blocking** means `issues ≥ 32`. Bits 0–4 are advisory.
- `saves.arm_character_backups(record)` (group 05). It prepares the backup paths for the character's save and shared stashes before the game loads them.
- `session.reset_launch_staging()` and `session.stop_hosting_and_reset()` (network and session, group 10).
- `trace.event(label, text)` and `trace.end()` (group 10). The event is recorded only while `DevLog(hosting)` is true and a hosting trace is active.

### 2.4 Helpers

- `Result(route, result)`: let `t = "Character environment launch check: route=<route> result=<result>."`. Call `trace.event("Character launch", t)`, and if `DevLog(character_environment)`, `Log("INFO", t)`.
- `Detail(route, record, check)`: if `DevLog(character_environment)`, log `INFO` with the text `Character environment launch check: route=<route> name="<record name, at most 256 bytes>" source=<record.source> sidecar-status=<check.sidecar_status> issues=0x<check.issues as 8 upper-case hex digits>.`, formatted into 384 bytes.
- `AbortLaunch()`: clear `Warning`, `Approved` and `Pending`; reset the warning modal's content (§4.1); set `DifficultyPanelOpen = false`; call `session.stop_hosting_and_reset()`; set `FrontendRefreshRequested = true`.
- `UsePending(p) → ref or abort` (the pending-name recovery shared by §3.2 and §3.3):
  1. `e = EntryAt(p.ref)`. If `e` is non-null and `strncmp(e.name, p.name, 256) == 0`, use `p.ref`.
  2. Otherwise, if `p.ref.kind ≠ char_ref_kind_list` or `p.name` is empty, abort.
  3. Otherwise `i = FindByName(p.name)`. If none, abort. Else use `p.ref` with `index = i`.

  **Abort** means: `Log("WARN", "Offline character launch cancelled because the character chosen before difficulty selection is no longer available.")`, then `AbortLaunch()`, and the export returns (§3.2 returns false).
- `Gate(route, R, launch)`: the common tail.
  1. `check = charenv.check(R.record)`. `Detail(route, R.record, check)`.
  2. If not blocking: `ClearRemembered(R.record.name)`, `saves.arm_character_backups(R.record)`, then `launch()`.
  3. If blocking: `ShowWarning(route, …, R, check)` (§4.1).

## 3. Exports

### 3.1 `PrepareFrontendCharacterLaunchWithEnvironmentWarning` (1103)

`void PrepareFrontendCharacterLaunchWithEnvironmentWarning(CharRef* ref)`

1. `session.reset_launch_staging()`. Clear `Approved` and `Pending`. `DifficultyPanelOpen = false`.
2. If `ref` is null: `Result("prepare", "no-character-index")`. Return.
3. **Waiting for difficulty.** If `e = EntryAt(ref)` is non-null and `NeedsDifficultyChoice(e)`:
   1. `Result("prepare", "waiting-for-difficulty")`.
   2. `Pending = { ref: *ref, name: e.name, tag: e.tag, arg: 0, launchArg: 0, route: 1 }`.
   3. `game.fn.original_PrepareFrontendCharacterLaunchWithEnvironmentWarning(ref)`.
   4. If `DifficultyPanelActive()`, set `DifficultyPanelOpen = true`. Otherwise clear `Pending` and set `DifficultyPanelOpen = false`. Return.
4. `R = charenv.resolve(ref, null, "prepare")`. If not usable: `Result("prepare", "record-not-found")`. If `ref.kind ≠ char_ref_kind_list`, also call the original with `ref`. Return.
5. `Gate("prepare", R, launch = original(&R.ref))`. A blocking check calls `ShowWarning` with route 1, `arg` 0 and `launchArg` 0.

### 3.2 `LaunchFrontendCharacterWithEnvironmentWarning` (1066)

`bool LaunchFrontendCharacterWithEnvironmentWarning(uint32_t launchArg, CharRef* ref)`

1. Take `Pending` into `p`. `DifficultyPanelOpen = false`.
2. If `p.route == 0`: if `ref` is null, `Result("direct", "no-character-index")` and return false. Otherwise use `ref`, with no name hint.
3. If `p.route ≠ 0`: `ref = UsePending(p)`, which may abort and return false. The name hint is `p.name`.
4. `R = charenv.resolve(ref, nameHint, "direct")`. If not usable: `Result("direct", "record-not-found")`. If `ref.kind == char_ref_kind_list`, return false. Otherwise call `game.fn.original_LaunchFrontendCharacterWithEnvironmentWarning(launchArg, ref)` and return true; the original's result is ignored.
5. If `p.route ≠ 0`, `R.ref.kind == char_ref_kind_list` and `R.ref.index < 2^31`: `game.fn.frontend_select_character(R.ref.index)`.
6. **Already confirmed.** Take `Approved` into `a`. If `a.route ≠ 0`, `a.ref.kind == R.ref.kind`, `a.ref.index == R.ref.index` and `strncmp(R.record.name, a.name, 256) == 0`: `ClearRemembered(R.record.name)`, `saves.arm_character_backups(R.record)`, call the original with `(launchArg, &R.ref)`, and return true.
7. `Gate("direct", R, launch = original(launchArg, &R.ref))`. Return true, whether the gate launched or showed the warning. A blocking check calls `ShowWarning` with route 2, `arg` 0 and `launchArg & 255`.

### 3.3 `LaunchSelectedFrontendCharacterWithEnvironmentWarning` (1067)

`void LaunchSelectedFrontendCharacterWithEnvironmentWarning(uint64_t arg, uint32_t launchArg)`

1. `session.reset_launch_staging()`. Take `Pending` into `p`. `DifficultyPanelOpen = false`.
2. If `p.route == 0`: `game.fn.frontend_get_selected(&sel)`. If `game.field.frontend_selection.valid` of `sel` is false: `Result("selected", "no-selected-character")`, call `game.fn.original_LaunchSelectedFrontendCharacterWithEnvironmentWarning(arg, launchArg)`, and return. Otherwise `ref = game.field.frontend_selection.ref` of `sel`.
3. If `p.route ≠ 0`: `ref = UsePending(p)`, which may abort and return.
4. `R = charenv.resolve(ref, nameHint, "selected")`, with `nameHint = p.name` when `p.route ≠ 0`. If not usable: `Result("selected", "record-not-found")`. If `ref.kind ≠ char_ref_kind_list`, also call the original with `(arg, launchArg)`. Return.
5. Same as §3.2 step 5.
6. `Gate("selected", R, launch = original(arg, launchArg))`. A blocking check calls `ShowWarning` with route 3, `arg` and `launchArg`.

## 4. Character-environment warning modal

### 4.1 `ShowWarning(route, arg, launchArg, R, check)`

1. `Warning = { ref: R.ref, name: R.record.name, tag: R.record.tag, arg, launchArg, route }`.
2. Fill the modal's content from `check`. The text composition belongs with the sidecar check (group 05). The two buttons are labelled with the game strings `strContinue` and `strCancel`. A lookup that returns null falls back to `*game.var.missing_string_text`, or to `""` if that is null.
3. Post the UI message `PanelManager` / `OpenPanel` with the argument `D2RLoaderCharacterEnvironmentWarningModal` (`game.fn.ui_message_init`, `ui_message_set_target`, `ui_message_set_argument`, `ui_message_post`). The layout ships in D2RLoader's own `d2rloader.mpq`.
4. **Error case.** If building the modal fails, clear `Warning`, reset the modal content, and `Log("WARN", "Unable to show the character environment warning; the character was not loaded.")`. The launch does not happen.

### 4.2 Continue: UI message `PanelManager` / `D2RLoaderContinueCharacterLoad`

1. `trace.event("Character launch", "Character environment warning confirmed; resuming launch.")`. Take `Warning` into `w`. Reset the modal content.
2. If `w.route == 0`: `Log("WARN", "Character environment confirmation expired because no character load was pending.")`. Stop.
3. `R = charenv.resolve(w.ref, w.name, "confirmation")`. If not usable: `session.stop_hosting_and_reset()` and `Log("WARN", "Character environment confirmation expired because the selected character changed or is no longer readable.")`. Stop.
4. `ClearRemembered(R.record.name)`. Then dispatch on `w.route`:
   - **3 (`selected`)**: `saves.arm_character_backups(R.record)`; `original_LaunchSelected…(w.arg, w.launchArg)`.
   - **1 (`prepare`)**: `Approved = w`; `saves.arm_character_backups(R.record)`; `original_Prepare…(&w.ref)`. If `DifficultyPanelActive()` is false, clear `Approved`. If it is true, `Approved` stays set so that §3.2 step 6 can launch without asking again.
   - **anything else (`direct`)**: `saves.arm_character_backups(R.record)`; `original_Launch…(w.launchArg & 255, &w.ref)`.

### 4.3 Cancel: UI message `PanelManager` / `D2RLoaderCancelCharacterLoad`

1. `trace.event("Character launch", "Character launch cancelled at the environment warning.")`. `trace.end()`.
2. **Re-select.** Take `Warning` into `w`. If `w.route ≠ 0` and `w.ref.kind == char_ref_kind_list`:
   - find the index: `w.ref.index` if `EntryAt(w.ref)` has the name `w.name`, else `FindByName(w.name)`. If there is no index, skip the rest of this step;
   - call `game.fn.frontend_select_character` with the index;
   - set `RememberedName = w.name`.
3. Reset the modal content.

## 5. D2RLoader's own data

- **Settings** (`d2rloader.toml`, `[d2rloader.developer.logs]`): `enabled`, `character_environment`, `hosting`.
- **Resources** (`d2rloader.mpq`): panel `D2RLoaderCharacterEnvironmentWarningModal` (PC and controller layouts). It sends the messages `D2RLoaderContinueCharacterLoad` and `D2RLoaderCancelCharacterLoad`.
- **Fixed texts:** every quoted log and trace string in §§2–4, byte for byte. Route names: `prepare`, `direct`, `selected`, `confirmation`.

## 6. Game-side bindings

| Kind | Names |
|-|-|
| `game.fn` | `original_PrepareFrontendCharacterLaunchWithEnvironmentWarning`, `original_LaunchFrontendCharacterWithEnvironmentWarning`, `original_LaunchSelectedFrontendCharacterWithEnvironmentWarning`, `frontend_character_at`, `frontend_select_character`, `frontend_get_selected`, `ui_find_panel`, `ui_message_init`, `ui_message_set_target`, `ui_message_set_argument`, `ui_message_post`, `string_lookup_by_key` |
| `game.var` | `frontend_character_list`, `root_ui`, `missing_string_text` |
| `game.field` | `char_ref.kind`, `char_ref.index`; `frontend_character.name`, `.source`, `.tag`, `.progress_flags`, `.mode`; `frontend_selection.ref`, `frontend_selection.valid`; `panel.active`; vector accessors `.data`, `.count` |
| `game.const` | `char_ref_size`, `char_ref_kind_list`, `progress_difficulty_mask`, `progress_difficulty_choice_classic`, `progress_difficulty_choice_other`, `frontend_mode_classic` |

## 7. Synthetic test vectors (fakegame)

Fakegame constants: `char_ref_kind_list = 1`, `progress_difficulty_mask = 31`, `progress_difficulty_choice_classic = 4`, `progress_difficulty_choice_other = 5`, `frontend_mode_classic = 1`. Stubs stand in for `charenv`, `saves`, `session` and `trace`. "Orig" means the export's own original stub.

| # | Export | Setup | Call | Expected |
|-|-|-|-|-|
| V1 | 1103 | | `(null)` | `Result(prepare, no-character-index)`; no orig |
| V2 | 1103 | entry `Ann`, mode 2, progress 5; difficulty panel opens in orig | `(ref{1,0})` | orig(ref); `Pending.route 1`, name `Ann`; `DifficultyPanelOpen` true |
| V3 | 1103 | as V2; panel does not open | same | `Pending` cleared |
| V4 | 1103 | progress 0; resolve usable; issues 3 | `(ref{1,0})` | backups armed; orig(&R.ref) |
| V5 | 1103 | progress 0; resolve usable; issues 32 | same | no orig; `Warning.route 1`; one `PanelManager`/`OpenPanel`/`D2RLoaderCharacterEnvironmentWarningModal` message |
| V6 | 1103 | resolve not usable; ref kind 1 | same | `record-not-found`; no orig |
| V7 | 1103 | resolve not usable; ref kind 2 | `(ref{2,0})` | orig(ref) |
| V8 | 1066 | no pending | `(7, null)` | false |
| V9 | 1066 | no pending; issues 0 | `(7, ref{1,0})` | true; orig(7, &R.ref) |
| V10 | 1066 | no pending; issues 64 | `(300, ref{1,0})` | true; no orig; `Warning = {route 2, launchArg 44}` |
| V11 | 1066 | pending `Bob` at index 0, list now `[Ann, bob]` | `(7, any)` | `frontend_select_character(1)`; resolve hint `Bob` |
| V12 | 1066 | pending `Bob`, list `[Ann]` | call | false; WARN text logged; `AbortLaunch` (refresh flag set) |
| V13 | 1066 | `Approved` = same ref and name; issues 64 | call | true; orig called; check not called |
| V14 | 1066 | no pending; resolve not usable; ref kind 2 | `(7, ref{2,5})` | true; orig(7, ref) |
| V15 | 1067 | no pending; no selection | `(A, 9)` | `no-selected-character`; orig(A, 9) |
| V16 | 1067 | selection `ref{1,2}`; issues 0 | `(A, 9)` | backups armed; orig(A, 9) |
| V17 | 1067 | selection; issues 32 | `(A, 9)` | `Warning = {route 3, arg A, launchArg 9}`; no orig |
| V18 | Continue | `Warning` route 3, usable | message | orig selected(A, 9); `Warning` cleared |
| V19 | Continue | `Warning` empty | message | WARN "…no character load was pending." |
| V20 | Continue | `Warning` route 1; panel active after orig | message | `Approved` kept; orig prepare called |
| V21 | Cancel | `Warning` route 2, `Ann` at index 0 | message | `frontend_select_character(0)`; `RememberedName = Ann`; `trace.end` |
| V22 | any | `RememberedName = ann`; launch of `Ann` passes the gate | launch | `RememberedName` cleared |
