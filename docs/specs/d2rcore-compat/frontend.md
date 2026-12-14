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
1. **Open the save container.** `game.fn.save_system_get()` gives the game's save system. `game.fn.save_container_open(system, handle, 0, entry name)` opens the character's container for local save slot 0 into a handle of `game.const.save_handle_size` bytes. The core immediately writes `1` to `game.field.save_handle.engaged` (native open leaves it clear, and `save_handle_release` is a no-op unless it is set). If `game.field.save_handle.lock` or `game.field.save_handle.container` is null, return 7 without calling `save_container_wait_ready`. Otherwise `game.fn.save_container_wait_ready(handle, handle)` waits for pending I/O and acquires the container lock; a false return gives 7 without unlocking. Once the wait succeeds, the lock pointer read from `game.field.save_handle.lock` is held (if `game.field.save_handle.container` is null after the wait, return 7). On scope exit, a held lock is always unlocked with `core.fn.leave_critical_section(lock)` before the opened handle is released with `game.fn.save_handle_release(handle)`. Slot 0 is used because PC has a single local player.
2. **Find the cached save file.** The search covers save slot 0 only (`game.const.save_system_slot_stride` apart, records at `game.field.save_system.records` / `.record_count`). The candidates are the files of every record whose name (`game.field.save_record.name`) matches the entry name, ignoring ASCII case, and whose cached file name (UTF-8 narrow string `const char*` at `game.field.savefile.name`, byte length `.name_len`, 1 to 1024) ends in `.d2s`, ignoring case.
   1. If the entry has a tag (non-zero), the one candidate whose `game.field.savefile.tag` equals it is used.
   2. Otherwise, or when no single candidate carries the tag, the only candidate is used.

   Files cached under another character's name are never candidates. If nothing is found, give 6.
