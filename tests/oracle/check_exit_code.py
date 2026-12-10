#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-or-later
"""Run a command and check its exit code; {empty_dir} in the command becomes a fresh empty directory."""

import subprocess
import sys
import tempfile


def main(argv):
    if len(argv) < 3 or not argv[1].isdigit():
        print("usage: check_exit_code.py CODE COMMAND...", file=sys.stderr)
        return 2
    want = int(argv[1])
    with tempfile.TemporaryDirectory() as empty_dir:
        command = [part.replace("{empty_dir}", empty_dir) for part in argv[2:]]
        got = subprocess.run(command, check=False).returncode
    if got != want:
        print(f"FAIL exit code {got} != {want}")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
