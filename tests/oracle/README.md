# tests/oracle: replay harness

`ol_oracle_replay` feeds the calls of a recorded trace of the original core ([format](../../docs/oracle-trace-format.md))
into the open compat core (`ol_compat_core`), one call at a time, and writes what happened to
`results.jsonl`. [`tools/oracle/gap_report.py`](../../tools/oracle/README.md) turns that file into a
per-phase gap report. Linux only.

```sh
ol_oracle_replay --trace RUN_DIR_OR_TRACE_JSONL [--out DIR] [--batch N] [--timeout SECONDS]
                 [--sigtable FILE | --no-sigtable] [--bindings FILE] [--tables DIR]
ol_oracle_replay --from-env ORACLE_TRACE   # exits 77 (skip) when the variable is unset or the path is missing
```

A run directory that holds no `trace.jsonl` (an empty or not yet recorded directory) also exits 77.

`--bindings FILE` (else `$ORACLE_BINDINGS`) names a private bindings table in the `olp-bindings/1` layout. Only its
`game.const.*` and `game.field.*` values are read: each `[[binding]]` table's `name`, `kind` and `value` keys, nothing
else. Function and variable entries, addresses, evidence references and stubs are skipped unread; a value that spans
lines (a multiline string, an array or an inline table) is skipped as a whole, so text inside it is never read as a key. A value
that does not close, a table header it cannot read and a line that is no `key = value` stop the run with the line number.
A path with an `evidence` component is refused as given and after normalisation (`evidence/../x` too), and so is one that
resolves to such a path through a symlink (the file that is opened is the resolved one). A name the fake game already binds keeps the fake's value, because the fake lays out
its own structs, except `game.field.bit_reader.overflow`, which is a synthetic-only default that a bindings table overrides with the game's offset (binding `BitStream.buffer` or `bit_reader.overflow` also tags `game.fn.bit_reader_read` as fake data so calls with null or backed buffers report `fake_agrees`/`fake_differs`). The file is the caller's and never part of the repository; without the flag the replay behaves as
before. The run summary says how many constants and fields were bound.

`--tables DIR` names a private table dump: `manifest.jsonl` with one `{"k":"table","phase":"final",
"name":"ItemStatCost"|"CharStats","ds":N,"row_size":..,"count":..,"file":..}` line per table and data context, and the
row files. The replay then serves `game.fn.ItemStatCostRow`, `ItemStatCostRowCount` and, when the dump has CharStats,
`CharStatsRow` from those rows; a data context the dump lacks is `needs_game`. The rows must come from the same game
data as the trace. Without the flag they stay unbound.

`--out` defaults to `<run dir>/replay`, so results of a real recording stay next to it, outside the
repository. Compressed traces are refused: run `zstd -d` first (the repository has no zstd dependency).
Exit codes: `0` run complete (differences do not fail it), `2` usage or trace error, `3` internal error, `77` skip.

## Results

One line per replayed call, in `seq` order, then one line per export the trace never called:

```json
{"seq":7,"ord":1229,"phase":"title","tid":200,"status":"differ","detail":"ret32: want 0x1ff got 0xffff"}
{"kind":"never_called","ord":1005}
```

A `needs_game` line also carries `"secondary":"<status>"` when the call ran on past its unbound lookups: the status it would have had
(`match`, `differ`, `crash`, `forwarded`, ...). The verdict stays `needs_game`; `secondary` and `(then ...)` in the detail keep
what came after the miss.

