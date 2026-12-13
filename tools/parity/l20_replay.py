"""Import the oracle replay of a recorded real-launcher session as tier 3 calls.jsonl rows.

    l20_replay.py --run RUN_DIR [--coverage TSV] [--ours LABEL] --out CALLS_JSONL

RUN_DIR is a recorder run: <run>/replay/results.jsonl (tests/oracle/README.md "Results") and <run>/counts.json
(trace format, "Recorder note"). Each replayed call becomes one calls.jsonl row whose reference is the recording,
labelled recorded_label(<reference label>), and whose only verdict is ours; phase, tid and seq are kept on the row. Ordinals the recorder
capped get a reason, and never-called exports and capped ordinals go to a <out>.meta.json beside the rows.
Exit: 0 written, 2 input or output error, 77 results.jsonl absent.
"""

from __future__ import annotations

import argparse
import json
import sys
from collections import Counter
from pathlib import Path

import parity_schema as ps
import private_out

RECORDED_SUFFIX = " (recorded)"
RESULTS = Path("replay") / "results.jsonl"
COUNTS = "counts.json"
OURS_RESULT = {
    "match": "ok",
    "differ": "ok",
    "crash": "exception",
    "unimplemented": "missing_export",
    "unreplayable": None,
    "no_comparison": "ok",
    "needs_game": None,
    "needs_game_registration": "ok",
    "forwarded": "ok",
    "forward_args_differ": "ok",
    "fake_agrees": "ok",
    "fake_differs": "ok",
}
REPLAY_STATUSES = tuple(OURS_RESULT)
# Replay statuses with no call-verdict of their own; the original status is kept at the front of the detail.
VERDICT_STATUS = {
    "no_comparison": "n/a",
    "needs_game": "unreplayable",
    "needs_game_registration": "unreplayable",
    "forwarded": "n/a",
    "forward_args_differ": "differ",
    "fake_agrees": "unreplayable",
    "fake_differs": "unreplayable",
}
UNWIND = "unwind:"
EXIT_SKIP = 77


class ImportError_(ValueError):
    """Unusable replay input."""


def results_path(run: Path) -> Path:
    return Path(run) / RESULTS


