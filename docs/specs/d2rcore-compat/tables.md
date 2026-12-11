# D2RCore-compat Group 06: Excel and data tables

Scope: 33 exports. Target directory: `compat/d2rcore/tables/`.

## 0. Conventions

- **Calling convention.** Every export uses the Microsoft x64 convention. Names are undecorated C names at the listed ordinals. `bool` returns are one byte (0 or 1).
- **Bindings.** Game-side dependencies are neutral bindings filled by the host: `game.fn.<name>` (function), `game.var.<name>` (global), `game.field.<object>.<name>` (field of a game object), `game.const.<name>` (game constant or size). No layout, offset or size is implied, and scalar widths are only those this spec states. An implementation reaches every game field only through its binding.
- **Original.** `game.fn.<Export>.original` is the game routine the export replaces. "Call original" means call it with the export's own arguments, unchanged (all register and stack arguments), and return its result.
- **Data set.** Game data tables exist per *data set*. `tables(v) = game.fn.get_data_tables(v)` returns the table bank for data-set selector `v`, or null. `v` comes from `game.field.unit.data_set` (unit), `game.field.game.data_set` (game) or an explicit argument.
- **Row ranges.** A row of table `T` is addressed by its zero-based index. `T.count` is a binding (§8). Rows of a table are a contiguous array with a fixed row size: "row r" of `T` is `T.rows + r × game.const.<table>_row_stride` (`level_row_stride`, `skill_row_stride`, `missile_row_stride`, `item_type_row_stride`, `gem_row_stride`, `item_record_stride`, `affix_row_stride`, `rare_name_row_stride`). A stride that is unbound or not positive → `TableFatal(T, none, "row stride <binding name> is not bound")`.
- **Range bounds.** A range bound (`weapons_begin`, `armor_begin`, `misc_begin`, `prefix_begin`, `suffix_begin`, `automagic_begin`, `range0_begin`, `range1_begin`) is a pointer-width field holding a *row pointer* into its table, not an index. Its index is `(p − T.rows) / stride`. The bound is *invalid* (index −1) when `p` or `T.rows` is null, `p < T.rows`, `p − T.rows` is not a multiple of the stride, or the index exceeds `T.count`. Index `T.count` (the end pointer) is valid. Range rules below are stated on these indices.
- **Game random step.** `Step(seed)` advances a game seed pair `{lo, hi}`: `x = lo * 1791398085 + hi` (unsigned, no overflow); store `lo = x mod 2^32` and `hi = x div 2^32`; the step's result is the new `lo`. This is the game's documented seed step. Item seeds are `game.field.item_data.seed`; game seeds are `game.field.game.seed`; some exports receive a pointer to a seed pair.
- **Game vector.** Several exports operate on a game *growable array* `V` with bound fields `data`, `count` and `capacity` (signed 64-bit). Bit 63 of the stored capacity is the *external* flag (storage not owned by `V`, must not be freed); the capacity value is the stored word with bit 63 cleared, and writing a capacity keeps the flag as the step says. Element size is a `game.const.*_element_size` binding. Memory comes from `game.fn.mem_alloc(size, 16)` and is released with `game.fn.mem_free(ptr)` (the allocator contract in `d2rcore_seam.h`). **Grow(V, n)**: if `n > V.capacity`: `newCap = V.capacity + V.capacity / 2`, clamped to the element-count limit (below), and raised to `n` if still smaller; allocate `newCap` elements (null → `TableFatal(none, none, "game vector storage allocation failed")`); copy the first `V.count` elements; free the old storage unless it is null or `external`; set `data = new`, `capacity = newCap`, `external = false`. **Resize(V, n)**: `n` above the element-count limit (the largest count whose byte size fits in a signed 64-bit size) → `TableFatal(none, none, "game vector element count exceeds the size limit")`; `Grow(V, n)`; zero-fill elements `[V.count, n)`; `V.count = n`. Capacity never shrinks.
- **StopStartup(title, text, code).** The one failure path of this group; it never returns. Write `text` to the D2RLoader log at level `ERROR`; show `text` in a modal error box (icon error, topmost, title `title`) unless the process environment variable `OPENLOADER_NO_DIALOGS` is `1`, `true`, `yes` or `on` (any case), the switch the boot lane and the mapper launcher use; then terminate the process with exit code `code`. The log is `core.fn.log(level, message)`; without it, the line goes to standard error. Hosts without a window system only log and exit.
- **TableFatal(table, row, check).** A table failed a check. `StopStartup("D2RLoader Table Error", text, 211)` with `text` = `Table check failed: <table>, row <row>: <check>. D2RLoader stopped startup instead of running the game with this table.` Without a row the prefix is `Table check failed: <table>: <check>.`; without a table it is `Table check failed: <check>.`. `row` is the zero-based row index. `TableFatal` reads only `OPENLOADER_NO_DIALOGS` to decide on the box, so automated callers must launch with `--no-dialogs` (or set the variable) or the box waits for a click. Every check below that names `TableFatal` gives its table, row and check text this way.
- **ExcelDialogFatal(kind, table, reason).** Format the text below and `StopStartup("D2RLoader Excel Error", text, 210)`.
  - kind *page*: `Excel compiled-code page could not be loaded safely: <table> (<reason>). D2RLoader stopped startup instead of using formula offsets with the wrong code.` A null reason reads `unknown compatibility failure`.
  - kind *txt*: `Excel TXT table could not be loaded: <table> (reason=<reason>). D2RLoader stopped startup instead of silently falling back to a BIN while full TXT loading is active.` A null reason reads `unknown compilation failure`.
- **Per-thread scratch.** The affix and rare-name selectors share one per-thread candidate list of `{index, weight}` pairs, cleared at the start of each call.
- **Table-compiler service (TCS).** Sections 2.1–2.4, 3.1 and 6.2 call into D2RLoader's table-compiler service: source selection, the D2RLoader BIN container, the compile plan (`d2rloader/data/compiler/compile-plan.json`), the native cache (`.d2rlnat`), temporary files (`.d2rltmp.`), and `data/global/dataversionbuild.txt`. Every TCS operation used here is listed in §2.7.

**Scope boundary.** Sections 2.1–2.4 and §6.2 step 3 are specified at contract level only: call order, inputs and outputs, error texts, log lines and side effects. The D2RLoader BIN container, compile-plan and native-cache formats, and the TCS operations marked *06b* in §2.7, are defined by the companion spec Group 06b (Excel compiler data formats). An implementation of those sections is complete only together with Group 06b. Everything else in this spec is normative and complete as written.

## 1. Export index

| Ordinal | Name | Section |
|-|-|-|
| 1025 | `InitializeDataTables` | 2.1 |
| 1038 | `LoadExcelTable` | 2.2 |
| 1039 | `CompileExcelFile` | 2.3 |
| 1040 | `LoadOrWriteExcelCodePage` | 2.4 |
| 1184 | `CreateExcelFile` | 2.5 |
| 1075 | `LoadMonPetTable` | 3.1 |
| 1162 | `LoadLevelsValidated` | 3.2 |
| 1163 | `LoadLevelDefsValidated` | 3.3 |
| 1239 | `ValidateSkillsTable` | 3.4 |
| 1183 | `ValidateMissileTable` | 3.4 |
| 1182 | `BuildItemTypeRelationships` | 3.5 |
| 1181 | `LinkGemRows` | 3.6 |
| 1173 | `ResizeClassicItemIndexes` | 4.1 |
| 1174 | `ResizeCubeRows` | 4.2 |
| 1175 | `MoveCubeRows` | 4.3 |
| 1178 | `CompileCubeInputField` | 4.4 |
| 1179 | `CompileCubeOutputField` | 4.4 |
| 1176 | `AppendTreasureClassItem` | 4.5 |
| 1177 | `SetTreasureClassItemProbability` | 4.6 |
| 1232 | `SelectExpansionMagicAffix` | 5.1 |
| 1233 | `SelectClassicMagicAffix` | 5.2 |
| 1234 | `SelectRareName` | 5.3 |
| 1170 | `SelectArmorDropRow` | 5.4 |
| 1171 | `SelectWeaponDropRow` | 5.4 |
| 1172 | `SelectMiscDropRow` | 5.4 |
| 1180 | `SelectCubeItemOfType` | 5.5 |
| 1200 | `LoadNamespacedStringTableSet` | 6.2 |
| 1201 | `ResolveNamespacedStringKey` | 6.3 |
| 1202 | `GetNamespacedStringById` | 6.4 |
| 1203 | `GetNamespacedStringId` | 6.5 |
| 1204 | `GetNamespacedStringIdOrDefault` | 6.5 |
| 1205 | `ResolveFatalErrorText` | 6.6 |
| 1206 | `SetNamespacedFieldElementFromString` | 6.7 |

## 2. Excel entry points (table-compiler service)

### 2.1 `InitializeDataTables` (1025)

`void InitializeDataTables(bool quiet)` — loads the gameplay data-table bank once at startup.

