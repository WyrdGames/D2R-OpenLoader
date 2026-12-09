#!/usr/bin/env python3
"""Hash-only offline manifest scanner: resolve anchors, emit draft sections, diff two builds."""

from __future__ import annotations

import argparse
import json
import re
import sys
import tomllib
from dataclasses import dataclass, field
from pathlib import Path

import crt
import xref
from pe64 import Function, PeError, PeImage

ANCHOR_SCHEMA = 1
MANIFEST_SCHEMA = 2
SIDES = ("client", "fakegame")
ANCHOR_KEYS = frozenset(("name", "section", "strings", "length", "mask", "sha256"))
# What a site is, apart from where it is. Equal content at another rva is a shift.
CONTENT_FIELDS = ("side", "kind", "length", "mask", "sha256")
DIFF_FIELDS = ("section", "rva") + CONTENT_FIELDS
_NAME = re.compile(r"[A-Za-z0-9_.-]{1,64}")
_SECTION = re.compile(r"[a-z][a-z0-9_]{0,31}")
_DIGEST = re.compile(r"[0-9a-f]{64}")
_IMAGE_KEY = re.compile(r"[A-Za-z0-9_.-]{1,64}")

EXIT_CLEAN, EXIT_REVIEW, EXIT_ERROR = 0, 1, 2


REPO_ROOT = Path(__file__).resolve().parents[2]
IN_REPO_OUTPUT = REPO_ROOT / "manifests" / "fakegame"


class ScanError(ValueError):
    """An anchor file or manifest directory is unusable."""


@dataclass(frozen=True)
class Anchor:
    name: str
    section: str
    strings: tuple[str, ...]
    length: int | None = None
    mask: str | None = None
    sha256: str | None = None


@dataclass(frozen=True)
class Resolution:
    anchor: Anchor
    status: str  # ok, drifted, missing, ambiguous or unusable
    function: Function | None = None
    fingerprint: xref.Fingerprint | None = None
    detail: str = ""


def _anchor(table: dict, index: int) -> Anchor:
    where = f"anchor #{index}"
    if unknown := sorted(set(table) - ANCHOR_KEYS):
        raise ScanError(f"{where}: unknown key {unknown[0]!r} (anchor files are hash-only)")
    name, section, strings = table.get("name"), table.get("section"), table.get("strings")
    if not isinstance(name, str) or not _NAME.fullmatch(name):
        raise ScanError(f"{where}: 'name' must be 1..64 of [A-Za-z0-9_.-]")
    where = f"anchor {name!r}"
    if not isinstance(section, str) or not _SECTION.fullmatch(section):
        raise ScanError(f"{where}: 'section' must be a lowercase manifest section name")
    if (not isinstance(strings, list) or not strings
            or not all(isinstance(item, str) and _DIGEST.fullmatch(item) for item in strings)):
        raise ScanError(f"{where}: 'strings' must be a non-empty list of SHA-256 hex digests")
    length, mask, digest = table.get("length"), table.get("mask"), table.get("sha256")
    if length is not None and (type(length) is not int or not xref.MIN_UNMASKED <= length <= xref.MAX_LENGTH):
        raise ScanError(f"{where}: 'length' must be {xref.MIN_UNMASKED}..{xref.MAX_LENGTH}")
    if length is None and (mask is not None or digest is not None):
        raise ScanError(f"{where}: 'mask' and 'sha256' need 'length'")
    if mask is not None:
        if not isinstance(mask, str):
            raise ScanError(f"{where}: 'mask' must be a string")
        try:
            xref.parse_mask(mask, length)
        except xref.FingerprintError as error:
            raise ScanError(f"{where}: {error}") from None
    if digest is not None and (not isinstance(digest, str) or not _DIGEST.fullmatch(digest)):
        raise ScanError(f"{where}: 'sha256' must be 64 lowercase hex digits")
    return Anchor(name, section, tuple(strings), length, mask, digest)


def _read_toml(path: Path) -> dict:
    try:
        with path.open("rb") as stream:
            return tomllib.load(stream)
    except tomllib.TOMLDecodeError as error:
        raise ScanError(f"{path.name}: {error}") from None


