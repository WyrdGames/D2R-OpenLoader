# D2RCore compatibility spec, group 11: Rendering, UI and ImGui

Exports: 19. Implementation target: `compat/d2rcore/ui/` inside `OpenLoaderCompatCore.dll`.

## 0. How to read this spec

- **Platform and calling convention.** x64 Windows only. Every export uses the Microsoft x64 calling convention and is exported by its undecorated C name at the ordinal in §1. The game image binds all 19 through its import table, so each export keeps the exact argument list given here, including arguments it only forwards.
- **Forwarding.** `game.fn.orig_<export>` is the game function the export replaces. "Forward" means: call it with exactly the export's own arguments, unchanged and in order (stack arguments included), and return its result unchanged.
- **Game-side names.** Game dependencies are named only through the binding registry: `game.fn.*` (a game function), `game.var.*` (a game global), `game.field.<object>.<field>` (a field of a game object), `game.const.*` (a game-defined value). The host fills every binding from its own manifest. §10 lists them. A `game.var` described as "optional" may be absent from the manifest; the spec says what happens then.
- **Third-party libraries inside the game.** The game links Dear ImGui and FreeType. Their functions are bound like any other game function (`game.fn.imgui_*`, `game.fn.ft_*`). Dear ImGui struct members are named by their public Dear ImGui names. FreeType struct members are reached through `game.field.ft_*` bindings.
- **Core interfaces.** `core.*` names are interfaces of the compat core that other groups or the open plugin host provide, reached through the cross-group dispatch table. §0.3 lists their contracts. Tests replace each with a stand-in.
- **Logging.** `core.log.info/warn/error(text)` write one line to the core log. "Font logging" means the developer settings `d2rloader.developer.logs.enabled` and `d2rloader.developer.logs.fonts` are both true; lines marked "font log" are written only then.
- **Exceptions.** No C++ exception escapes an export.

### 0.1 Debug gating (shared with groups 07 and 13)

`DebugBlocked()` is true when `core.debug.mod_disabled_debug()` is true, or when `game.var.debug_disabled` is non-zero. `core.debug.mod_disabled_debug()` is true while the active mod contains the marker file `data/global/.DISABLE_DEBUG`.

### 0.2 D2RLoader data used by this group

- **Built-in font names.** The 11 built-in text font slots carry these log labels, by slot index 0–10: `Exocet`, `Formal`, `BlizzardGlobal`, `Philosopher`, `SNReilWA`, `TB Gothic`, `KoDia`, `Iris`, `AR FangXinShuh`, `BlizzardGlobalJapanese`, `BlizzardGlobalTraditionalChinese`. The same strings are the built-in `D2WinFontFace` value names.
- **Asset source tags.** D2RLoader's asset resolver reports where a file came from: 1 `BUNDLE`, 2 `MOD`, 3 `MOD-PLUGIN`, 4 `GLOBAL-PLUGIN`, 5 `CACHE`, 6 `CASC`. Any other value prints as `UNKNOWN`.
- **ImGui multilingual glyph ranges.** Pairs of inclusive 16-bit code points, terminated by 0: `0x0020–0x00FF`, `0x0100–0x024F`, `0x0370–0x03FF`, `0x0400–0x052F`, `0x0E00–0x0E7F`, `0x1100–0x11FF`, `0x2000–0x206F`, `0x20A0–0x20CF`, `0x3000–0x30FF`, `0x3130–0x318F`, `0x31F0–0x31FF`, `0x3400–0x4DBF`, `0x4E00–0x9FFF`, `0xAC00–0xD7A3`, `0xF900–0xFAFF`, `0xFF00–0xFFEF`.
- **ImGui multilingual font file.** `data/d2rloader/fonts/blizzardglobaltcunicode.ttf` in D2RLoader's resource store.
- **Classic control marker.** Code point `0xE07E`.

### 0.2.1 Built-in font slots

`game.var.builtin_font_table` is the game's inline array of 11 built-in font slots, not an array of pointers to slots. Slot `i` (0–10) is the address `game.var.builtin_font_table + i × game.const.font_slot_stride`; it is never dereferenced to find the slot. A slot's face is `game.field.font_slot.face` (pointer) and its byte size is `game.field.font_slot.size` (unsigned 32-bit). When the variable is null or the stride is unbound or not positive, every built-in slot reads as absent (no face, size 0) and the step 4 log of §4.2 is skipped.

### 0.2.2 Unbound font bindings

1008, 1009 and 1010 only read game data: the built-in font table, the text system's font map and FreeType's size metrics. They never make up a face or metrics. Before a path uses its bindings, the export checks that each is bound with its kind. On the first one that is not, it logs the error `<Export>: <binding> is unbound` (to stderr when `core.log.error` is itself unbound), records an `unbound` event with the export's ordinal and the binding name as detail (a no-op outside record mode), and returns its empty result: 1010 null, 1008 with `out` zeroed, 1009 false.

The sets are: text system = `game.fn.text_system`; font-map field = `game.field.text_system.font_map`; font map = `game.fn.font_map_resolve_face`, `game.fn.current_language`; built-in table = `game.var.builtin_font_table`, `game.const.font_slot_stride`, `game.field.font_slot.face`; metrics = `game.fn.ft_set_pixel_sizes`, `game.field.ft_face.size`, `game.field.ft_size.ascender/descender/height/max_advance`; glyph = `game.fn.ft_get_char_index`. Each set is checked only where it is used:

- 1008 checks text system and metrics on entry, after zeroing `out`. An unbound `game.fn.ft_set_pixel_sizes` therefore leaves `out` zeroed on purpose: the size metrics are never read for a size that was not set.
- 1009 checks text system and glyph on entry, after the classic control marker test (§0.2).
- `FaceForKey` checks font-map field only after `game.fn.text_system()` returns non-null, and checks font map only when the font map is non-null. A null text system falls back to slot 2 without the font-map field or the font map functions; a null font map falls back to slot 2 without the font map functions.
- `FaceByIndex` checks built-in table only before it reads a built-in slot, never before the registry lookup. A loaded custom font (index 11 and up) resolves without the built-in table.

Null values at run time (no text system, no font map, no face) keep the fallbacks of §4.3.

### 0.3 Core interfaces (stubbable)

