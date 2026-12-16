# D2RCore compatibility spec — Group 15: Internal NONAME slots

Exports: 141 (140 game-imported, 1 not game-imported). Target directory: `compat/d2rcore/noname/`.
The shared-stash tab ordinals 135, 136 and 138–143 are listed below for reference but are registered by
the stash group (`stash-tabs.md`).

## 0. Conventions

- **Interface facts.** Ordinals, calling conventions and signatures come from the export table of
  D2RCore.dll 1.3.1-beta. All 149 exports are unnamed (NONAME); only their ordinals identify them.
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
credential access, self-packer interaction, or volume-serial access. None of the slots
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
- **Stash group (`stash-tabs.md`):** ordinals 135, 136 and 138–143 live there. Ordinal 108 resets its
  tab state at game creation, and 108 and 111 write the `add_shared_tabs` setting into the launch
  parameters through it.

## 1. Complete ordinal index

149 ordinals, of which this group registers 141 (the eight **STASH** rows are the stash group's). Category abbreviations: **INIT** = startup stage, **LOCALE** = locale/language,
**CASC** = CASC/TACT diagnostics wrapper, **EXCEL** = Excel/archive, **CONFIG** = configuration,
**UI** = user interface, **INPUT** = input/key handling, **DIAG** = diagnostics/logging,
**NET** = network/hosting, **LOGIC** = game logic, **PLUGIN** = plugin host, **STUB** = register-
adapter stub, **RENDER** = render maths, **TASKS** = package-cache async operations, **TIME** = time conversion,
**ITEMS** = item display setting, **STASH** = shared-stash tab hook registered by the stash group.

| Ordinal | Category | Calling conv | Brief | In-scope |
|-|-|-|-|-|
| 100 | INIT | `__cdecl` | `int32 (int32, void*, void*)`; forwards to `game.fn.client_main_loop`, returns its exit status (§2.3) | yes |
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
| 111 | LOCALE | `__cdecl` | Parse launch parameters: forwards to the game's parser, applies launch-param toggles and locale overrides (§4.1) | yes |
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
| 126 | LOCALE | `__cdecl` | Text locale index: configured override or game's text locale (§4.2) | yes |
| 127 | LOCALE | `__cdecl` | Audio locale index: configured override or game's audio locale, preserving `0xFFFFFFFF` when out of range (§4.2) | yes |
| 128 | LOCALE | `__cdecl` | Locale data-path builder | yes |
| 129 | LOCALE | `__cdecl` | Locale data-path builder | yes |
| 130 | LOCALE | `__cdecl` | Language-pack enumeration: forwards to the game (§4.4) | yes |
| 131 | LOCALE | `__cdecl` | Locale setter (not game-imported) | **no** (out of scope) |
| 132 | LOCALE | `__cdecl` | Apply the text locale through the game's setter, with loader and launcher overrides | yes |
| 133 | EXCEL | `__cdecl` | `void* (const char*, bool)`; archive-open wrapper (forwards to game slot) | yes |
| 134 | EXCEL | `__cdecl` | `void* (const char*, bool)`; archive lookup by name | yes |
| 135 | STASH | `__cdecl` | Shared-stash tab step (stash group) | yes |
| 136 | STASH | `__cdecl` | Model-component create; skips tab bodies (stash group) | yes |
| 137 | NET | `__cdecl` | Set protocol byte then delegate to game slot | yes |
| 138 | STASH | `__cdecl` | Stash panel selects the shown tab (stash group) | yes |
| 139 | STASH | `__cdecl` | Client unit translation; hides items of other tabs (stash group) | yes |
| 140 | STASH | `__cdecl` | Render-entity release; swallows detached handles (stash group) | yes |
| 141 | STASH | `__cdecl` | Shared-tab list; drops empty tabs (stash group) | yes |
| 142 | STASH | `__cdecl` | Pure forward (stash group) | yes |
| 143 | STASH | `__cdecl` | Unit definition load; placeholder for tab bodies (stash group) | yes |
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
| 164 | INIT | `__cdecl` | Render context; applies legacy-graphics keybind override after stage forward (§2.2) | yes |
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
| 193 | PLUGIN | `__cdecl` | Plugin channel: wrap the server's per-connection receive dispatcher; returns the decoder status (§12.1.2) | yes |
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
| 212 | UI | `__cdecl` | Multiplayer panel: refresh the game-name text | yes |
| 213 | UI | `__cdecl` | Multiplayer game panel message handler; forwards every message (§8.7) | yes |
| 214 | NET | `__cdecl` | Multiplayer game panel: applies automap HUD flags, forwards to info-text builder, and post-processes info text (§9.6) | yes |
| 215 | NET | `__cdecl` | Multiplayer game panel: host-address line; forwards when bound (§9.6) | yes |
| 216 | LOGIC | `__cdecl` | Toggle the automap and remember its state for the next game (`session.cpp`) | yes |
| 217 | ITEMS | `__cdecl` | Floor-item label limit from `[d2rcore.items] floor_item_display_limit` | yes |
| 218 | LOGIC | `__cdecl` | Debug overlay layout step: no-op that takes the two layout floats (§11.7) | yes |
| 219 | EXCEL | `__cdecl` | Write-style hook; captures BIN output in TLS buffer | yes |
| 220 | RENDER | `__cdecl` | Planar-reflection system: transform a bounding box by a matrix | yes |
| 221 | RENDER | `__cdecl` | Planar-reflection system: world box and centre of a reflection plane | yes |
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
| 1106 | STUB | register (`ecx`, `edx`, `rdi`) | Register-adapter stub; set or unique item row pointer for ids < 65536 | yes |
| 1111 | LOGIC | `__cdecl` | Game-wide message broadcast: forwards (§11.10) | yes |
| 1117 | LOGIC | `__cdecl` | Room activation: counts the activation, returns the room's level id (§11.10) | yes |
| 1135 | LOGIC | `__cdecl` | Query game slot; on false, clear and release | yes |
| 1145 | LOGIC | `__cdecl` | After a monster spawn, spawn its minions: forwards (§11.10) | yes |
| 1146 | LOGIC | `__cdecl` | Monster treasure-class selection: forwards, returns its result (§11.10) | yes |
| 1147 | LOGIC | `__cdecl` | Apply a unique or champion monster's tier settings: forwards (§11.10) | yes |
| 1164 | LOGIC | `__cdecl` | Roll a unique or champion monster's random modifiers: forwards (§11.10) | yes |
| 1165 | LOGIC | `__cdecl` | Add one modifier to a monster and run its handler: forwards (§11.10) | yes |
| 1342 | STUB | register (`r13`, `eax`) | Register-adapter stub; returns save-buffer limit by flag in r13 and eax | yes |
| 1344 | STUB | register (`rcx`, `rsi`) | Register-adapter entry `TxtExpansionRowTest`; reads the row cursor from rcx and the TXT reader from rsi, no usable arguments | yes |
| 1361 | TASKS | `__cdecl` | Cancel and drain a game task container at teardown | yes |
| 1362 | TASKS | `__cdecl` | Cancel one async operation by id unless this thread drains that manager | yes |
| 1367 | TASKS | `__cdecl` | Cancel method of the span-stream download operation; also completes it | yes |
| 1368 | TASKS | `__cdecl` | Completion filter for package-cache data requests | yes |
| 1369 | TIME | `__cdecl` | Nanoseconds to Winsock `timeval` for the network poll loop | yes |
| 1370 | PLUGIN | `__cdecl` | Run the game's monster-death routine, then send the 56-byte event to plugin listeners | yes |

**Totals:** 149 ordinals. 148 in-scope (game-imported), 1 out-of-scope (131, not game-imported). This
group registers 141 of them; the stash group registers the eight **STASH** ordinals (135, 136, 138–143).

## 2. Startup stages (ordinals 106, 144–158, 162–164, 204)

These 20 ordinals are the game's own startup steps. The game calls each of them, in its fixed start-up order, in
place of calling the step's code directly; the step's code is the *stage original*. Ordinal 100 (MainInit) is
specified separately and is not covered by this section.

### 2.1 Forwarding contract

Each stage:
1. Logs a one-line init message through the core log sink: `"[InitStage] <label>"` (`core.fn.log_init_stage`).
2. Calls its stage original, bound as a `game.fn.*` function (§2.3), with every argument the game passed, each at
   its own width.
3. Returns the original's result unchanged.

The stage never calls the original before it logs, never drops, reorders or widens an argument, and never alters the
result. An argument that is an `int` in the game is a 32-bit parameter: the upper half of its register is undefined
and is not forwarded. Pointers are full 64-bit values.

The stage originals are required bindings (§16.1). If one is unbound anyway, the stage logs
`<Label>: game.fn.<name> is unbound` at ERROR and returns zero (false, null).

### 2.2 Call shapes

| Ordinal | Label | Binding | Arguments from the game | Result the game reads |
|-|-|-|-|-|
| 106 | `UIExtensions` | `stage_ui_extensions` | none | none |
| 144 | `ConsoleAndPlugins` | `stage_console_and_plugins` | `int32`, pointer | none |
| 145 | `MountArchives` | `stage_mount_archives` | pointer | **`bool`** |
| 146 | `CommonDataOverlay` | `stage_common_data_overlay` | pointer | **`bool`** |
| 147 | `FrontendLaunchTask` | `stage_frontend_launch_task` | pointer, `int32`, pointer | **pointer** |
| 148 | `PlatformServices` | `stage_platform_services` | `int32`, pointer | none |
| 149 | `NetworkInit` | `network_init` | none | none |
| 150 | `TaskManager` | `stage_task_manager` | pointer, pointer | none |
| 151 | `JobSystem` | `stage_job_system` | pointer | none |
| 152 | `HuffmanTables` | `stage_huffman_tables` | none | none |
| 153 | `LanguageSettings` | `stage_language_settings` | none | none |
| 154 | `StartupAction` | `stage_startup_action` | pointer, pointer | none |
| 155 | `InputEvents` | `stage_input_events` | pointer, `int32`, `int32` | none |
| 156 | `UISystem` | `stage_ui_system` | none | **`bool`** |
| 157 | `SoundTables` | `stage_sound_tables` | none | none |
| 158 | `UIPanels` | `stage_ui_panels` | none | none |
| 162 | `StringTables` | `stage_string_tables` | none | none |
| 163 | `GraphicsContext` | `stage_graphics_context` | pointer, pointer | **`int32`** (tested for zero) |
| 164 | `RenderContext` | `stage_render_context` | pointer | none |
| 204 | `Shutdown` | `stage_shutdown` | none | none |

The five results the game reads keep their width: 145, 146 and 156 return a `bool`, 147 a pointer and 163 an
`int32`. The other stages' results are not read at any game site. They still return the original's full register
(`intptr_t`), so a result read at a site that was not seen reaches the game unchanged.

After forwarding to `game.fn.stage_render_context`, ordinal 164 (`RenderContext`) invokes
`ol_cr_noname_apply_rotw_legacy_graphics_keybind()` (also exported for host stage overrides). When
`core.settings.player_always_enable_rotw_legacy_graphics_keybind()`, `game.fn.get_render_context`, and
`game.field.render_context.rotw_legacy_graphics` are bound and the setting is true, it writes `1` to that byte on the
returned render context if non-null. All three bindings are optional.

### 2.3 MainInit (ordinal 100)

```
int32_t main_init(int32_t a, void* b, void* c)
```

Ordinal 100 is the one stage that does not take a single game context. The game's start-up routine passes its own
three incoming values: a 32-bit integer, then two pointers. Argument 1 is a 32-bit integer, not a pointer: its upper
register half is garbage. Arguments 2 and 3 are full 64-bit pointers.

The core logs the `MainInit` stage, applies the boot debug policy below, then forwards all three arguments
unchanged to `game.fn.client_main_loop` and returns its int32 result unchanged.

Boot debug policy. At `MainInit`, the core resolves two related states — whether the debug-mode **feature is allowed**
(`ol_cr_session_is_debug_mode_allowed()` and the shared `ol_cr_seam` flag `ol_cr_debug_mode_is_feature_allowed()`) and
whether debug mode **starts active at boot** (`game.var.debug_disabled = 0`) — in strict precedence order (highest to
lowest):

1. **Mod opt-out and host policy:** if `core.debug.mod_disabled_debug` (optional `bool (*)(void)`, true when the active
   mod ships `data/global/.DISABLE_DEBUG`) or `core.debug.policy_disabled_debug` (optional host-provided policy callback
   `bool (*)(void)`) is bound and returns true, the feature is **disabled**, debug mode starts **OFF** at boot, and
   runtime enabling is refused.
2. **CLI launch flags:** scanning the command line returned by `GetCommandLineA` (ordinal 2073) for ASCII
   case-insensitive whole tokens `-no_debug_mode` / `--no-debug-mode` and `-debug_mode` / `--debug-mode`, the **last
   matching token wins**. Matching `compat/mapper` CLI parsing, the scanner skips value tokens of known value-taking
   launcher options (`-mod`, `--mod`, `--image`, `--manifest`, `--config`, `--plugin-dir`, `--log`, `--profile`,
   `--game-dir`, `--data-policy`) before `--` and `-mod` after `--`:
   - `-debug_mode` / `--debug-mode`: **feature allowed**, starts **ON (active immediately)** at boot (overriding
     `[core] debug_mode = false`).
   - `-no_debug_mode` / `--no-debug-mode`: **feature disabled**, starts **OFF** at boot, and runtime enabling is refused.
3. **Config setting (`[core] debug_mode`):** if `core.settings.debug_mode` (optional `bool (*)(void)`, backed by
   `[core] debug_mode` in `OpenLoader.toml`, default `true`) is bound (or defaulted to `true` when unbound):
   - `true` (default): **feature allowed**, starts **OFF** at boot (normal clean screen, cheats off, debug toggles
     zeroed). `compat/d2rcore` provides `ol_cr_session_handle_debug_mode_command()` and the built-in `pluginsdk`
     `debug_mode` command (`ExecuteConsoleCommand`), which an embedding host may wire to the in-game console to turn
     debug mode ON or back OFF while in-game.
   - `false`: **feature disabled**, starts **OFF** at boot, and runtime enabling is refused.

When `game.var.debug_disabled` is unbound, `MainInit` logs `MainInit: game.var.debug_disabled is unbound` at ERROR and
writes nothing. Otherwise: when resolved OFF at boot, it writes `1` to `game.var.debug_disabled` and `0` to the 20 bytes
`game.var.debug_toggle.0` to `.19`; when resolved ON at boot (explicit `-debug_mode` / `--debug-mode` not overridden by
mod opt-out or host policy), it writes `0` to `game.var.debug_disabled` and logs INFO. While debug mode is active,
the game draws its debug menu bar. The main loop runs until the game exits; its result is the game's exit status, which
the game stores, runs its own shutdown calls and then returns from its own start-up routine.

`game.fn.client_main_loop`, `int32_t (int32_t, void*, void*)`, is a **required binding** (§16.1). If it is unbound
anyway, 100 logs `MainInit: game.fn.client_main_loop is unbound` at ERROR and returns `0`.

### 2.4 Init-stage game bindings

Every binding is `game.fn.<name>`, a function, and every one is a required binding (§16.1).

| Binding | Used by |
|-|-|
| `stage_ui_extensions` | 106 |
| `stage_console_and_plugins` | 144 |
| `stage_mount_archives` | 145 |
| `stage_common_data_overlay` | 146 |
| `stage_frontend_launch_task` | 147 |
| `stage_platform_services` | 148 |
| `network_init` | 149 |
| `stage_task_manager` | 150 |
| `stage_job_system` | 151 |
| `stage_huffman_tables` | 152 |
| `stage_language_settings` | 153 |
| `stage_startup_action` | 154 |
| `stage_input_events` | 155 |
| `stage_ui_system` | 156 |
| `stage_sound_tables` | 157 |
| `stage_ui_panels` | 158 |
| `stage_string_tables` | 162 |
| `stage_graphics_context` | 163 |
| `stage_render_context` | 164 |
| `stage_shutdown` | 204 |
| `client_main_loop` | 100 |

### 2.4 A host that supplies its own stage

A host may supply its own export for a stage ordinal, for example to run extra work around the game's stage or to
patch an argument. **The host's export wins; the public wrapper is not called.** Two mechanisms give this result, and
both leave the neighbouring stages on their public wrappers:
- A host that registers its own export for the ordinal *before* `ol_cr_register_noname` runs keeps it: the export
  table refuses a second registration for an ordinal, so the group's registration for that ordinal is a no-op.
- A host that dispatches through its own slot table replaces the slot after registration.

Because the host's export replaces the wrapper whole, it is responsible for everything the wrapper does: logging the
stage and forwarding the call to the stage original. The wrapper and the host's export never both run for one call,
so the original runs once.

### 2.5 Order of the stages

The game runs the stages in this order:

| Call order | Ordinal | Label |
|-|-|-|
| 1 | 145 | `MountArchives` |
| 2 | 146 | `CommonDataOverlay` |
| 3 | 153 | `LanguageSettings` |
| 4 | 162 | `StringTables` |
| 5 | 157 | `SoundTables` |
| 6 | 163 | `GraphicsContext` |
| 7 | 164 | `RenderContext` |
| 8 | 148 | `PlatformServices` |
| 9 | 149 | `NetworkInit` |
| 10 | 150 | `TaskManager` |
| 11 | 151 | `JobSystem` |
| 12 | 152 | `HuffmanTables` |
| 13 | 155 | `InputEvents` |
| 14 | 156 | `UISystem` |
| 15 | 158 | `UIPanels` |
| 16 | 106 | `UIExtensions` |
| 17 | 154 | `StartupAction` |
| 18 | 147 | `FrontendLaunchTask` |
| 19 | 100 | `MainInit` |
| 20 | 144 | `ConsoleAndPlugins` |
| 21 | 204 | `Shutdown` |

`Shutdown` runs during process teardown, not during the init sequence.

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
`game.fn.parse_launch_params(argc, argv, params)` with all three arguments unchanged, have the stash group write
`add_shared_tabs` into `params` (`stash-tabs.md` §3), apply optional loader overrides below, and return the parse
result unchanged:

1. **Launch-parameter toggles (optional bindings).** When `params` is non-null, each toggle writes `1` to its byte
   field only if that byte is still `0` after parsing (so explicit CLI flags win):
   - `core.settings.always_generate_new_maps` → `game.field.launch_params.reset_offline_maps`
   - `core.settings.player_enable_respec` → `game.field.launch_params.enable_respec`
   - `core.settings.player_always_enable_rotw_legacy_graphics_keybind` → `game.field.launch_params.rotw_legacy_graphics`
2. **Locale overrides (optional bindings).** Resolve `[d2rcore.locale] text_locale` and `audio_locale` from
   `core.settings.text_locale` / `core.settings.audio_locale` (falling back to legacy `core.config.text_locale` /
   `core.config.audio_locale` when unbound) through `game.fn.locale_code_to_index` (valid indices `0..12`; any
   non-empty invalid code logs a `WARN` and is ignored). Explicit CLI `-locale` (`params +
   game.field.launch_params.locale_code`) is left intact:
   - If `text_locale` resolves to a valid index, call `game.fn.set_text_locale(text_idx)` when bound.
   - If `audio_locale` resolves to a valid index and `text_locale` was not set, preserve the text locale before calling
     `game.fn.set_audio_locale(audio_idx)` by calling `game.fn.set_text_locale` with the first valid index from:
     (a) `params + game.field.launch_params.locale_code` via `game.fn.locale_code_to_index`,
     (b) `game.fn.text_locale()`, (c) `game.fn.default_text_locale()`, or (d) `0` (`enUS`) if none yields a valid index,
     so the game's text-locale getter never silently falls back to `audio_locale`.
   - Call `game.fn.set_audio_locale(audio_idx)` when bound.

### 4.2 Locale indices (ordinals 126, 127) and setter (132)

```
uint32_t text_locale(void)                          // 126
uint32_t audio_locale(void)                         // 127
void apply_text_locale(int32_t text_locale_index)   // 132
```

The game treats `0xFFFFFFFF` as "no locale" and falls through cleanly to its own defaults (platform/OS locale, then
English). Both 126 and 127 read `[d2rcore.locale]` overrides via `core.settings.text_locale` /
`core.settings.audio_locale` (falling back to legacy `core.config.text_locale` / `core.config.audio_locale` when
unbound) and convert non-empty codes through `game.fn.locale_code_to_index` (valid indices `0..12`; invalid codes log
`WARN` and are ignored; an unbound lookup logs `ERROR` and ignores the code):

- **126 (`TextLocale`).** If `text_locale` resolves to a valid index `0..12`, return it directly (even if
  `game.fn.text_locale` is unbound). Otherwise, if `game.fn.text_locale` is unbound, log `ERROR` and return
  `0xFFFFFFFF`; else return `game.fn.text_locale()` unchanged.
- **127 (`AudioLocale`).** If `audio_locale` resolves to a valid index `0..12`, return it directly (even if
  `game.fn.audio_locale` is unbound). Otherwise, if `game.fn.audio_locale` is unbound, log `ERROR` and return
  `0xFFFFFFFF`; else return `game.fn.audio_locale()` when below 13 and `0xFFFFFFFF` otherwise.

132 applies a text locale through the game's own "set current text locale" setter, which only stores
the value. It returns nothing; the return register is unspecified and the game never reads it.

1. If `game.fn.set_text_locale` is unbound, log `ApplyTextLocale: game.fn.set_text_locale is unbound` at ERROR and return.
2. **Loader override.** If `[d2rcore.locale] text_locale` is set (a locale code such as `enUS`; unset by
   default), convert it with `game.fn.locale_code_to_index`. A result in 0–12 is applied instead of the
   argument. Any other result logs a `WARN` naming the code, and the code is ignored. If the lookup is
   unbound, log it at ERROR and ignore the code.
3. **Battle.net launcher override.** If there is no usable loader override, ask `game.fn.launcher_text_locale`
   (the game's reader of the launcher's `LOCALE` option; −1 outside Battle.net launcher mode or with no
   value). A result in 0–12 is applied instead of the argument. If that function is unbound, skip this step.
4. **Audio-only startup preservation.** If step 2 and 3 yield no override and ordinal 111 recorded a preserved
   text locale for an audio-only `audio_locale` configuration, a single subsequent call matching the configured
   `audio_locale` index consumes that one-shot guard and applies the preserved text locale instead (so the game's
   startup audio-to-text settings sync does not overwrite text with `audio_locale`, while later explicit user
   language selections still apply normally).
5. Otherwise apply the argument unchanged. Arguments outside 0–12 are not validated and reach the setter as they are.

The loader override comes from the host as `core.settings.text_locale` (a value-returning getter) or, when unbound,
legacy `core.config.text_locale` (a NUL-terminated string, empty when the key is unset).

### 4.3 Locale data-path builders (ordinals 128, 129)

```
uint32_t BuildLocalePath128(uint32_t ignored)
const char* BuildLocalePath129(const char* locale)
```

**128** ignores its argument, rebuilds the game's locale data-path strings in the game's own globals and
returns 1. The compat core currently only returns 1 (a stub); the path rebuild is not implemented.

**129** returns a pointer to an internal buffer containing the data path for the given locale. The buffer is
valid until the next call. Used by the archive mount to find locale-specific data directories.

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
| 167 | `FetchKeepDecision` | `game.slot.casc_fetch_keep` | Takes a fifth argument, a pointer. |
| 168 | `ArchiveManagerInit` | `game.slot.casc_archive_init` | Selects the request's storage first (§5.1). |
| 169 | `ResidencyCheck` | `game.slot.casc_residency` | — |
| 170 | `Materialize` | `game.slot.casc_materialize` | — |
| 171 | `ProgressCallback` | `game.slot.casc_progress_cb` | — |
| 172 | `PrefetchCallback` | `game.slot.casc_prefetch_cb` | — |
| 173 | `IndexManifest` | `game.slot.casc_index_manifest` | — |
| 174 | `MetadataBatch` | `game.slot.casc_metadata_batch` | Takes a fifth argument, a 32-bit integer. |
| 175 | `SelectedFiles` | `game.slot.casc_selected_files` | — |
| 176 | `MakeResidentRequest` | `game.slot.casc_make_resident_req` | Takes a fifth argument, a 64-bit value. |
| 177 | `MakeResidentWait` | `game.slot.casc_make_resident_wait` | — |
| 178 | `ResolveFileMetadata` | `game.slot.casc_resolve_metadata` | — |
| 179 | `TVFSParse` | `game.slot.casc_tvfs_parse` | — |
| 180 | `FileManifestRead` | `game.slot.casc_file_manifest` | — |
| 181 | `OpenTactPath` | `game.slot.casc_open_tact` | — |
| 182 | `FileLookup` | `game.slot.casc_file_lookup` | — |

Each wrapper's return type and parameter list match the game slot exactly, and a bound slot's
result is returned unchanged. Ordinal 181 takes a fifth argument, a `uint8_t` the game passes on the
stack, and hands it to its slot with the other four. Local storage only; no network calls.

The game's CASC mount goes through 165, 166, 179 and 181, so their slots are required in a real
host. Each wrapper's slot is on the group's required list, so the host refuses to attach while one is unbound
(fallback-to-original.md §6). A null slot at call time is a host defect: the export applies the fault ruling and
returns no made-up value, except in record mode, where it records `unbound`. Ordinal 172 has no original: it logs
and returns 0 as the reference core does, and calls no slot.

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
void* tls_archive_open(const char* path, bool flag)
```

Forwards both arguments unchanged to `game.slot.archive_open` and returns its result unchanged. The flag is a byte:
the game writes only the low byte of the register, so the upper bits are garbage and the parameter is declared
`bool`. The game routine reads it as a bool. One game site passes `0`, another a computed bool.
While the slot is unbound it logs `TLSArchiveOpen: game.slot.archive_open is unbound` at ERROR and
returns null.

### 6.3 Archive lookup by name (ordinal 134)

```
void* archive_lookup(const char* name, bool flag)
```

Looks up a named entry in the mounted archives. Forwards both arguments unchanged to `game.slot.archive_lookup`
and returns its result unchanged. The flag is a byte: the game writes only the low byte of the register, so the
upper bits are garbage and the parameter is declared `bool`.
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
uint32_t write_hook(void* const* handle, const void* buffer, uint32_t size, uint32_t* written)
```

A write-style hook used during `.d2rlnat` generation. The result is a Win32 error code, 0 for
success, as the game's write routine gives. `handle` points at the OS handle.

When `handle` is non-null, the current thread's capture mode is on (`tls.capture_mode == true`)
and `*handle` equals `tls.capture_handle`, the write is captured:

1. `written` null → `0x57`.
2. `*written = 0`. A non-zero `size` with a null `buffer` → `0x57`.
3. If the bytes do not fit under `tls.capture_limit` → `0xDF`. Nothing is copied; there is no
   partial write.
4. Append to `tls.capture_buffer`, advance `tls.capture_offset`, `*written = size`, return 0.

`tls.capture_ok` is the thread's one-byte capture status. Each `0x57` or `0xDF` above clears it.
219 never sets it: the owner of the capture sets it when the capture starts and reads it at the end.
If `capture_buffer`, `capture_limit`, `capture_offset` or `capture_ok` is unbound, a captured write
returns 1 and changes nothing.

Otherwise the four arguments go to `game.slot.write_original` and its result is returned. While
that slot is unbound the result is 1.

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

Options → Controls reaches these. Non-negative action ids are forwarded to the game with every argument unchanged.
Negative action ids belong to plugin keybindings when the corresponding optional `core.keybind.*` callback is bound
(falling back to the game routine when unbound).

| Ordinal | Prototype | Forwards to | Result |
|-|-|-|-|
| 198 | `void (Panel* p, const Message* msg)` | `game.fn.keybind_panel_on_message`; then notifies `core.keybind.panel_event` (when bound) of capture state (`rebind_action != keybind_action_none`) and `KeyBindingPanelMessage` reset/custom-defaults commands (`ResetToClassicDefaults`, `ResetToResurrectedDefaults`, `ResetToCustomDefaults`, `SaveCustomDefaults`, `SaveCustomDefaultsConfirm`, `DeleteCustomDefaultsConfirm`) | none |
| 199 | `bool (int32_t action, int32_t slot, uint32_t key, const char** err_out)` | `core.keybind.assign(action, slot, key, err_out)` when `action < 0` and bound; else `game.fn.keybind_assign(action, slot, key)` | bool; `*err_out` is only written by `core.keybind.assign` |
| 200 | `bool (int32_t action, int32_t slot)` | `core.keybind.clear(action, slot)` when `action < 0` and bound; else `game.fn.keybind_clear` | bool (whether the slot had a key) |
| 201 | `const char* (int32_t action)` | `core.keybind.action_name(action)` when `action < 0` and bound (null degrades to `""`); else `game.fn.keybind_action_name` | action display name string |

All four `game.fn.*` bindings are **required bindings** (§16.1). If one is unbound at call time anyway, the export logs
`<Export>: <binding> is unbound` at ERROR and returns false, or for 201 an empty string, without calling the game.

### 7.6 Key text and bound query (ordinals 202, 203)

| Ordinal | Prototype | Forwards to | Result |
|-|-|-|-|
| 202 | `const char* (int32_t action, int32_t slot, bool flag)` | `core.keybind.key_text(action, slot)` when `action < 0` and bound (null degrades to `""`); else `game.fn.keybind_key_text` (all three arguments) | key text string |
| 203 | `bool (int32_t action, int32_t slot)` | `core.keybind.is_bound(action, slot)` when `action < 0` and bound; else `game.fn.keybind_is_bound` (slots 0–5; 2–5 are controller slots) | bool |

Both `game.fn.*` bindings are required bindings. Unbound at call time, 202 returns a valid empty string and 203 returns
false, after the same ERROR line.

## 8. UI exports (ordinals 102, 103, 105, 106, 112–115, 186–190, 197, 209, 211–213, 1068)

### 8.1 Panel and layout loaders (ordinals 102, 103, 105)

```
bool load_panel_N(a, b, c, d)
```

Each passes its four arguments to its game slot and returns the slot's bool (false while unbound).

| Ordinal | What it loads |
|-|-|
| 102 | Game panels; hook that delegates to `game.slot.load_panel` after adding D2RLoader panels. |
| 103 | Controller and plugin layouts; serves plugin-published resources via ordinal 105 (so overridden stock layouts also receive child injection) and otherwise delegates to `game.slot.load_controller_layout`. |
| 105 | UI layout builder; (1) when `svc.panel.visit_controller_routes` is bound, the normalized layout path matches `data/global/ui/layouts/controller/controlleroverlayhd.json` or `controlleroverlaylayouthd.json`, and any route (staged or active) is registered, bumps `"tabCount"` inside the `"UISwitcherTabs"` child object to `8` when `< 8` (without clearing `dirty`); (2) when the normalized layout path matches `data/global/ui/layouts/controller/mainmenupanelhd.json`, moves a direct top-level `"OnlinePlaySettingsButton"` child object verbatim into `"QuickPlayButton"."children"` (idempotent no-op if either widget is absent or `"QuickPlayButton"` already defines `"children"`); (3) when `svc.panel.visit_child_layouts` and `core.fn.read_plugin_resource` are bound and the normalized layout path matches one of the four `PlayerInventory` stock layouts (KB/M or controller, original or expansion), reads each registered child layout (controller prefers `controller/<child>hd.json` with fallback to `<child>hd.json`), skips missing/malformed entries with a WARN log, splices valid child objects into the parent JSON using a comment- and trailing-comma-tolerant bracket scanner, and passes the patched buffer to `game.slot.build_layout`. |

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

### 8.3 Main-menu, UISwitcher, and ControllerOverlay panel hooks (ordinals 186–190, 1068)

```
void panel_hook_186(void* panel, void* message)   -> game.fn.panel_186
void panel_hook_187(void* panel, void* message)   -> game.fn.panel_187
void panel_hook_188(void* panel)                  -> game.fn.panel_188
void panel_hook_189(void* panel)                  -> game.fn.panel_189
void panel_hook_190(void* panel, void* message)   -> game.fn.panel_190
void panel_hook_1068(void* panel)                 -> game.fn.panel_1068
```

Each replaces a panel method in the game's vtables and forwards to its required `game.fn.panel_*` binding.
Ordinal 186 always forwards unchanged. Ordinals 187–190 and 1068 also drive the optional plugin controller-route
state machine when every controller-route service, game-function, variable, field, and constant binding (§16) is
present; if any optional controller-route binding is unbound, all five fail closed and forward directly to their
`game.fn.panel_*` originals.

Module-local route state (`route_open`, `injected_tab_idx`, `stock_panel_count`, `paired_inv_opened`,
`last_switcher`, `active_panel_name`, `capacity_warned`) resets on group registration, on per-game reset (ordinal
108), via `ol_cr_noname_reset_for_tests()`, and whenever the `UISwitcher` pointer changes (notifying
`svc.panel.set_controller_route_active(0)` if a route was open on the previous instance).

- **Tab rebuild (`RebuildSwitcherTabs`):** checks `0 <= panel_count <= 7` and `panel_count + 1 <= tab_bar.tab_count`
  (strict `<=`, logging a one-shot WARN and leaving `injected_tab_idx = -1` when capacity is insufficient). Inserts
  an `AfterPlayerInventory` route (`placement == 1`) immediately after `game.const.ui_panel_inventory` (or at
  `panel_count` otherwise), clears tabs via `game.fn.controller_overlay_clear_tabs`, re-adds stock tabs preserving
  each stock tab's enabled state, adds the custom tab via `game.fn.controller_overlay_add_custom_tab` with localized
  label (`game.fn.string_lookup_by_key`, falling back to `labelKey`), stack `GameString`s freed through
  `game.fn.default_allocator` / `game.const.allocator_free_slot` if heap-grown, and an 8-byte disengaged optional
  panel id, then calls ordinal 1068 to sync selection.
- **Activation / deactivation:** activation saves the prior `UISwitcher` index, sets active index `-1`, opens
  `game.const.ui_panel_inventory` when `flags & 1` (`PairWithPlayerInventory`), calls
  `svc.panel.set_controller_route_active(1)` (rolling back the companion panel and prior index on `0`), refreshes
  `ControllerOverlay` with `dual_bg_frame` or `refresh_arg`, focuses the custom panel via `game.fn.panel_focus`, and
  selects/unhighlights the injected tab. Deactivation unfocuses the custom panel via `game.fn.widget_unfocus`, calls
  `svc.panel.set_controller_route_active(0)`, and closes the companion inventory when requested and previously opened.
- **188 (`UISwitcherPanel::OnShow`):** deactivates any open custom route, forwards to `game.fn.panel_188`, then if an
  active route is reported by `svc.panel.visit_controller_routes(1, ...)`, snapshots `tab_bar.tab_enabled` and runs
  `RebuildSwitcherTabs`; otherwise clears `injected_tab_idx = -1`.
- **187 (`UISwitcherPanel::OnMessage`):** while a custom tab is injected, deactivates on
  `SystemMessage`/`InputMethodChanged`; intercepts non-repeat, non-modal, non-text-input
  `InputMessage`/`ControllerActionBegin` for `ctrl_action_prev_tab`/`ctrl_action_next_tab` across the unified
  circular ring of `panel_count + 1` tabs (skipping disabled stock tabs, activating/deactivating the custom route,
  and consuming via `game.fn.ui_consume_message`); deactivates on `ctrl_action_cancel` or `ctrl_action_toggle_menu`
  while open before forwarding; and focuses the custom panel on `InputMessage`/`FocusPanel` while open before
  forwarding.
- **189 (`ControllerOverlay::Update`):** while `route_open`, deactivates if `UISwitcher` is absent/hidden, its
  active index left `-1`, the active route vanished or changed panel name, or the custom panel is absent/hidden
  (keeping the companion inventory open only when `UISwitcher` is visible and switched directly to inventory). On a
  visible `UISwitcher`, watches `dirty` or active/injected state mismatch to consume `dirty` and live-rebuild tabs
  (or restore stock index `0` and stock-only tabs on route removal) before forwarding to `game.fn.panel_189`.
- **190 (`ControllerOverlay::OnMessage`):** on non-repeat, non-modal `InputMessage`/`ControllerActionBegin` with
  `ctrl_action_accept` while `UISwitcher` is visible and `UISwitcherTabs` is hovered (`game.fn.widget_is_hovered`),
  activates/selects the custom route and consumes the message when `hovered_tab_index == injected_tab_idx`, or
  deactivates an open custom route before forwarding when another tab is hovered.
- **1068 (`ControllerOverlay::SyncActiveTab`):** when `UISwitcher` is visible and either `route_open` holds or
  `active_index < 0`, calls `game.fn.controller_overlay_show_active_tab_bar`, selects and unhighlights
  `injected_tab_idx` when `route_open` and within `tab_count`, and returns without calling `game.fn.panel_1068`
  (preventing a null-dereference when `active_index < 0`). Otherwise forwards to `game.fn.panel_1068`.

### 8.4 Key-binding panel list (ordinal 197)

```
void keybind_panel_build_list(Panel* p)
```

Forwards to `game.fn.keybind_panel_build_list(p)` (required binding, §16.1) to build the vanilla binding rows. When
`core.keybind.enum_actions` and the optional UI widget bindings (`game.fn.keybind_list_add_item`,
`game.fn.widget_set_y`, `game.fn.keybind_row_init`, `game.fn.widget_find_child`, `game.field.widget.rect`, plus
optional `game.field.keybind_panel.bindings_list`, `game.field.widget.children`, `game.field.widget.children_count`)
are bound, enumerates plugin actions and appends one row per action to `BindingsList` with a one-row gap after vanilla
rows and between plugin categories, initializing each row's `"Binding"` child via `keybind_row_init`.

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
| 212 | `void (Panel* p)` | Refreshes the multiplayer game panel's game-name text: calls `game.fn.mp_panel_refresh_game_name` with the panel and returns nothing. Not a required binding. |
| 213 | `void (Panel* p, const Message* msg)` | The panel's message handler. Forwards **every** message, unfiltered, to `game.fn.mp_panel_on_message`. Required binding. |

Ordinal 212 takes only the panel. The game fills the panel's game-name string from its session state and, when
censoring applies, replaces it with the localized `CensorGameNameAndPassword` text (through ordinal 1201). Every
reader of that string first checks that it is not empty, so an unbound refresh only leaves the line out. The
hosted-session text and the game id and password state belong to 211, 213 and 214, not to 212. 212 does not change
the panel's display flags. With `game.fn.mp_panel_refresh_game_name` unbound, 212 logs the missing binding once and
returns.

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

`frame` is a pointer to a 16-byte `PluginPacketSpan` (`{ const uint8_t* begin; const uint8_t* end; }`)
passed by the client inbound packet loop, **not** a native `UIMessage`.

When `core.fn.plugin_channel_client_packet` is bound, an exact plugin wire packet (`0xD0 "D2RL" v1`,
or the configured `game.const.plugin_channel_packet_id`) in `[begin, end)` is dispatched to
`core.fn.plugin_channel_client_packet` and consumed when it returns nonzero. Otherwise, the function
checks whether the frame is a loader plugin message via `core.fn.is_loader_plugin_message(frame)`.
If yes, the frame is consumed internally and the function returns true. Otherwise
it passes the frame to the game dispatcher `game.slot.frame_passthrough` and returns
its result.

`core.fn.is_loader_plugin_message` receives that same `PluginPacketSpan*`. Hosts must **not** forward
it to `ol_core_callbacks::onUiMessage` (which expects a native `UIMessage`); plugin wire packets
(`0xD0 "D2RL" v1`) are handled by `core.fn.plugin_channel_client_packet`.

### 9.3 TCP/IP host and join (ordinals 205, 206)

```
void* start_tcpip_listener(void* mgr, uint16_t port)                       // 205
void* join_tcpip_game(int32_t mode, const char* host, uint16_t port)       // 206
```

| Ordinal | Behaviour |
|-|-|
| 205 | Calls the server manager's start-listener method with both arguments unchanged and returns its result. The method is found through `mgr`: `game.const.server_manager.start_listener_slot` is a **byte offset** into the method table that `mgr` points at (the table pointer is the first pointer-sized field of `mgr`). The port is always the `port` argument. A null `mgr` or null table returns null without a call. |
| 206 | Forwards all three arguments unchanged to `game.fn.net_client_session_start`, then adds 1 to the join-attempt counter and returns the forwarded result. A null `host` is passed through. |

The game's own port is used everywhere; a configurable port is a later feature. `game.const.server_manager.start_listener_slot`
(a constant) and `game.fn.net_client_session_start` are **required bindings** (§16.1). The 205 target is an inference
still to be confirmed against an unmodified game. Unbound at call time, both log the ERROR line and return null.

**Join-attempt counter.** `net_client_session_status` cannot tell "the game has not started connecting yet" from "the
connection failed": both read as not connected. So 206 counts its calls.

- The counter is a process-wide atomic `uint32_t`, starting at 0 and wrapping at 2^32. Every 206 call adds 1 after
  forwarding (with release semantics), including a call that logged an unbound binding.
- The group exports it as `extern "C" uint32_t ol_compat_tcpip_join_attempts(void)`. It is callable from any thread,
  before and after registration, and only reads the counter.
- The host publishes that export to the core as `core.fn.tcpip_join_attempts`, `uint32_t ()`.
- Before a join, the core's multiplayer UI takes a snapshot of the count. It treats a failed session status as final
  only once the count has moved past that snapshot.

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
| 214 | Before forwarding to `game.fn.mp_panel_build_text(p)`, when `p` is non-null and `core.settings.automap` is bound, writes each bound `game.field.mp_panel.*` byte from `AutomapSettings`: `show_area_name`, `show_game_version`, `show_game_difficulty`, `show_game_ip_address` (gated on the 32-bit `game.field.launch_params.game_mode` from `game.fn.get_launch_parameters()` being `5` or `7`), and `show_game_type_expansion`. Then forwards to `game.fn.mp_panel_build_text(p)`. When `p`, `core.settings.automap`, `game.field.mp_panel.info_text`, `game.field.string.data`, `game.field.string.size`, and `game.fn.string_assign` are all bound, post-processes the panel's info string: strips trailing `\n`, splits into lines, rewrites exact line `"Garden"` to `"ROTW"`, inserts `<d2rloader:D2RLoaderAutomapGameId \| "ID">: <core.session.game_id()>` right after the first line starting with `<d2r:automapgame \| "Game: ">` (or at the end if absent) when `show_game_id` is true and `core.session.game_id()` is non-empty, appends `core.mod.name()` (or `<d2rloader:D2RLoaderAutomapVanilla \| "OpenLoader">` when unbound/null/empty) when `show_current_mod` is true, rejoins with `\n` (no trailing newline), and if changed assigns back via `game.fn.string_assign` and returns the updated data pointer. `game.fn.mp_panel_build_text` is required; unbound at call time it logs the ERROR line and returns an empty string. |
| 215 | The host-address line. Forwards both arguments to `game.fn.net_address_to_text` and returns its string, which the game reads. **Optional binding**. While unbound it returns the same valid, static, empty NUL-terminated string every time, leaves `buf` untouched, and logs once at WARN naming `game.fn.net_address_to_text`. It never returns null. |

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
   - run the stash group's tracking reset, which this group hands to `ol_cr_session_set_stash_tab_reset` when it
     registers. It forgets every known tab body and detached entity, releases nothing through the game, sets the shown
     tab to none, and keeps the tab index of each stash panel (`stash-tabs.md` §2);
   - write the current `add_shared_tabs` setting into the game's launch parameters (`stash-tabs.md` §3).
2. Log INFO `Preparing the native game-creation task.`
3. Return `game.fn.native_game_task(a1, launch_params)` unchanged. It is null, with an ERROR, when unbound.
4. Debug/cheat policy. Debug is off when `core.debug.mod_disabled_debug()` is true (the active mod ships
   `data/global/.DISABLE_DEBUG`), `core.debug.policy_disabled_debug()` is true (optional host-provided policy callback),
   `!ol_cr_session_is_debug_mode_allowed()`, or the game byte `game.var.debug_disabled` is 1.
   `MainInit` (§2.3) resolves the boot policy (precedence: mod `.DISABLE_DEBUG` and host policy > CLI
   `-no_debug_mode`/`--no-debug-mode` vs `-debug_mode`/`--debug-mode` last-wins > `core.settings.debug_mode` default
   `true`): by default the feature is allowed but starts OFF at boot; explicit `-debug_mode`/`--debug-mode` boots active
   immediately; `-no_debug_mode`/`--no-debug-mode` or `[core] debug_mode = false` disables the feature completely. When
   the feature is allowed, the runtime `debug_mode` control APIs below allow toggling it while running. When debug is
   forced off, `NONAME_108` (`apply_debug_policy`) also writes `*game.var.debug_disabled = 1` (when bound, keeping UI
   state consistent with cheats off), zeroes the 20 game bytes `game.var.debug_toggle.0` to `.19`, and calls
   `game.fn.set_cheats_enabled(0)`. Otherwise `set_cheats_enabled(1)` is called and the bytes are left alone. When
   `game.var.debug_disabled` is unbound, debug is off and an ERROR is logged.

**Runtime `debug_mode` control APIs (`session.h` / `session.cpp`).** In addition to boot policy, `compat/d2rcore`
provides the C entry points below (including `ol_cr_session_handle_debug_mode_command()`) alongside the built-in
`pluginsdk` `debug_mode` command (`ExecuteConsoleCommand`, `pluginsdk.md` §2.13), which an embedding host may wire to
the in-game console:

- `ol_cr_session_is_debug_mode_allowed`: returns true only when the debug-mode feature is enabled by the resolved
  policy — neither `core.debug.mod_disabled_debug()` nor `core.debug.policy_disabled_debug()` is true, and the feature
  was not disabled by `-no_debug_mode` / `--no-debug-mode` or `[core] debug_mode = false` (without a later
  `-debug_mode` / `--debug-mode` CLI override).
- `ol_cr_session_set_debug_mode`: enables or disables runtime debug mode. Returns `OL_CR_DEBUG_MODE_UNBOUND` when
  `game.var.debug_disabled` is unbound. When enabling (`enabled == true`), refuses with
  `OL_CR_DEBUG_MODE_REFUSED_BY_MOD` if `core.debug.mod_disabled_debug()` is true, or with
  `OL_CR_DEBUG_MODE_REFUSED_BY_POLICY` if `core.debug.policy_disabled_debug()` is true or
  `!ol_cr_session_is_debug_mode_allowed()` (keeping `game.var.debug_disabled = 1`, zeroing `game.var.debug_toggle.0` to
  `.19`, and calling `game.fn.set_cheats_enabled(0)` when bound). Otherwise writes `0` (active: reveals debug UI and
  enables cheats) or `1` (inactive: hides debug UI, clears `game.var.debug_toggle.0` to `.19`, and disables cheats) to
  `game.var.debug_disabled`, updates `game.fn.set_cheats_enabled` when bound, and returns `OL_CR_DEBUG_MODE_OK`.
- `ol_cr_session_toggle_debug_mode`: flips the current runtime debug state through `ol_cr_session_set_debug_mode`,
  subject to the same mod-marker, policy/feature-allowed, and binding guards.
- `ol_cr_session_handle_debug_mode_command`: parses and executes the `debug_mode [on|off|true|false|1|0|status]`
  command (no argument toggles; `on`/`true`/`1` enables; `off`/`false`/`0` disables; `status` queries current state;
  unrecognised arguments return `OL_CR_DEBUG_MODE_INVALID_ARGS`; enabling is refused with
  `OL_CR_DEBUG_MODE_REFUSED_BY_MOD` when the active mod ships `.DISABLE_DEBUG` or with
  `OL_CR_DEBUG_MODE_REFUSED_BY_POLICY` when the optional host-provided policy callback,
  `-no_debug_mode`/`--no-debug-mode`, or `[core] debug_mode = false` disables the feature).

A null `launch_params` still gets every step. OpenLoader writes no TCP/IP port, and applies no host or join values.

### 11.3 Shared-stash tab step (ordinal 135)

Registered by the stash group; see `stash-tabs.md` §4.8.

### 11.4 Shared-stash tab hooks (ordinals 138–143)

Registered by the stash group; see `stash-tabs.md` §4.

### 11.5 Model-component create (ordinal 136)

Registered by the stash group; see `stash-tabs.md` §4.2. Despite its old coverage name it is not a
save function.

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
`game.field.client_session_active_game`) and the local player's unit,
`game.fn.client_player_by_index(game.fn.client_local_player_index())`, is non-null with `game.field.unit.kind` 0.
The index getter takes no argument and returns the 32-bit index the lookup takes. Then, on each such frame:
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
| 191 | **Client message hand-off**: forwards a client-to-server packet to the game's client message dispatcher and returns the dispatcher's result unchanged. A plugin-channel packet goes to `core.fn.plugin_channel_server_packet` instead (§12.1.1). |
| 193 | **Server receive wrapper**: wraps `game.slot.dispatch_outbound`, the server's dispatcher for bytes received on one remote connection, with loader plugin framing. Returns `int32_t` 1 on a decoder error, else 0; the game drops the client when it is 1 (§12.1.2). |
| 194 | **Inbound wrapper**: wraps the game's inbound dispatcher `game.slot.dispatch_inbound` with loader plugin framing. Returns `int32` 1 when the dispatcher returned 1, else 0; the game tests the result against 1. |

