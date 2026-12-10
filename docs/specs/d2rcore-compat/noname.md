# D2RCore compatibility spec — Group 15: Internal NONAME slots

Exports: 150 (149 game-imported, 1 not game-imported). Target directory: `compat/d2rcore/noname/`.

## 0. Conventions

- **Interface facts.** Ordinals, calling conventions and signatures come from the export table of
  D2RCore.dll 1.3.1-beta. All 150 exports are unnamed (NONAME); only their ordinals identify them.
- **Normative text.** Every rule in this document is normative.
- **Calling convention.** All exports use the Microsoft x64 calling convention.
- **Game-side dependencies** are named only through the binding registry, using neutral names:
  `game.fn.<name>` for a game function, `game.var.<name>` for a game global, `game.field.<name>`
  for a field of a game object, `game.const.<name>` for a game-defined constant, and
  `game.slot.<name>` for a game-resolved function pointer (from the symbol map). The host fills
  each binding from its own manifest.
- **Platform**: x64 Windows only.
- **Exceptions**: no C++ exception leaves any export. Each catches everything and returns its
  documented failure value.
- **Thread safety**: each startup-stage export is called exactly once during initialisation, on
  the launcher's thread. Other exports are called by the game on game threads and must be
  re-entrant unless noted.
- **Hook pattern.** Most NONAME exports are replacement functions for game call sites.
  The game calls them by ordinal through the loader's import table. Each adds behaviour then
  delegates to the original game function through the symbol-map slot
  `game.slot.<original>`. Short form: "hook; delegates to `game.slot.<original>`".

### 0.1 Scope exclusions

The following ordinal is **out of scope** for any open implementation.

| Ordinal | Category | Reason |
|-|-|-|
| 131 | locale setter (not game-imported) | Not game-imported (the only slot with no import-table reference). An open implementation exports a no-op stub at this ordinal. |

No NONAME ordinal performs authentication, login, licence checking, DRM interaction,
credential access, self-packer interaction, or volume-serial access. None of the 150 slots
invokes external network, process, registry, or outside-game filesystem APIs. An open
implementation therefore has no auth/DRM/licence surface in this group.

### 0.2 Cross-group references

- **Group 01 (handoff):** startup stages are called by the init sequence after
  `D2RCore_InitializeGame` has set up the core root and configuration paths.
- **Group 09 (frontend):** ordinal 108 creates a native game task that the frontend launch uses.
- **Group 10 (network):** ordinal 108 clears the network end-game state (`ol_cr_network_clear_end_game`).
- **Group 11 (ui):** `UpdateWidget` (1002) runs the automap and item-names re-apply each frame (`ol_cr_session_ui_frame_restore`).
- **Group 05 (saves):** the stash-tab hooks register their tracking reset with `ol_cr_session_set_stash_tab_reset`; 108 runs it.
- **Group 11 (UI):** ordinals 102, 103, 105, 106, 186–190, 1068 load UI panels and layouts.
  Ordinals 112–114 act on the title-screen labels (§8.2).
- **Group 12 (console):** ordinal 104 is the console input loop; ordinal 159 opens it on key-down;
  ordinal 121 forwards the game's own input-handler registration (§7.2). The console frame routine drains the two debug queues
  described in group 12 §7.3.
- **Group 05 (saves):** ordinals 109, 110 apply the advanced-stash material stack limit.

## 1. Complete ordinal index

150 ordinals. Category abbreviations: **INIT** = startup stage, **LOCALE** = locale/language,
**CASC** = CASC/TACT diagnostics wrapper, **EXCEL** = Excel/archive, **CONFIG** = configuration,
**UI** = user interface, **INPUT** = input/key handling, **DIAG** = diagnostics/logging,
**NET** = network/hosting, **LOGIC** = game logic, **PLUGIN** = plugin host, **STUB** = register-
adapter stub, **RENDER** = render maths, **TABLE** = SRW-locked table accessor.

