#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-or-later
"""Check that a replay run with a bindings file no longer reports the given names, while a run without it still does."""

import json
import sys


def misses(path):
    names = set()
    with open(path, encoding="utf-8") as fh:
        for line in fh:
            row = json.loads(line)
            names.update(n.strip() for n in row.get("registration_miss", "").split(",") if n.strip())
    return names


def main(argv):
    if len(argv) < 4:
        print("usage: check_bound.py WITH_BINDINGS_RESULTS WITHOUT_BINDINGS_RESULTS NAME...")
        return 2
    with_b, without_b = misses(argv[1]), misses(argv[2])
    errors = []
    for name in argv[3:]:
        if name not in without_b:
            errors.append(f"{name}: not reported by the run without bindings; the check proves nothing")
        if name in with_b:
            errors.append(f"{name}: still reported with the bindings file")
    if not with_b:
        errors.append("the run with bindings reports no registration misses at all; the fixture should leave others")
    for line in errors:
        print("FAIL", line)
    print(f"{len(with_b)} names missed with bindings, {len(without_b)} without, {len(errors)} errors")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