#### 12.1.1 Client message hand-off (ordinal 191)

```
int32_t client_message(void* game, void* client, const uint8_t* packet, int32_t size)
```

The game's server-side receive loop calls it once per client-to-server packet, with `packet` pointing at the message
body and `size` its length as a 32-bit value. Every client command reaches the server through this call: join and
load acknowledgements, movement, skills, item moves, saves and quit.

- Forward all four arguments unchanged to `game.fn.server_dispatch_client_message` and return its `int32_t` result
  unchanged. The caller keeps the value and takes a dedicated path for one specific value; the dispatcher returns 0 when
  the client is gated out for its current state.
- A packet whose first byte equals `game.const.plugin_channel_packet_id` and whose size is not zero is a plugin-channel
  packet. It is never forwarded, because the dispatcher asserts on ids outside its handler table.
  - When `core.fn.plugin_channel_server_packet` is bound and `client` is non-null, call it with the client id
    (`game.field.client.id` of `client`, a `uint32_t`), `packet` and `size`.
  - Otherwise, log one warning per registration.
  - In both cases return 0. The core's result is never returned to the game, so it cannot collide with the
    dispatcher's own codes.
- With `game.fn.server_dispatch_client_message` unbound, log the missing binding once and return 0. The binding is
  required.

`core.fn.plugin_channel_server_packet` has the signature
`int32_t (uint32_t clientId, const uint8_t* data, uint32_t size)`.

