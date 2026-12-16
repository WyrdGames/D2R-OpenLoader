#!/usr/bin/env python3
"""PRIVATE. Wine smoke test of ol_private_launch.exe + ol_private_host.dll + OpenLoaderCompatCore.dll
against the public fakegame (never a game image).

Builds a scratch folder under --out: the fakegame, its generated manifest plus a `bindings` section that
anchors one binding, a PV-BIND (olp-bindings/1) table for it, the fakegame OpenLoader.toml, then runs:
  1. full smoke (profile fakegame-smoke): attach, OL-READY, frames, queue, handoff, detach, restored;
  2. dry run: image guard + manifest + table checks only;
  3. refusal: the smoke profile refuses an image without the fakegame marker;
  4. corrupt/missing/rogue .olpatch refusal: profile d2r-91923-clean refuses a corrupt, nonexistent, or
     SHA-256-mismatched --patch-table (exit 41), and in unpinned builds refuses auto-discovery when
     clean91923.olpatch is missing (exit 41);
  5. pinned integrity: profile d2r-91923-clean with copies of the owner manifests and binding table refuses
     any tampered, extra, missing, or olpatch_sha256-stripped file (exit 51/52, on stderr and in --log)
     before reading the image, and the untouched set reaches the image SHA-256 check, which refuses the
     fakegame (exit 10).
Prints one PASS/FAIL line per case; exit 0 only when every case passes.
"""
from __future__ import annotations

import argparse
import hashlib
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path


def winpath(env: dict, p: Path) -> str:
    return subprocess.run(["winepath", "-w", str(p)], env=env, check=True, capture_output=True, text=True).stdout.strip()


def toml_entry(text: str, name: str) -> dict:
    block = re.search(r'\[\[entry\]\]\nname = "' + re.escape(name) + r'"\n(.*?)(?:\n\n|\Z)', text, re.S)
    if not block:
        raise SystemExit(f"manifest entry {name} not found")
    out = {"name": name}
    for line in block.group(1).splitlines():
        k, v = (s.strip() for s in line.split("=", 1))
        out[k] = v
    return out


# Smallest install the game-data preflight accepts: one active .build.info row and its build configuration in Data/.
FAKE_BUILD_KEY = "0123456789abcdef0123456789abcdef"


def write_fake_install(root: Path) -> None:
    (root / ".build.info").write_text(
        "Branch!STRING:0|Active!DEC:1|Build Key!HEX:16|CDN Key!HEX:16|Version!STRING:0|Product!STRING:0\n"
        f"eu|1|{FAKE_BUILD_KEY}|00000000000000000000000000000000|1.0.0.1|fakegame\n")
    for sub in ("data", "indices"):
        (root / "Data" / sub).mkdir(parents=True)
    cfg = root / "Data" / "config" / FAKE_BUILD_KEY[:2] / FAKE_BUILD_KEY[2:4] / FAKE_BUILD_KEY
    cfg.parent.mkdir(parents=True)
    cfg.write_text("# Build Configuration\n\nroot = 00\nbuild-name = 1.0.0.1\n")
    (root / "mods" / "samplemod").mkdir(parents=True)


