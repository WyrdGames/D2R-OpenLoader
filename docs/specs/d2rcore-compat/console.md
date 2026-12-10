# D2RCore compatibility spec — Group 12: Console, logging and debug

Exports: 8. Target directory: `compat/d2rcore/console/`.

## 0. Conventions

- **Calling convention.** Every export uses the Microsoft x64 calling convention. Names are undecorated C names exported at the listed ordinals.
- **Bindings.** An implementation reaches the game only through the binding registry:
  - `game.fn.<name>`: a game function, called with the arguments shown;
  - `game.var.<name>`: a game global (the registry gives its address);
  - `game.field.<struct>.<name>`: a field of a game structure, read or written through the registry accessor;
  - `game.const.<name>`: a game constant supplied by the host.
- **Original.** `game.fn.original_<export>` is the game routine that the export replaces. "Forward unchanged" means: call it with every register and stack argument the export received, bit for bit, and return its result.
- **Settings.** `Setting(table, key)` reads D2RLoader's own settings file (`d2rloader.toml`). `DevLog(category)` is true when both `[d2rloader.developer.logs] enabled` and `[d2rloader.developer.logs] <category>` are true.
- **Core log.** `Log(level, text)` writes one line to D2RLoader's own log through the seam's logging facility. `level` is one of `INFO`, `WARN` or `ERROR`.
- **Colour codes.** `C(x)` is the game's in-text colour escape, the Unicode code point `game.const.text_color_escape` written as UTF-8, followed by the single ASCII character `x`. A value of 0 writes no escape bytes. In this group, `x` is one of `0`, `4`, `5`, `9`, `=`, `M`, `O`, `T` or `U`.
- **Bounded length.** `Len4096(s)` is the length of `s` up to its first NUL, scanning at most 4096 bytes. If no NUL is found, it is 4096.
- **Formatted text.** "Format" means C `snprintf` semantics: the output is truncated to the buffer and always NUL-terminated.

## 1. Export index

| Ordinal | Name | Section |
|-|-|-|
| 1003 | `ToggleFrameAdvance` | 6.1 |
| 1004 | `AppendConsoleMessage` | 2 |
| 1005 | `BuildCVarRegistryStatePath` | 5.1 |
| 1011 | `EnqueueFormattedMessageV` | 3.1 |
| 1026 | `WriteCombatDebugMessageToConsole` | 4.1 |
| 1041 | `WriteGameDebugMessageToConsole` | 4.2 |
| 1108 | `D2RLogCallback` | 3.2 |
| 1169 | `ShowTerrorZoneLevelMessage` | 6.2 |

## 2. Console lines: `AppendConsoleMessage` (1004)

`void AppendConsoleMessage(const char* text, int32_t level)`

The game's developer console holds a list of lines, `game.field.console.lines`. Each line has a text, `game.field.console_line.text` (a game string), and an attribute, `game.field.console_line.attr`. Every line this group writes has attribute 0. The list grows like a game vector: storage comes from `game.fn.mem_alloc(size, align)` (align a power of two, at most 16) and is released with `game.fn.mem_free(ptr)`, the allocator contract in `d2rcore_seam.h`. Bit 63 of `.capacity` marks storage the list does not own: the usable capacity is the value without that bit, such storage is never released, and a grown list stores its new capacity without the bit. A new line's text is first made an empty string with `game.fn.string_init(str)`, then set with `game.fn.string_assign(str, ptr, len)`, and released with `game.fn.string_free`, which leaves an empty string. Growing moves each line: the whole line record (`game.const.console_line_size` bytes, every field) is copied, then the new text is initialised and assigned from the old one's `game.field.string.data` and `game.field.string.size` (a null data pointer reads as an empty text), and the old text is released. Any growth policy is acceptable. If growth fails, the line is dropped (step 4.4).

### 2.1 Levels

| `level` | Tag | Tag colour | Body colour |
|-|-|-|-|
| 0 | `CMD` | `C(O)` | special body (§2.2) |
| 1 | `INF` | `C(U)` | `C(0)` |
| 3 | `ERR` | `C(T)` | `C(0)` |
| 4 | `WRN` | `C(9)` | `C(0)` |
| any other value (2, negative, ≥ 5) | `DBG` | `C(M)` | `C(=)` |

### 2.2 Line format: `FormatLine(now, seg, n, level)`