- `clientId` is the game's server-side client id: 0 for the hosting player. It is the id that
  `server_send_packet_span` and `SendServerError` use.
- `data` holds exactly one plugin-channel frame and is valid only during the call.
- It returns nonzero when the core consumed the frame, and 0 when the frame is not one of the core's.
- 191 and 193 pass the same id for the same client.

#### 12.1.2 Server receive wrapper (ordinal 193)

```
int32_t server_receive(void* decoder, const PluginPacketSpan* span, intptr_t c, intptr_t d)
```

The server's connection pump calls 193 once per span of bytes received from a remote client. It finds the
connection's node in its connection map and passes the node's packet decoder as `decoder`, which lies at
`game.field.net_conn_node.decoder` inside the node, and `span` as `{begin, end}`. `c` and `d` are not meaningful: `c`
is a stale span pointer and `d` is garbage. 193 passes them to `game.slot.dispatch_outbound` unchanged.

The caller compares the `int32_t` result with 1. On 1 it drops the client whose id is in the node
(`game.field.net_conn_node.client_id`). The stock dispatcher returns its decoder's error state: 1 after a parse
failure, else 0. A `void` 193 would leave the result of its last inner call in the return register, so the host would
drop a client right after its first plugin frame.

Let `stock(span)` be `game.slot.dispatch_outbound(decoder, span, c, d) == 1 ? 1 : 0`, with 0 when the slot is unbound.

