# D2RCore compatibility spec — Group 05: Save files and item serialization

Exports: 42. Target directory: `compat/d2rcore/src/saves/`.

This file describes the saves group as OpenLoader implements it. Code comments refer to its sections by number (§1 formats, §2 per-thread state, §4.6 item stat lists, §5.3 character stat lists, §6 Chronicle block), so keep the numbering stable.

## 0. Conventions

- **Calling convention.** Every export uses the Microsoft x64 calling convention and is exported under its undecorated name at the listed ordinal. The game calls these exports through its import table, so each one keeps the game routine's exact argument list.
- **Types.** `Unit*`, `Game*`, `Client*`, `BitStream*`, `StatList*`, `ChronicleSets*` and `ChronicleList*` are opaque game pointers. The group reads game memory only through the binding registry (§9):
  - `game.fn.<name>`: a game function;
  - `game.field.<struct>.<name>`: a field offset, read or written through the registry accessor;
  - `game.const.<name>`: a game constant supplied by the host.
- **Original.** An export that replaces a game routine reaches it as `game.fn.<Export>.original`. "Call original" means call it with the export's own arguments, in the same order, and use its result as stated. When an original binding is missing, the export returns its failure value.
- **Bit streams.** `game.fn.bit_reader_read(stream, bits)` returns the next `bits` bits; `game.fn.bit_writer_write(stream, value, bits)` appends them and returns nothing, so a write succeeded only if the stream's error flag is still clear. `game.field.BitStream.error` is the stream's sticky error flag. "Fail the stream" means set that flag to 1. Without a read or write binding, the stream is failed instead.
- **Byte order.** Every multi-byte integer below is little-endian. Bit streams are packed least-significant bit first.
- **Exceptions.** No C++ exception leaves an export.
- **Logging.** `core.log.info`, `core.log.warn` and `core.log.error` take one formatted line. Quoted log texts in this file are the exact strings the implementation writes. A missing character name prints as `<unknown>`; a missing mod name prints as `<none>`.
- **Threads.** The game saves and loads on its own threads. All the state in §2 is thread-local.

### 0.1 Out of scope (owner decisions)

- **`.d2rl` sidecar cleanup policy.** OpenLoader does not synthesize proprietary `.d2rl` files, nor does it read, grade, publish or show an environment badge for them. Backups preserve `.d2rl` for byte-for-byte rollback. On a successful `.d2s` rewrite (`1061` + `1062`) or character delete (`1360`), OpenLoader removes any stale sibling `.d2rl` regular file (without following symlinks) so plugins never observe a mismatched `(.d2s, .d2rl)` pair.
- **SHA capture is out.** No export hashes a save, and nothing is carried from 1058 to 1061 or 1062.
- **Remote save metadata is out.** A TCP/IP host sends no metadata record to its clients, and a client expects none.
- **1360 deletes the `.d2s` through the game and cleans up any sibling `.d2rl`.** No other files are touched.
- **Shared-stash tab hooks.** The hooks for extra shared-stash tabs (135–143, 1027–1029) and the `add_shared_tabs` setting are specified separately in `docs/specs/d2rcore-compat/stash-tabs.md`.
- **No extended-to-retail conversion.** OpenLoader never converts an extended save back to retail (§1.6).

### 0.2 Where the game image differs from the released spec

Signatures and layouts below follow the game image wherever it disagrees with the released spec text:

- **ItemStatCost widths.** `Save Bits`, `ValShift`, `CSvBits` and `CSvParam` are single-byte columns; `Save Add` and `Save Param Bits` are four bytes. `CSvSigned` is not a column of its own but one bit of the row's flags dword (`game.field.ItemStatCost.flags`, mask `game.const.isc_flag_csv_signed`).
- **1213** takes a fifth argument, the end of the write buffer, and returns a result the game checks: 0 is success, anything else fails the save.
- **1218** takes seven arguments (item, buffer, a 64-bit capacity, the for-save flag, two integer arguments and a pointer); the last three travel on the stack. All seven go to the original.
- **1141** takes a third argument, a flag; its whole register goes to the original.
- **1211**'s fifth argument is an optional pointer to a 32-bit value the decoder fills, not to a unit pointer.
- **1220** takes six arguments (game, stash body, buffer, capacity, a flag, and a trailing argument the game passes as 0); the spec lists none. All six go to the original.
- **1216** takes a fourth argument after the page header (the game passes 0). All four go to the original. 1217 keeps the three the spec gives, and all three go to the original: it writes the page behind the header.
- **1221** takes the client as its only argument; the spec lists none. It goes to the commit original and to `game.fn.save_batch_abort`.
- **1061** receives the buffer itself, not a pointer to the buffer pointer.
- **1062** and **1360**: the game's originals return nothing. The exports return 0 once the original has been called; only a missing original returns the failure value 1. Where the spec says these return "the original's result", OpenLoader reports success unless its own checks fail, and 1062 can no longer see a close failure.

### 0.3 Export index

| Ordinal | Name | Section |
|-|-|-|
| 1000 | `IncrementAdvancedStashItemQuantity` | 7.7 |
| 1043 | `ReadItemsByVersion` | 4.8 |
| 1044 | `PlaceDecodedSaveItem` | 4.9 |
| 1058 | `WritePlayerSaveWithEnvironmentCapture` | 5.1 |
| 1059 | `WriteItemSaveStatId` | 4.6 |
| 1060 | `WritePlayerSaveStatId` | 5.2 |
| 1061 | `WriteD2sFileWithEnvironment` | 3.5 |
| 1062 | `CloseD2sFileWithEnvironment` | 3.5 |
| 1063 | `ReadOfflineCharacterSummaryWithEnvironment` | 3.4 |
| 1104 | `WriteSaveBlock` | 6.2 |
| 1105 | `ReadSaveBlock` | 6.3 |
| 1125 | `GetSharedStashGoldLimit` | 7.6 |
| 1141 | `FindFrontendLaunchCachedSaveFile` | 3.7 |
| 1142 | `SetSavedGameDirectoryName` | 3.8 |
| 1207 | `ReadItemFormatFlags` | 4.3 |
| 1208 | `WriteItemFormatSetUniqueId` | 4.4 |
| 1209 | `ReadItemFormatIdentity` | 4.4 |
| 1210 | `ValidateSaveVersion` | 3.9 |
| 1211 | `DecodeItem` | 4.1 |
| 1212 | `ReadItemHeader` | 4.2 |
| 1213 | `WritePlayerSaveIntro` | 3.3 |
| 1214 | `ReadSharedStashStreams` | 7.1 |
| 1215 | `ProcessSaveFile` | 3.2 |
| 1216 | `WriteAdvancedStashProxySaveToBuffer` | 7.2 |
| 1217 | `WriteExpansionPlayerDataSaveToBuffer` | 7.2 |
| 1218 | `SerializeItem` | 4.7 |
| 1219 | `ReadSavePreviewBytes` | 3.1 |
| 1220 | `WriteStashItemList` | 7.3 |
| 1221 | `FinishSaveBatch` | 7.4 |
| 1222 | `WriteItemFormatFlags` | 4.3 |
| 1224 | `WriteItemFormatStatList` | 4.6 |
| 1225 | `WriteItemFormatStatEnd` | 4.6 |
| 1227 | `WritePlayerStats` | 5.3 |
| 1228 | `ReadPlayerStats` | 5.3 |
| 1230 | `WritePetFormatStats` | 5.3 |
| 1231 | `ReadPetStats` | 5.3 |
| 1235 | `WriteItemFormatMagicAffix` | 4.5 |
| 1236 | `WriteItemFormatRareName` | 4.5 |
| 1237 | `ReadItemFormatMagicAffix` | 4.5 |
| 1238 | `ReadItemFormatRareName` | 4.5 |
| 1343 | `AppendSaveInputBytes` | 7.5 |
| 1360 | `DeleteCharacterSaveFile` | 3.6 |

## 1. File formats and limits

### 1.1 The save-format setting

`[d2rcore.save_format] mode` in `d2rloader.toml` selects `"retail"` or `"extended"`; when it is absent the mode is retail. The group asks `core.settings.save_format_extended()` once, when it registers, and keeps the answer for the life of the process. A config reload never switches the mode; the settings owner tells the player a restart is needed.