def prepare(args, env) -> dict:
    out = Path(args.out)
    if out.exists():
        shutil.rmtree(out)
    for sub in ("manifest", "plugins", "logs", "gamedir"):
        (out / sub).mkdir(parents=True)
    write_fake_install(out / "gamedir")
    pub = Path(args.public_build)
    image = out / "fakegame.exe"
    shutil.copy2(pub / "tests/fakegame/fakegame.exe", image)
    for t in sorted((pub / "tests/fakegame/manifest").glob("*.toml")):
        shutil.copy2(t, out / "manifest" / t.name)
    shutil.copy2(Path(args.public_source) / "tests/fakegame/sites/boot/OpenLoader.toml", out / "OpenLoader.toml")

    boot = (out / "manifest/boot.toml").read_text()
    header = boot.split("[[entry]]", 1)[0].rstrip() + "\n"
    site = toml_entry(boot, "site_frame")
    anchor = "game.fn.fakegame_site_frame"
    section = header + "\n[[entry]]\n" + f'name = "{anchor}"\n' + "".join(
        f"{k} = {site[k]}\n" for k in ("side", "kind", "rva", "length", "mask", "sha256") if k in site)
    (out / "manifest/bindings.toml").write_text(section)

    stamp = re.search(r"time_date_stamp = (0x[0-9A-Fa-f]+)", header).group(1)
    size = re.search(r"size_of_image = (0x[0-9A-Fa-f]+)", header).group(1)
    data = image.read_bytes()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    image_base = struct.unpack_from("<Q", data, pe + 24 + 24)[0]
    table = f'''# PRIVATE smoke table for the public fakegame (olp-bindings/1).
schema = "olp-bindings/1"

[image]
key = "fakegame-phase0-x64"
time_date_stamp = {stamp}
size_of_image = {size}
image_base = 0x{image_base:x}

[[binding]]
name = "game.fn.run_binders"
kind = "fn"
host = "olp.run_binders"
groups = ["handoff"]
evidence = "PV-BIND host binder"

[[binding]]
name = "game.const.expected_build_stamp"
kind = "const"
value = {stamp}
groups = ["handoff"]
evidence = "fakegame PE TimeDateStamp from its generated manifest"

[[binding]]
name = "{anchor}"
kind = "fn"
rva = {site["rva"]}
groups = ["world"]
evidence = "fakegame site_frame, anchored by manifest section bindings"
'''
    (out / "fakegame-smoke.bindings.toml").write_text(table)
    return {"out": out, "image": image}


def run(env, bin_dir: Path, argv: list[str]) -> subprocess.CompletedProcess:
    cmd = ["wine", str(bin_dir / "ol_private_launch.exe"), *argv]
    return subprocess.run(cmd, env=env, capture_output=True, text=True, timeout=300, cwd=str(bin_dir))


def kv(line: str) -> dict:
    return dict(m.groups() for m in re.finditer(r"(\w+)=(\S+)", line))