1. **Pass-through.** In any of these cases, return `stock(span)`:
   - `core.fn.plugin_channel_server_packet` is unbound;
   - `decoder` or `span` is null;
   - the span has a null end, or `end < begin`.
2. **Node layout.** If `game.field.net_conn_node.client_id` or `game.field.net_conn_node.decoder` is unbound, log
   `ServerReceive: <binding> is unbound` at ERROR once per registration, naming the first missing binding, and return
   `stock(span)`. A fixed offset is never assumed.
3. **Client id.** `clientId` is the `uint32_t` at `decoder - net_conn_node.decoder + net_conn_node.client_id`.
4. **Frames.** Scan `[begin, end)` for plugin-channel frames with the same frame match as 194.
   - Each run of non-plugin bytes before a frame, and the tail after the last frame, goes to `stock` as its own span.
   - Each frame goes to `core.fn.plugin_channel_server_packet(clientId, frame, length)`. When that returns 0, the frame
     goes to `stock` as its own span.
   - As soon as any `stock` call returns 1, return 1 without processing the remaining bytes.
5. Otherwise return 0.

A span with no plugin frame makes exactly one `stock` call, covering the whole span.

### 12.2 Floor-item label limit (ordinal 217)

```
uint32_t floor_item_display_limit(void)
```