**Extended enabled** means the setting answered true. Reading and writing follow it together: accepting extended files, the 1 MiB cap, reading wide items and writing extended saves.

### 1.2 Versions and size caps

Bytes 4–7 of a `.d2s` header hold the save version. Two values matter:

| Name | Value | On disk |
|-|-|-|
| retail | 105 (`0x69`) | `69 00 00 00` |
| extended | 1146224645 | `05 00 52 44` |

Below, "the extended value" is 1146224645 and "the retail value" is 105.

**Accepted versions.** A version `v` is accepted when it lies in 71…105 inclusive, or when `v` is the extended value and extended is enabled. Every reader in this group uses this one rule.

**Size cap.** Retail saves are capped at `0xFFFF` bytes. The larger cap of `0x100000` bytes (1 MiB) applies only to a file whose version is the extended value while extended is enabled; with extended disabled, every file gets the retail cap.

### 1.3 `.d2s` header and checksum

Byte positions are decimal.

| Field | Bytes | Type |
|-|-|-|
| signature, `55 AA 55 AA` | 0–3 | u32 |
| version (§1.2) | 4–7 | u32 |
| total file size | 8–11 | u32 |
| checksum | 12–15 | u32 |
| character level as shown on the character-select screen | 27 | u8 |
| character name, NUL-terminated | 299–359 | up to 61 bytes |

The fixed header is 403 bytes long.

**Checksum.** Start from 0. For each byte of the file, in order, rotate the running 32-bit value left by one bit, then add the byte. The four checksum bytes themselves (12–15) count as 0.

**Well-formed header.** A buffer has a well-formed header when all of these hold:
- it is at least 403 bytes;
- the signature matches;
- the version is exactly the retail or the extended value;
- the size field equals the buffer length;
- the stored checksum equals the computed one.

### 1.4 Shared-stash page streams

When a client uploads a save, the game holds it as a list of streams. Stream 0 is the character. Streams 1 and up are shared-stash pages. The client's list is read through `game.field.client.save_streams` (array), `game.field.client.save_stream_count`, the per-entry stride `game.const.save_stream_stride`, and the entry fields `game.field.save_stream.data` and `game.field.save_stream.size`. A non-zero count with a null array is a damaged list.

A stash page starts with a 64-byte header:

| Field | Bytes | Type |
|-|-|-|
| signature, `55 AA 55 AA` | 0–3 | u32 |
| header format, 2 | 4–7 | u32 |
| version (§1.2) | 8–11 | u32 |
| the tab's gold (the game rejects a value above `0x7FFFFFFF` or above its stash-gold cap) | 12–15 | u32 |
| page length, header included | 16–17 | u16 |
| tab number (the game writes 0) | 18–19 | u16 |
| page kind: 0 normal tab, 1 advanced stash, 2 Chronicle | 20 | u8, in a u32 field (20–23) |
| zero | 24–63 | |

After the header comes a `JM` item list (or, for kind 2, the Chronicle block of §6). An empty tab page is 68 bytes: the header, then `4A 4D 00 00`.

Extra shared tabs add no new format: they are further kind-0 pages, with no marker and no count field. The game writes the pages in the order it loaded the tab bodies, padding with empty tabs, so a page's role comes from its kind byte, never from its position. Each page keeps its own version, and the item widths inside a page follow that version.

**Page check.** A page stream passes when one of these is true:
- it is empty (length 0);
- it is at least 4 bytes and its first dword is not the signature (it is not inspected further);
- it begins with the signature, is at least 64 bytes, its header format is at most 2, its version is accepted (§1.2), its gold is at most `0x7FFFFFFF`, its u16 length equals the stream length, and its page-kind byte is at most 2.

The game's own loader goes further (gold against its stash-gold cap, tab-number limit, item-list length) and fails such a stash with 27.

Everything else fails, including a non-empty stream shorter than 4 bytes and a stream with a null data pointer and a non-zero length.

### 1.5 Item records and wide fields

An item record's flags dword carries a format marker in bit 19 (`0x00080000`). When the bit is set, one extra byte follows the dword and must be 5. Retail items leave the bit clear and have no extra byte. One `.d2s` may mix both kinds.

Field widths:

| Field | Retail | Wide |
|-|-|-|
| Stat id and list terminator (items and `gf`) | 9 bits, end `0x1FF` | 16 bits, end `0xFFFF` |
| Item stat parameter | `Save Param Bits` | 32 bits when `Save Param Bits` ≠ 0 |
| `gf` stat parameter | `CSvParam` bits | 32 bits when `CSvParam` ≠ 0 |
| Magic prefix, suffix, automatic affix | game width, max `0x7FF` | 16 bits, max `0x8000` |
| Rare name | game width, max `0xFF` | 17 bits, max `0x10000` |
| Set or unique id | 12 bits, "none" = `0xFFF`, max `0xFFE` | 16 bits, "none" = `0xFFFF`, max `0x7FFF` (`0x8000…0xFFFE` invalid) |

Wide items need a version of at least `0x61`.

**Extended layout.** The extended format is the game's own v105 `.d2s` and stash-page layout; the game writes every byte. The only differences are the version dwords, the item format marker, and the field widths routed through this group's exports. Everything else keeps its retail layout: the rest of the header, quests (`Woo!`), waypoints (`WS`), the NPC block, the `if` skill list, and the `JM`, corpse, mercenary (`jf`) and golem (`kf`) containers. In an extended save every item written is wide, and socketed children are each their own wide item.

A wide item, in the game's field order, differs from retail only in the bold rows:

| Field | Wide form | Export |
|-|-|-|
| **flags** | 32 bits, bit 19 set | 1222 |
| **format byte** | 8 bits, value 5, right after the flags | 1222 |
| version, location, position, page, ear or Huffman code, compact fields, sockets, seed, item level, quality, picture | retail | game |
| **automatic affix** | presence bit, then a 16-bit id (≤ `0x8000`) | 1235 |
| **magic prefix and suffix** | 16 bits each (≤ `0x8000`; a runeword item stores an over-range value as 0) | 1235 |
| **set or unique id** | 16 bits, "none" = `0xFFFF` | 1208 (write), 1209 (read) |
| **rare or crafted names** | two names of 17 bits each (≤ `0x10000`) | 1236 |
| **rare or crafted affix slots** | six slots, each a presence bit then a 16-bit id | 1235 |
| normal-quality charm selector | presence bit, then a 16-bit id | 1235 |
| runeword id and its extra bits | 12 + 4 bits, as retail | game |
| personalized name, tome spell, realm id, defense, durability, quantity, socket count, set mask, trailing data | retail | game |
| **stat lists** | 16-bit ids, 32-bit parameters when `Save Param Bits` ≠ 0, end `0xFFFF` | 1224, 1225 |

Each item and each `gf` list ends on a byte boundary, padded with zero bits. The 17-bit rare-name width and the charm selector's width have not yet been checked against a decoded rare or crafted item from a D2RLoader save.

### 1.6 Converting between formats

There is no converter. A retail save loaded while extended is enabled is written fully extended on its next save: header version, `gf` list, every item, every stash page, with the 1 MiB cap. A stash converts page by page, so a stash with both page versions is normal and loads with extended enabled. An extended save is never converted back to retail: with extended disabled it is refused (1215 returns 9; a mixed stash fails the page check of §1.4).

### 1.7 Verification and the write bindings

**Verification.** `compat/d2rcore/tests/saves/test_roundtrip.cpp` builds an extended character and a nine-page shared stash (seven normal tabs, the advanced stash, the Chronicle page) from §1, loads them through this group, the wide-stats group and the settings host, and requires the next save to be byte for byte the same. The game in that test is synthetic: it does not check that the real game calls 1208 and 1210 as §3.9 and §4.4 describe. Back up a character before its first save with the game.

**Write bindings.** Saving needs every binding the item and stat writers read (1208, 1222, 1224, 1225, 1235, 1236, 1059, 1060, 1227 and 1230), in either format. The group checks this list once, at registration, in this order:

