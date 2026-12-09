#!/usr/bin/env python3
from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path


def is_wine_host() -> bool:
    return sys.platform != "win32"


def to_guest_path(path: Path) -> str:
    resolved = path.resolve()
    if not is_wine_host():
        return str(resolved)
    return "Z:" + str(resolved).replace("/", "\\")


def prepare_env(wine_prefix: Path | None) -> dict[str, str]:
    env = os.environ.copy()
    if not is_wine_host():
        return env

    prefix = Path(env.get("WINEPREFIX") or (str(wine_prefix) if wine_prefix else "")).resolve()
    prefix.mkdir(parents=True, exist_ok=True)
    env["WINEPREFIX"] = str(prefix)
    env["WINEARCH"] = "win64"
    env["WINEDLLOVERRIDES"] = "mscoree,mshtml="
    env["WINEDEBUG"] = "-all"
    env["DISPLAY"] = ""

    ready = prefix / ".ol_wine_ready"
    if not ready.exists():
        import fcntl

        lock_path = prefix / ".ol_wine_init.lock"
        with lock_path.open("w", encoding="utf-8") as lock_file:
            fcntl.flock(lock_file.fileno(), fcntl.LOCK_EX)
            if not ready.exists():
                if not (prefix / "system.reg").exists():
                    subprocess.run(
                        ["wineboot", "--init"],
                        env=env,
                        stdout=subprocess.DEVNULL,
                        stderr=subprocess.DEVNULL,
                        check=False,
                    )
                subprocess.run(
                    [
                        "wine",
                        "reg",
                        "add",
                        r"HKCU\Software\Wine\WineDbg",
                        "/v",
                        "ShowCrashDialog",
                        "/t",
                        "REG_DWORD",
                        "/d",
                        "0",
                        "/f",
                    ],
                    env=env,
                    stdout=subprocess.DEVNULL,
                    stderr=subprocess.DEVNULL,
                    check=True,
                )
                ready.write_text("ok\n", encoding="utf-8")
    return env


def run_guest(cmd: list[str], cwd: Path, env: dict[str, str]) -> subprocess.CompletedProcess[str]:
    full_cmd = (["wine"] + cmd) if is_wine_host() else cmd
    proc = subprocess.run(
        full_cmd,
        cwd=str(cwd),
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        encoding="utf-8",
        errors="replace",
        check=False,
    )
    proc.stdout = proc.stdout.replace("\r", "")
    return proc


def cmd_fakegame(args: argparse.Namespace, env: dict[str, str]) -> int:
    exe = Path(args.exe).resolve()
    proc = run_guest([to_guest_path(exe)], exe.parent, env)
    sys.stdout.write(proc.stdout)
    if proc.returncode != 0:
        return proc.returncode
    if "fakegame standalone run ok" not in proc.stdout or "tls=1" not in proc.stdout:
        sys.stderr.write("fakegame standalone output missing expected markers\n")
        return 1
    return 0


def cmd_inspect(args: argparse.Namespace, env: dict[str, str]) -> int:
    exe = Path(args.exe).resolve()
    target = Path(args.target).resolve()
    proc = run_guest([to_guest_path(exe), to_guest_path(target), "--hash-exports", "24"], exe.parent, env)
    sys.stdout.write(proc.stdout)
    if proc.returncode != 0:
        return proc.returncode

    required_literals = (
        "Machine=0x8664",
        "Magic=0x020B",
        "DLL=KERNEL32.dll",
        "summary: callbacks=1",
        "name=site_frame",
        "name=site_ui",
        "name=site_create",
        "name=site_destroy",
    )
    for token in required_literals:
        if token not in proc.stdout:
            sys.stderr.write(f"ol_inspect output missing {token!r}\n")
            return 1
    if not re.search(r"summary: blocks=[1-9][0-9]* dir64=[1-9][0-9]*", proc.stdout):
        sys.stderr.write("ol_inspect output missing expected reloc summary\n")
        return 1
    return 0


