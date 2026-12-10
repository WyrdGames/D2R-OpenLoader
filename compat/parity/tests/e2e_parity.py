"""End-to-end parity run on the fake image and the two fake cores (lane D).

Stages the worker, ol_tls_host and each fake core, builds the fake image with --make-image, writes an invented sigtable,
coverage TSV and config into a new temporary directory (kept on failure), runs tools/parity/run_parity.py all --wave W1, and asserts every worker file,
patch site, call verdict and ordinal rollup against the behaviour coded into fake_refcore.cpp and fake_ourscore.cpp.
Exit: 0 pass, 1 fail, 77 skip (no way to run Windows binaries here).
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
TOOLS = REPO / "tools" / "parity"
sys.path.insert(0, str(TOOLS))

import diffcall  # noqa: E402
import parity_schema  # noqa: E402

REF, OURS = "ref", "ours"
IMPORT_NAME = "fake_core.dll"
WORKER_EXE = "ol_parity_worker.exe"

# ordinal -> (name, area, class, sigtable entry or None for no typed signature)
ORDINALS = {
    1: ("Version", "plugin", "a", {"args": [], "ret": {"kind": "cstr", "max": 256}}),
    13: ("IsInGame", "plugin", "a", {"args": [], "ret": {"kind": "int", "size": 1}}),
    126: ("TextLocale", "boot", "d", {"args": [], "ret": {"kind": "int", "size": 4}}),
    127: ("AudioLocale", "boot", "c", {"args": [], "ret": {"kind": "int", "size": 4}}),
    2074: ("GetCommandLineW", "boot", "a", {"args": [], "ret": {"kind": "wstr", "max": 512}}),
    1202: ("GetNamespacedStringById", "strings", "a", None),
}

# The rest of cases_synth's W1 plan: in the sigtable (the plan requires it) but denied, since the fakes do not export them.
DENIED = (2, 3, 7, 220, 221, 222, 1344, 2073)

# 1 differs only in its heap string, 13 only in a bulk image write ours makes during the call.
EXPECT_CALLS = {1: "differ", 2074: "match", 13: "differ", 127: "differ", 126: "unimplemented"}
EXPECT_DETAIL = {1: "ret", 13: "image"}
EXPECT_ROLLUP = {1: "mismatch", 2074: "match", 13: "mismatch", 127: "missing", 126: "missing", 1202: "untested"}
EXPECT_HEADLINE = {"match": 1, "mismatch": 2, "missing": 2, "untested": 1, "tested": 5}
EXPECT_PCT = 20.0

# site name (fake_core.h) -> (family, kind, verdict, ref target, ours target); a target of ... is checked for presence only.
CORE = "core"
EXPECT_SITES = {
    "hook_a": ("code", "inline_hook", "match", {"space": CORE, "ord": 1}, {"space": CORE, "ord": 1}),
    "hook_b": ("code", "inline_hook", "ref_only", {"space": CORE, "ord": 1202}, None),
    "mid_c": ("code", "inline_hook_mid", "differ", {"space": "alloc"}, {"space": CORE, "ord": 13}),
    "ret_d": ("code", "ret_patch", "match", ..., ...),
    "nop_e": ("code", "nop_patch", "ref_only", ..., None),
    "code_f": ("code", "code_patch", "ours_only", None, ...),
    "iat_g": ("slot", "iat", "match", {"space": CORE, "ord": 1}, {"space": CORE, "ord": 1}),
    "vt_h": ("slot", "vtable", "match", {"space": CORE, "ord": 13}, {"space": CORE, "ord": 13}),
    "fn_i": ("slot", "fnptr", "differ", {"space": "alloc"}, {"space": CORE, "ord": 1}),
    "dp_j": ("slot", "data_ptr", "ref_only", {"space": CORE}, None),
    "data_k": ("slot", "data", "match", ..., ...),
    "init_l": ("slot", "data", "ref_only", ..., None),
}
INIT_SITES = {"init_l"}


class Failed(Exception):
    pass


def check(cond: bool, msg: str) -> None:
    if not cond:
        raise Failed(msg)


def wine_argv(raw: str) -> list[str]:
    return [p for p in raw.replace(";", " ").split() if p]


def read_fix_table(image: Path) -> dict[str, int]:
    """The .olfx site table make_fake_image writes (fake::FixEntry: char[12] name, uint32 rva)."""
    pe = image.read_bytes()
    nt = struct.unpack_from("<I", pe, 0x3C)[0]
    nsec, opt_size = struct.unpack_from("<H", pe, nt + 6)[0], struct.unpack_from("<H", pe, nt + 20)[0]
    table = nt + 24 + opt_size
    for i in range(nsec):
        name, _vsize, _va, _rsize, raw = struct.unpack_from("<8sIIII", pe, table + 40 * i)
        if name.rstrip(b"\0") != b".olfx":
            continue
        sites, off = {}, raw
        while pe[off]:
            key, rva = struct.unpack_from("<12sI", pe, off)
            sites[key.split(b"\0", 1)[0].decode()] = rva
            off += 16
        return sites
    raise Failed(f"{image}: no .olfx section")


def stage(args: argparse.Namespace, work: Path) -> dict:
    (work / "game").mkdir()
    image = work / "fake_image.pe"
    subprocess.run([*wine_argv(args.wine), str(args.make_image), str(image)], check=True, timeout=60)
    cores = {}
    for label, dll in ((REF, args.refcore), (OURS, args.ourscore)):
        d = work / "stage" / label
        d.mkdir(parents=True)
        shutil.copy2(args.worker, d / WORKER_EXE)
        shutil.copy2(args.tls_host, d / args.tls_host.name)
        shutil.copy2(dll, d / dll.name)
        cores[label] = {"stage": str(d), "driver": "handoff", "core": dll.name, "mode": "image"}

    sig = {"v": 1, "ordinals": {str(o): {**s, "name": n, "sret": False, "variadic": False}
                                for o, (n, _a, _c, s) in ORDINALS.items() if s is not None}}
    for o in DENIED:
        sig["ordinals"][str(o)] = {"args": [], "ret": {"kind": "void"}, "name": f"Denied{o}", "sret": False, "variadic": False}
    (work / "sigtable.json").write_text(json.dumps(sig, indent=1) + "\n", encoding="utf-8")
    rows = ["# ordinal\tname\tgroup\tarea\tclass"]
    rows += [f"{o}\t{n}\tfake\t{a}\t{c}" for o, (n, a, c, _s) in sorted(ORDINALS.items())]
    (work / "coverage-ordinals.tsv").write_text("\n".join(rows) + "\n", encoding="utf-8")
    (work / "deny.txt").write_text("".join(f"{o} not exported by the fake cores\n" for o in DENIED), encoding="utf-8")

    cfg = {
        "v": 1, "wine": wine_argv(args.wine), "env": {},
        "image": {"path": str(image), "sha256": hashlib.sha256(image.read_bytes()).hexdigest(), "import_name": IMPORT_NAME},
        "game_dir": str(work / "game"), "game_path": "C:\\fake\\game.exe",
        "reference": REF, "cores": cores,
        "sigtable": str(work / "sigtable.json"), "coverage": str(work / "coverage-ordinals.tsv"),
        "deny": str(work / "deny.txt"),
        "out": str(work / "out"),
    }
    (work / "config.json").write_text(json.dumps(cfg, indent=1) + "\n", encoding="utf-8")
    return cfg


def read_jsonl(path: Path) -> list[dict]:
    return [json.loads(line) for line in path.read_text(encoding="utf-8").splitlines() if line.strip()]


def validated(path: Path, validate) -> dict:
    check(path.is_file(), f"{path} was not written")
    obj = json.loads(path.read_text(encoding="utf-8"))
    errs = validate(obj)
    check(not errs, f"{path}: " + "; ".join(errs[:5]))
    return obj


def check_workers(out: Path, fix: dict[str, int]) -> None:
    runs = list((out / "workers").iterdir())
    check(len(runs) == 1, f"expected one tier 2 run, got {[r.name for r in runs]}")
    workers = runs[0]
    for label in (REF, OURS):
        d = workers / label
        worker = validated(d / "worker.json", parity_schema.validate_worker)
        phases = {p["phase"]: p for p in worker["phases"]}
        check(list(phases) == list(parity_schema.PHASES), f"{label}: phases {list(phases)}")
        for name in ("load", "map", "prepare", "initialize", "settle"):
            check(phases[name]["status"] == "ok", f"{label}: {name} is {phases[name]['status']}")
        check(phases["host"]["status"] in ("ok", "skipped"), f"{label}: host is {phases['host']['status']}")
        for name in ("prepare", "initialize"):
            check(phases[name].get("ret") == "0x1", f"{label}: {name} returned {phases[name].get('ret')}")
        check(worker["volatile_pages"] == [], f"{label}: unexpected volatile pages {worker['volatile_pages']}")
        validated(d / "memmap.json", parity_schema.validate_memmap)
        for phase in parity_schema.DIFF_PHASES:
            for rec in read_jsonl(d / f"writes-{phase}.jsonl"):
                errs = parity_schema.validate_write_record(rec)
                check(not errs, f"{label} writes-{phase}: " + "; ".join(errs))
        check(not read_jsonl(d / "writes-host.jsonl"), f"{label}: the handoff host phase wrote to the image")

    ref_prep, ours_prep = (read_jsonl(workers / l / "writes-prepare.jsonl") for l in (REF, OURS))
    check(any(r["k"] == "protect" and r["old"] == "RX" and r["new"] == "RWX" for r in ref_prep),
          "ref: no RX->RWX protect record at prepare")
    check(not any(r["k"] == "protect" for r in ours_prep), "ours: unexpected protect record at prepare")
    for label, recs in ((REF, ref_prep), (OURS, ours_prep)):
        check(any(s["off"] == hex(fix["vt_h"]) and s["space"] == "core" and s["ord"] == 13
                  for r in recs if r["k"] == "write" for s in r["slots"]),
              f"{label}: writes-prepare has no core ordinal 13 slot at vt_h")
    check(read_jsonl(workers / REF / "writes-initialize.jsonl"), "ref: no image write at initialize")
    check(not read_jsonl(workers / OURS / "writes-initialize.jsonl"), "ours: image write at initialize")


def target_ok(got: dict | None, want) -> bool:
    if want is ...:
        return True
    return all(got and got.get(k) == v for k, v in want.items())


def check_sites(out: Path, fix: dict[str, int]) -> None:
    sites = validated(out / "patchsites.json", parity_schema.validate_patchsites)
    check(sites["labels"] == [REF, OURS], f"patchsites labels {sites['labels']}")
    by_key = {(int(s["site"], 16), s["family"]): s for s in sites["sites"]}
    expected = {(fix[name], fam): name for name, (fam, *_rest) in EXPECT_SITES.items()}
    check(set(by_key) == set(expected),
          f"site set differs: extra {sorted(hex(k[0]) for k in set(by_key) - set(expected))}, "
          f"missing {sorted(expected[k] for k in set(expected) - set(by_key))}")
    for key, name in expected.items():
        _fam, kind, verdict, ref_t, ours_t = EXPECT_SITES[name]
        s = by_key[key]
        check(s["kind"] == kind, f"{name}: kind {s['kind']}, want {kind}")
        check(s["verdict"] == verdict, f"{name}: verdict {s['verdict']}, want {verdict}")
        phase = "initialize" if name in INIT_SITES else "prepare"
        for label, want in ((REF, ref_t), (OURS, ours_t)):
            by = s["by"].get(label)
            if want is None:
                check(by is None, f"{name}: {label} should not patch it")
                continue
            check(by is not None and by["phase"] == phase, f"{name}: {label} by={by}, want phase {phase}")
            check(target_ok(by.get("target"), want), f"{name}: {label} target {by.get('target')}, want {want}")
    kinds = {s["kind"] for s in sites["sites"]}
    check(kinds == set(parity_schema.CODE_KINDS + parity_schema.SLOT_KINDS), f"kinds seen {sorted(kinds)}")
    verdicts = {s["verdict"] for s in sites["sites"]}
    check(verdicts == set(parity_schema.SITE_VERDICTS) - {"host_only", "inapplicable"}, f"verdicts seen {sorted(verdicts)}")


def check_calls(out: Path) -> None:
    calls = read_jsonl(out / "calls.jsonl")
    seen: dict[int, set[str]] = {}
    details: dict[int, list[str]] = {}
    for call in calls:
        errs = parity_schema.validate_call(call)
        check(not errs, f"calls.jsonl {call.get('case')}: " + "; ".join(errs))
        check(call["ref"] == REF and call["results"].get(REF) == "ok", f"{call['case']}: reference result {call['results']}")
        seen.setdefault(call["ord"], set()).add(call["verdicts"][OURS]["status"])
        details.setdefault(call["ord"], []).append(call["verdicts"][OURS].get("detail") or "")
    for ordinal, status in EXPECT_CALLS.items():
        check(seen.get(ordinal) == {status}, f"ordinal {ordinal}: ours verdicts {seen.get(ordinal)}, want {{{status!r}}}")
    for ordinal, word in EXPECT_DETAIL.items():
        check(all(word in d for d in details.get(ordinal, [""])),
              f"ordinal {ordinal}: ours detail {details.get(ordinal)} does not name {word!r}")
    check(set(seen) == set(EXPECT_CALLS), f"cases for unexpected ordinals {sorted(set(seen) - set(EXPECT_CALLS))}")


def check_report(out: Path, stdout: str) -> None:
    parity = validated(out / "parity.json", parity_schema.validate_parity)
    rollup = {r["ordinal"]: r["status"] for r in parity["ordinals"]}
    check(rollup == EXPECT_ROLLUP, f"rollup {rollup}, want {EXPECT_ROLLUP}")
    head = parity["headline"]
    check({k: head[k] for k in EXPECT_HEADLINE} == EXPECT_HEADLINE, f"headline {head}")
    check(head.get("pct") == EXPECT_PCT, f"headline pct {head.get('pct')}, want {EXPECT_PCT}")
    line = parity_schema.headline_line(head)
    check(line in stdout, f"run_parity did not print {line!r}")
    check((out / "REPORT.md").is_file() and (out / "patchsites.md").is_file(), "REPORT.md or patchsites.md missing")


def run_worker(cfg: dict, out: Path) -> subprocess.CompletedProcess:
    argv, env, cwd = diffcall.worker_command(cfg, REF, out, serve=False)
    argv[argv.index("--out") + 1] = diffcall.windows_path(out)  # unresolved: the worker must follow links itself
    return subprocess.run(argv, env=env, cwd=cwd, stdin=subprocess.DEVNULL, capture_output=True, timeout=60)


def check_worker_output(cfg: dict, work: Path) -> None:
    """The worker's own --out guard, on a synthetic work tree."""
    tree = work / "tree"
    (tree / ".git").mkdir(parents=True)
    (tree / "sub").mkdir()
    tracked = tree / "tracked.txt"
    tracked.write_bytes(b"tracked")
    before = sorted(tree.rglob("*"))

    def untouched(what: str) -> None:
        check(sorted(tree.rglob("*")) == before and tracked.read_bytes() == b"tracked", f"{what}: the work tree changed")

    def refused(out: Path, what: str) -> None:
        proc = run_worker(cfg, out)
        check(proc.returncode == 60 and b"inside the git work tree" in proc.stdout,
              f"{what}: exit {proc.returncode}, {proc.stdout[-300:]!r}")
        untouched(what)

    refused(tree / "out", "--out in a work tree")

    hard = work / "hardlinked"
    hard.mkdir()
    for name in ("worker.json", "writes-prepare.jsonl", "pagehash-prepare.bin"):
        os.link(tracked, hard / name)
    proc = run_worker(cfg, hard)
    check(proc.returncode == 0, f"hard-linked outputs: exit {proc.returncode}, {proc.stdout[-300:]!r}")
    untouched("hard-linked outputs")
    validated(hard / "worker.json", parity_schema.validate_worker)
    check(not list(hard.glob("*.tmp")), "temporary files left behind")

    links = work / "links"
    links.mkdir()
    try:
        (links / "dir").symlink_to(tree / "sub", target_is_directory=True)
    except OSError as exc:
        print(f"note: symlink cases not run: {exc}")
        return
    refused(links / "dir", "--out through a directory link")
    refused(links / "dir" / "new", "--out below a directory link")
    for name, target in (("file", tracked), ("dangling", tree / "not-yet")):
        (links / name).mkdir()
        (links / name / "worker.json").symlink_to(target)
    refused(links / "file", "worker.json linked into a work tree")
    run_worker(cfg, links / "dangling")  # Wine shows a dangling link as absent; it must be replaced, not followed
    untouched("dangling worker.json link")


