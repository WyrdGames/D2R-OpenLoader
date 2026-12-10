"""Loader-parity tiers 2 and 3: one CLI over the worker, patchdiff, case sources, diffcall and the report.

    run_parity.py tier2  [--config C] --out DIR
    run_parity.py tier3  [--config C] --out DIR [--wave W1..W4] [--jobs N]
    run_parity.py report [--config C] --out DIR [--l20-run RUN]
    run_parity.py all    [--config C] --out DIR [--wave W] [--jobs N] [--l20-run RUN]

--l20-run imports a run recorded through the real launcher (l20_replay, l20_imgdiff) into <out>/recorded/ and reports
it as its own headline; either of its files may be absent.

The config is JSON (PROTOCOL.md "Config"); --config falls back to OL_PARITY_CONFIG. Every input it names is private, so
when the config or a required input is absent the command prints one line naming it and exits 77 (ctest skip).
Exit: 0 ok, 2 usage, input, worker protocol or patchdiff error, 3 the reference core's tier 2 run is missing, partial
or its prepare/initialize did not return ok (checked by tier2 and all before patchdiff), 77 private inputs absent.
"""

from __future__ import annotations

import argparse
import json
import os
import sys
from pathlib import Path

import parity_schema
from diffcall import WorkerProtocolError
from patchdiff import PatchdiffError

REPO = Path(__file__).resolve().parents[2]
CONFIG_ENV = "OL_PARITY_CONFIG"
WAVES = ("W1", "W2", "W3", "W4")
SYNTH_WAVES = ("W1", "W2", "W4")
TRACE_WAVE = "W3"

EXIT_OK = 0
EXIT_INPUT = 2
EXIT_GATE = 3
EXIT_SKIP = 77

IMAGE_MODE_NA = "not reproducible outside the reference loader (by design, authenticated)"


class Skip(Exception):
    """A private input is absent: exit 77 with one line."""


class InputError(Exception):
    """Usage or unusable input: exit 2."""


class GateFailed(Exception):
    """The reference core's prepare or initialize did not return ok: exit 3."""


