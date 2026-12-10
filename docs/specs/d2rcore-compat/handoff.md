# D2RCore compatibility spec — group 01: Launcher handoff

Scope: the 3 exports of the D2RCore 1.3.1-beta launcher handoff group.
Implementation directory: `compat/d2rcore/handoff/` inside `OpenLoaderCompatCore.dll`.

## 0. Conventions

- **Interface facts.** Names, ordinals, calling conventions, signatures and return types come from
  the export table of D2RCore.dll 1.3.1-beta.
- **Normative text.** Every rule in this document is normative.
- **Game-side dependencies** are named only through the binding registry, using neutral names:
  `game.fn.<name>` for a game function, `game.var.<name>` for a game global, `game.field.<name>` for
  a field of a game object, and `game.const.<name>` for a game-defined constant. The host fills each
  binding from its own manifest. When a binding an export needs is missing, the export takes its
  documented "unavailable" path. Section 4 lists every binding.
- **Platform**: x64 Windows only. All three exports use the Microsoft x64 calling convention.
- **Exceptions**: no C++ exception leaves any export. Each export catches everything and returns its
  documented failure value.
- **Thread safety**: `D2RCore_PrepareGame` and `D2RCore_InitializeGame` are each called exactly once
  by the launcher, on the launcher's thread, before the game entry point runs. Neither is re-entrant.
  `D2RCore_InitializeNgxD3D12` is called by the game after `D2RCore_InitializeGame` returns.

### 0.1 Layering

- **The compat layer** (`compat/d2rcore/handoff/`) owns every `game.*` binding in this group. Where
  an export's behaviour depends on game state, the compat layer reads the bindings. OpenLoaderCore
  never reads a `game.*` binding itself.
- **Host services.** The compat layer receives host services (logging, post-to-game-thread, VFS
  read) through the host-attach API. It logs through that sink and falls back to `stderr`.

### 0.2 Scope exclusions

The following behaviours are **out of scope** for this specification and for any open implementation.  They are listed here so the boundary is unambiguous.

- **Authentication.** Any runtime-info authentication, signature check, licence check, DRM
  interaction, Battle.net login, volume-serial access or self-packer behaviour.  An open
  implementation does not perform any of these; `D2RCore_InitializeGame` succeeds locally without
  requiring an authenticated runtime record.
- **The game image startup stub and header scrubber.**  The game image may contain a startup stub
  that runs before the core's exports are called.  That stub is not part of this group and is never
  reproduced.

---

## 1. Export table

| Ord | Name | Convention | Signature | Called by |
|---|---|---|---|---|
| 2040 | `D2RCore_InitializeGame` | x64 | `int32_t(void)` | launcher (by name) |
| 2041 | `D2RCore_InitializeNgxD3D12` | x64 | `int32_t(void*, void*, void*, void*, int32_t)` | game image (by name, game-logic import) |
| 2042 | `D2RCore_PrepareGame` | x64 | `int32_t(void* gameBase, uint64_t imageSize, const wchar_t* gamePath, uint32_t tlsDirRva)` | launcher (by name) |

- All 3 are exported **by name at the listed ordinal**.
- Each returns nonzero (1) on success and zero on failure.
- The launcher resolves both handoff exports by name through `GetProcAddress` on a
  `GetModuleHandleW(L"D2RCore.dll")` handle.  The game image imports `D2RCore_InitializeNgxD3D12`
  by name through the game-logic import descriptor.

---

## 2. Export specifications

### 2.1 `D2RCore_PrepareGame` (ordinal 2042)

**Purpose.** Validates a mapped PE64 game image, records its location, and checks that the
game image's static TLS index already has a block on the calling thread.

**Parameters.**

| Parameter | Type | Description |
|---|---|---|
| `gameBase` | `void*` | base address of the mapped game image |
| `imageSize` | `uint64_t` | byte size of the mapped image |
| `gamePath` | `const wchar_t*` | NUL-terminated UTF-16 path to the game executable |
| `tlsDirRva` | `uint32_t` | RVA of the game image's TLS directory entry |