3. **Build the path.** The cached file name must be a plain name: it ends in `.d2s`, contains no `..` and no `/`, `\` or `:`. It is joined to `core.fn.active_save_directory()`, the host's mod-aware save folder. If the directory is null or empty, or the name is not plain, log WARN `Offline character load failed: the cached save filename or active save directory could not be resolved.` and give 5.
4. **Read and check the file** with the core's own summary reader (§2.5). Nothing above 1 MiB is read. If the read or the check fails, log WARN `Offline character load failed: could not read a valid D2S at "<path>".` and give 5. If the summary's name differs from the entry name, ignoring ASCII case, give 5.
5. **Replace the cached copy.** `game.fn.savefile_write(file, bytes, size)` writes the disk bytes into the cached file. The dword at `game.field.savefile.kept` is saved before the write and put back after it. The write must report the full size, `game.field.savefile.size` must equal it, and the bytes at `game.field.savefile.data` must equal the disk bytes. Otherwise give 6. No tag is passed, so the cached tag is unchanged.
6. **Refresh cached shared stashes.** After the character's save handle is unlocked and released, scan save slot 0 for unique record names matching `ModernSharedStashSoftCoreV2`, `ModernSharedStashHardCoreV2`, `SharedStashSoftCoreV2`, or `SharedStashHardCoreV2` (ignoring ASCII case). Never call `save_container_open` for a stash name not already cached in slot 0. Determine the active stash from the `.d2s` summary's edition and hardcore status bit (`0x04`): edition 3 maps to `ModernSharedStash{Hard,Soft}CoreV2`, edition 2 maps to `SharedStash{Hard,Soft}CoreV2`, and edition 1 (classic) has no active shared stash. For each cached stash record, open a separate `SaveHandle` (never holding two handles at once):
   1. If opening or waiting fails, return 7 when it is the active stash; otherwise log WARN and continue.
   2. While locked, locate the single cached `.d2i` file under that record whose name is plain (ends in `.d2i` ignoring case, no `..`, `/`, `\` or `:`). If absent or ambiguous, continue.
   3. Resolve the regular file under `core.fn.active_save_directory()` (exact path, falling back to an ASCII case-insensitive match in that directory). If missing on disk, continue without blocking launch.
   4. Read at most 64 MiB and validate concatenated `.d2i` pages (at least 64 bytes each: standard save magic, format `<= 2`, retail version 71…105 or extended v5/v6 version, gold `<= 2147483647`, 16-bit `page_len` in 64…remaining, and page kind `<= 2`). On read or validation failure, log WARN and return 5 if active, else continue.
   5. If the cached `(data, size)` already matches the disk bytes, skip `savefile_write` and continue.
   6. Replace the cached copy via `savefile_write` (preserving `savefile.kept` and verifying byte-for-byte equality). On failure, log WARN and return 6 if active, else continue.
   7. Log INFO `Offline shared stash reloaded from disk: file="<name>" bytes=<size>.`.
7. **Update the list entry** from the summary: 11 appearance bytes at `game.field.frontend_character.appearance` followed by 5 zero bytes, `.class`, `.level`, the status word at `.progress_flags`, the edition at `.mode` and the byte at `.header_byte`. The entry tag is not rewritten. Give 0.

**Fail open.** The re-read and its cancel paths need every binding in `ol_cr_frontend_launch_required` (`frontend.h`), typed as the seam's `ol_cr_required_binding_t`. The list is not part of the group descriptor, so a missing name never stops the host from attaching. If any one is missing, the first launch logs WARN `pre-launch re-read unavailable: unbound <names>` once, 1103, 1066 and 1067 only call the original with their arguments unchanged, and the tick does nothing, the same as the vanilla game. The list holds:
- functions: `game.fn.frontend_character_at`, `frontend_select_character`, `frontend_get_selected`, `ui_find_panel`, `ui_show_confirmation_modal`, `ui_name_token_init`, `ui_message_build`, `ui_message_set_argument`, `ui_free_block`, `save_system_get`, `save_container_open`, `save_container_wait_ready`, `save_handle_release`, `savefile_write`, `core.fn.active_save_directory`, and `core.fn.leave_critical_section`;
- variables: `game.var.frontend_character_list`, `root_ui` and `main_menu_panel_vtable` (1002 needs it to run the tick);
- fields: `game.field.char_ref.kind`, `.index`; `frontend_character.name`, `.tag`, `.appearance`, `.class`, `.level`, `.progress_flags`, `.mode`, `.header_byte`; `frontend_selection.ref`, `.valid`; `panel.active`; `ui_message.argument`; `widget.active`, `widget.children`, `.children_count`; `vector.data`, `.count`; `save_handle.lock`, `.container`, `.engaged`; `save_system.records`, `.record_count`; `save_record.name`, `.files`, `.file_count`; `savefile.data`, `.size`, `.name`, `.name_len`, `.kept`, `.tag`;
- constants: `game.const.char_ref_size`, `char_ref_kind_list`, `progress_difficulty_mask`, `progress_difficulty_choice_classic`, `progress_difficulty_choice_other`, `frontend_mode_classic`, `save_handle_size`, `save_system_slot_stride`, `ui_name_token_size`, `ui_message_size`. The UI message sizes and argument offset must fit the core's message buffers (0x100 and 0x200 bytes), and `save_handle_size` (1 to 64 bytes) must contain the `save_handle.lock` and `.container` pointer fields and the `.engaged` byte without `.engaged` overlapping `.lock` or `.container`; otherwise the re-read stays off with a WARN.
- widget update dispatch (either one): `game.const.widget_vtable_update` (aligned non-negative byte offset into a widget vtable) or `game.fn.widget_update` (1002 reaches the main menu through it).

**Cancel.** A failed refresh of an offline ref logs WARN `Offline character launch cancelled: route=<route> result=<name>.`, clears Pending and sets LoadFailed. The original is not called.

### 2.4 Route lines

Route lines are INFO lines of the form `Character environment launch check: route=<route> result=<result>.`.

### 2.5 The `.d2s` summary reader

The game has no routine that turns a `.d2s` into a list summary, so the core reads the header itself. A file is accepted when all of these hold:
- it starts with the `.d2s` magic (bytes `55 AA 55 AA`);
- the size field (offset 8) equals the file size, and the checksum (offset 12) matches. The checksum rotates a 32-bit sum left by one bit before adding each byte, with the checksum's own four bytes counted as zero;
- the version (offset 4) is the extended version (bytes `05 00 52 44`) and the file is at most 1 MiB, or the version is 71 to 105 and the file is at most `0xFFFF` bytes. The save-format setting is not consulted.

The header fields are read at these file offsets:

| Field | v105 and extended | v72 to v104 | v71 |
|-|-|-|-|
| name | 0x12B (48 bytes) | 0x14 or 0x10B (16 bytes) | 0x08 (16 bytes) |
| appearance (11 bytes) | 0x78 | 0x88 | 0x26 |
| class | 0x18 | 0x28 | 0x22 |
| level | 0x1B | 0x2B | 0x24 |
| status (u16) | 0x14 | 0x24 | 0x18 |
| edition | 0xF8 | 0xD0 | not stored |
| byte before the edition | 0xF7 | 0xCF | not stored (0) |

- For v72 to v104, the name is read at 0x10B for v99 and later, or when the byte at 0x14 is zero; otherwise at 0x14.
- A class above 7 rejects the file.
- For v105 and extended files, level 0 becomes 255, and an edition outside 1 to 3 rejects the file.
- For older files, an edition outside 1 to 3 is derived: class 7 gives 3, status bit `0x20` gives 2, anything else gives 1.
- A v71 header has no size or checksum field, so in practice it fails the check above.

### 2.6 Save-system idle probe (`ol_cr_frontend_save_system_idle`)

Declared in `openloader/compat/d2rcore_compose.h`. Uses the existing launch bindings (`ol_cr_frontend_launch_required`) with no additional bindings.

- Returns `true` when bindings are absent/incomplete, when `game.fn.save_system_get()` returns null, or when an internal exception is caught (logging ERROR `Save system idle probe threw.`).
- Collects all unique non-empty `save_record.name` entries currently in save slot 0 without opening absent containers.
- Opens each container in its own sequential `SaveHandle` scope (`false` if opening or waiting fails) and inspects every cached `SaveFile`'s `savefile.kept` dword.
- Returns `false` if any file is in a busy state: `1` (committed/queued for async disk write), `4` (dirty in RAM), or `5` (pending delete). Other states (`0` empty, `3` clean/written, etc.) count as idle; returns `true` when every cached file is idle.

## 3. Exports

No C++ exception leaves an export: it logs ERROR `Offline character launch failed: an internal exception was caught.` and returns (1066 returns false). A log callback that throws is ignored everywhere, so it never changes what an export does, and a throwing `core.fn.leave_critical_section` or `save_handle_release` is caught and logged without cancelling the launch (unlock precedes release, and release still runs if unlock throws). §2.3 covers unbound bindings. With or without them, 1103 and 1066 never forward a null ref (1066 with a pending choice uses the pending ref), and 1066 returns false when its original is unbound.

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

No export drives the tick in D2RCore; it runs from a replaced main-menu panel. The compat core hooks the game's own main-menu panel instead. The game's main-menu panel update ends in `UpdateWidget` (1002), and 1002 calls `ol_cr_frontend_tick(panel)` when the widget's vtable pointer equals `game.var.main_menu_panel_vtable`. So the tick runs once per frame, only while the main menu is updating, after the panel's children are updated.

1. If LoadFailed is set, clear it and show the load-failed dialog:
   - **Texts**, from the namespaced string store (tables group): the prompt `d2rloader:D2RLoaderCharacterLoadFailed`, and the button labels `strOk` and `strClose` (namespace `d2r`). A missing key gives the game's missing-text string, or `""`.
   - **Button actions.** Both buttons get the message `PanelManager` / `ClosePanel` with the argument `ConfirmationModal`. Each is built with `game.fn.ui_name_token_init(token, name)` (twice), `game.fn.ui_message_build(message, target, command)` and `game.fn.ui_message_set_argument(message, argument)`, in zeroed buffers of `game.const.ui_name_token_size` and `ui_message_size` bytes.
   - **Show.** `game.fn.ui_show_confirmation_modal(prompt, confirm label, dismiss label, confirm message, dismiss message, 1)`. Nothing is closed first.
   - **Free.** The game keeps its own copies, so each message's argument at `game.field.ui_message.argument` is then freed with `game.fn.ui_free_block(slot, block)` and cleared.
   - **Front.** `ConfirmationModal`, found under the root UI, becomes the root's last child (`game.field.widget.children` / `.children_count`). Without a root or a panel, nothing happens.
2. If Pending is set and ModalOpen is set, but the difficulty modal is no longer active, the player closed it without choosing. Clear Pending. For an offline ref, find the name (exact match first, then ignoring case), select that entry and set ReselectName to the name.
3. If `game.fn.ui_set_enabled` and `game.fn.widget_find_child` are bound, look up the `QuickPlayButton` and `TCP` children of the main-menu panel. Enable them only while the current selection resolves to an entry.

## 5. Open items

- The game routine behind `ui_set_enabled` is not released, so step 3 does nothing while it is unbound.
- OpenLoader must ship the `d2rloader:D2RLoaderCharacterLoadFailed` string in `data/local/lng/strings/d2rloader.json`.

## 6. Synthetic test vectors (`tests/frontend/test_frontend.cpp`)

| # | Setup | Expected |
|-|-|-|
| V1 | 1103 with a null ref | `route=prepare result=no-character-index.`; the original is not called |
| V2 | offline LoD, progression 0 | slot 0 is opened and released; the disk bytes replace the cached copy and its kept dword survives the write; class, level, status, edition, appearance and the header byte reach the entry; the tag is not rewritten; the original is called once |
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
| V14 | size and version | v105 at `0xFFFF` bytes launches, at 64 KiB fails; extended at 64 KiB launches, at 1 MiB plus one byte fails; versions 70 and 106 fail |
| V15 | level byte 0 | becomes 255 for v105 and the extended version, and stays 0 for v96 |
| V16 | cache lookup | another character's record alone gives `cache-file-not-found` and is untouched; with two files under the name the tagged one is used; with no tag match the only `.d2s` is used and other extensions are ignored; two untagged `.d2s` files give `cache-file-not-found` |
| V17 | the cached copy differs after the write, or the write is short | `cache-file-not-found` |
| V18 | the summary name differs from the entry | `disk-read-failed` |
| V19 | no save system, null lock or container before wait, wait fails, or null container after wait | `save-container-unavailable`; lock depth and refcount return to 0, unlocking only when wait succeeded |
| V20 | save bindings unbound | one WARN `pre-launch re-read unavailable: unbound game.fn.save_system_get, …`; both launches call the original |
| V21 | the difficulty modal closes without a choice | the tick clears Pending, selects index 0 and sets ReselectName to `Ann`; a later successful launch of Ann clears it |
| V22 | tick with a selection that does or does not resolve | the children are looked up under the main-menu panel; both buttons are enabled, or both are disabled; a null panel does nothing |
| V23 | each listed binding missing in turn, with the save deleted | one WARN naming it; every export calls the original; no save is opened, no entry byte changes and no modal is armed |
| V24 | bad checksum, wrong size field, class 8, or v105 edition 0 | the "could not read a valid D2S" WARN; `disk-read-failed` |
| V25 | older layouts with an edition outside 1 to 3 | derived from class 7, then status bit `0x20`, else 1; an in-range edition is kept |
| V26 | cached name `..Ann.d2s` or `sub/Ann.d2s` | the "could not be resolved" WARN; `disk-read-failed` |
| V27 | a v71 file | `disk-read-failed` |
| V28 | a cancelled launch | the tick shows the dialog once: the three texts, the `ClosePanel ConfirmationModal` action on both buttons, flag 1, both arguments freed, and the modal moved to the root's last child |
| V29 | name offsets: v96 at 0x14; v98 and v99 at 0x10B with 0x14 empty; v99 with other text at 0x14 | all launch with the re-read summary |
| V30 | an original throws | nothing propagates out of 1103, 1066 or 1067; 1066 returns false |
| V31 | `main_menu_panel_vtable` unbound, save deleted | the original is called; no failure is armed |
| V32 | a null ref, or the 1066 original unbound, with all bindings and with one missing | no original is called; 1066 returns false |
| V33 | a required variable bound with a null address | counts as unbound: the originals are called and nothing is dereferenced |
| V34 | the log callback throws; `save_handle_release` throws | nothing propagates out of the exports; a throwing release still launches |
| V35 | the dialog is added while 1002 walks the root's children, which moves the child array | the walk finishes safely; the dialog is updated on the next walk |
| V36 | `ui_message_size` that does not fit | one WARN; the original is called and no dialog is shown |
| V37 | `widget_update` or `widget.active` unbound, with the save deleted | no cancel; both originals are called |
| V38 | an existing `ConfirmationModal` is moved to the front during the root walk, with and without another child removed | each remaining child is updated once; a removed one is skipped |
| V39 | the log callback throws, with a binding missing and with the save deleted | the original is called; the cancel still arms and shows the dialog |
| V40 | `game.const.widget_vtable_update` bound with `game.fn.widget_update` unbound | pre-launch re-read is enabled (reloads when valid, cancels when deleted); an unaligned vtable offset fails open |
| V41 | multi-byte UTF-8 cached filenames; null/zero/overlong/embedded-NUL cached filenames; throwing logger during `ol_cr_frontend_tick` | UTF-8 names reload from disk; invalid/NUL-containing names fail closed (`cache-file-not-found`); tick catches exceptions without unwinding |
| V42 | save handle lifecycle across normal launch, early returns, exceptions in wait/write/unlock/release, consecutive launches, and multi-character launches | strict `open -> wait -> write -> unlock -> release` ordering; `engaged` set before wait/release and cleared on release; lock depth and refcount return to 0 on every path; throwing unlock still releases and launches |
| V43 | unusable save handle layout (size 0, negative, or > 64; out-of-bounds lock/container/engaged; or engaged overlapping lock or container) | one WARN (`the bound save handle layout does not fit`); exports pass through untouched, no save handle is opened, and no dialog is armed |
| V44 | cached `ModernSharedStashSoftCoreV2.d2i` on Play (growing and shrinking size, V5/V6/retail pages) | reloaded from disk with `savefile.kept` preserved, INFO logged, and strict sequential `open -> wait -> write -> unlock -> release` for character then stash |
| V45 | cached `.d2i` already byte-identical to disk | `savefile_write` is skipped and no reload INFO line is logged |
| V46 | uncached `.d2i` files on disk (including corrupt files) | `save_container_open` is never called for any uncached stash; launch succeeds |
| V47 | all 4 stash names (`ModernSharedStash{Soft,Hard}CoreV2`, `SharedStash{Soft,Hard}CoreV2`) and Classic (`edition == 1`) | each `(edition, hardcore)` pair matches its active stash (reloads valid, cancels on corrupt); Classic launches unaffected even when all cached stashes are corrupt |
| V48 | corrupt active `.d2i`, corrupt unrelated cached HC `.d2i`, missing `.d2i` on disk, and stash container/write failures | corrupt active cancels (`disk-read-failed` + WARN); corrupt unrelated logs WARN without blocking; missing `.d2i` does not block; container/write failures cancel only for active stash |
| V49 | `ol_cr_frontend_save_system_idle()` across idle states (`0`, `3`, `0x1234`), busy states (`1`, `4`, `5`), `wait_ready` failure, throwing wait, and unbound/null system | returns `true` when idle/unbound/null/caught exception and `false` when busy or wait fails, with zero lock or refcount leaks |
