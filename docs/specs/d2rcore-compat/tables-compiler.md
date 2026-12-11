# D2RCore-compat Group 06b: Excel compiler data formats

Companion to Group 06 (Excel and data tables). This spec defines the D2RLoader-owned file formats and TCS operations whose contract is marked "06b" in Group 06 §2.7, plus the manifest that accompanies a compiled set.

## 0. Conventions

Group 06 §0 conventions apply throughout. In particular: every game-side dependency is a neutral binding — `game.fn.<name>`, `game.var.<name>`, `game.field.<object>.<name>`, `game.const.<name>` — with no layout, offset, size or scalar width implied.

Additional conventions for this spec:

- **Byte order.** All multi-byte integers in binary formats are little-endian unsigned unless stated otherwise.
- **Hashes.** SHA-256 always produces 32 bytes. When a protocol stores a truncated hash, the spec says so. "Hash of X" means `SHA-256(X)` over the raw bytes of X.
- **Strings in binary.** Fixed-width string fields are NUL-padded to their declared width. Variable-length strings are preceded by their byte length.
- **JSON.** JSON files use UTF-8 without BOM. Integer JSON values whose magnitude exceeds 2^53 are written as unsigned decimal strings.
- **Paths.** File paths inside containers and plans use forward slashes and are relative to the game root (e.g. `data/global/excel/sounds.bin`). Path comparison is case-insensitive on Windows.

## 1. Compile plan (`compile-plan.json`)

The compile plan is a JSON object written to `d2rloader/data/compiler/compile-plan.json` under the active mod's directory tree. It records every table and code page the TCS compiled or loaded during the most recent `InitializeDataTables` run.

### 1.1 Top-level schema

| Key | Type | Required | Description |
|-----|------|----------|-------------|
| `format` | integer | yes | Plan format version. Currently `1`. A reader that sees a value above its supported maximum must reject the file. |
| `gameVersion` | string | yes | The game version identifier active during compilation (e.g. `"3.4.0"`). |
| `outputs` | array | yes | Ordered list of output entries, one per compiled table or code page. At least one entry. |

No other top-level keys are defined in format 1; a reader ignores unknown keys.

### 1.2 Output entry — common fields

Every element of `outputs` is a JSON object with:

| Key | Type | Required | Description |
|-----|------|----------|-------------|
| `kind` | string | yes | `"table"` or `"code-page"`. |
| `name` | string | yes | The table or code-page name, as the game's TXT loader knows it (case-preserved, e.g. `"sounds"`, `"skillscode"`). |
| `sources` | array of string | yes | Paths to the TXT source file(s). Tables have exactly one source. Code pages may have one or more sources (the tables whose formulas contribute to this code page). |
| `output` | string | yes | Path to the compiled BIN output file (D2RLBIN container for tables, raw code page for code pages). |
| `gameVersion` | integer | yes | The data-set selector the table was compiled under (e.g. `2` = base, `3` = expansion). |

### 1.3 Output entry — table-specific fields

Present only when `kind` is `"table"`:

| Key | Type | Required | Description |
|-----|------|----------|-------------|
| `tableVersion` | integer | yes | Descriptor-set version applied to this table (e.g. `2`, `3`). |
| `views` | array | yes | One or more view descriptors. Each view represents a compatible game-side table layout. |

A **view descriptor** is:

| Key | Type | Description |
|-----|------|-------------|
| `descriptorHash` | unsigned integer | A 64-bit hash of the game's field descriptor list for this view. Encoded as a JSON number (unsigned decimal). Two descriptor lists with the same hash are treated as layout-compatible. |
| `bindings` | array of integer | An array of non-negative integers, one per field in the descriptor list. Each value is a binding index used by the TCS to map compiled row data to the game's in-memory layout. The value `0` means the field is not bound (zero-filled at load time). |

Code-page entries have no `views` or `tableVersion`.

### 1.4 Validation rules

1. `format` must equal `1`.
2. `gameVersion` must be a non-empty string.
3. `outputs` must be a non-empty array of objects.
4. Every entry must have `kind`, `name`, `sources`, `output`, and `gameVersion`.
5. `kind` must be `"table"` or `"code-page"`.
6. `sources` must be a non-empty array of non-empty strings.
7. Table entries must have `tableVersion` (a positive integer) and `views` (a non-empty array).
8. Each view must have `descriptorHash` (non-negative integer) and `bindings` (non-empty array of non-negative integers).
9. Code-page entries must not have `views` or `tableVersion`.

