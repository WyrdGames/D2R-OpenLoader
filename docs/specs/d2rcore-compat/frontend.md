# D2RCore compatibility spec — Group 09: Frontend and character launch

Exports: 3. Target directory: `compat/d2rcore/src/frontend/`.

## 0. Conventions

- **Calling convention.** Every export uses the Microsoft x64 calling convention, at the listed ordinal.
- **Bindings.** The code reaches the game only through the binding registry: `game.fn.*`, `game.var.*`, `game.field.*` and `game.const.*`. `core.*` names are supplied by the host.
- **Original.** `game.fn.original_<export>` is the game routine the export replaces.
- **Scope.** OpenLoader re-reads the character's `.d2s` from disk before every offline launch, then calls the game's original. It ignores `.d2rl` sidecars, so there is no environment check and no warning dialog. It does not register `D2RLoaderCharacterEnvironmentWarningModal`, `D2RLoaderContinueCharacterLoad` or `D2RLoaderCancelCharacterLoad`. Session backups are a separate feature. TCP/IP hosting and joining pass through to the game, so OpenLoader keeps no host or join state for a launch to reset.
- **Log.** `Log(level, text)` writes one line through `core.fn.log`.

## 1. Export index

| Ordinal | Name | Route |
|-|-|-|
| 1103 | `PrepareFrontendCharacterLaunchWithEnvironmentWarning` | `prepare` |
| 1066 | `LaunchFrontendCharacterWithEnvironmentWarning` | `direct` |
| 1067 | `LaunchSelectedFrontendCharacterWithEnvironmentWarning` | `selected` |

## 2. Model

### 2.1 Game-side terms

- **Character reference**: 16 bytes (`game.const.char_ref_size`). `kind` (u32 at +0) is `game.const.char_ref_kind_list` (1) for the offline list. `index` (u64 at +8) is the position in that list.
- **List**: `game.var.frontend_character_list`, a vector of entry pointers. `EntryAt(ref) = game.fn.frontend_character_at(ref)` may be null.
- **Entry fields**: `name` (char[256]), `tag`, `progress_flags` (u16), `mode` (u8; 1 = classic).
- **Can choose a difficulty**: `(progress_flags & 0x1F00)` is at least `0x400` in classic mode, or at least `0x500` in other modes.
- **Difficulty modal active**: `game.fn.ui_find_panel(*game.var.root_ui, "CharacterDifficultyModal")` is non-null and its `game.field.panel.active` byte is non-zero.
- `FindByName(name, exact)`: the first non-null entry whose name matches, exactly or ignoring ASCII case.

### 2.2 State kept by the core

| State | Meaning |
|-|-|
| Pending | the character (ref, name, tag) that was waiting for the difficulty modal |
| ModalOpen | the difficulty modal was seen open for Pending |
| ReselectName | a character to keep selected after a cancelled difficulty choice; a successful launch of that character clears it |
| LoadFailed | the next tick shows the load-failed modal |

Name compares fold only ASCII `A`–`Z`.

### 2.3 Refresh (re-read from disk)

`Refresh(ref, expectedName)` returns a result code, and the code's name is what gets logged:

| Code | Name | Success |
|-|-|-|
| 0 | `reloaded` | yes |
| 2 | `online` | yes. The ref is not offline, so nothing is read |
| 3 | `invalid-character` | no. The ref is null, the entry is missing or the name is empty |
| 4 | `character-changed` | no. `expectedName` differs from the entry name |
| 5 | `disk-read-failed` | no |
| 6 | `cache-file-not-found` | no |
| 7 | `save-container-unavailable` | no |

