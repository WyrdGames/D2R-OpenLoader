#!/usr/bin/env python3
"""Turn oracle replay results (results.jsonl) into a per-phase gap report."""

import argparse
import json
import re
import sys
from collections import Counter
from pathlib import Path

PHASES = ("boot", "title", "charselect", "create", "ingame", "act1walk", "save", "exit")
STATUSES = ("match", "differ", "crash", "unimplemented", "unreplayable", "no_comparison", "needs_game",
            "needs_game_registration", "forwarded", "forward_args_differ", "fake_agrees", "fake_differs")
# match % counts only calls the open core itself decided against the recording; everything else stays out of it.
JUDGED = ("match", "differ", "crash", "unimplemented")
# Raw match % also counts calls whose answer came from the fake game's synthetic data.
FAKE = ("fake_agrees", "fake_differs")
# A passthrough call returns what the fake game's slot returned, so it is judged only on the args it forwarded.
FORWARD = ("forwarded", "forward_args_differ")
UNJUDGED = ("unreplayable", "no_comparison", "needs_game", "needs_game_registration")
OK = ("match", "forwarded", "fake_agrees")
# Statuses that say nothing about where the core first went wrong.
NOT_CORE = ("no_comparison", "needs_game", "needs_game_registration", "fake_differs")
DETAIL_LIMIT = 3
UNJUDGED_REASON_LIMIT = 20


class InputError(Exception):
    pass


def _is_count(value):
    return isinstance(value, int) and not isinstance(value, bool) and value >= 0


def _read_text(path):
    try:
        return Path(path).read_text(encoding="utf-8")
    except (OSError, UnicodeDecodeError) as exc:
        raise InputError(f"{path}: {exc}") from exc


def load_results(path):
    """Return (call records, sorted never-called ordinals)."""
    calls, never_called = [], set()
    for number, line in enumerate(_read_text(path).split("\n"), 1):
        if not line.strip():
            continue
        where = f"{path}:{number}"
        try:
            record = json.loads(line)
        except json.JSONDecodeError as exc:
            raise InputError(f"{where}: not JSON: {exc.msg}") from exc
        if not isinstance(record, dict):
            raise InputError(f"{where}: not a JSON object")
        kind = record.get("kind")
        if kind not in (None, "never_called"):
            raise InputError(f"{where}: unknown kind {kind!r}")
        for key in ("ord",) if kind else ("seq", "ord", "tid"):
            if not _is_count(record.get(key)):
                raise InputError(f"{where}: {key!r} must be a non-negative integer")
        if kind:
            never_called.add(record["ord"])
            continue
        if not isinstance(record.get("phase"), str) or not record["phase"]:
            raise InputError(f"{where}: 'phase' must be a non-empty string")
        if record.get("status") not in STATUSES:
            raise InputError(f"{where}: unknown status {record.get('status')!r}")
        if not isinstance(record.setdefault("detail", ""), str):
            raise InputError(f"{where}: 'detail' must be a string")
        if not isinstance(record.setdefault("registration_miss", ""), str):
            raise InputError(f"{where}: 'registration_miss' must be a string")
        calls.append(record)
    return calls, sorted(never_called)


def load_counts(path):
    """Return {ordinal: recorded calls} from any of the accepted counts.json shapes."""
    try:
        data = json.loads(_read_text(path))
    except json.JSONDecodeError as exc:
        raise InputError(f"{path}: not JSON: {exc.msg}") from exc
    if isinstance(data, dict):
        for wrapper in ("counts", "ords"):
            if isinstance(data.get(wrapper), (dict, list)):
                data = data[wrapper]
                break
    bad = InputError(f"{path}: unrecognised counts layout")

    def total(value):
        if _is_count(value):
            return value
        if isinstance(value, dict):
            if "count" in value:
                return total(value["count"])
            return sum(total(v) for v in value.values())
        raise bad

    totals = Counter()
    if isinstance(data, list):
        for row in data:
            if not isinstance(row, dict) or not _is_count(row.get("ord")) or "count" not in row:
                raise bad
            totals[row["ord"]] += total(row["count"])
    elif isinstance(data, dict):
        for key, value in data.items():
            if re.fullmatch(r"[0-9]+", key):
                totals[int(key)] += total(value)
        if data and not totals:
            raise bad
    else:
        raise bad
    return dict(totals)