def load_anchors(path: str | Path) -> list[Anchor]:
    root = _read_toml(Path(path))
    if unknown := sorted(set(root) - {"schema_version", "anchor"}):
        raise ScanError(f"unknown top-level key {unknown[0]!r}")
    if root.get("schema_version") != ANCHOR_SCHEMA:
        raise ScanError(f"schema_version must be {ANCHOR_SCHEMA}")
    tables = root.get("anchor")
    if not isinstance(tables, list) or not tables or not all(isinstance(table, dict) for table in tables):
        raise ScanError("at least one [[anchor]] is required")
    anchors = [_anchor(table, index) for index, table in enumerate(tables, 1)]
    names = [anchor.name for anchor in anchors]
    if duplicates := sorted({name for name in names if names.count(name) > 1}):
        raise ScanError(f"duplicate anchor name {duplicates[0]!r}")
    return anchors


def _why_missing(anchor: Anchor, xrefs: dict) -> str:
    total = len(anchor.strings)
    if absent := sum(digest not in xrefs for digest in anchor.strings):
        return f"{absent} of {total} string hashes are unreferenced"
    if unbounded := sum(not xrefs[digest] for digest in anchor.strings):
        return f"{unbounded} of {total} strings are referenced only by code without .pdata bounds"
    return "no eligible function references all strings"


def resolve(image: PeImage, anchor: Anchor, xrefs: dict, excluded: frozenset = frozenset()) -> Resolution:
    sets = [xrefs.get(digest, frozenset()) for digest in anchor.strings]
    candidates = sorted(frozenset.intersection(*sets) - excluded)
    if not candidates:
        return Resolution(anchor, "missing", detail=_why_missing(anchor, xrefs))

    prints: dict[Function, xref.Fingerprint] = {}
    errors = []
    for function in candidates:
        try:
            prints[function] = xref.fingerprint(image, function, anchor.length, anchor.mask)
        except xref.FingerprintError as error:
            errors.append(str(error))

    if anchor.sha256:
        matching = [function for function, found in prints.items() if found.sha256 == anchor.sha256]
        if len(matching) == 1:
            return Resolution(anchor, "ok", matching[0], prints[matching[0]])
    if len(candidates) > 1:
        listing = ", ".join(
            f"0x{function.begin:08x}" + (f" sha256={prints[function].sha256}" if function in prints else "")
            for function in candidates)
        return Resolution(anchor, "ambiguous", detail=f"{len(candidates)} candidates: {listing}")
    if errors:
        return Resolution(anchor, "unusable", detail=errors[0])
    function = candidates[0]
    status = "drifted" if anchor.sha256 else "ok"
    detail = "prologue differs from the anchor file" if anchor.sha256 else ""
    return Resolution(anchor, status, function, prints[function], detail)


def render_section(image: PeImage, resolutions: list[Resolution], image_key: str, side: str = "client") -> str:
    lines = [
        "# Draft written by tools/scanner; review before use.",
        f"schema_version = {MANIFEST_SCHEMA}",
        "",
        "[image]",
        f'key = "{image_key}"',
        "",
        "[build]",
        f"time_date_stamp = 0x{image.time_date_stamp:08x}",
        f"size_of_image = 0x{image.size_of_image:08x}",
    ]
    for result in resolutions:
        lines.append("")
        if result.function is None:
            lines.append(f"# UNRESOLVED {result.anchor.name}: {result.status}")
            continue
        if result.status == "drifted":
            lines.append(f"# REVIEW {result.anchor.name}: {result.detail}")
        lines += [
            "[[entry]]",
            f'name = "{result.anchor.name}"',
            f'side = "{side}"',
            f"rva = 0x{result.function.begin:08x}",
            f"length = {result.fingerprint.length}",
        ]
        if result.fingerprint.mask_hex:
            lines.append(f'mask = "{result.fingerprint.mask_hex}"')
        lines.append(f'sha256 = "{result.fingerprint.sha256}"')
    return "\n".join(lines) + "\n"


def check_image_key(image_key: str) -> str:
    if not isinstance(image_key, str) or not _IMAGE_KEY.fullmatch(image_key):
        raise ScanError("--image-key must be 1..64 of [A-Za-z0-9_.-]")
    return image_key