**Preconditions (all checked; any failure returns 0).**

| Check | Error |
|---|---|
| `gameBase` is non-null | invalid arguments |
| `gamePath` is non-null | invalid arguments |
| `imageSize >= 64` | invalid arguments |
| not already prepared (this export was not called before) | already prepared |
| `tlsDirRva != 0` | null TLS directory RVA |

**PE validation (all checked; any failure returns 0).**

1. The first two bytes at `gameBase` are `MZ` (the DOS signature).
2. The `e_lfanew` field plus the size of a PE64 NT headers structure fits within `imageSize`.
3. The NT signature at `gameBase + e_lfanew` is `PE\0\0`.
4. The optional header magic is PE32+ (64-bit).
5. The number of data directories is 16.

**TLS validation (checked; failure returns 0).**

6. `tlsDirRva + sizeof(IMAGE_TLS_DIRECTORY64)` fits within `imageSize`.
7. The TLS index pointer (`AddressOfIndex`) lies within the mapped image.

**TLS check (checked; failure returns 0).**

8. Never writes the game image's TLS index slot (`*AddressOfIndex`).  The image mapper owns it
   and has already written the static TLS index that carries the image's TLS template; index 0
   is a valid index like any other.
9. When `ol_tls_host.dll` is loaded, the index must equal the index its `ol_tls_host_query`
   export reports.  Otherwise the calling thread must have a static TLS block for that index
   (`TEB->ThreadLocalStoragePointer[*AddressOfIndex]` is non-null), read under SEH so a bad
   index fails instead of faulting.  On failure the export logs the index and returns 0 before
   any game binding runs.

**Game binding.**

10. Run the game-address binders: `game.fn.run_binders(gameBase)`.  This populates the core's
    internal address slots with pointers into the game image.  If the binding function is absent
    from the binding registry, this step is skipped and forwarded exports will not resolve.

**Success.** The export records `gameBase`, `imageSize`, `gamePath` and `tlsDirRva` in the host
state, marks the module as prepared, and returns 1.

**Side effects.**

- Initialises the log sink via the host-provided log service (falling back to
  `<gameDir>/openloader/logs/openloader-compat.log`, where `<gameDir>` is the game directory,
  overridable via `OPENLOADER_GAME_DIR` for tests).
- Logs each validation step and the game image's TLS index.

**Fatal cases.** Any validation failure returns 0 and logs the reason.  The launcher must not call
the game entry point.

### 2.2 `D2RCore_InitializeGame` (ordinal 2040)

**Purpose.** Initialises the loader's subsystems: the plugin host, startup memory patches and the
built-in service providers.

**Signature.** `int32_t(void)` — no parameters.

**Preconditions (all checked; any failure returns 0).**

| Check | Error |
|---|---|
| `PrepareGame` was called and succeeded | PrepareGame was not called |
| not already initialised | already initialised |

**Behaviour.**

1. **Resolve the session's launch description.**
   - **Game directory**: the directory of the host executable, overridable via `D2RCORE_GAME_DIR`.
   - **Active mod**: the value of `-mod` (or `--mod`) in the session's launch command line,
     overridable via `D2RCORE_ACTIVE_MOD`.  When absent, there is no active mod.
   - **Mod and global extension scopes**: both enabled by default.

2. **Construct the Core.**  The `Core` constructor registers the built-in service providers:
   Mutation, Diagnostics, the six runtime services and the six frontend services.  The frontend
   services register only when the game image's PE `TimeDateStamp` matches the expected build
   (`game.const.expected_build_stamp`).

3. **Load startup plugins.**  Run the plugin discovery and load sequence against the global and mod
   plugin directories.  The result is logged: each plugin's status (loaded, rejected, failed,
   skipped, discarded, scope disabled, order entry unmatched) and a summary with counts.

4. **Apply startup memory patches.**  Scan `<gameDir>/d2rloader/patches/` and, when an active mod
   is present, `<gameDir>/mods/<mod>/d2rloader/patches/` for JSON patch recipes.  Each recipe
   specifies operations that write bytes into the prepared game image at process-relative addresses.
   Results are logged per file: operations applied vs. total, and any error.