def build_report(calls, never_called, recorded=None, phase=None, top=None):
    by_phase, phases_of = {}, {}
    for call in sorted(calls, key=lambda c: (c["seq"], c["ord"])):
        by_phase.setdefault(call["phase"], []).append(call)
        phases_of.setdefault(call["ord"], set()).add(call["phase"])
    first_seq = {name: rows[0]["seq"] for name, rows in by_phase.items()}
    extra = sorted((p for p in by_phase if p not in PHASES), key=lambda p: first_seq[p])
    wanted = (phase,) if phase else (*PHASES, *extra)

    phases = []
    unjudged_reasons = Counter()
    overall = Counter()
    for name in wanted:
        rows = by_phase.get(name)
        if not rows:
            continue
        statuses, failing = {}, {}
        first = None
        for call in rows:
            ordinal = call["ord"]
            statuses.setdefault(ordinal, Counter())[call["status"]] += 1
            overall[call["status"]] += 1
            if call["status"] in UNJUDGED:
                unjudged_reasons[_normalize_unjudged_reason(call["status"], call["detail"])] += 1
            if call["status"] in OK:
                continue
            if call["status"] not in NOT_CORE:
                first = first or call
            entry = failing.setdefault(ordinal, {"ord": ordinal, "first_failing_seq": call["seq"], "details": [],
                                                 "registration_miss": []})
            details = entry["details"]
            if call["registration_miss"] and call["registration_miss"] not in entry["registration_miss"]:
                entry["registration_miss"].append(call["registration_miss"])
            if call["detail"] and call["detail"] not in details and len(details) < DETAIL_LIMIT:
                details.append(call["detail"])
        ordinals = list(failing.values())
        for entry in ordinals:
            entry["counts"] = {s: statuses[entry["ord"]][s] for s in STATUSES}
            if recorded is not None:
                entry["recorded_calls"] = recorded.get(entry["ord"])
        total = Counter(c["status"] for c in rows)
        phases.append({
            "phase": name,
            "counts": {s: total[s] for s in STATUSES},
            "match_pct": _match_pct(total),
            "raw_match_pct": _raw_match_pct(total),
            "forward_pct": _forward_pct(total),
            "judged_pct": _judged_pct(total),
            "first_divergence": first and {k: first[k] for k in ("seq", "ord", "tid", "status", "detail")},
            "registration_miss_calls": sum(1 for c in rows if c["registration_miss"]),
            "registration_miss_ordinals": sorted({c["ord"] for c in rows if c["registration_miss"]}),
            "ordinals": ordinals[:top],
            "omitted_ordinals": len(ordinals) - len(ordinals[:top]),
        })

    total_calls = sum(overall.values())
    judged_calls = total_calls - sum(overall[s] for s in UNJUDGED)
    top_reasons = [
        {"reason": reason, "count": count}
        for reason, count in sorted(unjudged_reasons.items(), key=lambda kv: (-kv[1], kv[0]))[:UNJUDGED_REASON_LIMIT]
    ]
    report = {
        "phases": phases,
        "judged": {"judged": judged_calls, "total": total_calls, "pct": _judged_pct(overall)},
        "unjudged_reasons": top_reasons,
        "never_called": never_called,
        "single_phase": [
            {"ord": ordinal, "phase": name}
            for name in wanted
            for ordinal in sorted(o for o, seen in phases_of.items() if seen == {name})
        ],
    }
    if recorded is not None:
        report["recorded_total"] = {"calls": sum(recorded.values()), "ordinals": len(recorded)}
    return report


def _match_pct(counts):
    judged = sum(counts[s] for s in JUDGED)
    return round(100 * counts["match"] / judged, 1) if judged else None


def _raw_match_pct(counts):
    judged = sum(counts[s] for s in (*JUDGED, *FAKE))
    return round(100 * (counts["match"] + counts["fake_agrees"]) / judged, 1) if judged else None


def _forward_pct(counts):
    forwarded = sum(counts[s] for s in FORWARD)
    return round(100 * counts["forwarded"] / forwarded, 1) if forwarded else None


def _judged_pct(counts):
    total = sum(counts.values())
    if not total:
        return None
    judged = total - sum(counts[s] for s in UNJUDGED)
    return round(100 * judged / total, 1)


def _normalize_unjudged_reason(status, detail):
    text = " ".join(detail.split())
    text = re.sub(r"^reentrant depth \d+(?: in seq \d+)?(?:; |$)", "", text)
    then_at = text.find(" (then ")
    if then_at >= 0:
        text = text[:then_at].strip()
    if not text:
        return status
    if text.startswith(f"{status}:"):
        return text
    return f"{status}: {text}"


def _pct(value):
    return "-" if value is None else f"{value:.1f}"


def _code(text):
    text = " ".join(text.split()).replace("|", "\\|")
    if not text:
        return ""
    fence = "`" * (max(map(len, re.findall(r"`+", text)), default=0) + 1)
    pad = " " if text.startswith("`") or text.endswith("`") else ""
    return f"{fence}{pad}{text}{pad}{fence}"


def _table(header, rows):
    lines = [header, ["---"] * len(header), *rows]
    return ["| " + " | ".join(str(cell) for cell in line) + " |" for line in lines]