def make_corrupted_manifest(src: Path, target: str) -> Path:
    """Copy of the manifest (file or section directory) with one sha256 digit flipped.

    target "entry" flips the first [[entry]] hash; "image" flips the [image] sha256 pin."""
    work = Path(tempfile.mkdtemp(prefix="bad-hash-", dir=str(src.parent)))
    files = sorted(src.glob("*.toml")) if src.is_dir() else [src]
    for file in files:
        shutil.copy2(file, work / file.name)
    pattern = r'(\[\[entry\]\][^\[]*?sha256 = ")([0-9a-f])' if target == "entry" else r'(\[image\][^\[]*?sha256 = ")([0-9a-f])'
    for file in sorted(work.glob("*.toml")):
        text = file.read_text(encoding="utf-8")
        mutated, count = re.subn(pattern, lambda m: m.group(1) + ("f" if m.group(2) == "0" else "0"), text, count=1, flags=re.S)
        if count == 1:
            file.write_text(mutated, encoding="utf-8")
            return work if src.is_dir() else file
    shutil.rmtree(work, ignore_errors=True)
    raise RuntimeError(f"unable to corrupt the {target} sha256 in manifest {src}")


def cmd_exec(args: argparse.Namespace, env: dict[str, str]) -> int:
    exe = Path(args.exe).resolve()
    proc = run_guest([to_guest_path(exe)] + list(args.exe_args), exe.parent, env)
    sys.stdout.write(proc.stdout)
    return proc.returncode


def cmd_attach(args: argparse.Namespace, env: dict[str, str]) -> int:
    exe = Path(args.exe).resolve()
    manifest = Path(args.manifest).resolve()
    temp_manifest: Path | None = None
    try:
        if args.corrupt_manifest:
            temp_manifest = make_corrupted_manifest(manifest, args.corrupt_manifest)
            manifest = temp_manifest
        cmd = [
            to_guest_path(exe),
            "--fakegame", to_guest_path(Path(args.fakegame)),
            "--core", to_guest_path(Path(args.core)),
            "--manifest", to_guest_path(manifest),
            "--config", to_guest_path(Path(args.config)),
            "--image-key", args.image_key,
            "--mode", args.mode,
        ]
        proc = run_guest(cmd, exe.parent, env)
        sys.stdout.write(proc.stdout)
        return proc.returncode
    finally:
        if temp_manifest is not None:
            if temp_manifest.is_dir():
                shutil.rmtree(temp_manifest, ignore_errors=True)
            else:
                temp_manifest.unlink(missing_ok=True)


def main() -> int:
    parser = argparse.ArgumentParser(description="Run OpenLoader fakegame WINE and ATTACH tests.")
    sub = parser.add_subparsers(dest="kind", required=True)

    p_fg = sub.add_parser("fakegame")
    p_fg.add_argument("--exe", required=True)
    p_fg.add_argument("--wine-prefix", type=Path)

    p_ins = sub.add_parser("inspect")
    p_ins.add_argument("--exe", required=True)
    p_ins.add_argument("--target", required=True)
    p_ins.add_argument("--wine-prefix", type=Path)

    p_att = sub.add_parser("attach")
    p_att.add_argument("--exe", required=True)
    p_att.add_argument("--fakegame", required=True)
    p_att.add_argument("--core", required=True)
    p_att.add_argument("--manifest", required=True)
    p_att.add_argument("--config", required=True)
    p_att.add_argument("--mode", required=True)
    p_att.add_argument("--image-key", default="fakegame-phase0-x64")
    p_att.add_argument("--corrupt-manifest", choices=("entry", "image"))
    p_att.add_argument("--wine-prefix", type=Path)

    p_exec = sub.add_parser("exec", help="run a guest executable (contract tests) with the shared wine prefix")
    p_exec.add_argument("--exe", required=True)
    p_exec.add_argument("--wine-prefix", type=Path)
    p_exec.add_argument("exe_args", nargs="*")

    args = parser.parse_args()
    env = prepare_env(args.wine_prefix)
    if args.kind == "exec":
        return cmd_exec(args, env)
    if args.kind == "fakegame":
        return cmd_fakegame(args, env)
    if args.kind == "inspect":
        return cmd_inspect(args, env)
    return cmd_attach(args, env)


if __name__ == "__main__":
    sys.exit(main())
