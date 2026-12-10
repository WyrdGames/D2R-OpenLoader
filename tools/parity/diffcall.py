"""Worker spawning, tier 3 batching and per-case comparison (lane F, SPEC §5.1-5.4).

Workers are launched from the config: argv = cfg["wine"] + [<stage>/ol_parity_worker.exe, ...flags per PROTOCOL.md],
with --import-name from cfg["image"]["import_name"] in image mode,
env = os.environ + cfg["env"], cwd = the core's stage dir. Every worker speaks the stdin/stdout protocol in PROTOCOL.md.
Host paths passed to a worker are native drive paths on Windows and Wine Z: drive paths elsewhere.
Each tier run's workers write into a new directory, so no earlier run's files are read as the current one's.
"""

from __future__ import annotations

import json
import os
import queue
import re
import subprocess
import threading
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
from pathlib import Path, PurePath
from typing import IO

import compare as cmp
import parity_schema as ps
import private_out

WORKER_EXE = "ol_parity_worker.exe"
TIER2_TIMEOUT_S = 600.0
READY_TIMEOUT_S = 300.0
CALL_TIMEOUT_S = 60.0
EXIT_WAIT_S = 10.0


class WorkerProtocolError(RuntimeError):
    """A worker wrote a line that is not valid per PROTOCOL.md."""


def windows_path(path: PurePath) -> str:
    """An absolute host path as a Windows worker takes it."""
    return str(path) if path.drive else "Z:" + str(path).replace("/", "\\")


def winpath(path: Path | str) -> str:
    return windows_path(Path(path).resolve())


def worker_command(cfg: dict, label: str, out_dir: Path, serve: bool) -> tuple[list[str], dict[str, str], Path]:
    """(argv, env, cwd) for one worker of `label`."""
    core = cfg["cores"][label]
    stage = Path(core["stage"])
    argv = list(cfg["wine"]) + [str(stage / WORKER_EXE), "--label", label, "--driver", core["driver"],
                                "--core", core["core"]]
    if core.get("driver_config"):
        argv += ["--driver-config", core["driver_config"]]
    if core["mode"] == "image":
        image = cfg["image"]
        argv += ["--image", winpath(image["path"]), "--image-sha256", image["sha256"],
                 "--import-name", image["import_name"]]
    else:
        argv += ["--core-only"]
    argv += ["--game-dir", winpath(cfg.get("game_dir") or stage)]
    if cfg.get("game_path"):
        argv += ["--game-path", cfg["game_path"]]
    argv += ["--out", winpath(out_dir)]
    if serve:
        argv += ["--serve", "--no-tier2-files"]
    env = dict(os.environ)
    env.update({k: str(v) for k, v in (cfg.get("env") or {}).items()})
    return argv, env, stage


def _labels(cfg: dict) -> list[str]:
    ref = cfg["reference"]
    return [ref] + [label for label in cfg["cores"] if label != ref]


@dataclass
class Tier2Run:
    """One tier 2 run: label -> worker dir for each worker that wrote worker.json, and every worker's exit."""

    dirs: dict[str, Path]
    exits: dict[str, int | str]


def run_tier2(cfg: dict, out: Path) -> Tier2Run:
    """Run one worker per image-mode core without --serve, in parallel, into out/workers/<new run>/<label>/.

    The reference label comes first. Core-only labels are not run here. A non-reference worker that writes no
    worker.json raises RuntimeError naming its label and exit; the reference is judged by run_parity.check_gate.
    """
    labels = [label for label in _labels(cfg) if cfg["cores"][label]["mode"] == "image"]
    root = private_out.new_dir(out / "workers")

    def one(label: str) -> tuple[str, Path, int | str]:
        wdir = private_out.make_dir(private_out.join(root, label))
        argv, env, cwd = worker_command(cfg, label, wdir, serve=False)
        with private_out.new_log(wdir / "stdout.log") as so, private_out.new_log(wdir / "stderr.log") as se:
            try:
                code: int | str = subprocess.run(argv, env=env, cwd=cwd, stdin=subprocess.DEVNULL, stdout=so,
                                                 stderr=se, timeout=TIER2_TIMEOUT_S).returncode
            except subprocess.TimeoutExpired:
                code = f"killed after {TIER2_TIMEOUT_S:.0f} s"
        return label, wdir, code

    with ThreadPoolExecutor(max_workers=max(1, len(labels))) as pool:
        done = list(pool.map(one, labels))
    result = Tier2Run({}, {})
    for label, wdir, code in done:
        result.exits[label] = code
        if (wdir / "worker.json").is_file():
            result.dirs[label] = wdir
        elif label != cfg["reference"]:
            raise RuntimeError(f"tier 2 worker {label} wrote no worker.json (exit {code})")
    return result