| status | meaning |
| --- | --- |
| `match` | return value and every compared `out` buffer agree |
| `differ` | `detail` lists each difference |
| `crash` | the core died in this call: signal, sanitizer exit or timeout |
| `unimplemented` | the open core has no export at this ordinal |
| `unreplayable` | a pointer or by-reference struct arg could not be backed, the trace recorded fewer arg slots than the prototype takes, the ordinal forwards to KERNEL32, the recording has no `ret` or a malformed one, or the ordinal reads registers the trace does not record |
| `no_comparison` | the call returned normally with a `void` return and no compared `out` buffers (`void(void)` stubs and other calls with nothing to compare); left out of match % |
| `needs_game` | the call looked up a `game.*` or `core.*` binding the harness does not provide; `detail` lists them, deduplicated |
| `needs_game_registration` | a `match` or `fake_agrees` of a call whose group looked up an unbound `game.field.*` or `game.const.*` while registering, so the core cached a 0 that may be what agreed; `detail` lists the names, then `(then <status>)` |
| `forwarded` | the core passed the call to a passthrough game slot with exactly the args it got, and returned what the slot returned; `detail` names the slot |
| `forward_args_differ` | the core reached a passthrough slot with other args than it got, or reached it more than once; `detail` lists the args |
| `fake_agrees` | would be `match`, but the call used a binding the fake game tags as synthetic data, so the agreement is the fake data's; `detail` reads `fake data: <bindings>` |
| `fake_differs` | would be `differ`, and the call used tagged synthetic data; `detail` names the bindings, then the differences |

`forwarded` and `forward_args_differ` are not a verdict on the return value: the slot's stand-in hands back
the recorded return, so comparing it would only measure the stand-in. Keep both out of match %. A
forwarded call whose core returns something else than the slot is `differ`, and so is a call in which the core
called `game.fn.fatal_error` while the recorded call returned (the game would have ended there). `fake_agrees` and
`fake_differs` are kept out of match % for the same reason. `needs_game` wins over `match`, `differ` and `crash`: a call that touched an unbound binding says nothing
about the open core, whatever it returned. Its detail reads `needs_game: game.slot.a, game.fn.b`, followed
by `(then ...)` with what the call did after the miss.

`phase` comes from the latest mark at or before the call (trace and `marks.jsonl` merged through the
`clock` record); calls before the first mark are `boot`. Any non-empty phase name is accepted; the eight
known phases sort first in their fixed order, other names after them by first appearance. A nested call (`depth` > 0) is replayed on its
own after its parent and its detail starts with `reentrant depth D in seq P`. Calls run in global `seq`
order whatever their thread; the shim writes lines grouped by thread, and the reader sorts them by `seq`.
A call the recording closes with a `{"k":"cb","note":"unwind: ..."}` record (an exception left the
original core) is `differ` when the replay returns normally, and `crash` with the unwind note appended
when the replay dies too. An unwind record for an unknown `seq` whose note names a game-breakpoint pseudo-ordinal
(`>= 60000`, which emits no `call` record) is counted in `skipped_records`; any other unknown-`seq` unwind fails trace loading. Ordinals that only appear in `drop` lines count as called; exports the
header marks `exec:false` are never listed as never called.

## How a call is replayed

- **Export lookup**: `ol_cr_register_all()` fills an `ol_cr_export_table_t`, then
  `ol_cr_export_table_find_by_ordinal()`; the same table the composition test checks.