For an offline ref:
1. `game.fn.save_container_for_local_player(&player)`. A null container, or `player ≥ 4`, gives 7.
2. `game.fn.save_container_directory(container)`. If it is null or empty, log WARN `Offline character load failed: the cached save filename or active save directory could not be resolved.` and give 5. The file is `<directory>/<entry name>.d2s`.
3. Read the file. Nothing above 1 MiB is read. A file whose version dword (offset 4) is the extended version (bytes `05 00 52 44` on disk) may be up to 1 MiB. Any other version must be at most `0xFFFF` bytes. The save-format setting is not consulted. Then call `game.fn.save_summary_parse(bytes, len, summary)`. If the read or the parse fails, log WARN `Offline character load failed: could not read a valid D2S at "<path>".` and give 5. If the summary's name differs from the entry name, give 5.
4. Level fix-up: when the version is `0x69` or the extended version and the summary level byte is 0, the level becomes 255.
5. Find the game's cached entry for this save:
   1. first, an entry whose name matches the character's;
   2. otherwise, an entry whose tag equals the list entry's tag;
   3. otherwise, the only cached `.d2s` whose file name is this character's name.

   The lookup never picks another character's entry. If nothing matches, give 6. Replace that entry's bytes with the bytes just read, then read them back. If they are not identical, give 6.
6. `game.fn.frontend_character_apply_summary(entry, summary)`, then give 0.

**Fail open.** If any refresh binding is unbound, the first launch logs WARN `pre-launch re-read unavailable: unbound <names>` once. Every launch then goes ahead with the list as the game cached it, the same as the vanilla game. The refresh bindings are `game.fn.save_container_for_local_player`, `save_container_directory`, `save_summary_parse`, `save_cache_entry_count`, `save_cache_entry_name`, `save_cache_entry_tag`, `save_cache_entry_path`, `save_cache_entry_bytes`, `save_cache_entry_replace`, `frontend_character_apply_summary`, the fields `game.field.save_summary.name` and `.level`, and `game.const.save_summary_size`. They must all be bound for the refresh to run.

**Cancel.** A failed refresh of an offline ref logs WARN `Offline character launch cancelled: route=<route> result=<name>.`, clears Pending and sets LoadFailed. The original is not called.

### 2.4 Route lines

Route lines are INFO lines of the form `<prefix>route=<route> result=<result>.`. The prefix is still open (TODO), so it is empty for now.

## 3. Exports

### 3.1 1103 `(CharRef* ref)`

1. Clear Pending and ModalOpen.
2. If `ref` is null, log `prepare` / `no-character-index` and return.
3. If the entry can choose a difficulty: log `waiting-for-difficulty` and set Pending to the ref, name and tag. Call the original with `ref`. If the difficulty modal is now active, set ModalOpen. Otherwise clear Pending. The disk re-read waits for 1066 or 1067.
4. Otherwise, refresh a copy of `ref`. If it fails, log `record-not-found`. Then cancel for an offline ref, or call the original with `ref` for any other. If it succeeds, clear ReselectName when it names this character, and call the original with the refreshed ref.

### 3.2 1066 `bool (uint32_t difficulty, CharRef* ref)`

1. Take Pending.
2. **Pending.** Use the pending ref when its entry still has the pending name. Otherwise, for an offline ref with a non-empty name, find the name ignoring case and use that index. If neither works, log WARN `Offline character launch cancelled because the character chosen before difficulty selection is no longer available.`, set LoadFailed and return false.
3. **No pending, null ref.** Log `direct` / `no-character-index` and return false.
4. Refresh, with the pending name as `expectedName` when there was a pending choice. If it fails, log `record-not-found`. For an offline ref, cancel and return false. For any other ref, call the original with `(difficulty, ref)` and return true.
5. On success: for a pending offline choice, call `game.fn.frontend_select_character(index)`. Clear ReselectName when it matches. Call the original with `(difficulty, refreshed ref)` and return true. The original's own result is ignored.

### 3.3 1067 `(uint64_t context, uint32_t difficulty)`

1. Take Pending. A pending choice is resolved as in §3.2, and failing to resolve it is handled the same way, except that there is no return value.
2. With no pending choice, call `game.fn.frontend_get_selected`. If nothing is selected, log `selected` / `no-selected-character` and call the original with `(context, difficulty)`.
3. Refresh. A failure is handled as in §3.2. On success, re-select a pending offline choice, clear ReselectName when it matches, and call the original with `(context, difficulty)`.

