#!/usr/bin/env python3
"""Validate an OpenLoader schema-v2 manifest: one section file, or a directory of them.

Stdlib only (Python 3.11+). Same rules as the core's loader
(core/include/openloader_internal/hook_service.h) and docs/design/manifest-schema.md.
Exit status: 0 valid, 1 invalid, 2 usage error. Warnings do not fail.

  python3 validate_manifest.py <file-or-dir> [--fakegame]

--fakegame (implied for any path under manifests/fakegame/) requires side = "fakegame",
so a real-image manifest (side = "client") can never pass as an open fakegame manifest.
"""

from __future__ import annotations

import argparse
import re
import sys
import tomllib
from dataclasses import dataclass, field
from pathlib import Path

SCHEMA_VERSION = 2
TOP_KEYS = {"schema_version", "image", "build", "entry"}
IMAGE_KEYS = {"key", "sha256"}
BUILD_KEYS = {"time_date_stamp", "size_of_image"}
ENTRY_KEYS = {"name", "side", "kind", "rva", "length", "mask", "sha256", "notes"}
ENTRY_REQUIRED = ("name", "side", "rva", "length", "sha256")
SIDES = ("client", "fakegame")
KINDS = ("function", "iat_slot", "pointer_slot")
MAX_LENGTH = 4096
FUNCTION_MIN_KEPT = 8
SLOT_LENGTH = 8

IMAGE_KEY_RE = re.compile(r"[A-Za-z0-9_.-]{1,64}")
NAME_RE = re.compile(r"[A-Za-z0-9_.-]{1,64}")
SECTION_RE = re.compile(r"[a-z][a-z0-9_]{0,31}")
SHA256_RE = re.compile(r"[0-9a-f]{64}")
MASK_RE = re.compile(r"(?:00|ff)+")
NOTES_RE = re.compile(r"[\x20-\x7e]{0,200}")


@dataclass
class Report:
    errors: list[str] = field(default_factory=list)
    warnings: list[str] = field(default_factory=list)
    entries: dict[str, str] = field(default_factory=dict)  # name -> section

    @property
    def ok(self) -> bool:
        return not self.errors


def _is_u32(value) -> bool:
    return isinstance(value, int) and not isinstance(value, bool) and 0 <= value <= 0xFFFFFFFF


def _check_entry(where: str, entry, fakegame: bool, report: Report) -> None:
    if not isinstance(entry, dict):
        report.errors.append(f"{where}: [[entry]] must be a table")
        return
    if unknown := sorted(set(entry) - ENTRY_KEYS):
        report.errors.append(f"{where}: unknown key {unknown[0]!r} (manifests are hash-only)")
    for key in ENTRY_REQUIRED:
        if key not in entry:
            report.errors.append(f"{where}: missing {key!r}")
    if report.errors and any(e.startswith(where) for e in report.errors):
        return
    name, side, kind = entry["name"], entry["side"], entry.get("kind", "function")
    where = f"{where} {name!r}" if isinstance(name, str) else where
    if not isinstance(name, str) or not NAME_RE.fullmatch(name):
        report.errors.append(f"{where}: name must be 1..64 of [A-Za-z0-9_.-]")
    if side not in SIDES:
        report.errors.append(f"{where}: side must be one of {', '.join(SIDES)}")
    elif fakegame and side != "fakegame":
        report.errors.append(f"{where}: open fakegame manifests need side = \"fakegame\"")
    if kind not in KINDS:
        report.errors.append(f"{where}: kind must be one of {', '.join(KINDS)}")
    rva, length = entry["rva"], entry["length"]
    if not _is_u32(rva):
        report.errors.append(f"{where}: rva must be an integer 0..0xFFFFFFFF")
    if not isinstance(length, int) or isinstance(length, bool) or not 1 <= length <= MAX_LENGTH:
        report.errors.append(f"{where}: length must be 1..{MAX_LENGTH}")
        return
    if _is_u32(rva) and rva + length > 0x100000000:
        report.errors.append(f"{where}: rva + length passes 4 GiB")
    sha = entry["sha256"]
    if not isinstance(sha, str) or not SHA256_RE.fullmatch(sha):
        report.errors.append(f"{where}: sha256 must be 64 lowercase hex digits")
    mask = entry.get("mask")
    kept = length
    if mask is not None:
        if not isinstance(mask, str) or len(mask) != 2 * length or not MASK_RE.fullmatch(mask):
            report.errors.append(f"{where}: mask must be exactly {2 * length} hex digits of 00/ff pairs")
            return
        kept = sum(1 for i in range(0, len(mask), 2) if mask[i:i + 2] == "ff")
    if kind == "function" and (length < FUNCTION_MIN_KEPT or kept < FUNCTION_MIN_KEPT):
        report.errors.append(f"{where}: a function entry needs >= {FUNCTION_MIN_KEPT} unmasked bytes")
    if kind in ("iat_slot", "pointer_slot"):
        if length != SLOT_LENGTH:
            report.errors.append(f"{where}: a slot entry is exactly {SLOT_LENGTH} bytes")
        elif kept == 0:
            report.warnings.append(f"{where}: fully masked slot is bounds-checked only")
    notes = entry.get("notes")
    if notes is not None and (not isinstance(notes, str) or not NOTES_RE.fullmatch(notes)):
        report.errors.append(f"{where}: notes must be <= 200 printable ASCII characters")