| Interface | Contract | Test stand-in |
|---|---|---|
| `core.log.info/warn/error(text)` | one core log line at that level | captured lines |
| `core.settings.font_logging()` | true when font logging (§0) is on | fixed boolean |
| `core.debug.mod_disabled_debug()` | §0.1 | fixed boolean |
| `core.resource.read(path)` → `{bytes, size}` or none | reads a file from D2RLoader's resource store (its own archive). Returned bytes stay valid until process exit | map of path to bytes |
| `core.resource.list(prefix)` → names | every resource-store name that starts with `prefix`, in store order | fixed list |
| `core.assets.resolve(path)` → `{status, bytes, size, source}` | D2RLoader's asset resolver for a data-relative path. `status`: 0 not found, 1 found, 2 found but rejected. `source`: a tag of §0.2 | scripted results |
| `core.assets.from_mod(path)` → bool | true when `path` is served by the active mod's overlay rather than the base game | fixed boolean |
| `core.paths.mod_data_dir()` → wide path or empty | the active mod's loose data root (the directory that holds the mod's `data\` tree); empty when no mod is active | fixed path |
| `core.paths.mod_settings_file()` → wide path or empty | the active mod's `d2rloader.toml`; empty when none | fixed path |
| `core.startup.announce(text)` / `core.startup.in_progress()` / `core.startup.step_done(text)` | startup progress line, "startup still running" flag (cleared by `step_done`), and step completion | recorder |
| `core.herald.copy_snapshot(out)` → bool | copies the Herald diagnostics snapshot (§5.1) under its lock; returns the snapshot's `valid` flag | fixed snapshot |
| `core.reload.phase()` → phase | the Reload feature's phase: `Idle`, `PrepareFailed`, or any other (active) phase | fixed value |
| `core.reload.load_screen_hold()` / `core.reload.clear_load_screen_hold()` | flag set when a Reload starts; it suppresses the terror-zone level message until the load screen is gone | recorder |
| `core.frontend.launch_warning_pending()` → bool | true while any of the frontend's character-environment warning launches is pending (group 09) | fixed boolean |
| `core.net.ui_pump()` / `core.net.ui_pump_requested()` | the TCP/IP session UI pump (group 10) and its "run on the next widget update" request flag | recorder |
| `core.thread.set_ui_thread(id)` / `core.thread.drain_ui_queue()` | records the UI thread and runs every queued "run on UI thread" task (Thread service) | recorder |
| `core.lifecycle.ui_frame()` | per-frame gameplay lifecycle dispatch to plugin listeners | recorder |
| `core.notify.ui_frame()` | posts pending D2RLoader status notifications into the chat log | recorder |
| `core.overlay.render_plugin_frame()` | draws the plugin Overlay service's queued draw lists for this frame (§8.2) | recorder |

## 1. Export index

| Ordinal | Name | Signature | Section |
|-|-|-|-|
| 1002 | `UpdateWidget` | `void (Widget* w)` | 8.3 |
| 1007 | `ReloadTextRenderResourcesAndFonts` | `void (void)` | 4.2 |
| 1008 | `GetHDTextFontMetrics` | `void (int64_t fontKey, int32_t pointSize, int32_t* out4, void* a4)` | 4.4 |
| 1009 | `HasGlyphOrClassicControlMarker` | `bool (uint32_t codePoint, int32_t fontKey, void* a3, void* a4)` | 4.5 |
| 1010 | `GetLoadedTextFontFace` | `FT_Face (uint32_t faceIndex)` | 4.3 |
| 1116 | `DrawDesecratedZonesDebugPanel` | `void (DebugPanelHost* host)` | 5.2 |
| 1118 | `ToggleRoomBoundsOverlay` | `bool (void)` | 6.1 |
| 1119 | `SetCollisionOverlayMode` | `uint8_t (uint8_t mode)` | 6.2 |
| 1120 | `ToggleLogicalRoomOverlay` | `bool (void)` | 6.1 |
| 1123 | `ToggleEnvironmentDetailsOverlay` | `bool (void)` | 6.1 |
| 1124 | `TogglePathingDetailsOverlay` | `bool (void)` | 6.1 |
| 1136 | `FindOrLoadTextureForNullSafeCaller` | `uint64_t (void* a1, Texture** out, void* a3, void* a4)` | 7.2 |
| 1137 | `FindOrLoadMeshTextureForNullSafeCaller` | `uint64_t (void* cache, Texture** out, void* arrayName, void* memberNames, uint32_t count, uint8_t state, uint8_t flag)` | 7.2 |
| 1138 | `LoadVfxTextureWithoutInvalidSlot` | `uint64_t (uint8_t** owner, void* a2, void* a3, void* a4, uint32_t slotOffset, uint32_t a6)` | 7.3 |
| 1139 | `LoadPopcornTextureWithoutInvalidOutput` | `uint64_t (void* a1, Texture** out, void* a3, void* a4)` | 7.2 |
| 1140 | `GetNullInvalid3DTexture` | `void (void* a1, Texture** out)` | 7.4 |
| 1144 | `AddDefaultImGuiFontWithUnicode` | `ImFont* (ImFontAtlas* atlas, a2, a3, a4, a5, a6)` | 3.1 |
| 1168 | `DrawPanelManagerWithReloadScreen` | `void (Widget* panelManager)` | 8.4 |
| 1372 | `FinalizeImGuiFrameWithPluginOverlays` | `void (void)` | 8.2 |

`Widget*`, `DebugPanelHost*`, `Texture*` and `FT_Face` are opaque game pointers. In 1144, `a2`–`a6` are forwarded untouched; `a5` and `a6` are the first two stack arguments. 1137 forwards all seven arguments; `count`, `state` and `flag` are stack arguments 5–7.

## 2. Threads

1002, 1007, 1116, 1144, 1168 and 1372 run on the game's UI/render thread. 1008–1010 run wherever the game lays out text. 1118–1124 run on the client main thread. 1136–1140 run on the game's resource loader threads, which is why 1136–1139 clear output slots with an atomic compare-and-swap.

## 3. ImGui

### 3.1 `AddDefaultImGuiFontWithUnicode` (1144)

Replaces the game's "add default ImGui font" call so ImGui text also covers Korean and Chinese.

1. `font = orig(atlas, a2, a3, a4, a5, a6)` (forward).
2. If `font` is null: return null.
3. `r = core.resource.read("data/d2rloader/fonts/blizzardglobaltcunicode.ttf")`. If it fails or `size == 0`: `core.log.error("ImGui multilingual font could not be loaded; Korean and Chinese debug text may be missing.")`, return `font`.
4. If `size ≥ 2^31`: `core.log.error("ImGui multilingual font is too large to load.")`, return `font`.
5. Build a zeroed `ImFontConfig` and set: `FontData = r.bytes`, `FontDataSize = size`, `FontDataOwnedByAtlas = false`, `SizePixels = 13.0`, `OversampleH = 3`, `OversampleV = 1`, `PixelSnapH = false`, `GlyphRanges` = the table of §0.2, `GlyphMinAdvanceX = 0`, `GlyphMaxAdvanceX = FLT_MAX`, `MergeMode = true`, `RasterizerMultiply = 1.0`, `EllipsisChar = 0xFFFF`, `DstFont = font`. All other members are zero.
6. If `game.fn.imgui_atlas_add_font(atlas, &config)` returns null: `core.log.error("ImGui multilingual font could not be merged; Korean and Chinese debug text may be missing.")`.
7. Return `font` (always the original's result).

If any step after 1 throws: `core.log.error("ImGui multilingual font setup failed unexpectedly; the default font will remain active.")` and return `font`.

## 4. Text fonts

### 4.1 Custom font registry (D2RLoader format)

D2RLoader lets a mod add text fonts that the game's UI layouts can name like built-in fonts. The registry is a list of entries `{name, path, index, active, size, bytes, face}`, guarded by one reader/writer lock:

- `name`: the reflection enum name (§4.1.2), unique, never one of the 11 built-in names.
- `path`: the data-relative path of the font file.
- `index`: the entry's `D2WinFontFace` value. Built-in values are 0–10; custom values are 11 and up.
- `active`: true for entries registered by the latest rebuild.
- `size`, `bytes`, `face`: the loaded font, empty until §4.2 loads it.

#### 4.1.1 Rebuild (`RebuildFontRegistry`)

Run by §4.2 step 4 and by core start-up. Candidates are collected in this order, each through `AddCandidate(source name, path, origin)` (§4.1.2):

1. **Resource store.** For each name in `core.resource.list("data/hd/ui/fonts/")`: the candidate name is the file name without directory and extension; the path is the resource name. The candidates from this step are then sorted ascending by enum name.
2. **Mod settings.** If `core.paths.mod_settings_file()` is non-empty and the file reads in full (at most 1 MiB): parse it line by line (a trailing CR is dropped). A line starting with `[` opens a section; the section name is the text between `[` and the next `]`, lower-cased. In the section named exactly `d2rcore.fonts`, each line `key = value` is a candidate: `key` and `value` are trimmed, and a `value` wrapped in single or double quotes is unquoted. Lines without `=` are ignored.
3. **Loose font directory.** If `core.paths.mod_data_dir()` is non-empty and `<mod_data_dir>\data\hd\ui\fonts` is a directory: each regular file in it (not recursive) is a candidate named by its file name without extension, with origin `loose font directory`. If enumerating fails: `core.log.warn("Font config: loose font auto-discovery failed.")`.
4. Candidates from steps 2 and 3 are sorted ascending by enum name after collection (step 1 keeps its own sorted order ahead of them).

Then, under the write lock, the registry is replaced: an existing entry whose name is still a candidate keeps its `index` and loaded font; entries no longer present are released (`game.fn.ft_done_face(face)`, `game.fn.game_free(bytes)`) and dropped; new entries get the next unused index starting at 11. Every entry is marked `active`. Finally every active entry's name is registered as a value of the game's `D2WinFontFace` reflection enum equal to its index, with `game.fn.reflection_enum_add_value("D2WinFontFace", name, index)`; on success the core logs (font log) `Font config: registered <n> custom D2WinFontFace enum value(s).`, on failure `core.log.error("Font config: failed to register custom font enum values.")`. If the rebuild itself fails: `core.log.error("Font config: failed to refresh custom font definitions.")` and the registry is left as it was.

#### 4.1.2 `AddCandidate(sourceName, path, origin)`

1. **Path.** Replace every `\` with `/` and lower-case ASCII letters. Drop leading `/`. If the result does not start with `data/`, prefix `data/hd/ui/fonts/`.
2. **Extension.** Unless the path ends in `.ttf` or `.otf`: warn `Font config: skipped <sourceName> (<path> is not a .ttf/.otf resource).` and stop.
3. **Enum name.** Walk the bytes of `sourceName` (for steps 1 and 3 of §4.1.1, the file name without extension; for step 2, the key) with a flag `cap = false`:
   - an ASCII letter or digit is appended, upper-cased first if `cap` is set and it is a lower-case letter; then `cap = false`;
   - `_` is appended when the output is non-empty, with `cap = false`; a leading `_` is dropped;
   - any other byte is dropped and sets `cap` to "output is non-empty".

   If the output is empty: warn `Font config: skipped <sourceName> from <origin> (could not make a reflection enum name).` and stop. If it starts with a digit, prefix `Font`. If it starts with a lower-case letter, upper-case it.
4. **Built-in collision.** If the name equals (case-sensitive) one of the 11 built-in names of §0.2: warn `Font config: skipped <name> from <origin> (name collides with a built-in D2WinFontFace).` and stop.
5. **Duplicate.** If a candidate with the same name (case-sensitive) already exists: warn `Font config: skipped duplicate custom font <name> from <origin>.` and stop. The first candidate wins.
6. Append `{name, path}` and log (font log) `Font config: discovered custom font <name> => <path>.`

`origin` is the resource-store name, the settings file path, or the text `loose font directory`.

### 4.2 `ReloadTextRenderResourcesAndFonts` (1007)

`void ReloadTextRenderResourcesAndFonts(void)`.

1. If `core.startup.in_progress()`: `core.startup.announce("Loading text and font resources")`.
2. Under the write lock: clear `size`, `bytes` and `face` of every registry entry (without releasing them; they were released by the game's text reset in step 3 or by the previous step 5).
3. `orig()` (the game's own text resource and built-in font load).
4. If font logging is on: for each built-in slot `i` = 0…10, with built-in slot `i` (§0.2.1) and `p = game.var.builtin_font_paths[i]`, log `Font load: built-in [<i>] <label> <state> from <p or "<null>"> (<game.field.font_slot.size> bytes, face=<game.field.font_slot.face as pointer>).` where `<label>` is the slot's name (§0.2) and `<state>` is `loaded` when the slot's face is non-null, else `not loaded`. The line's source tag is `MOD` when the face is loaded, `p` is non-empty and `core.assets.from_mod(p)`; `CASC` when loaded and not from the mod; otherwise `UNKNOWN`.
5. `RebuildFontRegistry()` (§4.1.1), including the enum registration.
6. Under the write lock: if `*game.var.ft_library` is null, warn `Font load: FreeType library is unavailable; custom fonts were not loaded.` Otherwise, for each entry with `active` set, in registry order:
   1. Release any loaded font (`ft_done_face(face)` if non-null, `game_free(bytes)` if non-null) and clear the three fields.
   2. `a = core.assets.resolve(path)`.
      - `a.status == 1`: if `a.size == 0` or `a.size ≥ 2^32`, warn `Font load: skipped fallback custom font <name> at <path> (invalid size).` and treat as rejected. Else copy the bytes into `game.fn.game_alloc(a.size)`; if that returns null, warn `Font load: failed to allocate fallback bytes for custom font <name> at <path>.` and treat as rejected. Source tag = `a.source`.
      - `a.status == 0`: open `path` with `game.fn.file_open(path)`. If null: warn `Font load: failed to open custom font <name> at <path>.` and continue with the next entry. Get its size with `game.fn.file_size(h)`; if that is 0 or ≥ 2^32: close, warn `Font load: skipped custom font <name> at <path> (invalid size).`, then also warn the "failed to open" line, and continue. Allocate with `game_alloc(size)`; on null: close, warn `Font load: failed to allocate bytes for custom font <name> at <path>.` plus the "failed to open" line, continue. Read with `game.fn.file_read(h, buf, size, &got)` and close; unless the read succeeded with `got == size`: `game_free(buf)`, warn `Font load: failed to read custom font <name> at <path>.` plus the "failed to open" line, continue. Source tag = `MOD` if `core.assets.from_mod(path)` else `CASC`.
      - `a.status == 2` or rejected above: warn `Font load: rejected invalid higher-priority custom font <name> at <path>.` and continue.
   3. `err = game.fn.ft_new_memory_face(*ft_library, buf, size, 0, &face)`. If `err != 0` or `face` is null: `game_free(buf)`, warn `Font load: FreeType rejected custom font <name> at <path>.`, continue.
   4. Store `size`, `bytes = buf`, `face`. Font log `Font load: custom [<index>] <name> loaded from <path> (<size> bytes, face=<face>).` with the source tag.
7. If start-up was in progress: `core.startup.step_done("Text and font resources loaded.")`.

### 4.3 `GetLoadedTextFontFace` (1010)

`FT_Face GetLoadedTextFontFace(uint32_t faceIndex)` — `FaceByIndex(faceIndex)`, which checks the built-in table bindings (§0.2.2) before step 1 or 3 reads a built-in slot:

1. If `faceIndex < 11` and built-in slot `faceIndex` (§0.2.1) has a non-null face: return it.
2. If `faceIndex ≥ 11`: under the read lock, return the face of the first registry entry with `index == faceIndex`, `active` set and a non-null face.
3. Otherwise return the face of built-in slot 2; if that is null, the face of slot 0 (which may be null).

`FaceForKey(fontKey)`: `ts = game.fn.text_system()`; if `ts` is null, return the step-3 fallback; else check the font-map field binding (§0.2.2) and read `fontMap = game.field.text_system.font_map` of `ts`; if `fontMap` is null, return the step-3 fallback; else check the font map bindings (§0.2.2) and return `FaceByIndex(game.fn.font_map_resolve_face(fontMap, fontKey, game.fn.current_language()))`.

### 4.4 `GetHDTextFontMetrics` (1008)

`void GetHDTextFontMetrics(int64_t fontKey, int32_t pointSize, int32_t* out, void* a4)`.

1. If `out` is null: return.
2. Zero `out[0..3]`; return if a text system or metrics binding of §0.2.2 is unbound. With `game.fn.ft_set_pixel_sizes` unbound, `out` stays zeroed.
3. `face = FaceForKey(fontKey)`; if null, return.
4. `px = trunc(float(pointSize) * 100 / 72 + 0.5)`, computed in single precision. `game.fn.ft_set_pixel_sizes(face, px, px)`.
5. `size = game.field.ft_face.size` of `face`; if null, return.
6. `out[0..3]` = `ascender`, `descender`, `height`, `max_advance` of `game.field.ft_size.*`, each a 26.6 fixed-point value converted with floor division by 64 (arithmetic shift right by 6).

### 4.5 `HasGlyphOrClassicControlMarker` (1009)

`bool HasGlyphOrClassicControlMarker(uint32_t cp, int32_t fontKey, void* a3, void* a4)`: `face = FaceForKey(fontKey)`. Return true when `cp == 0xE07E`, or when `face` is non-null and `game.fn.ft_get_char_index(face, cp) != 0`. Otherwise false.

## 5. Desecrated zones debug panel

### 5.1 Herald diagnostics snapshot (D2RLoader format)

Produced by the Herald progression feature, read here only through `core.herald.copy_snapshot`. Logical fields:

- `valid`; `difficulty` (0 Normal, 1 Nightmare, 2 Hell; other values print `Unknown`); `game_number`; `current_tier`; `max_tier`; `active_levels`; `herald_levels`; `shown_levels` (≤ 32) and `levels[shown_levels]`.
- Each level entry: `level`, `group` (32-bit id), `weight`, `max_tiers`, `curves`, `evaluated`, `latest_group`, `rooms_done`, `rooms_total`, `txt_override`, `kills`, `kills_total`, `room_fraction`, `kill_fraction`, `level_product`, `weighted_contribution`, `group_completion`.
- Last death: `last_monster`, `last_level`, `unit_flags`, `eligibility` (index into the 20 reasons below), `outcome` (index into the 12 outcomes below).
- Last eligible evaluation: `eval_level`, `eval_kills`, `eval_kills_total`, `eval_kill_fraction`, `eval_rooms`, `eval_rooms_total`, `eval_room_fraction`, `eval_txt_override`, `eval_progress`, `previous_completion`, `since_previous`.
- Tier roll: `selected_tier`, `selected_max`, `chance_base`, `chance_curve`, `chance_total`, `roll_made`, `roll`, curve `slope`, `midpoint`, `asymptote`, `shift`.
- Pipeline counters (64-bit): `deaths`, `eligible`, `rolls`, `accepted`, `materialized`; `queued`, `active_spawners`.
- Rejections, per reason 0–19: `count` (64-bit), `monster`, `level`, `flags`.

Eligibility reasons 0–19: `not evaluated`, `eligible`, `invalid unit or game`, `monster lacks the Desecrated state`, `excluded from native kill progress`, `monster class is invalid`, `MonStats row is missing`, `MonStats CannotHerald flag`, `MonStats2 row is missing`, `monster is a critter`, `monster lacks a walk layout`, `monster has zero height`, `monster runtime data is missing`, `monster is a Herald or Herald minion`, `runtime NoTreasureClass unit flag`, `runtime NoXp unit flag`, `monster level is invalid`, `level runtime is missing`, `level runtime is not desecrated`, `level is absent from the active 3.2 config`. Other values print `unknown`.

Outcomes 0–11: `no attempt recorded`, `active zone data rebuilt`, `monster rejected`, `natural Herald tiers are disabled for this game mode or difficulty`, `the current tier curve has not reached a positive chance yet`, `chance roll failed`, `Herald accepted; spawner queued for a valid room`, `Herald accepted; spawner missile created`, `queued spawner created after a room change`, `spawner missile configuration is invalid`, `Herald materialized`, `Herald creation failed; spawner returned to the queue`. Other values print `unknown`.

### 5.2 `DrawDesecratedZonesDebugPanel` (1116)

`void DrawDesecratedZonesDebugPanel(DebugPanelHost* host)`. ImGui calls are `game.fn.imgui_*`; `Text(fmt, …)` is printf-formatted text.

1. If `host` is null: return.
2. `valid = core.herald.copy_snapshot(&s)`. If not `valid`: forward to `orig(host)` and return.
3. If `game.field.debug_panel_host.desecrated_zones_open` of `host` is not 1: return.
4. If `imgui_begin("Desecrated Zones", &host.desecrated_zones_open, 0)` is false: `imgui_end()` and return.
5. Header:
   - `3.2 Herald progress - RotW <difficulty name> - game <game_number>`
   - `Current Herald tier: <current_tier>/<max_tier>`
   - `Active levels: <active_levels> (<herald_levels> Herald-enabled)`
6. If `max_tier > 0`: with `t = max(current_tier, 1)`, draw buttons on one line (`imgui_same_line(0, -1)` between them) and submit console commands with `game.fn.console_execute(text)` (an MSVC `std::string`); a command is submitted only if its formatted length is 1–15 characters:
   - `Tier +`: if pressed and `t < max_tier`: `setheraldtier <t+1>`.
   - `Tier -`: if pressed and `current_tier > 1`: `setheraldtier <t-1>`.
   - `Max Tier`: `setheraldtier <max_tier>`.
   - `Reset Tier`: `setheraldtier 1`.
   - `Spawn Herald`: `heraldspawn 0`.
7. If `imgui_collapsing_header("Active 3.2 level progress", 0)`: text `Progress belongs to levels and their shared groups, not individual players.`; then for each of the `shown_levels` entries: `imgui_separator()`, `Level <level><suffix>` (suffix ` - latest evaluated group` when `latest_group`), `Group <group as %08X>, weight <%.3f>, max tiers <n>, configured curves <n>`; then if not `evaluated`: `Progress has not been evaluated for this group yet.`; else `Rooms: <done>/<total> (<room_fraction×100 %.2f>%), TXT override <n>`, `Kills: <kills>/<total> (<kill_fraction×100 %.2f>%)`, `Level product: <level_product×100 %.2f>%; weighted group contribution: <%.2f> percentage points`, `Group completion at this evaluation: <%.2f>%`. After the list, if `shown_levels < active_levels`: `<active_levels − shown_levels> additional levels are not displayed.`
8. `imgui_separator()`; `Last death: monster <last_monster>, level <last_level>`; `Runtime unit flags: <%08X>`; `Eligibility: <reason>`; if `eligibility == 14`, add `NoTreasureClass is unit flag 0x00020000, not a MonStats TreasureClass column.`; `Outcome: <outcome>`.
9. `imgui_separator()`; `Last eligible evaluation (level <eval_level>):`; `Level kill progress: <k>/<t> (<%.2f>%)`; `Level accumulated room progress: <r>/<t> (<%.2f>%), TXT override <n>`; `Herald progress for this level's group: <%.2f>%`; the three fixed lines `Each level contributes room progress x native kill progress, using its configured weight.`, `The latest eligible death from any player selects the group shown here.`, `Kill progress may fall when newly populated rooms add monsters to the level total.`; `Previous Herald completion: <%.2f>%`; `Progress since previous Herald: <%.2f>%`.
10. `imgui_separator()`; `Selected tier: <selected_tier>/<selected_max>`; `Chance: <base %.5f>% base + <curve %.5f>% curve = <total %.5f>%`. If `selected_tier ≥ 1`, compute the **onset** with `C(p) = asymptote / (1 + e^(−slope·(p − midpoint))) + shift`, defined as 0 when the denominator is 0, and `T(p) = clamp(C(p) + chance_base, 0, 100)`, all in single precision:
    - if `C(0) + chance_base > 0`: onset = 0;
    - else if `C(100) + chance_base < 0` or `T(100) = 0`: no onset;
    - else bisect 24 times on `[lo, hi] = [0, 100]`: `m = (lo + hi)/2`; if `T(max(m, 0)) > 0` then `hi = m` else `lo = m`; onset = `hi`.

    Print `Positive chance begins after about <onset %.2f>% progress since the previous Herald.` or `This tier does not reach a positive chance within 100% progress.`
11. `Last roll: <roll %.5f>% (passed|failed)` (passed when `roll ≤ chance_total`) if `roll_made`, else `Last roll: not made`; `Curve: slope <%.5f>, midpoint <%.2f>, asymptote <%.5f>, shift <%.5f>`.
12. `imgui_separator()`; `Pipeline: deaths <n>, eligible <n>, rolls <n>, accepted <n>, materialized <n>`; `Pending: <queued> queued, <active_spawners> active spawner missiles`.
13. If `imgui_collapsing_header("Rejected deaths by reason", 0)`: for each reason with non-zero count, `<reason>: <count> (last monster <m>, level <l>, flags <%08X>)`; if none, `No rejected deaths recorded in the current zone.`
14. `imgui_end()`.

## 6. Developer overlay toggles

### 6.1 `ToggleRoomBoundsOverlay` (1118), `ToggleLogicalRoomOverlay` (1120), `ToggleEnvironmentDetailsOverlay` (1123), `TogglePathingDetailsOverlay` (1124)

`bool Toggle…(void)`, each on its own optional 32-bit game global: 1118 `game.var.overlay_room_bounds`, 1120 `game.var.overlay_logical_rooms`, 1123 `game.var.overlay_environment_details`, 1124 `game.var.overlay_pathing_details`.

1. If `core.debug.mod_disabled_debug()`: return false, no change.
2. If the toggle binding is absent or `game.var.debug_disabled` is non-zero: return false, no change.
3. Store 1 if the current value is 0, else 0. Return true exactly when 1 was stored.

### 6.2 `SetCollisionOverlayMode` (1119)

`uint8_t SetCollisionOverlayMode(uint8_t mode)` on optional `game.var.overlay_collision`:

1. If `core.debug.mod_disabled_debug()`: return 0.
2. If the binding is absent or `game.var.debug_disabled` is non-zero: return 0.
3. If the current value is 1: store 0 and return 0.
4. Otherwise store `mode != 0 ? 1 : 0` and return `mode` unchanged (a non-zero `mode` other than 1 is returned as given).

## 7. Texture loads

### 7.1 `ClearInvalid(slot)`

The game hands out placeholder textures (`*game.var.invalid_texture_primary`, `*game.var.invalid_texture_secondary`, either may be null or absent) holding a reference. `ClearInvalid(slot)` turns a placeholder result into null:

1. `A` = primary placeholder or null, `B` = secondary placeholder or null.
2. If `slot` and `A` are non-null: atomically compare-and-swap `*slot` from `A` to null. If it swapped: `game.fn.texture_release(A)` and stop.
3. If `slot` and `B` are non-null and `B != A`: atomically compare-and-swap `*slot` from `B` to null; if it swapped, `game.fn.texture_release(B)`.

### 7.2 `FindOrLoadTextureForNullSafeCaller` (1136), `FindOrLoadMeshTextureForNullSafeCaller` (1137), `LoadPopcornTextureWithoutInvalidOutput` (1139)

1136 and 1139: `r = orig(a1, out, a3, a4)` (forward). 1137: `r = orig(cache, out, arrayName, memberNames, count, state, flag)` (forward, all seven; the original reads the stack arguments, and dropping them hands it a garbage count; `state` is a byte, so the upper bits of its slot are garbage). Then `ClearInvalid(out)`. Return `r`.

### 7.3 `LoadVfxTextureWithoutInvalidSlot` (1138)

`r = orig(owner, a2, a3, a4, slotOffset, a6)` (forward, all six). Then the slot is `*owner + slotOffset` when `owner` is non-null, `*owner` is non-null and `slotOffset ≤ 1048576`; otherwise there is no slot. `ClearInvalid(slot)`. Return `r`.

### 7.4 `GetNullInvalid3DTexture` (1140)

If `out` is non-null, store null into `*out`. The original is never called; no reference is taken or released.

## 8. Frame and panel hooks

### 8.1 Widget tree terms

`children(w)` is the vector `game.field.widget.children` with `game.field.widget.children_count` entries (null entries allowed). `game.field.widget.active` and `game.field.widget.visible` are flags (1 = set). `game.field.widget.name` is a C string (null = `""`), `game.field.widget.parent` a widget. `game.fn.widget_update(w)`, `game.fn.widget_draw(w)` and `game.fn.widget_type_chain(w)` perform the widget's virtual update, virtual draw and type-name chain lookup; the chain is a linked list of nodes with `game.field.type_node.name` and `game.field.type_node.next`. `PanelManager()` is `*game.var.panel_manager` (may be null).

### 8.2 `FinalizeImGuiFrameWithPluginOverlays` (1372)

1. `core.overlay.render_plugin_frame()`.
2. `orig()`.

Contract of `core.overlay.render_plugin_frame()` (informative; the Overlay service owns it): when the Overlay service is enabled and ImGui's current display size is finite and positive and its framebuffer scale and the current frame's delta time are finite, it publishes the frame geometry to plugins, collects their draw lists and, if any exist, opens a borderless, input-transparent, full-display ImGui window named `##D2RLoaderPluginOverlay` at position (0, 0) with the display size, renders the lists into that window's draw list between a clip-rect push and pop, and closes the window.

### 8.3 `UpdateWidget` (1002)

`void UpdateWidget(Widget* w)` — replaces the game's base widget update.

1. If `w` is non-null and `w == PanelManager()`: run, in order, `core.net.ui_pump()`; `core.thread.set_ui_thread(GetCurrentThreadId())` then `core.thread.drain_ui_queue()`; `core.lifecycle.ui_frame()`; the 216 re-apply `ol_cr_session_ui_frame_restore()` (group 15); `core.notify.ui_frame()`.
2. Otherwise: if `core.net.ui_pump_requested()`, call `core.net.ui_pump()`. Then, if `w` is null, return.
3. If `w.active` (1 byte) is 1 and `children(w)` is non-empty: for each non-null child whose `active` (1 byte) is 1, dispatch its update via vtable byte offset `game.const.widget_vtable_update` when bound (non-negative and pointer-aligned, skipping null vtable or slot), otherwise fall back to `game.fn.widget_update(child)`. A child's update can add, remove or reorder children, so the walk goes over the children present when it started, each at most once, and skips any that have since been removed. A child added during the walk is first updated on the next one.
4. After the children update, if the vtable pointer of `w` equals `game.var.main_menu_panel_vtable`, run the main-menu tick `ol_cr_frontend_tick(w)` (group 09).

### 8.4 `DrawPanelManagerWithReloadScreen` (1168)

`void DrawPanelManagerWithReloadScreen(Widget* pm)`.

**`ReloadScreenActive(pm)`** is true only when all hold: `core.reload.phase()` is neither `Idle` nor `PrepareFailed`; `pm` is non-null and equals `PanelManager()`; `core.frontend.launch_warning_pending()` is false; and no child of `pm` that is `visible` and not named `MainMenuLoadingPanel` has a node named `Modal` in its type chain.

1. If `ReloadScreenActive(pm)`:
   1. `p = game.fn.panel_find_child(pm, "LoadScreenPanel")`. If null: `p = game.fn.panel_create_child(pm, "LoadScreenPanel")`; if still null, go to step 2; else clear `p.active` and `p.visible`.
   2. `game.fn.panel_screen_rect(pm, &r)` (`r = {x, y, w, h}`); `game.fn.draw_filled_rect(x, y, x + w, y + h, &{0, 0, 0, 1.0}, 1)` (opaque black).
   3. Save `p.visible` and `p.parent`; set `p.visible = 1`; if `p.parent` is null set it to `pm`; `game.fn.widget_draw(p)`; restore both saved values.
   4. Return. The original draw is not called.
2. `orig(pm)`.
3. If `core.reload.load_screen_hold()` is set, `core.reload.phase()` is `Idle` or `PrepareFailed`, and `pm` is non-null and equals `PanelManager()`: if `panel_find_child(pm, "LoadScreenPanel")` is null or not `visible`, `core.reload.clear_load_screen_hold()`.

## 9. Coverage

19 of 19: 1002, 1007, 1008, 1009, 1010, 1116, 1118, 1119, 1120, 1123, 1124, 1136, 1137, 1138, 1139, 1140, 1144, 1168, 1372.

## 10. Game-side bindings

| Kind | Names |
|-|-|
| `game.fn` (originals) | `orig_ReloadTextRenderResourcesAndFonts`, `orig_DrawDesecratedZonesDebugPanel`, `orig_FindOrLoadTextureForNullSafeCaller`, `orig_FindOrLoadMeshTextureForNullSafeCaller`, `orig_LoadVfxTextureWithoutInvalidSlot`, `orig_LoadPopcornTextureWithoutInvalidOutput`, `orig_AddDefaultImGuiFontWithUnicode`, `orig_DrawPanelManagerWithReloadScreen`, `orig_FinalizeImGuiFrameWithPluginOverlays` |
| `game.fn` (ImGui) | `imgui_atlas_add_font`, `imgui_begin`, `imgui_end`, `imgui_text`, `imgui_button`, `imgui_same_line`, `imgui_separator`, `imgui_collapsing_header` |
| `game.fn` (FreeType) | `ft_new_memory_face`, `ft_done_face`, `ft_set_pixel_sizes`, `ft_get_char_index` |
| `game.fn` (other) | `console_execute`, `texture_release`, `game_alloc`, `game_free`, `file_open`, `file_size`, `file_read`, `file_close`, `text_system`, `current_language`, `font_map_resolve_face`, `reflection_enum_add_value`, `panel_find_child`, `panel_create_child`, `panel_screen_rect`, `draw_filled_rect`, `widget_update`, `widget_draw`, `widget_type_chain` |
| `game.var` | `debug_disabled`, `main_menu_panel_vtable`, `overlay_room_bounds` (optional), `overlay_collision` (optional), `overlay_logical_rooms` (optional), `overlay_environment_details` (optional), `overlay_pathing_details` (optional), `invalid_texture_primary` (optional), `invalid_texture_secondary` (optional), `ft_library`, `builtin_font_table`, `builtin_font_paths`, `panel_manager` |
| `game.field` | `debug_panel_host.desecrated_zones_open`; `font_slot.face`, `font_slot.size`; `text_system.font_map`; `ft_face.size`; `ft_size.ascender`, `ft_size.descender`, `ft_size.height`, `ft_size.max_advance`; `widget.active`, `widget.visible`, `widget.name`, `widget.parent`, `widget.children`, `widget.children_count`; `type_node.name`, `type_node.next` |
| `game.const` | `font_slot_stride` (byte distance between built-in font slots, §0.2.1), `widget_vtable_update` (optional byte offset of `Widget::Update` in widget vtable; preferred over `game.fn.widget_update`) |

## 11. Synthetic test vectors (fakegame)

All inputs are synthetic. Font vectors use a generated two-glyph test font; no game or CASC bytes are used.

| # | Export | Setup | Call | Expected |
|-|-|-|-|-|
| V1 | 1118 | mod debug disabled | call | false; toggle unchanged |
| V2 | 1118 | `debug_disabled` 1 | call | false; unchanged |
| V3 | 1118 | toggle 0 | call | true; toggle 1 |
| V4 | 1120 | toggle 7 | call | false; toggle 0 |
| V5 | 1124 | toggle binding absent | call | false |
| V6 | 1119 | current 0 | `(5)` | returns 5; stored 1 |
| V7 | 1119 | current 1 | `(1)` | returns 0; stored 0 |
| V8 | 1119 | current 0 | `(0)` | returns 0; stored 0 |
| V9 | 1119 | `debug_disabled` 1 | `(1)` | returns 0; unchanged |
| V10 | 1136 | orig writes placeholder A, returns 9 | call | returns 9; `*out` null; release(A) once |
| V11 | 1137 | orig writes B (≠ A) | call | `*out` null; release(B) once |
| V12 | 1139 | orig writes texture T | call | `*out == T`; no release |
| V13 | 1139 | `out` null | call | orig result; no release |
| V14 | 1138 | owner buffer; orig writes A at offset 16; `slotOffset` 16 | call | slot null; release(A) |
| V15 | 1138 | `slotOffset` 1048577 | call | slot untouched; no release |
| V16 | 1138 | `*owner` null | call | no release; orig result |
| V17 | 1140 | `*out` = X | call | `*out` null; no release |
| V18 | 1010 | slot 4 face F4 | `(4)` | F4 |
| V19 | 1010 | slot 4 null; slot 2 face F2 | `(4)` | F2 |
| V20 | 1010 | registry entry index 11, active, face C | `(11)` | C |
| V21 | 1010 | no entry 12; slot 2 null; slot 0 F0 | `(12)` | F0 |
| V22 | 1009 | no face resolvable | `(0xE07E, k)` | true |
| V23 | 1009 | no face | `(0x41, k)` | false |
| V24 | 1009 | face has glyph 0x41 | `(0x41, k)` | true |
| V25 | 1008 | `out` null | call | no effect |
| V26 | 1008 | face; stub size metrics asc 1000, desc −300, height 1280, adv 640 | `(k, 12, out)` | `ft_set_pixel_sizes(face, 17, 17)`; `out = {15, −5, 20, 10}` |
| V27 | 1008 | no face | `(k, 12, out)` | `out = {0,0,0,0}` |
| V28 | 1144 | orig returns null | call | null; no resource read |
| V29 | 1144 | orig returns F; resource 100 bytes; add_font succeeds | call | returns F; one add_font with `MergeMode` true, `SizePixels` 13, `DstFont` F, `FontDataOwnedByAtlas` false |
| V30 | 1144 | resource missing | call | returns F; error line "could not be loaded" |
| V31 | 1144 | add_font returns null | call | returns F; error line "could not be merged" |
| V32 | 4.1.2 | candidate `my-font.ttf` | add | name `MyFont` |
| V33 | 4.1.2 | candidate `3d_title.otf` | add | name `Font3d_title` |
| V34 | 4.1.2 | candidate `Exocet.ttf` | add | skipped (built-in collision) |
| V35 | 4.1.2 | candidate `--.ttf` | add | skipped (no enum name) |
| V36 | 4.1.2 | candidate `foo.png` | add | skipped (not .ttf/.otf) |
| V37 | 4.1.2 | `My Font.ttf` then `my_font.ttf` | add both | `MyFont`, then `My_font` (both kept) |
| V38 | 4.1.2 | `MyFont.ttf` twice | add both | second skipped as duplicate |
| V39 | 4.1.1 | settings `[D2RCore.Fonts]` / `Title = "fonts\Title.TTF"` | rebuild | entry `Title` path `data/hd/ui/fonts/fonts/title.ttf` |
| V40 | 1007 | registry entry with asset status 1, 64 bytes; FreeType stub accepts | call | entry size 64, face set; orig called once before the rebuild |
| V41 | 1007 | asset status 0; file open fails | call | warn "failed to open"; entry face null |
| V42 | 1007 | asset status 2 | call | warn "rejected invalid higher-priority" |
| V43 | 1007 | `ft_library` null | call | warn "FreeType library is unavailable"; no loads |
| V44 | 1116 | `host` null | call | nothing |
| V45 | 1116 | snapshot invalid | call | orig(host) only |
| V46 | 1116 | valid; open flag 0 | call | no ImGui calls; no orig |
| V47 | 1116 | valid; open; max_tier 5, current 2; `Tier +` pressed | call | `console_execute("setheraldtier 3")` |
| V48 | 1116 | max_tier 0 | call | no buttons drawn |
| V49 | 1116 | slope 1, midpoint 50, asymptote 10, shift −5, base 0, tier 1 | call | onset line `about 50.00%` |
| V50 | 1116 | eligibility 25, outcome 12 | call | `Eligibility: unknown`, `Outcome: unknown` |
| V51 | 1372 | — | call | overlay render, then orig, in that order |
| V52 | 1002 | `w` = panel manager; 3 children: active, inactive, null | call | five core pumps in order; update called once (active child) |
| V53 | 1002 | `w` null; pump requested | call | `core.net.ui_pump()` once; no update |
| V54 | 1002 | `w` not root; `w.active` 0 | call | no child updates |
| V55 | 1168 | phase Idle | call | orig only |
| V56 | 1168 | phase active; root pm; no modal | call | black rect over pm rect; LoadScreenPanel drawn with visible 1 and restored after; orig not called |
| V57 | 1168 | phase active; visible child `X` with `Modal` in its type chain | call | orig only |
| V58 | 1168 | phase Idle; hold set; LoadScreenPanel absent | call | orig; hold cleared |
| V59 | 1168 | phase Idle; hold set; LoadScreenPanel visible | call | orig; hold kept |
| V61 | 1008 | font map resolves key 2 to slot 5; size metrics asc 51×64+10, desc −13×64, height 62×64, adv 70×64 | `(2, 32, out)` | `ft_set_pixel_sizes(face, 44, 44)`; `out = {51, −13, 62, 70}`; no error |
| V62 | 1010 | only `core.log.error` bound | `(0)` | null; error `GetLoadedTextFontFace: game.var.builtin_font_table is unbound` |
| V63 | 1008 / 1009 | text system, font map and built-in table bound; FreeType bindings unbound | 1008 `(2, 32, out)`; 1009 `(65, 2)` and `(marker, 2)` | `out` zeroed, error names `game.fn.ft_set_pixel_sizes`; 1009 false with error naming `game.fn.ft_get_char_index`, true for the marker; two errors in all |
| V64 | 1010 / 1008 / 1009 | custom font registered at index 11; font map resolves key 2 to 11; built-in table unbound; size metrics asc 20×64, desc −4×64, height 24×64, adv 18×64 | 1010 `(11)` and `(12)`; 1008 `(2, 32, out)`; 1009 `(65, 2)` | 1010 `(11)` returns the custom face; `out = {20, −4, 24, 18}`; 1009 true; 1010 `(12)` null with error naming `game.var.builtin_font_table`; one error in all |
| V65 | 1008 | font map functions unbound; slot 2 face with asc 10×64, desc −2×64, height 12×64, adv 9×64 | `(2, 32, out)` with a null font map, then with a non-null font map | first `out = {10, −2, 12, 9}`, no error; then `out` zeroed with error naming `game.fn.font_map_resolve_face` |
| V66 | 1010 | record mode on; only `core.log.error` bound | `(0)` | null; record file has an `unbound` row for 1010 with detail `game.var.builtin_font_table` |
| V60 | 1010 / 1007 | built-in slots inline at a synthetic stride; slot 7 face F7, 32-bit size 1234 followed by non-zero bytes; font logging on | `(7)`; reload | F7; log `built-in [7] Iris loaded from <p> (1234 bytes, face=F7)`; slot 6 logs `not loaded from <null> (0 bytes` |
