#!/usr/bin/env python3
"""M-FAKE: attach the composed core to the fakegame with ABI 4/5 plugins and check the host log."""
from __future__ import annotations

import argparse
import re
import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "fakegame"))
from run_test import prepare_env, run_guest, to_guest_path  # noqa: E402

MVP_IDS = {1, 2, 9, 10, 13, 19, 21}
SERVED_IDS = MVP_IDS | {3}  # fakehost supplies a VFS, so CustomTable answers too
DEFINED_IDS = {4: set(range(1, 22)), 5: set(range(1, 25))}
SUCCESS, UNKNOWN_SERVICE, UNAVAILABLE = 0, 2, 4

# Plugin id -> served ABI, in the load order the config asks for.
PLUGINS = {
    "mfake.abi4": 4,
    "compat.abi4.sweep": 4,
    "compat.abi5.sweep": 5,
    "mfake.abi5": 5,
}
PROBES = ("mfake.abi4", "mfake.abi5")

CONFIG = """[core]
log_level = "info"
enable_hooks = true

[boot]
attach_hooks = ["site_frame"]

[diagnostics]
probes = true

[plugins]
load_order = [{order}]
"""


def plugin_lines(output: str, plugin: str, tag: str) -> list[str]:
    prefix = f"[{plugin}] {tag}"
    return [line.split(f"[{plugin}] ", 1)[1] for line in output.splitlines() if prefix in line]


def check(output: str, returncode: int) -> list[str]:
    errors: list[str] = []

    def expect(condition: bool, message: str) -> None:
        if not condition:
            errors.append(message)

    expect(returncode == 0, f"ol_fakehost exited with {returncode}")
    summary = next((line for line in output.splitlines() if line.startswith("mode=normal ")), "")
    expect(bool(summary), "no fakehost summary line")
    fields = dict(re.findall(r"(\w+)=(\S+)", summary))
    # The attach-time hook is in place when ol_host_attach returns: the game entry and one direct call hit it 3 times.
    for key, value in (("attachRc", "0"), ("detachRc", "0"), ("verified", "1"), ("hooksBefore", "1"),
                       ("hooksAfter", "0"), ("hookHitsBefore", "3"), ("errors", "0"), ("restored", "1")):
        expect(fields.get(key) == value, f"summary {key}={fields.get(key)} (want {value})")
    expect(any("OL-MANIFEST state=verified" in line for line in output.splitlines()), "manifest not verified")

    loaded = re.findall(r"Loaded \w+ plugin '([^']+)'", output)
    expect(loaded == list(PLUGINS), f"load order {loaded} (want {list(PLUGINS)})")
    ready = [line for line in output.splitlines() if "OL-READY " in line]
    expect(len(ready) == 1 and f"plugins={len(PLUGINS)}" in ready[0], f"ready line {ready}")
    expect(output.find("OL-READY ") > output.rfind("Loaded "), "ready line before the plugin loads")

    for plugin, abi in PLUGINS.items():
        for service in sorted(DEFINED_IDS[abi] - SERVED_IDS):
            count = output.count(f"OL-UNSUPPORTED {service} plugin={plugin}\n")
            expect(count == 1, f"{plugin}: {count} OL-UNSUPPORTED lines for id {service} (want 1)")
        for service in sorted(SERVED_IDS):
            expect(f"OL-UNSUPPORTED {service} plugin={plugin}" not in output, f"{plugin}: served id {service} logged unsupported")

    for probe in PROBES:
        abi = PLUGINS[probe]
        expect(plugin_lines(output, probe, "MFAKE-LOAD") == [f"MFAKE-LOAD abi={abi}"], f"{probe}: load line")
        answers = {}
        for line in plugin_lines(output, probe, "MFAKE-QUERY"):
            got = dict(re.findall(r"(\w+)=(\d+)", line))
            answers[(int(got["pass"]), int(got["id"]))] = (int(got["result"]), int(got["table"]))
        last = 25 if abi >= 5 else 22
        for pass_no in (1, 2):
            for service in range(0, last + 1):
                if service in SERVED_IDS:
                    want = (SUCCESS, 1)
                elif service in DEFINED_IDS[abi]:
                    want = (UNAVAILABLE, 0)
                else:
                    want = (UNKNOWN_SERVICE, 0)
                got = answers.get((pass_no, service))
                expect(got == want, f"{probe} pass {pass_no} id {service}: {got} (want {want})")

    hook = plugin_lines(output, "mfake.abi4", "MFAKE-HOOK")
    expect(len(hook) == 1 and "checked=1 installed=1" in hook[0], f"ABI 4 inline hook: {hook}")
    unloads = [(m.group(1), int(m.group(2))) for m in re.finditer(r"\[(mfake\.abi\d)\] MFAKE-UNLOAD hits=(\d+)", output)]
    # fakegame_entry(2) calls site_ui twice while the plugins are loaded.
    expect(unloads == [("mfake.abi5", 0), ("mfake.abi4", 2)], f"unload order and hook hits {unloads}")
    expect(output.find("MFAKE-UNLOAD") < output.find("OL-DETACHED"), "plugins unloaded after the detached line")
    return errors


def main() -> int:
    parser = argparse.ArgumentParser(description="M-FAKE acceptance run")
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
    config.write_text(CONFIG.format(order=", ".join(f'"{p}"' for p in PLUGINS)), encoding="utf-8")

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
        sys.stderr.write(f"M-FAKE: {error}\n")
    if errors:
        return 1
    print(f"M-FAKE: PASS ({len(PLUGINS)} plugins, served ids {sorted(SERVED_IDS)})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