def check_section(path: Path, fakegame: bool, report: Report) -> tuple[dict, dict | None] | None:
    """Validates one section file. Returns its [image] table and its [build] table (None if absent)."""
    where = path.name
    if not SECTION_RE.fullmatch(path.stem):
        report.errors.append(f"{where}: section file stem must match [a-z][a-z0-9_]{{0,31}}")
    try:
        with path.open("rb") as stream:
            doc = tomllib.load(stream)
    except (OSError, tomllib.TOMLDecodeError) as error:
        report.errors.append(f"{where}: not readable TOML ({error})")
        return None
    if unknown := sorted(set(doc) - TOP_KEYS):
        report.errors.append(f"{where}: unknown top-level key {unknown[0]!r}")
    if doc.get("schema_version") != SCHEMA_VERSION:
        report.errors.append(f"{where}: schema_version must be {SCHEMA_VERSION}")
    image = doc.get("image")
    if not isinstance(image, dict):
        report.errors.append(f"{where}: [image] table with key is required")
        image = {}
    else:
        if unknown := sorted(set(image) - IMAGE_KEYS):
            report.errors.append(f"{where}: unknown [image] key {unknown[0]!r}")
        if not isinstance(image.get("key"), str) or not IMAGE_KEY_RE.fullmatch(image["key"]):
            report.errors.append(f"{where}: [image] key must be 1..64 of [A-Za-z0-9_.-]")
        if "sha256" in image and (not isinstance(image["sha256"], str) or not SHA256_RE.fullmatch(image["sha256"])):
            report.errors.append(f"{where}: [image] sha256 must be 64 lowercase hex digits")
    build = doc.get("build") if "build" in doc else None
    if build is not None:
        if not isinstance(build, dict):
            report.errors.append(f"{where}: [build] must be a table")
            build = None
        elif set(build) != BUILD_KEYS or not all(_is_u32(build[k]) for k in BUILD_KEYS):
            report.errors.append(f"{where}: [build] needs exactly time_date_stamp and size_of_image (u32)")
    entries = doc.get("entry", [])
    if not isinstance(entries, list):
        report.errors.append(f"{where}: entry must be an array of tables ([[entry]])")
        entries = []
    if not entries:
        report.warnings.append(f"{where}: section has no entries")
    for index, entry in enumerate(entries, 1):
        _check_entry(f"{where} entry #{index}", entry, fakegame, report)
        name = entry.get("name") if isinstance(entry, dict) else None
        if isinstance(name, str):
            if name in report.entries:
                report.errors.append(f"{where}: duplicate entry name {name!r} (also in {report.entries[name]})")
            else:
                report.entries[name] = path.stem
    return image, build


def _under_manifests_fakegame(target: Path) -> bool:
    parts = target.resolve().parts
    return any(parts[i] == "manifests" and parts[i + 1] == "fakegame" for i in range(len(parts) - 1))


def validate(target: str | Path, fakegame: bool = False) -> Report:
    report = Report()
    target = Path(target)
    fakegame = fakegame or _under_manifests_fakegame(target)
    if target.is_dir():
        files = sorted((p for p in target.iterdir() if p.is_file() and p.suffix == ".toml"), key=lambda p: p.name.encode())
        if not files:
            report.errors.append(f"{target}: no *.toml section files")
            return report
    elif target.is_file():
        files = [target]
    else:
        report.errors.append(f"{target}: no such file or directory")
        return report
    keys, hashes, builds = set(), set(), set()
    for path in files:
        tables = check_section(path, fakegame, report)
        if tables is None:
            continue
        image, build = tables
        keys.add(image.get("key"))
        if image.get("sha256") is not None:  # identical in every section that has it
            hashes.add(image["sha256"])
        if build is not None:
            builds.add((build.get("time_date_stamp"), build.get("size_of_image")))
    if len(keys) > 1:
        report.errors.append("sections disagree on [image] key")
    if len(hashes) > 1:
        report.errors.append("sections disagree on [image] sha256")
    if len(builds) > 1:
        report.errors.append("sections disagree on [build]")
    return report


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Validate a schema-v2 manifest section file or directory.")
    parser.add_argument("target")
    parser.add_argument("--fakegame", action="store_true", help="require side = \"fakegame\"")
    try:
        args = parser.parse_args(argv)
    except SystemExit:
        return 2
    report = validate(args.target, args.fakegame)
    for warning in report.warnings:
        print(f"warning: {warning}")
    for error in report.errors:
        print(f"error: {error}")
    print(f"manifest: {'valid' if report.ok else 'INVALID'}, {len(report.entries)} entries")
    return 0 if report.ok else 1


if __name__ == "__main__":
    sys.exit(main())
