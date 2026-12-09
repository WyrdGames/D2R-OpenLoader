# D2RCore compatibility spec — group 05: Save files and item serialization

Scope: the 40 exports of the "Save files and item serialization" group of the D2RCore 1.3.1-beta interface.
Implementation target: `compat/d2rcore/saves/` inside `OpenLoaderCompatCore.dll`.

## 0. How to read this spec

- **Calling convention.** Every export uses the Microsoft x64 calling convention and is exported by its undecorated name at the listed ordinal. The game image calls every export in this group through its import table, so each export keeps the exact argument list given below.
- **Original.** Most exports replace a game routine and call it at a defined point. `game.fn.<Export>.original` is the game routine the export replaces. "Call original" means: call it with **all** of the export's own arguments, unchanged and in the same order (including stack arguments), and use its result as stated.
- **Game-side dependencies** are neutral bindings filled by the host from its manifest through the binding registry: `game.fn.*` (a game function), `game.var.*` (a game global), `game.field.*` (a field of a game object, or a field of a game-defined save record inside a byte buffer) and `game.const.*` (a game-defined constant or data-table row id). This spec never states a position, size or width of a game field or record; it states only D2RLoader's own formats. Section 9 lists every binding.
- **Opaque types.** `Unit*`, `Game*`, `Client*`, `Inventory*`, `BitBuffer*`, `StatList*`, `SaveInput*`, `ChronicleSets*`, `ChronicleList*` are opaque game pointers.
- **Bit buffers.** `game.fn.bits.Init(buf, data, byteCount)`, `game.fn.bits.Write(buf, value, bitCount)`, `game.fn.bits.Read(buf, bitCount) → uint32`, `game.fn.bits.BytesUsed(buf)` (whole bytes touched, rounded up). `game.field.bitBuffer.error` is the buffer's sticky error flag; "fail the buffer" means set it to 1.
- **Exceptions.** No C++ exception escapes an export. An export that catches one behaves as its documented failure path.
- **Logging.** `Log(level, text)` writes one line to the D2RLoader core log at `INFO`, `WARN` or `ERROR`. Quoted texts are normative and are D2RLoader's own strings. `%s`/`%d`/`%u`/`%08X`/`%.*s` have printf meaning; `<unknown>` replaces a missing name. Log line format for stat-id lists (§7.1): `  player stat ids: <id>[, <id>]...` or `  player stat ids: (none)`, and likewise for item stat ids.
- **Names in messages.** `CharName(p)` = the NUL-terminated name read from `p`, truncated to at most 64 bytes, or `<unknown>` when the name pointer is null. `ModName` = the active mod's name, or `<none>` when no mod is active.
- **Threads.** Save, load and item serialization run on the thread that calls the export (the game's save or load thread). All per-thread state in §3 is thread-local.
- **Data-table row ids.** Game data-table row ids used by this group (stat ids, state ids, page indices and similar small integers) are accessed through `game.const.stat.*`, `game.const.state.*`, `game.const.inventory.*` and related bindings listed in §9.
- **Identifier validation.** A string is *validated as an identifier* when it is non-empty, at most 256 bytes, starts with an ASCII letter, digit or underscore, and contains only ASCII letters, digits, underscores, hyphens and dots. The full validation rules are owned by the environment owner (§10).

## 1. Export table

| Ordinal | Name | Section |
|-|-|-|
| 1000 | `IncrementAdvancedStashItemQuantity` | 8.2 |
| 1043 | `ReadItemsByVersion` | 5.4 |
| 1044 | `PlaceDecodedSaveItem` | 5.5 |
| 1058 | `WritePlayerSaveWithEnvironmentCapture` | 7.1 |
| 1059 | `WriteItemSaveStatId` | 6.5 |
| 1060 | `WritePlayerSaveStatId` | 6.5 |
| 1061 | `WriteD2sFileWithEnvironment` | 7.2 |
| 1062 | `CloseD2sFileWithEnvironment` | 7.3 |
| 1063 | `ReadOfflineCharacterSummaryWithEnvironment` | 7.4 |
| 1104 | `WriteSaveBlock` | 6.7 |
| 1105 | `ReadSaveBlock` | 6.6 |
| 1125 | `GetSharedStashGoldLimit` | 8.1 |
| 1141 | `FindFrontendLaunchCachedSaveFile` | 8.4 |
| 1142 | `SetSavedGameDirectoryName` | 8.3 |
| 1207 | `ReadItemFormatFlags` | 5.7 |
| 1209 | `ReadItemFormatIdentity` | 5.8 |
| 1211 | `DecodeItem` | 5.2 |
| 1212 | `ReadItemHeader` | 5.3 |
| 1213 | `WritePlayerSaveIntro` | 4.4 |
| 1214 | `ReadSharedStashStreams` | 4.5 |
| 1215 | `ProcessSaveFile` | 4.1 |
| 1216 | `WriteAdvancedStashProxySaveToBuffer` | 4.6 |
| 1217 | `WriteExpansionPlayerDataSaveToBuffer` | 4.6 |
| 1218 | `SerializeItem` | 5.1 |
| 1219 | `ReadSavePreviewBytes` | 4.3 |
| 1220 | `WriteStashItemList` | 4.7 |
| 1221 | `FinishSaveBatch` | 4.8 |
| 1222 | `WriteItemFormatFlags` | 5.6 |
| 1224 | `WriteItemFormatStatList` | 6.3 |
| 1225 | `WriteItemFormatStatEnd` | 6.4 |
| 1227 | `WritePlayerStats` | 6.1 |
| 1228 | `ReadPlayerStats` | 6.2 |
| 1230 | `WritePetFormatStats` | 6.1 |
| 1231 | `ReadPetStats` | 6.2 |
| 1235 | `WriteItemFormatMagicAffix` | 5.9 |
| 1236 | `WriteItemFormatRareName` | 5.10 |
| 1237 | `ReadItemFormatMagicAffix` | 5.9 |
| 1238 | `ReadItemFormatRareName` | 5.10 |
| 1343 | `AppendSaveInputBytes` | 4.2 |
| 1360 | `DeleteCharacterSaveFile` | 7.5 |

40 exports.

## 2. D2RLoader's own data formats

All integers below are little-endian.

### 2.1 Save format mode (setting)

`[d2rcore.save_format] mode = "retail" | "extended"` in the D2RLoader settings (mods may override it). Any other value is a settings error with the expected-values text `"retail" or "extended"`. The value is latched once when the core starts: `ExtendedEnabled` is true for `"extended"`. A later change is not applied and logs `WARN` `Changing d2rcore.save_format.mode requires restarting D2RLoader. The current save format remains active.`

### 2.2 Extended save version and size limits

- `ExtendedVersion` = 1,146,224,645 (the bytes `05 00 52 44` read as little-endian u32) is D2RLoader's save-version value for extended saves and extended shared-stash pages. It is written where the game writes its save version (`game.field.d2sHeader.version`, `game.field.d2iPage.version`).
- `RetailVersion = game.const.save.currentVersion`; `AcceptedRetail(v)` is `game.const.save.oldestVersion ≤ v ≤ game.const.save.currentVersion`.
- `VersionAccepted(v)` = `AcceptedRetail(v)`, or `v == ExtendedVersion` **and** `ExtendedEnabled`.
- `SizeLimit(v)` = 1,048,576 bytes when `v == ExtendedVersion`, else `game.const.save.retailMaxBytes`.
- When an extended file is handed to the game, the game sees `RetailVersion` instead of `ExtendedVersion` ("version mapped to retail").

### 2.3 Extended item record

An item record is in the extended format when its flags value has **bit 19** (`0x00080000`, D2RLoader's extended-item marker) set. The flags value is `game.field.itemRecord.flags` of the record (§5.2).

In an extended record, after the flags field, D2RLoader writes one 8-bit marker byte with value `5`. The widened fields are:

| Field | Retail encoding (game) | Extended encoding (D2RLoader) |
|-|-|-|
| Magic prefix/suffix id | `game.const.itemfmt.affixBits`, max `game.const.itemfmt.affixMax` | 16 bits, max `0x8000` |
| Rare name id | `game.const.itemfmt.rareNameBits`, max `game.const.itemfmt.rareNameMax` | 17 bits, max `0x10000` |
| Item identity (§5.8) | call-site width, "none" = `game.const.itemfmt.identityNone` | 16 bits, valid `0..0x7FFF`, "none" = `0xFFFF` |
| Stat id in a stat list | `game.const.itemfmt.statIdBits`, terminator `game.const.itemfmt.statEnd` | 16 bits, valid `0..0x7FFF`, terminator `0xFFFF` |
| Stat parameter | ItemStatCost save-param bits | 32 bits whenever the stat has any parameter bits |

Retail stat ids must be `< game.const.itemfmt.statEnd`.

### 2.4 Character environment sidecar (`<name>.d2rl`)

Stored next to `<name>.d2s` in the active save folder. Every field is little-endian; strings are a `u32` byte length followed by that many bytes (no terminator), at most 1,024 bytes.

**Container header (44 bytes)**

| Bytes | Field | Rule |
|-|-|-|
| 0–3 | magic | ASCII `D2RL` |
| 4–5 | containerVersion | `2` (version `1` is a legacy layout; readers report it as "unsupported version") |
| 6–7 | headerSize | `44` |
| 8–11 | bodyLength | `≤ 2,097,152`; file length must equal `44 + bodyLength` (mismatch → error code `13`) |
| 12–43 | bodyDigest | SHA-256 of the body bytes |

**Body: fixed record**

| Field | Type | Rule |
|-|-|-|
| schema | u32 | `0` = no mod block, `1` = mod block present; `≥ 2` rejected |
| reserved0 | u32 | must be `0` |
| d2sChecksum | u32 | checksum field of the completed `.d2s` |
| d2sSize | u32 | byte length of the completed `.d2s` (non-zero) |
| d2sSha256 | 32 bytes | SHA-256 of the completed `.d2s` (not all zero) |
| recordId | 16 bytes | random identifier of this character's sidecar history |
| createdAt | u64 | Unix seconds when this history started |
| updatedAt | u64 | Unix seconds of this publish |
| revision | u64 | starts at 1, +1 per publish; `0xFFFFFFFFFFFFFFFF` is never continued |
| previousSidecarSha256 | 32 bytes | SHA-256 of the previous sidecar file's bytes; zero for a new history |
| historyFlags | u32 | `≤ 7`: bit 0 = history restarted while an earlier sidecar existed, bit 1 = time anomaly, bit 2 = unsealed |
| reserved1 | u32 | must be `0` |
| observationMask | u64 | `≤ 63`; OR-accumulated |
| observationCount | u32 | saturating sum |
| reserved2 | u32 | must be `0` |
| firstObservedAt | u64 | Unix seconds, minimum non-zero value seen |
| lastObservedAt | u64 | Unix seconds, maximum value seen |
| sealMode | u32 | `≤ 1` (unsupported, see below) |
| reserved3 | u32 | must be `0` |
| sealBlockA | 64 bytes | unsupported, see below |
| sealBlockB | 64 bytes | unsupported, see below |
| gameVersion | string | the game's version text |
| gameBuild | string | the game's build text |

**Body: environment section** (present after the fixed record)

1. If `schema == 1`, the mod block: `modPresent` u32 (`≤ 1`), `dataBuild` u32, then strings `modId` (validated as an identifier), `modName`, `modAuthor`, `modDescription`, `modVersion`.
2. Plugin list: `count` u32 (`≤ 256`), then `count` entries of: `entryKind` u32 (`1..2`), `source` u32 (`1..3`), `abiVersion` u32, `pluginFlags` u32 (the SDK `PluginFlags` value), `hasDigest` u32 (`≤ 1`), `reserved` u32 (`0`), `binaryDigest` 32 bytes (SHA-256 of the plugin binary; all zero when `hasDigest == 0`), then strings `id` (validated as an identifier), `name`, `fileName`, `version`.
3. Stat-encoding list: `count` u32 (`≤ 32,768`), then `count` entries of: `statId` u32, `descA` u8, `section` u8 (`≤ 1`: 0 item stat ids, 1 player stat ids), `descB` u8, `descC` u8, `descD` u32, `descE` u32, `descF` u8, `descG` u8, two reserved bytes (`0`), then string `statName` (the ItemStatCost row name, validated as an identifier). `descA`…`descG` are the stat's save-encoding descriptor values in the order the environment owner (§10) defines them; this group copies them unchanged.
4. The body must end exactly here. The environment section is validated by the environment-manifest rules of the environment owner (§10); a sidecar failing them is rejected.

The values written for the mod block, plugin list and stat list come from the environment capture (§7.1); their semantics are owned by the environment owner (§10).

**Seal (unsupported).** `sealMode`, `sealBlockA` and `sealBlockB` belong to a sealing feature that the open implementation does not support. The open implementation always writes `sealMode = 0`, both seal blocks all zero, and `historyFlags` bit 2 set; it creates no key material. When reading any sidecar it ignores the seal blocks and treats the record as unverified.

**Reader errors** (codes used in the status cache, §7.4): `1` no data, `2` reserved, `3` length over a limit, `4` reserved, `5` bad magic, `6` unsupported container version, `7` truncated header or wrong headerSize, `8` bodyLength over the limit, `9` bodyDigest mismatch, `10` `schema ≥ 2`, `historyFlags > 7`, `observationMask > 63`, `modPresent > 1`, `hasDigest > 1`, a stat `section > 1` or a plugin `entryKind`/`source` out of range, `11` truncated field, a non-zero reserved field, `sealMode > 1`, a non-zero digest with `hasDigest == 0`, a string over 1,024 bytes or failing identifier validation, or bytes left after the environment section, `12` internal failure, `13` file length does not equal `44 + bodyLength`.

**Publishing.** The sidecar is always replaced atomically: write the complete bytes to `<path>.tmp` (create-always, no sharing except read), flush, close, then rename over `<path>` with replace-existing semantics. On any failure delete `<path>.tmp` and leave `<path>` untouched.

## 3. Per-thread state

| State | Shape | Meaning |
|-|-|-|
| `WriteCtx` | stack of `{extended: bool, overflow: bool, inherit: bool}` | current item/stat **write** context |
| `ReadCtx` | stack of `{extended: bool, failed: bool, inherit: bool}` | current item/stat **read** context |
| `ReadFailed` | bool | the item currently being read failed an extended check |
| `ReadExtended` | bool | the item currently being read uses extended fields |
| `CurrentItem` | `Unit*` | the item currently being written or read |
| `StatCapture` | pointer to two 32,768-bit sets (item ids, player ids) or null | stat ids encoded during the current character save |
| `PageLoadGuard` | record or null | the page-6 item load guard (§5.4) |
| `BatchFailed` | bool | a step of the current save batch failed |
| `PendingCapture` | record | the environment capture waiting for its D2S file write (§7) |

**Push/pop rule.** "Push a context `{…}`" saves the current pointer, installs the new one, and on every exit path restores the saved pointer. When the pushed context has `inherit = true` and a saved (outer) context exists, the outer context's `overflow`/`failed` is OR-ed with the inner one's on exit. "Mark write overflow" sets the current `WriteCtx.overflow` when a context exists. "Mark read failure" sets `ReadFailed` and the current `ReadCtx.failed` when a context exists.

**Default modes.** On write, `WriteExtended()` = current `WriteCtx.extended`, or **true** when no context exists. On read, `ReadCtxExtended()` = current `ReadCtx.extended`, or **false** when no context exists.

## 4. Save files, shared stash and save batches

### 4.1 `ProcessSaveFile` (1215)

`int ProcessSaveFile(Game* game, Client* client, const uint8_t* data, uint32_t size, Unit** outPlayer, void* a6, uint32_t a7, uint32_t a8, int32_t version)`

1. If `size < game.const.save.headerBytes` (signed), `data == null` or `outPlayer == null`: go to *reject-format*.
2. If `game.field.d2sHeader.magic` of `data` is not `game.const.save.magic`, or `!VersionAccepted(version from game.field.d2sHeader.version)`, or `size > SizeLimit(header version)`, or header version `!= version`: go to *reject-format*.
3. If `client != null` and its save input holds pages (`game.field.saveInput.pageCount > 0`): if the page array is null go to *reject-stash*; run `ValidStashPages(client)` (below); on failure go to *reject-stash*.
4. Push `ReadCtx {extended: version == ExtendedVersion, failed: false, inherit: true}`. Call original with `version` mapped to retail. Pop.
5. If the original returned `0` and the context is `failed`: if `*outPlayer != null`, remove it from its room (`game.fn.unit.GetRoom`, `game.fn.room.RemoveUnit(room, game.field.unit.type, game.field.unit.id)`), free it (`game.fn.unit.Free(game, unit)`), set `*outPlayer = null`; reset the client's save input (`game.fn.saveInput.Reset(client, 0)`); log `ERROR` `Character save rejected: an extended item record is damaged or unsupported.`; return `game.const.loadResult.badFile`.
6. Otherwise return the original's result.

*reject-format*: `*outPlayer = null` (when non-null), log `ERROR` `Character save rejected: its save format is unsupported or disabled for this mod.`, return `game.const.loadResult.badFile`. *reject-stash*: same with `Shared stash rejected: a page is damaged or its save format is unsupported or disabled for this mod.`

**`ValidStashPages(client)`**: for every page index `i ≥ 1` where `game.field.saveInputPage.size` is non-zero: require size `≥ game.const.save.magicBytes` and `game.field.saveInputPage.data` non-null; when the page starts with `game.const.save.magic`, also require size `≥ game.const.d2i.pageHeaderBytes`, `VersionAccepted(game.field.d2iPage.version)`, `game.field.d2iPage.size == n`, and `game.field.d2iPage.kind ≤ game.const.d2i.kindMax`.

### 4.2 `AppendSaveInputBytes` (1343)

`uint64_t AppendSaveInputBytes(uint32_t clientId, const void* bytes, int64_t count, bool startNewPage)`

Receives a chunk of a joining client's uploaded save files.

1. Return 0 if `count < 0`, or `bytes == null` with `count != 0`.
2. `input = game.fn.saveInput.ForClient(clientId)`; return 0 if null.
3. Target page: if the input has no pages (`game.field.saveInput.pageCount == 0`), return 0 unless `startNewPage`, and the target is page index 0 (new). If it has pages and `game.field.saveInput.pages` is null return 0; when `startNewPage` the target is a new page at index `pageCount`; otherwise it is the last page (index `pageCount − 1`) with its existing bytes (`game.field.saveInputPage.data`, `game.field.saveInputPage.size`).
4. `total` = existing size of the target page + `count` (unsigned overflow, or existing bytes with a null data pointer: return 0).
5. If `total < game.const.save.retailMaxBytes + 1`: call original and return its result.
6. Otherwise peek the leading bytes (at least `game.const.save.headerBytes`) of (existing ‖ new) data:
   - target index 0: call original only if `total ≤ 1,048,576`, `ExtendedEnabled`, the leading magic (`game.field.d2sHeader.magic`) equals `game.const.save.magic` and the leading version (`game.field.d2sHeader.version`) equals `ExtendedVersion`; else return 0.
   - target index ≥ 1: call original only if the leading magic is **not** `game.const.save.magic`; else return 0.

### 4.3 `ReadSavePreviewBytes` (1219)

`uint32_t ReadSavePreviewBytes(void* a1, const uint8_t* data, void* a3, int64_t readOffset)`

`n = original(a1, data, a3, readOffset)`. If `n ≥ game.const.save.headerBytes` and `readOffset == 0`: result is `0` unless the magic (`game.field.d2sHeader.magic`) of `data` equals `game.const.save.magic`, `VersionAccepted` of its version (`game.field.d2sHeader.version`) and `n ≤ SizeLimit(that version)`; in that case the result is `n` and, when a `ReadCtx` exists, its `extended = (version == ExtendedVersion)`. Otherwise return `n` unchanged.

### 4.4 `WritePlayerSaveIntro` (1213)

`int WritePlayerSaveIntro(void* a1, Unit* player, void* a3, uint8_t** cursor)`

The fourth argument `cursor` points at the output cursor whose value is the start of the save buffer. Read the buffer start first, then call original. If original returns `0`, write `game.field.d2sHeader.version` = `ExtendedVersion` when `WriteExtended()`, else `RetailVersion`. Return the original's result.

### 4.5 `ReadSharedStashStreams` (1214)

`int ReadSharedStashStreams(void* a1, Client* client)`

Return `game.const.loadResult.stashFailed` when `client == null`, when pages exist with a null page array, or when `ValidStashPages(client)` fails. Otherwise push `ReadCtx {extended: false, failed: false, inherit: true}`, call original, pop; return `game.const.loadResult.stashFailed` if the context is `failed`, else the original's result.

### 4.6 `WriteAdvancedStashProxySaveToBuffer` (1216), `WriteExpansionPlayerDataSaveToBuffer` (1217)

`int Write…(void* a1, void* owner, void* pageHeader)`

1. `ext = ExtendedEnabled`. Push `WriteCtx {extended: ext, overflow: false, inherit: true}`.
2. `r = original(a1, owner)`.
3. If `r < 1` or the context overflowed: log `ERROR` `Shared stash save failed: section=%s character="%.*s" format=%s native-result=%d encoding-error=%s. The save batch was cancelled. Check item and stat data for this mod.` with section `advanced stash` (1216) or `expansion player data` (1217), `CharName(game.field.saveOwner.name)`, format `extended`/`retail` from `ext`, `r`, and `yes`/`no` for overflow; set `BatchFailed`; result `0`.
4. Else write `game.field.d2iPage.version` of `pageHeader` = `ExtendedVersion` if `ext` else `RetailVersion`; result `r`.
5. Pop and return the result.

### 4.7 `WriteStashItemList` (1220)

`int WriteStashItemList(BitBuffer* buf, Unit* owner, int32_t version)` — `r = original(buf, owner, version)`; if `r < 0`: mark write overflow and return 0; else return `r`.

### 4.8 `FinishSaveBatch` (1221)

`void FinishSaveBatch(void)` — if `BatchFailed`: call `game.fn.saveBatch.Abort()` and log `ERROR` `Save batch cancelled. Existing files were not replaced. See the earlier character or shared stash save error for the failed step.`; else call `game.fn.saveBatch.Commit()`. `BatchFailed` is cleared only by §7.1.

## 5. Item serialization

### 5.1 `SerializeItem` (1218)

`int SerializeItem(Unit* item, BitBuffer* buf, void* a3, int inherit)`

1. `mode = (inherit != 0 and a WriteCtx exists) ? outer.extended : true`.
2. Push `WriteCtx {extended: mode, overflow: false, inherit: inherit != 0}`; set `CurrentItem = item` (restore the previous value on exit).
3. `r = original(item, buf, a3, inherit)`. If `r < 1`, mark write overflow.
4. Pop. Return `0` if the context overflowed, else `r`.

### 5.2 `DecodeItem` (1211)

`uint32_t DecodeItem(Unit* owner, const uint8_t* data, int64_t size, int fromSave, uint32_t* outA, uint32_t version, int* outError)`

1. `legacy = (version < game.const.save.legacyItemHeaderBelowVersion)`. `hdr = (legacy and fromSave) ? game.const.itemfmt.legacyHeaderBytes : 0`.
2. Fail (step 6) unless `size ≥ 0`, `data != null`, and `size` is sufficient to read `game.field.itemRecord.flags` at offset `hdr`.
3. `flags` = `game.field.itemRecord.flags` from the record at `data + hdr`. `ext = (flags bit 19 set)`.
   - `ext` and not `legacy`: require the record has at least one byte following the flags field and that byte is `5`; else fail.
   - `ext` and `legacy`: fail.
4. Save `ReadExtended`, `ReadFailed`, `CurrentItem`. Set `ReadExtended = ext`, `ReadFailed = false`, `CurrentItem = owner`. `r = original(owner, data, size, fromSave, outA, version, outError)`.
5. If not `ext`: if `ReadFailed`, `r = 0` and `*outError = 1` (when non-null). If `ext`: if `r < 1`, or `outError != null && *outError != 0`, mark read failure, `r = 0`, set `*outError = 1` (when non-null); else if `ReadFailed`, `r = 0` (and `*outError = 1` when non-null). Restore the saved values; return `r`.
6. **Fail**: set `ReadFailed = true`; set `*outError = 1` and `*outA = 0` (each when non-null); when `fromSave` and a `ReadCtx` exists set its `failed`; return 0.

### 5.3 `ReadItemHeader` (1212)

`int ReadItemHeader(Unit* owner, const uint8_t* data, int64_t size, int fromSave, void* a5, uint32_t version)` — same steps 1–3 and 6 as §5.2 (without the output pointers; failure returns 0). On success: save and set `ReadExtended`/`ReadFailed`, `r = original(owner, data, size, fromSave, a5, version)`; if `ext` and `r == 0` set the `ReadCtx.failed`; else if `ReadFailed` set `r = 0`; restore both and return `r`.

### 5.4 `ReadItemsByVersion` (1043)

`int ReadItemsByVersion(Game* game, Unit* player, void* a3, int32_t version, uint32_t a5, uint32_t a6, uint32_t* outCount)`

1. If `!VersionAccepted(version)`: set `*outCount = 0` (when non-null) and return 1.
2. Push `ReadCtx {extended: version == ExtendedVersion, failed: false, inherit: true}`; if an outer context exists and `version == RetailVersion`, the new context takes the outer's `extended`.
3. Open a `PageLoadGuard` for `(game, player)`: it snapshots the custom player page provider of the Inventory service when that provider is Active and Configured (its identity, width `w` and height `h`), takes a provider use for the guard's lifetime, and starts with `placedCount = 0`, `placedAny = false`, `poisoned = false`.
4. `r = original(game, player, a3, version, a5, a6, outCount)` with `version` mapped to retail. If the context is `failed`, `r = 1`.
5. Close the guard: if the guard took a provider use and the provider changed since the snapshot, log `ERROR` `Custom player inventory provider stopped while page-6 items were loading.` (once per guard) and poison it. If `r == 0`: if poisoned, log `ERROR` `Character item-list load failed because its custom player inventory could not be restored safely.` and `r = game.const.loadResult.itemsFailed`; else if `placedAny`, call `game.fn.inventory.RefreshPlayer(game, player, 0)`.
6. Release the provider use, pop the context, return `r`. Return 0 is success.

### 5.5 `PlaceDecodedSaveItem` (1044)

`int PlaceDecodedSaveItem(Game* game, Unit* player, Unit** item, Unit** parentSlot)`

`d = PlaceCustomPageItem(game, player, item, parentSlot)`: `0` → return original; `1` → return 0; `2` → return `game.const.loadResult.itemsFailed`.

`PlaceCustomPageItem` returns `0` (not a custom-page item) unless **all** hold: `*item` is a `game.const.unitType.item` unit with item data; `player` is null or is a `game.const.unitType.player` without state `game.const.state.advancedStash` (`game.fn.unit.HasState(player, game.const.state.advancedStash) == 0`); `parentSlot` is null or `*parentSlot == null`; the item's `game.field.item.ownerUnitId` is 0 and its stored page (`game.field.itemData.page`) is `game.const.inventory.customPage`.

Otherwise (custom-page item), every rejection below logs its `ERROR` message only while the guard is not yet poisoned, then poisons the guard and returns `2`:

| Check, in order | Message |
|-|-|
| a `PageLoadGuard` exists | `Custom page-6 item reached the save placement adapter outside a guarded player item-list load.` (logged even when no guard exists; returns 2) |
| the guard's game and player equal `game`/`player` | same text |
| `placedCount` did not overflow; increment it | `Custom player inventory load rejected an overflowing page-6 item count.` |
| a provider was snapshotted | `Character contains a custom page-6 item, but no custom player inventory provider is configured.` |
| the provider is unchanged | `Custom player inventory provider changed while page-6 items were loading.` |
| `1 ≤ w ≤ 16` and `1 ≤ h ≤ 16` | `Custom player inventory load rejected geometry that cannot be persisted in a D2S item location.` |
| `placedCount ≤ w × h` | `Custom player inventory load rejected more page-6 items than the configured grid can contain.` |
| `game` and `player` non-null | `Custom player inventory load rejected an invalid game or player owner.` |
| `parentSlot != null` | `Custom player inventory load reached a top-level page-6 item without the native parent-item slot.` |
| player is not a corpse (`game.field.unit.flags.corpse` clear) | `Custom player inventory load rejected a page-6 item owned by a corpse.` |
| session role (`game.var.session.role`, masked with `~game.const.session.listenBit`) is `game.const.session.localRole` or `game.const.session.hostRole` | `Custom player inventory page-6 loading requires a local or TCP/IP host session.` |
| `game.field.unit.dataVersion` of player in `game.const.unit.dataVersionMin..game.const.unit.dataVersionMax` | `Custom player inventory load rejected an unsupported character version.` |
| `inventory = game.fn.inventory.Get(player)` is valid and owned by player | `Custom player inventory load could not validate the player's native Inventory.` |
| item has no owner inventory yet (`game.field.itemData.ownerInventory` is null) | `Custom player inventory load rejected an already-owned page-6 item.` |
| item has no inventory links and `game.field.inventory.itemCount` of the inventory is consistent with its item list | `Custom player inventory load rejected inconsistent item or inventory linkage before page-6 placement.` |
| item location (`game.fn.item.GetLocation`) is page `game.const.inventory.customPage`, body location 0, `x < w`, `y < h`, and the item's footprint (`game.fn.item.GetSize`) fits inside `w × h` from `(x, y)` | `Custom player inventory load rejected invalid dimensions or an out-of-bounds saved page-6 rectangle.` |
| the page-6 grid snapshot of the inventory is consistent (no overlapping footprints, list and grid agree) | `Custom player inventory load rejected an inconsistent page-6 grid before placement.` |
| `game.field.inventory.itemCount` is not at `game.const.inventory.maxItemCount` | `Custom player inventory load rejected an overflowing native Inventory item count.` |

Placement: clear the item's pending state (`game.fn.item.SetOwnerFlags(item, 0)`), then `game.fn.inventory.PlaceAt(inventory, item, x, y, gridRecord = game.const.inventory.gridSentinel, page = game.const.inventory.customPage)`.

- Placement returns 1: verify the postcondition (the item is linked exactly once at the tail of the inventory list, `game.field.inventory.itemCount` grew by one, the grid snapshot contains it exactly over its footprint, the item is Stored at page `game.const.inventory.customPage` body location 0, it is not flagged `game.field.itemData.flags.unplaceable`, and `game.fn.inventory.FindPlacement(inventory, x, y, game.const.inventory.gridSentinel, game.const.inventory.customPage)` returns this item at `(x, y)`). On success set `placedAny` and return 1. On failure log `Custom player inventory page-6 placement failed a postcondition.`, poison, roll back (remove the item, `game.fn.inventory.RemoveItem`, and verify the inventory and grid equal their pre-placement snapshot); return 2 when the rollback is proven, else log `CRITICAL: Custom page-6 placement could not prove rollback; deferring cleanup to the outer character-load failure.` and return 1.
- Placement returns anything else: log `Custom player inventory could not place the saved page-6 item.`, poison; if the inventory and grid still equal their snapshot return 2; else attempt the rollback above and return 2 when proven, else log `CRITICAL: Custom page-6 placement failed after mutation and could not be rolled back; deferring cleanup to the outer character-load failure.` and return 1.

### 5.6 `WriteItemFormatFlags` (1222)

`int WriteItemFormatFlags(BitBuffer* buf, uint32_t flags, uint32_t bits)` — `ext = WriteExtended()`. `r = game.fn.bits.Write(buf, (flags & ~0x00080000) | (ext ? 0x00080000 : 0), bits)`. If `ext`, then `game.fn.bits.Write(buf, 5, 8)`. Return `r`.

### 5.7 `ReadItemFormatFlags` (1207)

`uint32_t ReadItemFormatFlags(BitBuffer* buf, uint32_t bits)` — `v = original(buf, bits)`. If bit 19 of `v` is set: `m = game.fn.bits.Read(buf, 8)`; if `m != 5` or the buffer failed, mark read failure. Return `v & ~0x00080000`.

### 5.8 `ReadItemFormatIdentity` (1209)

`uint32_t ReadItemFormatIdentity(BitBuffer* buf, uint32_t bits)` — when `ReadExtended`, `bits = 16`. `v = game.fn.bits.Read(buf, bits)`. Sentinel `s = game.const.itemfmt.identityNone`. When `ReadExtended`: `s = 0xFFFF`, and if the buffer failed, or `v != 0xFFFF` and `v > 0x7FFF`, mark read failure. Return `0xFFFFFFFF` when `v == s`, else `v`.

### 5.9 Magic affixes: `WriteItemFormatMagicAffix` (1235), `ReadItemFormatMagicAffix` (1237)

`int WriteItemFormatMagicAffix(BitBuffer* buf, uint32_t value, uint32_t bits)`

- `bits == 1` (presence flag): if `value < 2` return `game.fn.bits.Write(buf, value, 1)`; else fail the buffer, mark write overflow, return 0.
- Otherwise `ext = WriteExtended()`. If `ext`, `value > 0x8000`, `CurrentItem` is a `game.const.unitType.item` unit with item data and its `game.field.itemData.flags.runeword` is set: write `0` in 16 bits. Else the limit is `0x8000` (and `bits = 16`) when `ext`, `game.const.itemfmt.affixMax` (call-site `bits`) otherwise; `value` over the limit fails the buffer, marks write overflow and returns 0; else return `game.fn.bits.Write(buf, value, bits)`.

`uint32_t ReadItemFormatMagicAffix(BitBuffer* buf, uint32_t bits)` — when `ReadExtended`, `bits = 16`. `v = game.fn.bits.Read(buf, bits)`. Return `v` when `v ≤ 0x8000` and the buffer is clean. When `ReadExtended`, `v > 0x8000`, the buffer is clean and `CurrentItem` is a runeword item, return 0. Otherwise fail the buffer, mark read failure, return 0.

### 5.10 Rare names: `WriteItemFormatRareName` (1236), `ReadItemFormatRareName` (1238)

`int WriteItemFormatRareName(BitBuffer* buf, uint32_t value, uint32_t bits)` — when `WriteExtended()`, `bits = 17`, limit `0x10000`; else limit `game.const.itemfmt.rareNameMax` with the call-site `bits`. Over the limit: fail the buffer, mark write overflow, return 0. Else return `game.fn.bits.Write(buf, value, bits)`.

`uint32_t ReadItemFormatRareName(BitBuffer* buf, uint32_t bits)` — when `ReadExtended`, `bits = 17`. `v = game.fn.bits.Read(buf, bits)`. If `v > 0x10000` or the buffer failed: fail the buffer, mark read failure, return 0. Else return `v`.

## 6. Stat lists and the Chronicle block

ItemStatCost columns used (per stat row, from `game.fn.tables.Get(game.field.unit.dataBank)`): `game.field.itemStatCost.saveBits`, `.saveAdd`, `.saveParamBits`, `.valShift`, `.csvBits`, `.csvParam`, `.csvSigned`. Row count: `game.field.tables.itemStatCostCount`. A unit's stat entries (`game.field.unit.statList` → `game.field.statList.entries`/`.count`) are sorted pairs with fields `game.field.statEntry.id`, `.param` and `.value`. An entry's id must be `≤ game.const.statEntry.idMax` and its param `≤ game.const.statEntry.paramMax`.

### 6.1 Player and pet stat sections: `WritePlayerStats` (1227), `WritePetFormatStats` (1230)

**Encoder `EncodeUnitStats(unit, buf, ext, pet)`** (returns ok):

1. Require `unit`, `buf` and the tables. `idBits = ext ? 16 : game.const.itemfmt.statIdBits`.
2. For each entry: fail if the entry's id or param exceeds the field range, `id > 0x7FFF` or `id ≥ rowCount`. Skip it when `game.field.itemStatCost.csvBits == 0`. Fail when (`!ext` and `id ≥ game.const.itemfmt.statEnd`) or `game.field.itemStatCost.csvBits > 32` or `game.field.itemStatCost.csvParam > 32`.
   - Parameter width: `ext` → 32 when `game.field.itemStatCost.csvParam != 0`, else 0 and `param` must be 0. `!ext` → `game.field.itemStatCost.csvParam`; if 0, `param` must be 0; else `param` truncated to `game.field.itemStatCost.csvParam` bits and sign-extended to the field range must equal `param`.
   - Value: when `!pet` and `game.field.itemStatCost.csvBits < 32`, clamp the signed value to `[−2^(csvBits−1), 2^(csvBits−1)−1]` if `game.field.itemStatCost.csvSigned`, else `[0, 2^csvBits − 1]`. Value width: 32 when `pet`, else `game.field.itemStatCost.csvBits`.
   - Write `id` (`idBits`), `param` (parameter width, if non-zero), `value` (value width). Any buffer failure fails.
3. Write the terminator (`ext ? 0xFFFF : game.const.itemfmt.statEnd`) in `idBits`. On any failure, fail the buffer and return false.

`int WritePlayerStats(void* a1, Unit* player, uint8_t** cursor, uint8_t* end)` — requires `cursor`, `*cursor`, `end` non-null, `*cursor ≤ end`, and at least 2 bytes. Write the `game.const.stats.sectionMagic` bytes at `*cursor`, init a bit buffer over the remaining bytes, `ok = EncodeUnitStats(player, buf, WriteExtended(), pet: false)`. On success advance `*cursor` past the magic bytes plus `BytesUsed(buf)` and return 0. Otherwise mark write overflow and return 1.

`void WritePetFormatStats(Unit* pet, BitBuffer* buf)` — `ok = EncodeUnitStats(pet, buf, WriteExtended(), pet: true)`. On failure fail the buffer (when non-null) and mark write overflow.

### 6.2 `ReadPlayerStats` (1228), `ReadPetStats` (1231)

`int Read…(void* a1, Unit* unit, uint8_t** cursor, uint8_t* end)`

1. Span = `[*cursor, end)` when `cursor` non-null, `*cursor` non-null, `end` non-null, `*cursor ≤ end` and the span has `≥ game.const.stats.sectionMagicBytes` bytes; otherwise an empty span.
2. `ok = DecodeUnitStats(unit, span, ReadCtxExtended(), pet: 1231, &consumed)`.
3. Success: `*cursor += consumed`; return 0. Failure: mark read failure; return `game.const.loadResult.statsFailed`.

**Decoder `DecodeUnitStats`**: require `unit` with a stat list, span `≥ game.const.stats.sectionMagicBytes` bytes starting with the `game.const.stats.sectionMagic` bytes, and the tables. Read the entries after the magic twice:
- **Validate pass**: loop until the terminator id: fail when `id > 0x7FFF`, `id ≥ rowCount`, `game.field.itemStatCost.csvBits ∉ 1..32` or `game.field.itemStatCost.csvParam > 32`; read the parameter (`ext ? 32 : game.field.itemStatCost.csvParam` bits, only when `game.field.itemStatCost.csvParam != 0`) and the value (`pet ? 32 : game.field.itemStatCost.csvBits` bits); fail on any buffer error. `consumed = game.const.stats.sectionMagicBytes + BytesUsed`.
- **Apply pass** over exactly those bytes: parameter: `!ext` → sign-extend from `game.field.itemStatCost.csvParam` bits, then truncate to the param field range; `ext` → the 32-bit value as read. Value: when the value width is below 32 and `game.field.itemStatCost.csvSigned`, sign-extend. For each entry call `game.fn.stats.SetBaseStat(unit, id, value, param)` (layer = `param`). Return true at the terminator.

### 6.3 `WriteItemFormatStatList` (1224)

`void WriteItemFormatStatList(Unit* item, BitBuffer* buf, StatList* list)` — if `item == null` or `EncodeItemStats(item's dataBank, list, buf, WriteExtended())` fails: fail the buffer (when non-null) and mark write overflow.

**`EncodeItemStats(bank, list, buf, ext)`** (returns ok; null `list` or `buf` returns false):

- Grouped stats (game data): heads and group sizes from `game.const.stat.groupedHeads`; follower ids from `game.const.stat.groupedFollowers`. A follower value already emitted with its head is remembered.
- For each entry in order: fail if the entry's id or param exceeds the field range, `id ≥ rowCount` or `id > game.const.statEntry.idMax`. Skip when `game.field.itemStatCost.saveBits == 0`. Fail when `game.field.itemStatCost.valShift > 31`.
- Non-grouped stats: fail when `param != 0` and `game.field.itemStatCost.saveParamBits == 0`. Grouped heads: fail when `param != 0`.
- `v = value >> game.field.itemStatCost.valShift` (arithmetic). Skip when `v == 0`. Skip a follower whose remembered value equals `v`.
- Fail when `!ext` and `id ≥ game.const.itemfmt.statEnd`. Write `id` (16 bits if `ext`, else `game.const.itemfmt.statIdBits`).
- Stat `game.const.stat.chronicle`: nothing more is written for it.
- Non-grouped with `game.field.itemStatCost.saveParamBits != 0`: fail when `game.field.itemStatCost.saveParamBits > 32`; width = 32 if `ext` else `game.field.itemStatCost.saveParamBits`; fail when width < 32 and `param ≥ 2^width`; write `param`.
- Value: fail when `game.field.itemStatCost.saveBits > 32`; `u = v + game.field.itemStatCost.saveAdd` (unsigned 32-bit); when `game.field.itemStatCost.saveBits < 32` clamp `u` to `2^saveBits − 1`; write `u` in `game.field.itemStatCost.saveBits`.
- Grouped head with size `k > 1`: for each follower `head+1 … head+k−1` (fail if `≥ rowCount`): its value is the raw value of the first entry with that id when that entry's `param == 0`, else 0; remember it; fail when its `game.field.itemStatCost.saveBits > 32`; write `value + game.field.itemStatCost.saveAdd` clamped as above in its `game.field.itemStatCost.saveBits`.
- No terminator is written here (see §6.4). Any buffer failure fails.

### 6.4 `WriteItemFormatStatEnd` (1225)

`void WriteItemFormatStatEnd(BitBuffer* buf)` — when `WriteExtended()`, write `0xFFFF` in 16 bits; else write `game.const.itemfmt.statEnd` in `game.const.itemfmt.statIdBits`.

### 6.5 `WriteItemSaveStatId` (1059), `WritePlayerSaveStatId` (1060)

`void WriteItemSaveStatId(BitBuffer* writer, uint32_t statId, uint32_t bitCount)` — if `statId < 32,768` and a `StatCapture` exists, set bit `statId` in its item set. Then call `game.fn.bits.Write(writer, statId, bitCount)`.

`void WritePlayerSaveStatId(BitBuffer* writer, uint32_t statId, uint32_t bitCount)` — if `statId < 32,768` and a `StatCapture` exists, set bit `statId` in its player set. Then call `game.fn.bits.Write(writer, statId, bitCount)`.

### 6.6 `ReadSaveBlock` (1105) — Chronicle discoveries

`ChronicleList* ReadSaveBlock(ChronicleList* out, const uint8_t** cursor, const uint8_t* end)`

Return null if `out == null`. Clear `out` (empty, `valid = false`). Return `out` unchanged if `cursor == null`, `*cursor == null`, `end < *cursor`, or fewer than `game.const.chronicle.headerBytes` bytes remain. Read the game's Chronicle header (`game.field.chronicleHeader.magic == game.const.chronicle.magic`, `.version == game.const.chronicle.version`, counts `game.field.chronicleHeader.uniqueCount`, `.setCount`, `.runewordCount`); return `out` if the bytes do not hold all `uniqueCount + setCount + runewordCount` records of `game.const.chronicle.recordBytes` each.

Validate every record (`id`, `tag`, `value`): unique ids must be `≤ 0xFFFF` and `< game.field.tables.uniqueItemsCount`; set ids `≤ 0xFFFF` and `< game.field.tables.setItemsCount`; runeword ids `≤ 0xFFFF`, `game.fn.chronicle.IsRunewordValid(id)` true, and `tag ∈ {0, game.const.chronicle.zeroTag}`. Any failure returns `out` still cleared. Unique and set records require the tables to be loaded when present.

When the total is non-zero, allocate it through `game.fn.memory.DefaultAllocator()` and its allocate method (null allocator, null method or null result: return `out` cleared); fill `game.field.chronicleList.entries` in file order with `{id, category: 0 unique / 1 set / 2 runeword, tag, value}` (runeword `zeroTag` becomes 0), set count and capacity to the total. Advance `*cursor` past the block, set `valid = true`, return `out`.

### 6.7 `WriteSaveBlock` (1104) — Chronicle discoveries

`int WriteSaveBlock(const ChronicleSets* sets, uint8_t** cursor, uint8_t* end)`

Return 0 if `sets`, `cursor`, `*cursor` or `end` is null, `end < *cursor`, or fewer than `game.const.chronicle.headerBytes` bytes remain. `capacity = (remaining − headerBytes) / recordBytes`.

Write the three sets (`game.field.chronicleSets.unique`, `.set`, `.runeword`; each a hash set of entries `{category, id, tag, value}` — the iteration order within each set is unspecified; the reader accepts any order within each section) in that order, each limited to `0xFFFF` records and to the remaining capacity:
- unique/set: write entries whose category matches and whose id is `≤ 0xFFFF` and below the table's row count; tag `0` is written as `game.const.chronicle.zeroTag`. Entries that do not qualify are skipped and set *skipped*. If the tables are unavailable, a non-empty set is written as zero records with *skipped* set.
- runeword: write entries with category 2, id `< 0x10000`, `game.fn.chronicle.IsRunewordValid(id)` and tag `0`, with tag written as 0.
- Reaching a limit stops writing and sets *truncated*.

Write the header fields (`game.field.chronicleHeader.magic`, `game.const.chronicle.version`, three counts; all other header fields zero), set `*cursor` past the last record, log `WARN` `Chronicle save reached the existing-format capacity; excess discoveries were not written.` when *truncated*, and `WARN` `Chronicle save skipped an invalid discovery entry.` when *skipped*. Return 1.

## 7. Character saves, environment capture and the sidecar

Paths: the active save folder is the game's save folder (`game.fn.save.GetFolder`); it must be the base folder `Saved Games\Diablo II Resurrected[ (CN)]` or exactly one `mods\<mod>` child of it.

### 7.1 `WritePlayerSaveWithEnvironmentCapture` (1058)

`int WritePlayerSaveWithEnvironmentCapture(Game* game, Unit* player, uint8_t* buffer, int32_t* outSize, int32_t capacity, uint32_t a6)`

1. Clear `BatchFailed`. Install a zeroed `StatCapture` (restore the previous on exit). Push `WriteCtx {extended: ExtendedEnabled, overflow: false, inherit: true}`.
2. `cap = min(capacity, SizeLimit(ExtendedEnabled ? ExtendedVersion : RetailVersion))`. `r = original(game, player, buffer, outSize, cap, a6)`.
3. **Failure** (`outSize == null`, `r != 0`, overflow, or `*outSize < 1`): log `ERROR` `Character save failed before the disk write: character="%.*s" mod="%.*s" format=%s native-result=%d encoding-error=%s output-bytes=%s capacity=%d. The save was cancelled. Check earlier save errors and the mod's item and stat data.` (character from `game.field.player.name`; `output-bytes` is `*outSize` in decimal when `r == 0` and `outSize` non-null, else `<unavailable>`; `encoding-error` `yes`/`no`); set `BatchFailed`; `*outSize = 0` when non-null; pop and return `r` when non-zero, else 1.
4. **Success**, `n = *outSize`. Pop the context (the capture keeps the collected id sets).
   - **Level saturation.** When `game.fn.unit.GetStat(player, game.const.stat.characterLevel) > game.const.d2s.levelMax` and the buffer is a complete D2S (`n ≥ game.const.d2s.minBytes`, magic, version `ExtendedVersion` or `RetailVersion`, `game.field.d2sHeader.fileSize == n`) with a valid checksum: set `game.field.d2sHeader.level = game.const.d2s.levelMax` and recompute `game.field.d2sHeader.checksum` (`game.fn.save.Checksum`). If the check cannot be done, log `WARN` `Unable to saturate the character save's front-end level value.`
   - **Capture.** Build `PendingCapture` = `{characterName (game.field.d2sHeader.name), size n, checksum, SHA-256 of the n bytes, gameVersion, gameBuild, the environment snapshot (mod block, plugin list), the stat-encoding list for every id set in either capture set (ItemStatCost name, save widths), observation summary}` from the environment owner (§10). If the buffer is not a complete D2S header, log `WARN` and keep no capture.
   - **Remote client.** When this process hosts a TCP/IP game and `player` belongs to a remote client, send the capture to that client with the environment owner's save-metadata channel. On failure log `WARN` `Remote TCP/IP character save metadata was not sent: client=%u character="%.*s" checksum=0x%08X size=%u gameVersion=%u reason="%s"; the client will preserve its existing sidecar.` with reason one of `invalid remote client`, `environment peer state is missing`, `environment peer was not accepted`, `host manifest is missing from peer state`, `save record preparation failed unexpectedly`, `save record encoding rejected the captured values`, `transport delivery failed`, `save record delivery failed unexpectedly`, `unknown failure`.
   - **Backups.** When backups are enabled, ask the backup owner (§10) to stage a checkpoint for this character before its first save of the session.
   - **Log** at `INFO`: `Character save environment: name="%.*s" size=%d checksum=0x%08X`, `  mod: name="%.*s" data-build=%u`, one line per plugin `  plugin: id="%.*s" name="%.*s" abi=%u flags=0x%08X` (or `  plugins: none`), then `  player stat ids: <id>[, <id>]...` (or `  player stat ids: (none)`) and `  item stat ids: <id>[, <id>]...` (or `  item stat ids: (none)`). A failure to log logs `WARN` `Unable to log the captured character save environment.`; a capture exception logs `WARN` `Character sidecar metadata capture failed unexpectedly.`
5. Return `r` (0).

### 7.2 `WriteD2sFileWithEnvironment` (1061)

`int WriteD2sFileWithEnvironment(HANDLE* file, const uint8_t* data, uint32_t size, uint32_t* written)`

1. Take (and clear) the thread's `PendingCapture`. `r = original(file, data, size, written)`.
2. If `written == null`, `r != 0` or `*written != size`: log `ERROR` `Character save %s failed: Windows-error=%lu reason="%s" requested-bytes=%u written-bytes=%u character="%.*s" mod="%.*s" path="%s". Check free disk space and write access to the save folder.` with `%s = write`, the Windows message for `r` (or `The write reported fewer bytes than requested.` / `Windows did not report an error code.` when `r == 0`), the D2S name from `data` when readable, and the file's final path (or `<unavailable>`); return `r`. A logging failure logs `ERROR` `Character save write failed. The path and Windows error could not be logged.`
3. Stop (return `r`) unless `data` is a complete D2S of `size` bytes: magic, version `ExtendedVersion` or `RetailVersion`, `game.field.d2sHeader.fileSize == size`, a non-empty name, and the final path of `file` resolves.
4. Compute the SHA-256 of `data`. With a local capture: require that its name, size, checksum and SHA-256 equal the written file; else log `WARN` `Character sidecar capture did not match the completed D2S SHA-256; the existing sidecar will be preserved.` and stop. Without a local capture: use the remote metadata received for this character from the host (environment owner); if none, record a D2S-only rewrite for §7.3; if it does not match, log `WARN` `Remote TCP/IP character metadata did not match the completed D2S SHA-256; the existing sidecar will be preserved.` and stop; if it cannot be turned into a sidecar, log `WARN` `Remote TCP/IP character sidecar could not be reconstructed; the existing sidecar was preserved.` and stop.
5. Prepare the new sidecar bytes (`PrepareSidecar`, below) for `<path without .d2s>.d2rl`; on failure log `WARN` `Character sidecar history could not be prepared; the existing sidecar was preserved.`
6. Remember `{file handle, sidecar path, prepared bytes or "D2S-only rewrite"}` for the close (§7.3). If the handle cannot be associated, log `WARN` `Unable to associate a completed D2S write with its character sidecar.` Return `r`.

**`PrepareSidecar(path, capture)`**: read the existing sidecar (at most `44 + 2,097,152` bytes). Continue its history when it parses (§2.4), its revision is not `0xFFFFFFFFFFFFFFFF`, its container version is 2, and its `sealMode == 0` with `historyFlags` bit 2 set; otherwise start a new history. `now` = Unix seconds (at least 1).
- **Continue**: copy `recordId` and `createdAt`; `updatedAt = now`; `revision + 1`; `previousSidecarSha256` = SHA-256 of the old file bytes; keep the old `historyFlags`, set bit 1 when `now < old.updatedAt` or the capture reports a time anomaly or the new `firstObservedAt` (when the capture has observations) is earlier than the old `lastObservedAt`; `observationMask |= old`; `observationCount` = saturating sum; `firstObservedAt` = smaller non-zero of both; `lastObservedAt` = larger.
- **New**: `recordId` = 16 random bytes from the platform's cryptographic random source (if the source fails or returns all zero, the first 16 bytes of SHA-256 over the current system time, a performance-counter reading, the process id and the thread id; the fallback is deterministic for a given set of inputs); `createdAt = updatedAt = now`; `revision = 1`; `previousSidecarSha256` zero; `historyFlags` bit 0 set when a sidecar file existed, bit 1 set when the capture reports a time anomaly.
- In both cases set `historyFlags` bit 2, `sealMode = 0`, seal blocks zero, fill the D2S fields and environment section from the capture, then encode the container (§2.4). A body over 2,097,152 bytes fails.

### 7.3 `CloseD2sFileWithEnvironment` (1062)

`int CloseD2sFileWithEnvironment(HANDLE* file)`

1. Look up (and remove) the remembered entry for `file`. `r = original(file)`.
2. If `r != 0`: log the §7.2 message with `%s = close` (or `Character save close failed. The path and Windows error could not be logged.`); keep the existing sidecar; return `r`.
3. Prepared bytes: publish them (§2.4); log `INFO` `Character environment sidecar published after the D2S close completed.` or `WARN` `Character environment sidecar could not be published; the existing sidecar was preserved.`
4. D2S-only rewrite: when a parsable sidecar exists, update its D2S fields (checksum, size, SHA-256) and history (§7.2 continue rules), publish it and log `INFO` `Character environment sidecar identity updated after a D2S-only rewrite.`; on failure `WARN` `Character environment sidecar could not be updated after a D2S-only rewrite; the existing sidecar was preserved.`; with no usable sidecar log `INFO` `D2S write had no new character environment capture; the existing sidecar was preserved.`
5. Refresh the cached sidecar status for the character (§7.4); a failure logs `WARN` `Published character environment sidecar could not be cached.` Return `r`.

### 7.4 `ReadOfflineCharacterSummaryWithEnvironment` (1063)

`bool ReadOfflineCharacterSummaryWithEnvironment(void* entry, void* summary, void* a3, void* a4, void* a5)`

1. Push `ReadCtx {extended: false, failed: false, inherit: true}`; `ok = original(entry, summary, a3, a4, a5)`; pop; `ok = ok && !failed`. If not `ok` return false.
2. If `summary != null` and its level (`game.field.characterSummary.level`) is 0, set it to `game.const.d2s.levelMax`.
3. Resolve the entry's file name (`game.field.saveEntry.fileName`): a relative name is joined to the active save folder. If it does not end in `.d2s` (case-insensitive), return `ok`.
4. Read the D2S file and parse its summary identity (size, checksum, SHA-256). If that succeeds and the character is a **D2RLoader-environment candidate** (the D2S has a valid magic and an accepted version, and its save path is within the active save folder or a single `mods\<mod>` child of it), read `<name>.d2rl`: missing file (not found / path not found) → status `missing`; other attribute or access errors → `unreadable`; otherwise parse (§2.4): on parse error → `corrupt` with the error code; successful parse with D2S fields (size, checksum, SHA-256) matching the D2S file → `ok`; fields not matching → `mismatch`. Record the result (status, record when parsed, error code when applicable) in the character environment status cache (§10) keyed by the save path. Seal blocks are ignored; every record is *unverified*. Exceptions log `WARN` `Unable to inspect an offline character environment sidecar.`

**Status values** (exhaustive): `ok` (sidecar present and matches the D2S), `mismatch` (sidecar present but D2S fields differ), `missing` (no sidecar file), `unreadable` (sidecar file exists but cannot be read), `corrupt` (sidecar file read but failed to parse).

5. Return `ok`.

### 7.5 `DeleteCharacterSaveFile` (1360)

`int DeleteCharacterSaveFile(const char* path)`

`r = original(path)`. If `r == game.const.fileDelete.success`, `path` has at least 4 characters and ends in `.d2s` (case-insensitive): delete `<path without .d2s>.d2rl` with the same game file-delete routine (`game.fn.file.Delete`); when that returns a value other than `game.const.fileDelete.success`, `game.const.fileDelete.fileNotFound` or `game.const.fileDelete.pathNotFound`, log `WARN` `Could not delete character sidecar '%s' (Windows error %u).` (failure to build the path logs `WARN` `Could not prepare the character sidecar path for deletion.`). Return `r`.

## 8. Stash limits, directory name and frontend lookup

### 8.1 `GetSharedStashGoldLimit` (1125)

`int32_t GetSharedStashGoldLimit(void)` — `p = game.fn.stash.SharedPageCount()` (unsigned). Return `p × game.const.stash.goldPerSharedPage` when that is `≤ 2,147,483,647`, else `2,147,483,647`.

### 8.2 `IncrementAdvancedStashItemQuantity` (1000)

`Unit* IncrementAdvancedStashItemQuantity(Unit* owner, uint32_t key)`

1. Return null unless `game.fn.unit.HasState(owner, game.const.state.advancedStash) != 0`.
2. `item = game.fn.stash.FindAdvancedStashItem(owner, key)`. If null: report the assertion through `game.fn.debug.Assert`; if it requests a break, break into the debugger; return null.
3. `row = game.fn.tables.ItemTypeRecord(game.fn.item.GetTypeKey(item), game.fn.item.GetDataBank(item))`. Return null unless `row` and `game.field.itemTypeRecord.advancedStashStackable` are set.
4. `q = game.fn.item.GetAdvancedStashQuantityRecord(item)`. Return null if null or `game.field.advancedStashQuantity.value ≥ MaterialsLimit`.
5. Increment the quantity by 1 and return `item`.

`MaterialsLimit` = `[d2rcore.stash] set_materials_limit` (default 99, maximum 255).

### 8.3 `SetSavedGameDirectoryName` (1142)

`void SetSavedGameDirectoryName(const char* name)` — when the host's launch facts say the game is the China-region client, replace `name` with `Diablo II Resurrected (CN)`. Call original with the (possibly replaced) name.

### 8.4 `FindFrontendLaunchCachedSaveFile` (1141)

`void* FindFrontendLaunchCachedSaveFile(void* cache, const char* name)`

1. Return null if `cache` or `name` is null, the original binding is unbound, or `name` is empty.
2. `e = original(cache, name)`; return `e` when non-null.
3. Return null unless `name` ends in `.d2s` (case-insensitive) and the cache holds entries (`game.field.saveCache.entries`, `.count`).
4. Count the non-null entries whose file name (`game.field.saveCacheEntry.fileName`, empty when null) ends in `.d2s` (case-insensitive). Return that entry when exactly one matches, else null.

## 9. Binding registry entries (neutral names)

Functions: `game.fn.<Export>.original` for exports 1043, 1044, 1058, 1061, 1062, 1063, 1141, 1142, 1207, 1211, 1212, 1213, 1214, 1215, 1216, 1217, 1218, 1219, 1220, 1343, 1360; `game.fn.bits.{Init, Write, Read, BytesUsed}`; `game.fn.tables.{Get, ItemTypeRecord}`; `game.fn.stats.SetBaseStat`; `game.fn.unit.{GetStat, HasState, GetRoom, Free}`; `game.fn.room.RemoveUnit`; `game.fn.item.{GetLocation, GetSize, SetOwnerFlags, GetTypeKey, GetDataBank, GetAdvancedStashQuantityRecord}`; `game.fn.inventory.{Get, PlaceAt, FindPlacement, RemoveItem, RefreshPlayer}`; `game.fn.saveInput.{ForClient, Reset}`; `game.fn.saveBatch.{Commit, Abort}`; `game.fn.save.{GetFolder, Checksum}`; `game.fn.file.Delete`; `game.fn.memory.DefaultAllocator`; `game.fn.chronicle.IsRunewordValid`; `game.fn.stash.{SharedPageCount, FindAdvancedStashItem}`; `game.fn.debug.Assert`.

Globals: `game.var.session.role`.

Fields: `game.field.bitBuffer.error`; `game.field.d2sHeader.{magic, version, fileSize, checksum, level, name}`; `game.field.d2iPage.{version, size, kind}`; `game.field.saveInput.{pages, pageCount}`; `game.field.saveInputPage.{data, size}`; `game.field.saveOwner.name`; `game.field.player.name`; `game.field.unit.{type, data, dataBank, statList, flags.corpse, dataVersion, id}`; `game.field.item.ownerUnitId`; `game.field.itemData.{page, flags.runeword, flags.unplaceable, ownerInventory}`; `game.field.itemRecord.flags`; `game.field.inventory.{items, firstItem, lastItem, itemCount, grids}`; `game.field.statEntry.{id, param, value}`; `game.field.statList.{entries, count}`; `game.field.tables.{itemStatCostCount, uniqueItemsCount, setItemsCount}`; `game.field.itemStatCost.{saveBits, saveAdd, saveParamBits, valShift, csvBits, csvParam, csvSigned, name}`; `game.field.itemTypeRecord.advancedStashStackable`; `game.field.advancedStashQuantity.value`; `game.field.chronicleHeader.{magic, version, uniqueCount, setCount, runewordCount}`; `game.field.chronicleList.{entries, count, capacity, valid}`; `game.field.chronicleSets.{unique, set, runeword}`; `game.field.characterSummary.level`; `game.field.saveEntry.fileName`; `game.field.saveCache.{entries, count}`; `game.field.saveCacheEntry.fileName`.

Constants: `game.const.save.{magic, magicBytes, headerBytes, currentVersion, oldestVersion, retailMaxBytes, legacyItemHeaderBelowVersion}`; `game.const.d2s.{minBytes, levelMax}`; `game.const.d2i.{pageHeaderBytes, kindMax}`; `game.const.itemfmt.{legacyHeaderBytes, affixBits, affixMax, rareNameBits, rareNameMax, identityNone, statIdBits, statEnd}`; `game.const.stats.{sectionMagic, sectionMagicBytes}`; `game.const.statEntry.{idMax, paramMax}`; `game.const.stat.{characterLevel, chronicle, groupedHeads, groupedFollowers}`; `game.const.state.advancedStash`; `game.const.inventory.{customPage, gridSentinel, maxItemCount}`; `game.const.session.{localRole, hostRole, listenBit}`; `game.const.unitType.{item, player}`; `game.const.unit.{dataVersionMin, dataVersionMax}`; `game.const.fileDelete.{success, fileNotFound, pathNotFound}`; `game.const.chronicle.{magic, version, headerBytes, recordBytes, zeroTag}`; `game.const.loadResult.{badFile, stashFailed, statsFailed, itemsFailed}`; `game.const.stash.goldPerSharedPage`.

A missing binding makes the export call original (when it has one) and otherwise return its documented failure value.

## 10. Cross-group dependencies

| Dependency | Owner | Used by |
|-|-|-|
| Environment snapshot, observation summary, save-metadata channel to and from TCP/IP peers, environment-manifest validation | network and environment group | §2.4, §7.1, §7.2 |
| Character environment status cache and badges | frontend and character launch group | §7.3, §7.4 |
| Backup checkpoint staging (`[d2rloader.backups]`) | settings and backups owner | §7.1 |
| Inventory service custom player page provider (identity, Active/Configured, width, height, provider use) | Inventory service | §5.4, §5.5 |
| Settings `[d2rcore.save_format]`, `[d2rcore.stash]` | settings owner | §2.1, §8.2 |

## 11. Synthetic behaviour test vectors

All vectors use the fakegame harness with stand-in bindings; harness constants are symbolic and the expected results follow from them. No game data is used. `B` is a fake bit buffer that records `(value, bits)` writes and serves reads from a queue.

| Id | Setup | Call | Expected |
|-|-|-|-|
| V-1000-1 | owner has state `game.const.state.advancedStash`; `FindAdvancedStashItem` returns item; `advancedStashStackable` set; quantity value 50; `MaterialsLimit = 99` | `IncrementAdvancedStashItemQuantity(owner, 7)` | quantity incremented to 51; returns item |
| V-1000-2 | owner does not have state `game.const.state.advancedStash` | `IncrementAdvancedStashItemQuantity(owner, 7)` | returns null; nothing else called |
| V-1044-1 | item page is not `game.const.inventory.customPage`; item has data | `PlaceDecodedSaveItem(game, player, &item, &slot)` | original called; returns original's result |
| V-1044-2 | item is `game.const.unitType.item`, page `game.const.inventory.customPage`, valid guard with snapshot `w=4 h=3`, location `(1,2)`, footprint `(1,1)`, inventory valid, `itemCount < maxItemCount`; `PlaceAt` returns 1; postconditions hold | `PlaceDecodedSaveItem(game, player, &item, &slot)` | `placedAny` set; returns 0 (success via PlaceCustomPageItem returning 1) |
| V-1058-1 | `ExtendedEnabled`; original returns 0; `*outSize = 500`; buffer is a valid extended D2S; stat level `< game.const.d2s.levelMax`; capture builds successfully | `WritePlayerSaveWithEnvironmentCapture(game, player, buf, &sz, 1048576, 0)` | `BatchFailed` false; `PendingCapture` populated; INFO lines logged; returns 0 |
| V-1058-2 | `ExtendedEnabled`; original returns 0; overflow set in WriteCtx | `WritePlayerSaveWithEnvironmentCapture(game, player, buf, &sz, 1048576, 0)` | `BatchFailed` true; `*outSize = 0`; ERROR logged; returns 1 |
| V-1059-1 | StatCapture installed | `WriteItemSaveStatId(W, 300, 16)` | item set bit 300 set; player set untouched; `game.fn.bits.Write(W, 300, 16)` called |
| V-1060-1 | StatCapture installed | `WritePlayerSaveStatId(W, 150, 16)` | player set bit 150 set; item set untouched; `game.fn.bits.Write(W, 150, 16)` called |
| V-1061-1 | PendingCapture present; original returns 0; `*written == size`; data is a complete D2S with matching capture; path resolves | `WriteD2sFileWithEnvironment(&h, data, 1024, &w)` | SHA-256 computed; sidecar prepared; entry remembered for close; returns 0 |
| V-1061-2 | original returns 5 (failure) | `WriteD2sFileWithEnvironment(&h, data, 1024, &w)` | ERROR logged with Windows error; no sidecar prepared; returns 5 |
| V-1062-1 | remembered entry with prepared sidecar bytes; original returns 0 | `CloseD2sFileWithEnvironment(&h)` | sidecar published (atomic write); INFO logged; status cache refreshed; returns 0 |
| V-1062-2 | remembered entry; original returns 3 (failure) | `CloseD2sFileWithEnvironment(&h)` | ERROR logged; existing sidecar kept; returns 3 |
| V-1063-1 | original returns true; summary level non-zero; D2S file valid; sidecar matches D2S | `ReadOfflineCharacterSummaryWithEnvironment(e, s, a3, a4, a5)` | returns true; status cache entry `ok` |
| V-1063-2 | original returns true; D2S valid; no sidecar file | same | returns true; status cache entry `missing` |
| V-1125-1 | `SharedPageCount = 3`, `goldPerSharedPage = 2,500,000` | `GetSharedStashGoldLimit()` | `7,500,000` |
| V-1125-2 | `SharedPageCount = 1000` | same | `2,147,483,647` |
| V-1212-1 | data with flags bit 19 set, valid marker byte `5`, not legacy, `size` sufficient | `ReadItemHeader(owner, data, size, 0, a5, currentVersion)` | `ReadExtended = true`; original called; returns original's result |
| V-1213-1 | original returns 0; `WriteExtended()` true; cursor at buffer start | `WritePlayerSaveIntro(a1, player, a3, &cursor)` | `game.field.d2sHeader.version` written as `ExtendedVersion`; returns 0 |
| V-1214-1 | client non-null; `ValidStashPages` passes; original returns 0; context not failed | `ReadSharedStashStreams(a1, client)` | returns 0 |
| V-1216-1 | `ExtendedEnabled`; original returns 1; no overflow | `WriteAdvancedStashProxySaveToBuffer(a1, owner, pageHdr)` | page version set to `ExtendedVersion`; returns 1 |
| V-1217-1 | `ExtendedEnabled`; original returns 0 (failure) | `WriteExpansionPlayerDataSaveToBuffer(a1, owner, pageHdr)` | `BatchFailed` set; ERROR logged with section `expansion player data`; returns 0 |
| V-1218-1 | outer WriteCtx `{extended: true}`; `inherit = 1`; original returns 1; no overflow | `SerializeItem(item, buf, a3, 1)` | inner context extended; `CurrentItem = item`; returns 1 |
| V-1219-1 | original returns 12; `readOffset == 0`; data has valid magic and accepted version; `12 ≤ SizeLimit(version)` | `ReadSavePreviewBytes(a1, data, a3, 0)` | returns 12; ReadCtx.extended set when version is `ExtendedVersion` |
| V-1220-1 | original returns -1 | `WriteStashItemList(buf, owner, version)` | write overflow marked; returns 0 |
| V-1222-1 | no WriteCtx | `WriteItemFormatFlags(B, 16, 32)` | writes `(16 + 2^19, 32)` then `(5, 8)` |
| V-1222-2 | WriteCtx `{extended:false}` | `WriteItemFormatFlags(B, 16 + 2^19, 32)` | writes `(16, 32)` only |
| V-1224-1 | item with dataBank; list has one entry `{id 0, param 0, value 10}`; `saveBits = 8`, `saveAdd = 0`, `valShift = 0`; extended | `WriteItemFormatStatList(item, B, list)` | writes `(0, 16)` then `(10, 8)`; no terminator; no overflow |
| V-1225-1 | `WriteExtended()` true | `WriteItemFormatStatEnd(B)` | writes `(0xFFFF, 16)` |
| V-1225-2 | `WriteExtended()` false; `statEnd = 511`, `statIdBits = 9` | `WriteItemFormatStatEnd(B)` | writes `(511, 9)` |
| V-1207-1 | original returns `1 + 2^19`; read queue `[5]` | `ReadItemFormatFlags(B, 32)` | returns `1`; `ReadFailed` false |
| V-1207-2 | original returns `1 + 2^19`; read queue `[4]` | `ReadItemFormatFlags(B, 32)` | returns `1`; `ReadFailed` true; ReadCtx.failed true |
| V-1209-1 | `ReadExtended`; read `[0xFFFF]` | `ReadItemFormatIdentity(B, 12)` | returns `0xFFFFFFFF`; no failure |
| V-1209-2 | `ReadExtended`; read `[0x8000]` | same | returns `0x8000`; `ReadFailed` true |
| V-1211-1 | flags bit 19 set, marker byte `5`, not legacy, version = current, `fromSave = 0` | `DecodeItem(owner, data, size, 0, &outA, currentVersion, &err)` | original called with `ReadExtended = true` |
| V-1211-2 | flags bit 19 set, marker byte `4` | same | returns 0; `*outError = 1`; original not called |
| V-1227-1 | unit with entries `{id 0, param 0, value 5}`, `csvBits = 10`, `csvParam = 0`, `csvSigned = 0`; extended | `WritePlayerStats(a1, unit, &cur, end)` with 32 free bytes | `game.const.stats.sectionMagic` bytes; writes `(0,16) (5,10) (0xFFFF,16)`; `cur` advanced by `game.const.stats.sectionMagicBytes + BytesUsed`; returns 0 |
| V-1227-2 | as V-1227-1 but `value = 4000`, `csvSigned = 0` | same | value written clamped to `1023` (unsigned range `[0, 2^10 − 1]`) |
| V-1228-1 | span starting with `game.const.stats.sectionMagic` bytes + the V-1227-1 bit stream; ReadCtx extended | `ReadPlayerStats(a1, unit, &cur, end)` | `SetBaseStat(unit, 0, 5, 0)`; returns 0 |
| V-1228-2 | span of zero bytes (magic mismatch) | same | returns `statsFailed`; `ReadFailed` true |
| V-1230-1 | pet with entries `{id 0, param 0, value 70000}`, `csvBits = 10`, `csvParam = 0`; extended | `WritePetFormatStats(pet, B)` | value width is 32 (pet mode); writes `(0,16) (70000,32) (0xFFFF,16)` |
| V-1231-1 | span starting with `game.const.stats.sectionMagic` bytes + bit stream `(0,16) (70000,32) (0xFFFF,16)`; ReadCtx extended; pet mode | `ReadPetStats(a1, pet, &cur, end)` | `SetBaseStat(pet, 0, 70000, 0)`; returns 0 |
| V-1235-1 | WriteCtx `{extended:true}`; CurrentItem runeword | `WriteItemFormatMagicAffix(B, 0x9000, 11)` | writes `(0, 16)` |
| V-1235-2 | any | `WriteItemFormatMagicAffix(B, 2, 1)` | returns 0; `B.error = 1` |
| V-1236-1 | WriteCtx `{extended:true}` | `WriteItemFormatRareName(B, 0x10000, 8)` | writes `(0x10000, 17)` |
| V-1236-2 | WriteCtx `{extended:true}` | `WriteItemFormatRareName(B, 65537, 8)` | returns 0; `B.error = 1`; overflow set |
| V-1237-1 | `ReadExtended`; read `[0x7000]` | `ReadItemFormatMagicAffix(B, 11)` | returns `0x7000`; no failure |
| V-1238-1 | `ReadExtended`; read `[0x10000]` | `ReadItemFormatRareName(B, 8)` | returns `0x10000`; no failure |
| V-1238-2 | `ReadExtended`; read `[65537]` | `ReadItemFormatRareName(B, 8)` | returns 0; `B.error = 1`; `ReadFailed` true |
| V-1043-1 | `ExtendedEnabled = false` | `ReadItemsByVersion(game, player, a3, ExtendedVersion, a5, a6, &c)` | returns 1; `c = 0`; original not called |
| V-1105-1 | header with counts `(1,0,0)`, record `{id 3, tag 7, value 9}`, uniques count 10 | `ReadSaveBlock(&out, &cur, end)` | one entry `{3, 0, 7, 9}`; `valid`; cursor advanced |
| V-1105-2 | magic wrong | same | `out` empty, `valid = false`, cursor unchanged |
| V-1104-1 | unique set with `{id 3, tag 0, value 9}`; capacity 1 | `WriteSaveBlock(sets, &cur, end)` | header counts `(1,0,0)`; record tag `zeroTag`; returns 1 |
| V-1343-1 | input has no pages; `startNewPage = true`; 70,000 bytes starting with `game.const.save.magic` + `ExtendedVersion`; `ExtendedEnabled`; `retailMaxBytes = 65,536` | `AppendSaveInputBytes(cid, bytes, 70000, true)` | original called (total exceeds retailMaxBytes but ≤ 1,048,576 and extended header matches) |
| V-1343-2 | same with `ExtendedEnabled = false` | same | returns 0; original not called |
| V-1215-1 | data with version `ExtendedVersion`, `ExtendedEnabled = false` | `ProcessSaveFile(game, client, data, size, &p, a6, a7, a8, ExtendedVersion)` | returns `badFile`; `*outPlayer = null`; logs the "save format is unsupported" text |
| V-1360-1 | original returns `game.const.fileDelete.success` | `DeleteCharacterSaveFile("C:\\s\\A.D2S")` | `game.fn.file.Delete("C:\\s\\A.d2rl")` called; returns `game.const.fileDelete.success` |
| V-1141-1 | original returns null; cache entries `X.d2s`, `Y.txt` | `FindFrontendLaunchCachedSaveFile(c, "Z.d2s")` | returns the `X.d2s` entry |
| V-1141-2 | cache entries `X.d2s`, `W.D2S` | same | null |
| V-1142-1 | China-region launch fact set | `SetSavedGameDirectoryName("Diablo II Resurrected")` | original called with `Diablo II Resurrected (CN)` |
| V-1221-1 | `BatchFailed = true` | `FinishSaveBatch()` | `Abort` called; ERROR logged; `Commit` not called |
| V-SC-1 | encode a sidecar: schema 0, `d2sChecksum = 1`, `d2sSize = 1024`, `d2sSha256` = SHA-256 of 1024 bytes of `0xAA`, zero plugins, zero stats, strings `"1.0"` and `"1"` | encode then parse | round trip equal; `historyFlags` bit 2 set; `sealMode = 0`; seal blocks zero; `d2sSize = 1024`; `d2sSha256` non-zero; header bytes `44 32 52 4C 02 00 2C 00` |
| V-SC-2 | V-SC-1 bytes with one body byte flipped | parse | error 9 (bodyDigest mismatch) |
| V-SC-3 | V-SC-1 bytes with `reserved0 = 1` (digest recomputed) | parse | error 11 (rejected field) |
| V-SC-4 | existing sidecar with `sealMode = 1` | `PrepareSidecar` | new history: new `recordId`, `revision = 1`, `historyFlags` bits 0 and 2 set |
| V-SC-5 | existing unsealed sidecar, revision 4, `updatedAt` in the past | `PrepareSidecar` | same `recordId`; `revision = 5`; `previousSidecarSha256` = SHA-256 of old bytes |