## 4. Main-menu tick

`ol_cr_frontend_tick()` runs every frame from `UpdateWidget` (1002) on the panel manager.

1. If LoadFailed is set, clear it. Call `game.fn.ui_close_panel("ConfirmationModal")`, then call `game.fn.ui_open_confirmation_modal("d2rloader:D2RLoaderCharacterLoadFailed", "strOk", "strClose")`. If either binding is unbound, log an ERROR instead.
2. If Pending is set and ModalOpen is set, but the difficulty modal is no longer active, the player closed it without choosing. Clear Pending. For an offline ref, find the name (exact match first, then ignoring case), select that entry and set ReselectName to the name.
3. If `game.fn.ui_set_enabled` is bound and the `QuickPlayButton` or `TCP` panels exist, enable them only while the current selection resolves to an entry.

## 5. Open items (TODO, from the clean-room addendum)

- The game-image bindings for the refresh steps (§2.3) and the binding shapes they need.
- The INFO route-line prefix (§2.4).
- The game routines behind `ui_close_panel`, `ui_open_confirmation_modal` and `ui_set_enabled`. OpenLoader must also ship the `d2rloader:D2RLoaderCharacterLoadFailed` string.

## 6. Synthetic test vectors (`tests/frontend/test_frontend.cpp`)

| # | Setup | Expected |
|-|-|-|
| V1 | 1103 with a null ref | `route=prepare result=no-character-index.`; the original is not called |
| V2 | offline LoD, progression 0 | the save is read and parsed; the summary is applied to the entry; the cache gets the disk bytes; the original is called once |
| V3 | LoD, progression 5; the modal opens | `waiting-for-difficulty`; Pending is stored; nothing is read |
| V4 | classic, progression 4 | `waiting-for-difficulty` |
| V5 | progression 0, `.d2s` deleted | WARN `…route=prepare result=disk-read-failed.`; the original is not called; the tick closes `ConfirmationModal` and opens the load-failed modal |
| V6 | a junk `.d2rl` next to the save | the launch goes ahead; the `.d2rl` is left untouched |
| V7 | Pending set, then the save is deleted; 1066 | WARN `…route=direct result=disk-read-failed.`; returns false |
| V8 | Pending entry moved to index 1 | it is found by name and selected (1); the original gets difficulty 2 and index 1 |
| V9 | 1066 with an online ref | the original is called; returns true; nothing is read |
| V10 | 1066 with a null ref and no Pending | `no-character-index`; returns false |
| V11 | 1067 with no selection | `no-selected-character`; the original gets `(context, difficulty)` |
| V12 | 1067 with an offline selection | refreshed; the original is called |
| V13 | 1067 with a Pending character that is gone | the "no longer available" WARN; LoadFailed is set |
| V14 | size cap | retail-version file of 64 KiB: `disk-read-failed`; extended file of 64 KiB: launches; extended file of 1 MiB plus one byte: fails |
| V15 | level byte 0 | becomes 255 for `0x69` and the extended version, and stays 0 for `0x60` |
| V16 | cache lookup | by name ignoring case; then by tag; then the only `<name>.d2s` path; another character's entry alone gives `cache-file-not-found`, and that entry is left untouched |
| V17 | the cached copy differs after replace | `cache-file-not-found` |
| V18 | the summary name differs from the entry | `disk-read-failed` |
| V19 | null container, or player index 4 | `save-container-unavailable` |
| V20 | refresh bindings unbound | one WARN `pre-launch re-read unavailable: unbound …`; both launches call the original |
| V21 | the difficulty modal closes without a choice | the tick clears Pending, selects index 0 and sets ReselectName to `Ann`; a later successful launch of Ann clears it |
| V22 | tick with a selection that does or does not resolve | both buttons are enabled, or both are disabled |
| V23 | load failed; the modal bindings are unbound | ERROR `Character load failed: game.fn.ui_close_panel is unbound` |