Returns the capacity of the game's floor-item label list: how many items on the ground can show a label at
once. The game calls it once per label rebuild and zero-extends the result. Returning 0 would hide every
floor-item label, so 217 never returns 0.

- The value is `[d2rcore.items] floor_item_display_limit` (an integer from 32 to 128, default 32; see
  `items.md` §9.1). The host publishes it as `core.config.floor_item_display_limit`, an aligned `uint32_t`.
- 217 loads that variable atomically on every call, so a config reload on another thread is seen by the
  next call and a call never sees a partly written value.
- When the variable is unbound, or holds a value outside 32–128 (including 0 before any config is read), 217
  returns 32. A rejected config value leaves the previous setting in place, so the game never sees one.
- No side effects, no logging, no fatal error.

### 12.3 Monster-death hook (ordinal 1370)

```
void monster_death(void* game, void* death_event)
```

The game's monster-death handler calls it where it would call its own monster-death routine; the game passes
a third argument that neither routine uses. `death_event` holds the dying unit and a second unit (probably the
killer).

1. Capture the event fields (below) from the game objects, **before** the game's routine runs. This happens
   only when `core.fn.dispatch_monster_death` is bound, `game`, `death_event` and the dying unit are non-null,
   and the unit's type equals `game.const.unit_kind_monster`.
2. Always call `game.slot.monster_death_original(game, death_event)` with the arguments unchanged. If it is
   unbound, log `DispatchMonsterDeath: game.slot.monster_death_original is unbound` at ERROR and stop: a
   plugin must not see a death the game has not handled.
3. If step 1 captured an event, call `core.fn.dispatch_monster_death(&event)`. With no plugin host bound,
   only step 2 happens, silently. If a layout binding or `game.const.unit_kind_monster` is unbound, log the
   first missing name at ERROR and send no event; step 2 still runs. An unbound constant is never read as 0,
   and the line is logged once per registration, not on every death.

The event is 56 bytes (14 little-endian 32-bit words, numbered from 0). It is the plugin SDK's `MonsterDeathEvent`:

| Word | Value |
|-|-|
| 0 | 56, the size |
| 1 | 0 |
| 2 | the game's 16-bit id (`game.field.game.id`), zero-extended |
| 3 | the game's difficulty byte (`game.field.game.difficulty`), zero-extended |
| 4 | the 32-bit level id in the monster's data (`game.field.unit.data` → `game.field.monster_data.level_id`), or −1 when that pointer is null |
| 5 | 0 |
| 6 | 1 (monster) |
| 7 | the dying unit's id |
| 8 | the dying unit's class id |
| 9 | 0 |
| 10, 11, 12 | the second unit's type, id and class id, or −1 each when it is null |
| 13 | 0 |

The unit id comes before the class id for both units. The death event's two unit pointers are
`game.field.death_event.unit` and `game.field.death_event.killer`.

**Plugin dispatch and faults** belong to the host's lifecycle service, which `core.fn.dispatch_monster_death`
forwards to. Every active monster-death listener of a running plugin gets the event, synchronously on the
game thread after the game's own handling, with no registry lock held. When a callback raises a structured
exception the host logs `Plugin '<name>' monster-death listener raised a structured exception.` and reports a
runtime fault:

- **Outside active gameplay** (no game between the host's game-create and game-destroy callbacks) the plugin is
  stopped and marked failed, and the game carries on, whatever the plugin's fault policy says.
  The gameplay window opens before the GameJoined listeners run and closes after the GameLeft listeners have run,
  so a fault in either listener ends the process. Shutdown closes it even when no game-destroy came. A fault in an
  Open API event callback during gameplay takes the same fatal path as a fault in a listener.
- **During active gameplay** the process ends. The host first writes a **local** minidump to a fixed per-user
  folder (`%LOCALAPPDATA%\OpenLoader\crashdumps`), never one named by a config file or plugin directory. A UNC
  path, a device path, a relative path or a drive that is not a fixed drive is refused: no dump, and the process
  still ends. The dump is written by a helper thread, never the faulting one, and waited for at most 5 seconds;
  the host then terminates the process directly, whether the dump succeeded, failed or timed out. It never starts
  an error-reporting or fail-fast path and never sends anything off the machine, so the game cannot save a
  half-mutated state and the session's unsaved progress is lost.

## 13. Register-adapter stubs (ordinals 1047, 1051, 1052, 1064, 1065, 1072, 1073, 1106, 1342, 1344)

These exports have no standard prologue. They read the game's non-volatile registers
(`rbp`, `rsi`, `rdi`, `r12`–`r15`) at the patched call site and forward them as ordinary
arguments to an internal function.

### 13.1 Inventory-grid stubs (ordinals 1047, 1051, 1052)

```
uint32_t inventory_grid_hook(intptr_t p1, uint32_t page, bool flag)   // plus the caller's widget register
```

The three exports share one body. The game's call site passes the owner `Unit*` (`p1`) in the first argument register,
a zero-extended page byte in the second and a bool in the third (`flag`: only its low byte is defined). It also keeps
the `InventoryGridWidget*` it is working on in a register of its own and never writes the fourth argument register:

| Ordinal | Register holding `InventoryGridWidget*` |
|-|-|
| 1047 | `rsi` |
| 1051 | `rbp` |
| 1052 | `rdi` |

On the Windows target each export is a small assembly entry that moves its register into the fourth argument register
and jumps to the C body, which receives it as `void* widget`. Host-neutral builds register the C body directly, with
`widget` as a fourth argument.

If the low byte of `page` equals `game.const.inventory_page_stash`, both `game.const.inventory_page_stash` and
`game.const.inventory_grid_sentinel` are bound, `svc.panel.classify_grid_widget` is bound and
`svc.panel.classify_grid_widget(widget, nullptr)` returns `Bound` (`1`), and `core.fn.check_inventory_page` is bound
and `core.fn.check_inventory_page(p1)` returns true, return `game.const.inventory_grid_sentinel`. Otherwise forward
`(p1, page, flag)` unchanged to `game.slot.inventory_grid` and return its 32-bit result. The classifier and page
helper are consulted only for the stash page. A constant that is not bound is not 0, so with either constant or either
callback missing every page goes to the game's own routine.

### 13.2 Icon stubs (ordinals 1064, 1065)

```
// 1064: context is read from an object in r12, 1065 from an object in r13; both read anchor from the rbp frame.
void draw_name_icon(StringView* name, StringView* second, StringView* third, void* context, void* anchor)
```

The game passes only the three string views; the entry stubs take `context` and `anchor` from the caller's
registers and share one body. The body offers all five values to `core.fn.draw_mod_icon`, which draws `ModIcon`
or `PluginIcon` beside the name and returns true when it did. When it is unbound or returns false, the body
delegates the three views to `game.slot.draw_name_icon`.

### 13.3 Unit-state stub (ordinal 1072)

```
void unit_state_stub(intptr_t a, intptr_t b, intptr_t c, intptr_t unit)   // plus the caller's r14 low byte
```

The game's call site passes `a`, `b`, `c` and the unit in the four argument registers, and keeps a flag byte in
`r14b`. The upper bits of `r14` are garbage. On the Windows target the export is a small assembly entry that
zero-extends `r14b` and passes it to the C body as a fifth argument; host-neutral builds register the C body
directly, with the flag as the fifth argument.

When the flag byte is non-zero, `unit` is non-null and both `game.const.unit_state_1072` and `game.fn.set_unit_state`
are bound, the core calls `game.fn.set_unit_state(unit, game.const.unit_state_1072, 1)`. Then it forwards
`(a, b, c, unit)` unchanged to `game.slot.unit_state_1072`; the slot fills an output the game reads, and the stub
returns nothing.

### 13.4 Encounter/cheat helper (ordinal 1073)

On the Windows target a MASM entry stub replays the two displaced `mov qword ptr [rbp-38h], rbx` and `mov qword ptr [rbp-28h], rbx` stores at the room-visibility call site before tail-jumping to the C body, which forwards to `core.fn.encounter_cheat_helper` when bound. Host-neutral builds register the C body directly.

### 13.5 Item-quality record (ordinal 1106)

```
const void* item_quality_record(uint8_t data_ctx /* ecx */, uint32_t id /* edx */, void* item /* caller's rdi */)
```

The game reads the result in `rax` as a **row pointer** (it reads fields of the row next), and it passes the item
in `rdi`, not in an argument register. A MASM entry stub copies `rdi` to `r8` and jumps to the C body, which
takes the item as its third argument. The Linux test build registers the body directly.

The body returns null when the item is null, when `id` is `0x10000` or more, or when a binding is missing
(logged once as `ItemQualityRecord: <binding> is unbound`). Otherwise it:

1. gets the table set for the context byte with `game.fn.get_data_tables`;
2. reads the item's quality, the dword at `game.field.item_data.quality` of `game.fn.item_get_data(item)`;
3. for `game.const.item_quality_set`, returns row `id` of the set-item table, where the rows begin at
   `game.field.data_tables.setitems_rows`, each row is `game.const.setitems_row_size` bytes, and
   `game.field.data_tables.setitems_count` bounds `id`;
4. for `game.const.item_quality_unique`, does the same with the `uniqueitems_*` bindings;
5. returns null for any other quality or an `id` at or beyond the count.

### 13.8 Limit getter (ordinal 1342)

```
uint32_t ol_cr_noname_1342_limit(void)
```

The game's save loop reads the returned save-buffer limit from `r13`. On Windows the export is a MASM
entry stub (`ol_cr_noname_1342_entry`) that calls `ol_cr_noname_1342_limit()`, copies the result into
`r13d` (zero-extending into `r13` while preserving `eax`), and returns. Host-neutral builds register
`ol_cr_noname_1342_limit` directly.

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

## 14. Package-cache async operations and time conversion (ordinals 1361, 1362, 1367, 1368, 1369)

None of these ordinals is a table accessor, and none can fail: they never call `game.fn.fatal_error`.
Ordinals 1363–1366 do not exist: the reference does not export them and the game does not import them, so
compat defines none. The return register of every ordinal in this section is unspecified.

The game's async operations are reference counted. Each has a cancel-requested flag (bit 0 of one byte), and a
**manager** owns them through a **container** that sits a fixed offset into the manager
(`game.field.async_manager.container`; 1361 receives the container, 1362 the manager).

### 14.1 1361: cancel and drain a game task container

```
void cancel_drain_task_container(void* container)
```

`container` is a full 64-bit pointer to a game-owned container of asynchronous work items; the game passes
the address of a member of the owning object. 1361 replaces a whole game function that runs only on
teardown paths, each followed by the destruction of the container's lock or members.

The container's layout belongs to the host. 1361 works through seven host functions (`core.fn.*`), each of
which takes the container's lock itself where it needs it. 1361 never holds a container lock while it calls
an item:

| Binding | Contract |
|-|-|
| `task_container_snapshot(container, items, capacity) -> total` | Under the lock, store up to `capacity` live items, each with its reference count raised, and return the total number of entries. |
| `task_container_close_if_empty(container) -> bool` | Under the container's exclusive lock: return true when the container has no entries, false otherwise. The game container has no closed state, so nothing is closed and later registrations are still accepted. |
| `task_item_claim_cancel(item) -> bool` | Atomically set the item's "cancel requested" state; true only when the item was neither finished nor already cancelled. |
| `task_item_cancel(item)` | The item's cancel virtual method. |
| `task_item_finished(item) -> bool` | Whether the item has completed. |
| `task_container_remove(container, item)` | Under the lock, remove the item's id→item entry only if it still refers to that same item. |
| `task_item_release(item)` | Drop the reference taken by the snapshot. |

Algorithm:
1. Mark the calling thread as draining `container` (§14.2).
2. Take a snapshot. If it reports no entries, call `close_if_empty`. When that returns true, restore the mark and return; when it returns false, an item was registered after the snapshot, so continue with step 4.
3. For each item held: when `claim_cancel` succeeds, call `cancel` (so every item is cancelled exactly once);
   when `finished` reports true, call `remove`; then release the item. An exception from an item call is
   caught and the item counts as still running.
4. Take the next snapshot. Items registered during the drain are found by it and handled the same way. The
   snapshot buffer grows when the container holds more entries than it. After a pass that leaves an item
   running, wait 1 ms first. The wait is not observable to the game.
5. Return only when a snapshot reports no entries and `close_if_empty` returns true. The snapshot's lock is dropped before it returns, so the emptiness that counts is the one `close_if_empty` confirms under the container's exclusive lock; nothing is live in the container at that check. Registration is not blocked afterwards, as in the game.

If any of the seven functions is unbound, 1361 logs `CancelDrainTaskContainer: <name> is unbound` at ERROR and
returns without touching the container. It never raises a fatal error.

### 14.2 The draining mark (shared by 1361 and 1362)

Each thread carries a stack of the containers it is currently draining. A drain pushes its container and
restores the previous top on exit, by any path, so nested drains work and the thread counts as draining every
container on the stack, not only the innermost. `ol_cr_noname_thread_is_draining(container)` is true while the
calling thread is inside a drain of that container.

### 14.3 1362: cancel an async operation by id

```
void cancel_async_op_by_id(void* manager, uint64_t op_id)
```

Both arguments are full 64-bit values.

1. If `game.slot.async_cancel_by_id` is unbound, log it at ERROR and return.
2. If `manager` is non-null: when `game.field.async_manager.container` is unbound, log it at ERROR and
   return; when the calling thread is draining `manager + container offset`, return without doing anything.
3. Otherwise call `game.slot.async_cancel_by_id(manager, op_id)` with both arguments unchanged. A null
   `manager` goes straight to it; the game logs its own error for that and does not crash.

A drain skips the call because cancelling one operation often cancels its sub-operations by id from the same
thread against the same container, and the drain reaps every live operation anyway. 1362 keeps no state of its
own.

### 14.4 1367: cancel method of the span-stream download operation

```
void cancel_span_stream_op(void* op)
```

The game's own cancel method for this operation class only asked the owner's request queue to withdraw the
pending request, so a cancelled operation whose request had not started stayed running and a 1361 drain would
wait on it forever. 1367 replaces it. Offsets come from bindings:

| Binding | Meaning |
|-|-|
| `game.field.span_op.state` | state byte of the operation |
| `game.const.span_op_state_finished` | the state value of a finished operation |
| `game.field.span_op.pending_request` | pointer to the pending span request |
| `game.field.span_op.owner` | pointer to the owning object |
| `game.field.span_owner.request_queue` | offset of the owner's request queue (the queue's address is `owner + offset`) |
| `game.field.span_op.completion_interface` | offset of the operation's secondary interface (its address is `op + offset`) |
| `game.fn.request_queue_withdraw(queue, request) -> bool` | withdraw a request that is still waiting |
| `game.fn.span_op_complete(interface, request, result)` | the operation's completion method |