def render_markdown(report):
    phases = report["phases"]
    recorded = report.get("recorded_total")
    out = ["# Oracle replay gap report", "", "## Summary", ""]
    if phases:
        rows = [[p["phase"], sum(p["counts"].values()), *(p["counts"][s] for s in STATUSES)] for p in phases]
        if len(rows) > 1:
            rows.append(["**total**", *(sum(column) for column in list(zip(*rows))[1:])])
        for row in rows:
            counts = Counter(dict(zip(STATUSES, row[2:])))
            row += [_pct(_raw_match_pct(counts)), _pct(_match_pct(counts)), _pct(_forward_pct(counts)),
                    _pct(_judged_pct(counts))]
        out += _table(["phase", "calls", *STATUSES, "raw match %", "match % excl. fake", "forward %", "judged %"], rows)
        judged_info = report["judged"]
        judged_pct_str = f"{judged_info['pct']:.1f}%" if judged_info["pct"] is not None else "-"
        out += ["", f"Judged: {judged_pct_str} ({judged_info['judged']}/{judged_info['total']})."]
        out += ["", "match % excl. fake = match / (match + differ + crash + unimplemented). raw match % adds the calls "
                "whose answer came from the fake game's synthetic data: (match + fake_agrees) / (match + fake_agrees + "
                "differ + fake_differs + crash + unimplemented). unreplayable, no_comparison, needs_game, "
                "needs_game_registration, forwarded and forward_args_differ calls are left out of both. forward % = "
                "forwarded / (forwarded + forward_args_differ): the share of passthrough calls whose core handed the "
                "game slot the args it got. judged % = (total - unreplayable - no_comparison - needs_game - "
                "needs_game_registration) / total."]
    else:
        out.append("No replayed calls.")
    if recorded:
        out += ["", f"Recorded calls, whole run: {recorded['calls']} across {recorded['ordinals']} ordinals."]
    if report["unjudged_reasons"]:
        out += ["", "## Top unjudged reasons", ""]
        out += _table(["count", "reason"], [[r["count"], _code(r["reason"])] for r in report["unjudged_reasons"]])

    for p in phases:
        out += ["", f"## Phase: {p['phase']}", ""]
        first = p["first_divergence"]
        if first:
            detail = f": {_code(first['detail'])}" if first["detail"] else ""
            out.append(f"First divergence: seq {first['seq']}, ordinal {first['ord']}, thread {first['tid']}, "
                       f"{first['status']}{detail}")
        else:
            out.append("First divergence: none.")
        if p["registration_miss_calls"]:
            out += ["", f"{p['registration_miss_calls']} calls, ordinals {', '.join(map(str, p['registration_miss_ordinals']))}, "
                    "are in groups that missed a game field or constant while registering. Their verdicts stand; only a "
                    "`match` or `fake_agrees` became `needs_game_registration`."]
        if not p["ordinals"]:
            continue
        out.append("")
        header = ["ordinal", "first failing seq", *STATUSES]
        if recorded:
            header.append("recorded (whole run)")
        header.append("details")
        rows = []
        for entry in p["ordinals"]:
            row = [entry["ord"], entry["first_failing_seq"], *(entry["counts"][s] for s in STATUSES)]
            if recorded:
                row.append("-" if entry["recorded_calls"] is None else entry["recorded_calls"])
            cells = [_code(d) for d in entry["details"]]
            cells += [_code("registration miss: " + m) for m in entry["registration_miss"]]
            row.append("<br>".join(cells))
            rows.append(row)
        out += _table(header, rows)
        if p["omitted_ordinals"]:
            out += ["", f"{p['omitted_ordinals']} more failing ordinals omitted by `--top`."]

    out += ["", "## Never called", ""]
    out.append(", ".join(map(str, report["never_called"])) or "None.")
    out += ["", "## Ordinals seen in only one phase", ""]
    grouped = {}
    for entry in report["single_phase"]:
        grouped.setdefault(entry["phase"], []).append(entry["ord"])
    out += [f"- {name}: {', '.join(map(str, ordinals))}" for name, ordinals in grouped.items()] or ["None."]
    return "\n".join(out) + "\n"


def _positive(text):
    value = int(text)
    if value < 1:
        raise argparse.ArgumentTypeError("must be at least 1")
    return value


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("results", help="results.jsonl from the replay harness")
    parser.add_argument("--counts", help="counts.json from the recording")
    parser.add_argument("--phase", help="report one phase only")
    parser.add_argument("--top", type=_positive, metavar="N", help="list the N earliest failing ordinals per phase")
    parser.add_argument("--json", action="store_true", help="emit JSON instead of Markdown")
    args = parser.parse_args(argv)
    try:
        calls, never_called = load_results(args.results)
        recorded = load_counts(args.counts) if args.counts else None
    except InputError as exc:
        print(f"gap_report: {exc}", file=sys.stderr)
        return 2
    report = build_report(calls, never_called, recorded, args.phase, args.top)
    sys.stdout.write(json.dumps(report, indent=2) + "\n" if args.json else render_markdown(report))
    return 0


if __name__ == "__main__":
    sys.exit(main())