def load_config(path: str | None) -> dict:
    """Reads and checks the config; private paths that do not exist raise Skip naming them."""
    raw = path or os.environ.get(CONFIG_ENV)
    if not raw:
        raise Skip(f"{CONFIG_ENV} is unset and no --config was given")
    cfg_path = Path(raw)
    if not cfg_path.is_file():
        raise Skip(f"config {cfg_path} does not exist")
    try:
        cfg = json.loads(cfg_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        raise InputError(f"config {cfg_path}: {exc}") from exc
    if not isinstance(cfg, dict) or cfg.get("v") != 1:
        raise InputError(f"config {cfg_path}: expected an object with \"v\": 1")
    for key in ("wine", "reference", "cores", "sigtable", "coverage"):
        if key not in cfg:
            raise InputError(f"config {cfg_path}: missing \"{key}\"")
    cores = cfg["cores"]
    if not isinstance(cores, dict) or cfg["reference"] not in cores:
        raise InputError(f"config {cfg_path}: \"reference\" must name an entry of \"cores\"")
    for label, core in cores.items():
        for key in ("stage", "driver", "core", "mode"):
            if key not in core:
                raise InputError(f"config {cfg_path}: cores.{label} missing \"{key}\"")
        if core["mode"] not in parity_schema.MODES:
            raise InputError(f"config {cfg_path}: cores.{label}.mode must be one of {parity_schema.MODES}")
        _require(Path(core["stage"]), f"cores.{label}.stage")
    if any(c["mode"] == "image" for c in cores.values()):
        image = cfg.get("image") or {}
        if any(k not in image for k in ("path", "sha256", "import_name")) or "game_dir" not in cfg:
            raise InputError(f"config {cfg_path}: image mode needs image.path, image.sha256, image.import_name and game_dir")
        _require(Path(image["path"]), "image.path")
        _require(Path(cfg["game_dir"]), "game_dir")
    _require(Path(cfg["sigtable"]), "sigtable")
    _require(Path(cfg["coverage"]), "coverage")
    return cfg


def _require(path: Path, what: str) -> None:
    if not path.exists():
        raise Skip(f"{what} {path} does not exist")


def _optional(cfg: dict, key: str) -> Path | None:
    raw = cfg.get(key)
    return Path(raw) if raw and Path(raw).exists() else None


def check_out_dir(out: Path) -> Path:
    out = out.resolve()
    if out == REPO or REPO in out.parents:
        raise InputError(f"--out {out} lies inside the repository; parity output is private")
    out.mkdir(parents=True, exist_ok=True)
    return out


def load_sigtable(path: Path) -> dict:
    """The sigtable JSON as is: {"ordinals": {"<ord>": {"args": [{"kind": ...}], "ret": ..., "sret": ..., "variadic": ...}}}."""
    sig = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(sig, dict) or not isinstance(sig.get("ordinals"), dict):
        raise InputError(f"sigtable {path}: expected an object with \"ordinals\"")
    return sig


def load_coverage(path: Path) -> dict[int, dict]:
    """Coverage TSV (header row may start with '#'): ordinal, name, group, area, class (a/b/c/d), further columns kept by header name."""
    rows: dict[int, dict] = {}
    header: list[str] | None = None
    for line in path.read_text(encoding="utf-8").splitlines():
        if not line.strip():
            continue
        cols = line.lstrip("#").strip().split("\t") if line.startswith("#") else line.split("\t")
        if header is None and cols and cols[0] == "ordinal":
            header = cols
            continue
        if line.startswith("#"):
            continue
        if len(cols) < 5:
            raise InputError(f"coverage {path}: expected at least 5 columns: {line!r}")
        names = header or ["ordinal", "name", "group", "area", "class"]
        row = {names[i]: cols[i] for i in range(min(len(names), len(cols)))}
        try:
            ordinal = int(cols[0])
        except ValueError as exc:
            raise InputError(f"coverage {path}: bad ordinal {cols[0]!r}") from exc
        row["ordinal"] = ordinal
        rows[ordinal] = row
    return rows


def load_deny(path: Path | None) -> dict[int, str]:
    """deny.txt: '<ordinal> <reason...>' per line, '#' starts a comment. Absent file: nothing denied."""
    denied: dict[int, str] = {}
    if path is None:
        return denied
    for line in path.read_text(encoding="utf-8").splitlines():
        text = line.split("#", 1)[0].strip()
        if not text:
            continue
        head, _, reason = text.partition(" ")
        try:
            denied[int(head, 0)] = reason.strip() or "denied"
        except ValueError as exc:
            raise InputError(f"deny {path}: bad ordinal {head!r}") from exc
    return denied


def write_jsonl(path: Path, records: list[dict]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("w", encoding="utf-8") as fh:
        for rec in records:
            fh.write(json.dumps(rec, separators=(",", ":"), sort_keys=False) + "\n")


def cmd_tier2(cfg: dict, out: Path) -> int:
    import diffcall
    import patchdiff

    image = Path(cfg["image"]["path"])
    worker_dirs = diffcall.run_tier2(cfg, out)
    check_gate(cfg, out)
    names = _optional(cfg, "names")
    na = {label: core.get("na_reason", "core-only") for label, core in cfg["cores"].items() if core["mode"] == "core-only"}
    sites = patchdiff.classify(worker_dirs, image, names, na)
    errs = parity_schema.validate_patchsites(sites)
    if errs:
        raise InputError("patchdiff produced an invalid patchsites.json: " + "; ".join(errs[:5]))
    (out / "patchsites.json").write_text(json.dumps(sites, indent=1) + "\n", encoding="utf-8")
    (out / "patchsites.md").write_text(patchdiff.render_markdown(sites), encoding="utf-8")
    return EXIT_OK


def check_gate(cfg: dict, out: Path) -> None:
    ref = cfg["reference"]
    if cfg["cores"][ref]["mode"] != "image":
        return
    worker_json = out / "workers" / ref / "worker.json"
    if not worker_json.is_file():
        raise GateFailed(f"{worker_json} was not written")
    try:
        worker = json.loads(worker_json.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        raise GateFailed(f"{worker_json}: {exc}") from exc
    if worker.get("partial"):
        raise GateFailed(f"reference {ref}: tier 2 worker stopped early (partial, exit {worker.get('exit')})")
    statuses = {p["phase"]: p["status"] for p in worker.get("phases", [])}
    bad = {ph: statuses.get(ph, "missing") for ph in ("prepare", "initialize") if statuses.get(ph) != "ok"}
    if bad:
        raise GateFailed(f"reference {ref}: " + ", ".join(f"{ph}={st}" for ph, st in bad.items()))


def cmd_tier3(cfg: dict, out: Path, wave: str | None, jobs: int | None) -> int:
    import cases_synth
    import cases_trace
    import diffcall

    sig = load_sigtable(Path(cfg["sigtable"]))
    coverage = load_coverage(Path(cfg["coverage"]))
    deny = set(load_deny(_optional(cfg, "deny")))
    waves = [wave] if wave else list(WAVES)
    cases: list[dict] = []
    trace_stats: dict[str, dict] = {}
    for w in waves:
        if w in SYNTH_WAVES:
            batch = cases_synth.generate(sig, coverage, deny, w, _optional(cfg, "overlays"))
            write_jsonl(out / "cases" / f"synthetic-{w}.jsonl", batch)
            cases.extend(batch)
        elif w == TRACE_WAVE and _optional(cfg, "traces"):
            image = Path(cfg["image"]["path"])
            for run_dir in sorted(p for p in Path(cfg["traces"]).iterdir() if p.is_dir()):
                if not any((run_dir / n).is_file() for n in ("trace.jsonl", "trace.jsonl.zst")):
                    continue
                batch, stats = cases_trace.from_run(run_dir, sig, coverage, deny, image)
                write_jsonl(out / "cases" / f"trace-{run_dir.name}.jsonl", batch)
                trace_stats[run_dir.name] = stats
                cases.extend(batch)
    for case in cases:
        errs = parity_schema.validate_case(case)
        if errs:
            raise InputError(f"invalid case {case.get('case')!r}: " + "; ".join(errs[:5]))
    if trace_stats:
        (out / "cases" / "trace-stats.json").write_text(json.dumps(trace_stats, indent=1) + "\n", encoding="utf-8")
    default_jobs = min(16, max(1, (os.cpu_count() or 2) // 2))
    diffcall.run(cases, cfg, out, jobs or default_jobs)
    return EXIT_OK


def import_l20(cfg: dict, out: Path, run: Path) -> dict:
    """Imports a recorded real-launcher run into <out>/recorded/; either input may be absent. Returns the build's
    recorded argument."""
    import l20_imgdiff
    import l20_replay

    if not run.is_dir():
        raise InputError(f"--l20-run {run} is not a directory")
    dest = out / "recorded"
    ref_core = cfg["cores"][cfg["reference"]]
    ref = l20_replay.recorded_label(cfg["reference"])
    got: dict = {"calls": None, "patchsites": None, "meta": None}
    if l20_replay.results_path(run).is_file():
        try:
            rows, meta = l20_replay.convert(run, ref, load_coverage(Path(cfg["coverage"])))
        except l20_replay.ImportError_ as exc:
            raise InputError(f"recorded replay: {exc}") from exc
        got["calls"] = dest / "calls.jsonl"
        got["meta"] = meta
        l20_replay.write(rows, meta, got["calls"])
    diff = run / l20_imgdiff.DIFF_NAME
    if diff.is_file():
        ours_sites = out / "patchsites.json"
        image = Path(cfg["image"]["path"]) if (cfg.get("image") or {}).get("path") else None
        try:
            img = None
            if image is not None and image.is_file():
                import patchdiff
                img = patchdiff.load_image(image)
            sites = l20_imgdiff.convert(
                l20_imgdiff.load_diff(diff), ref, Path(ref_core["core"]).name,
                json.loads(ours_sites.read_text(encoding="utf-8")) if ours_sites.is_file() else None,
                img=img, source=str(diff))
        except l20_imgdiff.DiffError as exc:
            raise InputError(f"recorded image diff: {exc}") from exc
        dest.mkdir(parents=True, exist_ok=True)
        got["patchsites"] = dest / "patchsites.json"
        got["patchsites"].write_text(json.dumps(sites, indent=1) + "\n", encoding="utf-8")
    if got["calls"] is None and got["patchsites"] is None:
        print(f"run_parity: note: --l20-run {run} has neither replay results nor {l20_imgdiff.DIFF_NAME}")
    return got


def cmd_report(cfg: dict, out: Path, l20_run: Path | None = None) -> int:
    import parity_report

    sig = load_sigtable(Path(cfg["sigtable"]))
    patchsites = out / "patchsites.json"
    calls = out / "calls.jsonl"
    recorded = import_l20(cfg, out, l20_run) if l20_run else None
    ref_mode = cfg["cores"][cfg["reference"]]["mode"]
    parity, markdown = parity_report.build(
        Path(cfg["coverage"]),
        _optional(cfg, "surface"),
        patchsites if patchsites.is_file() else None,
        calls if calls.is_file() else None,
        sig,
        recorded=recorded,
        image_mode_na=(cfg["cores"][cfg["reference"]].get("image_mode_na") or IMAGE_MODE_NA) if ref_mode == "core-only" else None,
    )
    errs = parity_schema.validate_parity(parity)
    if errs:
        raise InputError("parity_report produced an invalid parity.json: " + "; ".join(errs[:5]))
    (out / "parity.json").write_text(json.dumps(parity, indent=1) + "\n", encoding="utf-8")
    (out / "REPORT.md").write_text(markdown, encoding="utf-8")
    if parity.get("recorded"):
        print(parity_report.recorded_line(parity["recorded"]["headline"]))
    print(parity_schema.headline_line(parity["headline"]))
    return EXIT_OK


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(prog="run_parity.py", description=__doc__.splitlines()[0])
    ap.add_argument("command", choices=("tier2", "tier3", "report", "all"))
    ap.add_argument("--config", help=f"config JSON (default: ${CONFIG_ENV})")
    ap.add_argument("--out", type=Path, help="output directory, outside the repository")
    ap.add_argument("--wave", choices=WAVES, help="tier 3 wave (default: all)")
    ap.add_argument("--jobs", type=int, help="workers per core (default: min(16, nproc/2))")
    ap.add_argument("--l20-run", type=Path,
                    help="recorded real-launcher run dir (replay/results.jsonl, image-at-init.diff.json) for report")
    args = ap.parse_args(argv)
    try:
        cfg = load_config(args.config)
        out_raw = args.out or (Path(cfg["out"]) if cfg.get("out") else None)
        if out_raw is None:
            raise InputError("--out is required when the config has no \"out\"")
        if args.jobs is not None and args.jobs < 1:
            raise InputError("--jobs must be at least 1")
        out = check_out_dir(out_raw)
        if args.command == "tier2":
            return cmd_tier2(cfg, out)
        if args.command == "tier3":
            return cmd_tier3(cfg, out, args.wave, args.jobs)
        if args.command == "report":
            return cmd_report(cfg, out, args.l20_run)
        cmd_tier2(cfg, out)
        cmd_tier3(cfg, out, args.wave, args.jobs)
        return cmd_report(cfg, out, args.l20_run)
    except Skip as exc:
        print(f"run_parity: skip: {exc}")
        return EXIT_SKIP
    except InputError as exc:
        print(f"run_parity: error: {exc}", file=sys.stderr)
        return EXIT_INPUT
    except GateFailed as exc:
        print(f"run_parity: E2E gate failed: {exc}", file=sys.stderr)
        return EXIT_GATE
    except NotImplementedError as exc:
        print(f"run_parity: error: not implemented yet: {exc}", file=sys.stderr)
        return EXIT_INPUT
    except (PatchdiffError, WorkerProtocolError, RuntimeError) as exc:
        print(f"run_parity: error: {type(exc).__name__}: {exc}", file=sys.stderr)
        return EXIT_INPUT


if __name__ == "__main__":
    sys.exit(main())