**Success.** Returns 1.  The module is marked initialised.

**Failure.** Returns 0 when a precondition fails or the plugin host throws an unhandled exception.
Logs the reason.

**Side effects.**

- Writes log entries to the sink established by `PrepareGame`.
- Loads plugin DLLs from the plugin directories.
- Writes bytes into the game image (startup memory patches).

**What this export does NOT do (scope exclusion, section 0.2).**

The open implementation does not check for, read, or require an authenticated runtime-info record.
It does not access volume information, perform any signature or licence check, or contact any remote
service; it loads plugins and startup patches directly.

### 2.3 `D2RCore_InitializeNgxD3D12` (ordinal 2041)

**Purpose.** Is the game's NGX D3D12 initialiser wrapper. The game calls it with the arguments its own wrapper
takes and reads the result as an NVSDK NGX result.

**Signature.** `int32_t(void* a, void* b, void* c, void* info, int32_t flags)`: four pointers and a 32-bit integer.
`info` is an optional 40-byte block (null allowed); `flags` is the NGX version.

**Calling context.** The game's renderer calls it while it sets up DLSS, after `D2RCore_InitializeGame` has returned.

**Behaviour.** The game image has no callable original: its wrapper entry is the call into this export. The export is
the wrapper's body, in this order:

1. `r = game.fn.ngx_init_prepare(b, c, info, flags)`. It loads the NGX runtime and fills the game's initialiser pointers
   (and returns `1` at once when they are all set). When `r != 1`, the export returns `r` unchanged.
2. When `*game.var.ngx_init_ext` is set, build a project block: a copy of the caller's 40 bytes (zeros when `info` is
   null) whose third pointer-sized word is replaced by a pointer to a zero 16-bit value. Return
   `(*game.var.ngx_init_ext)(a, b, c, flags, &block)`.
3. Otherwise, when `info` is non-null, its first word (a pointer) is non-null and the `uint32` after it is above zero (it names a
   project), return the NVSDK out-of-date failure (`OutOfDate`): the plain initialiser cannot take one.
4. Otherwise return `(*game.var.ngx_init)(a, b, c, flags)`; when that pointer is not set, return the NVSDK not-initialised failure (`NotInitialized`).

**Return value.** An NVSDK NGX result. `1` is success. A failure is a code in the NVSDK failure range, the codes whose
top twelve bits are the failure tag (`0xBAD`); the game's `NVSDK_NGX_FAILED` test looks at those bits, so `0` is not a
failure.

**When a binding is missing** (`game.fn.ngx_init_prepare`, `game.var.ngx_init` or `game.var.ngx_init_ext`), the export
logs a message and returns the NVSDK `NotInitialized` failure without calling anything. The game then falls back to its non-NGX rendering path.

**Side effects.** None of its own; the game's routines may load NVIDIA NGX libraries and allocate GPU resources.

---

## 3. Launcher call order

The launcher calls the handoff exports in this fixed order.  Any step that returns 0 is fatal; the
launcher must not proceed.

1. Load `D2RCore.dll` (this module) with `LoadLibraryW`.
2. Resolve `D2RCore_PrepareGame` by name.
3. Resolve `D2RCore_InitializeGame` by name.
4. Call `D2RCore_PrepareGame(gameBase, imageSize, gamePath, tlsDirRva)`.
5. Call `D2RCore_InitializeGame()`.
6. Transfer to the game image's entry point.

The game image calls `D2RCore_InitializeNgxD3D12` later, during its rendering initialisation.

---

## 4. Binding registry entries