| Ordinal | Category | Calling conv | Brief | In-scope |
|-|-|-|-|-|
| 100 | INIT | `__cdecl` | Main init; writes the stash-proxy UnitDefinition JSON | yes |
| 101 | CONFIG | `__cdecl` | Reload cheatsettings.json when dirty flag is set | yes |
| 102 | UI | `__cdecl` | Panel loader (hook; delegates to game slot) | yes |
| 103 | UI | `__cdecl` | Controller-layout loader (hook; delegates to game slot) | yes |
| 104 | INPUT | `__cdecl` | Console input loop (Esc closes, Tab completes, arrow keys scroll) | yes |
| 105 | PLUGIN | `__cdecl` | UI layout builder with plugin child layouts | yes |
| 106 | INIT | `__cdecl` | UI extensions init stage | yes |
| 107 | DIAG | `__cdecl` | Game assert report: always returns false (§10.1) | yes |
| 108 | LOGIC | `__cdecl` | Native game-creation task: per-game reset, forward, debug/cheat policy (`session.cpp`) | yes |
| 109 | LOGIC | `__cdecl` | Material stack limit check (`session.cpp`) | yes |
| 110 | LOGIC | `__cdecl` | Material stack limit companion (`session.cpp`) | yes |
| 111 | LOCALE | `__cdecl` | Parse launch parameters: forwards to the game's own parser | yes |
| 112 | UI | `__cdecl` | Title-screen build-version label: no-op (§8.2) | yes |
| 113 | UI | `__cdecl` | Title-screen environment label: forwards to the game's set-text routine (§8.2) | yes |
| 114 | UI | `__cdecl` | Title-screen BGS-address text source: no-op, leaves the string empty (§8.2) | yes |
| 115 | UI | `__cdecl` | Return 0 (stub) | yes |
| 118 | CONFIG | `__cdecl` | Game call skipped while startup-suppress flag is set | yes |
| 119 | CONFIG | `__cdecl` | Game call skipped while startup-suppress flag is set | yes |
| 120 | CONFIG | `__cdecl` | Game call skipped while startup-suppress flag is set | yes |
| 121 | INPUT | `__cdecl` | Input-handler registration: forwards to the game (§7.2) | yes |
| 122 | EXCEL | `__cdecl` | Excel read from CASC or the mod archive (logged) | yes |
| 123 | CONFIG | `__cdecl` | Thunk to cheatsettings.json parser | yes |
| 124 | CONFIG | `__cdecl` | Debug menu "Save Cheat Settings": no-op (§3.4) | yes |
| 125 | CONFIG | `__cdecl` | Platform factory: forwards to the game's own factory and logs the mode it reports | yes |
| 126 | LOCALE | `__cdecl` | Text locale index from the game | yes |
| 127 | LOCALE | `__cdecl` | Audio locale index from the game, kept in range | yes |
| 128 | LOCALE | `__cdecl` | Locale data-path builder | yes |
| 129 | LOCALE | `__cdecl` | Locale data-path builder | yes |
| 130 | LOCALE | `__cdecl` | Language-pack enumeration: forwards to the game (§4.4) | yes |
| 131 | LOCALE | `__cdecl` | Locale setter (not game-imported) | **no** (out of scope) |
| 132 | LOCALE | `__cdecl` | Locale setter (logs rejected values) | yes |
| 133 | EXCEL | `__cdecl` | Archive-open wrapper (forwards to game slot) | yes |
| 134 | EXCEL | `__cdecl` | Archive lookup by name | yes |
| 135 | LOGIC | `__cdecl` | Shift/Ctrl step size for list scrolling | yes |
| 136 | LOGIC | `__cdecl` | Save-related hook | yes |
| 137 | NET | `__cdecl` | Set protocol byte then delegate to game slot | yes |
| 138 | LOGIC | `__cdecl` | Query unit value and store it, then delegate to game slot | yes |
| 139 | LOGIC | `__cdecl` | Shared-stash proxy/unit-state hook | yes |
| 140 | LOGIC | `__cdecl` | Shared-stash proxy/unit-state hook | yes |
| 141 | LOGIC | `__cdecl` | Shared-stash proxy/unit-state hook | yes |
| 142 | LOGIC | `__cdecl` | Shared-stash proxy/unit-state hook | yes |
| 143 | LOGIC | `__cdecl` | Shared-stash proxy/unit-state hook (save subsystem) | yes |
| 144 | INIT | `__cdecl` | Register console and Cube input actions; load startup plugins | yes |
| 145 | INIT | `__cdecl` | Mount data archives and mod overlays | yes |
| 146 | INIT | `__cdecl` | Common data overlay | yes |
| 147 | INIT | `__cdecl` | Frontend launch task | yes |
| 148 | INIT | `__cdecl` | Platform services | yes |
| 149 | INIT | `__cdecl` | Game HTTP/network init | yes |
| 150 | INIT | `__cdecl` | Task manager | yes |
| 151 | INIT | `__cdecl` | Job system | yes |
| 152 | INIT | `__cdecl` | Huffman tables | yes |
| 153 | INIT | `__cdecl` | Language settings | yes |
| 154 | INIT | `__cdecl` | Startup action | yes |
| 155 | INIT | `__cdecl` | Input/game events | yes |
| 156 | INIT | `__cdecl` | UI system | yes |
| 157 | INIT | `__cdecl` | Sound tables; base TXT compile | yes |
| 158 | INIT | `__cdecl` | UI panels | yes |
| 159 | INPUT | `__cdecl` | Key-down: forwards to the game's key-down handler | yes |
| 160 | EXCEL | `__cdecl` | Archive open (logged) | yes |
| 161 | EXCEL | `__cdecl` | String file loader: loads one string JSON file into a game string set | yes |
| 162 | INIT | `__cdecl` | String tables | yes |
| 163 | INIT | `__cdecl` | Graphics context | yes |
| 164 | INIT | `__cdecl` | Render context | yes |
| 165 | CASC | `__cdecl` | File manager wrapper (logs, then calls game) | yes |
| 166 | CASC | `__cdecl` | Prefetch summary wrapper | yes |
| 167 | CASC | `__cdecl` | Fetch/keep decision wrapper | yes |
| 168 | CASC | `__cdecl` | Archive manager init; selects app-id backed or static-config storage | yes |
| 169 | CASC | `__cdecl` | Residency check wrapper | yes |
| 170 | CASC | `__cdecl` | Materialize wrapper | yes |
| 171 | CASC | `__cdecl` | Progress callback wrapper | yes |
| 172 | CASC | `__cdecl` | Prefetch callback wrapper | yes |
| 173 | CASC | `__cdecl` | INDEX manifest wrapper | yes |
| 174 | CASC | `__cdecl` | Metadata batch wrapper | yes |
| 175 | CASC | `__cdecl` | Selected files wrapper | yes |
| 176 | CASC | `__cdecl` | Make-resident request wrapper | yes |
| 177 | CASC | `__cdecl` | Make-resident wait wrapper | yes |
| 178 | CASC | `__cdecl` | ResolveFileMetadata wrapper | yes |
| 179 | CASC | `__cdecl` | TVFS parse wrapper | yes |
| 180 | CASC | `__cdecl` | File-manifest read wrapper | yes |
| 181 | CASC | `__cdecl` | OpenTactPath wrapper | yes |
| 182 | CASC | `__cdecl` | File lookup wrapper | yes |
| 183 | EXCEL | `__cdecl` | Data-table BIN build: forwards to the game's builder | yes |
| 184 | LOGIC | `__cdecl` | Memory budget: forwards to the game's budget query | yes |
| 185 | LOGIC | `__cdecl` | Budget record initialiser | yes |
| 186 | UI | `__cdecl` | Main-menu panel hook | yes |
| 187 | UI | `__cdecl` | Main-menu panel hook | yes |
| 188 | UI | `__cdecl` | Main-menu panel hook | yes |
| 189 | UI | `__cdecl` | ControllerOverlay panel hook | yes |
| 190 | UI | `__cdecl` | ControllerOverlay panel hook | yes |
| 191 | PLUGIN | `__cdecl` | Plugin channel: filter plugin frames | yes |
| 192 | NET | `__cdecl` | Plugin channel: passthrough to game when not a D2RL message | yes |
| 193 | PLUGIN | `__cdecl` | Plugin channel: wrap game dispatcher (outbound) | yes |
| 194 | PLUGIN | `__cdecl` | Plugin channel: wrap game dispatcher (inbound) | yes |
| 195 | CONFIG | `__cdecl` | Game call skipped while startup-suppress flag is set | yes |
| 196 | INPUT | `__cdecl` | Key-up: forwards to the game's key-up handler | yes |
| 197 | UI | `__cdecl` | Key-binding panel: build the bindings list; forwards (§8.4) | yes |
| 198 | INPUT | `__cdecl` | Key-binding panel message handler; forwards (§7.5) | yes |
| 199 | INPUT | `__cdecl` | Assign a key to a game action; forwards, returns its bool (§7.5) | yes |
| 200 | INPUT | `__cdecl` | Clear one binding slot; forwards, returns its bool (§7.5) | yes |
| 201 | INPUT | `__cdecl` | Display name of a game action; forwards, returns its string (§7.5) | yes |
| 202 | INPUT | `__cdecl` | Key text of one binding slot; forwards, returns its string (§7.6) | yes |
| 203 | INPUT | `__cdecl` | Is this binding slot bound; forwards, returns its bool (§7.6) | yes |
| 204 | INIT | `__cdecl` | Shutdown; close leftover archive handles | yes |
| 205 | NET | `__cdecl` | TCP/IP host: start the server manager's listener; forwards (§9.3) | yes |
| 206 | NET | `__cdecl` | TCP/IP join: start the client network session; forwards (§9.3) | yes |
| 207 | NET | `__cdecl` | Host parameter override (hook under mutex; delegates to game slot) | yes |
| 208 | NET | `__cdecl` | Host parameter getter (hook under mutex; delegates to game slot) | yes |
| 209 | UI | `__cdecl` | Show Items pressed: vanilla press, then remember the latched state (`session.cpp`) | yes |
| 210 | NET | `__cdecl` | Native game creation: forwards all 14 arguments (`session.cpp`) | yes |
| 211 | UI | `__cdecl` | Multiplayer game panel: refresh the password text; forwards (§8.6) | yes |
| 212 | UI | `__cdecl` | Game-info panel companion | yes |
| 213 | UI | `__cdecl` | Multiplayer game panel message handler; forwards every message (§8.7) | yes |
| 214 | NET | `__cdecl` | Multiplayer game panel: build the info text; forwards (§9.6) | yes |
| 215 | NET | `__cdecl` | Multiplayer game panel: host-address line; forwards when bound (§9.6) | yes |
| 216 | LOGIC | `__cdecl` | Toggle the automap and remember its state for the next game (`session.cpp`) | yes |
| 217 | PLUGIN | `__cdecl` | Return a global (getter) | yes |
| 218 | LOGIC | `__cdecl` | Debug overlay layout step: no-op that takes the two layout floats (§11.7) | yes |
| 219 | EXCEL | `__cdecl` | Write-style hook; captures BIN output in TLS buffer | yes |
| 220 | RENDER | `__cdecl` | Render maths (PPR reflective-plane) | yes |
| 221 | RENDER | `__cdecl` | Render maths companion | yes |
| 222 | RENDER | `__cdecl` | Renderer warning: forwards to the game's logger (§15) | yes |
| 223 | DIAG | `__cdecl` | Thread start: forwards to the game's thread starter, logs a failure | yes |
| 1047 | STUB | `__cdecl` | Register-adapter stub; forwards rsi as 4th arg | yes |
| 1051 | STUB | `__cdecl` | Register-adapter stub; forwards rbp as 4th arg | yes |
| 1052 | STUB | `__cdecl` | Register-adapter stub; forwards rdi as 4th arg | yes |
| 1064 | STUB | `__cdecl` | Register-adapter stub; draws ModIcon/PluginIcon | yes |
| 1065 | STUB | `__cdecl` | Register-adapter stub; draws ModIcon/PluginIcon | yes |
| 1068 | UI | `__cdecl` | Main-menu/ControllerOverlay panel hook | yes |
| 1070 | LOGIC | `__cdecl` | Encounter/monster-spawn table hook | yes |
| 1071 | LOGIC | `__cdecl` | Monster-death observer: no-op (§11.10) | yes |
| 1072 | STUB | `__cdecl` | Register-adapter stub; sets unit state then delegates | yes |
| 1073 | STUB | `__cdecl` | Register-adapter stub; encounter/cheat helper | yes |
| 1106 | STUB | `__cdecl` | Register-adapter stub; item quality record for ids < 65536 | yes |
| 1111 | LOGIC | `__cdecl` | Game-wide message broadcast: forwards (§11.10) | yes |
| 1117 | LOGIC | `__cdecl` | Room activation: counts the activation, returns the room's level id (§11.10) | yes |
| 1135 | LOGIC | `__cdecl` | Query game slot; on false, clear and release | yes |
| 1145 | LOGIC | `__cdecl` | After a monster spawn, spawn its minions: forwards (§11.10) | yes |
| 1146 | LOGIC | `__cdecl` | Monster treasure-class selection: forwards, returns its result (§11.10) | yes |
| 1147 | LOGIC | `__cdecl` | Apply a unique or champion monster's tier settings: forwards (§11.10) | yes |
| 1164 | LOGIC | `__cdecl` | Roll a unique or champion monster's random modifiers: forwards (§11.10) | yes |
| 1165 | LOGIC | `__cdecl` | Add one modifier to a monster and run its handler: forwards (§11.10) | yes |
| 1210 | STUB | `__cdecl` | Register-adapter stub; save volatile regs, map id ranges | yes |
| 1342 | STUB | `__cdecl` | Register-adapter stub; return limit by flag | yes |
| 1344 | STUB | register (`rcx`, `rsi`) | Register-adapter entry `TxtExpansionRowTest`; reads the row cursor from rcx and the TXT reader from rsi, no usable arguments | yes |
| 1361 | TABLE | `__cdecl` | SRW-locked game-table accessor | yes |
| 1362 | TABLE | `__cdecl` | SRW-locked game-table accessor | yes |
| 1367 | TABLE | `__cdecl` | SRW-locked game-table accessor | yes |
| 1368 | TABLE | `__cdecl` | SRW-locked game-table accessor | yes |
| 1369 | TABLE | `__cdecl` | SRW-locked game-table accessor | yes |
| 1370 | PLUGIN | `__cdecl` | Dispatch monster-death events to plugins with fault isolation | yes |

**Totals:** 150 ordinals. 149 in-scope (game-imported), 1 out-of-scope (131, not game-imported).

## 2. Startup stages (ordinals 100, 106, 144–158, 162–164, 204)

These 22 ordinals form the core initialisation sequence. Each is called exactly once by the
init driver (group 01, `D2RCore_InitializeGame`) in a fixed order.

### 2.1 Common pattern

```
void stage_N(GameContext* ctx)
```

Each stage:
1. Logs a one-line init message through the core log sink: `"[InitStage] <label>"`.
2. Performs its stage-specific work (see below).
3. Returns. No stage returns a value. If a stage encounters a fatal error, it calls
   `game.fn.fatal_error` and does not return.

### 2.2 Stage descriptions

| Call order | Ordinal | Label | Behaviour |
|-|-|-|-|
| 1 | 145 | `MountArchives` | Mounts the data archives (CASC storage) and any active mod overlays. Reads the mod configuration from `<root>/d2rloader/config/mod.toml`. When no mod is configured, only the base game archives are mounted. |
| 2 | 146 | `CommonDataOverlay` | Applies the common data overlay (shared TXT patches and string overrides) on top of the mounted archives. |
| 3 | 153 | `LanguageSettings` | Reads `text_locale` and `audio_locale` from the core config and applies them. |
| 4 | 162 | `StringTables` | Loads all namespaced string tables from the mounted archives. |
| 5 | 157 | `SoundTables` | Loads sound tables; triggers the base TXT compile pass. |
| 6 | 163 | `GraphicsContext` | Initialises the graphics context. |
| 7 | 164 | `RenderContext` | Initialises the render context. |
| 8 | 148 | `PlatformServices` | Initialises platform service bindings. |
| 9 | 149 | `NetworkInit` | Initialises the game's HTTP/network support through `game.fn.network_init`. This does not open any connection; it prepares the network subsystem. |
| 10 | 150 | `TaskManager` | Initialises the core task manager. |
| 11 | 151 | `JobSystem` | Initialises the job system. |
| 12 | 152 | `HuffmanTables` | Initialises Huffman codec tables for network compression. |
| 13 | 155 | `InputEvents` | Initialises input and game event bindings. |
| 14 | 156 | `UISystem` | Initialises the UI system. |
| 15 | 158 | `UIPanels` | Loads UI panel definitions. |
| 16 | 106 | `UIExtensions` | Installs D2RLoader's UI extensions (panel hooks, overlays). |
| 17 | 154 | `StartupAction` | Processes the startup action (e.g. command-line launch directives). |
| 18 | 147 | `FrontendLaunchTask` | Creates and queues the frontend launch task (group 09). |
| 19 | 100 | `MainInit` | Writes the stash-proxy `UnitDefinition` JSON into the mod data directory. Loads embedded resource 401 entries that the mod overlay needs. |
| 20 | 144 | `ConsoleAndPlugins` | Registers the console input actions (group 12), the Cube input actions, and loads startup plugins from the plugin directories. |
| 21 | 204 | `Shutdown` | Closes any leftover archive handles. Called during `DllMain(PROCESS_DETACH)` teardown, not during the init sequence. |