- **Fake game**: `fake_game.cpp` binds, before the core registers:
  - an allocator (`game.fn.mem_alloc`/`mem_free` and the game's allocator object behind `game.fn.default_allocator`, tracking all allocated blocks and ignoring frees of non-owned recorded pointers), the debug and frame-advance flags, a command line and a bit reader;
  - for the wide stats, the layout stays blocked until `--bindings` supplies the fields. `--bindings` supplies the `game.const.*` and `game.field.*` values only (`Unit.effects` and the crushing-blow and timed-stat constants included), so replay never reaches the effect list. Without `--bindings` those constants are unbound and 1311 and 1312 fail closed (covered by the widestats unit tests);
  - *fake data*, synthetic and deterministic, each binding tagged in `fake_game.cpp`: an 11-slot builtin font
    table (an inline array of slots, bound with its own stride) with FreeType-like faces and `ft_set_pixel_sizes` (metrics are a fixed fraction of the pixel size),
    a text system with no font map, `get_language` (always 0: no export returns the recorded language),
    a `missing_text` string, the original string-table loader with a 16-entry synthetic table per set
    (`string_set_main`/`alt`, as a chained hash set the way the core reads it), 256 level records (40 levels per act, 5 acts), a
    client session that is in no game, `core.fn.devlog` (off), empty debug queues and no key down for the
    console frame, a `query_1135` that always succeeds, a `stat_desc_order_resize` that sizes the description-order vector in host storage, and fake host defaults for ordinals `2` (`core.session.has_active_mod`), `217` (`core.plugin_host_value` at its documented default), and `1043` (`core.settings.save_format_extended`, with `needs_game` still winning when an unbound original is called). A tagged function reports itself when called and
    a tagged variable when the core looks it up, which turns the call's verdict into `fake_agrees` or
    `fake_differs`. A tagged variable the core cached at registration would not be seen; every one tagged
    today is looked up at call time;
  - untagged sinks: a no-op `game.fn.native_log_sink`, `core.fn.log`, `core.fn.log_init_stage`, `release_1135`, and a `game.fn.fatal_error` that
    keeps the message and returns;
  - *passthrough slots* the core only forwards to (the CASC, archive, layout, suppress-gate, shared-stash/render, string-file, encounter, startup-stage, `NativeGameCreate`, and ImGui overlay slots listed in `kPassSlots` in `fake_game.cpp`). Each stand-in records the args it got (integers, plus the float of `suppressed_118`, which is `(void*, float, int32)`; a slot with a float needs a prototype to be judged) and returns the running call's recorded return: a
    known handle through the handle map, a pointer into the call's dumps translated, and any other
    pointer as a fresh *opaque handle* in an inaccessible range, entered in the handle map when the call
    is `forwarded`. A later call that dereferences one is `unreplayable`, not `crash`.
- **Binding misses**: the harness links with `-Wl,--wrap` around `ol_cr_bindings_get_fn`,
  `ol_cr_bindings_get_var` and `ol_cr_bindings_get` (`binding_hook.cpp`). A lookup of an unbound
  `game.fn.*`, `game.slot.*`, `core.fn.*`, or an allowlisted required loader-host callback
  (`core.reload.on_game_created`, `core.reload.on_regions_releasing`, `core.reload.room_flags`,
  `core.reload.suppress_room_population`, `core.herald.forget_game`, `core.debug.mod_disabled_debug`)
  gets a per-name trap function that records the name and returns 0 (optional null-checked `core.*`
  callbacks stay null); an unbound `game.var.*`, or a loader-host variable the core declares (`binding_hook.cpp` lists them: `core.var.*`
  for the two console flags, `core.flag.*`, `core.config.*`, `core.tls.*`, `core.table.N.entries`, `core.plugin_*`, `core.combat`
  and a few more), gets a per-name slot in a guard region that is readable
  while the core registers and made inaccessible before calls run, so a fault in it is mapped back to the
  name. Groups that cache bindings at registration are therefore still caught at call time. An unbound
  `game.field.*` or `game.const.*` (or one bound as another kind) is recorded when the core looks it up during a
  call, because the 0 it reads back would otherwise pass for a real offset. The core also caches such values while
  it registers its exports, where no call is running: `main.cpp` registers the groups one by one and collects
  the field and constant misses of each. An exact per-ordinal dependency is not known, so every call of an ordinal
  the group registered carries the names as `registration_miss` in `results.jsonl`, and the gap report shows them.
  The verdict stands: a `differ`, `crash`, `forwarded` or `needs_game` is real evidence either way. Only a
  `match` or `fake_agrees`, which the cached 0 may have produced, becomes `needs_game_registration` and drops out
  of the match percentages. Misses are recorded against the running
  call's `seq`.
- **Prototypes**: from the shim's signature table (libclang over the compat sources; schema in the shim
  README): `--sigtable FILE`, else `$ORACLE_SIGTABLE`, else `<run dir>/../../d2rcore-sigtable.json` when it
  exists. The table is private and never committed. Without one (CI, or `--no-sigtable`) the small
  built-in table in `protos.cpp` is used. Kinds map to classes: `int` by size, `float`, and `ptr`, `fixed`,
  `cstr`, `wstr`, `fnptr` as pointers; `byref` makes the call `unreplayable`; `sret` adds the hidden
  buffer as arg 0 and compares the returned pointer. An `in` dump with `n` 0 (the shim could not read the
  pointer) counts as no dump. Win64 positions are moved to host-ABI class order: integer args in order,
  float args taken from `x[]` (or the stack slot past arg 3). Up to 20 argument slots (4 register + 16 stack) are supported; a prototype taking more args than the trace recorded makes the call `unreplayable`. Without an entry, all recorded slots go in as
  integers and the full `rax` is compared.