def check_core_only_reference(cfg: dict, work: Path) -> None:
    """A reference without patch evidence keeps its role, and no site is attributed to either core."""
    cores = dict(cfg["cores"], **{REF: dict(cfg["cores"][REF], mode="core-only")})
    (work / "core-only.json").write_text(json.dumps(dict(cfg, cores=cores)), encoding="utf-8")
    out = work / "out-core-only"
    proc = subprocess.run([sys.executable, str(TOOLS / "run_parity.py"), "tier2", "--config", str(work / "core-only.json"),
                           "--out", str(out)], capture_output=True, text=True, timeout=120)
    check(proc.returncode == 0, f"tier2 with a core-only reference exited {proc.returncode}: {proc.stderr[-300:]}")
    sites = validated(out / "patchsites.json", parity_schema.validate_patchsites)
    check(sites["labels"] == [REF, OURS], f"core-only reference: labels {sites['labels']}")
    verdicts = {s["verdict"] for s in sites["sites"]}
    check(verdicts == {"inapplicable"}, f"core-only reference: verdicts {sorted(verdicts)}")


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--worker", type=Path, required=True)
    ap.add_argument("--tls-host", type=Path, required=True)
    ap.add_argument("--refcore", type=Path, required=True)
    ap.add_argument("--ourscore", type=Path, required=True)
    ap.add_argument("--make-image", type=Path, required=True)
    ap.add_argument("--wine", default="", help="emulator command for Windows binaries; empty on Windows")
    args = ap.parse_args(argv)
    if os.name != "nt" and not wine_argv(args.wine):
        print("SKIP: no emulator for Windows binaries (--wine is empty)")
        return 77

    start = time.monotonic()
    work = Path(tempfile.mkdtemp(prefix="ol-parity-e2e-")).resolve()
    try:
        cfg = stage(args, work)
        out = Path(cfg["out"])
        proc = subprocess.run(
            [sys.executable, str(TOOLS / "run_parity.py"), "all", "--config", str(work / "config.json"),
             "--out", str(out), "--wave", "W1", "--jobs", "2"],
            capture_output=True, text=True, timeout=120)
        sys.stdout.write(proc.stdout)
        sys.stderr.write(proc.stderr)
        check(proc.returncode == 0, f"run_parity.py all exited {proc.returncode}")
        fix = read_fix_table(Path(cfg["image"]["path"]))
        check_workers(out, fix)
        check_sites(out, fix)
        check_calls(out)
        check_report(out, proc.stdout)
        check_worker_output(cfg, work)
        check_core_only_reference(cfg, work)
    except (Failed, subprocess.SubprocessError, OSError) as exc:
        print(f"FAIL: {exc} (work dir kept: {work})", file=sys.stderr)
        return 1
    shutil.rmtree(work, ignore_errors=True)
    print(f"PASS: e2e_parity in {time.monotonic() - start:.1f} s")
    return 0


if __name__ == "__main__":
    sys.exit(main())