def load_allow(path: str | Path) -> set[int]:
    """An allow file: one ordinal per line, then an optional reason; '#' starts a comment."""
    allowed: set[int] = set()
    for line in Path(path).read_text(encoding="utf-8").splitlines():
        text = line.split("#", 1)[0].strip()
        if text:
            allowed.add(int(text.split()[0], 0))
    return allowed


def batches(cases: list[dict]) -> dict[str, list[dict]]:
    """Cases grouped by batch in first-seen order, each batch's preludes first, otherwise in list order."""
    grouped: dict[str, list[dict]] = {}
    seen: set[str] = set()
    for case in cases:
        if case["case"] in seen:
            raise ValueError(f"duplicate case id {case['case']!r}")
        seen.add(case["case"])
        grouped.setdefault(case["batch"], []).append(case)
    return {b: [c for c in cs if c["prelude"]] + [c for c in cs if not c["prelude"]] for b, cs in grouped.items()}


def _slug(text: str) -> str:
    return re.sub(r"[^A-Za-z0-9._-]+", "_", text)


def _died(case: dict, label: str, status: str, code: int | None) -> dict:
    rec = {"k": "result", "case": case["case"], "label": label, "status": status, "ms": 0, "died": True}
    if status == "exception":
        rec["exc"] = {"code": f"{(code if code is not None else 0) & 0xffffffff:#x}", "space": "other", "rva": None}
    return rec


class _Worker:
    """One --serve worker process with a reader thread feeding its stdout lines into a queue."""

    def __init__(self, argv: list[str], env: dict[str, str], cwd: Path, stderr: IO[bytes]):
        self.proc = subprocess.Popen(argv, env=env, cwd=cwd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                     stderr=stderr)
        self.lines: queue.Queue[bytes | None] = queue.Queue()
        threading.Thread(target=self._read, daemon=True).start()

    def _read(self) -> None:
        assert self.proc.stdout is not None
        with self.proc.stdout:
            for line in self.proc.stdout:
                self.lines.put(line)
        self.lines.put(None)

    def recv(self, timeout: float) -> dict | None | str:
        """The next JSON line, None at EOF, or "timeout"."""
        while True:
            try:
                line = self.lines.get(timeout=timeout)
            except queue.Empty:
                return "timeout"
            if line is None:
                return None
            if line.strip():
                try:
                    return json.loads(line)
                except json.JSONDecodeError as exc:
                    raise WorkerProtocolError(f"worker wrote non-JSON line {line[:120]!r}") from exc

    def send(self, case: dict) -> bool:
        try:
            assert self.proc.stdin is not None
            self.proc.stdin.write((json.dumps(case, separators=(",", ":")) + "\n").encode())
            self.proc.stdin.flush()
            return True
        except (BrokenPipeError, OSError):
            return False

    def close(self, kill: bool = False) -> int | None:
        if kill:
            self.proc.kill()
        try:
            if self.proc.stdin:
                self.proc.stdin.close()
        except OSError:
            pass
        try:
            code = self.proc.wait(timeout=EXIT_WAIT_S)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            code = self.proc.wait()
        return code