- **Pointers**: an arg with an `in` dump points at a local copy of those bytes; a value a previous call
  returned is remapped through the handle map; a value inside this call's own dumped memory (`in`, `hidden`
  and depth-1 secondary dumps in `sub`) is translated, with overlapping or adjacent dumps coalesced into a
  single contiguous shadow region; an arg with only an `out` dump gets a zeroed buffer. Depth-1 embedded
  8-byte pointers inside `in` and `hidden` dumps whose targets lie in this call's shadow memory or handle map
  are relocated to their local addresses (and `out` comparisons apply the same relocation to the expected
  bytes so unchanged pointers do not falsely differ). Memory dumped for another call is never
  used: the shadow is cleared before each call, so a pointer into an earlier call's dump is
  `unreplayable` with detail `ptr argK (no dump, not a known handle)`. A prototyped pointer that matches none of these makes
  the call `unreplayable` without running it. Without a prototype the raw value is passed, and a fault near it is a `crash`
  unless the argument is a documented pointer (below).
- **Known embedded pointers, deep reads and pointer arithmetic**: for ordinals with known public-spec struct
  layouts (`kEmbeddedPtrs`, `kDeepReads` and `pointer_arithmetic_gap` in `replay.cpp`), offsets come from
  the bound `game.field.*` / `game.const.*` table (`main.cpp`), never hardcoded game offsets. A short dump
  that stops before a field the call reads, an unbacked embedded pointer used in pointer arithmetic or
  unconditionally dereferenced (such as `4` `CommandRegistration` string pointers, `1044` `*item`, `1176`/`1177` `tc.entries`, `1207`/`1209`/`1229`/`1237`/`1238`
  `BitStream.buffer` when bound via `--bindings`, `1227`/`1228`/`1231`/`1104`/`1105`
  `cursor..end`, `192`/`1031` packet spans, or `1038` cube field lists), or a fault near a known unbacked
  embedded pointer (including AddressSanitizer ShadowGap fault addresses matched via
  `__asan_get_shadow_mapping`) is `unreplayable`. For the widestats group, pointers inside `sub` dumps are
  relocated too so a recorded chain is followed at any depth, and for non-widestats ordinals with declared
  depth-2 `kEmbeddedPtrs` fields (such as `1044`, `1174`, `1355`), those declared fields inside `sub` dumps
  are relocated while leaving scalar words in `sub` untouched. In an `out` buffer a pointer the recording
  replaced matches a block the core allocated (its contents are not compared, and a `match` that relied on
  this says so). Scalar and undescribed words inside dumps are never mutated, and dereferencing an
  undescribed word remains a `crash`.
- **Comparison**: return by class (`b` low 8 bits, `B` clean 32-bit `0`/`1` on replay compared against recorded AL,
  `i` low 32, `q` all 64, `p` through the handle map,
  `f`/`d` from `x0`, `v` none), then each `out` buffer byte for byte. Recording `out` bytes back into shadow
  memory is deferred until after every `out` buffer has been compared, so overlapping `out` buffers cannot
  clobber each other.
  The handle map applies only to a `p` return whose two values are both plausible pointers; any other value
  must be equal. When `fake_mem_free` frees an owned block, entries in the handle map pointing into that freed
  span are evicted so pointer reuse binds cleanly and stale freed pointers cannot be resolved. When a call returns a freshly allocated block from the current call for an unbacked recorded address already in the handle map (allocator address reuse in the recording), the handle map rebinds that address to the new block. Without a prototype the full `rax` must be equal: unequal values are `differ`, never matched
  as corresponding pointers.