def load_capped(counts: Path | None) -> dict[int, int]:
    """counts.json "capped_after": {"<ord>": calls kept before the cap}; absent file or key: nothing capped."""
    if counts is None or not counts.is_file():
        return {}
    try:
        obj = json.loads(counts.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        raise ImportError_(f"{counts}: {exc}") from exc
    capped = obj.get("capped_after", {}) if isinstance(obj, dict) else None
    if not isinstance(capped, dict):
        raise ImportError_(f"{counts}: capped_after must be an object of ordinal -> count")
    try:
        return {int(k): int(v) for k, v in capped.items()}
    except (TypeError, ValueError) as exc:
        raise ImportError_(f"{counts}: bad capped_after entry: {exc}") from exc


def read_results(path: Path) -> tuple[list[dict], list[int]]:
    """(replayed calls in seq order, never-called ordinals) from results.jsonl; any other line is an error."""
    calls: list[dict] = []
    never: list[int] = []
    for n, line in enumerate(Path(path).read_text(encoding="utf-8").splitlines(), 1):
        if not line.strip():
            continue
        try:
            rec = json.loads(line)
        except json.JSONDecodeError as exc:
            raise ImportError_(f"{path}:{n}: {exc}") from exc
        if not isinstance(rec, dict):
            raise ImportError_(f"{path}:{n}: expected an object")
        if rec.get("kind") == "never_called" and isinstance(rec.get("ord"), int):
            never.append(rec["ord"])
            continue
        bad = [k for k in ("seq", "ord", "tid") if not isinstance(rec.get(k), int)]
        if bad or rec.get("status") not in REPLAY_STATUSES or not isinstance(rec.get("phase"), str):
            raise ImportError_(f"{path}:{n}: not a replay result line")
        calls.append(rec)
    calls.sort(key=lambda r: r["seq"])
    return calls, sorted(set(never))


def recorded_label(reference: str) -> str:
    """The label of a recorded session of the reference core, e.g. "<reference> (recorded)"."""
    return reference + RECORDED_SUFFIX


def _verdict_detail(status: str, detail: str | None) -> str | None:
    if status not in VERDICT_STATUS:
        return detail
    if not detail:
        return status
    return detail if detail.startswith(f"{status}:") else f"{status}: {detail}"


def to_row(rec: dict, stamp: str, ref: str, ours: str, area: str, capped: dict[int, int]) -> dict:
    detail = rec.get("detail") or None
    status = rec["status"]
    cap = capped.get(rec["ord"])
    return {
        "k": "call", "case": f"recorded/{stamp}/{rec['ord']}/{rec['seq']:06d}", "ord": rec["ord"], "area": area,
        "batch": f"recorded/{stamp}", "source": f"trace:{stamp}#{rec['seq']}", "ref": ref,
        "results": {ref: "exception" if detail and UNWIND in detail else "ok", ours: OURS_RESULT[status]},
        "verdicts": {ours: {"status": VERDICT_STATUS.get(status, status),
                            "detail": _verdict_detail(status, detail)}},
        "reason": f"recorder capped this ordinal after {cap} calls; later calls are not in the trace" if cap else None,
        "phase": rec["phase"], "tid": rec["tid"], "seq": rec["seq"],
    }


def convert(run: Path, ref: str, coverage: dict[int, dict] | None = None,
            ours: str = "ours") -> tuple[list[dict], dict]:
    """(calls.jsonl rows, meta) for one recorder run directory; raises FileNotFoundError without results.jsonl."""
    run = Path(run)
    path = results_path(run)
    if not path.is_file():
        raise FileNotFoundError(str(path))
    calls, never = read_results(path)
    capped = load_capped(run / COUNTS)
    stamp = run.name
    cov = coverage or {}
    rows = [to_row(r, stamp, ref, ours, cov.get(r["ord"], {}).get("area") or "unmapped", capped) for r in calls]
    for i, row in enumerate(rows):
        errs = ps.validate_call(row)
        if errs:
            raise ImportError_(f"row {i} for seq {row['seq']}: " + "; ".join(errs[:3]))
    by_phase: dict[str, Counter] = {}
    for r in calls:
        by_phase.setdefault(r["phase"], Counter())[r["status"]] += 1
    meta = {
        "run": stamp, "reference": ref, "ours": ours, "results": str(path), "calls": len(rows),
        "ordinals": len({r["ord"] for r in calls}),
        "by_phase": {p: dict(sorted(c.items())) for p, c in by_phase.items()},
        "capped": {str(o): n for o, n in sorted(capped.items())},
        "never_called": never,
    }
    return rows, meta


def write(rows: list[dict], meta: dict, out: Path) -> Path:
    """Writes the rows to out and meta to <out stem>.meta.json; returns the meta path."""
    private_out.write_jsonl(out, rows)
    meta_path = out.with_name(out.stem + ".meta.json")
    private_out.write_json(meta_path, meta)
    return meta_path


def main(argv: list[str] | None = None) -> int:
    from run_parity import InputError, load_coverage

    ap = argparse.ArgumentParser(prog="l20_replay.py", description=__doc__.splitlines()[0])
    ap.add_argument("--run", type=Path, required=True, help="recorder run directory")
    ap.add_argument("--reference", required=True, help="the reference core's label; rows get recorded_label of it")
    ap.add_argument("--coverage", type=Path, help="coverage TSV, for each row's area")
    ap.add_argument("--ours", default="ours", help="our core's label (default: ours)")
    ap.add_argument("--out", type=Path, required=True, help="calls.jsonl to write")
    args = ap.parse_args(argv)
    try:
        cov = load_coverage(args.coverage) if args.coverage else None
        rows, meta = convert(args.run, recorded_label(args.reference), cov, args.ours)
    except FileNotFoundError as exc:
        print(f"l20_replay: skip: {exc} does not exist")
        return EXIT_SKIP
    except (ImportError_, InputError, OSError) as exc:
        print(f"l20_replay: error: {exc}", file=sys.stderr)
        return 2
    try:
        write(rows, meta, args.out)
    except (private_out.OutputRefused, OSError) as exc:
        print(f"l20_replay: error: {exc}", file=sys.stderr)
        return 2
    print(f"l20_replay: {meta['calls']} calls over {meta['ordinals']} ordinals -> {args.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
