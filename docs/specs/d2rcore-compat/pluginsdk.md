# D2RCore compatibility spec — group 02: PluginSDK public surface

Scope: the 22 exports of the D2RCore 1.3.1-beta PluginSDK public surface.
Implementation directory: `compat/d2rcore/pluginsdk/` inside `OpenLoaderCompatCore.dll`.

## 0. Conventions

- **Interface facts.** Names, ordinals, calling conventions, signatures and the D2RLoader record
  types come from the vendored MIT PluginSDK headers (`third_party/d2rl_pluginsdk`,
  `D2RLPlugin/core_exports.h` and `D2RLPlugin/reimplementation_exports.h`). The ABI 4 and ABI 5
  copies of these two headers are identical. The implementation includes those headers and does not
  restate the record types. Field names below are the header's own.
- **Normative text.** Every rule in this document is normative.
- **Game-side dependencies** are named only through the binding registry, using neutral names:
  `game.fn.<name>` for a game function, `game.var.<name>` for a game global, `game.field.<name>` for
  a field of a game object, and `game.const.<name>` for a game-defined constant. The host fills each
  binding from its own manifest. When a binding an export needs is missing, the export takes its
  documented "unavailable" path. Section 5 lists every binding.
- **Platform**: x64 Windows only. On x64, `__cdecl` and `__fastcall` both mean the Microsoft x64
  calling convention.
- **Exceptions**: no C++ exception leaves any export. Each export catches everything and then
  returns its documented failure value. A `void` export simply returns.
- **UI thread**: the UI thread is the thread that OpenLoaderCore's ThreadService (ServiceId 13)
  reports as its UI thread. The compat layer asks ThreadService and keeps no thread record of its
  own. Unless an export says otherwise, it may be called from any thread.

### 0.1 Layering

- **The compat layer** (`compat/d2rcore/pluginsdk/`) owns every `game.*` binding. Where an export's
  behaviour depends on game state, the compat layer reads the bindings, resolves the values or
  handles, and passes them into an OpenLoaderCore `ol_*` function as plain arguments.
  OpenLoaderCore never reads a `game.*` binding itself.
- **OpenLoaderCore** owns the shared console registry and its dispatch contract (2.4, 2.5). That
  includes every console message quoted in those two sections. The compat layer validates and adapts
  the SDK records, then calls the registry. Both layers must produce exactly the messages listed
  here.
- **The `ol_*` names** in section 1 are informative. They show which OpenLoaderCore function each
  export forwards to. The binding contract is the export's behaviour, not a twin's name.

### 0.2 Rule E: error buffers

This rule applies to `char* errorBuffer, size_t errorBufferSize` and to the `error` `TextBuffer` of
a request record.

1. If the pointer is null **or** the size is 0, nothing is written.
2. Otherwise the export always writes a NUL-terminated UTF-8 string before it returns. On success
   the string is empty. On failure it is the message the section names. A message that does not fit
   is truncated to `size - 1` bytes and NUL-terminated, as C99 `snprintf` does.
3. The return value never depends on whether a buffer was supplied.

### 0.3 Rule M: mod names and mod archives (D2RLoader formats)

A **mod name** (`const wchar_t*`) is valid when all of these hold. They are checked in order, and
the first failure gives its message.