### 2.3 Init-stage game bindings

| Binding | Used by |
|-|-|
| `game.fn.network_init` | 149 |
| `game.fn.fatal_error` | all stages (error path) |

## 3. Configuration exports (ordinals 101, 118, 119, 120, 123, 124, 125, 195)

### 3.1 Startup-suppress gate (ordinals 118, 119, 120, 195)

```
<return_type> suppressed_N(...)
```

Each is a **conditional gate**. When the core-global flag `core.startup_suppress` is true (set
during the early init window), the export returns immediately without calling the game.
When the flag is false, it delegates to the corresponding game slot:

| Ordinal | Game slot | Returns when suppressed |
|-|-|-|
| 118 | `game.slot.suppressed_118` | nothing (`void`) |
| 119 | `game.slot.suppressed_119` | 0 |
| 120 | `game.slot.suppressed_120` | 0 |
| 195 | `game.slot.suppressed_195` | 0 |

Ordinal 118 returns nothing: it is `void suppressed_118(void *self, float value, int32_t mode)`, and
the game slot it delegates to has the same signature. `value` arrives in the second floating-point
argument register, so the gate must forward it as a `float`, not as an integer.

### 3.2 Cheat-settings reload (ordinal 101)

```
void reload_cheat_settings(void)
```

If the dirty flag `core.cheatsettings_dirty` is true, calls `core.fn.parse_cheatsettings`
(the same parser used by ordinal 123) to reload `<config_dir>/cheatsettings.json`, then clears
the dirty flag. Otherwise returns immediately.

### 3.3 Cheat-settings parse thunk (ordinal 123)

```
void parse_cheat_settings_thunk(void)
```

Direct thunk to `core.fn.parse_cheatsettings`, which reads and parses
`<config_dir>/cheatsettings.json`.

### 3.4 Debug-menu "Save Cheat Settings" (ordinal 124)

```
void save_cheat_settings_button(void* scratch, void* job_data)
```

No-op: both arguments are ignored, so the button does nothing. The game uses neither the result nor the scratch
output afterwards. No binding.

### 3.5 Platform factory (ordinal 125)

```
uintptr_t* platform_factory(void* ctx, uintptr_t* out)
```

The game calls this ordinal once, while it builds its platform record, to decide whether it runs
in PC mode or Steam mode. The record is a tagged word: its low two bits are the **mode**, and
mode 1 is PC mode, and modes 0 and 3 are Steam modes. Mode 2 is not a known mode.

1. Call `game.fn.platform_factory(ctx, out)` with both arguments unchanged and return its result
   unchanged. The game's factory writes the record through `out`.
2. Log the mode from the returned record: `PlatformFactory: mode <m> (PC)` at INFO for mode 1;
   `PlatformFactory: mode <m> is Steam mode; Steam mode is not supported` at WARN for modes 0
   and 3; otherwise `PlatformFactory: mode <m> is unknown` at WARN. A null result logs an ERROR
   instead.
3. Nothing else. The export does not rewrite the record or any table it points to, and it never
   intercepts, patches or answers a Steamworks call on the game's behalf.

`game.fn.platform_factory` is a **required binding** (§16.1): a host refuses to attach without it.
If it is unbound anyway, the export logs `PlatformFactory: game.fn.platform_factory is unbound;
the platform mode is left unset` at ERROR, leaves `*out` unchanged and returns `out`. It never
writes a mode of its own.

Log lines go to `core.fn.log(level, message)`; when that binding is absent they go to `stderr`.

## 4. Locale exports (ordinals 111, 126–130, 132)

### 4.1 Launch-parameter parse (ordinal 111)

```
intptr_t parse_launch_params(uint32_t argc, void* argv, void* params)
```

The game hands its launch-parameter parse to this ordinal. Call
`game.fn.parse_launch_params(argc, argv, params)` with all three arguments unchanged and return
its result unchanged. The export writes nothing into `params` and applies no locale of its own:
the parameters stand exactly as the game parsed them.

The original export did more around that call. The compat export leaves out all of it:
- the four fixed values it wrote into the params block;
- the five params fields it copied from the loader's own settings;
- the one game flag it set from a loader flag;
- publishing the params pointer;
- the text and audio locale overrides it applied from the loader's settings.

### 4.2 Locale indices (ordinals 126, 127) and setter (132)

```
uint32_t text_locale(void)    // 126
uint32_t audio_locale(void)   // 127
bool set_locale_132(const char* code)
```

126 returns `game.fn.text_locale()` unchanged. 127 returns `game.fn.audio_locale()` when it is
below 13 (the locale count) and 0 otherwise. The game treats `0xFFFFFFFF` as "no locale" and
then keeps its current one; both exports return that value when their binding is unbound.
The original exports could override the game's locale from the loader's own `text_locale` and
`audio_locale` settings. The compat exports drop that override and report the game's locale.

132 validates the locale code. If the code is null it returns false; otherwise true.

### 4.3 Locale data-path builders (ordinals 128, 129)

```
const char* build_locale_path_N(const char* locale)
```

Returns a pointer to an internal buffer containing the data path for the given locale.
The buffer is valid until the next call to the same ordinal. Used by the archive mount
to find locale-specific data directories.

### 4.4 Language-pack enumeration (ordinal 130)

```
void enumerate_language_pack(int32_t locale, Callable* cb)
```

Forwards both arguments unchanged to `game.fn.enumerate_language_pack(locale, cb)`. `cb` is the game's own
stack callable; for locales 1–12 the game routine calls it once with that locale's pack, and in every case it
destroys the callable. The export never touches `cb`, so it is destroyed exactly once. Locale 0 (English) and
out-of-range values add no pack.

`game.fn.enumerate_language_pack` is a **required binding** (§16.1). A loader-level locale override is not part of
this export: it would be a separate opt-in feature, off by default.

## 5. CASC/TACT diagnostics wrappers (ordinals 165–182)

All 18 ordinals forward the call unchanged to the corresponding game function; the required
slots below log ERROR while unbound.

```
<return_type> casc_wrapper_N(...)
```

| Ordinal | Label | Game slot | Behaviour note |
|-|-|-|-|
| 165 | `FileManager` | `game.slot.casc_file_manager` | — |
| 166 | `PrefetchSummary` | `game.slot.casc_prefetch_summary` | — |
| 167 | `FetchKeepDecision` | `game.slot.casc_fetch_keep` | — |
| 168 | `ArchiveManagerInit` | `game.slot.casc_archive_init` | Selects the request's storage first (§5.1). |
| 169 | `ResidencyCheck` | `game.slot.casc_residency` | — |
| 170 | `Materialize` | `game.slot.casc_materialize` | — |
| 171 | `ProgressCallback` | `game.slot.casc_progress_cb` | — |
| 172 | `PrefetchCallback` | `game.slot.casc_prefetch_cb` | — |
| 173 | `IndexManifest` | `game.slot.casc_index_manifest` | — |
| 174 | `MetadataBatch` | `game.slot.casc_metadata_batch` | — |
| 175 | `SelectedFiles` | `game.slot.casc_selected_files` | — |
| 176 | `MakeResidentRequest` | `game.slot.casc_make_resident_req` | — |
| 177 | `MakeResidentWait` | `game.slot.casc_make_resident_wait` | — |
| 178 | `ResolveFileMetadata` | `game.slot.casc_resolve_metadata` | — |
| 179 | `TVFSParse` | `game.slot.casc_tvfs_parse` | — |
| 180 | `FileManifestRead` | `game.slot.casc_file_manifest` | — |
| 181 | `OpenTactPath` | `game.slot.casc_open_tact` | — |
| 182 | `FileLookup` | `game.slot.casc_file_lookup` | — |

Each wrapper's return type and parameter list match the game slot exactly, and a bound slot's
result is returned unchanged. Local storage only; no network calls.

The game's CASC mount goes through 165, 166, 179 and 181, so their slots are required in a real
host. When one of them is unbound, the export logs `<Export>: game.slot.<name> is unbound` at
ERROR (`CASCFileManager`, `CASCPrefetchSummary`, `CASCTVFSParse`, `CASCOpenTactPath`) and returns
0. The other wrappers return 0 without a log line while unbound; 172's slot is normally unbound.

### 5.1 Storage selection (ordinal 168)

The first argument is the game's archive-manager request. Four `game.field.archive_request.*`
bindings describe it:
- `build_info_path` and `data_path` are each a character pointer followed by a length;
- `app_id_backed` and `static_config` are single bytes.

Before it calls the game:

