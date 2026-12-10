#!/usr/bin/env python3
"""M-FAKE Open API: attach the composed core with the shipped Open API plugins next to an ABI 4 plugin."""
from __future__ import annotations

import argparse
import re
import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "fakegame"))
from run_test import prepare_env, run_guest, to_guest_path  # noqa: E402

CONFIG = """[core]
log_level = "info"
"""


def check(output: str, returncode: int) -> list[str]:
    errors: list[str] = []

    def expect(condition: bool, message: str) -> None:
        if not condition:
            errors.append(message)

    # Normal mode's exit code also checks its own probe plugin (hooks, posted tasks), so the summary fields are checked instead.
    expect(returncode in (0, 32), f"ol_fakehost exited with {returncode}")
    summary = next((line for line in output.splitlines() if line.startswith("mode=normal ")), "")
    expect(bool(summary), "no fakehost summary line")
    fields = dict(re.findall(r"(\w+)=(\S+)", summary))
    for key, value in (("attachRc", "0"), ("detachRc", "0"), ("errors", "0")):
        expect(fields.get(key) == value, f"summary {key}={fields.get(key)} (want {value})")

    loaded = sorted(re.findall(r"Loaded \w+ plugin '([^']+)'", output))
    expect(loaded == ["mfake.abi4", "openloader-lua", "openloader-menu"], f"loaded plugins {loaded}")
    expect("old alpha plugin" not in output, "an Open API plugin was refused as an old alpha plugin")
    # The menu got the UI and UI-ext tables and went on to its net check (the session has no Direct Join).
    expect("[openloader-menu] the title menu is off" not in output, "openloader-menu turned its title menu off")
    expect("[openloader-menu] Direct TCP/IP is off: this session has no Direct Join" in output,
           "openloader-menu did not reach its net check")
    error_lines = [line for line in output.splitlines() if "[ERROR]" in line]
    expect(not error_lines, f"error lines {error_lines}")
    ready = [line for line in output.splitlines() if "OL-READY " in line]
    expect(len(ready) == 1 and "plugins=3" in ready[0], f"ready line {ready}")
    return errors


def main() -> int:
    parser = argparse.ArgumentParser(description="M-FAKE Open API plugin run")
    parser.add_argument("--fakehost", required=True, type=Path)
    parser.add_argument("--fakegame", required=True, type=Path)
    parser.add_argument("--core", required=True, type=Path)
    parser.add_argument("--manifest", required=True, type=Path)
    parser.add_argument("--work", required=True, type=Path)
    parser.add_argument("--plugin", action="append", required=True, type=Path)
    parser.add_argument("--wine-prefix", type=Path)
    args = parser.parse_args()

    shutil.rmtree(args.work, ignore_errors=True)
    plugins = args.work / "plugins"
    plugins.mkdir(parents=True)
    for plugin in args.plugin:
        shutil.copy2(plugin, plugins / plugin.name)
    config = args.work / "OpenLoader.toml"
    config.write_text(CONFIG, encoding="utf-8")

    env = prepare_env(args.wine_prefix)
    cmd = [
        to_guest_path(args.fakehost),
        "--fakegame", to_guest_path(args.fakegame),
        "--core", to_guest_path(args.core),
        "--manifest", to_guest_path(args.manifest),
        "--config", to_guest_path(config),
        "--plugin-dir", to_guest_path(plugins),
        "--mode", "normal",
    ]
    proc = run_guest(cmd, args.work, env)
    sys.stdout.write(proc.stdout)
    errors = check(proc.stdout, proc.returncode)
    for error in errors:
        sys.stderr.write(f"M-FAKE-OPENAPI: {error}\n")
    if errors:
        return 1
    print("M-FAKE-OPENAPI: PASS (openloader-lua, openloader-menu and the ABI 4 plugin loaded)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