| Name | Kind | Meaning |
|---|---|---|
| `game.fn.run_binders` | function | runs the game-address binders against a base address, populating the core's internal address slots with pointers into the game image |
| `game.fn.ngx_init_prepare` | function | the game's NGX runtime loader `int32(void* b, void* c, void* info, int32 flags)`; returns `1` once the initialiser pointers are set |
| `game.var.ngx_init` | variable | the game's pointer to the plain NGX initialiser `int32(void* a, void* b, void* c, int32 flags)` |
| `game.var.ngx_init_ext` | variable | the game's pointer to the NGX initialiser that takes a project block `int32(void* a, void* b, void* c, int32 flags, void* project)`; preferred when set |
| `game.const.expected_build_stamp` | constant | the PE `TimeDateStamp` of the expected game build; the frontend services register only when the prepared image matches |

---

## 5. Synthetic behaviour test vectors

The inputs are synthetic only: fake PE images built in memory, temporary directories and literal
strings.  Not a single game, archive or image byte is used.

| ID | Export | Input | Expected |
|---|---|---|---|
| V-01-1 | `D2RCore_PrepareGame` | null `gameBase` | returns 0 |
| V-01-2 | `D2RCore_PrepareGame` | null `gamePath` | returns 0 |
| V-01-3 | `D2RCore_PrepareGame` | `imageSize` = 32 | returns 0 |
| V-01-4 | `D2RCore_PrepareGame` | valid synthetic PE64 with 16 data dirs, TLS dir at a valid RVA, TLS index pointer inside image | returns 1; a slot holding index 0 keeps 0 |
| V-01-5 | `D2RCore_PrepareGame` | bad DOS signature (`XX` instead of `MZ`) | returns 0 |
| V-01-6 | `D2RCore_PrepareGame` | bad PE signature | returns 0 |
| V-01-7 | `D2RCore_PrepareGame` | PE32 (not PE32+) | returns 0 |
| V-01-8 | `D2RCore_PrepareGame` | 15 data directories | returns 0 |
| V-01-9 | `D2RCore_PrepareGame` | `tlsDirRva` = 0 | returns 0 |
| V-01-10 | `D2RCore_PrepareGame` | TLS index pointer outside image | returns 0 |
| V-01-11 | `D2RCore_PrepareGame` | called twice with valid args | first returns 1, second returns 0 |
| V-01-12 | `D2RCore_PrepareGame` | valid synthetic PE64 whose TLS index slot already holds a non-zero index | returns 1; `*AddressOfIndex` keeps that index |
| V-01-13 | `D2RCore_PrepareGame` | valid synthetic PE64 whose TLS index fails the TLS check, with a game binder registered | returns 0; slot unchanged; binder not run |
| V-02-1 | `D2RCore_InitializeGame` | `PrepareGame` not called | returns 0 |
| V-02-2 | `D2RCore_InitializeGame` | `PrepareGame` succeeded; game dir with one ABI-4 fixture plugin | returns 1; plugin loaded |
| V-02-3 | `D2RCore_InitializeGame` | `PrepareGame` succeeded; called twice | first returns 1, second returns 0 |
| V-02-4 | `D2RCore_InitializeGame` | `PrepareGame` succeeded; game dir with a JSON patch recipe | returns 1; patch applied |
| V-02-5 | `D2RCore_InitializeGame` | `PrepareGame` succeeded; active mod via `-mod testmod` | returns 1; mod plugin directory scanned |
| V-03-1 | `D2RCore_InitializeNgxD3D12` | a binding missing, or both initialiser pointers unset | returns an NVSDK failure code; no initialiser called |
| V-03-2 | `D2RCore_InitializeNgxD3D12` | prepare returns 1; only the plain pointer set | plain initialiser called with `(a, b, c, flags)`; its result returned |
| V-03-3 | `D2RCore_InitializeNgxD3D12` | prepare returns an NVSDK failure code | that code returned; no initialiser called |
| V-03-4 | `D2RCore_InitializeNgxD3D12` | prepare returns 1; extended pointer set | extended initialiser gets a copy of the block with the zero-word pointer in its third word (zeros for a null block); caller's block untouched |
| V-03-5 | `D2RCore_InitializeNgxD3D12` | only the plain pointer set; block names a project | the `OutOfDate` failure; plain initialiser not called |
