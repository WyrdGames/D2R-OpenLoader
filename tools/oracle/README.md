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
- `status`: `match`, `differ`, `crash`, `unimplemented`, `unreplayable`, `no_comparison` (void return with no
  compared `out` buffers; nothing was compared), `needs_game` (the call looked
  up a game binding the replay does not provide; the detail names them), `needs_game_registration` (a `match` or
  `fake_agrees` of a call whose group looked up an unbound game field or constant while it registered, so the core
  cached a 0 that may be what agreed; the detail names them), `forwarded` (the core passed the
  call to a passthrough game slot with the args it got), `forward_args_differ` (it passed other args),
  `fake_agrees` or `fake_differs` (a match or a difference that came from the replay's synthetic game data)
- `detail` may be left out
- `registration_miss` (optional string): the unbound game fields and constants the call's group looked up while it
  registered. Any verdict can carry it; only a `match` or `fake_agrees` becomes `needs_game_registration`
- `secondary` (optional string): on a `needs_game` call, the status it would have had had the unbound lookups not decided it.
  The report ignores it

Any other line stops the run with its line number.

`--counts` takes the recording's per-ordinal call totals ([trace format](../../docs/oracle-trace-format.md)).
Accepted layouts are `{"<ord>": {"<tid>": count}}`, `{"<ord>": count}`, either of these under a
`counts` or `ords` key, and a list of `{"ord": N, "count": N}` rows. The totals cover the whole run,
not one phase, and include calls the recording cap left out of the trace.

## Report

- Summary: calls and each status per phase; match % excl. fake = match / (match + differ + crash +
  unimplemented); raw match % = (match + fake_agrees) / (match + fake_agrees + differ + fake_differs + crash +
  unimplemented); forward % = forwarded / (forwarded + forward_args_differ); judged % = (total - unreplayable -
  no_comparison - needs_game - needs_game_registration) / total, also printed as a `Judged: X% (judged/total)`
  line. `unreplayable`, `no_comparison`, `needs_game`, `needs_game_registration` and the two passthrough statuses are left out of both match percentages: a passthrough call returns what
  the replay's slot stand-in returned, so only its args say something about the core.
- Top unjudged reasons: the 20 most frequent normalized reasons for unjudged calls, with counts.
- Per phase: the first divergence (lowest `seq` that is not `match`, `forwarded`, `fake_agrees`, `no_comparison`, `needs_game`,
  `needs_game_registration` or `fake_differs`), then every ordinal with a call that is not `match`, `forwarded` or `fake_agrees`, earliest first failure on top, with its status counts in that phase and up to
  three distinct detail strings.
- Never called: exports the recording did not call.
- Ordinals seen in only one phase, judged over the whole results file.

`--phase` limits the summary, the phase sections and the one-phase list to one phase. `--top` limits
each phase's ordinal table; the summary counts stay complete.