def scan(image: PeImage, anchors: list[Anchor], out_dir: str | Path, excluded: frozenset = frozenset(),
         *, image_key: str, side: str = "client") -> list[Resolution]:
    """Rewrites one section file for every section the anchor file names."""
    check_image_key(image_key)
    if side not in SIDES:
        raise ScanError(f"side must be one of {', '.join(SIDES)}")
    out = check_out_dir(out_dir, side)
    for path in sorted(out.glob("*.toml")):
        section = _read_section(path)
        if section.build != image.build_key:
            raise ScanError(f"{path} belongs to build {section.build}, not {image.build_key}; use a separate --out-dir")
        if section.image_key != image_key:
            raise ScanError(f"{path} has image key {section.image_key!r}, not {image_key!r}; use a separate --out-dir")
    xrefs = xref.string_xrefs(image)
    resolutions = [resolve(image, anchor, xrefs, excluded) for anchor in anchors]
    out.mkdir(parents=True, exist_ok=True)
    for section in sorted({anchor.section for anchor in anchors}):
        members = [result for result in resolutions if result.anchor.section == section]
        text = render_section(image, members, image_key, side)
        (out / f"{section}.toml").write_text(text, encoding="ascii", newline="\n")
    return resolutions


def check_out_dir(out_dir: str | Path, side: str = "client") -> Path:
    """Inside this repository only manifests/fakegame/ may receive output; real-image output stays outside."""
    out = Path(out_dir).resolve()
    if out.is_relative_to(REPO_ROOT) and not out.is_relative_to(IN_REPO_OUTPUT):
        raise ScanError(f"{out_dir} is inside the open repository; only manifests/fakegame/ may be written here")
    if out.is_relative_to(IN_REPO_OUTPUT) and side != "fakegame":
        raise ScanError(f'{out_dir} holds open fakegame manifests; only --side fakegame output may go there')
    return out


@dataclass(frozen=True)
class Section:
    build: str | None       # "<time_date_stamp>_<size_of_image>", None without [build]
    image_key: str | None   # None without [image] key
    entries: dict           # name -> entry table


def _read_section(path: Path) -> Section:
    """One schema-v2 section file. [build] and [image] are optional here; --diff compares what is there."""
    root = _read_toml(path)
    entries: dict[str, dict] = {}
    try:
        build = root.get("build")
        build = f"{build['time_date_stamp']:08x}_{build['size_of_image']:08x}" if build is not None else None
        image = root.get("image")
        image_key = image.get("key") if isinstance(image, dict) else None
        for entry in root.get("entry", []):
            name = entry["name"]
            if not isinstance(name, str) or not _NAME.fullmatch(name):
                raise ScanError(f"{path.name}: entry name must be 1..64 of [A-Za-z0-9_.-]")
            if name in entries:
                raise ScanError(f"{path.name}: duplicate entry {name!r}")
            if type(entry.get("rva")) is not int:
                raise ScanError(f"{path.name}: entry {name!r} has no integer rva")
            entries[name] = entry
    except ScanError:
        raise
    except (KeyError, TypeError, ValueError, AttributeError) as error:
        raise ScanError(f"{path.name}: not a section manifest ({error!r})") from None
    return Section(build, image_key, entries)


@dataclass(frozen=True)
class BuildDir:
    build: str | None
    image_key: str | None
    entries: dict  # name -> entry, with "section" added


def load_manifest_dir(directory: str | Path) -> BuildDir:
    """Every section file of one build directory (or one section file), merged by site name."""
    directory = Path(directory)
    if directory.is_file():
        paths = [directory]
    else:
        paths = sorted(directory.glob("*.toml"))
    if not paths:
        raise ScanError(f"no section files in {directory}")
    sections = {path.stem: _read_section(path) for path in paths}
    builds = {section.build for section in sections.values()}
    keys = {section.image_key for section in sections.values()}
    if len(builds) > 1:
        raise ScanError(f"{directory} mixes builds: {', '.join(sorted(b or '-' for b in builds))}")
    if len(keys) > 1:
        raise ScanError(f"{directory} mixes image keys: {', '.join(sorted(k or '-' for k in keys))}")
    entries = {}
    for stem, section in sections.items():
        for name, entry in section.entries.items():
            if name in entries:
                raise ScanError(f"{directory}: entry {name!r} is in both {entries[name]['section']} and {stem}")
            entries[name] = {**entry, "section": stem}
    return BuildDir(builds.pop(), keys.pop(), entries)


