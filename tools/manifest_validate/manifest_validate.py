#!/usr/bin/env python3
"""Validate OpenLoader schema-v2 manifests: hash-only, ownership-checked, duplicate-free.

Stdlib only (Python 3.11+). The structural rules follow docs/design/manifest-schema.md and
manifests/schema/schema-v2.json. This tool adds the repository rules on top of them:

  * hash-only: no raw-byte keys, no byte runs, escapes or blobs anywhere in the file (comments too)
  * section ownership: every manifests/fakegame/ section file has exactly one owning lane
  * key consistency: one [image] key / sha256 / [build] per manifest, fakegame keys only
  * duplicates: no repeated site name, RVA or overlapping range inside one manifest

Each FILE argument is one manifest. A DIRECTORY argument is one manifest made of every *.toml
directly inside it, merged (the core's directory layout). Separate manifests that share an
[image] key are cross-checked and reported as warnings.

  python3 manifest_validate.py [--fakegame] [--allow-placeholders] [--ownership PATH [--lane NAME]]
                               [--strict] [--format text|json] PATH...

Exit status: 0 valid, 1 invalid, 2 usage error. Warnings fail only with --strict.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
import tomllib
from dataclasses import dataclass, field
from pathlib import Path

SCHEMA_VERSION = 2
TOP_KEYS = frozenset({"schema_version", "image", "build", "entry"})
IMAGE_KEYS = frozenset({"key", "sha256"})
BUILD_KEYS = frozenset({"time_date_stamp", "size_of_image"})
ENTRY_KEYS = frozenset({"name", "side", "kind", "rva", "length", "mask", "sha256", "notes"})
ENTRY_REQUIRED = ("name", "side", "rva", "length", "sha256")
SIDES = ("client", "fakegame")
KINDS = ("function", "iat_slot", "pointer_slot")
SLOT_KINDS = ("iat_slot", "pointer_slot")
MAX_LENGTH = 4096
FUNCTION_MIN_KEPT = 8
SLOT_LENGTH = 8
U32_MAX = 0xFFFFFFFF
MAX_FILE_BYTES = 1 << 20
FAKEGAME_KEY_PREFIX = "fakegame"
PLACEHOLDER_SHA256 = "0" * 64

IMAGE_KEY_RE = re.compile(r"[A-Za-z0-9_.-]{1,64}")
NAME_RE = re.compile(r"[A-Za-z0-9_.-]{1,64}")
SECTION_RE = re.compile(r"[a-z][a-z0-9_]{0,31}")
SHA256_RE = re.compile(r"[0-9a-f]{64}")
MASK_RE = re.compile(r"(?:00|ff)+")
NOTES_RE = re.compile(r"[\x20-\x7e]{0,200}")

# Key names that only ever carry image content. Any unknown key is already an error; these get a
# sharper message because they are the usual way raw bytes are pasted into a manifest.
RAW_KEY_RE = re.compile(
    r"(?:expected|raw|orig(?:inal)?|old|new|patch|code|image|prologue)?[_-]?"
    r"(?:bytes?|hex|data|pattern|signature|sig|blob|dump|disasm|asm|code|text|strings?|opcodes?)",
    re.IGNORECASE)

# Text-level hash-only rules. Applied to every line, comments included. The values of sha256 and
# mask keys are the only long hex the format allows, so they are blanked before the scan.
_ALLOWED_VALUE_RE = re.compile(r"""^(\s*(?:sha256|mask)\s*=\s*)(["'])[0-9a-f]*\2""")
_HEX_BYTE_RUN_RE = re.compile(r"(?<![0-9A-Za-z])(?:[0-9A-Fa-f]{2}[ ,:-]+){3,}[0-9A-Fa-f]{2}(?![0-9A-Za-z])")
_HEX_LIST_RE = re.compile(r"(?:0x[0-9A-Fa-f]{1,2}\s*,\s*){3,}0x[0-9A-Fa-f]{1,2}(?![0-9A-Fa-f])")
_ESCAPE_RUN_RE = re.compile(r"(?:\\x[0-9A-Fa-f]{2}){2,}|(?:\\u[0-9A-Fa-f]{4}){2,}")
_LONG_HEX_RE = re.compile(r"(?<![0-9A-Za-z])(?:0x)?[0-9A-Fa-f]{16,}(?![0-9A-Za-z])")
_BASE64_RE = re.compile(r"[A-Za-z0-9+/]{40,}={0,2}")


def _looks_base64(token: str) -> bool:
    """Long, and mixed like encoded bytes are (a long identifier or path is not)."""
    return ("+" in token or "/" in token or any(c.isdigit() for c in token)) and \
        any(c.isupper() for c in token) and any(c.islower() for c in token)
_NOTES_BYTES_RE = re.compile(r"(?<![0-9A-Za-z])(?:[0-9A-Fa-f]{2}[ ,:-]?){4,}(?![0-9A-Za-z])")

ERROR, WARNING = "error", "warning"


@dataclass(frozen=True)
class Finding:
    level: str
    rule: str
    where: str  # "path" or "path:line"
    message: str

    def __str__(self) -> str:
        return f"{self.where}: {self.level}: {self.rule}: {self.message}"


@dataclass
class Site:
    name: str
    kind: str
    rva: int
    length: int
    section: str
    where: str
    placeholder: bool = False  # zero hash
    unplaced: bool = False     # rva 0 / length 1: never compared for duplicate RVAs


@dataclass
class Manifest:
    """One manifest: a single section file or a directory of them."""
    label: str
    image_key: str | None = None
    sites: list[Site] = field(default_factory=list)
    sections: list[str] = field(default_factory=list)
    owners: dict[str, str] = field(default_factory=dict)  # section path -> lane


@dataclass
class Report:
    findings: list[Finding] = field(default_factory=list)
    manifests: list[Manifest] = field(default_factory=list)

    def add(self, level: str, rule: str, where: str, message: str) -> None:
        self.findings.append(Finding(level, rule, where, message))

    @property
    def errors(self) -> list[Finding]:
        return [f for f in self.findings if f.level == ERROR]

    @property
    def warnings(self) -> list[Finding]:
        return [f for f in self.findings if f.level == WARNING]

    def ok(self, strict: bool = False) -> bool:
        return not self.errors and not (strict and self.warnings)


@dataclass(frozen=True)
class Options:
    fakegame: bool = False
    allow_placeholders: bool = False
    ownership: "Ownership | None" = None
    lane: str | None = None


def _is_u32(value) -> bool:
    return isinstance(value, int) and not isinstance(value, bool) and 0 <= value <= U32_MAX


def _is_int(value) -> bool:
    return isinstance(value, int) and not isinstance(value, bool)


# ---------------------------------------------------------------------------------------------
# Section ownership (.ownership/wave-*.toml)


class OwnershipError(ValueError):
    """An ownership map cannot be read."""


@dataclass
class Ownership:
    """Lane ownership of repository paths, from one wave map or a directory of them.

    A later wave (file name order) that names a path replaces the owners an earlier wave gave it.
    """
    root: Path
    waves: list[tuple[str, dict[str, list[str]]]]  # (wave file name, {lane: owned paths})

    @classmethod
    def load(cls, path: str | Path) -> "Ownership":
        path = Path(path)
        if path.is_dir():
            files = sorted(path.glob("wave-*.toml"), key=lambda p: _wave_order(p.name))
            root = path.resolve().parent
        elif path.is_file():
            files = [path]
            root = path.resolve().parent.parent
        else:
            raise OwnershipError(f"{path}: no such ownership map")
        if not files:
            raise OwnershipError(f"{path}: no wave-*.toml ownership maps")
        waves = []
        for file in files:
            try:
                doc = tomllib.loads(file.read_text(encoding="utf-8"))
            except (OSError, UnicodeDecodeError, tomllib.TOMLDecodeError) as error:
                raise OwnershipError(f"{file.name}: unreadable ({error})") from None
            lanes = doc.get("lanes")
            if not isinstance(lanes, dict):
                raise OwnershipError(f"{file.name}: no [lanes.*] tables")
            owned = {}
            for lane, table in lanes.items():
                paths = table.get("owned") if isinstance(table, dict) else None
                if not isinstance(paths, list) or not all(isinstance(p, str) for p in paths):
                    raise OwnershipError(f"{file.name}: lane {lane!r} has no owned = [...] list")
                owned[lane] = paths
            waves.append((file.name, owned))
        return cls(root, waves)

    def owners(self, rel_path: str) -> tuple[str | None, list[str]]:
        """(wave that decides, lanes owning rel_path in it). No wave names it: (None, [])."""
        for wave, lanes in reversed(self.waves):
            found = sorted(lane for lane, paths in lanes.items() if any(_covers(p, rel_path) for p in paths))
            if found:
                return wave, found
        return None, []


def _wave_order(name: str):
    number = re.search(r"\d+", name)
    return (int(number.group()) if number else -1, name)


def _covers(owned: str, path: str) -> bool:
    return path == owned or (owned.endswith("/") and path.startswith(owned))


def _repo_relative(path: Path, root: Path) -> str | None:
    try:
        return path.resolve().relative_to(root).as_posix()
    except ValueError:
        return None


# ---------------------------------------------------------------------------------------------
# Line locating, so findings point at the offending line.


class _Lines:
    def __init__(self, text: str) -> None:
        self.lines = text.splitlines()
        self.entry_lines = [i for i, line in enumerate(self.lines, 1) if line.strip().startswith("[[entry]]")]

    def entry(self, index: int) -> int:
        return self.entry_lines[index] if index < len(self.entry_lines) else 0

    def key(self, entry_index: int | None, key: str) -> int:
        start = self.entry(entry_index) if entry_index is not None else 1
        end = (self.entry(entry_index + 1) or len(self.lines) + 1) if entry_index is not None else len(self.lines) + 1
        pattern = re.compile(rf"""^\s*["']?{re.escape(key)}["']?\s*=""")
        for number in range(max(start, 1), end):
            if pattern.match(self.lines[number - 1]):
                return number
        return start or 0


def _at(path: Path, line: int) -> str:
    return f"{path}:{line}" if line else str(path)


# ---------------------------------------------------------------------------------------------
# Hash-only text rules


def check_hash_only_text(path: Path, text: str, report: Report) -> None:
    """Rejects anything that looks like image content, anywhere in the file."""
    for number, line in enumerate(text.splitlines(), 1):
        if any(ord(ch) > 0x7E or (ord(ch) < 0x20 and ch != "\t") for ch in line):
            report.add(ERROR, "MV-ASCII", _at(path, number), "manifests are printable ASCII only")
            continue
        scrubbed = _ALLOWED_VALUE_RE.sub(lambda m: m.group(1) + '""', line)
        for rule, pattern, what in (
                ("MV-HEXRUN", _HEX_BYTE_RUN_RE, "byte run"),
                ("MV-HEXRUN", _HEX_LIST_RE, "0x byte list"),
                ("MV-HEXRUN", _ESCAPE_RUN_RE, "escaped byte run"),
                ("MV-HEXRUN", _LONG_HEX_RE, "long hex literal"),
                ("MV-BLOB", _BASE64_RE, "base64-like blob")):
            hits = [m.group() for m in pattern.finditer(scrubbed)]
            if pattern is _BASE64_RE:
                hits = [h for h in hits if _looks_base64(h)]
            if hits:
                report.add(ERROR, rule, _at(path, number),
                           f"{what} outside sha256/mask (manifests are hash-only: length, mask and sha256)")
                break


# ---------------------------------------------------------------------------------------------
# Structural checks


def _is_unplaced(entry: dict) -> bool:
    """rva 0 / length 1: a site whose location is not known yet."""
    return entry.get("rva") == 0 and entry.get("length") == 1 and "mask" not in entry


def _check_shape(entry: dict, kind: str, length: int, label: str, bad, report: Report, here: str) -> None:
    """Range, mask and minimum-unmasked-byte rules of one entry."""
    rva = entry["rva"]
    if rva + length > U32_MAX + 1:
        bad("rva", "rva + length passes 4 GiB")
    mask = entry.get("mask")
    kept = length
    if mask is not None:
        if not isinstance(mask, str) or len(mask) != 2 * length or not MASK_RE.fullmatch(mask):
            bad("mask", f"mask must be exactly {2 * length} hex digits of 00/ff pairs")
            return
        kept = sum(mask[i:i + 2] == "ff" for i in range(0, len(mask), 2))
        if kept == length:
            report.add(WARNING, "MV-MASK", here,
                       f"{label}: mask keeps every byte; omit it")
    if kind == "function" and (length < FUNCTION_MIN_KEPT or kept < FUNCTION_MIN_KEPT):
        bad("length", f"a function entry needs >= {FUNCTION_MIN_KEPT} unmasked bytes")
    if kind in SLOT_KINDS:
        if length != SLOT_LENGTH:
            bad("length", f"a slot entry is exactly {SLOT_LENGTH} bytes")
        elif kept == 0:
            report.add(WARNING, "MV-MASK", here, f"{label}: fully masked slot is bounds-checked only")


def _check_entry(path: Path, lines: _Lines, index: int, entry, section: str, options: Options,
                 report: Report) -> Site | None:
    here = _at(path, lines.entry(index))
    if not isinstance(entry, dict):
        report.add(ERROR, "MV-SCHEMA", here, f"entry #{index + 1} must be a table")
        return None
    label = f"entry #{index + 1}"
    if isinstance(entry.get("name"), str):
        label += f" {entry['name']!r}"
    before = len(report.errors)

    for key in sorted(set(entry) - ENTRY_KEYS):
        rule, why = ("MV-RAWBYTES", "carries image content") if RAW_KEY_RE.fullmatch(key) else ("MV-KEY", "unknown key")
        report.add(ERROR, rule, _at(path, lines.key(index, key)), f"{label}: {why} {key!r} (manifests are hash-only)")
    for key in ENTRY_REQUIRED:
        if key not in entry:
            report.add(ERROR, "MV-SCHEMA", here, f"{label}: missing {key!r}")
    if len(report.errors) > before:
        return None

    def bad(key: str, message: str, rule: str = "MV-SCHEMA") -> None:
        report.add(ERROR, rule, _at(path, lines.key(index, key)), f"{label}: {message}")

    name, side, kind = entry["name"], entry["side"], entry.get("kind", "function")
    rva, length, sha = entry["rva"], entry["length"], entry["sha256"]
    if not isinstance(name, str) or not NAME_RE.fullmatch(name):
        bad("name", "name must be 1..64 of [A-Za-z0-9_.-]")
    if side not in SIDES:
        bad("side", f"side must be one of {', '.join(SIDES)}")
    elif options.fakegame and side != "fakegame":
        bad("side", 'open fakegame manifests need side = "fakegame"', "MV-FAKEGAME")
    if kind not in KINDS:
        bad("kind", f"kind must be one of {', '.join(KINDS)}")
    if not _is_u32(rva):
        bad("rva", "rva must be an integer 0..0xFFFFFFFF")
    if not _is_int(length) or not 1 <= length <= MAX_LENGTH:
        bad("length", f"length must be 1..{MAX_LENGTH}")
    if not isinstance(sha, str) or not SHA256_RE.fullmatch(sha):
        bad("sha256", "sha256 must be 64 lowercase hex digits")
    notes = entry.get("notes")
    if notes is not None:
        if not isinstance(notes, str) or not NOTES_RE.fullmatch(notes):
            bad("notes", "notes must be <= 200 printable ASCII characters")
        elif _NOTES_BYTES_RE.search(notes):
            bad("notes", "notes look like a byte sequence (manifests are hash-only)", "MV-RAWBYTES")
    if len(report.errors) > before:
        return None

    # A zero hash marks a placeholder: the hash is produced at build time (or the site is not
    # placed yet). It proves nothing about the image, so it is an error unless explicitly allowed.
    if sha == PLACEHOLDER_SHA256:
        unplaced = _is_unplaced(entry) and kind == "function"
        level = WARNING if options.allow_placeholders else ERROR
        shape = "rva 0, length 1, zero hash" if unplaced else "zero hash"
        report.add(level, "MV-PLACEHOLDER", here, f"{label}: placeholder ({shape}) proves nothing and cannot attach")
        if not unplaced:
            _check_shape(entry, kind, length, label, bad, report, here)
        if len(report.errors) > before:
            return None
        return Site(name, kind, rva, length, section, here, placeholder=True, unplaced=unplaced)

    _check_shape(entry, kind, length, label, bad, report, here)
    if len(report.errors) > before:
        return None
    return Site(name, kind, rva, length, section, here)


def check_section(path: Path, options: Options, report: Report) -> tuple[dict, dict | None, list[Site]] | None:
    """Validates one section file. Returns ([image], [build] or None, sites) or None if unreadable."""
    if not SECTION_RE.fullmatch(path.stem):
        report.add(ERROR, "MV-SECTION", str(path), "section file stem must match [a-z][a-z0-9_]{0,31}")
    try:
        data = path.read_bytes()
    except OSError as error:
        report.add(ERROR, "MV-TOML", str(path), f"unreadable ({error.strerror})")
        return None
    if len(data) > MAX_FILE_BYTES:
        report.add(ERROR, "MV-SIZE", str(path), f"larger than {MAX_FILE_BYTES} bytes")
        return None
    if b"\0" in data:
        report.add(ERROR, "MV-BINARY", str(path), "binary content (manifests are hash-only text)")
        return None
    try:
        text = data.decode("ascii")
    except UnicodeDecodeError:
        text = data.decode("utf-8", "replace")
    check_hash_only_text(path, text, report)
    try:
        doc = tomllib.loads(text)
    except tomllib.TOMLDecodeError as error:
        line = re.search(r"line (\d+)", str(error))
        report.add(ERROR, "MV-TOML", _at(path, int(line.group(1)) if line else 0), "not valid TOML")
        return None
    lines = _Lines(text)

    for key in sorted(set(doc) - TOP_KEYS):
        rule = "MV-RAWBYTES" if RAW_KEY_RE.fullmatch(key) else "MV-KEY"
        report.add(ERROR, rule, _at(path, lines.key(None, key)), f"unknown top-level key {key!r} (manifests are hash-only)")
    if doc.get("schema_version") != SCHEMA_VERSION:
        report.add(ERROR, "MV-SCHEMA", _at(path, lines.key(None, "schema_version")),
                   f"schema_version must be {SCHEMA_VERSION}")

    image = doc.get("image")
    if not isinstance(image, dict):
        report.add(ERROR, "MV-IDENTITY", str(path), "[image] table with key is required")
        image = {}
    else:
        for key in sorted(set(image) - IMAGE_KEYS):
            rule = "MV-RAWBYTES" if RAW_KEY_RE.fullmatch(key) else "MV-KEY"
            report.add(ERROR, rule, str(path), f"unknown [image] key {key!r}")
        key = image.get("key")
        if not isinstance(key, str) or not IMAGE_KEY_RE.fullmatch(key):
            report.add(ERROR, "MV-IDENTITY", str(path), "[image] key must be 1..64 of [A-Za-z0-9_.-]")
        elif options.fakegame and not key.startswith(FAKEGAME_KEY_PREFIX):
            report.add(ERROR, "MV-FAKEGAME", str(path), f"open fakegame manifests need an [image] key starting "
                       f"with {FAKEGAME_KEY_PREFIX!r}")
        if "sha256" in image and (not isinstance(image["sha256"], str) or not SHA256_RE.fullmatch(image["sha256"])):
            report.add(ERROR, "MV-IDENTITY", str(path), "[image] sha256 must be 64 lowercase hex digits")

    build = doc.get("build")
    if build is not None:
        if not isinstance(build, dict) or set(build) != BUILD_KEYS or not all(_is_u32(build[k]) for k in BUILD_KEYS):
            report.add(ERROR, "MV-SCHEMA", str(path), "[build] needs exactly time_date_stamp and size_of_image (u32)")
            build = None

    entries = doc.get("entry", [])
    if not isinstance(entries, list):
        report.add(ERROR, "MV-SCHEMA", str(path), "entry must be an array of tables ([[entry]])")
        entries = []
    if not entries:
        report.add(WARNING, "MV-EMPTY", str(path), "section has no entries")
    sites = []
    for index, entry in enumerate(entries):
        site = _check_entry(path, lines, index, entry, path.stem, options, report)
        if site is not None:
            sites.append(site)
    return image, build, sites


# ---------------------------------------------------------------------------------------------
# Duplicate and overlap checks


def check_sites(sites: list[Site], report: Report, level: str = ERROR, scope: str = "") -> None:
    """Duplicate names, duplicate RVAs and overlapping ranges among `sites`."""
    suffix = f" ({scope})" if scope else ""
    by_name: dict[str, Site] = {}
    for site in sites:
        if site.name in by_name:
            first = by_name[site.name]
            report.add(level, "MV-DUP-NAME", site.where,
                       f"site {site.name!r} repeats {first.section}/{first.name}{suffix}")
        else:
            by_name[site.name] = site
    real = sorted((s for s in sites if not s.unplaced), key=lambda s: (s.rva, s.length, s.name))
    for previous, current in zip(real, real[1:]):
        if current.rva == previous.rva:
            report.add(level, "MV-DUP-RVA", current.where,
                       f"{current.section}/{current.name} has the same rva 0x{current.rva:08x} as "
                       f"{previous.section}/{previous.name}{suffix}")
        elif current.rva < previous.rva + previous.length:
            report.add(level, "MV-OVERLAP", current.where,
                       f"{current.section}/{current.name} starts inside {previous.section}/{previous.name} "
                       f"(0x{previous.rva:08x}+{previous.length}){suffix}")


def check_prefixes(sites: list[Site], sections: set[str], report: Report) -> None:
    """A dotted name ('input.key_state') whose prefix names another section is likely misfiled."""
    for site in sites:
        prefix = site.name.split(".", 1)[0] if "." in site.name else None
        if prefix and prefix != site.section and prefix in sections:
            report.add(WARNING, "MV-SECTION-PREFIX", site.where,
                       f"{site.name!r} is in section {site.section!r} but its prefix names section {prefix!r}")


# ---------------------------------------------------------------------------------------------
# Ownership


def check_ownership(path: Path, options: Options, manifest: Manifest, report: Report) -> None:
    ownership = options.ownership
    if ownership is None:
        return
    rel = _repo_relative(path, ownership.root)
    if rel is None:
        report.add(ERROR, "MV-OWNER", str(path), "outside the repository the ownership map belongs to")
        return
    wave, lanes = ownership.owners(rel)
    if not lanes:
        report.add(ERROR, "MV-OWNER", str(path), f"{rel} is owned by no lane")
        return
    if len(lanes) > 1:
        report.add(ERROR, "MV-OWNER", str(path), f"{rel} is owned by {len(lanes)} lanes in {wave}: {', '.join(lanes)}")
        return
    manifest.owners[rel] = lanes[0]
    if options.lane and lanes[0] != options.lane:
        report.add(ERROR, "MV-OWNER", str(path), f"{rel} is owned by {lanes[0]}, not {options.lane}")


# ---------------------------------------------------------------------------------------------
# Manifest-level validation


def _under_manifests_fakegame(target: Path) -> bool:
    parts = target.resolve().parts
    return any(parts[i] == "manifests" and parts[i + 1] == "fakegame" for i in range(len(parts) - 1))


def validate_manifest(target: Path, options: Options, report: Report) -> Manifest | None:
    """Validates one manifest (a section file or a directory of section files)."""
    if options.fakegame is False and _under_manifests_fakegame(target):
        options = Options(True, options.allow_placeholders, options.ownership, options.lane)
    if target.is_dir():
        files = sorted((p for p in target.iterdir() if p.is_file() and p.suffix == ".toml"), key=lambda p: p.name.encode())
        if not files:
            report.add(ERROR, "MV-USAGE", str(target), "no *.toml section files")
            return None
    elif target.is_file():
        files = [target]
    else:
        report.add(ERROR, "MV-USAGE", str(target), "no such file or directory")
        return None

    manifest = Manifest(str(target))
    keys, hashes, builds = {}, {}, {}
    for path in files:
        result = check_section(path, options, report)
        check_ownership(path, options, manifest, report)
        if result is None:
            continue
        image, build, sites = result
        manifest.sections.append(path.stem)
        manifest.sites += sites
        if isinstance(image.get("key"), str):
            keys.setdefault(image["key"], path.name)
        if isinstance(image.get("sha256"), str):
            hashes.setdefault(image["sha256"], path.name)
        if build is not None:
            builds.setdefault((build["time_date_stamp"], build["size_of_image"]), path.name)
    for what, values in (("[image] key", keys), ("[image] sha256", hashes), ("[build]", builds)):
        if len(values) > 1:
            report.add(ERROR, "MV-IDENTITY", str(target),
                       f"sections disagree on {what} ({', '.join(sorted(values.values()))})")
    manifest.image_key = next(iter(keys)) if len(keys) == 1 else None
    check_sites(manifest.sites, report)
    check_prefixes(manifest.sites, set(manifest.sections), report)
    return manifest


def validate(targets: list[str | Path], options: Options = Options()) -> Report:
    report = Report()
    for target in targets:
        manifest = validate_manifest(Path(target), options, report)
        if manifest is not None:
            report.manifests.append(manifest)
    # Separate manifests with one [image] key would collide if a host merged them: warn.
    groups: dict[str, list[Manifest]] = {}
    for manifest in report.manifests:
        if manifest.image_key:
            groups.setdefault(manifest.image_key, []).append(manifest)
    for key, members in sorted(groups.items()):
        if len(members) > 1:
            check_sites([site for m in members for site in m.sites], report, WARNING, f"shared image key {key!r}")
    return report


def _summary(report: Report, strict: bool) -> dict:
    return {
        "valid": report.ok(strict),
        "errors": len(report.errors),
        "warnings": len(report.warnings),
        "manifests": [
            {"path": m.label, "image_key": m.image_key, "sections": m.sections, "entries": len(m.sites),
             "placeholders": sum(s.placeholder for s in m.sites), "owners": m.owners}
            for m in report.manifests
        ],
        "findings": [{"level": f.level, "rule": f.rule, "where": f.where, "message": f.message}
                     for f in report.findings],
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="manifest_validate.py", description=__doc__.split("\n\n")[0])
    parser.add_argument("paths", nargs="+", metavar="PATH", help="section file (one manifest) or directory (merged)")
    parser.add_argument("--fakegame", action="store_true",
                        help='require side = "fakegame" and a fakegame [image] key (implied under manifests/fakegame/)')
    parser.add_argument("--allow-placeholders", action="store_true",
                        help="report rva 0 / length 1 / zero-hash placeholder entries as warnings, not errors")
    parser.add_argument("--ownership", metavar="PATH", help="wave-*.toml ownership map, or the directory holding them")
    parser.add_argument("--lane", help="with --ownership: every section must be owned by this lane")
    parser.add_argument("--strict", action="store_true", help="warnings fail too")
    parser.add_argument("--format", choices=("text", "json"), default="text")
    try:
        args = parser.parse_args(argv)
    except SystemExit as exit_:
        return 0 if exit_.code == 0 else 2
    if args.lane and not args.ownership:
        print("error: --lane needs --ownership", file=sys.stderr)
        return 2
    try:
        ownership = Ownership.load(args.ownership) if args.ownership else None
    except OwnershipError as error:
        print(f"error: {error}", file=sys.stderr)
        return 2
    report = validate(args.paths, Options(args.fakegame, args.allow_placeholders, ownership, args.lane))
    if args.format == "json":
        print(json.dumps(_summary(report, args.strict), indent=2, sort_keys=True))
    else:
        for finding in report.findings:
            print(finding)
        entries = sum(len(m.sites) for m in report.manifests)
        verdict = "valid" if report.ok(args.strict) else "INVALID"
        print(f"manifest_validate: {verdict}: {len(report.manifests)} manifests, {entries} entries, "
              f"{len(report.errors)} errors, {len(report.warnings)} warnings")
    return 0 if report.ok(args.strict) else 1


if __name__ == "__main__":
    sys.exit(main())
