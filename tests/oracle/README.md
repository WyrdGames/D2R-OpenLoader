# tests/oracle: replay harness

`ol_oracle_replay` feeds the calls of a recorded trace of the original core ([format](../../docs/oracle-trace-format.md))
into the open compat core (`ol_compat_core`), one call at a time, and writes what happened to
`results.jsonl`. [`tools/oracle/gap_report.py`](../../tools/oracle/README.md) turns that file into a
per-phase gap report. Linux only.

```sh
ol_oracle_replay --trace RUN_DIR_OR_TRACE_JSONL [--out DIR] [--batch N] [--timeout SECONDS]
                 [--sigtable FILE | --no-sigtable]
ol_oracle_replay --from-env ORACLE_TRACE   # exits 77 (skip) when the variable is unset or the path is missing
```

`--out` defaults to `<run dir>/replay`, so results of a real recording stay next to it, outside the
repository. Compressed traces are refused: run `zstd -d` first (the repository has no zstd dependency).
Exit codes: `0` run complete (differences do not fail it), `2` usage or trace error, `3` internal error.

## Results

One line per replayed call, in `seq` order, then one line per export the trace never called:

```json
{"seq":7,"ord":1229,"phase":"title","tid":200,"status":"differ","detail":"ret32: want 0x1ff got 0xffff"}
{"kind":"never_called","ord":1005}
```

| status | meaning |
| --- | --- |
| `match` | return value and every compared `out` buffer agree |
| `differ` | `detail` lists each difference |
| `crash` | the core died in this call: signal, sanitizer exit or timeout |
| `unimplemented` | the open core has no export at this ordinal |
| `unreplayable` | a pointer or by-reference struct arg could not be backed, the ordinal forwards to KERNEL32, or the recording has no `ret` |
| `needs_game` | the call looked up a `game.*` or `core.*` binding the harness does not provide; `detail` lists them, deduplicated |

`needs_game` wins over `match`, `differ` and `crash`: a call that touched an unbound binding says nothing
about the open core, whatever it returned. Its detail reads `needs_game: game.slot.a, game.fn.b`, followed
by `(then ...)` with what the call did after the miss.

`phase` comes from the latest mark at or before the call (trace and `marks.jsonl` merged through the
`clock` record); calls before the first mark are `boot`. Any non-empty phase name is accepted; the eight
known phases sort first in their fixed order, other names after them by first appearance. A nested call (`depth` > 0) is replayed on its
own after its parent and its detail starts with `reentrant depth D in seq P`. Calls run in global `seq`
order whatever their thread; the shim writes lines grouped by thread, and the reader sorts them by `seq`.
A call the recording closes with a `{"k":"cb","note":"unwind: ..."}` record (an exception left the
original core) is `differ` when the replay returns normally, and `crash` with the unwind note appended
when the replay dies too. Ordinals that only appear in `drop` lines count as called; exports the
header marks `exec:false` are never listed as never called.

## How a call is replayed

- **Export lookup**: `ol_cr_register_all()` fills an `ol_cr_export_table_t`, then
  `ol_cr_export_table_find_by_ordinal()`; the same table the composition test checks.
- **Fake game**: `fake_game.cpp` binds an allocator, the debug and frame-advance flags, a command line
  and a bit reader before the core registers.
- **Binding misses**: the harness links with `-Wl,--wrap` around `ol_cr_bindings_get_fn`,
  `ol_cr_bindings_get_var` and `ol_cr_bindings_get` (`binding_hook.cpp`). A lookup of an unbound
  `game.fn.*`, `game.slot.*` or `core.fn.*` name gets a per-name trap function that records the name and
  returns 0; an unbound `game.var.*` or `core.var.*` gets a per-name slot in a guard region that is readable
  while the core registers and made inaccessible before calls run, so a fault in it is mapped back to the
  name. Groups that cache bindings at registration are therefore still caught at call time. Misses are
  recorded against the running call's `seq`.
