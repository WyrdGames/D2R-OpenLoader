# tests/oracle: replay harness

`ol_oracle_replay` feeds the calls of a recorded trace of the original core ([format](../../docs/oracle-trace-format.md))
into the open compat core (`ol_compat_core`), one call at a time, and writes what happened to
`results.jsonl`. [`tools/oracle/gap_report.py`](../../tools/oracle/README.md) turns that file into a
per-phase gap report. Linux only.

```sh
ol_oracle_replay --trace RUN_DIR_OR_TRACE_JSONL [--out DIR] [--batch N] [--timeout SECONDS]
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
| `unreplayable` | a pointer arg could not be backed, the ordinal forwards to KERNEL32, or the recording has no `ret` |

`phase` comes from the latest mark at or before the call (trace and `marks.jsonl` merged through the
`clock` record); calls before the first mark are `boot`. A nested call (`depth` > 0) is replayed on its
own after its parent and its detail starts with `reentrant depth D in seq P`. Calls run in global `seq`
order whatever their thread. Ordinals that only appear in `drop` lines count as called; exports the
header marks `exec:false` are never listed as never called.

## How a call is replayed

- **Export lookup**: `ol_cr_register_all()` fills an `ol_cr_export_table_t`, then
  `ol_cr_export_table_find_by_ordinal()`; the same table the composition test checks.
- **Fake game**: `fake_game.cpp` binds an allocator, the debug and frame-advance flags, a command line
  and a bit reader before the core registers. Unbound bindings stay unbound, as in the group suites.
- **Prototypes**: `protos.cpp` lists arg and return classes for ordinals that need them (float args,
  narrow or pointer returns). Win64 positions are moved to host-ABI class order: integer args in order,
  float args taken from `x[]` (or the stack slot past arg 3). Without an entry, all twelve slots go in as
  integers and the full `rax` is compared.
- **Pointers**: an arg with an `in` dump points at a local copy of those bytes; a value a previous call
  returned is remapped through the handle map; a value inside earlier dumped memory is translated; an
  arg with only an `out` dump gets a zeroed buffer. A prototyped pointer that matches none of these makes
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
reports and core messages go to `replay.stderr.log` beside the results.

## Tests

| test | what |
| --- | --- |
| `oracle_replay_unit` | JSON reader, ABI packing for float args, shadow memory |
| `oracle_replay_synthetic` | replays `fixtures/synthetic` with `--batch 4` |
| `oracle_replay_synthetic_expect` | checks those results against `fixtures/synthetic/expected.jsonl` |
| `oracle_gap_report_synthetic` | runs `tools/oracle/gap_report.py` over those results |
| `oracle_replay_real` | replays `$ORACLE_TRACE`; skipped when unset |

The synthetic trace is written by hand from the open core's own behaviour with invented pointers and
values. It covers each status, a nested call, two threads, marks from both files, a `drop` line and a
data export. Never commit a recorded trace or results made from one.
