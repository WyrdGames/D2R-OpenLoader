#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Checks manifests/fakegame/controller.toml against the schema-v2 rules
(core/runtime/manifest_store.cpp) and tests/fakegame/sites/controller/sites.list:
every listed site has exactly one entry and every entry is a listed site."""
from __future__ import annotations

import re
import sys
import tomllib
from pathlib import Path

HEX64 = re.compile(r"[0-9a-f]{64}")
NAME = re.compile(r"[A-Za-z0-9_.-]{1,64}")


def check(manifest: Path, sites: Path) -> list[str]:
    errors: list[str] = []
    doc = tomllib.loads(manifest.read_text(encoding="utf-8"))
    for key in doc:
        if key not in ("schema_version", "image", "build", "entry"):
            errors.append(f"unknown top-level key {key!r}")
    if doc.get("schema_version") != 2:
        errors.append("schema_version must be 2")
    image = doc.get("image")
    if not isinstance(image, dict) or not isinstance(image.get("key"), str) or not image["key"]:
        errors.append("[image] key is required")
    else:
        for key in image:
            if key not in ("key", "sha256"):
                errors.append(f"unknown [image] key {key!r}")
        if "sha256" in image and not HEX64.fullmatch(str(image["sha256"])):
            errors.append("[image] sha256 must be 64 lowercase hex digits")
    entries = doc.get("entry", [])
    if not isinstance(entries, list) or not entries:
        errors.append("at least one [[entry]] is required")
        entries = []
    seen: set[str] = set()
    for i, entry in enumerate(entries):
        where = f"entry {i} ({entry.get('name', '?')})"
        for key in entry:
            if key not in ("name", "side", "kind", "rva", "length", "mask", "sha256", "notes"):
                errors.append(f"{where}: unknown key {key!r}")
        name = entry.get("name")
        if not isinstance(name, str) or not NAME.fullmatch(name):
            errors.append(f"{where}: bad name")
        elif name in seen:
            errors.append(f"{where}: duplicate name")
        else:
            seen.add(name)
        if entry.get("side") not in ("client", "fakegame"):
            errors.append(f"{where}: side must be client or fakegame")
        if entry.get("kind", "function") != "function":
            errors.append(f"{where}: controller sites are functions")
        rva, length = entry.get("rva"), entry.get("length")
        if not isinstance(rva, int) or not 0 <= rva <= 0xFFFFFFFF:
            errors.append(f"{where}: rva must be 0..0xFFFFFFFF")
        if not isinstance(length, int) or not 8 <= length <= 4096:
            errors.append(f"{where}: a function needs length 8..4096")
        if isinstance(rva, int) and isinstance(length, int) and rva + length > 0x100000000:
            errors.append(f"{where}: rva + length passes 4 GiB")
        if not HEX64.fullmatch(str(entry.get("sha256", ""))):
            errors.append(f"{where}: sha256 must be 64 lowercase hex digits")
    listed = [line.strip() for line in sites.read_text(encoding="utf-8").splitlines()
              if line.strip() and not line.lstrip().startswith("#")]
    for name in listed:
        if name not in seen:
            errors.append(f"site {name} has no manifest entry")
    for name in sorted(seen - set(listed)):
        errors.append(f"entry {name} is not in sites.list")
    return errors


def main(argv: list[str]) -> int:
    if len(argv) != 3:
        print("usage: check_manifest.py MANIFEST SITES_LIST", file=sys.stderr)
        return 2
    errors = check(Path(argv[1]), Path(argv[2]))
    for e in errors:
        print(f"controller manifest: {e}", file=sys.stderr)
    if not errors:
        print("controller manifest: ok")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