class _BatchRun:
    """Runs one batch's cases on fresh workers of one label, respawning and replaying preludes after a death."""

    def __init__(self, cfg: dict, label: str, batch: str, cases: list[dict], root: Path):
        self.cfg, self.label, self.cases = cfg, label, cases
        self.wdir = private_out.join(root, label, _slug(batch))
        self.results: dict[str, dict] = {}
        self.na: dict[str, str] = {}
        self.broken: dict[str, tuple[str, str]] = {}
        self.spawns = 0
        self.stderr: IO[bytes] | None = None

    def _check(self, rec: dict, case: dict | None) -> dict:
        errs = ps.validate_worker_line(rec)
        if errs:
            raise WorkerProtocolError(f"{self.label}: invalid worker line: {'; '.join(errs[:3])}")
        if case is not None and (rec["k"] != "result" or rec["case"] != case["case"] or rec["label"] != self.label):
            raise WorkerProtocolError(f"{self.label}: expected the result of {case['case']!r}, got {rec}")
        return rec

    def _spawn(self) -> tuple[_Worker | None, str | None]:
        argv, env, cwd = worker_command(self.cfg, self.label, self.wdir, serve=True)
        self.spawns += 1
        w = _Worker(argv, env, cwd, self.stderr)
        first = w.recv(READY_TIMEOUT_S)
        if isinstance(first, dict) and first.get("k") == "ready":
            self._check(first, None)
            return w, None
        code = w.close(kill=first == "timeout")
        if isinstance(first, dict) and first.get("k") == "fatal":
            self._check(first, None)
            return None, f"{self.label} worker fatal exit {first['exit']}: {first['why']}"
        if first == "timeout":
            return None, f"{self.label} worker not ready after {READY_TIMEOUT_S:.0f} s"
        if isinstance(first, dict):
            raise WorkerProtocolError(f"{self.label}: expected ready or fatal first, got {first}")
        return None, f"{self.label} worker exited {code} before ready"

    def _call(self, w: _Worker, case: dict) -> tuple[dict, bool]:
        """(result, worker still alive)."""
        if not w.send(case):
            return _died(case, self.label, "exception", w.close()), False
        rec = w.recv(CALL_TIMEOUT_S)
        if rec == "timeout":
            w.close(kill=True)
            return _died(case, self.label, "timeout", None), False
        if rec is None:
            return _died(case, self.label, "exception", w.close()), False
        rec = self._check(rec, case)
        if rec["status"] == "timeout":
            w.close()
            return rec, False
        return rec, True

    def run(self) -> None:
        """Runs the batch; a WorkerProtocolError marks the case in flight crash and the rest unreplayable."""
        with private_out.new_log(self.wdir / "stderr.log") as self.stderr:
            self._run_cases()

    def _run_cases(self) -> None:
        preludes_done: list[dict] = []
        w: _Worker | None = None
        i, inflight = 0, False
        try:
            for i, case in enumerate(self.cases):
                inflight = False
                if w is None:
                    w, why = self._spawn()
                    for p in preludes_done if w else []:
                        _, alive = self._call(w, p)
                        if not alive:
                            w, why = None, f"{self.label} worker died replaying prelude {p['case']}"
                            break
                    if w is None:
                        for rest in self.cases[i:]:
                            self.na[rest["case"]] = why or "worker unavailable"
                        return
                inflight = True
                rec, alive = self._call(w, case)
                inflight = False
                self.results[case["case"]] = rec
                if case["prelude"]:
                    preludes_done.append(case)
                if not alive:
                    w = None
        except WorkerProtocolError as exc:
            if w is not None:
                w.close(kill=True)
                w = None
            why = str(exc)
            for j, rest in enumerate(self.cases[i:]):
                if j == 0 and inflight:
                    self.broken[rest["case"]] = ("crash", why)
                else:
                    self.broken[rest["case"]] = ("unreplayable", f"batch abandoned: {why}")
        finally:
            if w is not None:
                w.close()


def _tier2_volatile(out: Path) -> frozenset[int]:
    """Volatile pages of the tier 2 run behind out/patchsites.json, where present."""
    path = out / "patchsites.json"
    if not path.is_file():
        return frozenset()
    by_label = json.loads(path.read_text(encoding="utf-8"))["volatile_pages"]
    return frozenset(int(p, 16) for pages in by_label.values() for p in pages)