1. If `op` is null, return. If any binding above is unbound (the constant included, which is never read as 0),
   log the first missing one at ERROR, once per registration, and return without touching the operation.
2. If the state byte equals `span_op_state_finished`, return. If the pending request is null, or the owner is
   null, return.
3. Ask the owner's queue to withdraw the request. When it answers false (the queue is not active, or the
   request was already handed to a worker), do nothing more: the worker's normal completion follows.
4. When it answers true, call `span_op_complete(op + completion offset, request, 0)`. Result 0 is the game's
   normal ending, so the game logs no download failure; it records the status, releases the request, clears
   the pending pointer and signals the operation's completion event.

### 14.5 1368: completion filter for package-cache data requests

```
void data_request_completion_filter(void* request, void* handle, uint8_t result, uint32_t detail,
                                    void* payload, void* ranges, uint32_t range_count)
```

Seven arguments in the Win64 convention (`result` in R8B, the last three on the stack). The game's
request-completion dispatcher calls it where it would call its own completion handler.

1. If `game.field.async_op.cancel_flag` is unbound, log it at ERROR and return. A null `request` returns.
2. If bit 0 of the byte at that offset in `request` is **clear**, call
   `game.slot.data_request_complete` with all seven arguments unchanged (unbound: log at ERROR and return).
3. If it is **set** (cancelled by the game or by a 1361 drain): when `payload` is non-null call
   `game.fn.payload_release(payload)` (unbound: log at ERROR), then return. No handler call, no progress
   update and no logging; `ranges` and `range_count` are ignored. A null `payload` is fine.

A late completion after cancellation would otherwise reach a handler that asserts on the request's state and
touches half-torn-down data. Dropping the result and still freeing the payload makes it harmless and leak-free.

### 14.6 1369: nanoseconds to `timeval`

```
void nanos_to_timeval(int64_t nanoseconds, timeval32* out)
```

`nanoseconds` is the full 64-bit value in the first argument. `out` points to two consecutive signed 32-bit
ints in the Winsock `struct timeval` layout. The game's network poll loop passes 1 000 000 000 (no pending
work) or its next deadline capped at 8 000 000, then hands `out` to `select()`.

- `out.seconds = nanoseconds / 1 000 000 000`, signed, truncated toward zero, kept as its low 32 bits.
- `out.microseconds = (nanoseconds % 1 000 000 000) / 1000`, signed, truncated toward zero. Negative input
  gives fields that are both ≤ 0.
- Both fields are always written. A null `out` writes nothing. No locks, allocation or error path, and no
  game binding is read.

| Input (ns) | seconds | microseconds |
|-|-|-|
| 1 000 000 000 | 1 | 0 |
| 8 000 000 | 0 | 8000 |
| 1 500 000 | 0 | 1500 |
| 999 | 0 | 0 |

The return register is unspecified.

## 15. Render-maths exports (ordinals 220, 221, 222)

```
void box_transform_220(const void* box, const void* matrix, void* out_box)
void plane_box_221(const void* plane, const void* matrix, void* out_box, void* out_centre)
void renderer_plane_warning(const char* mesh, int32_t plane_index)   // 222
```

"PPR" here is the planar-reflection system of the renderer, which builds the screen-space reflection plane list.

| Ordinal | Behaviour |
|-|-|
| 220 | Transforms an axis-aligned box by a matrix (§15.1). |
| 221 | World box and centre of one of a mesh's reflection planes (§15.2). Takes four arguments. |
| 222 | Renderer warning: reflective plane `plane_index` of mesh `mesh` is smaller than the minimum size. Calls the optional `game.fn.log_message` (`void (const char* file, int32 level, const char* category, int32 line, const char* fmt, ...)`) with level 4 (warning), OpenLoader's own file and category names, line 0 and a message naming both; a null `mesh` is logged as `(null)`. The return is unused. When the logger is unbound it is a silent no-op, since the warning is diagnostic only, and an exception from the logger does not leave the export. |

220 and 221 are pure compute functions with no side effects beyond their output parameters, and neither returns a
value. The game passes stack buffers and reads them straight after the call, so every output field below is written
on every call.

A box is two float4 values: the minimum at offset 0 and the maximum at offset 16, each as x, y, z, w. A matrix is 16
floats in rows of 16 bytes with the row-vector convention: a point `p` maps to `p.x·row0 + p.y·row1 + p.z·row2 +
row3`. All arithmetic is single precision, evaluated in the order written. `|v|` is the absolute value.

### 15.1 Box transform (ordinal 220)

Input w values are not read. For each component `i` of x, y, z, the centre is `c[i] = (min[i] + max[i]) · 0.5` and
the half-extent is `e[i] = (max[i] − min[i]) · 0.5`. For each output axis `j` of x, y, z:

- `C[j] = ((c[0]·m[0][j] + c[1]·m[1][j]) + c[2]·m[2][j]) + m[3][j]`
- `E[j] = (|e[0]·m[0][j]| + |e[1]·m[1][j]|) + |e[2]·m[2][j]|`
- `out.min[j] = C[j] − E[j]` and `out.max[j] = E[j] + C[j]`

Both output w values are 1. The game feeds the result to the renderer's frustum-against-box test and, when the box is
visible, calls 221 for each of the mesh's reflection planes.

### 15.2 Plane box and centre (ordinal 221)

The plane record is 36 bytes. Only its centre x, y, z (offsets 0, 4 and 8), its width (offset 24) and its depth
(offset 32) are read; the plane is flat in its local y. With half-extents `hx = width · 0.5`, `hy = 0` and
`hz = depth · 0.5`, for each output axis `j`:

- `centre[j]` is `C[j]` of §15.1 for the plane's centre point;
- `E[j] = (|m[0][j]·hx| + |m[1][j]·hy|) + |m[2][j]·hz|`;
- `out_box.min[j] = centre[j] − E[j]` and `out_box.max[j] = E[j] + centre[j]`.

Both box w values and `out_centre.w` are 1. The game then takes the box size: when both the x and z sizes are below a
small threshold and the box is visible, the plane is too small to use and the game calls 222 and skips it. Otherwise it
uses the centre height and the box to merge with, or append to, the frame's list of reflection planes, which holds at
most 15 entries.

## 16. Game-side bindings