`seg` is a segment of `n` bytes. `now` is a local time. The result is built in a 2048-byte buffer, so it is at most 2047 bytes. Let `G = C(5)` and `ts = "HH:MM:SS.mmm"` (`%02u:%02u:%02u.%03u` of `now`).

1. **Invalid command.** Applies when `n ≥ 17` and `seg` starts with the 17 bytes `"Invalid command: "`, whatever `level` is. Let `t = min(n − 17, 1200)`. The line is `G ts " " G "| " C(T) "ERR" " " G "| " C(0) "unknown command " C(9) "\"" seg[17 .. 17+t) "\"" C(0)`.
2. **Level 0.** Let `k = min(n, 1200)`. The line is `G ts " " G "| " C(O) "CMD" " " G "| " C(0) "Executing command: " seg[0 .. k) C(0)`.
3. **Every other level.** Let `k = min(n, 1200)`. The line is `G ts " " G "| " tagColour tag " " G "| " bodyColour seg[0 .. k) C(0)`.

### 2.3 Module state (core-owned, process-wide)

- **Echo record.** `pending` (bool, starts false), `index` (line index), `text[1201]`, `len`.
- **Assert run.** `active` (bool, starts false), `start`, `count`, `level`, `repeat` (unsigned 32-bit), `len`, `text[4097]`.

### 2.4 Behaviour

1. Return if `text` is null or empty. Let `con = game.fn.console_get()`. Return if `con` is null. Let `now` be the local time (`GetLocalTime`) and `L = Len4096(text)`.
2. **Repeated ignored assertion.** If all of these hold:
   - `assert.active` is true and `level == 4`;
   - `L ≥ 36` and `text` starts with `"An assertion was caught and ignored."`;
   - `assert.count ≠ 0`, `assert.count ≤ N`, and `assert.start == N − assert.count`, where `N` is the current line count;
   - `assert.level == 4` and `assert.len == L`;
   - the first `L` bytes of `assert.text` equal `text`,

   then let `r = assert.repeat + 1`, or `0xFFFFFFFF` if that addition wraps to 0. Call `Rewrite(con, now, text, assert.start, assert.count, r)` (§2.5). If it succeeds, set `assert.repeat = r`, clear `echo.pending` and return. Otherwise continue with step 3.
3. Let `startCount = N` and `net = 0`.
4. **Segments.** Split `text` at `'\n'`. Process each segment in order. A NUL ends processing, so a trailing `'\n'` adds no empty line. An empty segment between two `'\n'` adds a line. For a segment `seg` of length `n`:
   1. *Echo replacement.* The segment is an invalid-command segment when `n ≥ 17` and it starts with `"Invalid command: "`.
      - If it is not one, `replaced = false` and `keep = (level ≠ 0)`.
      - If it is one, set `keep = true` and `replaced = false`. Then, if `echo.pending` is true and the line count is not 0, let `t = min(n − 17, 1200)`. If also `echo.index` is the last line's index, `echo.len == t`, and `echo.text` equals `seg[17 .. 17+t)`: remove the last line (free its text, decrement the count), clear `echo.pending` and set `replaced = true`.
   2. `line = FormatLine(now, seg, n, level)`.
   3. Append `line` as a new line with attribute 0. On success, clear `echo.pending`. Then, if `keep` is false, set the echo record: `index` = the new line's index, `text` = the first `min(n, 1200)` bytes of `seg` (NUL-terminated), `len` = that length, `pending = true`. Add `replaced ? 0 : 1` to `net`.
   4. If the list cannot grow, nothing is appended, the echo record is unchanged, and `net` changes by `replaced ? −1 : 0`.
5. **Assert-run record.** Let `added` = current line count − `startCount`. If `added ≠ 0`, `level == 4`, `L ≥ 36` and `text` starts with `"An assertion was caught and ignored."`, set the assert run to `{active: true, start: startCount, count: added, level: 4, repeat: 1, len: L, text: first L bytes of text}`. Otherwise set `assert.active = false`.
6. **Keep the scroll position.** If `net ≠ 0` and `s = game.field.console.scroll_offset` is not 0, call `game.fn.console_set_scroll(clamp(s + net, 0, 2147483647))`.

### 2.5 `Rewrite(con, now, text, start, count, r)`

This rewrites the lines of the previous assertion in place and adds a repeat counter to its first line.

