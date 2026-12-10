# tools/oracle

Stdlib-only Python 3 gap report for the oracle replay harness. It reads the harness results and
shows where the replayed core first diverges from the recording, phase by phase.

```sh
python3 tools/oracle/gap_report.py results.jsonl [--counts counts.json] [--phase NAME] [--top N] [--json]
python3 -m unittest discover -s tools/oracle/tests -v
```

Output is Markdown on stdout, or JSON with `--json`. Exit `0` means a report was written (failing
calls do not change the exit code), `2` means a usage or input error.

Results come from real recordings: keep them and the reports made from them outside the repository.
The tests use only invented ordinals and values.

## Input

`results.jsonl` holds one JSON object per line, either a replayed call or a never-called export:

```json
{"seq":1,"ord":7001,"phase":"boot","tid":1,"status":"differ","detail":"free text"}
{"kind":"never_called","ord":7100}
```

- `phase`: any non-empty name. `boot`, `title`, `charselect`, `create`, `ingame`, `act1walk`, `save` and
  `exit` are listed first in that order, other names after them in order of their first `seq`
- `status`: `match`, `differ`, `crash`, `unimplemented`, `unreplayable` or `needs_game` (the call looked
  up a game binding the replay does not provide; the detail names them)
- `detail` may be left out

Any other line stops the run with its line number.

`--counts` takes the recording's per-ordinal call totals ([trace format](../../docs/oracle-trace-format.md)).
Accepted layouts are `{"<ord>": {"<tid>": count}}`, `{"<ord>": count}`, either of these under a
`counts` or `ords` key, and a list of `{"ord": N, "count": N}` rows. The totals cover the whole run,
not one phase, and include calls the recording cap left out of the trace.

## Report

- Summary: calls and each status per phase, and match % = match / (match + differ + crash +
  unimplemented); `unreplayable` and `needs_game` calls are left out of it.
- Per phase: the first divergence (lowest `seq` that is neither `match` nor `needs_game`), then every ordinal with a
  non-match call, earliest first failure on top, with its status counts in that phase and up to
  three distinct detail strings.
- Never called: exports the recording did not call.
- Ordinals seen in only one phase, judged over the whole results file.

`--phase` limits the summary, the phase sections and the one-phase list to one phase. `--top` limits
each phase's ordinal table; the summary counts stay complete.
