"""<out>/run.json ties the outputs in a directory to one run of one set of binaries, so a report reads only that."""

from __future__ import annotations

import hashlib
import json
import secrets
import time
from pathlib import Path

import private_out
from diffcall import WORKER_EXE

NAME = "run.json"
TIER2 = "tier2"
TIER3 = "tier3"
REPORT_OUTPUTS = ("parity.json", "REPORT.md", "recorded/calls.jsonl", "recorded/calls.meta.json",
                  "recorded/patchsites.json")
STAGE_OUTPUTS = ("patchsites.json", "patchsites.md", "calls.jsonl")
CREATED_IN = ("cases", "workers", "workers-t3")


class RunRefused(Exception):
    """The outputs in a directory are not from one completed run of the configured binaries."""


def clear_report(out: Path) -> None:
    for name in REPORT_OUTPUTS:
        private_out.remove(out / name)


def identity(cfg: dict) -> dict:
    """What a run measures: the roles, and every binary in each stage plus the game image by role, path and SHA-256."""
    files: dict[str, Path] = {}
    for label, core in cfg["cores"].items():
        stage = Path(core["stage"])
        named = {"worker": stage / WORKER_EXE, "core": stage / core["core"]}
        if core["driver"] != "handoff":
            named["driver"] = stage / core["driver"]
        used = set(named.values())
        named.update({f"library.{p.name}": p for p in stage.iterdir()
                      if p.suffix.lower() in (".dll", ".exe") and p.is_file() and p not in used})
        files.update({f"cores.{label}.{role}": path for role, path in named.items()})
    image = (cfg.get("image") or {}).get("path")
    if image and Path(image).is_file():
        files["image"] = Path(image)
    return {"reference": cfg["reference"],
            "cores": {label: {k: core.get(k) for k in ("mode", "driver", "driver_config")}
                      for label, core in cfg["cores"].items()},
            "files": {role: {"path": str(path), "sha256": _sha256(path)} for role, path in files.items()}}


def _check(run: dict, cfg: dict) -> None:
    now, was = identity(cfg), run.get("identity")
    if was == now:
        return
    was = was if isinstance(was, dict) else {}
    changed = ["reference"] if was.get("reference") != now["reference"] else []
    for section, prefix in (("cores", "cores."), ("files", "")):
        old, new = was.get(section) or {}, now[section]
        changed += [prefix + key for key in sorted(old.keys() | new.keys()) if old.get(key) != new.get(key)]
    raise RunRefused(f"run {run['run']} was made with a different {', '.join(changed)}; start a new one with all or tier2")


def start(out: Path, cfg: dict) -> dict:
    """A new run: every earlier output goes before anything is produced."""
    made_from = identity(cfg)
    _remove_created(out, load(out))
    private_out.remove(out / NAME)
    clear_report(out)
    for name in STAGE_OUTPUTS:
        private_out.remove(out / name)
    run = {"v": 1, "run": f"{time.strftime('%Y%m%dT%H%M%SZ', time.gmtime())}-{secrets.token_hex(4)}", "identity": made_from,
           "created": [], "stages": {}}
    private_out.write_json(out / NAME, run)
    return run


def _remove_created(out: Path, run: dict | None) -> None:
    """Removes exactly what an earlier run recorded creating; nothing is found by name or pattern."""
    for entry in run["created"] if run else ():
        parent, _, name = str(entry).partition("/")
        if parent not in CREATED_IN:
            raise private_out.OutputRefused(f"{out / NAME} lists {entry!r}, which no run creates")
        delete = private_out.remove if parent == "cases" else private_out.remove_tree
        delete(private_out.join(out / parent, name))


def _record(out: Path, run: dict, entry: str) -> None:
    if entry not in run["created"]:
        run["created"].append(entry)
        private_out.write_json(out / NAME, run)


def new_worker_dir(out: Path, run: dict, parent: str) -> Path:
    """A fresh worker directory under out/parent, recorded so that the next run removes it."""
    path = private_out.new_dir(out / parent)
    _record(out, run, f"{parent}/{path.name}")
    return path


def case_file(out: Path, run: dict, name: str) -> Path:
    _record(out, run, f"cases/{name}")
    return out / "cases" / name


def load(out: Path) -> dict | None:
    try:
        run = json.loads((out / NAME).read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return None
    shape = {"run": str, "created": list, "stages": dict}
    ok = isinstance(run, dict) and all(isinstance(run.get(k), t) for k, t in shape.items())
    return run if ok else None


def join(out: Path, cfg: dict) -> dict:
    """The run tier 3 belongs to: the current one while it has tier 2 and no tier 3, else a new one."""
    run = load(out)
    if run and TIER2 in run["stages"] and TIER3 not in run["stages"]:
        _check(run, cfg)
        return run
    return start(out, cfg)


def _sha256(path: Path) -> str:
    with path.open("rb") as fh:
        return hashlib.file_digest(fh, "sha256").hexdigest()


def complete(out: Path, run: dict, cfg: dict, stage: str, *inputs: str) -> None:
    """Records that a stage finished, with a digest of each file a report reads from it."""
    _check(run, cfg)
    run["stages"][stage] = {name: _sha256(out / name) for name in inputs}
    private_out.write_json(out / NAME, run)


def verified(out: Path, cfg: dict, needed: dict[str, str]) -> dict[str, Path]:
    """stage -> path for each needed stage -> input name, all written by one run of the configured binaries."""
    run = load(out)
    if run is None:
        raise RunRefused(f"{out / NAME} is missing or unreadable; run all, or tier2 then tier3, first")
    _check(run, cfg)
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