def build_minimal_olpatch() -> bytes:
    prefix = struct.pack(
        "<4s21I",
        b"OLPT", 1, 0, 120,
        0x69A774A9, 0x03E27000, 0x03E2F000,
        0x03E27000, 0x00008000, 0x03E29000, 0x03E2C000, 0x03E2D000,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    )
    return prefix + hashlib.sha256(prefix).digest()


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--bin", required=True, help="folder with ol_private_launch.exe and its DLLs")
    ap.add_argument("--public-build", required=True)
    ap.add_argument("--public-source", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--wineprefix", required=True)
    ap.add_argument("--repo-root", "--private-source", dest="private_source", default=str(Path(__file__).resolve().parents[2]),
                    help="repo root with bindings/d2r-91923-clean.toml")
    ap.add_argument("--owner-manifests", default=None,
                    help="optional external owner-manifests directory containing d2r-91923-clean/*.toml")
    args = ap.parse_args()

    env = dict(os.environ, WINEPREFIX=args.wineprefix, WINEDEBUG="-all", OPENLOADER_NO_DIALOGS="1")
    ctx = prepare(args, env)
    out, bin_dir = ctx["out"], Path(args.bin)
    w = lambda p: winpath(env, p)
    common = ["--image", w(ctx["image"]), "--manifest", w(out / "manifest"), "--config", w(out / "OpenLoader.toml"),
              "--plugin-dir", w(out / "plugins"), "--bindings", w(out / "fakegame-smoke.bindings.toml"),
              "--profile", "fakegame-smoke", "--no-dialogs"]
    failures = 0

    def report(case: str, ok: bool, detail: str) -> None:
        nonlocal failures
        failures += 0 if ok else 1
        print(f"{'PASS' if ok else 'FAIL'} {case}: {detail}")

    # 1. full smoke
    full = run(env, bin_dir, common + ["--log", w(out / "logs/ol-launch.log"), "--game-dir", w(out / "gamedir"),
                                       "--mod", "samplemod", "--game-args", "-txt"])
    (out / "logs/full.stdout").write_text(full.stdout)
    (out / "logs/full.stderr").write_text(full.stderr)
    log = (out / "logs/ol-launch.log").read_text(errors="replace") if (out / "logs/ol-launch.log").exists() else ""
    result = next((l for l in full.stdout.splitlines() if l.startswith("OLP-RESULT")), "")
    r = kv(result)
    ready = next((l for l in log.splitlines() if "OL-READY " in l), "")
    cmdline = next((l for l in log.splitlines() if "OLP-CMDLINE" in l), "")
    expect = {
        "exit": "0", "ready": "1", "compat_exports": "763/763", "compat_slots": "496/496",
        "compat_forwarders": "267","compat_fwd_mismatch": "0", "drivers": "4", "frames": "2", "ui": "2",
        "create": "1", "destroy": "1", "anchors": "1", "unanchored": "0", "guard_sites": "0",
        "sites_restored": "4/4", "error_lines": "0", "identity": "1", "image_type": "mem_image",
    }
    bad = {k: (r.get(k), v) for k, v in expect.items() if r.get(k) != v}
    posted, ran, dropped = (int(r.get(k, "-1")) for k in ("tasks_posted", "tasks_run", "tasks_discarded"))
    checks = {
        "returncode 0": full.returncode == 0,
        "OLP-RESULT fields": not bad,
        "tasks posted and all run or discarded": posted >= 1 and posted == ran + dropped,
        "OL-READY manifest=verified": "manifest=verified" in ready,
        "core attach hook installed": " hooks=1" in ready,
        "run_binders CONFIRMED": "compat handoff done (run_binders state 2)" in log,
        "game args reach GetCommandLineW": cmdline.endswith('fakegame.exe" -mod samplemod -txt'),
        "hooks removed and sites restored": "OLP-CLOSE sites_restored=4/4" in log,
        "every stand-in is logged by name": (m := re.search(r"OLP-STANDINS count=(\d+) profile=fakegame-smoke", log)) is not None
        and int(m.group(1)) > 0 and len(re.findall(r"OLP-STANDIN \S+", log)) == int(m.group(1)),
    }
    failed = [k for k, v in checks.items() if not v]
    report("full", not failed, result if not failed else f"failed {failed} mismatched {bad} rc={full.returncode}")

    # 2. dry run
    dry = run(env, bin_dir, common + ["--dry-run"])
    report("dry-run", dry.returncode == 0 and "dry-run: image guard, manifest and binding table checks passed" in dry.stderr,
           f"rc={dry.returncode}")

    # 3. refusal of a foreign image (the launcher itself has no fakegame marker)
    foreign = out / "not-fakegame.exe"
    shutil.copy2(bin_dir / "ol_private_launch.exe", foreign)
    ref = run(env, bin_dir, ["--image", w(foreign), "--manifest", w(out / "manifest"), "--profile", "fakegame-smoke"])
    report("refuse-foreign", ref.returncode == 43 and "REFUSED" in ref.stderr, f"rc={ref.returncode}")

    # 4. refusal of a corrupt .olpatch binary (runs in both unpinned and pinned builds)
    priv = Path(args.private_source)
    pinned_bindings = priv / "bindings/d2r-91923-clean.toml"
    pinned_manifest_dir = (Path(args.owner_manifests) / "d2r-91923-clean") if args.owner_manifests else None
    if args.owner_manifests and (not pinned_manifest_dir.is_dir() or not pinned_bindings.is_file()):
        report("integrity-inputs", False, f"missing {pinned_manifest_dir} or {pinned_bindings}")
        return 1

    corrupt_dir = out / "corrupt-olpatch"
    corrupt_dir.mkdir(parents=True, exist_ok=True)
    corrupt_patch = corrupt_dir / "corrupt.olpatch"
    corrupt_patch.write_bytes(b"BAD!\x00" + b"\x00" * 123)
    if pinned_manifest_dir is not None:
        corrupt_manifest = pinned_manifest_dir
    else:
        corrupt_manifest = corrupt_dir / "manifest"
        corrupt_manifest.mkdir(parents=True, exist_ok=True)
        (corrupt_manifest / "boot.toml").write_text('schema_version = 2\n\n[image]\nkey = "d2r-91923-clean"\n')
    corrupt_argv = [
        "--image", w(ctx["image"]),
        "--manifest", w(corrupt_manifest),
        "--profile", "d2r-91923-clean",
        "--dry-run",
        "--no-dialogs",
        "--patch-table", w(corrupt_patch),
        "--log", w(corrupt_dir / "ol-launch.log"),
    ]
    if pinned_bindings.is_file():
        corrupt_argv += ["--bindings", w(pinned_bindings)]
    corrupt_res = run(env, bin_dir, corrupt_argv)
    corrupt_out = corrupt_res.stderr + "\n" + corrupt_res.stdout
    report("refuse-corrupt-olpatch", corrupt_res.returncode == 41 and "patch table:" in corrupt_out,
           f"rc={corrupt_res.returncode}")

    # 4b. refusal of an explicit nonexistent --patch-table (runs in both unpinned and pinned builds)
    missing_explicit_dir = out / "missing-olpatch-explicit"
    missing_explicit_dir.mkdir(parents=True, exist_ok=True)
    missing_explicit_patch = missing_explicit_dir / "nonexistent.olpatch"
    missing_explicit_argv = [
        "--image", w(ctx["image"]),
        "--manifest", w(corrupt_manifest),
        "--profile", "d2r-91923-clean",
        "--dry-run",
        "--no-dialogs",
        "--patch-table", w(missing_explicit_patch),
        "--log", w(missing_explicit_dir / "ol-launch.log"),
    ]
    if pinned_bindings.is_file():
        missing_explicit_argv += ["--bindings", w(pinned_bindings)]
    missing_explicit_res = run(env, bin_dir, missing_explicit_argv)
    missing_explicit_out = missing_explicit_res.stderr + "\n" + missing_explicit_res.stdout
    report("refuse-missing-olpatch-explicit",
           missing_explicit_res.returncode == 41 and "patch table not found" in missing_explicit_out,
           f"rc={missing_explicit_res.returncode}")

    # 4c. refusal when auto-discovery finds no clean91923.olpatch after image guard passes (unpinned builds only)
    if not args.owner_manifests:
        fg_bytes = ctx["image"].read_bytes()
        fg_sha256 = hashlib.sha256(fg_bytes).hexdigest()
        fg_pe = struct.unpack_from("<I", fg_bytes, 0x3C)[0]
        fg_stamp = struct.unpack_from("<I", fg_bytes, fg_pe + 8)[0]
        fg_size_of_image = struct.unpack_from("<I", fg_bytes, fg_pe + 24 + 56)[0]
        with tempfile.TemporaryDirectory(prefix="olp-missing-olpatch-") as tmp_dir:
            tmp_root = Path(tmp_dir)
            tmp_game_dir = tmp_root / "game"
            tmp_manifest_dir = tmp_root / "manifests" / "d2r-91923-clean"
            tmp_game_dir.mkdir(parents=True)
            tmp_manifest_dir.mkdir(parents=True)
            tmp_image = tmp_game_dir / "fakegame.exe"
            shutil.copy2(ctx["image"], tmp_image)
            (tmp_manifest_dir / "boot.toml").write_text(
                f'schema_version = 2\n\n'
                f'[image]\n'
                f'key = "d2r-91923-clean"\n'
                f'sha256 = "{fg_sha256}"\n\n'
                f'[build]\n'
                f'time_date_stamp = 0x{fg_stamp:08x}\n'
                f'size_of_image = 0x{fg_size_of_image:08x}\n'
            )
            # Isolate launcherDir if bin_dir has clean91923.olpatch or sits inside a game install.
            launch_bin = bin_dir
            if (bin_dir / "clean91923.olpatch").exists() or (bin_dir.parent / ".build.info").exists():
                launch_bin = tmp_root / "bin"
                launch_bin.mkdir(parents=True)
                for fname in ("ol_private_launch.exe", "ol_private_host.dll", "OpenLoaderCompatCore.dll",
                              "OpenLoaderCore.dll", "ol_tls_host.dll"):
                    src = bin_dir / fname
                    if src.is_file():
                        shutil.copy2(src, launch_bin / fname)
            missing_argv = [
                "--image", w(tmp_image),
                "--manifest", w(tmp_manifest_dir),
                "--profile", "d2r-91923-clean",
                "--dry-run",
                "--no-dialogs",
                "--log", w(tmp_root / "ol-launch.log"),
            ]
            missing_res = run(env, launch_bin, missing_argv)
            missing_out = missing_res.stderr + "\n" + missing_res.stdout
            report("refuse-missing-olpatch",
                   missing_res.returncode == 41 and "required patch table" in missing_out
                   and "not found" in missing_out and "clean91923.olpatch" in missing_out,
                   f"rc={missing_res.returncode}")

    # 4d. refusal of a syntactically valid .olpatch whose SHA-256 mismatches [image].olpatch_sha256 (unpinned and pinned)
    rogue_dir = out / "rogue-olpatch-sha256"
    rogue_dir.mkdir(parents=True, exist_ok=True)
    rogue_patch = rogue_dir / "rogue.olpatch"
    rogue_patch.write_bytes(build_minimal_olpatch())
    if not pinned_bindings.is_file():
        report("refuse-rogue-olpatch-sha256", False, f"missing {pinned_bindings}")
    else:
        rogue_argv = [
            "--image", w(ctx["image"]),
            "--manifest", w(corrupt_manifest),
            "--bindings", w(pinned_bindings),
            "--profile", "d2r-91923-clean",
            "--dry-run",
            "--no-dialogs",
            "--patch-table", w(rogue_patch),
            "--log", w(rogue_dir / "ol-launch.log"),
        ]
        rogue_res = run(env, bin_dir, rogue_argv)
        rogue_out = rogue_res.stderr + "\n" + rogue_res.stdout
        report("refuse-rogue-olpatch-sha256",
               rogue_res.returncode == 41 and "patch table: olpatch: file SHA-256 mismatch" in rogue_out
               and "invalid magic" not in rogue_out,
               f"rc={rogue_res.returncode}")

    # 5. pinned integrity of the d2r-91923-clean inputs, checked before the image is read (optional when unpinned)
    if not args.owner_manifests:
        print("SKIP integrity: --owner-manifests not set (unpinned build)")
        return 1 if failures else 0

    def pinned_case(name: str, tamper=None, with_bindings: bool = True) -> subprocess.CompletedProcess:
        case = out / "integrity" / name
        shutil.rmtree(case, ignore_errors=True)
        shutil.copytree(pinned_manifest_dir, case / "manifest")
        shutil.copy2(pinned_bindings, case / "bindings.toml")
        if tamper:
            tamper(case)
        argv = ["--image", w(ctx["image"]), "--manifest", w(case / "manifest"), "--profile", "d2r-91923-clean",
                "--no-dialogs", "--dry-run", "--log", w(case / "ol-launch.log")]
        return run(env, bin_dir, argv + (["--bindings", w(case / "bindings.toml")] if with_bindings else []))

    def flip(path: Path, needle: bytes, offset: int) -> None:
        data = bytearray(path.read_bytes())
        data[data.index(needle) + offset] ^= 0x01
        path.write_bytes(bytes(data))

    def strip_olpatch_sha256(path: Path) -> None:
        data = path.read_bytes()
        updated, count = re.subn(rb'(?m)^olpatch_sha256\s*=[^\r\n]*\r?\n?', b"", data)
        if count != 1:
            raise RuntimeError(f"expected one olpatch_sha256 line in {path}, found {count}")
        path.write_bytes(updated)

    ok = pinned_case("untouched")
    report("integrity-untouched", ok.returncode == 10 and "[OL-INTEGRITY] pinned d2r-91923-clean" in ok.stderr
           and "image hash mismatch" in ok.stderr, f"rc={ok.returncode}")
    refusals = [
        ("integrity-bindings-flip", 52, lambda c: flip(c / "bindings.toml", b"value = 0x", 10), True),
        ("integrity-bindings-comment", 52, lambda c: flip(c / "bindings.toml", b"# ", 3), True),
        ("integrity-bindings-strip-olpatch-sha256", 52, lambda c: strip_olpatch_sha256(c / "bindings.toml"), True),
        ("integrity-no-bindings", 52, None, False),
        ("integrity-manifest-comment", 51, lambda c: flip(c / "manifest/boot.toml", b"# ", 3), True),
        ("integrity-manifest-key", 51, lambda c: flip(c / "manifest/automap.toml", b'key = "d2r-91923-clean"', 15), True),
        ("integrity-manifest-extra", 51,
         lambda c: shutil.copy2(c / "manifest/automap.toml", c / "manifest/zz_extra.toml"), True),
        ("integrity-manifest-missing", 51, lambda c: (c / "manifest/world.toml").unlink(), True),
    ]
    for case, code, tamper, with_bindings in refusals:
        res = pinned_case(case, tamper, with_bindings)
        log_file = out / "integrity" / case / "ol-launch.log"
        logged = log_file.exists() and "[OL-INTEGRITY] REFUSED" in log_file.read_text(errors="replace")
        report(case, res.returncode == code and "[OL-INTEGRITY] REFUSED" in res.stderr and logged,
               f"rc={res.returncode} logged={int(logged)}")

    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