- **Return rules**: a small per-ordinal table in `replay.cpp` from the released specs, applied after the
  signature picks the class: 132, 1041, 1092, 1173, 1361 and 1369 return nothing (class `v`, the register is not compared),
  1200 returns a `bool` (class `b`, AL only), and 1080 and 1081 use class `B` (`docs/specs/d2rcore-compat/items.md` §4.5:
  the open core must return a clean 32-bit `0` or `1` in `eax` because the game tests all of `eax`, while the recorded
  original core left dirty upper 24 bits so only recorded AL is compared; nonzero upper bits on the replay side fail with
  `differ`).
- **Unreplayable ordinals**: the same table marks these `unreplayable` without running them: 112 and 114 are intentional
  title-screen no-ops (`noname.md` §8.2) whose original implementations populate title-screen text; the rest take an input in a register or caller stack frame the trace does not capture (`docs/specs/d2rcore-compat/noname.md` §13):
  1047, 1051 and 1052 take their 4th input in RSI, RBP and RDI where the trace records R9; 1106 takes the item pointer in RDI; 1344 reads the TXT
  reader from RSI (when the trace captures `"hidden":{"rsi":...}` and a dump covering `reader->base`, 1344
  replays by mapping `rsi` to arg 1 and coalescing `reader->base` and `cursor` into one contiguous shadow
  buffer; otherwise it stays `unreplayable`); 1210 reads the caller's stack frame; 1208 takes the bit writer from the caller's stack and nobody uses its return value; 1064, 1065, 1072 and 1073 take register-forwarded
  inputs the spec does not name. 2042 (PrepareGame) and 2040 (InitializeGame) are unreplayable only when the recording says they succeeded: the success
  path takes the game's mapped image and needs the host's static TLS block (2042), or a core PrepareGame prepared (2040), and
  neither exists here. A recorded failure (2042 rejecting a null image, 2040 before PrepareGame) is replayed. A null image ends 2042 before it
  reads anything else, so its other pointer arguments (the path) need no dump. Once a recorded 2042 success has been skipped, every later
  2040 that agrees with its recording is `needs_game_registration` (`the recording had a PrepareGame success the replay cannot reproduce`):
  the unprepared replay fails early, which says nothing about the path the recording took. A disagreement stays a `differ`. Both return a bool
  in AL with noise above it, so only AL is compared. 1342 is a register-adapter stub too, but its section gives
  it ordinary arguments, so it is replayed.
- **Byte buffers typed as strings**: the signature table calls a `const uint8_t *` packet a string, and the shim dumps a
  string up to its first NUL. The widestats packet decoders (1333, 1336, 1337; `docs/specs/d2rcore-compat/widestats.md`
  section 10) are judged by what they read: a call is `unreplayable` only when the length byte or the payload the packet
  declares lies beyond the dump (the detail says which). A wrong opcode is rejected from byte 0, so such a call is replayed with
  the captured bytes and can be a `differ`, even when the length-offset constant is missing (a right opcode then needs it, and the
  call is `unreplayable` naming it; a missing opcode constant leaves nothing to decide on). 1333 reads its length byte before it checks the opcode.
  1337 takes its opcode and length offset from `game.const.MonsterSpawnPacketId` and `MonsterSpawnLengthOffset` (and the length range from
  `MonsterSpawnMinLength` and `MonsterSpawnMaxLength`) in the bindings table.
  A buffer the released network spec pairs with a size argument (`sized_buffer` in `replay.cpp`: 1012's packet and 1134's packet,
  sections 3.2 and 3.23) is judged by that size, in the width of its class: a size of 0 reads nothing (1134 is then a no-op), so
  the call replays with a one-byte NUL dump or none at all; a dump that covers the size replays, NUL or not; a size past the dump
  is `unreplayable` (`its size argument ... reads N`). Any other such argument has no length the harness knows, and a call
  whose dump ends in NUL is `unreplayable` (`stops at the first NUL`): the core may read the bytes after it, which were never recorded.