| Kind | Names |
|-|-|
| `game.fn` | `keybind_panel_build_list`, `keybind_panel_on_message`, `keybind_assign`, `keybind_clear`, `keybind_action_name`, `keybind_key_text`, `keybind_is_bound`, `net_client_session_start`, `mp_panel_refresh_password`, `mp_panel_on_message`, `mp_panel_build_text`, `net_address_to_text`, `string_assign`, `log_message`, `broadcast_to_clients`, `room_level_id`, `room_level_id_drlg`, `spawn_monster_minions`, `monster_treasure_class`, `apply_monster_tier`, `roll_monster_modifiers`, `assign_monster_modifier`, `label_set_text`, `register_input_handler`, `enumerate_language_pack`, `key_show_items`, `network_init`, `fatal_error`, `platform_factory`, `parse_launch_params`, `get_launch_parameters`, `get_render_context`, `begin_thread`, `text_locale`, `audio_locale`, `set_text_locale`, `set_audio_locale`, `default_text_locale`, `launcher_text_locale`, `locale_code_to_index`, `memory_budget`, `table_bin_build`, `native_game_task`, `key_down`, `key_up`, `panel_186`, `panel_187`, `panel_188`, `panel_189`, `panel_190`, `panel_1068`, `set_unit_state`, `server_dispatch_client_message`, `client_main_loop`, `mp_panel_refresh_game_name`, `stage_ui_extensions`, `stage_console_and_plugins`, `stage_mount_archives`, `stage_common_data_overlay`, `stage_frontend_launch_task`, `stage_platform_services`, `stage_task_manager`, `stage_job_system`, `stage_huffman_tables`, `stage_language_settings`, `stage_startup_action`, `stage_input_events`, `stage_ui_system`, `stage_sound_tables`, `stage_ui_panels`, `stage_string_tables`, `stage_graphics_context`, `stage_render_context`, `stage_shutdown`, `request_queue_withdraw`, `span_op_complete`, `payload_release`, `ui_find_panel`, `string_lookup_by_key`, `default_allocator`, `controller_overlay_refresh`, `panel_focus`, `tab_bar_select_tab`, `controller_overlay_clear_tabs`, `controller_overlay_add_tab`, `controller_overlay_add_custom_tab`, `controller_overlay_set_tab_enabled`, `controller_overlay_show_active_tab_bar`, `uiswitcher_set_active_index`, `widget_unfocus`, `widget_is_hovered`, `tab_bar_set_highlight`, `panel_manager_open_panel`, `panel_manager_close_panel`, `ui_consume_message`, `ui_modal_blocked`, `focus_manager_get` |
| `game.slot` | `suppressed_118`, `suppressed_119`, `suppressed_120`, `suppressed_195`, `excel_read_archive`, `archive_open`, `archive_lookup`, `archive_open_logged`, `write_original`, `casc_file_manager`, `casc_prefetch_summary`, `casc_fetch_keep`, `casc_archive_init`, `casc_residency`, `casc_materialize`, `casc_progress_cb`, `casc_prefetch_cb`, `casc_index_manifest`, `casc_metadata_batch`, `casc_selected_files`, `casc_make_resident_req`, `casc_make_resident_wait`, `casc_resolve_metadata`, `casc_tvfs_parse`, `casc_file_manifest`, `casc_open_tact`, `casc_file_lookup`, `protocol_original`, `frame_passthrough`, `host_param_original`, `host_getter_original`, `inventory_grid`, `draw_name_icon`, `unit_state_1072`, `state_query`, `table_query`, `query_1135`, `release_1135`, `encounter_1070`, `load_panel`, `load_controller_layout`, `build_layout`, `load_string_file`, `dispatch_outbound`, `dispatch_inbound`, `async_cancel_by_id`, `data_request_complete`, `monster_death_original` |
| `game.var` | `client_session`, `debug_disabled`, `frame_advance_enabled`, `frame_advance_pending_steps`, `root_ui` |
| `game.field` | `level_table`, `level_entry.activation_count`, `client_session_active_game`, `session.protocol_byte`, `launch_params.reset_offline_maps`, `launch_params.enable_respec`, `launch_params.rotw_legacy_graphics`, `launch_params.game_mode`, `launch_params.locale_code`, `render_context.rotw_legacy_graphics`, `mp_panel.show_area_name`, `mp_panel.show_game_version`, `mp_panel.show_game_difficulty`, `mp_panel.show_game_ip_address`, `mp_panel.show_game_type_expansion`, `mp_panel.info_text`, `string.data`, `string.size`, `string.capacity`, `string.inline_buffer`, `archive_request.build_info_path`, `archive_request.data_path`, `archive_request.app_id_backed`, `archive_request.static_config`, `async_manager.container`, `async_op.cancel_flag`, `death_event.unit`, `death_event.killer`, `game.id`, `game.difficulty`, `unit.kind`, `unit.class_id`, `unit.id`, `unit.data`, `monster_data.level_id`, `span_op.state`, `span_op.pending_request`, `span_op.owner`, `span_op.completion_interface`, `span_owner.request_queue`, `widget.visible`, `ui_message.target`, `ui_message.command`, `ui_message.text`, `controller_overlay.refresh_arg`, `controller_overlay.dual_bg_frame`, `controller_overlay.switcher_tabs`, `uiswitcher.panels`, `uiswitcher.panel_count`, `uiswitcher.active_index`, `tab_bar.hovered_tab_index`, `tab_bar.tab_count`, `tab_bar.tab_enabled`, `focus_manager.text_input_active`, `input_event.action`, `input_event.is_repeat`, `client.id`, `net_conn_node.client_id`, `net_conn_node.decoder` |
| `game.const` | `server_manager.start_listener_slot` (byte offset into the server manager's method table), `max_level_default`, `extended_limits_threshold`, `loader_plugin_magic` (4-byte ASCII tag), `loader_plugin_protocol_version` (1), `loader_plugin_frame_size` (fixed frame size), `protocol_marker` (the loader's protocol byte), `plugin_channel_packet_id` (the plugin channel's packet id), `stored_table_index`, `unit_state_1072`, `item_quality_set`, `item_quality_unique`, `inventory_page_stash`, `inventory_grid_sentinel`, `span_op_state_finished`, `unit_kind_monster`, `string_inline_capacity`, `allocator_free_slot`, `ui_panel_inventory`, `ctrl_action_accept`, `ctrl_action_cancel`, `ctrl_action_prev_tab`, `ctrl_action_next_tab`, `ctrl_action_toggle_menu` |
| `svc.panel` | `classify_grid_widget`, `visit_child_layouts`, `visit_controller_routes`, `set_controller_route_active` |
| `core.fn` | `parse_cheatsettings`, `check_inventory_page`, `encounter_cheat_helper`, `is_loader_plugin_message`, `plugin_channel_client_packet`, `plugin_channel_server_packet`, `log`, `dispatch_monster_death`, `task_container_snapshot`, `task_container_remove`, `task_container_close_if_empty`, `task_item_claim_cancel`, `task_item_cancel`, `task_item_finished`, `task_item_release` |
| `core.mod` | `name` |
| `core.session` | `game_id` |
| `core.mutex` | `hosting` |
| `core.flag` | `startup_suppress`, `cheatsettings_dirty`, `host_override_active`, `extended_limits`, `reload_restart_active` |
| `core.config` | `max_level`, `game_port`, `automatic_port_mapping`, `text_locale`, `audio_locale`, `floor_item_display_limit` |
| `core.settings` | `stash_set_materials_limit`, `player_enable_respec`, `player_always_enable_rotw_legacy_graphics_keybind`, `always_generate_new_maps`, `automap`, `text_locale`, `audio_locale`, `debug_mode` (optional `bool (*)(void)`) |
| `core.debug` | `mod_disabled_debug` (optional `bool (*)(void)`), `policy_disabled_debug` (optional host-provided policy callback `bool (*)(void)`) |
| `core.tls` | `capture_mode`, `capture_handle`, `capture_buffer`, `capture_limit`, `capture_offset`, `capture_ok` |

### 16.1 Required bindings

The group's descriptor lists the bindings it cannot run without, in this order:
`game.fn.platform_factory`, `parse_launch_params`, `begin_thread`, `text_locale`, `audio_locale`,
`memory_budget`, `table_bin_build`, `native_game_task`, `key_down`, `key_up`, `panel_186`,
`panel_187`, `panel_188`, `panel_189`, `panel_190`, `panel_1068`, the 20 startup-stage originals in the order of
§2.3 (`stage_ui_extensions` to `stage_shutdown`, with `network_init` in the place of 149),
`server_dispatch_client_message`, `client_main_loop`, then the four
`game.field.archive_request.*` fields (§5.1), then the encounter, input and language-pack bindings in this order:
`game.fn.broadcast_to_clients`, `room_level_id`, `room_level_id_drlg`, the field `game.field.level_table`,
then `game.fn.spawn_monster_minions`, `monster_treasure_class`,
`apply_monster_tier`, `roll_monster_modifiers`, `assign_monster_modifier`, `register_input_handler` and
`enumerate_language_pack`, then `game.fn.keybind_panel_build_list`, `keybind_panel_on_message`, `keybind_assign`,
`keybind_clear`, `keybind_action_name`, `keybind_key_text`, `keybind_is_bound`, the constant
`game.const.server_manager.start_listener_slot`, then `game.fn.net_client_session_start`,
`mp_panel_refresh_password`, `mp_panel_on_message` and `mp_panel_build_text`, then the fields
`game.field.net_conn_node.client_id` and `game.field.net_conn_node.decoder` (§12.1.2). `game.fn.label_set_text` (§8.2), `game.field.level_entry.activation_count` (§11.10) and `game.fn.net_address_to_text` (§9.6) and `game.fn.log_message` (§15) are deliberately absent. Each entry names the kind it expects: function for
the `game.fn.*` names, field for the `game.field.*` names. A binding counts as bound only when it
is present with exactly that kind, and a function binding must also be non-null. A `game.fn.*`
name bound as a field or constant, or a `game.field.*` name bound as a function, is unbound.
Ordinal 168 decides whether its four fields are bound by the same rule. A function export that wraps a game
original and finds its binding unbound at call time follows fallback-to-original.md §6 and returns no neutral value.
An export with no original, if called while its binding is unbound anyway, logs `<Export>: game.fn.<name> is unbound`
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

109 and 110 are registered. The behaviour vectors in `tests/noname/test_session.cpp` cover the 108 reset (end-game
state, both re-applies, the stash-tab reset), the log, the cheat policy with all 20 bytes and `*game.var.debug_disabled
= 1` when forced off, the mod marker, the optional host-provided policy callback (`core.debug.policy_disabled_debug`),
and an unbound game byte, the `MainInit` boot debug policy (default: feature allowed with boot state OFF; explicit
`-debug_mode`/`--debug-mode` boots active immediately and overrides `core.settings.debug_mode = false`;
`-no_debug_mode`/`--no-debug-mode` or `core.settings.debug_mode = false` disables the feature and refuses runtime
enabling; case-insensitive whole-token CLI last-flag-wins precedence over config while skipping value tokens of known
value-taking launcher options before `--` and `-mod` after `--`; mod `.DISABLE_DEBUG` and
`core.debug.policy_disabled_debug` always win), runtime `debug_mode` control (`ol_cr_session_is_debug_mode_allowed`,
`ol_cr_session_set_debug_mode`, `ol_cr_session_toggle_debug_mode`, `ol_cr_session_handle_debug_mode_command`, including
`OL_CR_DEBUG_MODE_REFUSED_BY_MOD` and `OL_CR_DEBUG_MODE_REFUSED_BY_POLICY`), the 209 press and what it remembers, the
210 forward, the 109/110 table, 216, the automap re-apply (including a blocked toggle and the closed default), the
item-names re-apply in toggle mode, hold mode and when already matching, and the unbound paths.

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
**Call:** ordinal 219 with a pointer to `H`, 100 bytes of data.
**Expected:** 100 bytes appended to `tls.capture_buffer`. `*written = 100`. Returns 0. Game slot not called.

**Setup:** as above, buffer has 10 bytes remaining.
**Call:** ordinal 219 with a pointer to `H`, 11 bytes of data.
**Expected:** `0xDF`, `*written = 0`, nothing copied, `tls.capture_ok` cleared.

**Setup:** as above.
**Call:** `written` null; or a null `buffer` with a non-zero size.
**Expected:** `0x57`, `tls.capture_ok` cleared. A successful write leaves `tls.capture_ok` as it was.

**Setup:** capture off, another handle, or a null `handle`.
**Expected:** `game.slot.write_original` is called and its result returned.

#### V15-08: Inventory-grid stubs (ordinals 1047, 1051, 1052)

**Setup:** `svc.panel.classify_grid_widget(widget, nullptr)` returns `Bound` (`1`) for one synthetic `InventoryGridWidget*` and non-bound (`0`, `2`, `3`) otherwise; `core.fn.check_inventory_page(p1)` returns true for one distinct synthetic local player `Unit*`; `game.const.inventory_page_stash` is `12`; synthetic `game.const.inventory_grid_sentinel = 0x80000000`.
**Call:** each of ordinals 1047, 1051 and 1052 with `p1` set to the local player `Unit*`, page `12`, and its widget register (`rsi`, `rbp`, `rdi`) holding the bound `InventoryGridWidget*`.
**Expected:** returns `game.const.inventory_grid_sentinel`; the original is not called.

**Setup:** as above.
**Call:** each of the three with page `12` and any of: a non-bound widget (`Native`, `NativeWhileBound`, or `Orphan`), another `Unit*` in `p1`, swapped `(p1, widget)` arguments, or either `svc.panel.classify_grid_widget` or `core.fn.check_inventory_page` unbound, including a flag register whose upper bits are garbage.
**Expected:** the original receives `(p1, 12, low byte of the flag)` and its result is returned.

**Call:** each of the three with any other page, the local player `Unit*` in `p1`, and the bound widget in the widget register.
**Expected:** neither `svc.panel.classify_grid_widget` nor `core.fn.check_inventory_page` is called; the original is.

#### V15-08b: Unit-state stub (ordinal 1072)

**Setup:** `game.const.unit_state_1072` is a synthetic state id; `game.fn.set_unit_state` and `game.slot.unit_state_1072` are bound.
**Call:** ordinal 1072 with `(a, b, c, unit)` and a flag byte of `1` in `r14b`, garbage above it.
**Expected:** `game.fn.set_unit_state(unit, state id, 1)` is called once, before the slot; the slot receives `(a, b, c, unit)`.

**Call:** the same with a flag byte of `0`, or a null unit, or `game.const.unit_state_1072` unbound.
**Expected:** `game.fn.set_unit_state` is not called; the slot is called.

#### V15-09: Extended limit (ordinal 1342)

**Setup:** `core.flag.extended_limits = true`.
**Call:** ordinal 1342.
**Expected:** returns `0xffff` in `eax` and (on Windows) zero-extended in `r13`.

**Setup:** `core.flag.extended_limits = false`.
**Call:** ordinal 1342.
**Expected:** returns `0x100000` in `eax` and (on Windows) zero-extended in `r13`.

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
**Expected:** 12, `0xFFFFFFFF`, `0xFFFFFFFF`.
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
**Call:** each CASC ordinal with four arguments (181 with a fifth, a byte); each archive ordinal with one path.
**Expected:** each fake is called once with the arguments unchanged (181's slot also sees the byte), and each
export returns its fake's result unchanged; nothing is logged.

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
**Expected:** `ol_cr_first_unbound_required` names the first of those slots and the host refuses to attach. In record
mode each of the seven records `unbound` and returns the neutral value; 172 returns 0, calls no slot and logs as the
reference core does.

#### V15-Z02: Archive open with empty CASC

**Setup:** no CASC storage mounted; `game.slot.archive_open_logged` returns null.
**Call:** ordinal 160 with `"data/test.bin"`.
**Expected:** returns null.

#### V15-Z03: MainInit forwards to the client main loop

**Setup:** `game.fn.client_main_loop` returns `123456`; the first argument has garbage in its upper register half.
**Call:** ordinal 100 (MainInit) with `(-7, b, c)`.
**Expected:** the main loop is called once with `a = -7` (32 bits), `b` and `c` intact; 100 returns `123456`. With a
main-loop result of `-3`, 100 returns `-3`. With the binding unbound, 100 returns `0` and logs an ERROR line naming it.

#### V15-S01: Startup stages forward every argument and return the original's result

**Setup:** every `game.fn.stage_*` binding and `game.fn.network_init` is a recorder returning a fixed value. Each
32-bit argument is passed with garbage in the upper half of its register; each pointer is a full 64-bit value.
**Call:** each of ordinals 106, 144–158, 162–164 and 204 once, with the arguments of §2.2.
**Expected:** the stage is logged once, before the original runs; the original runs once with each argument at its
own width (a 32-bit argument holds only the low half, a pointer is intact); the stage returns the original's result
unchanged: a `bool` for 145, 146 and 156, a pointer for 147, an `int32` for 163, and the full register for the rest.

#### V15-S02: Startup stage with its original unbound

**Setup:** none of the stage originals is bound.
**Call:** each stage ordinal of §2.2.
**Expected:** each returns zero and logs one ERROR line `<Label>: game.fn.<name> is unbound`; the stage is still
logged. `ol_cr_first_unbound_required` names the first unbound stage original.

#### V15-S03: A host's own stage export wins

**Setup:** the host registers its own export for ordinal 144 before `ol_cr_register_noname`, or replaces the slot
after it.
**Call:** ordinal 144.
**Expected:** the host's export runs and the stage original is not called by the wrapper; ordinal 148 still runs its
public wrapper.

#### V15-Z04: Console input with no queued text

**Setup:** both debug queues are empty; `TakeDropped()` returns 0 for both.
**Call:** ordinal 104 (console frame).
**Expected:** returns without printing any lines.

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

### 17.2 Ordinals 132, 1361 and 1369

#### V15-Q1: Text locale (ordinal 132)

**Setup:** `set_text_locale` records its argument; `launcher_text_locale` returns a configurable value; `locale_code_to_index` returns a configurable value; `core.config.text_locale` is empty.
**Call and expected:**
- `132(5)` → the setter gets 5. Arguments `0, 12, 13, 99, −1, INT32_MIN, INT32_MAX` reach the setter unchanged.
- Launcher returns 8, 0 or 12 → the setter gets that value. Launcher returns −1, 13, −2 or INT32_MAX → the setter gets the argument, with no log line.
- `text_locale = "frFR"`, lookup returns 3, launcher returns 8 → the setter gets 3; the lookup saw `"frFR"`. Lookup returning 0 or 12 is accepted.
- Lookup returns −1, 13 or INT32_MIN → one `WARN` line naming the code. The launcher value (8) is applied; with the launcher at −1 the argument is applied.
- `set_text_locale` unbound → nothing applied, one ERROR line naming it, no fatal error. `locale_code_to_index` unbound with a code set → one ERROR line, then the launcher value is applied. `launcher_text_locale` and `core.config.text_locale` unbound → the argument is applied with no log.

#### V15-Q3a: Nanoseconds to timeval (ordinal 1369)

**Setup:** no game bindings are needed. `out` sits between guard words.
**Expected `(seconds, microseconds)`:** `1 000 000 000` → (1, 0); `8 000 000` → (0, 8000); `1 500 000` → (0, 1500); `999` → (0, 0); `1000` → (0, 1); `0` → (0, 0); `999 999 999` → (0, 999999); `1 999 999 999` → (1, 999999); `1 000 001 000` → (1, 1); `61 000 000 000` → (61, 0); `−1` → (0, 0); `−1000` → (0, −1); `−1 500 000` → (0, −1500); `−1 000 000 000` → (−1, 0); `−1 000 001 000` → (−1, −1); `−1 999 999 999` → (−1, −999999). `INT64_MAX` and `INT64_MIN` give microseconds 854775 and −854775 and the low 32 bits of the seconds. `2^32 + 1 000 000 000` → (5, 294967). The guard words never change. A null `out` writes nothing and raises no fatal error.

#### V15-Q3b: Cancel and drain (ordinal 1361)

**Setup:** a fake container holds items with a cancel-requested flag, a finished flag, a reference count and a cancel counter; the six task functions are bound to fakes.
**Expected:**
- 5 items, then 100 items (more than the first snapshot buffer): each is cancelled once, each is removed, every reference count returns to 0, the container ends empty.
- An empty container: one snapshot, no item calls, no log line.
- An item that is already finished is removed without a cancel. An item whose cancel was already requested is not cancelled again and is waited for. A running item that finishes only after several snapshots is cancelled once and 1361 returns after it finishes.
- An item registered from inside a cancel call is cancelled and removed by the same drain.
- An item registered after an empty snapshot has dropped its lock, before `close_if_empty` runs, is cancelled and removed by the same drain. When 1361 returns the container was empty at the final check, and a later registration is still accepted.
- An item that finishes on another thread 30 ms after its cancel: 1361 returns only after it has finished.
- Inside a cancel call, `ol_cr_noname_thread_is_draining` is true for the container, false for another container and false on another thread; it is false before and after. A nested drain of a second container sees both marks and restores the first on exit.
- An item whose cancel throws once is retried until it finishes. No `fatal_error` call in any case.
- Each of the seven task functions unbound in turn → one ERROR line naming it, no snapshot taken, no item touched; `fn(&x)` and `fn(nullptr)` return.
- A container pointer with 64 significant bits reaches `task_container_snapshot` unchanged.

#### V15-Q4: Floor-item label limit (ordinal 217)

**Setup:** `core.config.floor_item_display_limit` is 0, as before any config is read.
**Expected:** 217 returns 32. After the host stores 32, 33, 64, 128, 50, 100 the next call returns exactly that value. Stored values 0, 1, 31, 129, 1000, the largest `uint32_t` and 2 147 483 680 return 32. With the variable unbound, 217 returns 32 and raises no fatal error. A writer thread flipping the variable between 32 and 128 while 217 is called 200 000 times never makes 217 return anything but 32 or 128.

#### V15-Q5a: Cancel by id (ordinal 1362)

**Setup:** a manager whose container sits a fixed offset into it; `game.slot.async_cancel_by_id` records its arguments.
**Expected:**
- Outside any drain, `1362(manager, id)` with an id that uses all 64 bits reaches the game with both arguments unchanged. A null manager reaches it too. A full 64-bit manager pointer is not truncated.
- Inside a 1361 drain of that manager's container, on that thread, the call does nothing. A call for another manager, and a call from another thread, still reach the game. After the drain returns, the call reaches the game again.
- With drains of two containers nested on one thread, both managers are skipped inside the inner drain; back in the outer drain only the outer one is.
- `async_cancel_by_id` unbound: one ERROR line naming it, nothing called. `async_manager.container` unbound: one ERROR line and no call for a non-null manager; a null manager still reaches the game. No fatal error.
- Ordinals 1363–1366 are not registered.

#### V15-Q5b: Span-stream cancel (ordinal 1367)

**Setup:** a fake operation whose bytes are `0xFF` except the bound fields; arbitrary field offsets; `request_queue_withdraw` returns a configured answer.
**Expected:**
- State byte equal to the finished value: no call at all. Pending request null: no call.
- Withdraw answers false: one withdraw call with queue = `owner + request_queue` and the pending request; no completion.
- Withdraw answers true: one completion call with `op + completion_interface`, the pending request and result 0.
- Any other state byte (0, 1, 2, 3, 8, 10, 255) takes the same path as an active operation; neighbouring bytes do not matter.
- Owner null, or `op` null: no call, no log.
- Unbound state field, finished-state constant, withdraw function or completion function: one ERROR line naming the first missing binding, no calls, no fatal error. With the constant unbound, state bytes 0 and 2 both leave the operation alone, and the line is logged once however often 1367 is called.

#### V15-Q5c: Completion filter (ordinal 1368)

**Expected:**
- Cancel-flag byte with bit 0 clear (0, `0xFE`, `0x80`): `data_request_complete` is called once with all seven arguments unchanged (result 17, a detail value that uses all 32 bits, payload, ranges, count 3); no payload release.
- Bit 0 set (1, `0xFF`, `0x81`): `payload_release(payload)` once; no handler call.
- Bit 0 set with a null payload: no calls, no log.
- Unbound cancel-flag field, handler, or payload-release function: one ERROR line naming it; no handler call and no release; no fatal error.

#### V15-Q5d: Monster-death hook (ordinal 1370)

**Setup:** a fake game, death event, monster unit (with and without monster data) and killer unit; the game's routine records its arguments and may overwrite the monster's ids; the host dispatch function records the 14 words it receives.
**Expected:**
- The game's routine runs once, before the dispatch, with both arguments unchanged. The dispatched words are `56, 0, game id, difficulty, level, 0, 1, monster id, monster class, 0, killer type, killer id, killer class, 0`, with the monster's id and class as they were before the game's routine changed them.
- No killer and no monster data: level and the three killer fields are −1; the other fields are unchanged.
- A unit that is not a monster, a null game, a null event, or a null dying unit: the game's routine still runs with the same arguments; no event is sent.
- Dispatch function unbound: only the game's routine runs, with no log line. Layout fields or the monster-kind constant unbound: the game's routine runs, no event even for a unit whose kind reads 0, one ERROR line naming the first missing name however many deaths follow. The game's routine unbound: one ERROR line, nothing else runs. No fatal error in any case.
- Host side (runtime unit test `monster_death_fault`): a listener that faults while no game is active quiesces its plugin and the game carries on, other plugins' listeners still run, and the fatal path is not taken. The same fault between game-create and game-destroy takes the fatal path and logs `A plugin faulted during gameplay; writing a local crash dump and ending the process.` The core unit tests write a real local dump into a temporary directory and check the file exists and is not empty; refuse UNC, device, relative and non-fixed-drive folders without calling the dump writer; and check that a folder that cannot be created, a writer that fails and a writer that hangs past the timeout each still end the process once, with the dump written off the calling thread.