### 1.5 Error handling

- A parse error (malformed JSON, wrong type, missing required key, failed validation): log the reason and treat the plan as absent. The TCS rebuilds every table from TXT on the next full load.
- An unknown `kind` value: skip the entry with a warning; do not reject the entire plan.
- Duplicate `name` within the same `gameVersion`: the later entry wins.

## 2. D2RLBIN container format

The D2RLBIN container wraps compiled table rows or a compiled code page with enough metadata for the TCS to validate compatibility and provenance without re-parsing the game's field descriptors.

### 2.1 Header — fixed region

All D2RLBIN files begin with a fixed-size header. Two header sizes exist, selected by the entry kind.

| Offset | Width | Field | Description |
|--------|-------|-------|-------------|
| 0 | 8 | `magic` | ASCII `D2RLBIN\0` (8 bytes: `0x44 0x32 0x52 0x4C 0x42 0x49 0x4E 0x00`). |
| 8 | 2 | `formatVersion` | Container format version. Currently `1`. |
| 10 | 2 | `headerSize` | Total header size in bytes before payload data begins. Tables use `game.const.d2rlbin_table_header_size`; code pages use `game.const.d2rlbin_codepage_header_size`. |
| 12 | 1 | `kind` | `1` = table, `2` = code page. |
| 13 | 1 | `flags` | Reserved; currently `1`. |
| 14 | 1 | `gameVersion` | Data-set selector (matches the compile-plan entry's `gameVersion`). |
| 15 | 1 | `tableVersion` | Descriptor-set version for tables; `0` for code pages. |
| 16 | 4 | `compilerRevision` | The compiler's revision number at the time of writing. |
| 20 | 4 | `runtimeRevision` | The runtime's revision number at the time of writing. |
| 24 | 4 | `reserved1` | Reserved; currently `1`. |
| 28 | 4 | `reserved2` | Reserved; currently `1`. |

### 2.2 Header — table extension (kind 1)

After the fixed region, table containers have:

| Offset | Width | Field | Description |
|--------|-------|-------|-------------|
| 32 | 4 | `viewCount` | Number of view descriptors. Must be at least 1. |
| 36 | 4 | `padding1` | Reserved; zero. |
| 40 | 4 | `rowCount` | Number of compiled rows. |
| 44 | 4 | `rowSize` | Size of each row in bytes (the game's row size for this table). This is `game.const.<table>_row_size`, a binding — the container does not define the row layout. |
| 48 | 4 | `viewDescCount` | Number of view descriptors written after the name. Must equal `viewCount`. |
| 52 | 4 | `nameOffset` | Byte offset from file start to the table name. Equals `headerSize`. |
| 56 | 4 | `nameLength` | Byte length of the table name (no NUL terminator counted). |
| 60 | 4 | `viewDescOffset` | Byte offset from file start to the first view descriptor. Equals `nameOffset + nameLength`. |
| 64 | 4 | `viewDescTotalSize` | Total byte size of all view descriptors. |
| 68 | 4 | `padding2` | Reserved; zero. |
| 72 | 8 | `buildHash` | An 8-byte build identifier common to all containers produced in the same compile session. |
| 80 | 32 | `sourceHash` | SHA-256 hash of the compiled row data (the payload bytes, not the entire file). |
| 112 | 4 | `codePageLength` | Byte length of the associated code page, or `0` when the table has no code page. |
| 116 | 4 | `codePageNameLength` | Byte length of the code-page name, or `0`. |
| 120 | 24 | `codePageName` | The code-page name, NUL-padded to 24 bytes. Empty when `codePageNameLength` is `0`. |

The total table header size is 144 bytes.

### 2.3 Header — code-page extension (kind 2)

After the fixed region, code-page containers have:

| Offset | Width | Field | Description |
|--------|-------|-------|-------------|
| 32 | 4 | `viewCount` | Number of table views this code page serves. Informational; a code page has no view descriptors of its own. |
| 36 | 4 | `padding1` | Reserved; zero. |
| 40 | 4 | `dataOffset` | Byte offset to the code-page data. Equals `headerSize`. |
| 44 | 4 | `dataLength` | Byte length of the code-page data. Equals `fileSize - headerSize`. |
| 48 | 4 | `nameLength` | Byte length of the code-page name. |
| 52 | 4 | `padding2` | Reserved; zero. |
| 56 | 8 | `buildHash` | Same 8-byte build identifier as the companion table containers. |
| 64 | 32 | `codeHash` | SHA-256 hash of the code-page data bytes. |
| 96 | 16 | `codeName` | The code-page name, NUL-padded to 16 bytes. |

The total code-page header size is 112 bytes.

### 2.4 Payload — table

After the header, a table container holds in order:

1. **Table name** — `nameLength` bytes of the table name (ASCII, no NUL terminator).
2. **View descriptors** — `viewCount` descriptors, each containing:
   - `descriptorHash` (8 bytes): the same 64-bit hash as the compile-plan view.
   - Field-binding data whose size depends on the number of fields in the game's descriptor list. Each binding is a small integer identifying how the field maps to the compiled row data. The total byte size of all view descriptors is `viewDescTotalSize`.
3. **Compiled rows** — `rowCount * rowSize` bytes of raw row data. The byte layout of each row is entirely defined by the game's field descriptor (accessed through `game.fn.*` and `game.field.*` bindings); the container carries the bytes but defines no field layout.
4. **Code page** (optional) — when `codePageLength > 0`, the compiled formula code page bytes follow the row data.

### 2.5 Payload — code page

After the header, a code-page container holds `dataLength` bytes of compiled formula code. The byte layout of the code page is defined by the game's formula compiler; the container carries the bytes verbatim.

### 2.6 Validation

A D2RLBIN container is accepted when all of the following hold:

1. File size is at least `headerSize` bytes.
2. `magic` equals `D2RLBIN\0`.
3. `formatVersion` is supported (currently only `1`).
4. `kind` is `1` or `2`.
5. `headerSize` matches the expected size for the `kind`.
6. For tables: `viewCount >= 1`, `rowCount` and `rowSize` are consistent (their product fits in a 64-bit size), `nameOffset + nameLength <= viewDescOffset`, `viewDescOffset + viewDescTotalSize <= file size`, row data region fits in the file, `sourceHash` matches the hash of the row data bytes.
7. For code pages: `dataLength >= 1`, `dataOffset + dataLength == file size`, and `codeHash` matches the hash of the code-page data bytes.
8. `compilerRevision` and `runtimeRevision` are within the range the loading TCS supports (a container written by a newer compiler is rejected).

Rejection reasons (from Group 06 §2.6): `package contains a legacy game BIN instead of a D2RLoader BIN container`, `BIN has no compatible layout for this loader; recompile the complete set`.

A legacy game BIN (one that lacks the `D2RLBIN\0` magic) is not a D2RLBIN container and is handled separately by the source-selection logic (§5.1).

## 3. Compiler manifest (`manifest.json`)

The manifest is a JSON file at the root of a compiler output set (e.g. `d2rloader/data/compiler/<version>/manifest.json`). It records the build context and an inventory of every file in the set.

### 3.1 Schema

| Key | Type | Required | Description |
|-----|------|----------|-------------|
| `format` | integer | yes | Manifest format version. Currently `4`. |
| `gameVersion` | string | yes | Game version string (e.g. `"3.4.0"`). |
| `gameBuild` | string | yes | Game build number (a decimal string, e.g. a retail build identifier). |
| `d2rloaderVersion` | string | yes | D2RLoader version that produced this set. |
| `compilerRevision` | integer | yes | Compiler revision number. |
| `runtimeRevision` | integer | yes | Runtime revision number. |
| `descriptorSetRevision` | integer | yes | Descriptor-set revision. |
| `linkFormatRevision` | integer | yes | Link-format revision. |
| `createdAt` | string | yes | ISO 8601 UTC timestamp of creation. |
| `files` | array | yes | Inventory of all files in the set. |

Each element of `files` is:

| Key | Type | Description |
|-----|------|-------------|
| `path` | string | Relative file path within the compiler output tree. |
| `size` | integer | File size in bytes. |
| `sha256` | string | Lowercase hex-encoded SHA-256 hash of the file. |

### 3.2 Validation

1. `format` must be a supported version (currently `4`; unknown future values are rejected).
2. All required keys must be present and correctly typed.
3. `files` must be a non-empty array.
4. Each file entry must have `path`, `size`, and `sha256`.
5. No two file entries may share the same `path` (case-insensitive).
6. On load, the TCS may verify any file's SHA-256 against its `sha256` entry. A mismatch invalidates the entire manifest.

### 3.3 Error handling

A malformed or missing manifest causes the TCS to treat the compiler output set as absent, triggering a full recompile.

## 4. Native table cache (`.d2rlnat`)

The native table cache is a per-table file written by the TCS to accelerate repeated loads. It stores pre-validated compiled row data for a single table under a name derived from the table's output path with the `.d2rlnat` extension replacing `.bin`.

### 4.1 Purpose

After a successful TXT-to-BIN compilation, the TCS may write a `.d2rlnat` file containing the compiled rows in a form that can be loaded directly into game memory without re-parsing the BIN container or re-validating the field descriptors. On the next load, if the cache file is present and valid, the TCS reads rows from it instead of from the BIN container.

### 4.2 Invalidation keys

A native cache file is valid only when all of the following match between the cache and the current environment:

1. **Compiler revision** — the revision that produced the cache equals the running TCS compiler revision.
2. **Runtime revision** — the runtime revision in the cache equals the running TCS runtime revision.
3. **Source hash** — the SHA-256 hash of the source TXT file(s) stored in the cache matches the current source file(s).
4. **Descriptor hash** — the descriptor hash stored in the cache matches the game's current field descriptor hash for this table.
5. **Game version** — the data-set selector matches.
6. **Row size** — the cached row size equals the game's current row size for this table.

A mismatch on any key causes the cache to be treated as absent. The TCS then loads from the BIN container or recompiles from TXT, and may write an updated cache.

### 4.3 Read/write semantics

- **Write**: after a successful compile-and-capture cycle in `CaptureCompiledTable`, the TCS writes the native cache for that table if compile output was requested. The write is atomic: the data goes to a temporary file (`.d2rltmp.<unique>`) and is renamed into place on success.
- **Read**: during `LoadTable`, following the §5.11 source-selection order (after checking forced TXT and D2RLBIN, before falling back to mod TXT or base-game), the TCS checks for a valid native cache. If found and valid, the rows are loaded directly.
- **Fallback**: if the cache file is missing, unreadable, corrupt (e.g. truncated or failed hash check), or invalid (key mismatch), the TCS silently falls back to the remaining §5.11 tiers (mod TXT / base-game). No error is raised for a missing or invalid cache.
- **Deletion**: the TCS does not explicitly delete stale cache files. They remain on disk until overwritten by a new compile or removed by external cleanup.

### 4.4 Temporary files

The TCS uses temporary files with the prefix `.d2rltmp.` for atomic writes. These files are created in the same directory as their target and renamed on success. If a temporary file is left behind (e.g. after a crash), the TCS ignores it on the next load.

## 5. TCS operations (06b level)

This section defines the internal behaviour of every TCS operation marked "06b" in Group 06 §2.7. Each operation is described by its inputs, outputs, side effects, error behaviour, and log output. Game-side calls use their bindings.

### 5.1 `BaseSnapshotRequested()`

Returns `true` when the TCS configuration or the active mod requests a base-table snapshot pass. The decision is based on:

- Whether the active mod's compiler settings request a base snapshot.
- Whether the TCS has not yet produced a base snapshot for the current game version and mod combination.

A base snapshot compiles all tables from the unmodified base-game TXT sources and stores them in the base BIN cache (under `d2rloader/data/compiler/<version>/data/global/excel/base/`). It is used to detect mod changes against a known baseline.

### 5.2 `BeginBank()`

Initializes a new table bank for the current compile pass:

1. Allocate a fresh per-thread bank state.
2. Clear all per-table compile records.
3. Record the current compile-pass kind (base or mod).

### 5.3 `ApplyBankFixups()`

After the game's `InitializeDataTables.original` has loaded every table in the bank, the TCS applies post-load fixups:

1. For each table whose compile record indicates a D2RLBIN container was used: validate that the loaded row count and row size match the container's metadata. Log a warning on mismatch.
2. Apply any pending view publications (§5.14).

### 5.4 `ValidateBank()`

Runs integrity checks on the completed bank:

1. For each table with a compile record: verify that the loaded data is consistent with the compile plan entry (row count, source hash when available).
2. Log validation results under category `EXCEL`.

### 5.5 `WriteDataVersionBuild()`

Writes the file `data/global/dataversionbuild.txt` containing a single line with the game version and build identifier. This file is read by the game to determine whether data files are current.

Format: a text file containing one line: the game version string followed by a space and the build string (e.g. `<gameVersion> <gameBuild>`).

Writes only under the active mod's directory tree or `<game>/d2rloader/`.

### 5.6 `EndBaseSession()`

Ends a base-table snapshot pass:

1. Finalize all base-table BIN containers.
2. Write the base compile plan.
3. Record that the base snapshot is complete for this game version.

### 5.7 `CommitBank()`

Commits the mod-pass table bank:

1. Finalize all mod-table BIN containers.
2. Record the compile results for the publish step (§5.9).

### 5.8 `FinishLoad()`

Called once after all passes are complete:

1. Release any per-pass state not needed after loading.
2. Merge base and mod compile records into a single plan.

### 5.9 `PublishCompilePlan()`

Writes the compile-plan JSON file (§1) to `d2rloader/data/compiler/compile-plan.json`:

1. Serialize the merged compile records as a format-1 compile plan.
2. Write atomically via a temporary file.

Errors: a write failure logs a warning but does not abort the game.

### 5.10 `WriteCompileStats()`

Writes compilation statistics to the log under category `EXCEL`:

- Total tables compiled, loaded from BIN, loaded from cache.
- Wall-clock time for the compile pass.
- Tables that failed and their reasons.

### 5.11 `LoadTable(dataSet, tableName, a3, a4, fields, rowSize, a7)`

The core of the table-compiler service. Source selection (Group 06 §2.6) proceeds in this order:

1. **TXT forced**: if `-txt` is active, compile from the current TXT files.
2. **D2RLBIN container**: look for a current D2RLBIN container for this table in the mod package. Validate its `formatVersion`, `compilerRevision`, `runtimeRevision`, `descriptorHash`, `gameVersion`, `tableVersion`, `rowSize` and `sourceHash`. If valid, load the rows from the container.
3. **Native cache**: check for a valid `.d2rlnat` cache file (§4). If valid, load the rows.
4. **Mod TXT**: if the mod includes the TXT source, compile from it.
5. **Base-game table**: fall back to the base-game compiled table.

After source selection, call `game.fn.LoadExcelTable.original(dataSet, tableName, a3, a4, fields, rowSize, a7)` with the selected source or the original arguments.

The table's compile record is updated with the source kind, row count, and status.

### 5.12 `PrepareMonPet`, `PrepareCharStats`, `PrepareLevels`

Pre-compile hooks called by `CompileExcelFile` (Group 06 §2.3) for specific tables:

- **`PrepareMonPet`**: records the MonPet table's field descriptors and row size for the canonical-row capture in `LoadMonPetTable` (Group 06 §3.1).
- **`PrepareCharStats`**: performs any CharStats-specific pre-compile validation.
- **`PrepareLevels`**: performs any Levels-specific pre-compile setup.

Inputs: `(dataSet, source, fields, a7)` from the calling `CompileExcelFile`.

### 5.13 `CheckLevels(source)`

Validates the Levels TXT source before compilation. Returns either success (empty string / null) or a reason string describing the failure.

Checks performed:
1. Source and its data are non-null.
2. The source has at least one data row.
3. Row count is within the range `1..65536` (matching the post-compile validation in Group 06 §3.2).

A failure reason is passed to `ExcelDialogFatal(txt, path, reason)` by the caller.

### 5.14 `CaptureCompiledTable(dataSet, tableName, fields, rowSize, rows)`

Called by `CompileExcelFile` after the game's original compiler fills the table:

1. Record the table's compile result: source kind, row count, row size, and the SHA-256 of the field descriptor list (`descriptorHash`), the SHA-256 of the source TXT (`sourceHash`), and whether a D2RLBIN container was written.
2. If compile output was requested: serialize the compiled rows into a D2RLBIN container (§2) and write it to the mod's `data/global/excel/` directory. Also write the native cache (§4).
3. If the table has a compiled code page: record its name, length and hash in the compile record.

Returns a status record with fields `{ok, sourceKind, reason, descriptorHash, sourceHash, container, codeName}` used by `CompileExcelFile` for logging.

Errors: a write failure sets `ok = false` with the appropriate reason.

### 5.15 `FindPendingPage(dataSet, tableName)`

Finds the per-thread pending code-page record for the named table. This record is left by a loaded D2RLBIN container whose table has an associated code page (§2.2 `codePageLength > 0`).

Returns the pending record (source kind, code-page bytes, length, hash) or none if no container loaded a code page for this table in the current compile pass.

### 5.16 `ResolveSharedPage(dataSet, tableName, page, pending)`

Resolves a code page for a table that shares compiled formulas with other tables:

1. If another table in the same bank has already compiled and published a code page with the same name: compare the pending record's hash against the published hash.
   - Match: return `1` with the shared page's bytes.
   - Mismatch: return `2` (conflict).
2. If no shared page exists and no pending record: return `0` (caller should use the original compiler).
3. If a pending record exists from a BIN container: validate it against any previously compiled pages in the bank. On conflict, return `2`. Otherwise, return `1` with the pending bytes.

### 5.17 `RebuildStringStore()`

Called by `LoadNamespacedStringTableSet` (Group 06 §6.2 step 3) after the game's main string set is loaded:

1. Import the D2RLoader's own strings from `data/local/lng/strings/d2rloader.json` into the store under namespace `d2rloader`.
2. Import any mod-provided string JSON files into the store under the mod's namespace.
3. Rebuild the merged string lookup table.

Returns a non-zero value on success, `0` on failure (which the caller returns to the game).

Sources, in order: loader (`d2rloader`), plugins (namespace = plugin id), the active mod. The mod is `D2RCORE_ACTIVE_MOD` under `<game dir>/mods/<mod>/`; its namespace is the top-level `namespace` of `d2rloader/metadata.json` (absent: none; present but empty, invalid, containing `%`, longer than 256 or `d2r`/`d2rloader`: error). Its files are the archive's `data/local/lng/strings/**.json`, not under `metadata/` (case-insensitive; `\` is read as `/`, and a path with an empty, `.` or `..` segment is not a string file): a folder archive is listed from disk, a packed one from its `(listfile)` (none: error `Resource discovery requires an MPQ packed with a listfile: <archive>`); each file is read through `game.fn.file_open/file_size/file_read/file_close` (64 MiB per file, 512 MiB in all).

Each file is a JSON array of records. `Key` is required; `id` is ignored (it must still be a valid JSON value, nested at most 64 deep); every other field is a language code whose value must be a string; a record needs at least one language; a duplicate field is an error. Only the current language's text is used: `game.fn.get_language()` 0-12 names `enUS, deDE, esES, frFR, itIT, koKR, plPL, ruRU, zhCN, zhTW, esMX, jaJP, ptBR` (the game's order, not the JSON field order); a definition without it is defined with no text (lookups give `M()`, no English fallback).

- An unqualified key, or one in the source's own namespace, defines `ns:Key`; defining a key twice in any source is an error. A mod without a namespace skips its unqualified records (the game loads them natively).
- A key in another namespace overrides it for the languages it supplies; its target must be an imported game string (`d2r:`) or one of this rebuild's definitions, checked even when the override has no text for the current language (D2RCore flags a record as an override from its key alone). The same override twice in one package is a duplicate. Between packages the mod beats plugins and plugins beat the loader; two plugins overriding one key and language is an error.
- Any error logs `ERROR` with the file and key, changes nothing and returns 0. String ids are kept; an id's cached text follows its new text.

## 6. Game-side binding index (06b additions)

All game-side bindings used by the 06b operations:

**Functions:** `LoadExcelTable.original` (the game routine replaced by export 1038), `source_row_count`, `vector_reserve`.

**Fields:** `launch_params.txt_mode`.

**Constants:** `d2rlbin_table_header_size` (the table container header size in bytes), `d2rlbin_codepage_header_size` (the code-page container header size in bytes).

**Variables:** (none beyond those listed in Group 06 §8).

All bindings listed in Group 06 §8 are inherited. No binding implies a layout, offset, size or scalar width.

## 7. Synthetic test vectors

Test vectors use a "fakegame" harness that stubs every game binding. BIN containers are constructed from the binary format in §2. Compile-plan files are constructed from the JSON schema in §1. All 06b TCS operations are exercised through the five entry-point contracts from Group 06 §§2.1–2.4 and §6.2.

| # | Component | Setup | Action | Expected |
|---|-----------|-------|--------|----------|
| B1 | compile-plan | format 1; 2 table entries, 1 code-page entry; all fields valid | parse | success; 3 entries returned, kinds `[table, table, code-page]` |
| B2 | compile-plan | format 2 (unsupported) | parse | reject; plan treated as absent |
| B3 | compile-plan | format 1; `outputs` is empty | parse | reject; validation rule 3 |
| B4 | compile-plan | format 1; table entry missing `views` | parse | reject; validation rule 7 |
| B5 | compile-plan | format 1; table entry with `views: []` (empty) | parse | reject; validation rule 7 |
| B6 | compile-plan | format 1; code-page entry with `views` present | parse | reject; validation rule 9 |
| B7 | compile-plan | format 1; unknown `kind` value `"string-table"` | parse | entry skipped with warning; other entries loaded |
| B8 | compile-plan | format 1; `descriptorHash` = `0` | parse | success (zero is a valid hash) |
| B9 | compile-plan | format 1; `bindings` contains negative value | parse | reject; validation rule 8 |
| B10 | compile-plan | malformed JSON (truncated) | parse | reject; plan treated as absent; log message |
| B11 | compile-plan | format 1; two table entries with same `name` and `gameVersion` | parse | later entry wins |
| B12 | D2RLBIN | valid table container; magic correct; `formatVersion` 1; `kind` 1; hashes match | validate | accepted |
| B13 | D2RLBIN | magic is `"GAMEBIN\0"` instead of `"D2RLBIN\0"` | validate | rejected as legacy game BIN |
| B14 | D2RLBIN | `formatVersion` 2 (unsupported) | validate | rejected; `BIN has no compatible layout for this loader; recompile the complete set` |
| B15 | D2RLBIN | valid table; `sourceHash` does not match the hash of the row data | validate | rejected |
| B16 | D2RLBIN | valid code-page; `codeHash` does not match the code-page data | validate | rejected |
| B17 | D2RLBIN | valid table; `compilerRevision` higher than the running TCS | validate | rejected; `BIN has no compatible layout for this loader; recompile the complete set` |
| B18 | D2RLBIN | valid table; `headerSize` does not match expected for `kind` | validate | rejected |
| B19 | D2RLBIN | file is 7 bytes (shorter than magic) | validate | rejected |
| B20 | D2RLBIN | valid code-page; `dataLength` = 0 | validate | rejected (empty code page) |
| B21 | D2RLBIN | valid table; `viewCount` = 0 | validate | rejected; validation rule 6 |
| B22 | D2RLBIN | valid table; `descriptorHash` in view does not match any game descriptor | validate | rejected; `BIN has no compatible layout for this loader; recompile the complete set` |
| B23 | D2RLBIN | valid table with code page; `codePageLength` > 0; `codePageName` = `"skillscode"` | validate | accepted; pending code-page record created |
| B24 | manifest | format 4; all fields present; 3 file entries with valid hashes | parse | success |
| B25 | manifest | format 5 (unsupported) | parse | rejected; treated as absent |
| B26 | manifest | format 4; `files` is empty | parse | rejected; validation rule 3 |
| B27 | manifest | format 4; two entries with same `path` | parse | rejected; validation rule 5 |
| B28 | manifest | format 4; `sha256` of one file does not match on-disk content | verify | manifest invalidated; triggers recompile |
| B29 | native cache | valid `.d2rlnat`; all invalidation keys match | read | rows loaded from cache; BIN not opened |
| B30 | native cache | valid `.d2rlnat`; `compilerRevision` mismatch | read | cache ignored; falls back to BIN |
| B31 | native cache | valid `.d2rlnat`; `sourceHash` mismatch | read | cache ignored; TXT has changed; recompile |
| B32 | native cache | valid `.d2rlnat`; `descriptorHash` mismatch | read | cache ignored; game layout changed |
| B33 | native cache | `.d2rlnat` file missing | read | no error; falls back to BIN |
| B34 | native cache | `.d2rlnat` file truncated (header present but data short) | read | silently ignored; falls back to BIN |
| B35 | TCS `BaseSnapshotRequested` | base snapshot already exists for this game version | call | returns `false` |
| B36 | TCS `BaseSnapshotRequested` | first run with this game version | call | returns `true` |
| B37 | TCS `BeginBank` | — | call | per-thread bank state is initialized; no compile records |
| B38 | TCS `CommitBank` | 3 tables compiled successfully | call | 3 BIN containers written; compile records finalized |
| B39 | TCS `PublishCompilePlan` | 5 table records + 2 code-page records | call | `compile-plan.json` written with format 1, 7 entries in `outputs` |
| B40 | TCS `LoadTable` | mod BIN present and valid; `-txt` not active | call | rows loaded from BIN; `game.fn.LoadExcelTable.original` called with the BIN data; source kind = `"bin"` |
| B41 | TCS `LoadTable` | `-txt` active; mod TXT present | call | TXT compiled; original called; source kind = `"txt"` |
| B42 | TCS `LoadTable` | mod BIN format version unsupported; mod TXT present | call | BIN rejected with reason; falls back to mod TXT |
| B43 | TCS `LoadTable` | no mod BIN, no mod TXT, base table present | call | base table used; source kind = `"base"` |
| B44 | TCS `LoadTable` | no mod BIN, no mod TXT, no base table | call | source unavailable; falls back to game original |
| B45 | TCS `CaptureCompiledTable` | successful compile; 100 rows of 64 bytes each | call | BIN container written (magic `D2RLBIN\0`, `rowCount` 100, `rowSize` 64); native cache written; status `ok = true` |
| B46 | TCS `CaptureCompiledTable` | write failure (disk full) | call | status `ok = false`; reason describes the write failure |
| B47 | TCS `FindPendingPage` | BIN loaded for `skills` with `codePageLength` > 0 | call | returns pending record with code bytes and hash |
| B48 | TCS `FindPendingPage` | no BIN loaded for `sounds` | call | returns none |
| B49 | TCS `ResolveSharedPage` | pending record matches a previously published code page | call | returns 1 with the shared bytes |
| B50 | TCS `ResolveSharedPage` | pending record hash conflicts with published page | call | returns 2 |
| B51 | TCS `ResolveSharedPage` | no pending record, no shared page | call | returns 0 |
| B52 | TCS `WriteDataVersionBuild` | game version `"3.4.0"`, build `"12345"` | call | file contains `3.4.0 12345` |
| B53 | TCS `WriteCompileStats` | 10 tables compiled, 5 from BIN, 2 from cache; elapsed 1500 ms | call | log line under `EXCEL` with these counts |
| B54 | TCS `RebuildStringStore` | d2rloader.json has 3 entries; mod json has 2 entries | call | store contains all 5 entries under their namespaces; returns non-zero |
| B55 | TCS `RebuildStringStore` | d2rloader.json missing | call | returns 0 |
| B56 | TCS end-to-end | `InitializeDataTables(false)` with `BaseSnapshotRequested` returning false; 3 tables in mod; no prior cache | call | call order: `BeginBank`, original(false) triggers 3 `LoadTable` calls each writing a BIN, `ApplyBankFixups`, `ValidateBank`, `CommitBank`, `FinishLoad`, `PublishCompilePlan`; compile-plan.json has 3 entries |
| B57 | TCS end-to-end | second run with same mod; BINs from B56 on disk | call | all 3 tables loaded from BIN (no TXT compile); compile-plan unchanged |
| B58 | TCS end-to-end | mod TXT for one table changed (different SHA-256) since B57 | call | that table recompiled from TXT; its BIN and cache updated; other 2 loaded from BIN |