1. Mark the startup step "data tables" as begun. When the startup trace is active, log `Loading gameplay data tables`, reset the per-thread compile statistics and record a monotonic start time in nanoseconds.
2. `base = TCS.BaseSnapshotRequested()`; `params = game.fn.get_launch_parameters()`.
3. If `base` and `params == null`: log `launch parameters are unavailable for base TXT compilation`, end the TCS base session, and run **one** pass with `base = false`. Otherwise run `base ? 2 : 1` passes; pass 0 uses `base`, pass 1 (only when `base`) uses `false` and is preceded by `game.fn.unload_data_tables(0)`.
4. Each pass:
   - If the pass is a base pass: increment the global *base pass* counter; if an active mod archive overlay is mounted, detach it (`TCS.DetachModOverlay()`) and remember to restore it.
   - If `params != null` and (base pass, or startup trace active): force TXT loading by setting `game.field.launch_params.txt_mode` to true for the pass and increment the global *forced TXT* counter; restore its earlier value and decrement the counter after the pass. `game.field.launch_params.txt_force` is never written: with it set, the game also writes each compiled table to a `.bin` file in the game folder.
   - Run, in order: `TCS.BeginBank()`, `game.fn.InitializeDataTables.original(quiet)`, `TCS.ApplyBankFixups()`, `TCS.ValidateBank()`.
   - If `quiet` is false and the forced-TXT counter is non-zero: `TCS.WriteDataVersionBuild()`.
   - Base pass: `TCS.EndBaseSession()`; otherwise `TCS.CommitBank()`.
   - If the overlay was detached and `TCS.ReattachModOverlay()` fails: log `Unable to restore the active mod archive overlay after base snapshot preparation.` (level ERROR, or as a startup-trace failure when the trace is active).
   - Decrement the base pass counter for a base pass.
5. After all passes: `TCS.FinishLoad()`; if the startup trace was active and `params != null`, `TCS.WriteCompileStats()`; `TCS.ReleaseScratch()`; `TCS.PublishCompilePlan()`.
6. Clear the "startup trace active" flag. If it was set, log `Gameplay data tables loaded.` and mark the step completed.

### 2.2 `LoadExcelTable` (1038)

`void LoadExcelTable(uint32 dataSet, const char* tableName, void* a3, void* a4, ExcelField* fields, size_t rowSize, void* a7)`.

1. If `tableName` equals `cubemain` or `cubeserver` (ASCII case-insensitive), widen the cube row layout:
   - Require `rowSize == game.const.cube_row_size_original`, else `TableFatal(tableName, none, "row size does not match the original cube row size")`.
   - Copy the field list (at most `game.const.excel_field_max` entries; no end marker within that many entries → `TableFatal(tableName, none, "field list has no end entry")`). For each entry before the end marker (`game.field.excel_field.type == game.const.excel_field_end`): entries of type `game.const.excel_field_cube_input` are unchanged; for any other entry with `offset >= game.const.cube_output_base_original`, let `d = offset - cube_output_base_original`; set `offset = (d mod cube_output_stride_original) + (d div cube_output_stride_original) * cube_output_stride_widened + cube_output_base_widened`.
   - Continue with the copied list and `rowSize = game.const.cube_row_size_widened`.
2. If TCS provides a table loader: `TCS.LoadTable(dataSet, tableName, a3, a4, fields, rowSize, a7)` (§2.6), which owns the whole load.
3. Otherwise call `game.fn.LoadExcelTable.original(dataSet, tableName, a3, a4, fields, rowSize, a7)` with the (possibly widened) fields and row size. If it is unbound: `TableFatal(tableName, none, "the game's table loader is not bound (game.fn.LoadExcelTable.original)")`. A load never silently does nothing.
   - The game's compiled tables need not match the image's field lists, so without a table-compiler service the table is compiled from its TXT source with the image's own fields: for this call only, set `game.field.launch_params.txt_mode` on `game.fn.get_launch_parameters()` to true, then restore its earlier value when the call returns or unwinds. `game.field.launch_params.txt_force` is never written here: with it set, the game also writes each compiled table to a `.bin` file in the game folder. The forced TXT counter is unchanged.
   - If `get_launch_parameters` is unbound or returns null, or `txt_mode` is not bound as a field, write nothing, log at `ERROR` `Excel table <tableName> is loaded without forcing TXT: <binding> is not bound.`, and still call the original.
4. **CharStats two-handed columns.** On the path of step 3, after the original returns for `charstats` (case-insensitive), the two columns the game's rows do not carry are captured from the same TXT, with `txt_mode` still forced. The original is called a second time with a field list of just `TwoHandedOffHandRestrictItemType` (type `game.const.excel_field_code`, the four-character code), `TwoHandedDamageAsOneHanded` (type `game.const.excel_field_byte`) and the end entry, with the capture's own row size and its own row sink. The fourth argument is the empty string, so the loader never writes these rows over a compiled table. The game's field list, row size, sink and rows are not touched.
   - The row sink is an object whose first word points to two functions: release `(sink, flags)`, then allocate `(sink, const uint32_t* count)`, which returns storage for `count` rows.
   - The captured rows are kept per data set, in CharStats row order, and replace what that data set had.
   - If `txt_mode` could not be forced or a binding the field list needs is unbound, nothing is loaded; if the loader asks for no rows, nothing is kept. Either way the data set has no rows and an `ERROR` line begins `CharStats two-handed columns are not captured for game version <n>`.

### 2.3 `CompileExcelFile` (1039)

`void CompileExcelFile(uint8 dataSet, Source* source, const char* tableName, ExcelField* fields, size_t rowSize, void* a6, bool a7)` — wraps the game's TXT-to-table compile.

