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

OL_ERR_UNSUPPORTED = -106

CONFIG = """[core]
log_level = "info"
"""


def check(output: str, returncode: int) -> list[str]:
    errors: list[str] = []

    def expect(condition: bool, message: str) -> None:
        if not condition:
            errors.append(message)

    # Normal mode's own exit code also demands zero error lines, so the summary fields are checked instead.
    expect(returncode in (0, 32), f"ol_fakehost exited with {returncode}")
    summary = next((line for line in output.splitlines() if line.startswith("mode=normal ")), "")
    expect(bool(summary), "no fakehost summary line")
    fields = dict(re.findall(r"(\w+)=(\S+)", summary))
    # The one error line is openloader-lua refusing its own load (checked below).
    for key, value in (("attachRc", "0"), ("detachRc", "0"), ("errors", "1")):
        expect(fields.get(key) == value, f"summary {key}={fields.get(key)} (want {value})")

    loaded = sorted(re.findall(r"Loaded \w+ plugin '([^']+)'", output))
    expect(loaded == ["mfake.abi4", "openloader-menu"], f"loaded plugins {loaded}")
    expect("old alpha plugin" not in output, "an Open API plugin was refused as an old alpha plugin")
    expect("[openloader-menu] the title menu is off: the UI service is unavailable" in output,
           "openloader-menu did not run its load")
    # The core vends no net table yet: openloader-lua runs its load and refuses.
    error_lines = [line for line in output.splitlines() if "[ERROR]" in line]
    expect(len(error_lines) == 1
           and f"Plugin could not be loaded: ol_plugin_load returned {OL_ERR_UNSUPPORTED}" in error_lines[0]
           and "openloader-lua.dll" in error_lines[0], f"openloader-lua load result {error_lines}")
    ready = [line for line in output.splitlines() if "OL-READY " in line]
    expect(len(ready) == 1 and "plugins=2" in ready[0], f"ready line {ready}")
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
    print("M-FAKE-OPENAPI: PASS (openloader-menu loaded, openloader-lua load ran, ABI 4 plugin loaded)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