1. Split `text` into segments as in §2.4 step 4. Set `i = 0`.
2. For the first segment only (`i == 0`), build the suffix `S` by formatting `" " C(0) "[x" C(4) "<r as unsigned decimal>" C(0) "]"` into 32 bytes. If formatting fails (result < 1), the segment becomes empty. Otherwise let `s = min(result, 31)` and `k = min(n, 1200 − s)`, and the segment becomes `seg[0 .. k)` followed by the first `s` bytes of `S`.
3. `line = FormatLine(now, segment, length, 4)`.
4. If the line list is empty or `start + i ≥` the line count, fail (return false).
5. Assign `line` to line `start + i` and set its attribute to 0. Increment `i`.
6. After the last segment, return `i == count`.

## 3. Message sinks

### 3.1 `EnqueueFormattedMessageV` (1011)

`void EnqueueFormattedMessageV(const char* channel, int32_t severity, int32_t passthrough1, const char* format, va_list args)`

1. **Console copy.** Let `f` be `format`, or `""` if it is null. Let `sup` be the calling thread's console-suppression substring (§7.1). Unless `sup` is non-null and occurs in `f`:
   - format `f` with `args` into a zeroed 4096-byte buffer;
   - if formatting reports an error, replace the buffer with `Bad diagnostic message: format string is '<f>'` (formatted, truncated);
   - call `AppendConsoleMessage(buffer, severity == 1 ? 2 : 1)`.
2. **Load-time duplicate channel.** Let `ch` be `channel`, or `""` if it is null. If `ch` is exactly `"LOADDELETEDUPE"`:
   - build `"[D2R:LOADDELETEDUPE] "` followed by `f` formatted with `args`, in 4096 bytes in total. On a format error, use the "Bad diagnostic message" text in place of the formatted part;
   - call `Log("WARN", that text)`;
   - if `f` (the format string, not the formatted text) contains `"Detected duplicate item"`, and the process-wide one-shot latch was not already set, set the latch and call `Log("WARN", "D2R's native anti-duplicate protection removed the later-loaded copy because its persistent item ID was already present. Check both the character and shared stash; restoring either one independently can recreate this conflict.")`. The latch is set atomically and never cleared.
3. Always last: forward unchanged to `game.fn.original_EnqueueFormattedMessageV` with all five arguments. The `va_list` is passed through as received.

### 3.2 `D2RLogCallback` (1108)

`int64_t D2RLogCallback(const char* source, int32_t level, const char* file, int32_t line, const char* message)`

1. Call `NativeCapture.Record(source, level, file, line, message)` (§7.2). This step saves and restores the thread's last-error value.
2. If `level > 3`, or `DevLog(native_blizzard)` is true, call `game.fn.native_log_sink(0, source, level, file, line, message)`.
3. Return 0.

## 4. Debug message queues

Each of these exports only enqueues. The console's per-frame drain empties the queues (§7.3). Each queue is a FIFO ring of 128 fixed-size slots with an exclusive lock and a `dropped` counter. When the ring is full, enqueueing first discards the oldest entry and increments `dropped`.

### 4.1 `WriteCombatDebugMessageToConsole` (1026)

`uint64_t WriteCombatDebugMessageToConsole(void* context, const char* text)`. `context` is ignored.

- If `text` is null or empty, return 0.
- Otherwise enqueue into the **combat queue** (slots of 1024 bytes): copy up to 1023 bytes of `text`, replacing each `'\n'` and `'\r'` with a space, and NUL-terminate. Return 1.

### 4.2 `WriteGameDebugMessageToConsole` (1041)

`void WriteGameDebugMessageToConsole(void* context, const char* text, uint64_t size)`. `context` is ignored.

- If `text` is null, `size == 0` or `text` is empty, return.
- Otherwise enqueue into the **game-debug queue** (slots of 257 bytes): copy bytes of `text` until its NUL, at most `min(size, 256)` bytes, then NUL-terminate. Newlines are kept.

## 5. Paths

### 5.1 `BuildCVarRegistryStatePath` (1005)

`bool BuildCVarRegistryStatePath(GameString* out)`. Only the low 8 bits of the return value are defined.

1. If `out` is null, return false.
2. Let `dir` be the core's configuration directory, `<root>\d2rloader\config` (a wide path from the seam's path service, §7.4). If `dir` is empty, return false and leave `out` unchanged.
3. `path = dir + L"\" + L"console_cvars.cfg"`. The separator is always appended.
4. Convert `path` to UTF-8, rejecting invalid UTF-16. If the result is empty or conversion fails, return false and leave `out` unchanged.
5. `game.fn.string_assign(out, utf8, length)`. Return true.