1. `game.fn.bit_writer_write`, `game.field.BitStream.error` (every bit-stream write);
2. `game.field.unit.kind`, `game.field.unit.data`, `game.const.unit_type_item`, `game.field.item_data.file_index` (1208 finds the item's id);
3. `game.field.item_data.flags`, `game.const.item_flag_runeword` (the runeword rule of 1235);
4. `game.field.Unit.statList`, `game.field.Unit.dataCtx` (the stat lists of 1224, 1227 and 1230);
5. `game.fn.ItemStatCostRow`, the ItemStatCost columns `saveBits`, `saveAdd`, `saveParamBits`, `valShift`, `csvBits`, `csvParam` and `flags` (as `game.field.ItemStatCost.<column>`), and the flag mask `game.const.isc_flag_csv_signed` (§0.2);
6. the wide-stats layout `game.fn.default_allocator` and `game.field.StatList.` `baseStats`, `fullStats`, `changedKeys`, `poisonSources` and `flags` (without them export 1272 answers an empty list, which would be saved as no stats);
7. `game.fn.save_batch_abort` (1221 cancels a failed batch);
8. export 1272 (§10).

When any of them is missing, registration logs one ERROR naming the first: `"Saving is disabled: %s is not bound. Existing save files will be left unchanged."` Every write is then refused and no file is replaced: 1058 returns 1 (§5.1), 1216 and 1217 return 0 (§7.2), 1218 returns 0 (§4.7), 1208 and 1220 write nothing, and 1221 cancels the batch (§7.4). An extended save is never rewritten as retail. Reading is unaffected.

**Extra shared tabs.** While `core.settings.add_shared_tabs()` is above 0 and `game.field.launch_params.extra_shared_tabs` is not bound, the game cannot be given the tabs, so saving is disabled the same way, with that name in the message.

**Cancelling.** Saving is refused up front without `game.fn.save_batch_abort`, because a failed batch could not be cancelled; 1221 then calls neither commit nor abort and logs ERROR `"Save batch could not be cancelled: game.fn.save_batch_abort is not bound. See the earlier save errors."`

**Batch-failed.** A failed write is remembered per thread in two latches, because a stash section can be written before the character (1058) in the same batch. 1058 clears only the character latch when it starts; the stash latch is cleared only by 1221, after it has read it. A stash failure that never reaches 1221 therefore cancels the next batch once.

### 1.8 Result codes

| Code | Meaning | Returned by |
|-|-|-|
| 9 | character save rejected | 1215 |
| 12 | item placement rejected | 1044 |
| 18 | character stat list rejected | 1228, 1231 |
| 27 | shared stash rejected | 1214 |

## 2. Per-thread save state

Each thread keeps:

- **Write context** (current pointer, may be null). Flags: *wide* and *failed*. With no write context open, the item and stat writers are wide.
- **Read context** (current pointer, may be null). Flags: *wide* and *failed*, plus the header version 1219 accepted. With no read context open, character and pet stat readers behave as retail, while standalone save-format item probes (1211, 1212) follow whether extended is enabled (§4.1), mirroring 1218 (§4.7).
- **Item-read state**: *wide*, *failed*, and the flags dword last returned by 1207. 1211 and 1212 set it for one item and restore the previous value afterwards. The wide-stats export 1320 reads the same state when the game calls it from inside a decode.
- **Item being written**: the item 1218 is serializing, so 1235 can check its runeword flag.
- **Batch-failed**: two latches (§1.7). The character latch is set when 1058 fails and cleared at the start of the next 1058. The stash latch is set when 1216, 1217 or 1104 fails. 1221 aborts if either is set, then clears both.
- **Stat-id capture**: two sets of stat ids (item and player), each covering ids 0…32767. 1058 installs a fresh pair for one save. 1059, 1060, 1224 and the `gf` writer add to them. Ids of 32768 and above are never recorded.
- **Custom-page load scope**: the token from the inventory service for page-6 items, and whether a scope is open (§4.8).

**Scoping.** A context is opened for the length of one export call. On exit the previous context comes back, and when the call opened a nested context that failed, the failure is copied into the outer context (unless the section says otherwise). "Mark write failed" and "mark read failed" set *failed* on the current context and do nothing when none is open. "Mark item failed" sets the item-read *failed* flag and marks the read context failed.

## 3. Character files

### 3.1 `ReadSavePreviewBytes` (1219)

Call original. Its result is a byte count. When the count is at least 8, the "not a character file" flag (argument 4) is 0, and the buffer starts at a `.d2s` header, check the header:
- the signature must match;
- the version must be accepted;
- the count must not exceed the size cap.

Any failed check turns the result into 0 and logs ERROR `"Save rejected: its save format is unsupported or disabled for this mod. File \"%s\" was left unchanged."`. The file name is the header's character name plus `.d2s`, or `<unknown>`. When all pass, record in the current read context whether the version is the extended value (*wide*) and the version itself, and return the count. Counts below 8 and flagged reads pass through unchanged.

### 3.2 `ProcessSaveFile` (1215)

Arguments: game, client (may be null), buffer, byte count, out player unit, three pass-through arguments, expected version.

1. A count below 8, a null buffer or a null out pointer: return 9 without logging.
2. The signature, version, size cap and "version equals the expected version" checks must all pass. On a failure, clear the out pointer, log ERROR `"Character save rejected: its save format is unsupported or disabled for this mod. File \"%s\" was left unchanged."` and return 9.
3. The stream bindings of §1.4, `game.fn.unit_room`, `game.fn.end_death_room_cleanup`, `game.fn.end_death_unit_cleanup`, `game.fn.client_reset_save_streams`, `game.field.unit.kind` and `game.field.unit.id` must all be bound, with or without a client. Otherwise clear the out pointer, log ERROR `"Character save rejected: %s is not bound, so the load cannot be checked. File \"%s\" was left unchanged."` and return 9 without calling original.
4. When a client is given, check its stash page streams 1…n (§1.4). A damaged list or a failing page: clear the out pointer, log ERROR `"Shared stash rejected: a page is damaged or its save format is unsupported or disabled for this mod. The stash of \"%s\" was left unchanged."` and return 9.
5. Open a read context whose *wide* is "the version is the extended value". Call original. For an extended file, pass `0x69` in place of the version argument, so the game reads it as a retail file and the wide fields come through this group's item and stat readers.
6. When original returned 0 but the read context failed:
   - take the file name from the data first: the data can be a client upload stream that the cleanup releases;
   - remove the new player unit from its room (`game.fn.unit_room`, then `game.fn.end_death_room_cleanup`) and free it (`game.fn.end_death_unit_cleanup`);
   - clear the out pointer;
   - reset the client's upload streams with `game.fn.client_reset_save_streams(client, null)`;
   - log ERROR `"Character save rejected: an extended item record is damaged or unsupported. File \"%s\" was left unchanged."`;
   - return 9.
7. Otherwise return original's result.

### 3.3 `WritePlayerSaveIntro` (1213)

Arguments: three pass-through arguments, the write cursor and the end of the write buffer.

Call original with all five. When it returns 0, overwrite the version dword of the header it wrote: the extended value when the open write context is wide, or no context is open and extended is enabled; `0x69` otherwise. Return the original's result. When the original returns 0 but fewer than 8 bytes lie between the header start and the end of the buffer, stamp nothing, log ERROR, mark the write failed and return 1. A missing original marks the write failed and returns 1.

### 3.4 `ReadOfflineCharacterSummaryWithEnvironment` (1063)

1. Open a read context (*wide* false) and call original with all five arguments.
2. When original succeeded, the version 1219 accepted during this call is `0x69` or the extended value, a summary record was given, and its level (`game.field.char_summary.level`) is 0, set it to 255. A level of 256 or more wraps to 0 in the header byte; 1058 avoids that on write. Older versions keep their 0, as does a call that never reached 1219.
3. Close the context. Return 1 when original succeeded and the context did not fail, else 0.

No sidecar is looked at (§0.1), and the save is not read a second time.

### 3.5 `WriteD2sFileWithEnvironment` (1061), `CloseD2sFileWithEnvironment` (1062)

1061 calls original and returns its result unchanged. 1062 calls original, which returns nothing, and returns 0 (§0.2).

Both log failures with one line: ERROR `"Character save %s failed: Windows-error=%lu reason=\"%s\" requested-bytes=%u written-bytes=%u character=\"%s\" mod=\"%s\" path=\"%s\". Check free disk space and write access to the save folder."` The operation is `write` or `close`. The path comes from `core.fs.handle_path` on the handle, or reads `<unavailable>`. The character name comes from the buffer header (§1.3).

- **1061** (file-handle holder, buffer, requested bytes, out written bytes). A null buffer gives an empty character name. It remembers this call's handle, character name and byte counts for 1062 on the same thread, and tracks per-handle write success/failure and resolved `.d2s` path (via `core.fs.handle_path`, falling back to `core.fn.active_save_directory` plus the `.d2s` character name) in thread-safe state. It logs when original returns non-zero (reason `"Windows error <n>."`), when the written count is short (reason `"The write reported fewer bytes than requested."`), or when there is no written-count pointer (reason `"Windows did not report an error code."`).
- **1062** (file handle). It forgets the fields 1061 remembered for the same handle and cleans up the per-handle tracking entry. When original succeeds and the handle had a successful 1061 `.d2s` write (with no failed write on that handle), 1062 removes any sibling `.d2rl` regular file (checked with `symlink_status`, never following symlinks) and logs INFO; a failed removal logs WARN without failing the close. When 1061 failed, any existing `.d2rl` is left untouched. Without an original binding it logs the close failure with those fields (empty when the handles differ).

Without an original binding, both return 1 and log the failure. Nothing is staged or published.

### 3.6 `DeleteCharacterSaveFile` (1360)

Call original with the path; when the path ends in `.d2s` (ASCII case-insensitive), also remove any sibling `.d2rl` regular file (no-op if absent or a symlink), then return 0; the game's delete returns nothing (§0.2). Without an original binding, return 1 without touching `.d2rl`.

### 3.7 `FindFrontendLaunchCachedSaveFile` (1141)

Arguments: the front-end save cache, the requested save name, a flag the original uses when it compares names. The export only forwards the flag, as a whole register.

1. A null cache, a null name or an empty name: return null.
2. Call original with all three. A non-null answer is returned as is.
3. Otherwise take the character name from the request: drop any directory part and a trailing `.d2s` (case-insensitive). Walk the cache entries (`game.field.save_cache.entries`, `game.field.save_cache.count`) and reduce the path (`game.field.save_cache_entry.path`) of each `.d2s` entry the same way. Return the entry whose character name equals the requested one, ignoring ASCII case, only when exactly one does. No match, or two or more: return null.

There is no single-entry fallback. A cache holding one save never answers for a different character, because that could overwrite the other character's cached copy.

### 3.8 `SetSavedGameDirectoryName` (1142)

When `core.settings.china_region()` is true, replace the name with `"Diablo II Resurrected (CN)"`. Then call original with the (possibly replaced) name.

### 3.9 `ValidateSaveVersion` (1210)

The game's character-file reader calls 1210 from a patched site, in place of inline code that only wrote EAX. It is not a C call:

- no argument is passed in a register;
- the input is the file's version dword in the reader's own frame, at the caller's RBP − 92;
- the result is a signed 32-bit code in EAX;
- only EAX and the flags may change: RCX, RDX, R8–R11, XMM0–XMM5 and every callee-saved register are kept.

A MASM entry reads the slot, saves the volatile registers, aligns the stack, calls the C++ return-code function and restores them. Builds without MASM register that function itself.

| Version | Result |
|-|-|
| extended value, extended enabled | 1 |
| extended value, extended disabled | −1 |
| `0x47`…`0x69` | version − `0x68`: `0x68` gives 0, `0x69` gives 1, older versions are negative |
| anything else | −1 |

The reader accepts 0 and 1 and rejects every other code. 1210 needs no binding and calls nothing in the game.

## 4. Items

### 4.1 `DecodeItem` (1211)

Arguments: context, item bytes, byte length, from-save flag, an optional 32-bit out value, version, out error flag. Either out pointer may be null.

**Format probe.** The flags dword is at byte 0, or at byte 2 when the from-save flag is set and the version is below `0x61` (old records carry a two-byte prefix). Then:
- bit 19 clear: a retail item;
- bit 19 set: a wide item, allowed only when the version is at least `0x61`, the next byte is 5, and either the from-save flag is clear, an open read context is wide, or no read context is open and extended is enabled. This mirrors 1218 (§4.7) for standalone save-format item serialization outside an active save-file read context (such as infinite-stock vendor duplication, inactive-room storage, or UI item links), while an open retail read context still refuses wide items even when extended is enabled.

A record too short for the dword, or a wide item that is not allowed, is refused without calling the game: the item-read *failed* flag is set, the error flag becomes 1, the 32-bit out value becomes 0, and the result is 0.

Otherwise, save the item-read state, set it to (*wide* = the probe's answer, *failed* = false), and call original. For a wide item, a result of 0 or less, or an error flag set by the game, marks the read context failed. When the item-read *failed* flag is set afterwards, the result becomes 0 and the error flag becomes 1. Restore the item-read state and return the result.

### 4.2 `ReadItemHeader` (1212)

The same probe and item-read handling as 1211, around the game's header reader (six arguments). A refused probe marks the item failed and returns 0. A wide item whose header read returns 0 or less, or any item-read failure, marks the read context failed and returns 0.

### 4.3 Item flags: `ReadItemFormatFlags` (1207), `WriteItemFormatFlags` (1222)

- **1207** (reader, width). Read the flags. When bit 19 is set, read 8 more bits; a value other than 5, or a failed stream, marks the item failed. Return the flags with bit 19 cleared and remember them in the item-read state. The game never sees the marker.
- **1222** (writer, flags, width). Write the flags with bit 19 set when the write is wide and cleared otherwise. When wide, follow with the 8-bit value 5. Return the first write's result.

### 4.4 Set or unique id: `WriteItemFormatSetUniqueId` (1208), `ReadItemFormatIdentity` (1209)

**1208** replaces the game's own set/unique id write inside its item serializer; the game uses the same call for set and unique items. Arguments: the item first; the serializer's bit writer arrives in the sixth argument position (the game passes it on its stack), and arguments 2 to 5 carry nothing. It returns nothing.
- **The id** is the item's file index (`game.field.item_data.file_index`, signed). A negative index means "none".
- **Width.** 16 bits when the write is wide, 12 bits otherwise. Wide follows the current write context; with none open, the write is wide. While saving is disabled (§1.7) it writes nothing and fails the write.
- **"None"** is written as all ones for the width: `0xFFFF` wide, `0xFFF` retail.
- **Largest id.** `0x7FFF` wide, `0xFFE` retail. A larger id fails the stream, marks the write failed and writes nothing for the field. A null or non-item unit fails the same way.
- **No room.** The game's bit writer returns nothing. When it leaves the stream failed (an id or "none" that does not fit), the write is marked failed. The same holds for every field 1059, 1060, 1222, 1224, 1225, 1235 and 1236 write.

What a refused id means for the player: through 1218 the item's result becomes 0 (§4.7). In a save, that fails the character or stash-page save and sets its latch (§1.7), and 1221 cancels the batch, so no file is replaced and the previous save stays on disk. The item is never dropped, clamped or rewritten as "none"; the save keeps failing while the item exists. Outside a save (for-save flag clear) the failure stays inside that one serialization.

**1209** reads the set or unique id: 16 bits when the item is wide, otherwise the game's width. A value of all ones for that width means "none" and is returned as `0xFFFFFFFF`. For a wide item, a value in `0x8000…0xFFFE` or a failed stream marks the item failed; the value is still returned.

Writer and reader therefore agree on the same wide range: 0…`0x7FFF`, plus "none".

### 4.5 Affixes and rare names: 1235, 1236, 1237, 1238

- **`ReadItemFormatMagicAffix` (1237).** Read 16 bits when the item is wide, else the game's width. A value up to `0x8000` from a clean stream is returned. A wide item whose remembered flags (§4.3) carry the runeword bit (`game.const.item_flag_runeword`) may hold a larger value; it is returned as 0. Anything else fails the stream, marks the item failed, and returns 0.
- **`ReadItemFormatRareName` (1238).** Read 17 bits when the item is wide, else the game's width. A value above `0x10000` or a failed stream fails the stream, marks the item failed and returns 0.
- **`WriteItemFormatMagicAffix` (1235).** A width of 1 is the "has automatic affix" bit; the value must be 0 or 1. For other widths:
  - wide: values up to `0x8000` are written in 16 bits; a larger value on a runeword item (the item 1218 is serializing, `game.field.item_data.flags`) is written as 0 in 16 bits;
  - retail: values up to `0x7FF` are written at the game's width.

  Any other value fails the stream, marks the write failed and returns 0.
- **`WriteItemFormatRareName` (1236).** Wide: up to `0x10000` in 17 bits. Retail: up to `0xFF` at the game's width. Over the limit: fail the stream, mark the write failed, return 0.

### 4.6 Item stat lists: `WriteItemFormatStatList` (1224), `WriteItemFormatStatEnd` (1225), `WriteItemSaveStatId` (1059)

**1224** (item, writer, stat list). A null item fails at once. Otherwise take the list's base stats (through export 1272, §10) and write them in order, wide or retail by the write context. Per stat, the ItemStatCost row comes from `game.fn.ItemStatCostRow` with the item's data context (`game.field.Unit.dataCtx`):

1. Skip stats whose `Save Bits` is 0.
2. Shift the value right by `ValShift`. Skip the stat when the result is 0.
3. Skip a stat already written as part of a group (below) with the same value.
4. Write the id (9 or 16 bits) and record it in the item stat-id set.
5. Stat 326 stops here: it has an id and no value.
6. For a stat outside a group with a non-zero `Save Param Bits`, write the parameter: `Save Param Bits` wide in retail, 32 bits when wide.
7. Write `(shifted value + Save Add)`, capped at the largest unsigned value that fits `Save Bits`, in `Save Bits` bits.
8. For a group head, write each member's value the same way, right after the head, without an id. The member's value is its base stat with parameter 0, or 0 when absent.

| Head | Members |
|-|-|
| 17 | 18 |
| 48 | 49 |
| 50 | 51 |
| 52 | 53 |
| 54 | 55, 56 |
| 57 | 58, 59 |

The list fails on: an id of 32768 or more, a missing ItemStatCost row, `Save Bits` above 32, `ValShift` outside 0…31, an id above `0x1FE` in retail, a non-zero parameter on a stat without `Save Param Bits`, a parameter that does not fit its retail width, or a failed stream. A failure fails the stream and marks the write failed. The export returns nothing.

**1225** (writer). Write the terminator: `0xFFFF` in 16 bits when wide, `0x1FF` in 9 bits otherwise.

**1059** (writer, stat id, width). Record the id in the item stat-id set (§2), then write it with the game's arguments and return the write result.

### 4.7 `SerializeItem` (1218)

Arguments: item, buffer, 64-bit capacity, for-save flag, then two integer pass-through arguments and a pointer pass-through argument. All seven go to the original.

1. While saving is disabled (§1.7), return 0 without calling original; with the for-save flag set, also fail the write.
2. Open a write context. With the for-save flag clear (a packet item) it is wide. With the flag set it copies the outer *wide*, or, with no outer context, is wide exactly when extended is enabled (matching the standalone probe rule of 1211 and 1212, §4.1). Its failure is copied outward only when the for-save flag is set.
3. Remember the item as the item being written (§2) and call original.
4. A result of 0 or less marks the outer context failed. A failure inside the nested context makes the result 0.
5. Restore the item being written and the outer context, and return the result.

### 4.8 `ReadItemsByVersion` (1043)

Arguments: game, player, a pass-through argument, version, two pass-through arguments, out item count.

1. A version that is not accepted (§1.2): set the out count to 0 and return 1.
2. Open a read context. It is wide when the version is the extended value; for `0x69` inside an outer read context, it copies the outer *wide*.
3. Open a custom-page load scope: `svc.inventory.saved_page_load_begin(game, player)` returns a token, which page-6 placements (§4.9) use.
4. Call original, passing `0x69` instead of the extended value.
5. A failed read context makes the result 1.
6. Close the scope with `svc.inventory.saved_page_load_end(token, result == 0)`. When that returns false and the result was 0, the result becomes 1. The inventory service writes its own log lines.

### 4.9 `PlaceDecodedSaveItem` (1044)

Arguments: game, player, pointer to the item, pointer to the parent slot.

An item is a **custom-page item** when it is an item unit, its page (`game.field.item_data.page`) equals `game.const.item_page_custom`, and it has no parent slot. Any other item goes to original and its result is returned.

For a custom-page item:
- no custom-page load scope open (the item did not come through 1043): log ERROR `"Custom page-6 item reached the save placement adapter outside a guarded player item-list load."` and return 12;
- a scope without a provider token, or no `svc.inventory.saved_page_place` binding: log ERROR `"Character contains a custom page-6 item, but no custom player inventory provider is configured."` and return 12;
- otherwise call `svc.inventory.saved_page_place(token, game, player, item, parent slot)`. An answer of 1 returns 0; any other answer returns 12.

## 5. Character saves and stats

### 5.1 `WritePlayerSaveWithEnvironmentCapture` (1058)

Arguments: game, player, output buffer, out byte count, buffer capacity, one pass-through argument.

1. Clear the character latch (§2). While saving is disabled (§1.7): set the out count to 0, log ERROR `"Character save refused: %s is not bound. The existing save of \"%s\" was left unchanged."` and return 1 without calling original. Otherwise install fresh stat-id sets and open a write context whose *wide* is "extended is enabled" (§1.1).
2. Cap the capacity at `0x100000` when extended is enabled, `0xFFFF` otherwise, and call original with the capped value.
3. The save fails when original returns non-zero, the write context failed, the out count pointer is null, or the count is below 1 or above the capped capacity. On failure:
   - log ERROR `"Character save failed before the disk write: character=\"%s\" mod=\"%s\" format=%s native-result=%d encoding-error=%s output-bytes=%s capacity=%d. The save was cancelled. Check earlier save errors and the mod's item and stat data."` with `retail` or `extended`, `yes` or `no`, and the output size (`<unavailable>` when original failed or gave no count pointer);
   - set the character latch;
   - set the out count to 0 when the pointer exists;
   - return original's result when non-zero, else 1.
4. **Level byte.** Read the player's base level (stat 12, parameter 0, through export 1242). When it exceeds 255 and the buffer's header is well-formed (§1.3), set header byte 27 to 255 and recompute the checksum. When the header is not well-formed, log WARN `"Unable to saturate the character save's front-end level byte."`
5. **Developer log.** When `d2rloader.devlog("character_environment")` returns true, log at INFO:
   - `Character save environment: name="%s" size=%d checksum=0x%08X`;
   - `  mod: name="%s"`;
   - `  player stat ids: <id>, <id>…`, then `  item stat ids: …`, each `(none)` when empty. Long lists continue on further lines with the same label.
6. Remove the stat-id sets, close the context and return 0.

Nothing is hashed, kept for 1061, or sent to a remote client (§0.1).

### 5.2 `WritePlayerSaveStatId` (1060)

Like 1059 (§4.6), but the id goes to the player stat-id set.

### 5.3 Character stat lists (`gf`): 1227, 1228, 1230, 1231

**Format.** The two bytes `67 66` ("gf"), then a bit stream of entries, then the terminator, padded to a whole byte. Each entry is:
1. the stat id: 16 bits when wide, else 9;
2. the parameter, when `CSvParam` is non-zero: 32 bits when wide, else `CSvParam` bits;
3. the value: `CSvBits` bits for player lists, or always 32 bits for the pet ("raw") lists.

The terminator is `0xFFFF` (wide) or `0x1FF` (retail). ItemStatCost columns come from `game.fn.ItemStatCostRow` with the unit's data context.

**Writing.** The unit's base stats come from its stat list (`game.field.Unit.statList`) through export 1272. A unit without a stat list is a failure, not an empty list. Per stat:
- skip it when `CSvBits` is 0;
- fail on: an id of 32768 or more, a missing ItemStatCost row, an id above `0x1FE` in retail, `CSvBits` or `CSvParam` outside 0…32, or a non-zero parameter on a stat whose `CSvParam` is 0;
- retail only: the parameter must survive a round trip through `CSvParam` bits, sign-extended and cut to 16 bits;
- record the id in the player stat-id set, then write the entry.

Player lists clamp the value into the `CSvBits` range: 0…2^bits − 1 for unsigned stats, −2^(bits−1)…2^(bits−1) − 1 for `CSvSigned` stats (stored in two's complement). Pet lists write the 32-bit value as is.

- **`WritePlayerStats` (1227)** (unused, unit, in/out cursor, buffer end). Fewer than 2 bytes of room, or any failure: mark the write failed and return 1. On success write "gf" and the stream, move the cursor past the padded list, and return 0.
- **`WritePetFormatStats` (1230)** (unit, open bit writer). Writes the entries and terminator into the game's writer. On failure it fails the stream and marks the write failed.

**Reading.** `ReadPlayerStats` (1228) and `ReadPetStats` (1231) take (unused, unit, in/out cursor, buffer end) and read wide when the read context is wide.

1. Fewer than 2 bytes, or a missing "gf": failure.
2. Read and check the whole list first. Each id must be below 32768 and have an ItemStatCost row; `CSvBits` must be 1…32 and `CSvParam` 0…32; the stream must not run past the end.
3. Retail parameters are sign-extended from `CSvParam` bits and cut to 16 bits. Values narrower than 32 bits are sign-extended when `CSvSigned` is set.
4. Only after the whole list passes, set each entry as a base stat on the unit (export 1249). A bad list never changes the unit.
5. Success: move the cursor past "gf" and the padded stream, return 0. Failure: mark the item failed (which marks the read failed) and return 18.

## 6. Chronicle block

### 6.1 Format

The Chronicle discoveries live in the stash page whose section kind is 2. The block is a 20-byte header followed by 10-byte records.

| Field | Bytes | Type |
|-|-|-|
| magic, `C0 ED EA C0` | 0–3 | u32 |
| version 1 | 4–5 | u16 |
| number of set records | 6–7 | u16 |
| number of unique records | 8–9 | u16 |
| number of runeword records | 10–11 | u16 |
| zero | 12–19 | |

Records follow in category order: sets, then uniques, then runewords. Each is u32 row id, u16 tag, u32 value.

**Valid record.**
- Set or unique: the row id is at most `0xFFFF` and below the row count of its table (`game.field.data_tables.setitems_count` or `game.field.data_tables.uniqueitems_count` on `game.fn.get_data_tables(game.const.chronicle_data_edition)`). With no tables, nothing is valid.
- Runeword: the id is below `0x10000` and `game.fn.runeword_id_valid(id)` accepts it. On write the tag must be 0; on read it may be 0 or 27229.

The tag 27229 stands in for a stored 0 on sets and uniques.

### 6.2 `WriteSaveBlock` (1104)

Arguments: the discovery sets, in/out cursor, buffer end. The three lists (`game.field.chronicle_sets.sets`, `.uniques`, `.runewords`) are hash tables (`game.field.chronicle_table.buckets`, `.bucket_count`) of linked nodes (`game.field.chronicle_node.next`, `.category`, `.id`, `.tag`, `.value`).

1. A null argument, a cursor past the end, or less than 20 bytes of room: return 0.
2. Every binding named above, `game.fn.get_data_tables`, `game.const.chronicle_data_edition`, the two row counts and `game.fn.runeword_id_valid` must be bound, and there must be data tables when the set or unique list has a node. Otherwise no discovery would be saved correctly: write nothing, mark the write failed, set the stash latch, log ERROR `"Chronicle save refused: %s. The save batch was cancelled."` and return 0.
3. Walk the lists in category order. Skip a node that is invalid or whose category differs from its list. Write each valid node as a record until either its category reaches `0xFFFF` records or the buffer is full; nodes beyond that are dropped.
4. On sets and uniques, a tag of 0 is written as 27229. Runewords are written with tag 0.
5. Write the header with the counts actually written, move the cursor past the last record, and return 1.
6. When nodes were dropped, log WARN `"Chronicle save reached the existing-format capacity; excess discoveries were not written."` When nodes were skipped, log WARN `"Chronicle save skipped an invalid discovery entry."`

### 6.3 `ReadSaveBlock` (1105)

Arguments: out list, in/out cursor, buffer end. Returns the out list, or null when it is null.

1. Check the header (magic and version), that every counted record fits, and that every record is valid, before anything is allocated.
2. Allocate one 12-byte entry per record through `game.fn.mem_alloc`. Each entry is u32 id, u16 category (0, 1 or 2), u16 tag, u32 value. Runeword tags of 27229 read back as 0; set and unique tags keep the stored value.
3. Fill `game.field.chronicle_list.entries`, `.count` and `.capacity` (count and capacity are 64-bit; all 64 bits are written because the game doesn't clear the record first), set `.valid` to 1, and move the cursor to the end of the block.

Any failure (bad header, truncation, an invalid record, no data tables while a count is non-zero, allocation failure) leaves the list empty with `.valid` 0 and the cursor unchanged.

A write followed by a read gives back the same entries, except that a set or unique tag of 0 reads back as 27229.

## 7. Shared stash and save batches

### 7.1 `ReadSharedStashStreams` (1214)

Arguments: game, client, player (the player is passed through to original). Return 27 for a null client, a missing stream binding (§1.4), a damaged stream list, or any failing page; a damaged list and a failing page log the shared-stash ERROR of §3.2, a missing binding logs ERROR `"Shared stash rejected: %s is not bound, so its pages cannot be checked. The stash of \"%s\" was left unchanged."`. Otherwise open a read context with *wide* false (each page's own items decide their width), call original, and close the context. A failed context returns 27; otherwise original's result is returned.

### 7.2 `WriteAdvancedStashProxySaveToBuffer` (1216), `WriteExpansionPlayerDataSaveToBuffer` (1217)

Arguments: two pass-through arguments, then the page's 64-byte header; 1216 takes a fourth pass-through argument after it (§0.2). Despite its name, 1216 writes every tab page: each normal tab (kind 0) and the advanced-stash page (kind 1), one call per page, and its error line names the section `advanced stash` for both kinds. 1217 writes the expansion player-data page holding the Chronicle block (kind 2), which is always the last page.

1. While saving is disabled (§1.7): log ERROR `"Shared stash save refused: section=%s, %s is not bound. The existing stash was left unchanged."` and return 0. Otherwise open a write context whose *wide* is "extended is enabled" (§1.1) and call original with every argument: 1216 with all four, 1217 with all three.
2. A result of 0 or less, or a failed context: log ERROR `"Shared stash save failed: section=%s character=\"%s\" format=%s native-result=%d encoding-error=%s. The save batch was cancelled. Check item and stat data for this mod."` with section `advanced stash` (1216) or `expansion player data` (1217); set the stash latch; return 0.
3. A section longer than 65,535 bytes does not fit the header's u16 length (§1.4): log ERROR `"Shared stash save failed: section=%s character=\"%s\" is %d bytes, more than the %d a stash page header can record. The save batch was cancelled."`, set the stash latch and return 0.
4. Success: write the header's version field (bytes 8–11): the extended value when extended is enabled, 105 otherwise. Return the section length.

### 7.3 `WriteStashItemList` (1220)

Arguments: game, stash body, buffer, capacity, flag, and a trailing argument (§0.2). Call original with all six. A negative result becomes 0 and marks the write failed. While saving is disabled (§1.7), return 0 without calling original.

### 7.4 `FinishSaveBatch` (1221)

Argument: the client (§0.2).

**Truncated stash.** 1214 and 1215 record, per client, how many signed pages of kind 0 or 1 its stash streams hold. When a batch wrote at least one tab page (a successful 1216) but fewer than that, 1221 treats the batch as failed and logs ERROR `"Shared stash save refused: only %u of the %u tab pages the stash holds would be written. Check [d2rcore.stash] add_shared_tabs for this mod."` A committed batch's count becomes the new floor.

When either batch-failed latch is set or saving is disabled (§1.7), call `game.fn.save_batch_abort(client)` so that no file is replaced, and log ERROR `"Save batch cancelled. Existing files were not replaced. See the earlier character or shared stash save error for the failed step."` (when that function is unbound, log the §1.7 ERROR instead). Otherwise call original with the client, which commits the batch. Both latches are cleared either way.

The character (1058) and every stash section (1216, 1217) of one save are produced before 1221, so a failure anywhere leaves every file on disk as it was.

### 7.5 `AppendSaveInputBytes` (1343)

Arguments: client id, bytes, length, start-new-stream flag. It guards the TCP/IP upload of a joining player's save.

The stream bindings of §1.4 and `game.fn.find_client` must all be bound. Otherwise return 0 without calling original; the first refusal for each missing binding logs ERROR `"Save upload rejected: %s is not bound, so the upload cannot be checked."`.

Return 0 when:
- the length is negative, or the bytes are null with a non-zero length;
- `game.fn.find_client(id)` finds no client;
- the client has no streams and the flag is clear.

Then work out the total size of the stream this chunk lands in (a new stream when the flag is set, the last one otherwise) and its first 8 bytes.

- **Stream 0 (the character).** Below 64 KiB: call original. At 64 KiB or more, call original only when extended is enabled, the total is at most 1 MiB, and the stream starts with `55 AA 55 AA 05 00 52 44`. Otherwise return 0.
- **Later streams (stash pages).** Below 64 KiB: call original. At 64 KiB or more, call original only when the stream does not start with the save signature. Otherwise return 0.

### 7.6 `GetSharedStashGoldLimit` (1125)

`n` = `game.fn.shared_stash_tab_count()`: the game's total number of normal shared tabs, not the `add_shared_tabs` setting. That total is 3 plus `add_shared_tabs`, and 2 more in a Reign of the Warlock game (stash-tabs.md has the details). Return `n` × 2,500,000 when `n` is below 859, else 2,147,483,647. Without the binding, return 0.

### 7.7 `IncrementAdvancedStashItemQuantity` (1000)

Arguments: owner unit, item id.

1. Return null unless the owner has `game.const.state_advanced_stash` (`game.fn.unit_has_state`).
2. Find the item with `game.fn.advanced_stash_item_by_id(owner, id)`. When there is none, log ERROR `"Advanced stash item %u was not found on its owner."` and return null.
3. Look up the item's base row with `game.fn.ItemsRow(data context, game.field.unit.class_id)`. When `game.field.ItemsRow.advancedStashStackable` is set and the 32-bit quantity (`game.field.item_data.advanced_stash_quantity`), compared unsigned, is below the materials limit, add 1 to the quantity and return the item.
4. Otherwise return null.

The materials limit is `[d2rcore.stash] set_materials_limit` from `core.settings.stash_set_materials_limit()`, read at registration, 99 by default and never above 255.

## 8. Settings

| Setting | Values | Default | Read through |
|-|-|-|-|
| `[d2rcore.save_format] mode` | `"retail"`, `"extended"` | `"retail"` | `core.settings.save_format_extended` |
| `[d2rcore.stash] set_materials_limit` | 0…255 | 99 | `core.settings.stash_set_materials_limit` |

Both are read once, when the group registers.

## 9. Bindings

Every name below is one the code resolves.

**`game.fn`**
- originals (21): `ReadItemsByVersion.original`, `PlaceDecodedSaveItem.original`, `WritePlayerSaveWithEnvironmentCapture.original`, `WriteD2sFileWithEnvironment.original`, `CloseD2sFileWithEnvironment.original`, `ReadOfflineCharacterSummaryWithEnvironment.original`, `FindFrontendLaunchCachedSaveFile.original`, `SetSavedGameDirectoryName.original`, `DecodeItem.original`, `ReadItemHeader.original`, `WritePlayerSaveIntro.original`, `ReadSharedStashStreams.original`, `ProcessSaveFile.original`, `WriteAdvancedStashProxySaveToBuffer.original`, `WriteExpansionPlayerDataSaveToBuffer.original`, `SerializeItem.original`, `ReadSavePreviewBytes.original`, `WriteStashItemList.original`, `FinishSaveBatch.original`, `AppendSaveInputBytes.original`, `DeleteCharacterSaveFile.original`;
- bit streams: `bit_reader_read`, `bit_writer_write`;
- data: `ItemStatCostRow`, `ItemsRow`, `get_data_tables`, `runeword_id_valid`, `mem_alloc`;
- units and clients: `unit_has_state`, `unit_room`, `end_death_room_cleanup`, `end_death_unit_cleanup`, `find_client`, `client_reset_save_streams`;
- stash and batches: `advanced_stash_item_by_id`, `shared_stash_tab_count`, `save_batch_abort`.

The bindings every save write needs are listed in §1.7.

**`game.field`**
- `BitStream.error`;
- `unit.kind`, `unit.id`, `unit.class_id`, `unit.data`, `Unit.statList`, `Unit.dataCtx`;
- `item_data.flags`, `item_data.page`, `item_data.file_index`, `item_data.advanced_stash_quantity`;
- `player_data.name`;
- `ItemStatCost.saveBits`, `ItemStatCost.valShift`, `ItemStatCost.csvBits`, `ItemStatCost.csvParam` (one byte each), `ItemStatCost.saveAdd`, `ItemStatCost.saveParamBits`, `ItemStatCost.flags` (four bytes each);
- `ItemsRow.advancedStashStackable`;
- `client.save_streams`, `client.save_stream_count`, `save_stream.data`, `save_stream.size`;
- `data_tables.setitems_count`, `data_tables.uniqueitems_count`;
- `chronicle_sets.sets`, `chronicle_sets.uniques`, `chronicle_sets.runewords`;
- `chronicle_table.buckets`, `chronicle_table.bucket_count`;
- `chronicle_node.next`, `chronicle_node.category`, `chronicle_node.id`, `chronicle_node.tag`, `chronicle_node.value`;
- `chronicle_list.entries`, `chronicle_list.count`, `chronicle_list.capacity`, `chronicle_list.valid`;
- `char_summary.level`;
- `save_cache.entries`, `save_cache.count`, `save_cache_entry.path`.

**`game.const`**: `unit_type_player`, `unit_type_item`, `item_flag_runeword`, `isc_flag_csv_signed`, `item_page_custom`, `stat_level`, `state_advanced_stash`, `save_stream_stride`, `chronicle_data_edition`.

**Host services**
- `core.log.info`, `core.log.warn`, `core.log.error`;
- `d2rloader.devlog`;
- `core.mod.name`;
- `core.settings.save_format_extended`, `core.settings.stash_set_materials_limit`, `core.settings.china_region`;
- `core.fs.handle_path`, `core.fn.active_save_directory`;
- `svc.inventory.saved_page_load_begin`, `svc.inventory.saved_page_place`, `svc.inventory.saved_page_load_end`.

**Other OpenLoader exports** (looked up by ordinal in the shared export table): 1242 (read a base stat), 1249 (set a base stat), 1272 (copy a stat list's base stats).

**Missing bindings.** The first time an export finds a binding it needs unbound, it logs ERROR `"%s: binding %s is not bound; the export runs without its added checks."` (once per export and binding). Then:
- a missing original makes the export return its failure value (§1.8, or 0, null or 1 as its section states);
- 1214, 1215 and 1343 refuse without calling original when a binding their checks need is missing, with their own ERROR instead of the one above (§7.1, §3.2, §7.5);
- every other export takes its documented failure path.

## 10. Cross-group dependencies

| Dependency | Owner | Used by |
|-|-|-|
| Base-stat read, base-stat write, base-stat copy (1242, 1249, 1272) | wide-stats group | §4.6, §5.1, §5.3 |
| Custom player page load scope and placement | inventory service | §4.8, §4.9 |
| `[d2rcore.save_format]`, `[d2rcore.stash]`, China-region detection, restart notice on reload | settings owner | §1.1, §3.8, §7.7 |
| Developer log categories | core logging | §5.1 |
| Item-read state shared with `ReadWideItemProperties` (1320) | wide-stats group | §2, §4.1 |
| Shared-stash tab hooks (135–143, 1027–1029) and `add_shared_tabs` | stash-tabs spec (`stash-tabs.md`) | §0.1, §7.6 |

## 11. Synthetic test vectors (fakegame)

| Id | Setup | Call | Expected |
|-|-|-|-|
| V-1.2-1 | extended disabled | accept `0x69`, `0x47`, `0x46`, 1146224645 | yes, yes, no, no |
| V-1.2-2 | extended enabled | accept 1146224645; cap of 1146224645; cap of `0x69` | yes; `0x100000`; `0xFFFF` |
| V-1.2-3 | extended disabled | cap of 1146224645 | `0xFFFF` |
| V-1.4-1 | page streams | empty; 2 bytes; 8 bytes not starting with the signature; a valid 64-byte page; same page with length field 65; same page with kind 3 | pass, fail, pass, pass, fail, fail |
| V-1.4-3 | a valid 64-byte page with header format 3; with gold `0x80000000` | page check | fail; fail |
| V-1219-1 | header (`55 AA 55 AA`, `0x69`), count 3000 | 1219 | 3000, read context not wide |
| V-1219-2 | (`55 AA 55 AA`, 1146224645), count 3000, extended disabled | 1219 | 0 |
| V-1219-3 | (`55 AA 55 AA`, 1146224645), count 70000, extended enabled | 1219 | 70000, read context wide |
| V-1219-4 | (`55 AA 55 AA`, `0x69`), count 70000 | 1219 | 0 |
| V-1219-5 | (`55 AA 55 AA`, `0x46`), count 2000; and signature `12345678` | 1219 | 0; 0 |
| V-1215-1 | extended file, extended disabled | 1215 | 9, out cleared, ERROR "Character save rejected: its save format …" |
| V-1215-2 | valid retail file, a 2-byte stash stream | 1215 | 9, stash ERROR |
| V-1215-3 | valid extended file, original returns 0, a nested item read failed | 1215 | 9; unit freed; client streams reset; extended-record ERROR |
| V-1063-1 | original succeeds after 1219 accepted `0x69` or the extended value, summary level 0 | 1063 | returns 1; level 255 |
| V-1063-2 | the same with `0x68`, `0x60` or `0x47` | 1063 | returns 1; level 0 |
| V-1360-1 | original bound | 1360 | 0; removes sibling `.d2rl` regular file if present |
| V-1141-1 | original misses; cache holds `Saves/foo.d2s`; name `"FOO.D2S"` | 1141 | that entry |
| V-1141-2 | original misses; cache holds only `Bar.d2s`; name `"Foo.d2s"` | 1141 | null |
| V-1141-3 | original misses; cache holds `a/Foo.d2s` and `b/foo.d2s`; name `"Foo.d2s"` | 1141 | null |
| V-1141-4 | any flag value | 1141 | the original receives it |
| V-1211-3 | a wide item whose decoder calls 1320 | 1211 | 1320 reads wide; a truncated property list fails the decode |
| V-1211-1 | flags with bit 19 set, next byte 4, version `0x69`, wide read context | 1211 | 0, error flag 1, the 32-bit out value 0 and nothing beside it written |
| V-1211-2 | bit 19 set, next byte 5, version `0x60` | 1211 | 0, error flag 1 |
| V-1211-4 | standalone `forSave=1` / `fromSave=1` round-trip, no read context, extended enabled | 1218, 1212, 1211 | wide serialized and decoded cleanly; bad marker or version `0x60` still refused |
| V-1211-5 | standalone `fromSave=1`, no read context, extended disabled | 1212, 1211 | wide item refused; retail item accepted |
| V-1211-6 | open retail read context, extended enabled, wide item with `fromSave=1` | 1212, 1211 | refused; read context marked failed by 1212 |
| V-1207-1 | stream bytes `10 00 88 00 05` | 1207 | flags with bytes `10 00 80 00`; 40 bits read; no failure |
| V-1207-2 | stream bytes `10 00 88 00 03` | 1207 | flags with bytes `10 00 80 00`; item failed |
| V-1222-1 | wide, flags bytes `10 00 80 00` | 1222 | writes `10 00 88 00`, then 5 in 8 bits |
| V-1235-1 | wide; value `0x9000`; serializing a runeword item / a plain item | 1235 | writes 0 in 16 bits / fails |
| V-1236-1 | retail, value `0x100` | 1236 | 0, stream failed, write failed |
| V-1224-1 | wide; stats 17 = 40, 18 = 60, both `ValShift` 0 | 1224 | id 17 (16 bits), value 17, value 18; no separate id 18 |
| V-5.3-1 | retail; stat 0 = 30, `CSvBits` 10 | 1227 | `67 66`, bits `000000000 0111100000 111111111`; cursor +6 |
| V-5.3-2 | unsigned stat 2327 with `CSvBits` 11; signed stat −5 with `CSvBits` 8 | 1227 | 2047; `0xFB` |
| V-5.3-3 | list whose second entry has an unknown id | 1228 | 18; first entry not applied |
| V-6-1 | one set discovery (row 4, tag 0, value 1778384896) | 1104 | `C0 ED EA C0 01 00 01 00 00 00 00 00` + 8 zero bytes + `04 00 00 00 5D 6A 00 00 00 6A`; 30 bytes; returns 1 |
| V-6-2 | the block from V-6-1 | 1105 | one entry (4, category 0, tag 27229, 1778384896); valid 1 |
| V-6-3 | header with version 2 | 1105 | list empty, valid 0, cursor unchanged |
| V-1216-1 | original returns 0 | 1216 | 0; stash latch set; then 1221 calls `save_batch_abort` and logs ERROR |
| V-1216-2 | extended enabled, original returns 500 | 1216 | 500; header version 1146224645 |
| V-1216-3 | extended enabled; a kind-0 tab page, then a kind-1 page | 1216 twice | both headers get version 1146224645 |
| V-1.7-1 | either format, `game.field.item_data.file_index` unbound (likewise for each other §1.7 binding, and export 1272) | register, then 1058, 1216, 1218, 1221 | one ERROR at registration naming it; 1058 returns 1; 1216 and 1218 return 0; no original that writes runs; 1221 calls `save_batch_abort`, or, when that is the missing binding, logs that the batch could not be cancelled |
| V-1.7-2 | setting retail, an extended file on disk | load attempt, then a session | refused; the file stays byte-identical |
| V-1.7-3 | either format, every §1.7 binding bound | 1208 for id 300 and 1222 with no context open | no binding ERROR; 16 bits `0x012C`; 40 bits |
| V-1213-1 | original returns 0, 1 or 3 | 1213 with five distinct arguments | the original receives all five; 1213 returns its result |
| V-1213-2 | `WritePlayerSaveIntro.original` unbound | 1213 | returns 1; the write is failed |
| V-1213-3 | original returns 0; 7, then 8 bytes from the header start to the buffer end | 1213 | returns 1, nothing stamped, the write is failed; returns 0, version stamped |
| V-1218-1 | retail | 1218 with for-save clear / set | wide / retail |
| V-1218-2 | either | 1218 with seven distinct arguments, a capacity above 32 bits | the original receives all seven unchanged |
| V-1208-1 | wide / retail; file index 300 | 1208 | 16 bits `0x012C` / 12 bits `0x12C` |
| V-1208-2 | wide / retail; file index −1 | 1208 | 16 bits `0xFFFF` / 12 bits `0xFFF` |
| V-1208-3 | wide; ids 32767, 32768, 36864, 65534 | 1208 | written; fails; fails; fails (nothing written, stream and write failed) |
| V-1208-4 | retail; ids `0xFFE`, `0xFFF` | 1208 | written; fails |
| V-1208-5 | extended save whose item has unique id `0x9000` | 1058, then 1221 | 1058 returns 1, character latch set; 1221 calls `save_batch_abort` |
| V-1.4-2 | empty extended kind-0 page | page check | 68 bytes: `55 AA 55 AA 02 00 00 00 05 00 52 44 00 00 00 00 44 00 00 00 00 00 00 00`, 40 zero bytes, `4A 4D 00 00`; passes |
| V-5.3-4 | wide; stat 0 = 30, `CSvBits` 10 | 1227 | `67 66 00 00 1E FC FF 03` |
| V-1222-2 | retail / wide; flags bytes `10 00 80 00` | 1222 | `10 00 80 00` / `10 00 88 00 05` |
| V-1224-2 | item stat id 600, value non-zero | 1224 | retail: fails; wide: id written as `58 02` |
| V-1343-1 | stream 0 grows past 64 KiB, starts `55 AA 55 AA 05 00 52 44`, extended enabled | 1343 | original's result |
| V-1343-2 | stream 1 grows past 64 KiB, starts with the signature | 1343 | 0 |
| V-1343-3 | a stream binding or `game.fn.find_client` unbound; two chunks | 1343 | 0 both times; original not called; one ERROR |
| V-1125-1 | tab counts 0, 3, 858, 859 | 1125 | 0; 7,500,000; 2,145,000,000; 2,147,483,647 |
| V-1000-1 | owner in the advanced-stash state, stackable item, quantity 98, limit 99 | 1000 | quantity 99; returns the item |
| V-1000-2 | same, quantity 99 | 1000 | null; quantity unchanged |
| V-1000-3 | same, quantity 256 or `0x80000000` | 1000 | null; quantity unchanged |
| V-1000-4 | class id 512, file index 7 | 1000 | the items row of 512 is read |