- **Documented pointers typed as integers**: an argument the released spec documents as a pointer, though the capture types
  it as a 64-bit integer, is passed as it is, and a fault near it (including an AddressSanitizer shadow address mapped
  from that pointer) is `unreplayable` (game memory the trace did not dump).
  The table is `ptr_args` in `replay.cpp` (ordinals 102 arg 0, 103 arg 1, and 168 arg 0). Every other
  fault is a `crash`, whatever the value looked like: an integer that resembles a pointer, or an undescribed pointer-shaped word inside a dump,
  that the core dereferences is a bug in the core, not missing game memory.
- **Known signatures**: the same table fixes the signature of 118, `(void*, float, int32_t)` returning nothing, because
  its passthrough slot takes a float. The call is packed with that signature whatever the trace's table says, and
  a table that disagrees makes the call `unreplayable` with a `prototype mismatch` detail.
- **Malformed `ret` records**: a `ret` whose `rax` or `x0` is missing or not a hex string makes that call
  `unreplayable` without running it; it is never read as 0. Calls that cannot or must not run (forwarders,
  missing exports, unreplayable ordinals, malformed `ret`) are judged by `Engine::preflight`. The forked worker
  asks it before it calls the export and skips the call when it answers, and the checkpoint asks it again for a call
  whose worker failed, so no crash or binding miss can change their verdict.

## Stat-list graphs

A trace may hold `graph` records (`graphcfg` version 1) for 1246, 1249 and 1254: the stat lists, arrays and units
around the call at entry and at return. Such a call is replayed on the entry graph rebuilt in host memory, with
pointers remapped by identity; other calls take the flat-dump path above. Keys of `graphcfg` the harness does not
know are ignored. A list record with `"sz"` is a non-extended list: it is rebuilt at that size, and a field the
bindings place past it (modifiers, owner, full array, callbacks, the core's own bookkeeping) does not exist for it.
A trace may name its table dump in up to two `tables` records; the `mark` one is preferred, else `join`, and
`--tables` defaults to that dump when it is a directory under the run directory with a manifest.

```sh
ol_oracle_replay --trace RUN_DIR --bindings FILE --tables RUN_DIR/tabledump [--sigtable FILE] [--out DIR]
```

It passes when the return value agrees, the same lists are reached from the roots, every one has equal flags and
byte-equal base and full arrays, and the `statChangeCallback` sequence agrees. Callback calls are known only when the
recorder watched the callback's image offset (`gbp` records); they carry context, owner, source and key, not the old
and new values. Link fields are not compared beyond what the reached set shows.

Two outcomes are `no_comparison` and counted on the `graphs` summary line:

- `no-op`: the recording changed nothing the replay compares, so agreeing is not evidence;
- `callbacks_unrecorded`: everything else agrees, but a list's callback was not watched.

A truncated graph, a call without a return graph, a call the recorder gave a `graphskip` record (rate limit; the
summary counts them by reason), or bindings without the stat-list and unit fields are
`unreplayable`. So is a fault through a pointer the graph does not hold. `TimeOfDay` is answered from the call's own
`gbp` record; another call's record of the same act makes the verdict `fake_agrees` or `fake_differs`, and no record
is `needs_game`. In a graph replay the block-decrease check refuses only when the recording refused (unchanged graph,
false return), and the event hub is a stand-in whose stat-gain queue changes no list. The pushed records are counted
(`stat_gains` on the result line, summed in the summary) but not compared: the harness reads no recorded push calls.

## Crash isolation

The core keeps state between calls, so calls cannot each run in a fresh process. Instead a *checkpoint*
process holds the state before a batch (`--batch`, default 4096 calls) and forks a worker that runs the
batch. When the worker dies, the checkpoint records `crash` for the call that was running and forks a
new worker that runs the batch again from the start, skipping the calls that crashed and writing no
duplicate lines. At the end of a batch the worker becomes the next checkpoint and retires the old one,
so at most one checkpoint and one worker hold state between hand-offs. Each call runs under `alarm(--timeout)`. Sanitizer
reports and core messages go to `replay.stderr.log` beside the results; each call is preceded there by a
`== seq N ord O` line, so a message can be tied to the call that printed it. Core dumps are switched off
for the whole process tree: dumping a sanitizer-sized worker took seconds per crash and dominated the run time.

**Isolated ordinals (unbound variables and faults).** A read or write through an unbound variable's guard slot faults, and the core then
carries on against the slot's zeros: the call is `needs_game`, and the zeros may have sent it down a path the game would not have
taken, changing state a later call reads. That must not reach later calls, so the retry never happens in the worker chain. The first
call of an ordinal that faults on a guard slot kills the worker without a verdict (the checkpoint notes the ordinal and starts the batch
again), and the first call of an ordinal that dies from any other signal, exit or timeout emits its verdict and marks that ordinal isolated
too so later faults of the same ordinal never restart the batch. From then on every call of an isolated ordinal runs in a throwaway child
process. The child retries past a guard and writes the result, and the chain never sees what it changed. Only that child may retry: the
permission lives in the child's own memory, not in shared memory, so no later call in the worker (a different ordinal that faults for the
first time included) ever retries in place. A child that finishes cleanly without hitting a guard is applied in the worker as well, with no
retry, so an ordinal that only sometimes faults or needs the game keeps the effects the recording had; if that live rerun faults after all,
the worker dies and the call is not applied. A child that dies is reported as `crash` or `unreplayable` (or `needs_game` with `then ...`),
its effects are dropped, and the worker moves straight to the next call; calls that ended inside a throwaway probe without changing worker
state are skipped on any later restart of the same batch. A call that merely meets an unbound function or constant in place (a trap that
returns 0) does not fault, runs in the worker as before, and is not isolated.