| Check | Error message |
|---|---|
| length ≥ 1 | `A mod name is required.` |
| not `.` and not `..` | `The mod name cannot be . or ...` |
| does not start with a space, and does not end with a space or `.` | `The mod name cannot start with a space or end with a space or dot.` |
| no character below U+0020 and none of `"` `*` `/` `:` `<` `>` `?` `\` `|` | `The mod name contains a character that is not valid in a Windows folder name.` |

**Layout.** `<mods>` is `<game>\mods`. Mod `X` lives in `<mods>\X\`. Its archive is
`<mods>\X\X.mpq`, which is either:

- **folder-style**: a directory that contains `modinfo.json`; or
- **packed**: a regular file holding an MPQ archive.

Its integration folder is `<mods>\X\d2rloader\`.

**Archive resolution** gives one of `FolderStyle`, `Packed`, `Missing` (no `X.mpq`),
`FolderMissingModinfo` (a directory without `modinfo.json`), or `Unresolvable` (the path cannot be
formed, for example because `<mods>` is unknown).

**Active mod.** The active mod is the mod named by `-mod X` in the session's launch description
(group 01). Without `-mod`, there is no active mod. The compat layer reads it from the host-supplied
session description.

---

## 1. Export table

| Ord | Name | Convention | Signature (SDK type) | Forwards to (informative) |
|---|---|---|---|---|
| 1 | `Version` | cdecl | `const char*()` | compat-local constant |
| 2 | `HasActiveMod` | cdecl | `bool()` | `ol_session_has_active_mod` |
| 3 | `IsDebugModeEnabled` | cdecl | `bool()` | compat-local (bindings) |
| 4 | `RegisterCommand` | fastcall | `bool(const CommandRegistration*)` | `ol_console_register_command` (no owner) |
| 5 | `RegisterCVar` | fastcall | `bool(const CVarRegistration*)` | `ol_console_register_cvar` (no owner) |
| 6 | `WriteConsoleMessage` | fastcall | `void(const char*, MessageKind)` | `ol_console_write` |
| 7 | `GetModBuildVersion` | cdecl | `uint32_t()` | `ol_mod_data_version_build` |
| 8 | `InitModIntegration` | fastcall | `bool(const wchar_t* modName, char* err, size_t errSize)` | `ol_mod_integration_init` |
| 9 | `UpdateModIntegration` | fastcall | same as 8 | `ol_mod_integration_update` |
| 11 | `CompileModBins` | fastcall | `bool(const wchar_t* modName, BinCompileResult*, char* err, size_t errSize)` | `ol_mod_compile_bins` |
| 12 | `PackModMpq` | fastcall | `bool(const PackMpqRequest*, PackMpqResult*)` | `ol_mod_pack_mpq` |
| 13 | `IsInGame` | cdecl | `bool()` | compat-local (bindings) |
| 14 | `ExecuteConsoleCommand` | fastcall | `bool(const char* command)` | `ol_console_execute` |
| 15 | `PrepareHostEnvironment` | fastcall | `bool(char* err, size_t errSize)` | `ol_net_prepare_host_manifest` |
| 2000 | `GetLevelIdFromUnit` | fastcall | `int32_t(const void* unit)` | compat-local (bindings) |
| 2001 | `GetLevelIdFromRoomContext` | fastcall | `int32_t(const void* roomContext)` | compat-local (bindings) |
| 2002 | `GetItemHandednessForUnit` | fastcall | `int32_t(void* unit, void* item, uint8_t policy)` | compat-local (bindings) |
| 2003 | `CanEquipItemPair` | fastcall | `bool(void* unit, void* first, void* second, int32_t bodyLocation, uint32_t flags)` | compat-local (bindings) |
| 2004 | `GenerateUnitCastId` | fastcall | `uint32_t(void* game)` | compat-local (bindings) |
| 2005 | `SetUnitCastId` | fastcall | `void(void* unit, uint32_t castId)` | compat-local (bindings) |
| 2006 | `TryGetMonumodConstant` | fastcall | `bool(uint8_t gameVersion, uint32_t rowId, int32_t* out)` | compat-local (bindings) |
| 2007 | `CastAmplifyDamage` | fastcall | `void(void* game, void* unit)` | compat-local (bindings) |

- All 22 are exported **by name at the listed ordinal**.
- Ordinal 10 is unused and stays empty.
- No other export takes an ordinal in 1–99 or 2000–2007.
- A `bool` return is always 1 or 0.

---

## 2. Core exports (ordinals 1–15)

### 2.1 `Version` (ordinal 1)

Returns a pointer to the static, NUL-terminated ASCII string `1.3.1-beta`, which lives for the whole
process. Every call returns the same pointer. Plugins compare this exact text. There are no side
effects and no failure path.

### 2.2 `HasActiveMod` (ordinal 2)

Returns true when the session has an active mod (rule M), otherwise false. The value is fixed at
startup.

### 2.3 `IsDebugModeEnabled` (ordinal 3)

Evaluates `ol::cr::debug_mode::is_enabled(...)` over `game.var.debug_disabled`, the mod opt-out
state (`g_state.config.debug_marker_present`, the shared `ol_cr_seam` state
`ol_cr_debug_mode_is_mod_disabled()`, and optional `core.debug.mod_disabled_debug`), the shared
`ol_cr_seam` feature-allowed flag (`ol_cr_debug_mode_is_feature_allowed()`, set by
`ol_cr_session_boot_debug_policy()`), and the optional host-provided policy callback
`core.debug.policy_disabled_debug`. Returns true only when **all** of these hold:

1. **The mod has not disabled debug.** The active mod disables debug features when its resource
   view contains the marker file `data/global/.DISABLE_DEBUG`. The compat layer checks
   `g_state.config.debug_marker_present` (updated when the mod's data loads and on every data
   reload), the shared seam `ol_cr_debug_mode_is_mod_disabled()`, and optional
   `core.debug.mod_disabled_debug` (when bound). It logs
   `Active mod disabled D2RLoader debug functionality.` once when the marker appears, and
   `Active mod debug-disable marker cleared.` when it goes away.
2. **Host policy and launch/config policy allow debug.** The optional host-provided policy callback
   `core.debug.policy_disabled_debug` (`bool (*)(void)`) is not true, and the shared seam flag
   `ol_cr_debug_mode_is_feature_allowed()` (set by `ol_cr_session_boot_debug_policy()`,
   `noname.md` §2.3 / §11.2) is true (not disabled by `-no_debug_mode` / `--no-debug-mode` or
   `[core] debug_mode = false`).
3. **Debug mode is currently active**: `game.var.debug_disabled` is `0` (not `1`). By default
   (`[core] debug_mode = true`, no debug CLI flags), the feature is allowed but starts OFF at boot
   (`game.var.debug_disabled = 1`) until turned ON at runtime via `debug_mode`; passing
   `-debug_mode` / `--debug-mode` starts debug mode active immediately at boot.

If `game.var.debug_disabled` is unbound, the export returns false.

### 2.4 `RegisterCommand` (ordinal 4)

Registers a console command that has **no plugin owner**. It is never removed when a plugin unloads.
Owned registration goes through `PluginContext`.

**Validation.** Any failure returns false and registers nothing.

1. `command` is non-null and `command->structSize ≥ 40`. Those 40 bytes cover `structSize` through
   `userData`.
2. `callback` is non-null.
3. `name` is non-null and 1–64 bytes long. A name with no NUL in its first 65 bytes is too long.
4. The name, lower-cased (ASCII A–Z to a–z), contains no space, TAB, LF, VT, FF or CR.
5. The lower-cased name is not an existing command name, an existing command alias or an existing
   cvar name.

**Optional fields.** Each one is read only when `structSize` covers it:

| Field | Read when `structSize ≥` | Rule |
|---|---|---|
| `usage` | 48 | Copied, truncated to 256 bytes. Null = empty. |
| `aliases` | 56 | Copied, truncated to 512 bytes, lower-cased, then split into tokens on space, TAB, LF, VT, FF, CR and `,`. Each non-empty token must be 1–64 bytes, contain no whitespace, differ from the command's own name, and match no existing command name, alias or cvar name. Otherwise the export returns false. |
| `source` | 64 | Copied, truncated to 128 bytes. If empty, it becomes the base file name of the module that contains `callback`; failing that, the caller's module; failing that, `unknown`. |
| `scope` | 68 | `LocalOnly` (0) or `RemoteAllowed` (1). Any other value is stored as `LocalOnly`. |
| `access` | 72 | `Any` (0), `Host` (1) or `Operator` (2). Any other value is stored as `Any`. |

`description` is copied and truncated to 512 bytes; null means empty. `flags`, `callback` and
`userData` are stored as given.

**Success.** The command is added to the shared registry and the export returns true. Lookups are
case-insensitive.

**Dispatch contract** (owned by OpenLoaderCore; see 0.1):

- The input line is trimmed of leading and trailing whitespace. Its first whitespace-delimited token,
  lower-cased, selects a command by name or alias. The *arguments* are the rest of the line after
  the whitespace that follows the token, with trailing whitespace removed.
- Unless `SuppressCommandEcho` (flag 2) is set, the line is first echoed as an `Input` message.
- `access = Host` and the caller is not the host: print `Cannot execute - Host permission required.`
  as an `Error` message and stop. `access = Operator` and the caller is not an operator: print
  `Cannot execute - Operator permission required.` and stop.
- `scope = RemoteAllowed` on a client that is not the host: the line is forwarded to the host over
  the session's command channel (group 10). If it cannot be sent, print `Command <name> could not
  be sent to the host.`
- The callback is called with three arguments: `client`, `command` and `userData`.
  - `client`: the issuing player's client object, or null for the local console.
  - `command`: a `CommandContext`.
  - `userData`: as registered.

  `CommandContext` fields:

  | Field | Value |
  |---|---|
  | `structSize` | 48 |
  | `input` / `inputLength` | the trimmed line |
  | `name` / `nameLength` | the command token as typed |
  | `args` / `argsLength` | the arguments |
  | `runtimeGame` | the server game object the command runs against, or null when there is no running game |

  Every length is a byte count that excludes the NUL, and every string is NUL-terminated.
- Callback results:
  - `InvalidArguments` prints `Invalid arguments for <name>` as an `Error` message.
  - `Failed` prints `<name> failed`.
  - An exception from the callback prints `Command <name> misbehaved; recovered from an unhandled
    exception.`
  - An unknown token prints `Invalid command: <token>`.
- `CommandHidden` (flag 1) leaves the command out of help listings. It can still be called.

### 2.5 `RegisterCVar` (ordinal 5)

**Validation.** Any failure returns false.

1. `cvar` is non-null and `cvar->structSize ≥ 56`.
2. `name` meets the name rules of 2.4: 1–64 bytes, lower-cased, no whitespace.
3. The lower-cased name is not an existing command name or alias.
4. `type` is `String` (0), `Bool` (1), `Int` (2) or `Float` (3).
5. `defaultValue` is copied and truncated to 512 bytes; null means empty. It must be valid for
   `type`:
   - `String`: any value, including empty.
   - `Bool`: exactly `0`, `1`, `on`, `off`, `true` or `false`. Case-sensitive; empty is invalid.
   - `Int`: a non-empty, complete base-10 parse into a signed 32-bit value. Leading and trailing
     whitespace is allowed. Overflow is invalid.
   - `Float`: a non-empty, complete `strtof` parse without a range error. Leading and trailing
     whitespace is allowed.
6. No **core-owned** cvar has this name. Core-owned cvars are the ones OpenLoaderCore registers
   itself at startup.

**Effect.**

- If no cvar has this name, a new one is created.
- If a cvar with this name exists and is not core-owned, it is **replaced** entirely: description,
  source, default, current value, callback and user data. The current value becomes `defaultValue`.
- `description` is truncated to 512 bytes. `source` comes from the module that contains
  `changedCallback`, failing that the caller's module, failing that `unknown`.
- The export returns true.

**Change contract** (owned by OpenLoaderCore). Typing `<name> <value>` sets the cvar:

1. The value text is the arguments as defined in 2.4. It is checked against `type` using the rules
   in item 5. An invalid value prints `Invalid value for <name>` and nothing changes.
2. If `changedCallback` is null, the value is committed and `<name> = <value>` is printed.
3. Otherwise the callback is called as `(context, value, userData)`.
   - `value` is the new value text.
   - `context` is a `CVarContext`:

     | Field | Value |
     |---|---|
     | `structSize` | 48 |
     | `input` / `inputLength` | the trimmed input line, truncated to 512 bytes |
     | `name` / `nameLength` | the cvar's registered (lower-cased) name |
     | `args` / `argsLength` | the new value text, the same bytes as `value` |
     | `currentValue` | the value before the change, truncated to 512 bytes |

     Lengths are byte counts that exclude the NUL.
   - A `Handled` result commits the new value and prints `<name> = <value>`. Any other result keeps
     the old value.
4. Typing the bare name prints `<name> = <current value>`.

### 2.6 `WriteConsoleMessage` (ordinal 6)

- If `text` is null or empty, nothing happens. If the game console is unavailable
  (`game.fn.get_console` returns null), nothing happens.
- The text is split on `\n`. Each line becomes one console entry of `messageKind`, stamped with the
  local time as `HH:MM:SS.mmm`. A formatted entry is truncated at 2048 bytes.
- A `messageKind` outside 0–4 is treated as `Output` (1).
- **Repeat collapsing:** when a `Warning` line starting `An assertion was caught and ignored.`
  exactly repeats the previous entry, the previous entry's counter goes up (shown as `[xN]`) and no
  new entry is added.
- For each line, the compat layer passes the console handle it obtained from `game.fn.get_console`
  into `ol_console_write`. This is the same sink as the console group's `AppendConsoleMessage`.

### 2.7 `GetModBuildVersion` (ordinal 7)

- Returns the active mod's data-version build number: the game build number written in the mod's
  `data/global/dataversionbuild.txt`, as carried by the session's launch description. It equals
  `PluginContext::modDataVersionBuild`.
- Returns 0 when there is no active mod or no data-version build.

### 2.8 `InitModIntegration` (ordinal 8) and 2.9 `UpdateModIntegration` (ordinal 9)

Both make a mod ready for D2RLoader. Errors follow rule E. Neither one does any network I/O.

**Target.** If `modName` is null or empty, the target is the active mod; with no active mod, the
call returns false with `No active mod is loaded.` Otherwise `modName` must pass rule M, and a
failure returns false with that rule's message.

**`InitModIntegration`:**

1. Resolve `<mods>`. On failure: `The root mods folder could not be resolved.`
2. If `<mods>\X` exists but is not a directory: `A non-folder item already exists with that mod
   name.`
3. If `<mods>\X` does not exist, create it:
   1. Create `<mods>\X\`. On failure: `Unable to create the mod folder`.
   2. Create the directory `<mods>\X\X.mpq\`. On failure: `Unable to create the mod .mpq folder`.
   3. Write `<mods>\X\X.mpq\modinfo.json`. On failure: `Unable to write modinfo.json.`

      The file content, with LF line ends:

      ```
      {
        "name": "<X>",
        "savepath": "<X>/"
      }
      ```

      Both values are JSON-escaped.
4. Resolve the archive (rule M). `Unresolvable` gives `The mod archive path could not be
   resolved.`; `Missing` gives `The target mod archive does not exist.`
5. Apply the **integration layout**.

**`UpdateModIntegration`:**

1. `<mods>\X` must resolve (`The mod folder could not be resolved.`), exist (`The target mod folder
   does not exist.`) and be a directory (`The target mod path is a file, not a folder.`).
2. `<mods>\X\d2rloader` must exist (`The target mod does not have a d2rloader folder. Run d2rl init
   first.`) and be a directory (`The target mod has a non-folder item named d2rloader.`).
3. Apply the **integration layout**.
4. Add any example entries missing from `d2rloader/config/mod.toml`, taken from the bundled
   mod-settings template. Existing keys and values are kept. Errors:
   - `The mod settings file would exceed the 1 MiB size limit.` if the result would be larger than
     1 MiB;
   - `Unable to read the mod settings file.`;
   - `Unable to write the missing examples to the mod settings file.`

**Integration layout.** Paths are relative to `<mods>\X\`.

- **Directories**: `d2rloader\`, `d2rloader\config\`, `d2rloader\logs\`, `d2rloader\plugins\`,
  `d2rloader\patches\`. Each one is created if missing.
  - A creation failure gives `Unable to create the mod d2rloader <name> folder`, or `Unable to create
    the mod d2rloader folder` for the root.
  - A non-directory named `d2rloader` gives `The target mod already has a non-folder item named
    d2rloader.`
- **`d2rloader/metadata.json`.** The only supported `schemaVersion` is `1`.
  - When the file is missing, it is created with this content (LF line ends):

    ```
    {
      "schemaVersion": 1,
      "namespace": "<X>",
      "metadata": {
        "name": "<X>",
        "modVersion": "",
        "author": "",
        "description": "",
        "website": ""
      },
      "d2rloader": {
        "version": "1.3.1-beta"
      }
    }
    ```

    String values are JSON-escaped, and `d2rloader.version` is the `Version` string.
  - When the file exists, it is parsed and never rewritten. It must be a JSON object whose integer
    `schemaVersion` is `1`; other keys are not checked. Errors:
    - `Unable to read d2rloader/metadata.json.` when the file cannot be read or parsed, or its root
      is not an object;
    - `d2rloader/metadata.json is missing schemaVersion.`;
    - `Unsupported d2rloader/metadata.json schemaVersion <n>`.
  - A directory at this path gives `A folder already exists at d2rloader/metadata.json.` A write
    failure gives `Unable to write d2rloader/metadata.json.`
- **Template files**: `d2rloader/README.txt`, `d2rloader/plugins/README.txt`,
  `d2rloader/patches/README.txt`, `d2rloader/patches/example.json.template`,
  `d2rloader/config/d2rloader.toml` and `d2rloader/config/mod.toml`.
  - Each one is created from a bundled template only when missing. An existing file is never
    overwritten. `UpdateModIntegration` step 4 is the only change ever made to `mod.toml`.
  - A directory at the path gives `A folder already exists at <path>.` A write failure gives
    `Unable to write <path>.`
  - The template text is OpenLoader's own and is not part of this contract.
- **`data/global/dataversionbuild.txt`** inside the folder-style archive is probed only. A probe
  failure gives `Unable to check data/global/dataversionbuild.txt`.

**Result.** Success returns true with an empty error string. An unexpected failure returns false
with one of these messages:

| Export | Named target | Active-mod target |
|---|---|---|
| `InitModIntegration` | `Unable to initialize the D2RLoader mod.` | `Unable to initialize the active D2RLoader mod.` |
| `UpdateModIntegration` | `Unable to update the D2RLoader integration.` | `Unable to update the active D2RLoader integration.` |

### 2.10 `CompileModBins` (ordinal 11)

Compiles the target mod's TXT tables into BIN files inside its folder-style archive. The per-table
engine belongs to group 06. This section defines only the calling contract.

**Target.** If `modName` is null or empty, the target is the active mod. Otherwise `modName` must
pass rule M; a failure returns false with that rule's message and a zero-filled `result`. Then:

| Archive resolution | Outcome |
|---|---|
| `FolderStyle` | compile |
| `Packed` | false: `The target mod is a packed MPQ; compiling requires a folder-style MPQ so BIN files can be written.` |
| `Missing` | false: `The target mod archive does not exist.` |
| `FolderMissingModinfo` | false: `The folder-style target mod is missing modinfo.json.` |
| `Unresolvable` | false: `The target mod folder could not be resolved.` |

When a named target is refused, `result` is zero-filled.

**Re-entrancy.** A single process-wide guard covers BIN compilation. A call made while a compile is
running does not wait: it sets `result.alreadyRunning = 1`.

**Result.** When `result` is non-null:

| Field | Meaning |
|---|---|
| `written`, `skipped`, `failed` | table counts |
| `ran` | 1 if the engine ran |
| `alreadyRunning` | 1 if another compile was already running |
| `launchParamsMissing` | 1 if the session's game and mod paths are unavailable |
| `noTargetMod` | 1 if there is no target, i.e. the active-mod form was used with no active mod |

**Return and message.** The first matching row decides:

| Condition | Return | Error buffer |
|---|---|---|
| `alreadyRunning` | false | `BIN compilation is already running.` |
| `launchParamsMissing` | false | `Unable to compile BIN files: launch params are not available.` |
| `noTargetMod` | false | `Unable to compile BIN files: target mod folder is not available.` |
| `failed > 0` | false | `BIN compilation completed with failed table writes.` |
| otherwise | `ran` | empty |

**Side effects.**

- BIN files are written under the archive's `data/global/excel/`.
- While a compile is partial, the marker `d2rloader/bincompile.incomplete` exists. It holds
  `D2RLoader BIN compilation is incomplete. Recompile the complete BIN set.` followed by LF. It is
  removed after a complete compile.
- The log label for this entry point is `Console mod BIN compilation`.

### 2.11 `PackModMpq` (ordinal 12)

Packs a folder-style mod archive into a single MPQ file.

**Request** (`PackMpqRequest`; a null `request` means all defaults):

- `modName`: null or empty means the active mod; otherwise it must pass rule M.
- `flags`:
  - `PackMpqNoListfile` (1) leaves out `(listfile)`.
  - `PackMpqIncludeExcelTxt` (2) also packs `data/global/excel/*.txt`, which is skipped by default.
  - All other bits are ignored.

**Errors** (each returns false):

| Case | Message |
|---|---|
| Active-mod form, no active mod | `No active mod is loaded; launch with -mod <name> before packing MPQ files.` |
| Active mod is not folder-style | `The active mod is not a folder-style MPQ; only folder-style MPQ mods can be packed.` |
| Named target is `Packed` | `The target mod is a packed MPQ; only folder-style MPQ mods can be packed.` |
| Named target is `Missing`, `FolderMissingModinfo` or `Unresolvable` | same messages as 2.10 |
| Output path exists and is not a regular file | `The MPQ output path exists and is not a regular file.` |
| Output path cannot be inspected | `Unable to inspect the MPQ output path` |
| File I/O failure | `File operation failed` |
| Exception | `MPQ packing failed with an unexpected exception.` |

**Output.**

- The output is `<mods>\X\X.packed.mpq`. It is built in a temporary file in the same directory and
  then moved into place, so a failure leaves any earlier output intact.
- Every regular file in the folder is added under its path relative to the folder, with `/` as the
  separator. Skipped Excel TXT files are not added.
- `(listfile)` is added unless the request turns it off.

**Result** (`PackMpqResult`; written when non-null, on success and on failure):

| Field | Value |
|---|---|
| `fileCount` | files added |
| `skippedExcelTxt` | Excel TXT files skipped |
| `sourceBytes` | total input bytes |
| `outputBytes` | final archive size |
| `listfile` | 1 if a listfile was written |
| `reserved` | zero |

**Request outputs.**

- `outputPath`: when `data` is non-null and `size > 0`, it receives the output path, truncated to
  `size - 1` wide characters and NUL-terminated. It is set to an empty string when no path was
  produced.
- `error`: rule E.

### 2.12 `IsInGame` (ordinal 13)

Returns true when `game.var.client_session` is non-null **and** its field
`game.field.client_session_active_game` is non-null. In every other case, including an unbound
binding, it returns false.

### 2.13 `ExecuteConsoleCommand` (ordinal 14)

Returns false, with no side effects, when any of these is true:

- ThreadService reports no UI thread yet, or the caller is not on the UI thread;
- `command` is null, empty, or longer than `MaxConsoleCommandLength` (512) bytes;
- `command` is only whitespace (space, TAB, LF, VT, FF, CR);
- the game console is unavailable (`game.fn.get_console`).

Otherwise, for normal commands the compat layer:

1. saves the current value of `game.fn.get_cheats_enabled`;
2. calls `game.fn.set_cheats_enabled(1)`;
3. calls `ol_console_execute` with the console handle and the line, which runs the 2.4 dispatch
   contract as the local console;
4. calls `game.fn.set_cheats_enabled(saved)`, even if step 3 throws;
5. returns true.

**Exception for unoverridden built-in `debug_mode`.** When the leading token (ASCII
case-insensitive) is `debug_mode` and no registered command or cvar overrides that name,
`ExecuteConsoleCommand` skips the temporary `get_cheats_enabled` / `set_cheats_enabled`
save/enable/restore wrapper and dispatches directly so that `debug_mode on` / `off` / toggle
persists its `set_cheats_enabled` update and `status` / invalid arguments leave cheats untouched.

A true result means the line was dispatched. The command's own result does not affect the return
value. Host, operator and active-mod rules still apply inside dispatch.

**Built-in `debug_mode` command.** When no registered command or cvar overrides `debug_mode`, the
console dispatcher handles `debug_mode [on|off|true|false|1|0|status]` through the shared
`ol::cr::debug_mode::handle_command(...)` helper (sharing the same `ol_cr_seam` feature-allowed
and mod-disabled state as `ol_cr_session_handle_debug_mode_command()`, `noname.md` §11.2). An
embedding host may expose `ol_cr_session_handle_debug_mode_command()` or `ExecuteConsoleCommand`
to a developer console or chat UI. With no arguments it toggles runtime debug mode;
`on`/`true`/`1` enables it (revealing the debug menu bar and enabling cheats), `off`/`false`/`0`
disables it (hiding debug UI, clearing debug toggles, and disabling cheats), and `status` prints
the current state. By default (`[core] debug_mode = true`, no CLI flags), the feature is allowed
and starts OFF at boot so the player can toggle it on demand in-game. Enabling debug mode is
refused with `OL_CR_DEBUG_MODE_REFUSED_BY_MOD` when the active mod ships
`data/global/.DISABLE_DEBUG` (`g_state.config.debug_marker_present`,
`ol_cr_debug_mode_is_mod_disabled()`, or `core.debug.mod_disabled_debug()`), and with
`OL_CR_DEBUG_MODE_REFUSED_BY_POLICY` when the optional host-provided policy callback
`core.debug.policy_disabled_debug()` returns true or `-no_debug_mode` / `--no-debug-mode` or
`[core] debug_mode = false` disables the feature (`!ol_cr_debug_mode_is_feature_allowed()`).
Because `ExecuteConsoleCommand` skips the temporary cheat-flag save/restore wrapper for an
unoverridden built-in `debug_mode` command, `debug_mode on` / `off` / toggle persists both
`game.var.debug_disabled` and `set_cheats_enabled`, while `status` and invalid arguments leave
cheats untouched.

### 2.14 `PrepareHostEnvironment` (ordinal 15)

Used by dedicated-server plugins. It captures the host environment manifest once and freezes it.

1. If a frozen manifest already exists, return true and keep it.
2. If a game session has already started, return false with `The dedicated-server environment must
   be prepared before starting a game session.`
3. Build the manifest through `ol_net_prepare_host_manifest`. The manifest holds:
   - **The local fingerprint.** This is a content digest of the active gameplay data banks and of
     the shared plugins and patches that take part in a multiplayer session. It **never** includes
     hardware, volume, licence or account identity, and no machine, user or install identifier of
     any kind.
   - The inventory of shared plugins: id, name and version.
   - The digest of every gameplay bank.
   - The item-stat schemas.
   - The data the TCP/IP admission handshake (group 10) exchanges.

   If an item-stat schema is unavailable, log `One or more ItemStatCost schemas are unavailable;
   those banks will be admitted as unverified.` and continue.
4. Store the manifest as the frozen, process-wide manifest under a lock. If two calls race, the
   first stored manifest wins and both calls return true.
5. If the build fails, return false with the build's message, or with `The host environment
   manifest could not be prepared.` when the build gave none. An exception gives `Preparing the host
   environment manifest failed unexpectedly.`

This export does no network I/O. It registers nothing with any game browser, lobby or directory
service, and an implementation must not add either. Errors follow rule E.

---

## 3. Game reimplementation exports (ordinals 2000–2007)

- Each export tolerates null arguments only. A non-null argument must be a matching live game
  object, and the caller must be inside a game callback.
- Every game access goes through the section 5 bindings.
- "Unit kind" means `game.field.unit_kind`, compared with the `game.const.unit_kind_*` constants.
  A *player* is a unit of kind `game.const.unit_kind_player`; a *monster* is a unit of kind
  `game.const.unit_kind_monster`.
- "Player class" means `game.field.unit_player_class` of a player unit.
- "Item record" means `game.fn.get_item_record(game.field.unit_game_version,
  game.field.unit_class_id)` for an item unit.
- "Item-type record" means `game.fn.get_item_type_record(item)`.

### 3.1 `GetLevelIdFromUnit` (ordinal 2000)

1. If `unit` is null, return 0.
2. Find the unit's room:
   - for kinds in `game.const.unit_kinds_static_path`: `game.field.unit_path`, then
     `game.field.static_path_room`;
   - for every other kind: `game.field.unit_path`, then `game.field.dynamic_path_room`.

   The unit kind is 32-bit.
3. Follow room → `game.field.room_detail` → `game.field.room_detail_level` →
   `game.field.level_id`.
4. Return the level id. Any null link along the way returns 0.

### 3.2 `GetLevelIdFromRoomContext` (ordinal 2001)

If `roomContext` is null, return 0. Otherwise treat `roomContext` as the room and follow the 3.1
step 3 chain. Any null link returns 0.

### 3.3 `GetItemHandednessForUnit` (ordinal 2002)

Returns `ItemHandednessOneHanded` (1), `ItemHandednessTwoHanded` (2) or `ItemHandednessOneOrTwoHand`
(3).

1. If `item` is null or is not of kind `game.const.unit_kind_item`, return 1.
2. If the item has no item record, return 1.
3. If `unit` is non-null and of kind `game.const.unit_kind_player`:
   1. **CharStats off-hand class.** This case applies when all of these hold:
      - the player class is `game.const.class_charstats_offhand`;
      - `game.field.item_record_two_handed` is set;
      - `game.fn.item_is_type(item, game.const.itemtype_charstats_offhand)` is true.

      Return 2 when `policy = 0` (`ItemHandednessUseCharStatsPolicy`) and the class's
      `damageAsOneHanded` column is 0; otherwise return 1.
   2. **One-or-two-hand class.** If the player class is `game.const.class_one_or_two_hand` and
      `game.field.item_record_one_or_two_handed` is set, return 3.
4. Return 2 if `game.field.item_record_two_handed` is set, otherwise 1.

Unit kinds and player classes are 32-bit, the game version and the two item-record flags are bytes.
If a binding this export needs is unbound, it returns 1 and reads nothing.

**CharStats columns.** `TwoHandedOffHandRestrictItemType` and `TwoHandedDamageAsOneHanded` are in
the CharStats data, but the game's own CharStats rows do not carry them and are never read for them.
They are the rows captured when the table loads (tables.md §2.2), found by the unit's game version and
player class. With no captured row, `damageAsOneHanded` counts as 0 and there is no off-hand
restriction. Stock CharStats data carries both columns, so on stock data the rule applies to the
class whose row names a restriction type.

A mod's custom-table override of these two columns is not read yet.

### 3.4 `CanEquipItemPair` (ordinal 2003)

**Inputs.**

- `unit` is the wearer. It may be null; then no class, CharStats or monster rule applies.
- `first` and `second` are the two items.
- `bodyLocation` is the slot being equipped.
- Only bit 0 of `flags` (`CanEquipItemPairEnforceCharStatsOffHandRestriction`) has meaning.

A *weapon* is an item for which `game.fn.item_is_type(item, game.const.itemtype_weapon)` is true. A
*hand slot* is a `bodyLocation` in `game.const.body_locations_hands`, the set of four hand slots:
right, left and their alternates.

The rules are applied in order; the first rule that returns decides. When rule 1 does not apply and
any binding of this export or of `GetItemHandednessForUnit` is unbound, return false.

An item's *item-type row* is row `game.fn.item_get_type_id(item)` of the table at
`game.field.tables.item_types.rows` (`.count` rows of `game.const.item_type_row_stride` bytes) in
`game.fn.get_data_tables(version of the item)`. An item has no row when it is not an item unit, its
type id is negative or past the count, or there is no table.

1. **Missing item.** `first` or `second` is null → true.
2. **Launcher and ammunition.** For (a, b) = (first, second), then (second, first): if a's item-type
   row has an ammunition type `T = game.field.itemtype_record_ammo_type` (16-bit, not 0) and
   `game.fn.item_is_type(b, T)` is true → true.
3. **Ammunition without its launcher.** If the item-type row of `first` or of `second` has a non-zero
   16-bit `game.field.itemtype_record_launcher_type` → false.
4. **Two-handed.** If `GetItemHandednessForUnit(unit, first, 1) = 2` or
   `GetItemHandednessForUnit(unit, second, 1) = 2` → false.
5. **CharStats off-hand rule.** Applies only when `flags & 1` is set, `unit` is a player, and the
   player class is `game.const.class_charstats_offhand`.
   1. If both items are weapons → false.
   2. If exactly one is a weapon, call it W and call the other O. If
      `GetItemHandednessForUnit(unit, W, 0) = 2`, let `V` be the item type whose
      `game.field.itemtype_record_code` equals the class's captured restriction code, in the item-type
      table of the unit's game version. No captured row, a blank code, or a code that names no item
      type gives no restriction. If `V` is not 0 and `game.fn.item_is_type(O, V)` is
      false → false.
   3. Otherwise continue to rule 6.
6. **Weapon pairing outside dual wield.** If not both items are weapons, or `bodyLocation` is not a
   hand slot → return whether at least one of the two is a weapon. So a weapon plus a non-weapon is
   true, and two non-weapons (for example two shields) are false.
7. **Dual wield.** Both items are weapons and `bodyLocation` is a hand slot.
   - `unit` null → false.
   - Player of class `game.const.class_dual_wield_any` → true.
   - Player of class `game.const.class_dual_wield_same_type` → whether both items are of type
     `game.const.itemtype_dual_wield_same`.
   - Any other player class → false.
   - Monster: if its class id is negative → false. Let R =
     `game.fn.get_monstats_record(version, classId)`; if R is null → false. Let P and S be the 16-bit
     `game.field.monster_record_hand_itemtype_primary` and `..._secondary`. Let F be P when
     `bodyLocation` is `game.const.body_loc_right_hand` or `..._right_hand_alt`, otherwise S. If F or
     S is 0xFFFF → false. Otherwise return whether `first` is of type F **and** `second` is of type S.
   - Any other unit kind → false.

### 3.5 `GenerateUnitCastId` (ordinal 2004)

- If `game` is null, return `UINT32_MAX`.
- Otherwise let `c` = `game.field.game_cast_group_counter`. The next value is 1 when `c` equals
  2147483646, and `c + 1` otherwise. Store the next value back into the counter and return it.

### 3.6 `SetUnitCastId` (ordinal 2005)

If `unit` is null, do nothing. Otherwise store `castId` in `game.field.unit_cast_id`.

### 3.7 `TryGetMonumodConstant` (ordinal 2006)

Returns false without writing `out` when any of these is true:

- `gameVersion` is not 1 (Classic), 2 (LoD) or 3 (RotW);
- `out` is null;
- any of the five lookup bindings below is unbound;
- `game.fn.get_data_tables(gameVersion)` returns null;
- `rowId ≥ game.field.data_tables_monumod_row_count`, a 64-bit count;
- the row pointer `game.field.data_tables_monumod_rows` of the tables is null.

Otherwise the row is at `rows + rowId × game.const.monumod_row_stride`. It writes the signed
32-bit `game.field.monumod_row_value` of that row of `monumod.constants` to `*out` and returns
true.

### 3.8 `CastAmplifyDamage` (ordinal 2007)

Applies the retail 3.2 Cursed modifier.

Definitions for this section:

- `gameVersion` is `game.field.game_version` of `game`. It is read once and used in steps 3, 6
  and 7.
- The unit has *monster data* when it is a monster and `D = game.field.unit_monster_data` of
  `unit` is non-null. The monster's flags are `F = game.field.monster_data_flags` of `D`, a
  16-bit value, zero-extended. A monster without monster data is treated like any other unit: the
  normal row is used and no flag is checked.

Steps:

1. If `game` or `unit` is null, return.
2. **Choose the row.** Start with `game.const.monumod_row_amplify_chance`. If the unit has monster
   data:
   - if `F` has any flag in `game.const.monster_flags_no_amplify`, return;
   - if `F` has `game.const.monster_flag_alt_chance` **and** the `BindRules32` rule switch is on
     (`combat.md` §0.1, `bind_rules_32` of the host table `core.combat`), use
     `game.const.monumod_row_amplify_chance_alt` instead. Without the table or the entry the switch
     is off.
3. **Chance.** The chance is the value of the chosen row in `monumod.constants` for `gameVersion`,
   looked up by the rules of 3.7. If 3.7 would return false, the chance is 0. The roll in step 4
   still happens.
4. **Roll.** One step of the unit's 64-bit seed at `game.field.unit.seed` (low word times `game.const.seed_multiplier` plus high word, stored back), then `r = (low word of the new seed) mod 100`. The step is done in our own code; the game has no function for it.
   If `r ≥ chance`, return.
5. **Level.** `unitLevel = game.fn.get_unit_stat(unit, game.const.stat_level, 0)` and
   `L = max(1, trunc(unitLevel / 5) + 1)`.
6. **Skill.** `S = game.fn.get_skill_record(gameVersion, game.const.skill_amplify_damage)`. If `S`
   is null, return.
7. **Radius.** `R = clamp(game.fn.eval_skill_param(gameVersion, unit,
   game.field.skill_record_radius_param of S, game.const.skill_amplify_damage, L), 1, 40)`.
   The radius parameter is a 32-bit field, passed zero-extended.
8. **Apply.** Call `game.fn.apply_curse_in_radius(game, game.const.curse_apply_mode, unit, L, R,
   game.var.curse_apply_context)`.

---

## 4. Mapping onto OpenLoaderCore (informative)

| Exports | Owner of the behaviour | What crosses the boundary |
|---|---|---|
| 2, 7 | OpenLoaderCore session description | nothing game-side |
| 4, 5 | OpenLoaderCore console registry (registered with a null owner) | SDK record fields after compat validation |
| 6, 14 | OpenLoaderCore console registry and sink | the console handle from `game.fn.get_console`; for 14, the cheat flag is saved, set and restored by the compat layer (except for an unoverridden built-in `debug_mode` command) |
| 8, 9, 11, 12 | OpenLoaderCore mod tooling (the BIN engine is group 06's; the MPQ writer is OpenLoaderCore's own or a vendored library under a compatible licence) | paths and option flags |
| 15 | OpenLoaderCore TCP/IP handshake manifest builder | nothing game-side; the result is frozen |
| 1, 3, 13, 2000–2007 | compat layer only | `game.*` bindings; for 2007 also the `bind_rules_32` entry of `core.combat` |

## 5. Binding registry entries

| Name | Kind | Meaning |
|---|---|---|
| `game.var.debug_disabled` | variable | the game's "debug features disabled" flag |
| `core.debug.mod_disabled_debug` | function (optional) | returns true when the active mod ships `data/global/.DISABLE_DEBUG` |
| `core.debug.policy_disabled_debug` | function (optional) | optional host-provided policy callback; returns true when host policy disables debug mode |
| `game.var.client_session` | variable | the client session object, or null |
| `game.field.client_session_active_game` | field | the session's active game, or null |
| `game.fn.get_console` | function | returns the game console, or null |
| `game.fn.get_cheats_enabled` | function | reads the cheat flag |
| `game.fn.set_cheats_enabled` | function | writes the cheat flag |
| `game.field.unit_kind` | field | the unit's kind |
| `game.const.unit_kind_player` | constant | unit kind: player |
| `game.const.unit_kind_monster` | constant | unit kind: monster |
| `game.const.unit_kind_item` | constant | unit kind: item |
| `game.const.unit_kinds_static_path` | constant | the unit kinds that use a static path (object, item, warp tile) |
| `game.field.unit_path` | field | the unit's path |
| `game.field.static_path_room` | field | room of a static path |
| `game.field.dynamic_path_room` | field | room of a dynamic path |
| `game.field.room_detail` | field | room → room detail |
| `game.field.room_detail_level` | field | room detail → level |
| `game.field.level_id` | field | level → level id |
| `game.field.unit_game_version` | field | the unit's game version |
| `game.field.unit_class_id` | field | the unit's class id |
| `game.field.unit_player_class` | field | a player unit's class |
| `game.fn.get_item_record` | function | item record lookup |
| `game.fn.item_get_type_id` | function | an item's item-type id, negative for none |
| `game.field.tables.item_types.rows` | field | data tables: the item-type rows |
| `game.field.tables.item_types.count` | field | data tables: the item-type row count (64-bit) |
| `game.const.item_type_row_stride` | constant | bytes per item-type row |
| `game.field.item_record_two_handed` | field | item record: two-handed flag |
| `game.field.item_record_one_or_two_handed` | field | item record: one-or-two-handed flag |
| `game.field.itemtype_record_ammo_type` | field | item-type record: the ammunition type a launcher fires |
| `game.field.itemtype_record_launcher_type` | field | item-type record: the launcher type an ammunition needs |
| `game.field.itemtype_record_code` | field | item-type record: its four-character code |
| `game.fn.item_is_type` | function | item type test |
| `game.const.itemtype_weapon` | constant | the weapon item type |
| `game.const.itemtype_charstats_offhand` | constant | the item type covered by the CharStats off-hand rule |
| `game.const.itemtype_dual_wield_same` | constant | the item type that may only be dual-wielded in pairs |
| `game.const.body_locations_hands` | constant | the four hand body locations |
| `game.const.class_one_or_two_hand` | constant | the class for which one-or-two-handed items count as 3 |
| `game.const.class_charstats_offhand` | constant | the class governed by the CharStats off-hand rule |
| `game.const.class_dual_wield_any` | constant | the class that may dual-wield any one-handed weapons |
| `game.const.class_dual_wield_same_type` | constant | the class that may dual-wield only `itemtype_dual_wield_same` pairs |
| `game.fn.get_monstats_record` | function | the monster record for a game version and class |
| `game.const.body_loc_right_hand`, `game.const.body_loc_right_hand_alt` | constant | the right-hand body locations |
| `game.field.monster_record_hand_itemtype_primary` | field | monster record: the item type for the primary hand |
| `game.field.monster_record_hand_itemtype_secondary` | field | monster record: the item type for the secondary hand |
| `game.field.game_cast_group_counter` | field | the game's cast-group counter |
| `game.field.unit_cast_id` | field | the unit's cast id |
| `game.fn.get_data_tables` | function | the data tables for a game version |
| `game.field.data_tables_monumod_row_count` | field | data tables: the `monumod.constants` row count (64-bit) |
| `game.field.data_tables_monumod_rows` | field | data tables: the pointer to the `monumod.constants` rows |
| `game.const.monumod_row_stride` | constant | bytes per `monumod.constants` row |
| `game.field.monumod_row_value` | field | a `monumod.constants` row's value |
| `game.const.monumod_row_amplify_chance` | constant | the normal amplify-chance row |
| `game.const.monumod_row_amplify_chance_alt` | constant | the alternate amplify-chance row |
| `game.field.game_version` | field | the game's version (1 Classic, 2 LoD, 3 RotW) |
| `game.field.unit_monster_data` | field | a monster unit's monster data, or null |
| `game.field.monster_data_flags` | field | monster data: the monster's type flags |
| `game.const.monster_flags_no_amplify` | constant | monster flags that block the modifier |
| `game.const.monster_flag_alt_chance` | constant | the monster flag that selects the alternate row |
| `core.combat` | variable | the host's combat table; its `bind_rules_32` entry selects the alternate row |
| `game.field.unit.seed`, `game.const.seed_multiplier` | field, constant | the unit's seed and the step multiplier |
| `game.fn.get_unit_stat` | function | unit stat read |
| `game.const.stat_level` | constant | the level stat |
| `game.fn.get_skill_record` | function | skill record lookup |
| `game.const.skill_amplify_damage` | constant | the Amplify Damage skill |
| `game.field.skill_record_radius_param` | field | skill record: the radius parameter |
| `game.fn.eval_skill_param` | function | evaluates a skill parameter at a level |
| `game.fn.apply_curse_in_radius` | function | applies a curse in a radius |
| `game.const.curse_apply_mode` | constant | the curse application mode |
| `game.var.curse_apply_context` | variable | the curse application context |

## 6. Synthetic behaviour test vectors

The inputs are synthetic only: fake objects built through the registry, temporary directories, and
literal strings. Not a single game, archive or image byte is used.

| ID | Export | Input | Expected |
|---|---|---|---|
| V-1-1 | `Version` | two calls | same non-null pointer; text `1.3.1-beta` |
| V-2-1 | `HasActiveMod` | session without `-mod` | false |
| V-2-2 | `HasActiveMod` | session `-mod testmod` | true |
| V-3-1 | `IsDebugModeEnabled` | no marker; flag 0 | true |
| V-3-2 | `IsDebugModeEnabled` | no marker; flag 1 | false |
| V-3-3 | `IsDebugModeEnabled` | marker present; flag 0 | false |
| V-3-4 | `IsDebugModeEnabled` | binding unbound | false |
| V-4-1 | `RegisterCommand` | null | false |
| V-4-2 | `RegisterCommand` | `structSize` 39, otherwise valid | false |
| V-4-3 | `RegisterCommand` | `structSize` 40, name `Hello`, callback set | true; `hello` and `HELLO` both reach the callback |
| V-4-4 | `RegisterCommand` | same name registered twice | second call false |
| V-4-5 | `RegisterCommand` | name of 64 `a` | true |
| V-4-6 | `RegisterCommand` | name of 65 `a` | false |
| V-4-7 | `RegisterCommand` | name `a b` | false |
| V-4-8 | `RegisterCommand` | `structSize` 72, aliases `x, y` | true; `x` and `y` dispatch to it |
| V-4-9 | `RegisterCommand` | aliases include its own name | false |
| V-4-10 | `RegisterCommand` | `structSize` 72, scope 7, access 9 | true; stored as `LocalOnly`, `Any` |
| V-4-11 | dispatch | line `  Hello  a b  ` for V-4-3 | callback gets `input` `Hello  a b` (length 10), `name` `Hello` (length 5), `args` `a b` (length 3), `structSize` 48 |
| V-4-12 | dispatch | callback returns `InvalidArguments` | `Error` line `Invalid arguments for hello` |
| V-4-13 | dispatch | callback throws | line `Command hello misbehaved; recovered from an unhandled exception.` |
| V-5-1 | `RegisterCVar` | `structSize` 55 | false |
| V-5-2 | `RegisterCVar` | Bool, default `true` | true |
| V-5-3 | `RegisterCVar` | Bool, default `True` | false |
| V-5-4 | `RegisterCVar` | Int, default ` 42 ` | true |
| V-5-5 | `RegisterCVar` | Int, default `4x` | false |
| V-5-6 | `RegisterCVar` | Int, default `9999999999` | false |
| V-5-7 | `RegisterCVar` | Float, default `1.5` | true |
| V-5-8 | `RegisterCVar` | type 4 | false |
| V-5-9 | `RegisterCVar` | name of a registered command | false |
| V-5-10 | `RegisterCVar` | the same non-core name twice, defaults `1` then `2` | both true; current value `2` |
| V-5-11 | `RegisterCVar` | name of a core-owned cvar | false |
| V-5-12 | cvar change | Int cvar `speed` = `1`, callback set; line `speed 5` | callback `value` `5`; context `input` `speed 5`, `name` `speed`, `args` `5`, `currentValue` `1`; `Handled` → value `5`; other result → value `1` |
| V-5-13 | cvar change | Int cvar, line `speed abc` | `Invalid value for speed`; callback not called |
| V-6-1 | `WriteConsoleMessage` | `a\nb`, `Output` | two entries, `a` and `b` |
| V-6-2 | `WriteConsoleMessage` | empty string | no entry |
| V-6-3 | `WriteConsoleMessage` | `x`, kind 9 | one `Output` entry |
| V-7-1 | `GetModBuildVersion` | no active mod | 0 |
| V-7-2 | `GetModBuildVersion` | launch description carries 12345 | 12345 |
| V-8-1 | `InitModIntegration` | null name, no active mod, buffer 64 | false; `No active mod is loaded.` |
| V-8-2 | `InitModIntegration` | name `..` | false; `The mod name cannot be . or ...` |
| V-8-3 | `InitModIntegration` | name `a:b` | false; invalid-character message |
| V-8-4 | `InitModIntegration` | new name `m1`, empty temp mods root | true; `m1/m1.mpq/modinfo.json` equals the 2.8 template for `m1`; all five layout directories exist; `metadata.json` equals the 2.8 template for `m1`; buffer empty |
| V-8-5 | `InitModIntegration` | `m1` exists as a file | false; `A non-folder item already exists with that mod name.` |
| V-8-6 | `InitModIntegration` | buffer size 8, any failure | first 7 bytes of the message, then NUL |
| V-8-7 | `InitModIntegration` | after V-8-4, `README.txt` replaced with `custom`; call again | true; `README.txt` still `custom` |
| V-8-8 | `InitModIntegration` | `metadata.json` is `{"schemaVersion": 2}` | false; `Unsupported d2rloader/metadata.json schemaVersion 2` |
| V-8-9 | `InitModIntegration` | `metadata.json` is `{}` | false; `d2rloader/metadata.json is missing schemaVersion.` |
| V-9-1 | `UpdateModIntegration` | mod folder without `d2rloader` | false; `... Run d2rl init first.` |
| V-9-2 | `UpdateModIntegration` | after V-8-4, `logs` deleted | true; `logs` recreated |
| V-11-1 | `CompileModBins` | named mod with a packed archive | false; packed-MPQ message; `result` all zero |
| V-11-2 | `CompileModBins` | call while the guard is held (test hook) | false; `alreadyRunning` 1; `BIN compilation is already running.` |
| V-11-3 | `CompileModBins` | null name, no active mod | false; `noTargetMod` 1; target-folder message |
| V-12-1 | `PackModMpq` | named folder mod with 2 files, flags 0 | true; output `<mods>/X/X.packed.mpq`; `fileCount` 2; `listfile` 1 |
| V-12-2 | `PackModMpq` | folder has `data/global/excel/a.txt` + 1 other file, flags 0 | `skippedExcelTxt` 1; `fileCount` 1 |
| V-12-3 | `PackModMpq` | as V-12-2, flags 2 | `skippedExcelTxt` 0; `fileCount` 2 |
| V-12-4 | `PackModMpq` | flags 1 | `listfile` 0 |
| V-12-5 | `PackModMpq` | `X.packed.mpq` is a directory | false; `The MPQ output path exists and is not a regular file.` |
| V-12-6 | `PackModMpq` | `outputPath` size 4 | 3 wide characters, then NUL |
| V-13-1 | `IsInGame` | session null | false |
| V-13-2 | `IsInGame` | session set, active game null | false |
| V-13-3 | `IsInGame` | session and active game set | true |
| V-14-1 | `ExecuteConsoleCommand` | caller not on the ThreadService UI thread | false; cheat flag unchanged |
| V-14-2 | `ExecuteConsoleCommand` | 513-byte command on the UI thread | false |
| V-14-3 | `ExecuteConsoleCommand` | three spaces on the UI thread | false |
| V-14-4 | `ExecuteConsoleCommand` | `hello` (V-4-3) on the UI thread, cheat flag 0, callback returns `Handled` | true; the callback sees flag 1; flag 0 afterwards |
| V-14-5 | `ExecuteConsoleCommand` | as V-14-4, callback returns `Failed` | true; flag 0 afterwards |
| V-15-1 | `PrepareHostEnvironment` | fresh session, before any game | true; buffer empty |
| V-15-2 | `PrepareHostEnvironment` | second call | true; same manifest identity |
| V-15-3 | `PrepareHostEnvironment` | first call after a game started | false; `The dedicated-server environment must be prepared before starting a game session.` |
| V-15-4 | `PrepareHostEnvironment` | any call | no socket opened (network spy); the manifest holds no host name, user name, volume or hardware identifier (identity spy) |
| V-2000-1 | `GetLevelIdFromUnit` | null | 0 |
| V-2000-2 | `GetLevelIdFromUnit` | fake monster; dynamic path → room → detail → level id 7 | 7 |
| V-2000-3 | `GetLevelIdFromUnit` | fake item; static path chain → level id 9 | 9 |
| V-2000-4 | `GetLevelIdFromUnit` | fake monster with a null room | 0 |
| V-2001-1 | `GetLevelIdFromRoomContext` | fake room → level id 5 | 5 |
| V-2002-1 | `GetItemHandednessForUnit` | null item | 1 |
| V-2002-2 | `GetItemHandednessForUnit` | non-player unit; record two-handed | 2 |
| V-2002-3 | `GetItemHandednessForUnit` | one-or-two-hand class player; record one-or-two-handed | 3 |
| V-2002-4 | `GetItemHandednessForUnit` | CharStats off-hand class player; two-handed item of the off-hand type; `damageAsOneHanded` 0; policy 0 / 1 | 2 / 1 |
| V-2003-1 | `CanEquipItemPair` | `second` null | true |
| V-2003-2 | `CanEquipItemPair` | launcher whose ammo type is A, plus an item of type A | true (rule 2) |
| V-2003-3 | `CanEquipItemPair` | an ammunition item (launcher type set) plus a shield, either order | false (rule 3) |
| V-2003-4 | `CanEquipItemPair` | a two-handed weapon plus a shield | false (rule 4) |
| V-2003-5 | `CanEquipItemPair` | CharStats off-hand class, flags 1, two weapons | false (rule 5.1) |
| V-2003-6 | `CanEquipItemPair` | CharStats off-hand class, flags 1, two-handed-by-CharStats weapon plus an off-hand item not of the type its CharStats code names | false (rule 5.2) |
| V-2003-7 | `CanEquipItemPair` | as V-2003-6, off-hand item of type V | true (rule 6) |
| V-2003-8 | `CanEquipItemPair` | as V-2003-6, flags 0 | true (rule 6) |
| V-2003-9 | `CanEquipItemPair` | one-handed weapon plus shield, hand slot | true (rule 6) |
| V-2003-10 | `CanEquipItemPair` | two shields, hand slot | false (rule 6) |
| V-2003-11 | `CanEquipItemPair` | two one-handed weapons, non-hand slot | true (rule 6) |
| V-2003-12 | `CanEquipItemPair` | two one-handed weapons, hand slot, `dual_wield_any` class | true (rule 7) |
| V-2003-13 | `CanEquipItemPair` | two `itemtype_dual_wield_same` weapons, hand slot, `dual_wield_same_type` class | true (rule 7) |
| V-2003-14 | `CanEquipItemPair` | as V-2003-13, second weapon of another type | false (rule 7) |
| V-2003-15 | `CanEquipItemPair` | two one-handed weapons, hand slot, any other class | false (rule 7) |
| V-2003-16 | `CanEquipItemPair` | two one-handed weapons, hand slot, unit null | false (rule 7) |
| V-2003-17 | `CanEquipItemPair` | monster whose record names types P and S; right hand, first of P, second of S / left hand, same items | true / false (rule 7) |
| V-2003-18 | `CanEquipItemPair` | a needed binding unbound, two items / `second` null | false / true |
| V-2003-19 | `CanEquipItemPair` | as V-2003-6, no captured CharStats row | true (rule 6) |
| V-2003-20 | `CanEquipItemPair` | as V-2003-6, code blank, empty or naming no item type | true (rule 6) |
| V-2004-1 | `GenerateUnitCastId` | null | `UINT32_MAX` |
| V-2004-2 | `GenerateUnitCastId` | counter 5 | returns 6; counter 6 |
| V-2004-3 | `GenerateUnitCastId` | counter 2147483646 | returns 1; counter 1 |
| V-2005-1 | `SetUnitCastId` | null unit | no fault |
| V-2005-2 | `SetUnitCastId` | fake unit, 77 | unit cast id 77 |
| V-2006-1 | `TryGetMonumodConstant` | version 0 | false; `out` untouched |
| V-2006-2 | `TryGetMonumodConstant` | version 4 | false |
| V-2006-3 | `TryGetMonumodConstant` | version 2; fake 3-row table (10, -20, 30); row 1 | true; `out` -20 |
| V-2006-4 | `TryGetMonumodConstant` | same table, row 3 | false |
| V-2006-5 | `TryGetMonumodConstant` | `out` null | false |
| V-2006-6 | `TryGetMonumodConstant` | row count 2^32; row 0 | true (the count is 64-bit) |
| V-2006-7 | `TryGetMonumodConstant` | null row pointer, or a lookup binding unbound | false |
| V-2007-1 | `CastAmplifyDamage` | null game | no `apply_curse_in_radius` call |
| V-2007-2 | `CastAmplifyDamage` | fake monster with a no-amplify flag | no call |
| V-2007-3 | `CastAmplifyDamage` | normal row value 100; roll stub returns 99; unit level 12; radius stub returns 55 | one call with L 3 and R 40 |
| V-2007-4 | `CastAmplifyDamage` | normal row value 0 | no call; seed advanced once |
| V-2007-5 | `CastAmplifyDamage` | fake monster whose monster-data flags hold `monster_flag_alt_chance`; `bind_rules_32` true; alt row 100; normal row 0 | one call (alt row used) |
| V-2007-6 | `CastAmplifyDamage` | as V-2007-5, `bind_rules_32` false, or no `core.combat`, or no entry | no call (normal row used) |
| V-2007-7 | `CastAmplifyDamage` | fake monster with null monster data; normal row 100 | one call (no flag check) |
| V-2007-8 | `CastAmplifyDamage` | `game_version` 2; normal row 100 only in the version-2 table | one call; the skill lookup and parameter evaluation receive version 2 |

## 7. Out of scope

- Plugin-owned registration and cleanup through `PluginContext`.
- The console renderer, colours and help text (group 12).
- The BIN compile engine (group 06).
- The TCP/IP wire and handshake (group 10).
- Game-browser or directory registration and update checks. They are never specified here and must
  never be added.
- Nothing in this group involves sign-in, licensing or DRM, and none may be added.
