#!/usr/bin/env python3
"""Hash-only offline manifest scanner: resolve anchors, emit draft sections, diff two builds."""

from __future__ import annotations

import argparse
import re
import sys
import tomllib
from dataclasses import dataclass
from pathlib import Path

import crt
import xref
from pe64 import Function, PeError, PeImage

ANCHOR_SCHEMA = 1
MANIFEST_SCHEMA = 2
SIDE = "client"
ANCHOR_KEYS = frozenset(("name", "section", "strings", "length", "mask", "sha256"))
ENTRY_FIELDS = ("rva", "length", "mask", "sha256", "side")
_NAME = re.compile(r"[A-Za-z0-9_.-]{1,64}")
_SECTION = re.compile(r"[a-z][a-z0-9_]{0,31}")
_DIGEST = re.compile(r"[0-9a-f]{64}")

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


def render_section(image: PeImage, resolutions: list[Resolution]) -> str:
    lines = [
        "# Draft written by tools/scanner; review before use.",
        f"schema_version = {MANIFEST_SCHEMA}",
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
            f'side = "{SIDE}"',
            f"rva = 0x{result.function.begin:08x}",
            f"length = {result.fingerprint.length}",
        ]
        if result.fingerprint.mask_hex:
            lines.append(f'mask = "{result.fingerprint.mask_hex}"')
        lines.append(f'sha256 = "{result.fingerprint.sha256}"')
    return "\n".join(lines) + "\n"


def scan(image: PeImage, anchors: list[Anchor], out_dir: str | Path,
         excluded: frozenset = frozenset()) -> list[Resolution]:
    """Rewrites one section file for every section the anchor file names."""
    out = check_out_dir(out_dir)
    for path in sorted(out.glob("*.toml")):
        build, _ = _read_section(path)
        if build != image.build_key:
            raise ScanError(f"{path} belongs to build {build}, not {image.build_key}; use a separate --out-dir")
    xrefs = xref.string_xrefs(image)
    resolutions = [resolve(image, anchor, xrefs, excluded) for anchor in anchors]
    out.mkdir(parents=True, exist_ok=True)
    for section in sorted({anchor.section for anchor in anchors}):
        members = [result for result in resolutions if result.anchor.section == section]
        (out / f"{section}.toml").write_text(render_section(image, members), encoding="ascii", newline="\n")
    return resolutions


def check_out_dir(out_dir: str | Path) -> Path:
    """Inside this repository only manifests/fakegame/ may receive output; real-image output stays outside."""
    out = Path(out_dir).resolve()
    if out.is_relative_to(REPO_ROOT) and not out.is_relative_to(IN_REPO_OUTPUT):
        raise ScanError(f"{out_dir} is inside the open repository; only manifests/fakegame/ may be written here")
    return out


def _read_section(path: Path) -> tuple[str, dict[str, dict]]:
    """(build key, {name: entry}) of one section file."""
    root = _read_toml(path)
    entries: dict[str, dict] = {}
    try:
        build = f"{root['build']['time_date_stamp']:08x}_{root['build']['size_of_image']:08x}"
        for entry in root.get("entry", []):
            if entry["name"] in entries:
                raise ScanError(f"{path.name}: duplicate entry {entry['name']!r}")
            entries[entry["name"]] = entry
    except ScanError:
        raise
    except (KeyError, TypeError, ValueError) as error:
        raise ScanError(f"{path.name}: not a section manifest ({error!r})") from None
    return build, entries


def load_manifest_dir(directory: str | Path) -> tuple[str, dict[str, dict]]:
    """(build key, {section/name: entry}) of every section file in one build directory."""
    paths = sorted(Path(directory).glob("*.toml"))
    if not paths:
        raise ScanError(f"no section files in {directory}")
    builds, entries = set(), {}
    for path in paths:
        build, section = _read_section(path)
        builds.add(build)
        entries.update({f"{path.stem}/{name}": entry for name, entry in section.items()})
    if len(builds) > 1:
        raise ScanError(f"{directory} mixes builds: {', '.join(sorted(builds))}")
    return builds.pop(), entries


def _show(field: str, value) -> str:
    if value is None:
        return "-"
    if field == "rva":
        return f"0x{value:08x}"
    return f"{value[:12]}..." if field in ("mask", "sha256") else str(value)


def diff(old_dir: str | Path, new_dir: str | Path) -> tuple[list[str], bool]:
    old_build, old = load_manifest_dir(old_dir)
    new_build, new = load_manifest_dir(new_dir)
    lines = [f"old: {old_build} ({len(old)} anchors)", f"new: {new_build} ({len(new)} anchors)"]
    added = [f"added    {key}" for key in sorted(new.keys() - old.keys())]
    missing = [f"missing  {key}" for key in sorted(old.keys() - new.keys())]
    changed = []
    for key in sorted(old.keys() & new.keys()):
        fields = [f"{field} {_show(field, old[key].get(field))} -> {_show(field, new[key].get(field))}"
                  for field in ENTRY_FIELDS if old[key].get(field) != new[key].get(field)]
        if fields:
            changed.append(f"changed  {key}: {', '.join(fields)}")
    unchanged = len(old.keys() & new.keys()) - len(changed)
    lines += added + changed + missing
    lines.append(f"{len(added)} added, {len(changed)} changed, {len(missing)} missing, {unchanged} unchanged")
    return lines, bool(added or changed or missing)


def _arguments(argv: list[str] | None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(prog="scan.py", description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--image", help="PE64 image to scan (opened read-only)")
    mode.add_argument("--diff", nargs=2, metavar=("OLD_DIR", "NEW_DIR"), help="compare two build directories")
    mode.add_argument("--hash-string", metavar="TEXT", help="print the anchor hashes of a string")
    parser.add_argument("--anchors", help="hash-only anchor file")
    parser.add_argument("--out-dir", help="directory for the draft section files; output for a real image must stay "
                        "outside this repository (only manifests/fakegame/ is allowed inside it)")
    parser.add_argument("--mapped", action="store_true", help="the image is a memory dump (file offset == RVA)")
    parser.add_argument("--crt-lib", action="append", default=[], metavar="LIB",
                        help="MSVC runtime .lib whose functions are never anchor candidates (repeatable)")
    args = parser.parse_args(argv)
    if args.image and not (args.anchors and args.out_dir):
        parser.error("--image needs --anchors and --out-dir")
    if not args.image and (args.anchors or args.out_dir or args.mapped or args.crt_lib):
        parser.error("--anchors, --out-dir, --mapped and --crt-lib only apply to --image")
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
            lines, differs = diff(*args.diff)
            print("\n".join(lines))
            return EXIT_REVIEW if differs else EXIT_CLEAN

        image = PeImage.load(args.image, mapped=args.mapped)
        anchors = load_anchors(args.anchors)
        print(f"build {image.build_key}: {len(image.functions)} functions")
        excluded = frozenset()
        if args.crt_lib:
            excluded = crt.runtime_functions(image, crt.library_signatures(args.crt_lib))
            print(f"excluded {len(excluded)} runtime library functions")
        resolutions = scan(image, anchors, args.out_dir, excluded)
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