1. Open a per-thread *string diagnostics* scope and clear its error flag (§6.1).
2. `{path, target} = TCS.ResolveTablePaths(dataSet, tableName)`. `handle = game.field.source.data` of `source`; row count `rows = game.fn.source_row_count(handle)` when `source` and `handle` are non-null, else unknown. The function takes the handle itself, not `source`.
3. Pre-hooks by name (case-insensitive): `monpet` → `TCS.PrepareMonPet`; `charstats` → `TCS.PrepareCharStats`; `levels` → `TCS.CheckLevels` (a failure is `ExcelDialogFatal(txt, path, reason)`) then `TCS.PrepareLevels`.
4. Call original with the *string-key field list*:
   - The game's compiler stores a string-key cell as the 16-bit result of the lookup function in the field entry (`game.field.excel_field.lookup`). The game's own lookup (`game.fn.excel_string_id_lookup`) passes 1204 a fixed fallback id; D2RLoader's compiler uses the default string id of 1203 instead.
   - When any entry's lookup is `game.fn.excel_string_id_lookup`, pass a copy of the list in which those entries use a lookup that resolves a non-empty cell as 1203 does (§6.5): a key no table defines compiles to `game.var.default_string_id`. An empty cell goes to the game's lookup. The caller's list is unchanged, and step 6 receives it.
   - If the game's lookup, `excel_field.lookup` or `default_string_id` is not bound, pass the list unchanged and log at `ERROR` `Excel table <tableName> compiles unknown string keys with the game's own fallback id: <binding> is not bound.`
   - A list with no end entry within 4096 entries → `TableFatal(tableName, none, "field list has no end entry")`. `game.const.excel_field_max` is not used here: it bounds only the cube field-list copy of 1038, and other tables (missiles) have longer lists.
5. If the string diagnostics scope recorded an error: `ExcelDialogFatal(txt, path, "a localization key is missing or the string reference pool is full; see the log")`, with `tableName` in place of an empty or null `path`.
6. `TCS.CaptureCompiledTable(dataSet, tableName, fields, rowSize, rows)` records the table into the compile plan and, when compile output was requested, writes the BIN; it returns the status fields used by step 7.
7. Log the result under category `EXCEL`:
   - Success: `compiled <source> <table>` padded as `%-8s %-13s %s`, with ` (reason=<reason>)` when the source was selected for a reason.
   - Failure: `failed …` in the same shape, then `  target: <path>`, `  output: <path>`, `  table: <rows> rows x <rowSize> bytes (0x<rowSize hex>)`, optionally `  validation: passed` and `  code: <name> (kept in memory)`, then `[<SOURCE>] Excel TXT compilation failed: <reason> (table=<table>, rows=<rows>, rowSize=<rowSize>, descriptorHash=<valid|missing>, sourceHash=<valid|missing|not written>, container=<present|missing>).` at level WARN.
   - Summary line `TXT compilation: <message><.>`, where the message is `the game loaded this table from source data` or `source data was selected for one or more tables`.
8. Restore the per-thread state saved in step 1.

### 2.4 `LoadOrWriteExcelCodePage` (1040)

`void LoadOrWriteExcelCodePage(uint8 dataSet, const char* tableName, GameVector* page)` — loads or captures a table's compiled formula code page.

1. If `tableName` is null or empty, or `page` is null: call original.
2. `pending = TCS.FindPendingPage(dataSet, tableName)`: the per-thread pending page record left by a loaded BIN container (name compare ASCII case-insensitive), or none.
3. `r = TCS.ResolveSharedPage(dataSet, tableName, page, pending)`:
   - `r == 1` (resolved): copy the resolved bytes into `page` (grow with `game.fn.vector_reserve`); record the page length and hash in the table's plan entry. Failures: empty or oversized page (length must fit in 32 bits) → `ExcelDialogFatal(page, tableName, "the newly compiled page is empty or too large")`; copy failure → `"the resolved compiled page could not be copied into game memory"`.
   - `r == 2`: `ExcelDialogFatal(page, tableName, "newly compiled formulas conflict with the shared page selected by another table")`.
   - otherwise, no pending record: call original.
   - pending record that must be compiled from TXT: after the original fills `page`, record its length and hash; empty or oversized → `"the TXT compiler produced an empty or oversized page"`.
   - pending record from the package: it must not conflict with formulas compiled earlier in the bank (`"the packaged page conflicts with formulas compiled from TXT earlier in the same bank"`); copy its bytes into `page` (`"the validated page could not be copied into game memory"` on failure) and record length and hash. A record that is neither packaged nor captured calls original.

### 2.5 `CreateExcelFile` (1184)

`void* CreateExcelFile(GameVector* text)` — normalises line endings, then calls original and returns its result, the parsed file, on every path. The game passes that result on to `CompileExcelFile` (1039) as its source. When original is unbound it logs that and returns null before reading or changing `text`.

1. Count `n` = LF bytes not immediately preceded by CR (the byte before the first byte counts as "not CR").
2. `n == 0` or empty text: call original with `text`.
3. Size checks: `text.count < 0` or `text.count + n` overflowing a signed 64-bit size → `TableFatal("Excel text", none, "line endings exceed the buffer size limit")`.
4. Rewrite every bare LF as CR LF, keeping all other bytes; new length `text.count + n`. When the capacity is too small or the storage is external, allocate a new buffer (`null` → `TableFatal("Excel text", none, "line-ending buffer allocation failed")`).
   - External storage: call original with a temporary vector `{new buffer, new length, capacity = new length}`; `text` itself is unchanged.
   - Owned storage: free the old buffer, store the new buffer and capacity in `text`.
   - Enough owned capacity: rewrite in place (back to front).
5. Set `text.count` to the new length and call original with `text`.

### 2.6 Table-compiler service contract (used by 2.1–2.4)

- **Source selection per table**, first match wins: (1) `-txt` active: rebuild every table from the current TXT files (`rebuilding every table from the current TXT files because -txt is enabled`); (2) a current D2RLoader BIN for the table in the mod package; (3) the mod's TXT; (4) the base-game table. Reasons reported when a source cannot be used: `required BIN is missing from the mod package`, `package contains a legacy game BIN instead of a D2RLoader BIN container`, `BIN has no compatible layout for this loader; recompile the complete set`, `the table is outside the validated BIN set`, `the mod does not include the source table; rebuild the complete BIN package`, `the mod build is unknown and the matching TXT source is missing`, `the mod has no build version and the matching TXT source is missing`, `the BIN and TXT use different owners for translated text`, `the source table is unavailable`, `the selected source table could not be compiled`, `a required base TXT could not be read from the unmodified archive provider`, `a required base table could not be compiled into the snapshot`, `the compiled row snapshot would be too large`. Recovery hint: `restart with -txt to rebuild the complete table bank, or run d2rl compile to replace the package`.
- **TXT row errors**: `the source TXT has too many rows`, `the source TXT contains a blank or malformed row`, `the source TXT contains an empty data row`, `a source TXT row has too few cells`, `a source TXT row has too many cells`, `a source TXT cell is invalid or does not fit its registered column`.
- **Legacy BIN**: `Legacy BIN <name>: no matching TXT; using base-game table links, which may not match.`
- **Writes** only under the active mod's directory and `<game>\d2rloader\`: compiled BINs under the mod's `data/global/excel/`, the compile plan, the native cache, temporary files, and `data/global/dataversionbuild.txt`. Never into the base cache from a mod TXT (`Refused to write a mod Excel TXT into the base D2RLoader BIN cache.`).
- **Full-TXT mode**: while full TXT loading is active, a table that fails to compile is `ExcelDialogFatal(txt, table, reason)`; it never falls back to a BIN.

### 2.7 TCS interface

"Contract" means this spec fully defines what the operation does. "06b" means its internals and file formats are defined by Group 06b; this spec fixes only the inputs, outputs and the point where it is called. Test vectors stub every 06b operation with a recorder that logs the call and returns the stated value.

| Operation | Inputs | Output | Level |
|-|-|-|-|
| `BaseSnapshotRequested()` | — | `bool`: a base-table snapshot pass is wanted | 06b |
| `DetachModOverlay()` | — | `bool`: an active mod overlay was detached | contract (overlay detach) |
| `ReattachModOverlay()` | — | `bool`: success | contract (overlay re-attach) |
| `BeginBank()` | — | — | 06b |
| `ApplyBankFixups()` | — | — | 06b |
| `ValidateBank()` | — | — | 06b |
| `WriteDataVersionBuild()` | — | — (writes `data/global/dataversionbuild.txt`) | 06b |
| `EndBaseSession()` | — | — | 06b |
| `CommitBank()` | — | — | 06b |
| `FinishLoad()` | — | — | 06b |
| `WriteCompileStats()` | — | — (log lines only) | 06b |
| `ReleaseScratch()` | — | — (frees per-thread scratch; nothing observable) | contract |
| `PublishCompilePlan()` | — | — (writes the compile plan) | 06b |
| `LoadTable(dataSet, tableName, a3, a4, fields, rowSize, a7)` | as 2.2 | — (fills the game table) | §2.6 contract + 06b |
| `ResolveTablePaths(dataSet, tableName)` | data set, name | `{path, target}` strings for logs and dialogs | contract |
| `PrepareMonPet`, `PrepareCharStats`, `PrepareLevels` | `(dataSet, source, fields, a7)` | — | 06b |
| `CheckLevels(source)` | source | ok, or a reason string | 06b |
| `CaptureCompiledTable(dataSet, tableName, fields, rowSize, rows)` | as 2.3 | status `{ok, sourceKind, reason, descriptorHash, sourceHash, container, codeName}` | 06b |
| `FindPendingPage(dataSet, tableName)` | data set, name | pending page record or none | 06b |
| `ResolveSharedPage(dataSet, tableName, page, pending)` | as 2.4 | `0`, `1` with page bytes, or `2` | 06b |
| `TakeMonPetCapture(dataSet)` | data set | `{rows, count, code bytes}` captured by 2.3 on this thread, or none | contract |
| `ReadView(dataSet, name)` | data set, view name | `{rows, count, rowSize}` or none | contract |
| `PublishView(dataSet, name, rows, code)` / `UnpublishView(dataSet, name)` | as named | `bool` / — | contract |
| `RebuildStringStore()` | — | `uint32` result returned by 6.2 | 06b |

## 3. Loaders and validators

### 3.1 `LoadMonPetTable` (1075)

`void LoadMonPetTable(uint32 dataSet)`.

1. Call `game.fn.LoadMonPetTable.original(dataSet)`. Let `T = tables(dataSet)`.
   - The original loads MonPet through export 1038 with the image's own field list and row size, so without a TCS (§2.2 step 3) the rows it leaves are compiled from the TXT source when 1038 could force `txt_mode`.
2. **No table compiler.** Export 1038 records, per thread, whether its last `monpet` load ran with `txt_mode` actually forced (§2.2 step 3); 1075 clears the record before calling the original. If TCS provides neither `TakeMonPetCapture` nor `ReadView` and the record is set, keep the original's rows and count exactly as they are (nothing is freed, copied or unpublished) and return. With rows and a positive count, log at `INFO`: `MonPet keeps the <count> rows the game loaded for game version <dataSet>; no table compiler is installed.` Otherwise log at `WARN`: `MonPet has no rows for game version <dataSet>: the game's loader produced none and no table compiler is installed.`
3. With no TCS and the record not set, the rows may come from a compiled BIN: after the bank and temporary-row checks below, fail with reason `the game's rows were not compiled from TXT and no table compiler is installed` (step 4). Otherwise install the canonical rows from the TCS view `MonPet` in place of the original's temporary rows:
   - `T` null → reason `the data-table bank is unavailable`; temporary rows null or zero → `the retained target loader produced no temporary rows`; row count not representable in 32 bits → `the temporary target row count exceeds the supported range`.
   - Rows come either from this thread's compile capture `TCS.TakeMonPetCapture(dataSet)` (must match the temporary row count and size: `the compiled canonical rows do not match the temporary target rows`) or from the published view `TCS.ReadView(dataSet, "MonPet")` (`no canonical runtime view was published by the controlled Excel loader`, `the published canonical runtime view has the wrong row size`, `the published canonical runtime view does not match the temporary target row count`, `a canonical runtime row could not be copied`).
   - Copy the rows into game memory from `game.fn.mem_alloc` (`the game string allocator is unavailable`, `canonical row storage allocation failed`); with a captured code page, reserve and copy it into `game.field.tables.monpet_code` (`the MonPet code page could not reserve enough storage`) and publish the view with `TCS.PublishView(dataSet, "MonPet", rows, code)` (`the canonical runtime view could not be published`).
   - Replace `game.field.tables.monpet_rows` and `monpet_count` with the new rows; free the old rows unless external.
4. On any failure in step 3: log at category `REJECTED` the line `MonPet canonical rows were not installed for game version <dataSet>: <reason>.` (unknown reason: `the canonical handoff failed for an unknown reason`), `TCS.UnpublishView(dataSet, "MonPet")`, free the MonPet rows (unless external) and set rows and count to empty.

### 3.2 `LoadLevelsValidated` (1162)

`void LoadLevelsValidated(uint8 dataSet)`.

