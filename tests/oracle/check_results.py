#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-or-later
"""Check replay results.jsonl against an expected file: same calls, fields and statuses; detail and registration_miss must contain the expected text; secondary must be equal (absent means none)."""

import argparse
import json
import sys

KEYS = ("seq", "ord", "phase", "tid", "status")


def read_jsonl(path):
    with open(path, encoding="utf-8") as fh:
        return [json.loads(line) for line in fh if line.strip()]


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("results")
    parser.add_argument("expected")
    parser.add_argument("--called", type=int, nargs="*", default=[], help="ordinals that must not be listed as never called")
    parser.add_argument("--absent", type=int, nargs="*", default=[], help="ordinals that must not appear at all")
    args = parser.parse_args(argv)

    rows = read_jsonl(args.results)
    calls = [r for r in rows if "kind" not in r]
    never = {r["ord"] for r in rows if r.get("kind") == "never_called"}
    expected = read_jsonl(args.expected)
    errors = []

    if [c["seq"] for c in calls] != [e["seq"] for e in expected]:
        errors.append(f"seq order {[c['seq'] for c in calls]} != {[e['seq'] for e in expected]}")
    for got, want in zip(calls, expected):
        for key in KEYS:
            if got.get(key) != want[key]:
                errors.append(f"seq {want['seq']}: {key} {got.get(key)!r} != {want[key]!r} (detail {got.get('detail')!r})")
        miss = got.get("registration_miss", "")
        if want.get("registration_miss", "") not in miss or (bool(want.get("registration_miss")) != bool(miss)):
            errors.append(f"seq {want['seq']}: registration_miss {miss!r} does not match {want.get('registration_miss', '')!r}")
        if got.get("secondary", "") != want.get("secondary", ""):
            errors.append(f"seq {want['seq']}: secondary {got.get('secondary', '')!r} != {want.get('secondary', '')!r}")
        detail = got.get("detail", "")
        if (want["detail"] == "" and detail != "") or want["detail"] not in detail:
            errors.append(f"seq {want['seq']}: detail {detail!r} lacks {want['detail']!r}")
    if not never:
        errors.append("no never_called lines")
    for ord_ in args.called + args.absent:
        if ord_ in never:
            errors.append(f"ordinal {ord_} listed as never called")

    for line in errors:
        print("FAIL", line)
    print(f"{len(calls)} calls, {len(never)} never-called exports, {len(errors)} errors")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