## 6. Debug toggles

### 6.1 `ToggleFrameAdvance` (1003)

`bool ToggleFrameAdvance(void)`

1. If `core.debug_disabled_by_mod` (§7.5) is set, or `*game.var.debug_disabled` is non-zero, return false and change nothing.
2. Let `old = *game.var.frame_advance_enabled`. Set `*game.var.frame_advance_pending_steps = 0`. Set `*game.var.frame_advance_enabled = (old == 0) ? 1 : 0`. Return `old == 0`.

### 6.2 `ShowTerrorZoneLevelMessage` (1169)

`void ShowTerrorZoneLevelMessage(...)`. It takes the game routine's arguments.

- If `core.reload_restart_active` (§7.5) is set, return without calling the game.
- Otherwise forward unchanged to `game.fn.original_ShowTerrorZoneLevelMessage`.

## 7. Shared state and interfaces with other groups

### 7.1 Console-suppression substring (thread-local)

Each thread has a `const char*`, null by default. Core code in other groups sets it around a game call whose console noise should be hidden, then restores the previous value. The seam provides it as a thread-local slot that every group can reach. This group only reads it.

### 7.2 Native-message capture (`NativeCapture`)

This is a process-wide ring of 32 slots of 2304 bytes. It has a `count`, a `start` index, an `omitted` counter and an `armed` flag, all behind one exclusive lock.

- `Arm()` sets `count = start = omitted = 0` and `armed = true`. Another group calls it around an archive operation.
- `Record(source, level, file, line, message)` does nothing unless `armed`, `message` is non-null and `message` is non-empty. If the ring holds 32 entries, it drops the oldest (`start = (start + 1) mod 32`, `count = 31`, `omitted += 1`). It then formats into slot `(start + count) mod 32`:
  `"  Native archive message [<src> level=<level> <base>:<line>]: <message>"`
  - `<src>` is `source`, or `"Storm"` if that is null, limited to 48 characters (`%.48s`);
  - `<base>` is `file` after its last `'/'` or `'\'`, or `"?"` if `file` is null, limited to 96 characters (`%.96s`).

  If the text does not fit, the slot ends with `" [truncated]"` (the last 12 characters before the final NUL). Every `'\n'` and `'\r'` becomes a space. Then `count += 1`.
- `Drain(...)` clears `armed`, copies out the captured entries in order with `omitted`, and resets the ring. The owning group writes them to the core log. Only its contract is stated here.

### 7.3 Debug-queue consumer

The console frame routine (internal slot of group 15) drains both queues once per frame. For each queue it calls `TakeDropped()`, which returns and zeroes `dropped`, then `PopOldest(buffer)`, which copies the oldest slot and frees it. These two operations, the slot sizes and the drop-oldest rule are the full interface. How drained text is pretty-printed belongs to group 15. Other core code may also enqueue into the combat queue.

### 7.4 Core configuration directory

`<root>` is the D2RLoader root directory that the seam's path service holds. The configuration directory is `<root>\d2rloader\config`.

### 7.5 Core flags read by this group

- `core.debug_disabled_by_mod` is true while the active mod contains the file `data/global/.DISABLE_DEBUG`. The mod-integration code sets it.
- `core.reload_restart_active` is true from the moment a mod-reload restart re-enters the game until its load screen closes. The reload code (group 11 and NONAME) sets and clears it.

## 8. D2RLoader's own data

- **Settings** (`d2rloader.toml`, table `[d2rloader.developer.logs]`): `enabled`, `native_blizzard`.
- **Files:** `<root>\d2rloader\config\console_cvars.cfg` (path only. This group neither reads nor writes the file).
- **Fixed texts:** every quoted string in §§2–3 and §7.2, byte for byte.

## 9. Game-side bindings

| Kind | Names |
|-|-|
| `game.fn` | `original_EnqueueFormattedMessageV`, `original_ShowTerrorZoneLevelMessage`, `native_log_sink`, `console_get`, `console_set_scroll`, `string_init`, `string_assign`, `string_free`, `mem_alloc`, `mem_free` |
| `game.var` | `debug_disabled`, `frame_advance_enabled`, `frame_advance_pending_steps` |
| `game.field` | `console.lines` (with the vector accessors `.data`, `.count`, `.capacity`), `console.scroll_offset`, `console_line.text`, `console_line.attr`, `string.data`, `string.size` |
| `game.const` | `text_color_escape` |