def _load_sig(cfg: dict) -> dict:
    path = cfg.get("sigtable")
    if not path or not Path(path).is_file():
        return {}
    return json.loads(Path(path).read_text(encoding="utf-8")).get("ordinals") or {}


def run(cases: list[dict], cfg: dict, out: Path, jobs: int) -> Path:
    """Run every case on every core and write out/calls.jsonl; returns its path.

    cases: case records (parity_schema.validate_case), grouped into batches by case["batch"] in list order, with each
        batch's prelude cases first. Each batch runs on a fresh --serve worker per core; jobs bounds workers per core.
        A core-only core only runs ordinals in its "allow" file; every other case is n/a for it with cfg's na_reason.
        After a timeout (exit 66) or a closed stdout, the case is marked and a new worker replays the batch's preludes.
        A "bad_case" result is recorded and the worker carries on. A WorkerProtocolError abandons only that label's
        batch: the case in flight is crash, the rest unreplayable; a broken reference makes them unreplayable for all.
    Each calls.jsonl line is one parity_schema.validate_call record built with compare.compare.
    """
    if jobs < 1:
        raise ValueError("jobs must be at least 1")
    grouped = batches(cases)
    labels = _labels(cfg)
    ref = cfg["reference"]
    skipped: dict[str, dict[str, str]] = {label: {} for label in labels}
    runs: list[_BatchRun] = []
    root = private_out.new_dir(out / "workers-t3")
    for label in labels:
        core = cfg["cores"][label]
        allow = load_allow(core["allow"]) if core["mode"] == "core-only" and core.get("allow") else None
        reason = core.get("na_reason") or "not on this core's allow list"
        core_only = core["mode"] == "core-only"
        for batch, bcases in grouped.items():
            send = [c for c in bcases if not core_only or (allow is not None and c["ord"] in allow)]
            sent = {c["case"] for c in send}
            for c in bcases:
                if c["case"] not in sent:
                    skipped[label][c["case"]] = reason
            if send:
                runs.append(_BatchRun(cfg, label, batch, send, root))

    pools = {label: ThreadPoolExecutor(max_workers=jobs) for label in labels}
    try:
        futures = [pools[r.label].submit(r.run) for r in runs]
        for f in futures:
            f.result()
    finally:
        for pool in pools.values():
            pool.shutdown(wait=True)

    results: dict[str, dict[str, dict]] = {label: {} for label in labels}
    broken: dict[str, dict[str, tuple[str, str]]] = {label: {} for label in labels}
    for r in runs:
        results[r.label].update(r.results)
        skipped[r.label].update(r.na)
        broken[r.label].update(r.broken)
    volatile = _tier2_volatile(out)
    sig = _load_sig(cfg)
    path = out / "calls.jsonl"
    with private_out.replacing(path) as fh:
        for bcases in grouped.values():
            for case in bcases:
                cid = case["case"]
                per_label = {label: results[label].get(cid) for label in labels}
                call = cmp.compare(case, per_label, sig.get(str(case["ord"])), ref, volatile=volatile)
                for label, v in call["verdicts"].items():
                    if cid in broken[label]:
                        v["status"], v["detail"] = broken[label][cid]
                    elif v["status"] == "n/a" and per_label[label] is None and cid in skipped[label]:
                        v["detail"] = skipped[label][cid]
                if cid in broken[ref]:
                    call["reason"] = f"reference worker protocol error: {broken[ref][cid][1]}"
                    for v in call["verdicts"].values():
                        v["status"], v["detail"] = "unreplayable", call["reason"]
                elif per_label[ref] is None:
                    call["reason"] = skipped[ref].get(cid, "the reference did not run this case")
                errs = ps.validate_call(call)
                if errs:
                    raise WorkerProtocolError(f"invalid call record for {cid!r}: {'; '.join(errs[:3])}")
                fh.write(json.dumps(call, separators=(",", ":")) + "\n")
    return path
