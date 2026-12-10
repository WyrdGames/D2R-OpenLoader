"""<out>/run.json ties the outputs in a directory to one run, so a report reads only what that run completed."""

from __future__ import annotations

import hashlib
import json
import secrets
import time
from pathlib import Path

import private_out

NAME = "run.json"
TIER2 = "tier2"
TIER3 = "tier3"
REPORT_OUTPUTS = ("parity.json", "REPORT.md", "recorded/calls.jsonl", "recorded/calls.meta.json",
                  "recorded/patchsites.json")
STAGE_OUTPUTS = ("patchsites.json", "patchsites.md", "calls.jsonl", "cases/synthetic-*.jsonl", "cases/trace-*.jsonl",
                 "cases/trace-stats.json")
WORKER_DIRS = ("workers", "workers-t3")


class RunRefused(Exception):
    """The inputs a report needs are not all from one completed run."""


def clear_report(out: Path) -> None:
    for name in REPORT_OUTPUTS:
        private_out.remove(out / name)


def start(out: Path) -> dict:
    """A new run: every earlier output goes before anything is produced."""
    private_out.remove(out / NAME)
    clear_report(out)
    for pattern in STAGE_OUTPUTS:
        for path in out.glob(pattern):
            private_out.remove(path)
    for name in WORKER_DIRS:
        private_out.remove_runs(out / name)
    run = {"v": 1, "run": f"{time.strftime('%Y%m%dT%H%M%SZ', time.gmtime())}-{secrets.token_hex(4)}", "stages": {}}
    private_out.write_json(out / NAME, run)
    return run


def load(out: Path) -> dict | None:
    try:
        run = json.loads((out / NAME).read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return None
    ok = isinstance(run, dict) and isinstance(run.get("run"), str) and isinstance(run.get("stages"), dict)
    return run if ok else None


def join(out: Path) -> dict:
    """The run tier 3 belongs to: the current one while it has tier 2 and no tier 3, else a new one."""
    run = load(out)
    if run and TIER2 in run["stages"] and TIER3 not in run["stages"]:
        return run
    return start(out)


def _sha256(path: Path) -> str:
    with path.open("rb") as fh:
        return hashlib.file_digest(fh, "sha256").hexdigest()


def complete(out: Path, run: dict, stage: str, *inputs: str) -> None:
    """Records that a stage finished, with a digest of each file a report reads from it."""
    run["stages"][stage] = {name: _sha256(out / name) for name in inputs}
    private_out.write_json(out / NAME, run)


def verified(out: Path, needed: dict[str, str]) -> dict[str, Path]:
    """stage -> path for each needed stage -> input name, all written by the completed stages of one run."""
    run = load(out)
    if run is None:
        raise RunRefused(f"{out / NAME} is missing or unreadable; run all, or tier2 then tier3, first")
    found: dict[str, Path] = {}
    for stage, name in needed.items():
        files = run["stages"].get(stage)
        if files is None:
            raise RunRefused(f"run {run['run']}: {stage} did not complete")
        path = out / name
        if not path.is_file() or files.get(name) != _sha256(path):
            raise RunRefused(f"run {run['run']}: {name} is missing or is not the file {stage} wrote")
        found[stage] = path
    return found