1. `game.fn.load_levels(dataSet)`; `T = tables(dataSet)`.
2. `T` null or no Levels rows: `TableFatal("Levels", none, "row storage is unavailable")`.
3. `n = T.levels.count`; unless `1 <= n <= 65536`: `TableFatal("Levels", none, "Levels requires 1-65536 rows, including reserved row 0 (Levels has <n>)")`.
4. For each row `i` in order (`level_row.id` is unsigned 16-bit, `level_row.act` unsigned 8-bit): `level_row.id != i` → `TableFatal("Levels", i, "Levels.Id must equal its zero-based row index (Id is <id>)")`; `level_row.act > 4` → `TableFatal("Levels", i, "Levels.Act must be 0-4 (Act is <act>)")`.

### 3.3 `LoadLevelDefsValidated` (1163)

`void LoadLevelDefsValidated(uint8 dataSet)`.

1. `game.fn.load_level_defs(dataSet)`; `T = tables(dataSet)`.
2. `T` null or no LevelDefs rows: `TableFatal("LevelDefs", none, "row storage is unavailable")`.
3. `n = T.levels.count` outside `1..65536`: `TableFatal("LevelDefs", none, "Levels requires 1-65536 rows, including reserved row 0 (Levels has <n>)")`; else `n != T.level_defs.count`: `TableFatal("LevelDefs", none, "Levels and LevelDefs must have matching row counts (Levels <n>, LevelDefs <m>)")`.

### 3.4 `ValidateSkillsTable` (1239), `ValidateMissileTable` (1183)

`void ValidateSkillsTable(const char* tableName, const RowSpan* rows, const NameIndex* names)`; `ValidateMissileTable` has the same signature. `rows` is the game's `{first row, count}` span of the Skills (resp. Missiles) table; `id` is `game.field.skill_row.id` (resp. `missile_row.id`), unsigned 16-bit. `names` is the game's name→id hash index: `name_index.count` (64-bit) is its number of names, `name_index.buckets` points to `name_index.bucket_count` (64-bit) chain heads, and each node has `name_node.next` (null ends the chain), `name_node.name` (a C string; null reads as empty) and `name_node.id` (signed 32-bit). Enumerating the index walks every bucket's chain in bucket order.

1. **Unique IDs.** Walk rows in order; the first row `r` whose id was already seen → error 1 `(row r, id)`.
2. If `names` is null or empty: success.
3. `name_index.count != count` → error 2 `(count, distinct names)`.
4. For each entry with `0 <= id < count`, keep the **first** entry enumerated for that id. Then for `id = 0..count-1`: no entry, or a null or empty name → error 3 `(id)`.
5. Error → `TableFatal(tableName, row, check)`:
   - 1: row `r`, `repeats ID <id>`.
   - 2: no row, `<count> rows have <names> distinct names; the counts must match`.
   - 3: no row, `ID <id> has a missing or empty name`.
   - Any exception inside validation: `TableFatal(tableName, none, "table validation could not complete")`.

### 3.5 `BuildItemTypeRelationships` (1182)

`size_t BuildItemTypeRelationships(Tables* t)` — builds the "is-a" bit matrix for ItemTypes; returns `t.item_types.count` on success.

Inputs: `N = item_types.count`; words are unsigned 32-bit, so `B = 32` and `W = ceil(N / 32)`; the relation storage `game.field.tables.item_type_relations` is `N × W` words (row `t` is a bit set over type indices; bit `j` lives in word `j div B`, bit `j mod B`; it holds the types that `t` belongs to). Parents of row `t`: `p1 = item_type_row.equiv1`, `p2 = item_type_row.equiv2` (signed 16-bit). If `t == 0` or `p1 <= 0`, the row has **no parents** (`p2` is ignored too).

1. `N >= 2^31` or storage word count `!= N × W` → error 1.
2. Depth-first post-order over all rows `t = 0..N-1` (states: unvisited, visiting, done). For a row, examine `p1` then `p2` (a zero parent is skipped): out of range (`< 0` or `>= N`) → error 2 `(t, parent)`; visiting → error 3 `(t, parent)`; unvisited → visit it first. A row is done when both parents are done.
3. In post-order, set row `t` to: a copy of row `p1` if `p1 != 0`, else all zero; OR in row `p2` if `p2 != 0` and `p2 != p1`; set bit 0 and bit `t`.
4. Errors → `TableFatal("itemtypes", row, check)`: 1 → no row, `relationship storage does not match the loaded row count (<N> rows, <words> words)`; 2 → row `t`, `invalid reference to parent ID <parent> (zero-based IDs)`; 3 → row `t`, `circular inheritance through parent ID <parent> (zero-based IDs)`. Any exception inside the build: `TableFatal("itemtypes", none, "table validation could not complete")`.

### 3.6 `LinkGemRows` (1181)

`void LinkGemRows(Tables* t)`. `G = t.gems.count`, `I = t.items.count`.

1. `G >= 2^31` or `G > I` → `TableFatal("gems", none, "<G> gem rows exceed the <I> item rows")`. `G == 0` → return.
2. The first gem row `g` with `gem_row.item_index >= I` (non-negative) → `TableFatal("gems", g, "item index <index> is past the <I> item rows")`.
3. Set `item_record.gem_index = -1` on items `0..G-1` (only the first `G` item rows are reset).
4. For each gem row `g` in order with `item_index >= 0`: `items[item_index].gem_index = g` (later gems overwrite earlier ones).

## 4. Container operations

### 4.1 `ResizeClassicItemIndexes` (1173)

`void ResizeClassicItemIndexes(GameVector* v, size_t n, ...)` — `Resize(v, n)` with element size `game.const.classic_index_element_size` (new elements zero).

### 4.2 `ResizeCubeRows` (1174)

`void* ResizeCubeRows(CubeRowsHolder* h, const size_t* n)` — the holder stores a *pointer* to the rows vector: `v = *(GameVector**)(h + game.field.cube_rows_holder.rows)`, read pointer-width; the vector is not inline in the holder. `Resize(v, *n)` with element size `game.const.cube_row_size_widened`; returns `v.data`. If `game.field.cube_rows_holder.rows` is unbound, `TableFatal("cubemain", -1, "cube rows vector is not bound")`; if the holder or the stored vector pointer is null, `TableFatal("cubemain", -1, "cube rows vector is missing")`. Vector V74b.

### 4.3 `MoveCubeRows` (1175)

`GameVector* MoveCubeRows(GameVector* dst, GameVector* src)` — returns `dst`. `dst` is expected empty; its previous storage is never released.

- `src.external`: if `dst` is owned, set `dst` to empty (no free); `Resize(dst, src.count)` and copy `src.count` cube rows. `src` is unchanged.
- Otherwise: `dst` takes `src`'s data, count, capacity and flag; `src` becomes empty.

### 4.4 `CompileCubeInputField` (1178), `CompileCubeOutputField` (1179)

`void CompileCubeInputField(void* ctx, const char* text, CubeRow* row, uint32 index, void* unused, int32 line)`; output has the same signature.

- Nothing happens when `text` is null or empty or `row` is null.
- Input: `index >= game.const.cube_input_slots` → `TableFatal("cubemain", none, "input slot <index> is out of range (<slots> slots) on TXT line <line>")`; else `game.fn.cube_parse_input(ctx, game.field.cube_row.input(index), text, line, index)`.
- Output: `index >= game.const.cube_output_slots` → `TableFatal("cubemain", none, "output slot <index> is out of range (<slots> slots) on TXT line <line>")`; else `game.fn.cube_parse_output(ctx, game.field.cube_row.output(index), text, line)`.
- Slots address the widened cube row (§2.2): `cube_row.input(i) = row + game.field.cube_row.input + i × game.const.cube_input_stride` (1038 leaves input fields where they are) and `cube_row.output(i) = row + game.const.cube_output_base_widened + i × game.const.cube_output_stride_widened`.
- A slot layout binding that is unbound → `TableFatal("cubemain", none, "cube slot layout is not bound (<base>, <stride>)")`; an unbound parser → `TableFatal("cubemain", none, "cube field parser is not bound (<binding>)")`. Neither is skipped silently.

### 4.5 `AppendTreasureClassItem` (1176)

`TcEntry* AppendTreasureClassItem(TreasureClass* tc)` — appends one entry to `game.field.tc.entries` (a game vector) and returns it.

1. `count + 1` overflowing the element-count limit → `TableFatal("TreasureClassEx", none, "entry count exceeds the size limit")`. `Grow`, zero the new entry.
2. The new entry gets `tc_entry.cum_a = tc.total_a`, `tc_entry.cum_b = tc.total_b`, `tc_entry.link = -1`; all other fields zero.

### 4.6 `SetTreasureClassItemProbability` (1177)

`void SetTreasureClassItemProbability(TreasureClass* tc, TcEntry* e, int32 p, int32 onlyB)` — sets the width of entry `e` in the cumulative sequences.

- `e` must be an entry of `tc` (index `k`, `0 <= k < count`): not on an entry boundary → `TableFatal("TreasureClassEx", none, "entry pointer is not an entry of its class")`; `k` outside the count → `TableFatal("TreasureClassEx", k, "entry pointer is past the entry count")`.
- `next(k)` = entry `k+1`, or the totals `{total_a, total_b}` when `k` is last.
- If `onlyB == 0`: `dA = p - (next(k).cum_a - e.cum_a)`; add `dA` to `tc.total_a` and to `cum_a` of entries `k+1..`. Then do the same for `B`: `dB = p - (next(k).cum_b - e.cum_b)` with `next` re-read after the A update; add `dB` to `tc.total_b` and `cum_b` of entries `k+1..`.
- If `onlyB != 0`: only the B update.
- Arithmetic wraps at the bound fields' width (two's complement).