def _value(entry: dict, field: str):
    if field == "kind":
        return entry.get("kind", "function")
    return entry.get(field)


def _show(field: str, value) -> str:
    if value is None:
        return "-"
    if field == "rva":
        return f"0x{value:08x}"
    return f"{value[:12]}..." if field in ("mask", "sha256") else str(value)


def _where(name: str, entry: dict) -> str:
    return f"{entry['section']}/{name}"


@dataclass
class Diff:
    old: BuildDir
    new: BuildDir
    added: list = field(default_factory=list)
    missing: list = field(default_factory=list)
    shifted: list = field(default_factory=list)
    changed: list = field(default_factory=list)
    unchanged: int = 0

    @property
    def differs(self) -> bool:
        return bool(self.added or self.missing or self.shifted or self.changed)

    @property
    def only_shifts(self) -> bool:
        return bool(self.shifted) and not (self.added or self.missing or self.changed)


def compare(old_dir: str | Path, new_dir: str | Path) -> Diff:
    """Classifies every site of two builds.

    added / missing: the name is only in the new / old build. shifted: same section and content
    (side, kind, length, mask, sha256), different rva: the function moved but its masked bytes did
    not change. changed: anything else that differs (the content, or the section)."""
    old, new = load_manifest_dir(old_dir), load_manifest_dir(new_dir)
    result = Diff(old, new)

    def content(entry: dict) -> tuple:
        return tuple(_value(entry, field) for field in CONTENT_FIELDS)

    gone = {name: old.entries[name] for name in sorted(old.entries.keys() - new.entries.keys())}
    for name in sorted(new.entries.keys() - old.entries.keys()):
        entry = new.entries[name]
        twins = [old_name for old_name, old_entry in gone.items() if content(old_entry) == content(entry)]
        result.added.append({"name": name, "section": entry["section"], "rva": entry["rva"],
                             "same_content_as": [_where(twin, gone[twin]) for twin in twins]})
    result.missing = [{"name": name, "section": entry["section"], "rva": entry["rva"]} for name, entry in gone.items()]
    for name in sorted(old.entries.keys() & new.entries.keys()):
        before, after = old.entries[name], new.entries[name]
        fields = {field: (_value(before, field), _value(after, field))
                  for field in DIFF_FIELDS if _value(before, field) != _value(after, field)}
        if not fields:
            result.unchanged += 1
        elif set(fields) == {"rva"}:
            result.shifted.append({"name": name, "section": after["section"], "old_rva": before["rva"],
                                   "new_rva": after["rva"], "delta": after["rva"] - before["rva"]})
        else:
            result.changed.append({"name": name, "section": after["section"], "fields": fields})
    return result


def render_diff(result: Diff) -> list[str]:
    def header(label: str, build: BuildDir) -> str:
        return f"{label}: {build.build or '-'} key={build.image_key or '-'} ({len(build.entries)} entries)"

    lines = [header("old", result.old), header("new", result.new)]
    if result.old.image_key != result.new.image_key:
        lines.append(f"note: image key {result.old.image_key or '-'} -> {result.new.image_key or '-'}")
    for item in result.added:
        twin = f" (same content as missing {', '.join(item['same_content_as'])})" if item["same_content_as"] else ""
        lines.append(f"added    {item['section']}/{item['name']} at 0x{item['rva']:08x}{twin}")
    for item in result.changed:
        fields = ", ".join(f"{field} {_show(field, old)} -> {_show(field, new)}"
                           for field, (old, new) in item["fields"].items())
        lines.append(f"changed  {item['section']}/{item['name']}: {fields}")
    for item in result.shifted:
        sign = "+" if item["delta"] >= 0 else "-"
        lines.append(f"shifted  {item['section']}/{item['name']}: rva 0x{item['old_rva']:08x} -> "
                     f"0x{item['new_rva']:08x} ({sign}0x{abs(item['delta']):x})")
    for item in result.missing:
        lines.append(f"missing  {item['section']}/{item['name']} (was 0x{item['rva']:08x})")
    lines.append(f"{len(result.added)} added, {len(result.changed)} changed, {len(result.shifted)} shifted, "
                 f"{len(result.missing)} missing, {result.unchanged} unchanged")
    return lines