## 10. Synthetic test vectors (fakegame)

In the expected outputs, `C(x)` is written as `{x}` and the fakegame clock reads 01:02:03.004.

| # | Export | Setup | Call | Expected |
|-|-|-|-|-|
| V1 | 1004 | console null | `("hi", 1)` | no effect |
| V2 | 1004 | empty console | `("hi", 1)` | 1 line: `{5}01:02:03.004 {5}\| {U}INF {5}\| {0}hi{0}` |
| V3 | 1004 | empty console | `("a\nb\n", 3)` | 2 lines, bodies `a`, `b`, tag `ERR` |
| V4 | 1004 | empty console | `("a\n\nb", 9)` | 3 lines (middle body empty), tag `DBG`, body colour `{=}` |
| V5 | 1004 | empty console | `("go", 0)` | 1 line, tag `CMD`, body `{0}Executing command: go{0}`; echo pending, index 0 |
| V6 | 1004 | after V5 | `("Invalid command: go", 1)` | still 1 line: `… {T}ERR {5}\| {0}unknown command {9}"go"{0}` |
| V7 | 1004 | after V5, then `("x", 1)` | `("Invalid command: go", 1)` | 3 lines; the echo is kept (appending `x` cleared the pending echo) |
| V8 | 1004 | empty console | `("An assertion was caught and ignored.\nat f", 4)` | 2 `WRN` lines; assert run start 0, count 2, repeat 1 |
| V9 | 1004 | after V8 | same call again | still 2 lines; line 0 body `An assertion was caught and ignored. {0}[x{4}2{0}]`; line 1 rewritten |
| V10 | 1004 | after V8, then `("z", 1)` | the V8 call | 5 lines (no collapse; appending `z` ended the assert run) |
| V11 | 1004 | scroll offset 5 | `("a\nb", 1)` | `console_set_scroll(7)` |
| V12 | 1004 | scroll offset 0 | `("a", 1)` | `console_set_scroll` not called |
| V13 | 1004 | body of 2000 `'q'` | `(…, 1)` | body holds 1200 `'q'` |
| V14 | 1011 | no suppression; original stub | `("C", 1, 0, "n=%d", 7)` | console gets `"n=7"` at level 2; original gets the same 5 arguments |
| V15 | 1011 | suppression `"skip"` | `("C", 0, 0, "skip me", …)` | console unchanged; original called |
| V16 | 1011 | | `("LOADDELETEDUPE", 0, 0, "Detected duplicate item %u", 5)` twice | `Log("WARN", "[D2R:LOADDELETEDUPE] Detected duplicate item 5")` twice; advisory logged once |
| V17 | 1108 | settings off; sink stub | `("S", 2, "a/b\\c.cpp", 9, "m")` | returns 0; sink not called |
| V18 | 1108 | settings off | `("S", 4, …)` | sink gets `(0, "S", 4, file, 9, "m")` |
| V19 | 1108 | capture armed | `(null, 1, "x/y.c", 3, "hello")` | slot 0 = `  Native archive message [Storm level=1 y.c:3]: hello` |
| V20 | 1108 | capture armed, 32 recorded | one more | count 32, omitted 1, oldest dropped |
| V21 | 1026 | | `(ctx, "a\nb")` | returns 1; queued `"a b"` |
| V22 | 1026 | 128 queued | one more | 128 queued; dropped 1 |
| V23 | 1041 | | `(ctx, "abcdef", 3)` | queued `"abc"` |
| V24 | 1041 | | `(ctx, "x", 0)` | nothing queued |
| V25 | 1005 | config dir `C:\R\d2rloader\config` | `(out)` | true; `out = "C:\R\d2rloader\config\console_cvars.cfg"` |
| V26 | 1005 | config dir empty | `(out)` | false; `out` unchanged |
| V27 | 1003 | flags clear; enabled 0; steps 3 | call | true; enabled 1; steps 0 |
| V28 | 1003 | `debug_disabled` 1 | call | false; nothing changed |
| V29 | 1169 | reload restart active | call | original not called |
| V30 | 1169 | not active; original stub | call with registers R | stub sees R unchanged |