1. If the build-info path is at least 11 characters long and ends in `.build.info` (case
   insensitive), the export probes `<data_path>/.build.config`. It adds the `/` only when the data
   path does not already end in `/` or `\`. The probe runs only when the data path is 1 to 1009
   characters long, so the probe path fits in 1024 bytes.
2. If it applied rule 1, it sets `app_id_backed = 1` and sets `static_config` to 1 when the probe
   found a file (not a directory), else 0. A normal Battle.net install has no `.build.config`, so
   it gets app-id backed storage. The export logs the choice at INFO.
3. Otherwise it leaves both bytes as the request has them.

After the game call, if rule 2 chose static-config storage, it clears `app_id_backed` again. It
returns the game's result unchanged.

The four fields are required bindings (§16.1). If they are unbound anyway, the export logs
`CASCArchiveManagerInit: the archive request fields are unbound; storage left as requested` at
ERROR and forwards without selecting.

## 6. Excel/archive exports (ordinals 122, 133, 134, 160, 161, 183, 219)

### 6.1 Excel read (ordinal 122)

```
void read_excel_from_archive(uint32_t mode, void* name, void* out)
```

Reads an Excel BIN from CASC storage or the active mod archive. Passes all three arguments
unchanged to `game.slot.excel_read_archive`; the game writes the result through `out`.

### 6.2 Archive-open wrapper (ordinal 133)

```
void* tls_archive_open(const char* path)
```

Forwards the path unchanged to `game.slot.archive_open` and returns its result unchanged.
While the slot is unbound it logs `TLSArchiveOpen: game.slot.archive_open is unbound` at ERROR and
returns null.

### 6.3 Archive lookup by name (ordinal 134)

```
void* archive_lookup(const char* name)
```

Looks up a named entry in the mounted archives. Delegates to `game.slot.archive_lookup`.
While the slot is unbound it logs `ArchiveLookup: game.slot.archive_lookup is unbound` at ERROR and
returns null.

### 6.4 Archive open (ordinal 160)

```
void* archive_open_logged(const char* path)
```

Opens a named archive. Forwards the path unchanged to `game.slot.archive_open_logged`.
While the slot is unbound it logs `ArchiveOpenLogged: game.slot.archive_open_logged is unbound` at
ERROR and returns null.

### 6.5 Build .d2rlnat BIN (ordinal 183)

```
void* table_bin_build(void* out, uintptr_t flags, void* source)
```

Calls `game.fn.table_bin_build(out, flags, source)` with the arguments unchanged and returns its
result unchanged. The game uses it while it compiles data tables to BIN form.

### 6.6 Write hook / TLS capture (ordinal 219)

```
int32_t write_hook(void* handle, const void* buffer, uint32_t size, uint32_t* written, void* overlapped)
```

A write-style hook used during `.d2rlnat` generation. When the current thread's
capture mode is on (`tls.capture_mode == true`) and the handle matches the TLS-captured
handle, it appends the bytes into a TLS in-memory buffer after a size-bound check and
returns success. Otherwise delegates to `game.slot.write_original`.

**Edge cases:**
- If `tls.capture_buffer` would exceed `tls.capture_limit`: the write is truncated
  to the remaining space and `*written` reflects the truncated count.
- If `handle` does not match: delegates to the game slot with all arguments unchanged.

### 6.7 String file loader (ordinal 161)

```
bool load_string_file(const char* path, uint8_t set)
```

The game's string-table loader (the original behind `LoadNamespacedStringTableSet`, tables §6.2)
calls this once per string JSON file: for set 1 the `data/local/lng/strings-legacy/*.json` files,
for set 0 the `data/local/lng/strings/*.json` files. `set` selects the game string set the file is
added to (0 main, 1 alt). A false result makes the game's loader report the file and fail the set.

Calls `game.slot.load_string_file(path, set)` with the arguments unchanged and returns its result
unchanged. When the slot is unbound: log `ERROR` `LoadStringFile: game.slot.load_string_file is
unbound` and return false. Nothing else is done, so a forwarded call leaves the game's set exactly as
the game's own loader builds it.

Why it matters: the data tables (`InitializeDataTables`, tables §2.1) resolve every string-key column
to a string id through `GetNamespacedStringId` (tables §6.5), and those ids come from the game sets
imported in tables §6.2. If this export does not load the files, both sets stay empty, every such
column gets the not-found id, and the game's own post-load checks of the compiled tables fail.

## 7. Console and input (ordinals 104, 121, 159, 196, 198–203)

### 7.1 Console input loop (ordinal 104)

```
void console_input_loop(void)
```

The console's per-frame input handler. Called each frame while the console is visible.
Polls `GetAsyncKeyState` for:
- **VK_ESCAPE**: closes the console.
- **VK_TAB**: triggers command-line completion.
- **VK_UP / VK_DOWN**: scrolls the console history.

Text input comes from the game's normal text-input path, not from this loop.

This ordinal also serves as the **console frame routine** referenced by group 12 §7.3.
Each frame it drains the two debug queues (the debug queue and the combat queue):
1. For each queue, call `TakeDropped()` to retrieve and zero the drop counter.
2. While the queue is non-empty, call `PopOldest(buffer)` to dequeue text.
3. Pretty-print each dequeued line into the console's visible line buffer with the
   appropriate colour attribute.
4. If `TakeDropped()` returned a non-zero count, print a `"[<n> messages dropped]"` line.

### 7.2 Input-handler registration (ordinal 121)

```
void register_input_handler(int32_t msg_id, Handler fn)
```

Called once during game start-up with the game's own handler for an input message (the key-down message and
the handler for the game's built-in developer console). Forwards both arguments unchanged to
`game.fn.register_input_handler(msg_id, fn)`, which adds the pair to the game's sorted handler list. Several
handlers may share one id; the game asserts on a null `fn` or on the same pair registered twice.

`game.fn.register_input_handler` is a **required binding** (§16.1). Any console handler of OpenLoader's own is
registered through the same routine in addition to the forward, never instead of it, and never as a duplicate
pair.

### 7.3 Key-down hook (ordinal 159)

```
uint32_t on_key_down(void* message)
```

Calls `game.fn.key_down(message)` and returns its result unchanged.

### 7.4 Key-release passthrough (ordinal 196)

```
intptr_t on_key_release(void* message)
```

Calls `game.fn.key_up(message)` and returns its result unchanged.

### 7.5 Key-binding panel and actions (ordinals 198–201)

Options → Controls reaches these. Every call is forwarded to the game with every argument unchanged, whatever the
action id: OpenLoader has no mod key bindings, and a no-op would hand the game a bad string pointer.

| Ordinal | Prototype | Forwards to | Result |
|-|-|-|-|
| 198 | `void (Panel* p, const Message* msg)` | `game.fn.keybind_panel_on_message` | none |
| 199 | `bool (int32_t action, int32_t slot, uint32_t key, const char** err_out)` | `game.fn.keybind_assign(action, slot, key)` | the game's bool; `*err_out` is never written |
| 200 | `bool (int32_t action, int32_t slot)` | `game.fn.keybind_clear` | the game's bool (whether the slot had a key) |
| 201 | `const char* (int32_t action)` | `game.fn.keybind_action_name` | the game's string |

All four are **required bindings** (§16.1). If one is unbound at call time anyway, the export logs
`<Export>: <binding> is unbound` at ERROR and returns false, or for 201 an empty string, without calling the game.

### 7.6 Key text and bound query (ordinals 202, 203)

| Ordinal | Prototype | Forwards to | Result |
|-|-|-|-|
| 202 | `const char* (int32_t action, int32_t slot, bool flag)` | `game.fn.keybind_key_text` (all three arguments) | the game's string |
| 203 | `bool (int32_t action, int32_t slot)` | `game.fn.keybind_is_bound` (slots 0–5; 2–5 are controller slots) | the game's bool |

Both are required bindings. Unbound at call time, 202 returns a valid empty string and 203 returns false, after the
same ERROR line.

## 8. UI exports (ordinals 102, 103, 105, 106, 112–115, 186–190, 197, 209, 211–213, 1068)

### 8.1 Panel and layout loaders (ordinals 102, 103, 105)

```
bool load_panel_N(a, b, c, d)
```

Each passes its four arguments to its game slot and returns the slot's bool (false while unbound).

| Ordinal | What it loads |
|-|-|
| 102 | Game panels; hook that delegates to `game.slot.load_panel` after adding D2RLoader panels. |
| 103 | Controller layouts; hook that delegates to `game.slot.load_controller_layout`. |
| 105 | UI layout builder; calls `game.slot.build_layout` then inserts plugin child layouts. |

### 8.2 Title-screen labels (ordinals 112–115)

| Ordinal | Prototype | Behaviour |
|-|-|-|
| 112 | `void (Widget* label, const StrView* text)` | Build-version label. No-op: the label keeps the text and colour of the game's layout, and `text` is never displayed. |
| 113 | `void (Widget* label, const StrView* text)` | Environment label, called every frame. Forwards both arguments unchanged to `game.fn.label_set_text`. `text` belongs to the caller and is not kept. |
| 114 | `void (GameString* out, void* unused)` | BGS-address text source. No-op: `out` stays empty, so the game skips the label update. `unused` is never read. |
| 115 | `intptr_t (void)` | Returns 0 (no-op stub). |

112 and 114 need no binding. `game.fn.label_set_text` is **not** a required binding: when it is unbound, 113 is a
no-op that logs once at ERROR (`EnvironmentLabel: game.fn.label_set_text is unbound`) and the label keeps its
layout text.

### 8.3 Main-menu and ControllerOverlay panel hooks (ordinals 186–190, 1068)

```
void panel_hook_186(void* panel, void* message)   -> game.fn.panel_186
void panel_hook_187(void* panel, void* message)   -> game.fn.panel_187
void panel_hook_188(void* panel)                  -> game.fn.panel_188
void panel_hook_189(void* panel)                  -> game.fn.panel_189
void panel_hook_190(void* panel, void* message)   -> game.fn.panel_190
void panel_hook_1068(void* panel)                 -> game.fn.panel_1068
```

Each replaces a title or overlay panel method in the game's vtables. Each forwards its arguments
unchanged to the game's original method through its `game.fn` binding, so title panel messages,
updates and draws run as in the unmodified game. The loader's own menu items and overlay
elements are not added. 1068 is reached from inside the original that 189 forwards to.

### 8.4 Key-binding panel list (ordinal 197)

```
void keybind_panel_build_list(Panel* p)
```

Forwards to `game.fn.keybind_panel_build_list(p)`, which builds the panel's binding rows. Required binding (§16.1).

### 8.5 Show Items pressed (ordinal 209)

```
void show_items_pressed(void)
```

Sits in the "pressed" slot of the game's Show Items key command. It calls `game.fn.key_show_items()`, the full vanilla
press, then remembers 1 when the Item Name Display setting is toggle (1) and `game.fn.showitems_state_get(0)` is
non-zero, else 0. The remembered value starts at 0, and 108's re-apply (§11.6) uses it. When the key handler is
unbound it logs an ERROR and changes nothing.

### 8.6 Multiplayer game panel (ordinals 211, 212, 213)

The reference's public-endpoint, password and game-ID display is not implemented: the panel shows what the
unmodified game shows.

| Ordinal | Prototype | Behaviour |
|-|-|-|
| 211 | `void (Panel* p, bool show_plain)` | Forwards to `game.fn.mp_panel_refresh_password`, which sets the password text (censored unless `show_plain`) and its tooltip. Required binding. |
| 212 | still a recorded placeholder | Must not change the panel's display flags (open question O4, with the saves work). |
| 213 | `void (Panel* p, const Message* msg)` | The panel's message handler. Forwards **every** message, unfiltered, to `game.fn.mp_panel_on_message`. Required binding. |

Unbound at call time, 211 and 213 log the ERROR line and do nothing.

## 9. Network/hosting exports (ordinals 137, 192, 205, 206, 207, 208, 210, 214, 215)

### 9.1 Protocol byte (ordinal 137)

```
void set_protocol_byte(void* session)
```

Sets `game.field.session.protocol_byte` on the session structure to `game.const.protocol_marker`,
then delegates to `game.slot.protocol_original`.

### 9.2 Plugin message passthrough (ordinal 192)

```
bool plugin_message_passthrough(void* frame)
```

Checks whether the frame is a loader plugin message (via `core.fn.is_loader_plugin_message`).
If yes, the frame is consumed internally and the function returns true. Otherwise
it passes the frame to the game dispatcher `game.slot.frame_passthrough` and returns
its result.

### 9.3 TCP/IP host and join (ordinals 205, 206)

```
void* start_tcpip_listener(void* mgr, uint16_t port)                       // 205
void* join_tcpip_game(int32_t mode, const char* host, uint16_t port)       // 206
```

| Ordinal | Behaviour |
|-|-|
| 205 | Calls the server manager's start-listener method with both arguments unchanged and returns its result. The method is found through `mgr`: `game.const.server_manager.start_listener_slot` is a **byte offset** into the method table that `mgr` points at (the table pointer is the first pointer-sized field of `mgr`). The port is always the `port` argument. A null `mgr` or null table returns null without a call. |
| 206 | Forwards all three arguments unchanged to `game.fn.net_client_session_start` and returns its result. A null `host` is passed through. |

The game's own port is used everywhere; a configurable port is a later feature. `game.const.server_manager.start_listener_slot`
(a constant) and `game.fn.net_client_session_start` are **required bindings** (§16.1). The 205 target is an inference
still to be confirmed against an unmodified game. Unbound at call time, both log the ERROR line and return null.

### 9.4 Host parameter override (ordinals 207, 208)

```
void* host_param_override(void* ctx, const char* param, ...)  // 207
uint8_t host_param_getter(void* ctx)                            // 208
```

Both operate under the hosting mutex `core.mutex.hosting`.

| Ordinal | Behaviour |
|-|-|
| 207 | When `core.host_override_active` is true, replaces the 3rd argument with the stored host string. Otherwise delegates to `game.slot.host_param_original`. |
| 208 | When `core.host_override_active` is true, returns the stored override value. Otherwise delegates to `game.slot.host_getter_original`. |

The override is set by the host-launch sequence and cleared by the host-stop sequence.

### 9.5 Native game creation (ordinal 210)

```
uintptr_t native_game_create(name, password, description, flags, version, max_level_difference, max_players,
                             platform, creator, a10, a11, terror_zones, options, out_game_id)
```

The game calls this in place of its 14-argument game create. All 14 arguments go unchanged to
`game.fn.native_game_create`, and its result comes back unchanged (0 = failure). Arguments 5–14 are passed in
stack slots, so forwarding them as pointer-sized integers keeps their bits whatever their real types are.
OpenLoader has no TCP/IP host branch, so it never substitutes arguments. If the binding is unbound, it logs an
ERROR and returns 0.

### 9.6 Multiplayer panel info text (ordinals 214, 215)

```
const char* mp_panel_build_text(Panel* p)                      // 214
const char* mp_panel_address_text(char* buf, const void* addr)  // 215
```

| Ordinal | Behaviour |
|-|-|
| 214 | Forwards to `game.fn.mp_panel_build_text(p)` and returns its result. It never changes the panel's display flags and never appends to its info text, before or after the call. Required binding; unbound at call time it logs the ERROR line and returns an empty string. |
| 215 | The host-address line. Forwards both arguments to `game.fn.net_address_to_text` and returns its string, which the game reads. **Optional binding** (the target is unconfirmed). While unbound it returns the same valid, static, empty NUL-terminated string every time, leaves `buf` untouched, and logs once at WARN naming `game.fn.net_address_to_text`. It never returns null. |

## 10. Diagnostics exports (ordinals 107, 223)

### 10.1 Game assert report (ordinal 107)

```
bool assert_report(...)
```

The game calls this at about ninety assert sites and breaks into the debugger when the result is non-zero. It reads
none of its arguments and always returns false (zero in the low byte); OpenLoader's launcher already turns the game's
assert dialogs off. No binding.

### 10.2 Thread-creation failure logger (ordinal 223)

```
uintptr_t begin_thread(void* security, uint32_t stack_size, void* start, void* arg,
                       uint32_t init_flags, uint32_t* thread_id)
```

The game starts each of its threads through this ordinal. Call `game.fn.begin_thread` with all
six arguments unchanged and return the handle it returns. A zero handle also logs
`BeginThread: the game's thread start returned no handle` at ERROR.

## 11. Game-logic exports

### 11.1 Material stack limit (ordinals 109, 110)

```
uint32_t check_109(void* unit)
uint32_t check_110(void* unit)
```

`q` is the dword at `game.field.item_data.material_quantity` in the record from `game.fn.item_get_data(unit)`.
`L` is `[d2rcore.stash] set_materials_limit` (host function `core.settings.stash_set_materials_limit`), default 99, at most 255.

| Case | 109 | 110 |
|-|-|-|
| null unit, no record, or the quantity field unbound (ERROR) | 99 | 99 |
| `q == 0` | 0 if `L > 0`, else 99 | 0 |
| `0 < q < min(99, L)` | 0 | `q` |
| `99 ≤ q < L` | 0 | 99 |
| `q ≥ L`, `q > 0` | 99 | 98 |

### 11.2 Native game-creation task (ordinal 108)

```
void* create_native_game_task(void* a1, void* launch_params)
```

1. Per-game reset, before the game's factory runs:
   - clear the network end-game state (`leave_requested`, `server_ending`), so the new game is never "ending";
   - arm the automap re-apply and the item-names re-apply (§11.6);
   - run the stash-tab tracking reset that the stash hooks registered with `ol_cr_session_set_stash_tab_reset`. It
     forgets every known tab body and detached entity, releases nothing through the game, and sets the shown tab to
     none. Until the stash hooks register one, there is nothing to reset.
2. Log INFO `Preparing the native game-creation task.`
3. Return `game.fn.native_game_task(a1, launch_params)` unchanged. It is null, with an ERROR, when unbound.
4. Debug/cheat policy. Debug is off when `core.debug.mod_disabled_debug()` is true (the active mod ships
   `data/global/.DISABLE_DEBUG`) or the game byte `game.var.debug_disabled` is 1, which is the game's default until
   its `debug_mode` command or launch flag clears it. There is no TOML key. When debug is off, the 20 game bytes
   `game.var.debug_toggle.0` to `.19` are set to 0 and `game.fn.set_cheats_enabled(0)` is called. Otherwise
   `set_cheats_enabled(1)` is called and the bytes are left alone. `game.var.debug_disabled` itself is never written. When it is unbound, debug is off and an ERROR is logged.

A null `launch_params` still gets every step. OpenLoader writes no TCP/IP port, and applies no host or join values.

### 11.3 List scroll step (ordinal 135)

```
int32_t get_scroll_step(uint32_t modifier_keys)
```

Returns the scroll-step size for a list control. When Shift is held, returns a large
step; when Ctrl is held, returns a page-sized step. Otherwise returns 1.

### 11.4 Shared-stash proxy hooks (ordinals 138–143)

These six ordinals manage the shared-stash proxy unit state.

| Ordinal | Behaviour |
|-|-|
| 138 | Queries the unit's current value via `game.slot.unit_query_a` and `game.slot.unit_query_b`, stores it in `game.slot.unit_store`, then delegates to `game.slot.unit_original_138`. |
| 139 | Shared-stash proxy: hooks the unit-state transition. |
| 140 | Shared-stash proxy: hooks the unit-state accessor. |
| 141 | Shared-stash proxy: hooks the unit-state setter. |
| 142 | Shared-stash proxy: hooks the unit-state init. |
| 143 | Shared-stash proxy: hooks the save-subsystem path for unit state. |

### 11.5 Save-related hook (ordinal 136)

```
void* save_hook_136(...)
```

Game-imported save-related hook. Delegates to `game.slot.save_136`.

### 11.6 Game state storage (ordinal 216)

```
uint8_t store_game_state(void)
```

Toggle the automap and remember whether it is now open.

1. Disarm the automap re-apply.
2. `r = game.fn.ui_toggle_automap()`, the game's toggle-automap key command. The game may refuse the toggle while a
   controller or menu state blocks it.
3. Store `game.fn.ui_flag_get(10) != 0` (UI flag 10 is "automap open") and return `r`.

The stored state starts as closed. 216 has no caller in the game.

**Re-apply** (`ol_cr_session_ui_frame_restore`, run every frame from 1002 on the panel manager). Nothing happens
until a client session exists (the object `game.var.client_session` has a non-null
`game.field.client_session_active_game`) and `game.fn.client_local_player_unit()` is non-null and that unit's `game.field.unit.kind` is 0. Then, on each
such frame:
- **Automap**, while armed: if flag 10 differs from the stored state, call `ui_toggle_automap` once. When the flag
  matches the stored state, disarm. A blocked toggle is tried again on the next frame. Before any 216 call the
  stored state is closed, so the next game starts with the automap closed.
- **Item names**, while armed, once: read the game's Item Name Display setting with
  `game.fn.setting_get_value(game.fn.setting_item_name_display())`. In toggle mode (1), if
  `game.fn.showitems_state_get(0)` differs from the remembered value, write the remembered value with
  `game.fn.showitems_state_set(0, value)` and apply it with `game.fn.showitems_apply_panel()`. In any other mode,
  forget the remembered value (it becomes off). Either way the re-apply is done. Ordinal 209 sets the remembered
  value (§8.5).

### 11.7 Debug overlay layout step (ordinal 218)

```
void debug_overlay_layout_step(float offset, float spacing)
```

No-op that takes the two layout floats the game passes. The only visible effect is one lost "same line" layout step in the game's debug overlay, which ordinary play
never opens. No binding.

### 11.8 Memory budget (ordinals 184, 185)

```
void* memory_budget(void* device, void* adapter)   // 184
void init_budget_record(uint32_t* record, uint32_t value)   // 185
```

| Ordinal | Behaviour |
|-|-|
| 184 | Calls `game.fn.memory_budget(device, adapter)` and returns its result unchanged. The budget is not altered. |
| 185 | When `record` is non-null: `record[0] = value` and `record[1..3] = 0xFFFFFFFF`. A null `record` does nothing. The game has no body of its own for this one. |

### 11.9 Texture array creation (ordinal 1135)

```
bool create_texture_array(void** out, void* name, const char* const* names, uint32_t count, uint8_t flag)
```

Calls `game.slot.query_1135(out, name, names, count)` and returns its bool. The
flag byte is accepted and not forwarded; its meaning is an open question. On
false, clears `*out` and, if it held a handle, releases that handle through
`game.slot.release_1135`. With `query_1135` unbound it returns false and touches
nothing.

### 11.10 Encounter and spawn hooks (ordinals 1070, 1071, 1111, 1117, 1145–1147, 1164, 1165)

Ordinal 1070 is described by its own slot (`game.slot.encounter_1070`). The others are the game's encounter and
spawn call sites. The offline "desecrated zone" encounter feature is not implemented: nothing here adds monsters,
changes treasure classes, tier settings or modifiers, or alters a broadcast. Every forward passes **every argument
unchanged and in the same position**, stack arguments included. A game routine's result is returned only where the
game reads it (1117, 1146); everywhere else the return register is unspecified.

| Ordinal | Prototype | Behaviour |
|-|-|-|
| 1071 | `void (Game* game, Unit* monster, Room* room)` | Last step of the game's monster-death handling. No-op; no binding. |
| 1111 | `void (Game* game, const void* message)` | Unique-monster announcement. Forwards to `game.fn.broadcast_to_clients`, which sends it to every client. |
| 1117 | `int32_t (Game* game, Room* room)` | Room activation; the game uses the result and skips room population on 0. See below. |
| 1145 | `void (SpawnRequest* req, Unit* monster)` | After a monster spawn. Forwards to `game.fn.spawn_monster_minions`. |
| 1146 | `uint16_t (Game* game, Unit* monster, int32_t difficulty, uint8_t alt)` | Treasure-class selection; the game uses the result. Returns `game.fn.monster_treasure_class(game, monster, difficulty, alt)` unchanged. |
| 1147 | `void (Unit* monster, int32_t a, int32_t b, int32_t c, int32_t d)` | Tier settings of a unique or champion monster; `d` is a stack argument. Forwards to `game.fn.apply_monster_tier`. |
| 1164 | `void (Game* game, Unit* monster, int32_t a, int32_t lo, int32_t hi, void* ctx)` | Random modifiers of a unique or champion monster; `hi` and `ctx` are stack arguments, and `ctx` is passed through untouched. Forwards to `game.fn.roll_monster_modifiers`. |
| 1165 | `void (Game* game, Unit* monster, int32_t modifier, int32_t flag)` | Adds one modifier and runs its handler. Forwards to `game.fn.assign_monster_modifier`. |

`a`, `b`, `c`, `d`, `lo` and `hi` are positional names only; a forward does not depend on their meaning.

**1117 body.**

1. A null `game` or `room` returns 0.
2. `id = game.fn.room_level_id(room)`. Return 0 when `id` is outside `1..0xFFFF`, when the level table read from
   `game` through `game.field.level_table` is null, or when the table holds no entry for `id`.
3. Add 1 (32-bit, wrapping) to that entry's activation counter, `game.field.level_entry.activation_count`. This
   happens before the map-level read, so it counts even when the result is 0. When that field is unbound the update
   is skipped, one WARN line is logged (`RoomActivation: game.field.level_entry.activation_count is unbound; ...`)
   and the rest of the body runs.
4. `level = game.fn.room_level_id_drlg(room)`: the level id read through the room's map-level record.
5. Return `level`, or 0 when `level < 1`.

`game.field.level_table` is the offset in a Game of a pointer to the level table, an array of entry pointers
indexed by level id (a null element is a missing entry). `game.field.level_entry.activation_count` is the offset of
the 32-bit counter in an entry. Whether the counter update belongs to this export is still to be confirmed against
an unmodified game (open item O1 of the Q7 encounter spec); until then step 3 stays.

Every binding named above except `label_set_text` and `game.field.level_entry.activation_count` is a **required
binding** (§16.1); the counter field stays optional until open item O1 is confirmed. If one is unbound at call
time anyway, the export logs `<Export>: <binding> is unbound` at ERROR and returns 0 (nothing for a `void` export)
without calling the game.

## 12. Plugin-host exports (ordinals 191, 193, 194, 217, 1370)

### 12.1 Plugin channel (ordinals 191, 193, 194)

The loader plugin channel transmits plugin messages inside the game's stream as
the plugin-channel packet id with the loader magic, version 1 and a length check.

| Ordinal | Behaviour |
|-|-|
| 191 | **Receive filter**: checks the frame size against the fixed plugin-frame size. Rejects oversized frames. |
| 193 | **Outbound wrapper**: wraps the game's outbound dispatcher `game.slot.dispatch_outbound` with loader plugin framing. |
| 194 | **Inbound wrapper**: wraps the game's inbound dispatcher `game.slot.dispatch_inbound` with loader plugin framing. |

### 12.2 Plugin host getter (ordinal 217)

```
uint32_t get_plugin_host_value(void)
```

Returns `core.plugin_host_value` (a global unsigned 32-bit integer).

### 12.3 Monster-death dispatch (ordinal 1370)

```
void dispatch_monster_death(void* unit, void* killer, ...)
```

Dispatches monster-death events to all registered plugins. Each plugin callback
is invoked inside a fault-isolation guard: if a plugin's callback raises an
exception, the exception is caught, logged, and the remaining plugins still receive
the event.

## 13. Register-adapter stubs (ordinals 1047, 1051, 1052, 1064, 1065, 1072, 1073, 1106, 1210, 1342, 1344)

These exports have no standard prologue. They read the game's non-volatile registers
(`rbp`, `rsi`, `rdi`, `r12`–`r15`) at the patched call site and forward them as ordinary
arguments to an internal function.

### 13.1 Inventory-grid stubs (ordinals 1047, 1051, 1052)

```
// Entered via jmp [rip+slot] at the game call site.
// 1047: 4th arg = rsi; 1051: 4th arg = rbp; 1052: 4th arg = rdi.
uint32_t inventory_grid_hook(p1, p2, p3, reg_value)
```

Calls `core.fn.check_inventory_page(reg_value)`. If the page is `game.const.inventory_page_stash` and the check
returns true, returns `game.const.inventory_grid_sentinel`. Otherwise delegates to `game.slot.inventory_grid`.

### 13.2 Icon stubs (ordinals 1064, 1065)

```
void draw_mod_icon(p1, p2, p3, p4)
```

Draws `ModIcon` or `PluginIcon` beside a name, using the register-forwarded context.
If neither applies, delegates to `game.slot.draw_name_icon`.

### 13.3 Unit-state stub (ordinal 1072)

Reads the register-forwarded unit pointer, sets unit state `game.const.unit_state_1072`, then delegates
to `game.slot.unit_state_1072`.

### 13.4 Encounter/cheat helper (ordinal 1073)

Forwards register-derived arguments to `core.fn.encounter_cheat_helper`.

### 13.5 Item-quality record (ordinal 1106)

Returns the item-quality record for item ids below `0x10000`. Selects `game.const.item_quality_set` or
`game.const.item_quality_unique` tables depending on the id range.

### 13.7 Full-save register stub (ordinal 1210)

Saves all volatile registers and XMM0–XMM5, then calls `core.fn.map_id_ranges`
which maps mod-specific id constants and extended id ranges.

### 13.8 Limit getter (ordinal 1342)

```
uint32_t get_extended_limit(void)
```

Returns `0xffff` when `core.flag.extended_limits` is true, otherwise `0x100000`.

### 13.9 TXT "Expansion" row test (ordinal 1344)

The game calls this from its TXT reader where it would compare the current row with the literal
`Expansion`, and branches on `eax != 0` like a `strcmp`. The export takes no usable arguments:
`rcx` holds the row cursor and `rsi` holds the game's reader. The reader begins with the text's
base pointer and size, and also holds the header's column count; `TxtRowReader` in the source
fixes the layout. The text holds NUL-terminated fields, with the header row starting at `base`.

On Windows the export is a MASM entry that passes `rcx` and `rsi` to
`ol_cr_noname_1344_row_check(cursor, reader)` and returns its `eax`. On other hosts the export is
that function itself, taking the two arguments in the normal way.

```
uint32_t ol_cr_noname_1344_row_check(const char* cursor, const void* reader)
```

1. Return 1 if `cursor`, `reader` or `base` is null, or if `cursor` is outside `[base, base + size)`.
2. Walk the header (from `base`) and the row (from `cursor`, to `base + size`) field by field, at most
   `column_count` fields. A field ends at its NUL. If a newline or the end of the text comes first,
   the row is malformed: return 1.
3. Skip each column whose header field starts with `*` (a comment column).
4. At the first other column, return 0 if the row's field is exactly `Expansion`, otherwise 1.
5. If every column is a comment column, or `column_count` is 0, return 1.

## 14. SRW-locked table accessors (ordinals 1361, 1362, 1367, 1368, 1369)

Each is a **reader-writer-locked accessor** to a game data table.

```
void* table_accessor_N(uint32_t index)
```

Pattern:
1. Acquire `SRWLock` in shared mode.
2. Look up the entry at `index` in the table.
3. Release the lock.
4. Return the entry pointer (or null if out of bounds).

| Ordinal | Table | Notes |
|-|-|-|
| 1361 | Game table A | — |
| 1362 | Game table B | Used by the encounter system; called from both game and core threads. |
| 1367 | Game table C | Entry-hooked from a game function. |
| 1368 | Game table D | — |
| 1369 | Game table E | — |

**Fatal case:** if the index exceeds the table's capacity, `game.fn.fatal_error` is called
with `"Table accessor out of bounds"`. This never returns.

## 15. Render-maths exports (ordinals 220, 221, 222)

```
void render_math_N(...)
void renderer_plane_warning(const char* mesh, int32_t plane_index)   // 222
```

| Ordinal | Behaviour |
|-|-|
| 220 | PPR (physically-based rendering) reflective-plane computation. |
| 221 | Companion computation. |
| 222 | Renderer warning: reflective plane `plane_index` of mesh `mesh` is smaller than the minimum size. Calls the optional `game.fn.log_message` (`void (const char* file, int32 level, const char* category, int32 line, const char* fmt, ...)`) with level 4 (warning), OpenLoader's own file and category names, line 0 and a message naming both; a null `mesh` is logged as `(null)`. The return is unused. When the logger is unbound it is a silent no-op, since the warning is diagnostic only, and an exception from the logger does not leave the export. |

220 and 221 are pure compute functions with no side effects beyond their output parameters.

## 16. Game-side bindings

| Kind | Names |
|-|-|
| `game.fn` | `keybind_panel_build_list`, `keybind_panel_on_message`, `keybind_assign`, `keybind_clear`, `keybind_action_name`, `keybind_key_text`, `keybind_is_bound`, `net_client_session_start`, `mp_panel_refresh_password`, `mp_panel_on_message`, `mp_panel_build_text`, `net_address_to_text`, `broadcast_to_clients`, `room_level_id`, `room_level_id_drlg`, `spawn_monster_minions`, `monster_treasure_class`, `apply_monster_tier`, `roll_monster_modifiers`, `assign_monster_modifier`, `label_set_text`, `register_input_handler`, `enumerate_language_pack`, `key_show_items`, `network_init`, `fatal_error`, `platform_factory`, `parse_launch_params`, `begin_thread`, `text_locale`, `audio_locale`, `memory_budget`, `table_bin_build`, `native_game_task`, `key_down`, `key_up`, `panel_186`, `panel_187`, `panel_188`, `panel_189`, `panel_190`, `panel_1068` |
| `game.slot` | `suppressed_118`, `suppressed_119`, `suppressed_120`, `suppressed_195`, `excel_read_archive`, `archive_open`, `archive_lookup`, `archive_open_logged`, `write_original`, `casc_file_manager`, `casc_prefetch_summary`, `casc_fetch_keep`, `casc_archive_init`, `casc_residency`, `casc_materialize`, `casc_progress_cb`, `casc_prefetch_cb`, `casc_index_manifest`, `casc_metadata_batch`, `casc_selected_files`, `casc_make_resident_req`, `casc_make_resident_wait`, `casc_resolve_metadata`, `casc_tvfs_parse`, `casc_file_manifest`, `casc_open_tact`, `casc_file_lookup`, `protocol_original`, `frame_passthrough`, `host_param_original`, `host_getter_original`, `inventory_grid`, `draw_name_icon`, `unit_state_1072`, `unit_query_a`, `unit_query_b`, `unit_store`, `unit_original_138`, `save_136`, `query_1135`, `release_1135`, `encounter_1070`, `load_panel`, `load_controller_layout`, `build_layout`, `load_string_file`, `dispatch_outbound`, `dispatch_inbound` |
| `game.var` | `client_session`, `debug_disabled`, `frame_advance_enabled`, `frame_advance_pending_steps` |
| `game.field` | `level_table`, `level_entry.activation_count`, `client_session_active_game`, `session.protocol_byte`, `archive_request.build_info_path`, `archive_request.data_path`, `archive_request.app_id_backed`, `archive_request.static_config` |
| `game.const` | `server_manager.start_listener_slot` (byte offset into the server manager's method table), `extended_limits_threshold`, `loader_plugin_magic` (4-byte ASCII tag), `loader_plugin_protocol_version` (1), `loader_plugin_frame_size` (fixed frame size), `protocol_marker` (the loader's protocol byte), `plugin_channel_packet_id` (the plugin channel's packet id), `unit_state_1072`, `item_quality_set`, `item_quality_unique`, `inventory_page_stash`, `inventory_grid_sentinel` |
| `core.fn` | `parse_cheatsettings`, `check_inventory_page`, `encounter_cheat_helper`, `map_id_ranges`, `is_loader_plugin_message`, `log` |
| `core.mutex` | `hosting` |
| `core.flag` | `startup_suppress`, `cheatsettings_dirty`, `host_override_active`, `extended_limits`, `reload_restart_active` |
| `core.config` | `game_port`, `automatic_port_mapping` |
| `core.settings` | `stash_set_materials_limit` |
| `core.tls` | `capture_mode`, `capture_handle`, `capture_buffer`, `capture_limit`, `capture_offset` |

### 16.1 Required bindings

The group's descriptor lists the bindings it cannot run without, in this order:
`game.fn.platform_factory`, `parse_launch_params`, `begin_thread`, `text_locale`, `audio_locale`,
`memory_budget`, `table_bin_build`, `native_game_task`, `key_down`, `key_up`, `panel_186`,
`panel_187`, `panel_188`, `panel_189`, `panel_190`, `panel_1068`, then the four
`game.field.archive_request.*` fields (§5.1), then the encounter, input and language-pack bindings in this order:
`game.fn.broadcast_to_clients`, `room_level_id`, `room_level_id_drlg`, the field `game.field.level_table`,
then `game.fn.spawn_monster_minions`, `monster_treasure_class`,
`apply_monster_tier`, `roll_monster_modifiers`, `assign_monster_modifier`, `register_input_handler` and
`enumerate_language_pack`, then `game.fn.keybind_panel_build_list`, `keybind_panel_on_message`, `keybind_assign`,
`keybind_clear`, `keybind_action_name`, `keybind_key_text`, `keybind_is_bound`, the constant
`game.const.server_manager.start_listener_slot`, then `game.fn.net_client_session_start`,
`mp_panel_refresh_password`, `mp_panel_on_message` and `mp_panel_build_text`. `game.fn.label_set_text` (§8.2), `game.field.level_entry.activation_count` (§11.10) and `game.fn.net_address_to_text` (§9.6) and `game.fn.log_message` (§15) are deliberately absent. Each entry names the kind it expects: function for
the `game.fn.*` names, field for the `game.field.*` names. A binding counts as bound only when it
is present with exactly that kind, and a function binding must also be non-null. A `game.fn.*`
name bound as a field or constant, or a `game.field.*` name bound as a function, is unbound.
Ordinal 168 decides whether its four fields are bound by the same rule. Each of the function
exports, if called while its binding is unbound anyway, logs `<Export>: game.fn.<name> is unbound`
at ERROR and returns a neutral value (0, null, or `0xFFFFFFFF` for the locale indices). `ol_cr_first_unbound_required(bindings)` returns the first listed name
that is absent, bound with another kind, or bound to a null function, or null when all are set. A host calls it before
`ol_cr_register_all` and refuses to attach, naming the binding, while it returns a name.

## 17. Synthetic test vectors

### 17.1 Fakegame vectors

Each vector uses a minimal fakegame stub that provides the binding registry and
returns fixed values for all `game.slot.*` and `game.fn.*` calls.

#### V15-01: Startup-suppress gate

**Setup:** `core.startup_suppress = true`.
**Call:** ordinal 119 with any arguments.
**Expected:** returns 0 immediately. `game.slot.suppressed_119` is never called.

**Setup:** `core.startup_suppress = false`.
**Call:** ordinal 119 with arguments `(a, b, c)`.
**Expected:** delegates to `game.slot.suppressed_119(a, b, c)` and returns its result.

#### V15-02: Cheat-settings dirty reload

**Setup:** `core.cheatsettings_dirty = false`.
**Call:** ordinal 101.
**Expected:** returns immediately; `core.fn.parse_cheatsettings` is not called.

**Setup:** `core.cheatsettings_dirty = true`.
**Call:** ordinal 101.
**Expected:** `core.fn.parse_cheatsettings` is called once; `core.cheatsettings_dirty`
is false on return.

#### V15-03: Session ordinals registered

109 and 110 are registered. The behaviour vectors S1–S20 are in `tests/noname/test_session.cpp`: they cover the 108
reset (end-game state, both re-applies, the stash-tab reset), the log, the cheat policy with all 20 bytes for both
the game byte, the mod marker and an unbound game byte, the 209 press and what it remembers, the 210 forward, the 109/110 table, 216, the automap re-apply (including a blocked
toggle and the closed default), the item-names re-apply in toggle mode, hold mode and when already matching, and
the unbound paths.

#### V15-04: Protocol byte

**Setup:** session struct with `game.field.session.protocol_byte = 0x00`, synthetic `game.const.protocol_marker = 0xA5`.
**Call:** ordinal 137 with that session.
**Expected:** `game.field.session.protocol_byte` is `0xA5`. `game.slot.protocol_original` was called.

#### V15-05: Host parameter override

**Setup:** `core.host_override_active = true`, stored host string = `"192.168.1.42"`.
**Call:** ordinal 207 with `ctx`, `"original_host"`, ...
**Expected:** the 3rd argument passed to `game.slot.host_param_original` is `"192.168.1.42"`.

**Setup:** `core.host_override_active = false`.
**Call:** ordinal 207 with `ctx`, `"original_host"`, ...
**Expected:** `game.slot.host_param_original` receives `"original_host"` unchanged.

#### V15-06: Plugin message passthrough

**Setup:** `core.fn.is_loader_plugin_message(frame)` returns true.
**Call:** ordinal 192 with that frame.
**Expected:** returns true. `game.slot.frame_passthrough` is never called.

**Setup:** `core.fn.is_loader_plugin_message(frame)` returns false.
**Call:** ordinal 192 with that frame.
**Expected:** `game.slot.frame_passthrough` is called; its return value is returned.

#### V15-07: TLS write capture

**Setup:** `tls.capture_mode = true`, `tls.capture_handle = H`, buffer capacity 256 bytes.
**Call:** ordinal 219 with handle `H`, 100 bytes of data.
**Expected:** 100 bytes appended to `tls.capture_buffer`. Returns success. Game slot not called.

**Setup:** `tls.capture_mode = true`, `tls.capture_handle = H`, buffer has 10 bytes remaining.
**Call:** ordinal 219 with handle `H`, 100 bytes of data.
**Expected:** 10 bytes appended. `*written = 10`. Returns success.

**Setup:** `tls.capture_mode = false`.
**Call:** ordinal 219 with any handle.
**Expected:** delegates to `game.slot.write_original`.

#### V15-08: Inventory-grid stub (ordinal 1047)

**Setup:** `core.fn.check_inventory_page(rsi_value)` returns true for `game.const.inventory_page_stash` (synthetic value `12`), synthetic `game.const.inventory_grid_sentinel = 0x80000000`.
**Call:** ordinal 1047 at a site where `rsi` holds `game.const.inventory_page_stash`.
**Expected:** returns `game.const.inventory_grid_sentinel`.

**Setup:** page is not `game.const.inventory_page_stash`.
**Call:** ordinal 1047.
**Expected:** delegates to `game.slot.inventory_grid`.

#### V15-09: Extended limit (ordinal 1342)

**Setup:** `core.flag.extended_limits = true`.
**Call:** ordinal 1342.
**Expected:** returns `0xffff`.

**Setup:** `core.flag.extended_limits = false`.
**Call:** ordinal 1342.
**Expected:** returns `0x100000`.

#### V15-10: Table accessor bounds (ordinal 1361)

**Setup:** table A has 10 entries.
**Call:** ordinal 1361 with index 5.
**Expected:** returns a non-null pointer to entry 5. Lock was acquired and released.

**Call:** ordinal 1361 with index 100.
**Expected:** `game.fn.fatal_error` is called. The function does not return.

#### V15-11: Monster-death dispatch with fault isolation (ordinal 1370)

**Setup:** 3 plugins registered. Plugin B's callback throws an exception.
**Call:** ordinal 1370 with a valid unit and killer.
**Expected:** plugin A's callback runs. Plugin B's exception is caught and logged.
Plugin C's callback still runs. No exception propagates to the caller.

#### V15-12: Platform factory pass-through

**Setup:** `game.fn.platform_factory` records its arguments, writes the configured record through
`out` and returns `out`.
**Call:** ordinal 125 with `(ctx, &platform)`, the factory writing mode 1.
**Expected:** the factory is called once with `ctx` and `&platform`; the export returns
`&platform`; `platform == 1`; one INFO line containing `mode 1 (PC)`.
**Call:** ordinal 125 again, the factory writing an aligned table address (mode 0).
**Expected:** the record is returned unchanged; one WARN line containing `mode 0 is Steam mode;
Steam mode is not supported`.
**Call:** ordinal 125 again, the factory writing mode 3, then mode 2.
**Expected:** mode 3 logs the same Steam WARN line; mode 2 logs one WARN line containing
`mode 2 is unknown` and nothing about Steam.

#### V15-13: Boot-path forwards

**Setup:** each of the nine forward bindings records its arguments and returns a known value.
**Call:** ordinals 111, 223, 126, 184, 183, 108, 159 and 196 with distinct arguments.
**Expected:** each binding is called once with the arguments unchanged; each export returns the
binding's value unchanged. Only 108 logs: its INFO line, then ERRORs for the unbound `game.var.debug_disabled` and
`game.fn.set_cheats_enabled`.

#### V15-16: Title panels and UI loaders

**Setup:** the six panel bindings, the three loader slots and `excel_read_archive` record their
arguments; the loader slots return true, false, true.
**Call:** ordinals 186–190, 1068, 102, 103, 105 and 122 with distinct arguments.
**Expected:** each binding is called once with the arguments unchanged; 102, 103 and 105 return
true, false, true; nothing is logged.
**Call:** 186, 1068 and 102 with nothing bound.
**Expected:** 102 returns false; two ERROR lines naming `game.fn.panel_186` and `game.fn.panel_1068`.
**Call:** 186–190 with nothing bound.
**Expected:** five ERROR lines, each led by the export's registered name: `MainMenuPanelHook186`,
`MainMenuPanelHook187`, `MainMenuPanelHook188`, `ControllerOverlayHook189`, `ControllerOverlayHook190`.

#### V15-17: TXT "Expansion" row test

**Setup:** header `Name\0Value\0`, rows `Expansion\0\0` and `Sword\0\0`, two columns.
**Expected:** 0 for the `Expansion` row, 1 for `Sword`, 1 at the header itself.
**Expected:** 1 for a null cursor, a null reader, a null base, a cursor at `base + size`, and a cursor before `base`.
**Expected:** 0 for a cursor at `base` when the first field there is `Expansion`.
**Setup:** header `*note\0Name\0`. **Expected:** the second column decides (0 for `Expansion`);
with one column or zero columns, 1. With only comment columns, 1.
**Expected:** 1 for `Expansions`, `Expansio`, a field ending in a newline, and an unterminated field.
**Call:** the 1344 export itself, found by ordinal and by its registered name `TxtExpansionRowTest`,
on Windows entered with the reader in `rsi` and `rdx` cleared.
**Expected:** the same results as the direct calls.

#### V15-15: Archive-manager storage selection

**Setup:** the four request fields are bound to test offsets. `game.slot.casc_archive_init`
records the two storage bytes it sees.
**Call:** ordinal 168 with build-info path `.Build.Info` and a data directory without `.build.config`.
**Expected:** the game sees `app_id_backed = 1, static_config = 0`; the same afterwards; one INFO line.
**Call:** the same, with `.build.config` present as a file.
**Expected:** the game sees `1, 1`; afterwards `0, 1`.
**Call:** the same, with `.build.config` as a directory.
**Expected:** the game sees `1, 0`.
**Call:** a build-info path not ending in `.build.info`, with the request bytes `0, 1`.
**Expected:** the bytes stay `0, 1`; nothing is logged.

#### V15-14: Audio locale range and the budget record

**Call:** ordinal 127 with the game returning 12, then 13, then `0xFFFFFFFF`.
**Expected:** 12, 0, 0.
**Call:** ordinal 185 with a five-word record and value `0x42`, then with null.
**Expected:** words 0–3 are `0x42, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF`; word 4 is untouched; the
null call does nothing.

#### V15-18: String file loader

**Setup:** `game.slot.load_string_file` records its arguments and returns a set value.
**Call:** ordinal 161 (also found by its registered name `LoadStringFile`) with
`data/local/lng/strings-legacy/mercenaries.json` and set 1, the slot returning true; then with
`data/local/lng/strings/mercenaries.json` and set 0, the slot returning false.
**Expected:** true, then false; the slot sees each path pointer and set unchanged; nothing is logged.

#### V15-19: CASC and archive wrappers forward to their game slots

**Setup:** the slots of 165, 166, 179, 181, 133, 134 and 160 are bound to fakes that record their
arguments; the CASC fakes return distinct values, the archive fakes distinct objects.
**Call:** each CASC ordinal with four arguments; each archive ordinal with one path.
**Expected:** each fake is called once with the arguments unchanged, and each export returns its
fake's result unchanged; nothing is logged.

#### V15-Q7-1: Encounter and title forwards

**Setup:** every binding of §11.10, §8.2, §7.2 and §4.4 is bound to a fake that records its arguments and returns
a fixed value.
**Call:** 1111, 1145, 1146 (difficulty 0 and 2, alt 0 and 1), 1147 (four distinct values after the unit), 1164
(`a` 0, then `lo`, `hi` and a context pointer), 1165, 113, 121 and 130 (locale 0 and 7), each with distinct
arguments.
**Expected:** each fake is called once per call with every argument in its own position, stack arguments
included; 1146 returns the fake's 16-bit value; 130 leaves the callable's bytes unchanged; nothing is logged.

#### V15-Q7-2: Room activation

**Setup:** a level table with entries for levels 1 and 5 (counters 0), a room for each whose map-level id is 1 and
2, and the two level-id fakes.
**Call:** 1117 with the first room, then the second, then the first four more times.
**Expected:** results 1, 2, 1…; the counters end at 5 and 1 and no other byte of an entry changes. A null game or
room, an id of 0, a negative id, 0x10000, a null table, or an id with no entry returns 0 and leaves every counter
as it was; a map-level id of 0 or below returns 0 after the counter has moved. A counter at its maximum wraps
to 0.

#### V15-Q7-3: No-ops

**Setup:** no binding set.
**Call:** 1071, 112 and 114 with memory-filled arguments.
**Expected:** nothing is called, nothing is logged and no argument byte changes.

#### V15-Q7-2b: Room activation without the counter field

**Setup:** as V15-Q7-2, with `game.field.level_entry.activation_count` unbound.
**Call:** 1117 three times.
**Expected:** the same level ids as V15-Q7-2, every counter and every other entry byte unchanged, and exactly one
WARN line naming the field. The zero-result cases of V15-Q7-2 still return 0 and log nothing more.

#### V15-Q7-5: Key-binding panel, TCP/IP and multiplayer-panel forwards

**Setup:** every binding of §7.5, §7.6, §8.4, §8.6, §9.3 and §9.6 is bound to a fake that records its arguments; the
start-listener constant is 16 and `mgr` points at a method table of four distinct methods.
**Call:** 197–203 (slots 0–5, `flag` both ways), 205 with port 4000 and with 0xFFFF, 206 (null and non-null host),
211 (both bools), 213 with a hundred messages, 214 and 215.
**Expected:** each fake is called once per call with every argument in its position; the bool and string results come
back unchanged; 199 leaves `*err_out` as set; 205 calls only the method at byte offset 16 (the same holds for 0, 8
and 24); 214 leaves the panel's bytes unchanged.

#### V15-Q7-6: Optional 215, no-ops and the assert report

**Setup:** `game.fn.net_address_to_text` unbound.
**Call:** 215 three times with different arguments; 107 with no arguments and with six; 124 and 218 (with two floats).
**Expected:** 215 returns the same non-null empty string each time, leaves `buf` unchanged, and logs exactly one
WARN line naming the binding; 107 returns false each time; 124 and 218 change nothing and log nothing.

#### V15-Q7-7: Renderer warning (222)

**Setup:** `game.fn.log_message` bound to a fake that formats its message.
**Call:** 222 with (`"Moor"`, 7), (`"Fen"`, -2) and (null, 0).
**Expected:** three logger calls at level 4, naming plane 7 and `'Moor'`, plane -2 and `'Fen'`, and `'(null)'`. With the
binding unbound, the same calls log nothing and do nothing.

#### V15-Q7-3b: Failures inside an export

**Setup:** a log sink that throws, or a game routine that throws.
**Call:** each forward with its binding unbound (log sink) or bound (game routine); 1117 with its counter field
unbound.
**Expected:** no exception leaves any export; each returns its failure value (nothing, false, null, an empty string or 0).
A failing warning about the unbound counter does not change 1117's result: it still returns the level id. Eight
threads calling 1117 on distinct games with the counter unbound log one warning in total, and every call returns its
level id; 113's unbound warning is likewise logged once across threads.

#### V15-Q7-4: Missing bindings

**Setup:** all bindings of V15-Q7-1 except one.
**Call:** the dependent export.
**Expected:** for each required binding, `ol_cr_first_unbound_required` returns its name while it is the only one
missing, and the export (if called anyway) logs one ERROR line naming it, calls nothing and returns 0. With
`game.fn.label_set_text` missing, 113 called five times logs one ERROR line and calls nothing, and the binding is not
in the required list.

### 17.2 Zero-game / zero-CASC vectors

These vectors test behaviour when game bindings are absent or return null.

#### V15-Z01: CASC and archive wrappers with null game slots

**Setup:** none of the slots of 165, 166, 179, 181, 133, 134 and 160 is bound.
**Call:** each of those ordinals once, then ordinal 172.
**Expected:** 0 or null from each; seven ERROR lines, each naming its export and its
`game.slot.*` binding; 172 returns 0 and logs nothing.

#### V15-Z02: Archive open with empty CASC

**Setup:** no CASC storage mounted; `game.slot.archive_open_logged` returns null.
**Call:** ordinal 160 with `"data/test.bin"`.
**Expected:** returns null.

#### V15-Z03: Startup stage without game context

**Setup:** null game context.
**Call:** ordinal 100 (MainInit).
**Expected:** `game.fn.fatal_error` is called with an appropriate message. Does not return.

#### V15-Z04: Console input with no queued text

**Setup:** both debug queues are empty; `TakeDropped()` returns 0 for both.
**Call:** ordinal 104 (console frame).
**Expected:** returns without printing any lines.

#### V15-Z05: Table accessor with zero-capacity table

**Setup:** table A has capacity 0.
**Call:** ordinal 1361 with index 0.
**Expected:** `game.fn.fatal_error` is called.

#### V15-Z06: Platform factory unbound

**Setup:** `game.fn.platform_factory` is absent; `platform = 7`.
**Call:** ordinal 125 with `(null, &platform)`.
**Expected:** returns `&platform`; `platform` is still `7`; one ERROR line naming
`game.fn.platform_factory`. `ol_cr_first_unbound_required` on the same bindings returns
`"game.fn.platform_factory"`, and null once it is bound.

#### V15-Z07: Boot-path forwards unbound

**Setup:** none of the nine forward bindings is set.
**Call:** each forward ordinal once.
**Expected:** 0 or null from each, `0xFFFFFFFF` from 126 and 127; one ERROR line naming each forward's
`game.fn.*` binding, plus 108's INFO line and its ERRORs for the two unbound debug-policy bindings.

#### V15-Z08: Archive-manager request fields unbound

**Setup:** the four request fields are absent.
**Call:** ordinal 168 with a `.build.info` request whose bytes are `0, 1`.
**Expected:** the game is still called and sees `0, 1`; one ERROR line saying the archive request
fields are unbound.

#### V15-Z09: String file loader unbound

**Setup:** `game.slot.load_string_file` is absent.
**Call:** ordinal 161 with `data/local/lng/strings/ui.json` and set 0.
**Expected:** false; one ERROR line `LoadStringFile: game.slot.load_string_file is unbound`.
