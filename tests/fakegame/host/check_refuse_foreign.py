#!/usr/bin/env python3
"""R9: ol_fakehost.exe must refuse any PE that is not the open fakegame, before mapping it.

Case 1: a foreign PE64 (the fakehost's own executable) -> exit 11, "REFUSED".
Case 2: a copy of fakegame.exe with its marker text altered -> exit 11, "REFUSED".
"""

from __future__ import annotations

import argparse
import importlib.util
import shutil
import sys
import tempfile
from pathlib import Path

EXIT_NOT_FAKEGAME = 11
MARKER = b"OpenLoader fakegame marker v1"


def load_runner():
    path = Path(__file__).resolve().parents[1] / "run_test.py"
    spec = importlib.util.spec_from_file_location("ol_fakegame_runner", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def refused(runner, env, fakehost: Path, target: Path, core: Path) -> bool:
    proc = runner.run_guest(
        [runner.to_guest_path(fakehost), "--fakegame", runner.to_guest_path(target),
         "--core", runner.to_guest_path(core), "--mode", "normal"],
        fakehost.parent, env)
    sys.stdout.write(proc.stdout)
    ok = proc.returncode == EXIT_NOT_FAKEGAME and "REFUSED" in proc.stdout
    print(f"{'PASS' if ok else 'FAIL'}: {target.name} -> exit {proc.returncode}")
    return ok


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--fakehost", required=True)
    parser.add_argument("--fakegame", required=True)
    parser.add_argument("--core", required=True)
    parser.add_argument("--wine-prefix")
    args = parser.parse_args()

    runner = load_runner()
    env = runner.prepare_env(Path(args.wine_prefix) if args.wine_prefix else None)
    fakehost, fakegame, core = (Path(p).resolve() for p in (args.fakehost, args.fakegame, args.core))

    results = [refused(runner, env, fakehost, fakehost, core)]
    data = fakegame.read_bytes()
    if data.count(MARKER) != 1:
        print(f"FAIL: expected exactly one marker in {fakegame.name}")
        return 1
    with tempfile.TemporaryDirectory(prefix="ol-r9-", dir=str(fakehost.parent)) as tmp:
        altered = Path(tmp) / "altered-fakegame.exe"
        altered.write_bytes(data.replace(MARKER, MARKER[:-1] + b"X"))
        shutil.copymode(fakegame, altered)
        results.append(refused(runner, env, fakehost, altered, core))
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main())