- **Prototypes**: from the shim's signature table (libclang over the compat sources; schema in the shim
  README): `--sigtable FILE`, else `$ORACLE_SIGTABLE`, else `<run dir>/../../d2rcore-sigtable.json` when it
  exists. The table is private and never committed. Without one (CI, or `--no-sigtable`) the small
  built-in table in `protos.cpp` is used. Kinds map to classes: `int` by size, `float`, and `ptr`, `fixed`,
  `cstr`, `wstr`, `fnptr` as pointers; `byref` makes the call `unreplayable`; `sret` adds the hidden
  buffer as arg 0 and compares the returned pointer. An `in` dump with `n` 0 (the shim could not read the
  pointer) counts as no dump. Win64 positions are moved to host-ABI class order: integer args in order,
  float args taken from `x[]` (or the stack slot past arg 3). Without an entry, all twelve slots go in as
  integers and the full `rax` is compared.
- **Pointers**: an arg with an `in` dump points at a local copy of those bytes; a value a previous call
  returned is remapped through the handle map; a value inside this call's own dumped memory is
  translated; an arg with only an `out` dump gets a zeroed buffer. Memory dumped for another call is never
  used: the shadow is cleared before each call, so a pointer into an earlier call's dump is
  `unreplayable` with detail `ptr argK (no dump, not a known handle)`. A prototyped pointer that matches none of these makes
  the call `unreplayable` without running it. Without a prototype the raw value is passed; a fault near it
  (or near a pointer inside this call's dumps) is reported as `unreplayable`, not `crash`.
- **Comparison**: return by prototype class (`b` low 8 bits, `i` low 32, `q` all 64, `p` through the handle
  map, `f`/`d` from `x0`, `v` none), then each `out` buffer byte for byte. After comparing, the recorded
  `out` bytes replace the local copy, so each call starts from the game's memory, not from an earlier miss.

## Crash isolation

The core keeps state between calls, so calls cannot each run in a fresh process. Instead a *checkpoint*
process holds the state before a batch (`--batch`, default 4096 calls) and forks a worker that runs the
batch. When the worker dies, the checkpoint records `crash` for the call that was running and forks a
new worker that runs the batch again from the start, skipping the calls that crashed and writing no
duplicate lines. At the end of a batch the worker becomes the next checkpoint and retires the old one,
so at most one checkpoint and one worker hold state between hand-offs. Each call runs under `alarm(--timeout)`. Sanitizer
reports and core messages go to `replay.stderr.log` beside the results; each call is preceded there by a
`== seq N ord O` line, so a message can be tied to the call that printed it. Core dumps are switched off
for the whole process tree: dumping a sanitizer-sized worker took seconds per crash and dominated the run
time on a real trace (about 2.5 hours projected for 31,637 calls with about 1,100 crashes, one minute
without dumps).

## Tests

| test | what |
| --- | --- |
| `oracle_replay_unit` | JSON reader, ABI packing for float args, shadow memory, signature tables, binding-miss hook |
| `oracle_replay_synthetic` | replays `fixtures/synthetic` with `--batch 4` and the built-in prototypes |
| `oracle_replay_synthetic_expect` | checks those results against `fixtures/synthetic/expected.jsonl` |
| `oracle_replay_synthetic_sigtable` | the same replay with `fixtures/sigtable.json` |
| `oracle_replay_synthetic_sigtable_expect` | checks it against `fixtures/synthetic/expected-sigtable.jsonl` |
| `oracle_gap_report_synthetic` | runs `tools/oracle/gap_report.py` over those results |
| `oracle_replay_real` | replays `$ORACLE_TRACE`; skipped when unset |

The synthetic trace is written by hand from the open core's own behaviour with invented pointers and
values. It covers each status, a nested call, two threads with lines grouped by thread, marks from both files,
a `drop` line, a data export, two unwound calls, a `needs_game` call, a pointer into an earlier call's
dump and a phase outside the known eight. `fixtures/sigtable.json` is a hand-written signature
table for six of its ordinals. Never commit a recorded trace or results made from one.