def diff_json(result: Diff) -> dict:
    def side(build: BuildDir) -> dict:
        return {"build": build.build, "image_key": build.image_key, "entries": len(build.entries)}

    changed = [{**item, "fields": {field: {"old": old, "new": new} for field, (old, new) in item["fields"].items()}}
               for item in result.changed]
    return {"old": side(result.old), "new": side(result.new), "added": result.added, "changed": changed,
            "shifted": result.shifted, "missing": result.missing, "unchanged": result.unchanged,
            "differs": result.differs}


def diff(old_dir: str | Path, new_dir: str | Path) -> tuple[list[str], bool]:
    result = compare(old_dir, new_dir)
    return render_diff(result), result.differs


def _arguments(argv: list[str] | None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(prog="scan.py", description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--image", help="PE64 image to scan (opened read-only)")
    mode.add_argument("--diff", nargs=2, metavar=("OLD_DIR", "NEW_DIR"), help="compare two build directories")
    mode.add_argument("--hash-string", metavar="TEXT", help="print the anchor hashes of a string")
    parser.add_argument("--anchors", help="hash-only anchor file")
    parser.add_argument("--image-key", help="[image] key written into every section (the host's imageKey)")
    parser.add_argument("--side", choices=SIDES, default="client",
                        help='side of every entry; "fakegame" is required for output into manifests/fakegame/')
    parser.add_argument("--format", choices=("text", "json"), default="text", help="--diff output format")
    parser.add_argument("--shift-ok", action="store_true",
                        help="--diff exits 0 when the only differences are shifted sites")
    parser.add_argument("--out-dir", help="directory for the draft section files; output for a real image must stay "
                        "outside this repository (only manifests/fakegame/ is allowed inside it)")
    parser.add_argument("--mapped", action="store_true", help="the image is a memory dump (file offset == RVA)")
    parser.add_argument("--crt-lib", action="append", default=[], metavar="LIB",
                        help="MSVC runtime .lib whose functions are never anchor candidates (repeatable)")
    args = parser.parse_args(argv)
    if args.image and not (args.anchors and args.out_dir and args.image_key):
        parser.error("--image needs --anchors, --out-dir and --image-key")
    if not args.image and (args.anchors or args.out_dir or args.mapped or args.crt_lib or args.image_key
                           or args.side != "client"):
        parser.error("--anchors, --out-dir, --image-key, --side, --mapped and --crt-lib only apply to --image")
    if not args.diff and (args.format != "text" or args.shift_ok):
        parser.error("--format and --shift-ok only apply to --diff")
    return args


def main(argv: list[str] | None = None) -> int:
    """Exit 0: clean; 1: something to review (or differences); 2: unusable input."""
    args = _arguments(argv)
    try:
        if args.hash_string is not None:
            for encoding, digest in xref.text_hashes(args.hash_string).items():
                print(f"{encoding:8} {digest}")
            return EXIT_CLEAN
        if args.diff:
            result = compare(*args.diff)
            if args.format == "json":
                print(json.dumps(diff_json(result), indent=2, sort_keys=True))
            else:
                print("\n".join(render_diff(result)))
            if not result.differs or (args.shift_ok and result.only_shifts):
                return EXIT_CLEAN
            return EXIT_REVIEW

        check_image_key(args.image_key)
        check_out_dir(args.out_dir, args.side)
        image = PeImage.load(args.image, mapped=args.mapped)
        anchors = load_anchors(args.anchors)
        print(f"build {image.build_key}: {len(image.functions)} functions")
        excluded = frozenset()
        if args.crt_lib:
            excluded = crt.runtime_functions(image, crt.library_signatures(args.crt_lib))
            print(f"excluded {len(excluded)} runtime library functions")
        resolutions = scan(image, anchors, args.out_dir, excluded, image_key=args.image_key, side=args.side)
        for result in resolutions:
            where = f" 0x{result.function.begin:08x}" if result.function else ""
            note = f" ({result.detail})" if result.detail else ""
            print(f"{result.status:9} {result.anchor.section}/{result.anchor.name}{where}{note}")
        clean = all(result.status == "ok" for result in resolutions)
        return EXIT_CLEAN if clean else EXIT_REVIEW
    except (OSError, ValueError) as error:
        print(f"error: {error}", file=sys.stderr)
        return EXIT_ERROR


if __name__ == "__main__":
    sys.exit(main())
