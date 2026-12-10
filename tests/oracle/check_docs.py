#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-or-later
"""Fail when the oracle docs quote figures that can only come from a real trace: large grouped counts or projected timings."""

import re
import sys
from pathlib import Path

PATTERNS = (
    (re.compile(r"\b\d{1,3}(?:,\d{3})+\b"), "grouped count"),
    (re.compile(r"\bprojected\b", re.IGNORECASE), "projected timing"),
)


def main(argv):
    errors = []
    for name in argv[1:]:
        for number, line in enumerate(Path(name).read_text(encoding="utf-8").splitlines(), 1):
            for pattern, what in PATTERNS:
                if pattern.search(line):
                    errors.append(f"{name}:{number}: {what}: {line.strip()}")
    for line in errors:
        print("FAIL", line)
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