## 5. Random selection

### 5.1 `SelectExpansionMagicAffix` (1232)

`int32 SelectExpansionMagicAffix(Unit* item, int32 spawnableOnly, int32 force, int32 apply, int32 suffix, int32 forcedRow, int32 group)` — returns the chosen affix as a 1-based index into the whole MagicAffix table, or 0.

1. Return 0 if `item` or its data is null, `T = tables(item.data_set)` is null or MagicAffix is empty.
2. Range: `group != 0` → automagic range `[automagic_begin, count)`; else `suffix != 0` → `[suffix_begin, automagic_begin)`; else `[prefix_begin, suffix_begin)`. Return 0 if the range start is 0 or invalid (§0 Range bounds), or the range is empty or outside the table. `base` = range start index.
3. `Step(item seed)`. Unless the result is odd or `force != 0`, return 0.
4. `rec = game.fn.get_item_record(data_set, item.class_id)`; null → 0.
5. Affix level `alvl`: `ilvl = max(item_data.level, item_record.level)`, `q = item_record.level`, `m = item_record.magic_level`; `m != 0` → `ilvl + m`; else `ilvl < 99 - q/2` → `ilvl - q/2`; else `2*ilvl - 99`; clamp to `1..99`.
6. Groups in use: for slots 0, 1, 2 of `game.fn.item_get_prefix(item, slot)`, then of `game.fn.item_get_suffix(item, slot)`, take the affix's `group` while the affix index is non-zero and within the table (stop each list at the first invalid one).
7. `cls = game.fn.item_class_restriction(item)`; `rareOnly` = `item_data.quality` is one of `game.const.rare_only_qualities`.
8. For each row `i` of the range (affix row `a`), it is a candidate when **all** hold:
   - `spawnableOnly == 0` or `a.spawnable`;
   - `a.version < 100` or `item_data.version >= 100`;
   - `i == forcedRow - 1` with `forcedRow > 0`, or (`a.level <= alvl` and (`a.max_level == 0` or `alvl <= a.max_level`));
   - `rareOnly` false or `a.rare_allowed`;
   - `game.fn.affix_item_type_allowed(item, a)`;
   - `group == 0` or (`group > 0` and `a.group == group`);
   - `a.frequency != 0`;
   - `a.class_restriction == game.const.affix_class_none`, or `cls == game.const.item_class_none`, or (`cls == a.class_restriction` and `a.group` is not in the groups in use).
   A candidate with `i == forcedRow - 1` and `forcedRow > 0` is selected at once: apply (below) and return `base + i + 1`.
   Weight: `a.frequency × (m != 0 ? a.level : 1)`. A negative weight, or a running total that would exceed `2^32 - 1`, returns 0. Append `{i, weight}`.
9. No candidates, or total equal to `2^32 - 1`: return 0. Else `r = Step(item seed) mod (total + 1)`; walk the list subtracting weights; pick the first entry where `r < weight`; if none, pick the last entry.
10. If `apply != 0`: `game.fn.apply_affix(0, 0, item, row, 0, 0)`. Return `base + i + 1`.

### 5.2 `SelectClassicMagicAffix` (1233)

`uint32 SelectClassicMagicAffix(Unit* item, int32 spawnableOnly, int32 force, int32 apply, int32 suffix, int32 forcedRow)`.

1. Preconditions as 5.1 step 1. Range: `suffix != 0` → `[suffix_begin, automagic_begin)`, else `[prefix_begin, suffix_begin)`; invalid (start 0 or an invalid bound, empty, outside) → 0.
2. `Step(item seed)`; even and `force == 0` → 0.
3. `lvl = clamp(item_data.level + 2, 1, 99)`.
4. Candidates (weight 1): `spawnableOnly == 0` or `a.spawnable`; `a.version < 100` or `item_data.version >= 100`; `a.level <= lvl`; `affix_item_type_allowed`.
5. None → 0. Else `pick = list[Step(item seed) mod n]`.
6. `forcedRow > 0`: if a candidate has index `forcedRow - 1`, use it; otherwise apply `pick` when `apply != 0` and **return 0**.
7. If `apply != 0`, apply as 5.1. Return `base + index + 1`.

### 5.3 `SelectRareName` (1234)

`uint32 SelectRareName(Unit* item, int32 second)` — returns a 1-based RareName index or 0.

1. Preconditions as 5.1 step 1 with the RareName table. Range: `second == 0` → `[range0_begin, range1_begin)`; else `[range1_begin, count)`. Invalid → 0.
2. Candidates: rows `i` with `game.fn.rare_name_item_type_allowed(item, row)`; the entry value is `i + 1` (index in the whole table).
3. None → 0. Else return `list[Step(item seed) mod n]`.

### 5.4 `SelectArmorDropRow` (1170), `SelectWeaponDropRow` (1171), `SelectMiscDropRow` (1172)

`int32 SelectArmorDropRow(Game* game, SeedPair* seed, int32 a3, int32 a4, int32 a5)`; weapon has the same signature; `SelectMiscDropRow` adds `int32 allowQuestType`. Returns an Items row index or −1.

1. −1 when `game` or `seed` is null, or `T = tables(game.data_set)` is null, or the table or the range bounds are missing. Ranges over Items: weapons `[weapons_begin, armor_begin)`, armor `[armor_begin, misc_begin)`, misc `[misc_begin, count)`.
2. The range must hold at least one row, lie inside the table, start below `2^31` and end at most `2^31 - 1`; else −1.
3. Candidate capacity `C = min(rows, 32768)`. For each row `i` in order (record `rec`): Misc only — skip when `allowQuestType == 0` and `rec.type == game.const.itemtype_quest`; candidate when `game.fn.item_can_drop(game.data_set, seed, rec, a3, a4, a5)` and (`game.data_set != game.const.data_set_classic` or `rec.version < 100`). Store `begin + i`. A candidate arriving when `C` are stored returns −1.
4. None → −1. Else `r = Step(seed)`; if `r >= n`, `r = r mod n`; return `list[r]`.

### 5.5 `SelectCubeItemOfType` (1180)

`int32 SelectCubeItemOfType(Game* game, int32 maxLevel, int32 type)` — returns an Items row index, or 0 when nothing fits.

1. `{rows, N} = game.fn.get_item_records(game.data_set)`; null, or `N` outside `1..2^31-1` → 0.
2. `s = Step(game seed) mod N`; `stop = (s == 0) ? N : s`. Visit `i = s, s+1, …` wrapping at `N`, ending **before** `i == stop - 1` (so exactly one row, `stop - 1`, is never visited).
3. Row `i` is a candidate when `game.fn.item_record_is_type(data_set, i, type)`, `rec.spawnable`, (`rec.version < 100` or `game.field.game.data_version >= 100`), `maxLevel >= 0` and `rec.level <= maxLevel`. Collect at most 256; reaching 256 ends the visit.
4. None → 0. Else return `list[Step(game seed) mod n]`.

## 6. Namespaced strings

### 6.1 Model