## Tests

| test | what |
| --- | --- |
| `oracle_replay_unit` | stat-list graph verdicts on hand-built graphs, JSON reader, ABI packing for float args, shadow memory, signature tables, binding-miss hook (functions, variables, fields, constants), passthrough scoring, fake-data tagging, `fatal_error`, return rules, exact-unless-pointer returns, unreplayable ordinals, malformed `ret` records, registration-time misses, runner verdicts for registration misses and malformed records |
| `oracle_replay_synthetic` | replays `fixtures/synthetic` with `--batch 4` and the built-in prototypes |
| `oracle_replay_synthetic_expect` | checks those results against `fixtures/synthetic/expected.jsonl` |
| `oracle_replay_synthetic_sigtable` | the same replay with `fixtures/sigtable.json` |
| `oracle_replay_synthetic_sigtable_expect` | checks it against `fixtures/synthetic/expected-sigtable.jsonl` |
| `oracle_gap_report_synthetic` | runs `tools/oracle/gap_report.py` over those results |
| `oracle_replay_empty_dir_skips` | a run directory without `trace.jsonl` exits 77 |
| `oracle_docs_no_real_trace_figures` | the oracle READMEs quote no figures that only a real trace could give |
| `oracle_gap_report_unit` | the `tools/oracle/tests` unit tests |
| `oracle_replay_real` | replays `$ORACLE_TRACE`; skipped when unset |

The synthetic trace is written by hand from the open core's own behaviour with invented pointers and
values. It covers each status but `forward_args_differ` (the open core forwards correctly, so `oracle_replay_unit`
drives that one with test exports), a nested call, two threads with lines grouped by thread, marks from both files,
a `drop` line, a data export, two unwound calls, a `needs_game` call, two `forwarded` calls sharing one handle, `fake_agrees` and `fake_differs` calls, a `fatal_error` call, a pointer into an earlier call's
dump and a phase outside the known eight. `fixtures/sigtable.json` is a hand-written signature
table for six of its ordinals. Never commit a recorded trace or results made from one.