- **Store.** Per language (`game.fn.get_language()`, 0–12; other values read as 0), D2RLoader keeps a set of strings keyed by *qualified key* `namespace:Name`. The game's own strings live in namespace `d2r`; D2RLoader's in `d2rloader`; mods use their own namespace. Lookups take a snapshot of the current language's set.
- **Qualification** `Q(ns, key)`: fails on an empty key or a NUL byte. If `key` contains `:` at position `p`: the part before it must be a valid namespace, the part after it non-empty and free of further `:`; the result is `key` unchanged. Otherwise `ns` must be valid and the result is `ns + ":" + key`. A valid namespace is non-empty and made of `A-Z a-z 0-9 - _ .` and `%HH` escapes (two hex digits).
- **Lookup** `Text(ns, key, platform)`: qualify; when `platform` is true and the game's input mode is controller (`game.field.launch_params.controller_ui`), first try `key` + suffix for `game.var.controller_kind`: 0 or 8 `_xbox`, 2 `_ps4`, 3 `_ps5`, 4–7 `_switch`, others none; then the plain key. Return the text or null.
- **Missing text** `M()`: `game.var.missing_text` when non-null, else `""`.
- **String ids.** The game addresses strings by small ids bounded by the string id limit `game.const.string_id_max`. A string from the game's own tables keeps its original id (an id above the limit is an error: `an original game string id exceeds the string id limit`). Other keys get an id from a pool: the key's existing id, else the lowest unused id at or above a cursor (starting at 1, never reset, never `string_id_max` itself); ids are stable for the process. Pool exhausted → error `the game table string pool is full; key-based strings remain available`.
- **Diagnostics.** A failed key→id resolution logs a `WARN` `String reference error in <table>: key="<key>". <reason>` naming the key (control bytes escaped as `\xHH`, `\` and `"` backslash-escaped) and the reason, and sets the per-thread string-error flag that 2.3 checks. `<table>` is the table 2.3 is compiling; outside 2.3 the ` in <table>` part is left out. Reasons: `String tables are unavailable.`, `The key is empty.`, `The key contains a NUL byte (\x00).`, `The string key could not be qualified.`, `The part before ':' is not a valid namespace. Use a key such as d2r:Key or your_mod:Key.`, `The key contains more than one ':'. Use namespace:Key with one separator.`, `The string name after ':' is empty.`, `No loaded string table defines this key. Check its spelling and the package's string JSON files.`, `the game table references an unknown localization key`.

### 6.2 `LoadNamespacedStringTableSet` (1200)

`bool LoadNamespacedStringTableSet(uint8 set)`. The game tests only AL after the call, so the export returns 0 or 1 in AL; bits 8–31 of EAX are unspecified.

1. Call original; on false return false. The original fills the game's set itself, reading each string JSON file through the noname export 161 (noname §6.7). That export must forward to the game, or the set stays empty and step 2 imports nothing.
2. Under the store lock: import every string of the game's set (`set == 0` → `game.var.string_set_main`, else `game.var.string_set_alt`) for the current language into the store under namespace `d2r`, keeping each string's original id; mark the set loaded. The set is the game's key → string hash: `string_set.buckets` points to `string_set.bucket_count` (64-bit) chain heads, and each node has `string_set_node.next` (null ends the chain), `string_set_node.key` and `string_set_node.text` (each a `StrView` read through `str_view.data` and `str_view.length`; null data reads as empty) and `string_set_node.id` (unsigned 16-bit). Every bucket's chain is walked in bucket order; a node with an empty key is skipped. If the set variable or any of these fields is unbound, import nothing, log at `ERROR` `Game string set <set> is not imported: <binding> is not bound.` and continue with step 3.
3. `set == 0`: `TCS.RebuildStringStore()` rebuilds the merged store (game, D2RLoader `d2rloader.json` and mod string JSON files); return true when its result is non-zero. Otherwise return true.

### 6.3 `ResolveNamespacedStringKey` (1201)

`const char* ResolveNamespacedStringKey(const StrView* key)` — `key` null, `game.field.str_view.data` or `game.field.str_view.length` unbound (logged), null data pointer, or a NUL among the view's `length` bytes → `M()`; else `Text("d2r", key, true)` over exactly those bytes, or `M()` when null.

### 6.4 `GetNamespacedStringById` (1202)

`const char* GetNamespacedStringById(uint32 id)` — the id is 16 bits wide: only the low 16 bits of `id` are used, because a few game sites leave the upper register bits stale. The text for that id in the current language: the store's cached entry for the id; else the key registered for the id, looked up in the store; else `M()`.

### 6.5 `GetNamespacedStringId` (1203), `GetNamespacedStringIdOrDefault` (1204)

`uint32 GetNamespacedStringId(const StrView* key)` and `uint32 GetNamespacedStringIdOrDefault(const StrView* key, uint32 def)`.

- Default: `game.var.default_string_id` (1203; an unsigned 16-bit value, so the bytes after it are not read) or `def` (1204).
- `key` null, null data or zero length → default.
- Else resolve `Q("d2r", key)` to an id (§6.1). A qualified key starting with `d2r:` that no table defines returns the default with no warning. Any other failure logs the diagnostic and returns the default.

### 6.6 `ResolveFatalErrorText` (1205)

`const char* ResolveFatalErrorText(uint32 stringId)`.

1. Log `Final error panel: reason=<r> (<reason name>) string_id=<stringId>. See earlier stages for the first failure.` with `r = game.var.final_error_reason`. The reason name in this line is diagnostic and non-normative: an implementation may print any name (values without a name print `Unknown`), and parity checks ignore it.
2. `r == 36` → `Text("d2rloader", "d2rloader:D2RLoaderEnvironmentMismatch", true)`; `r == 37` → `Text("d2rloader", "d2rloader:D2RLoaderLevelDifferenceMismatch", true)`; otherwise `GetNamespacedStringById(stringId)`.
3. A null result returns `M()`.

### 6.7 `SetNamespacedFieldElementFromString` (1206)

`void SetNamespacedFieldElementFromString(ExcelField* field, void* record, const char* text, int32 element)`.

1. If `game.field.excel_field.type != game.const.excel_field_string`: call original.
2. **Tokens.** A token is `@` followed by either `ns:Name` (a valid namespace, `:`, then a name starting with a letter, digit or `_`) or `Name`; `Name` is a run of `A-Z a-z 0-9 _`. The token text excludes `@`. An `@` not followed by a token is literal.
3. If no token in `text` contains `:`: call original with all four arguments.
4. Otherwise build the result:
   - If `text` starts with `@` and has more characters: `s = Text("d2r", text+1, true)`; if found, the result is `s`. If not found but the store defines `text+1` as given, the result is `M()`.
   - Else substitute: copy `text`, replacing each token with `Text("d2r", token, true)`, or `M()` when not found.
5. `game.fn.string_assign(game.fn.excel_string_slot(field, record, element), result, strlen(result))`.

## 7. D2RLoader's own data

- Strings used (namespace `d2rloader`): `d2rloader:D2RLoaderEnvironmentMismatch`, `d2rloader:D2RLoaderLevelDifferenceMismatch`.
- Log categories: `EXCEL`, `REJECTED`, `ERROR`, `WARN`, `INFO`.
- Files and folders: §2.6. Byte-level formats: Group 06b.
- Process exit codes: 210 for Excel dialogs, 211 for table checks (`TableFatal`).

## 8. Game-side bindings

**Functions:** `get_data_tables`, `get_launch_parameters`, `unload_data_tables`, `load_levels`, `load_level_defs`, `source_row_count`, `vector_reserve`, `mem_alloc`, `mem_free`, `cube_parse_input`, `cube_parse_output`, `get_item_record`, `get_item_records`, `item_get_prefix`, `item_get_suffix`, `item_class_restriction`, `affix_item_type_allowed`, `rare_name_item_type_allowed`, `apply_affix`, `item_can_drop`, `item_record_is_type`, `get_language`, `string_assign`, `excel_string_slot`, `excel_string_id_lookup`, and the original of exports 1025, 1038, 1039, 1040, 1075, 1184, 1200, 1206.

**Fields:** `unit.data`, `unit.class_id`, `unit.data_set`; `item_data.seed`, `item_data.level`, `item_data.quality`, `item_data.version`; `game.data_set`, `game.seed`, `game.data_version`; `launch_params.txt_mode`, `launch_params.controller_ui`; `tables.levels` (rows, count), `tables.level_defs` (rows, count), `level_row.id`, `level_row.act`; `tables.item_types` (rows, count), `tables.item_type_relations` (words, word count), `item_type_row.equiv1`, `item_type_row.equiv2`; `tables.gems` (rows, count), `gem_row.item_index`; `tables.items` (rows, count, row-pointer bounds `weapons_begin`, `armor_begin`, `misc_begin`), `item_record.gem_index`, `.version`, `.level`, `.magic_level`, `.type`, `.spawnable`; `tables.magic_affixes` (rows, count, row-pointer bounds `prefix_begin`, `suffix_begin`, `automagic_begin`), `affix_row.spawnable`, `.version`, `.level`, `.max_level`, `.group`, `.frequency`, `.class_restriction`, `.rare_allowed`; `tables.rare_names` (rows, count, row-pointer bounds `range0_begin`, `range1_begin`); `tables.monpet_rows`, `tables.monpet_count`, `tables.monpet_code`; `skill_row.id`, `missile_row.id`; `name_index.count`, `.buckets`, `.bucket_count`, `name_node.next`, `.name`, `.id`; `string_set.buckets`, `.bucket_count`, `string_set_node.next`, `.key`, `.text`, `.id`; `str_view.data`, `.length`; `tc.entries`, `tc.total_a`, `tc.total_b`, `tc_entry.cum_a`, `.cum_b`, `.link`; `cube_rows_holder.rows` (pointer to a game vector), `source.data` (the handle), `cube_row.input` (offset of input slot 0); `vector.data`, `.count`, `.capacity`; `excel_field.name`, `excel_field.type`, `excel_field.offset`, `excel_field.lookup`.

**Variables:** `missing_text`, `default_string_id` (16-bit), `final_error_reason`, `controller_kind`, `string_set_main`, `string_set_alt`.

**Constants:** `excel_field_end`, `excel_field_cube_input`, `excel_field_string`, `excel_field_code`, `excel_field_byte`, `excel_field_stride`, `cube_row_size_original`, `cube_row_size_widened`, `cube_output_base_original`, `cube_output_stride_original`, `cube_output_base_widened`, `cube_output_stride_widened`, `excel_field_max`, `cube_input_slots`, `cube_input_stride`, `cube_output_slots`, `string_id_max`, `rare_only_qualities`, `affix_class_none`, `item_class_none`, `itemtype_quest`, `classic_index_element_size`, `data_set_classic`, the row strides listed in §0, and the element sizes of each game vector.

## 9. Synthetic test vectors (fakegame)

| # | Export | Setup | Call | Expected |
|-|-|-|-|-|
| V1 | 1162 | 3 level rows, ids `[0,1,2]`, acts `[0,4,2]` | load | returns normally |
| V2 | 1162 | ids `[0,2,1]` | load | `TableFatal("Levels", 1, "Levels.Id must equal its zero-based row index (Id is 2)")`; exit code 211 |
| V3 | 1162 | ids `[0,1]`, acts `[0,5]` | load | `TableFatal("Levels", 1, "Levels.Act must be 0-4 (Act is 5)")` |
| V4 | 1163 | levels 3, level defs 2 | load | `TableFatal("LevelDefs", none, "Levels and LevelDefs must have matching row counts (Levels 3, LevelDefs 2)")` |
| V5 | 1163 | levels 0 | load | `TableFatal("LevelDefs", none, "Levels requires 1-65536 rows, including reserved row 0 (Levels has 0)")` |
| V6 | 1239 | ids `[0,1,1]` | validate("skills") | `TableFatal("skills", 2, "repeats ID 1")` |
| V7 | 1183 | ids `[0,1,2]`; names `{"a":0, "b":1}` | validate("missiles") | `TableFatal("missiles", none, "3 rows have 2 distinct names; the counts must match")` |
| V8 | 1239 | 2 rows; names `{"a":0, "":1}` | validate | `TableFatal("skills", none, "ID 1 has a missing or empty name")` |
| V9 | 1239 | 2 rows; names null | validate | success |
| V10 | 1182 | N=4; equiv1 `[0,0,1,2]`, equiv2 `[0,0,0,1]` | build | row bits: 0→`{0}`, 1→`{0,1}`, 2→`{0,1,2}`, 3→`{0,1,2,3}`; returns 4 |
| V11 | 1182 | N=3; equiv1 `[0,2,1]` | build | `TableFatal("itemtypes", 2, "circular inheritance through parent ID 1 (zero-based IDs)")` |
| V12 | 1182 | N=2; equiv1 `[0,5]` | build | `TableFatal("itemtypes", 1, "invalid reference to parent ID 5 (zero-based IDs)")` |
| V13 | 1182 | N=3; row 2 equiv1 0, equiv2 1 | build | row 2 → `{0,2}` (equiv2 ignored) |
| V14 | 1181 | items 5; gems 2 with item index `[3,-1]` | link | items 0–1 gem_index −1; item 3 gem_index 0 |
| V15 | 1181 | items 1; gems 2 | link | `TableFatal("gems", none, "2 gem rows exceed the 1 item rows")` |
| V16 | 1173 | v count 2 `[7,8]`, capacity 2 | resize 5 | `[7,8,0,0,0]`, capacity 5 |
| V17 | 1173 | v capacity 10 | resize 3 | count 3, capacity 10 |
| V18 | 1175 | src owned, 2 rows | move | dst has src's storage; src empty |
| V19 | 1175 | src external, 2 rows | move | dst owns a copy; src unchanged |
| V20 | 1176 | totals `{10,20}`, 0 entries | append | entry `{cum_a 10, cum_b 20, link −1}`, count 1 |
| V21 | 1177 | entries cum_a `[0,5,9]`, total_a 12; cum_b `[0,1,2]`, total_b 3 | set(e=1, p=6, onlyB=0) | cum_a `[0,5,11]`, total_a 14; cum_b `[0,1,7]`, total_b 8 |
| V22 | 1177 | as V21 | set(e=2, p=1, onlyB=1) | cum_a unchanged; total_b 3 |
| V23 | 1178 | `cube_input_slots` 7; index 7, line 0 | call | `TableFatal("cubemain", none, "input slot 7 is out of range (7 slots) on TXT line 0")` |
| V24 | 1178 | text `""` | call | no effect |
| V25 | 1184 | text `"a\nb\r\nc\n"` | create | original receives `"a\r\nb\r\nc\r\n"` |
| V26 | 1184 | text `"\n"` | create | `"\r\n"` |
| V27 | 1184 | text `"a\r\n"` | create | unchanged, original called |
| V28 | 1038 | name `CubeMain`, rowSize ≠ original | load | `TableFatal("CubeMain", none, "row size does not match the original cube row size")` |
| V29 | 1038 | name `CubeMain`; consts original base 10, stride 5; widened base 12, stride 6; field offsets `[4, 10, 16, 23]`, end | load | offsets `[4, 12, 19, 27]` passed to TCS with widened size |
| V30 | 1234 | range0 rows 0–2 allowed `[no,yes,yes]`; seed so `Step mod 2 = 1` | select(0) | returns 3 |
| V31 | 1234 | no allowed rows | select(0) | 0 |
| V32 | 1233 | coin `Step` even, force 0 | select | 0 |
| V33 | 1233 | candidates indices `[0,2]`; forcedRow 3 | select | returns `base + 3` |
| V34 | 1233 | candidates `[0,2]`; forcedRow 2; apply 1 | select | apply called on the random pick; returns 0 |
| V35 | 1232 | `alvl` inputs ilvl 50, qlvl 20, magic 0 | — | `alvl = 40` |
| V36 | 1232 | ilvl 90, qlvl 20, magic 0 | — | `alvl = 81` |
| V37 | 1232 | ilvl 10, qlvl 4, magic 5 | — | `alvl = 15` |
| V38 | 1232 | two candidates weights `[3,2]`; roll `r = 5` | select | last entry chosen |
| V39 | 1232 | two candidates weights `[3,2]`; roll `r = 3` | select | second entry |
| V40 | 1170 | armor range 3 rows; all can drop; data set 0; seed `Step = 7` | select | `begin + 1` |
| V41 | 1170 | data set = `data_set_classic`; candidate versions `[100,0,100]` | select | only row 1 is a candidate |
| V42 | 1172 | misc row type = `itemtype_quest`, allowQuestType 0 | select | that row skipped |
| V43 | 1180 | N=4; all rows fit; `Step mod 4 = 0` | select | visits 0,1,2 (row 3 never) |
| V44 | 1180 | N=4; `Step mod 4 = 2` | select | visits 2,3,0 (row 1 never) |
| V45 | 1180 | maxLevel −1 | select | 0 |
| V46 | 1201 | store `d2r:Hello`=`"Hi"` | resolve(`"Hello"`) | `"Hi"` |
| V47 | 1201 | key not found; missing text null | resolve | `""` |
| V48 | 1203 | key `"mod:New"` defined; pool cursor 1, ids 1–3 used | get id | 4; a second call → 4 |
| V49 | 1203 | key `"a:b:c"`; default id 0 followed by the word `0xBEEF` | get id | default (0); warning "more than one ':'" |
| V50 | 1203 | key `"d2r:Unknown"` undefined | get id | default; no warning |
| V51 | 1204 | key empty | get(def=9) | 9 |
| V52 | 1205 | reason 36 | resolve(5) | text of `d2rloader:D2RLoaderEnvironmentMismatch` |
| V53 | 1205 | reason 3, id 5 → `"X"` | resolve(5) | `"X"` |
| V54 | 1206 | field type not string | set | original called |
| V55 | 1206 | string field; text `"Use @mod:Sword now"`; `mod:Sword`=`"Blade"` | set | slot receives `"Use Blade now"` |
| V56 | 1206 | text `"plain @Word"` (no `:` token) | set | original called |
| V57 | 1206 | text `"@mod:Gone x"` undefined; missing text `"?"` | set | `"? x"` |
| V58 | 6.1 | `Q("d2r","Key")` | — | `"d2r:Key"` |
| V59 | 6.1 | `Q("d2r","my%2Dmod:Key")` | — | unchanged |
| V60 | 6.1 | `Q("d2r","bad ns:Key")` | — | fails (invalid namespace) |
| V61 | 1025 | TCS stubs; `BaseSnapshotRequested` false; params non-null; trace inactive | call(quiet=1) | call order `BeginBank`, original(1), `ApplyBankFixups`, `ValidateBank`, `CommitBank`, `FinishLoad`, `ReleaseScratch`, `PublishCompilePlan`; txt flags never changed; no `WriteDataVersionBuild` |
| V62 | 1025 | `BaseSnapshotRequested` true; params non-null; overlay mounted; trace inactive | call(quiet=0) | pass 0: `DetachModOverlay`, `txt_mode` true and `txt_force` unchanged (false or true) during the pass, `BeginBank`, original(0), `ApplyBankFixups`, `ValidateBank`, `WriteDataVersionBuild`, `EndBaseSession`, `ReattachModOverlay`, `txt_mode` restored; then `unload_data_tables(0)`; pass 1: `BeginBank`, original(0), `ApplyBankFixups`, `ValidateBank`, `CommitBank`; then `FinishLoad`, `ReleaseScratch`, `PublishCompilePlan`; afterwards `txt_mode` false, `txt_force` unchanged and the forced TXT counter 0 |
| V63 | 1025 | `BaseSnapshotRequested` true; params null | call(quiet=1) | log `launch parameters are unavailable for base TXT compilation`; `EndBaseSession` once; one non-base pass ending in `CommitBank` |
| V64 | 1039 | table `skills`; the original triggers a string-id failure (§6.1) | call | `ExcelDialogFatal(txt, path, "a localization key is missing or the string reference pool is full; see the log")`; exit code 210 |
| V65 | 1039 | table `Levels`; `CheckLevels` returns reason `R` | call | `ExcelDialogFatal(txt, path, "R")`; original not called |
| V66 | 1039 | table `armor`; no errors; capture status ok | call | original called once; `CaptureCompiledTable` called once; an `EXCEL` line starting `compiled` |
| V67 | 1040 | tableName `""` | call | original called with the same arguments; no TCS call |
| V68 | 1040 | `ResolveSharedPage` returns 1 with bytes `[1,2,3]` | call | `page` holds `[1,2,3]`, count 3; original not called |
| V69 | 1040 | `ResolveSharedPage` returns 2 | call | `ExcelDialogFatal(page, tableName, "newly compiled formulas conflict with the shared page selected by another table")` |
| V70 | 1075 | original leaves 4 temporary rows; `ReadView` gives 4 rows of the bound row size; no capture | call(0) | `monpet_rows` is a new copy of the view rows; `monpet_count` 4; old rows freed |
| V71 | 1075 | original leaves 4 temporary rows; TCS installed, but no view and no capture | call(0) | `REJECTED` line `MonPet canonical rows were not installed for game version 0: no canonical runtime view was published by the controlled Excel loader.`; `UnpublishView(0,"MonPet")`; rows empty, count 0 |
| V72 | 1171 | weapon range 2 rows (bounds are row pointers), both can drop; `Step = 4` | select | index of `weapons_begin` + 0 |
| V73 | 1171 | `weapons_begin == armor_begin` | select | −1 |
| V74 | 1174 | holder at a non-zero field offset points to a vector with count 1, capacity 1; `*n = 3` | resize | the pointed-to vector has count 3, rows 1–2 zero; the holder bytes are unchanged; returns the new data pointer |
| V75 | 1179 | `cube_output_slots` 3; index 3, text `"x"`, line 0 | call | `TableFatal("cubemain", none, "output slot 3 is out of range (3 slots) on TXT line 0")` |
| V76 | 1179 | index 1, text `"x"`, line 12 | call | `cube_parse_output(ctx, cube_row.output(1), "x", 12)` |
| V77 | 1200 | original returns false | call(1) | false; store unchanged |
| V78 | 1200 | original true; alt set has 3 buckets: bucket 0 chains `Foo` (id 7, text `"Bar"` as a 3-byte view) → `Hireling2` (4001), bucket 2 holds `Hireling1` (4000); keys are views into one buffer | call(1), then 1203 for `Hireling1` and `Hireling2` | store has 3 keys, `d2r:Foo` = `"Bar"` with id 7; returns true; `RebuildStringStore` not called; 1203 returns 4000 then 4001 |
| V79 | 1202 | id 7 registered as `d2r:Foo` = `"Bar"` | get(7) | `"Bar"` |
| V80 | 1202 | id 9 unregistered; missing text `"?"` | get(9) | `"?"` |
| V81 | 1038 | no TCS loader; original bound; table `levels` | load | original called once with every argument unchanged; a cube table reaches it widened |
| V82 | 1038 | no TCS loader; original unbound | load | `TableFatal("levels", none, "the game's table loader is not bound (game.fn.LoadExcelTable.original)")`, logged at `ERROR` |
| V83 | 1181 / 1162 | gem item index past the items; level ids `[0,2]` | link / load | each is a `TableFatal` whose full text, naming the table, the row and the check, is logged at `ERROR` first: `Table check failed: gems, row 0: item index 5 is past the 1 item rows.` and `Table check failed: Levels, row 1: Levels.Id must equal its zero-based row index (Id is 2). D2RLoader stopped startup instead of running the game with this table.` |
| V84 | 1182 | N = 40, row 33's parent is row 1; storage `40 × 2` words | build | row 33 = word 0 bits {0,1}, word 1 bit 1; the word after the storage is untouched; storage of `40 × 1` words → error 1 |
| V85 | 1173 / 1184 | capacity with bit 63 set (external) | resize / create | external storage is copied, never freed or rewritten; the new capacity has bit 63 clear |
| V86 | 1162 / 1239 / 1182 | rows wider than their fields; level row stride unbound | load / validate / build | rows found by stride; 16-bit ids and parents ignore neighbouring bytes; unbound stride → `TableFatal("Levels", none, "row stride game.const.level_row_stride is not bound")` |
| V87 | 1239 | name index with 1, 2 and 7 buckets; an id with no node | validate | chains in every bucket are walked; the missing id → error 3 |
| V88 | 1038 | no TCS loader; original bound; `txt_mode` false, `txt_force` false or true | load | original sees `txt_mode` true and `txt_force` unchanged; afterwards `txt_mode` false and `txt_force` unchanged; `txt_mode` also restored when the original throws; with a TCS loader the flags are untouched |
| V89 | 1038 | no TCS loader; `launch_params.txt_mode` not bound as a field | load | no flag written; original called once; `ERROR` names `game.field.launch_params.txt_mode`. With only `txt_force` unbound, `txt_mode` is still forced and nothing is logged |
| V90 | 1025 | `BaseSnapshotRequested` false; params non-null; startup trace active; `txt_mode` false, `txt_force` false or true | call(quiet=0) | one pass; the original sees `txt_mode` true and `txt_force` unchanged; `WriteDataVersionBuild` called; afterwards `txt_mode` false, `txt_force` unchanged and the forced TXT counter 0 |
| V91 | 1075 | no TCS (neither `TakeMonPetCapture` nor `ReadView`); original loads `MonPet` through 1038 with `txt_mode` forced and leaves 4 rows | call(0) | rows pointer, count and contents unchanged; nothing freed; `UnpublishView` not called; `INFO` `MonPet keeps the 4 rows the game loaded for game version 0; no table compiler is installed.`; no `REJECTED` line |
| V92 | 1075 | no TCS; original leaves no rows | call(0) | rows null, count 0, nothing freed; `WARN` `MonPet has no rows for game version 0: …` |
| V93 | 1162 / `TableFatal` / `ExcelDialogFatal` | Levels rows null; a check with no table; an Excel TXT failure | load / call | `Table check failed: Levels: row storage is unavailable. D2RLoader stopped startup …` and `Table check failed: game vector storage allocation failed. …`, each logged at `ERROR` with exit code 211; the Excel failure keeps its text and exit code 210 |
| V94 | 1200 | original true; `string_set_node.id` not bound as a field | call(1) | true; nothing imported; `ERROR` names `game.field.string_set_node.id` |
| V94b | 1200 | as V94, set variable for set 0 bound; `RebuildStringStore` installed | call(0) | `RebuildStringStore` called once and the export returns true for its non-zero result; nothing imported; `ERROR` names the set |
| V95 | 1075 | no TCS; 1038 could not force `txt_mode` for `monpet` (`get_launch_parameters` returns null); original leaves 4 rows | call(0) | `REJECTED` `MonPet canonical rows were not installed for game version 0: the game's rows were not compiled from TXT and no table compiler is installed.`; rows freed; rows empty, count 0 |
| V96 | 1170 / 1172 | items row stride wider than the record; bounds are row pointers `rows + 3×stride`, `rows + 6×stride`; `misc_begin` moved 1 byte off a row boundary | select | armor picks index 3 + k; misc returns −1 (invalid bound) |
| V97 | 1232 / 1233 | affix bounds are row pointers; `prefix_begin` null, or `suffix_begin` past `rows + count×stride` | select (prefix) | 0 |
| V98 | 1234 | rare-name bounds are row pointers; `range1_begin` = end pointer `rows + count×stride` | select(0) | range `[0, count)` is used; select(1) → 0 (empty range) |
| V99 | 1039 | `source` holds handle `H` in `source.data`; `source_row_count` returns 7 and records its argument | call | `source_row_count` called once with `H`, not `source`; `CaptureCompiledTable` receives rows 7 |
| V100 | 1178 | `cube_row.input` 20, `cube_input_stride` 10; index 2, text `"x"`, line 5 | call | `cube_parse_input(ctx, row + 40, "x", 5, 2)` |
| V101 | 1178 | `cube_input_stride` unbound | call | `TableFatal("cubemain", none, "cube slot layout is not bound (game.field.cube_row.input, game.const.cube_input_stride)")`; the parser is not called |
| V102 | 1179 | `cube_parse_output` unbound | call | `TableFatal("cubemain", none, "cube field parser is not bound (game.fn.cube_parse_output)")` |
| V103 | 1038 | no TCS loader; table `CharStats`; the loader asks its sink for 2 rows | load | a second call with the two columns and an empty fourth argument; both rows kept for that data set |
| V104 | 1038 | as V103, `excel_field_code` unbound | load | one call; the data set has no captured rows; `ERROR` |
| V105 | 1038 | stock CharStats: 8 class rows, only the last naming `grim`; no custom table | load | all 8 rows kept; the last carries `grim` and 0, the rest the blank code |
| V106 | 1039 | field list: one entry with the game's string lookup, one with another lookup; default string id 91; store holds `d2r:Known` with id 5; original compiles cells `Known`, `Unknown` (undefined) and `""` | call | ids 5, 91, and the game lookup's own result; the other entry and the caller's list unchanged. With the lookup binding unbound: `Unknown` gets the game's result and an `ERROR` names the binding |
| V106c | 1039 | table `sample`, no `ResolveTablePaths`; default string id 91; original compiles cells `pkg:Absent` (not in the store), `a:b:c` and `x<0x01>"y:Z` | call | `ExcelDialogFatal(txt, "sample", …)`, exit code 210; one `WARN` per cell naming `sample`, the escaped key (`x\x01\"y:Z`) and its reason; `pkg:Absent` gets id 91. Ordinal 1203 outside a compile logs the same line without ` in <table>` |
