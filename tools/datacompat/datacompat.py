#!/usr/bin/env python3
"""Compare the game data of two D2R builds and say whether an image built for the old one can read the new one.

Stdlib only. Two input modes:

* extracted trees (default): OLD and NEW are directories holding files at their CASC paths (``data/global/...``);
* installs (``--casclib PATH``): OLD and NEW are install roots (``.build.info`` + ``Data/``), read in place
  through a CascLib shared library the caller supplies. Nothing is written into either install.

Only files whose content differs are examined. Each one is checked by format family (Excel tables, JSON
descriptors, sprites, particles, Granny models, textures, cloth); the check looks at structure (columns,
record sizes, key schemas, magic and version fields), never at game values. Findings are graded:

* ``format``: a layout change the old image cannot read (verdict ``incompatible``);
* ``review``: a change a person should look at (verdict ``review``);
* ``info``: content-only change.

Exit codes: 0 compatible, 1 incompatible, 3 review, 2 usage or input error.
"""
from __future__ import annotations

import argparse
import ctypes
import hashlib
import json
import os
import struct
import sys
from collections import Counter, defaultdict
from dataclasses import dataclass, field
from pathlib import Path
from typing import Callable, Iterable

HEADER_BYTES = 64
EXIT_COMPATIBLE, EXIT_INCOMPATIBLE, EXIT_USAGE, EXIT_REVIEW = 0, 1, 2, 3


# ── .build.info ──────────────────────────────────────────────────────────────────────────────────────────────

def parse_build_info(text: str) -> dict[str, str]:
    """Return the active row of a .build.info table as {column: value}."""
    lines = [ln.strip() for ln in text.lstrip("﻿").splitlines() if ln.strip() and not ln.startswith("#")]
    if len(lines) < 2:
        raise ValueError(".build.info has no rows")
    header = [c.split("!", 1)[0].strip() for c in lines[0].split("|")]
    rows = []
    for ln in lines[1:]:
        cells = ln.split("|")
        if len(cells) != len(header):
            raise ValueError(".build.info row has %d cells, header has %d" % (len(cells), len(header)))
        rows.append(dict(zip(header, (c.strip() for c in cells))))
    for row in rows:
        if row.get("Active") == "1":
            return row
    if len(rows) == 1:
        return rows[0]
    raise ValueError(".build.info has several rows and none is Active")


def build_number(version: str) -> int:
    last = version.strip().rsplit(".", 1)[-1]
    if not last.isdigit():
        raise ValueError("version %r has no build number" % version)
    return int(last)


def install_build(root: Path) -> int:
    return build_number(parse_build_info((root / ".build.info").read_text(encoding="utf-8")).get("Version", ""))


# ── data sources ─────────────────────────────────────────────────────────────────────────────────────────────

@dataclass
class Entry:
    size: int
    digest: str


class TreeSource:
    """Files under a directory, keyed by lower-case forward-slash path relative to it."""

    def __init__(self, root: Path):
        self.root = root
        self._paths: dict[str, Path] = {}
        for dirpath, _dirs, files in os.walk(root):
            for name in files:
                p = Path(dirpath) / name
                self._paths[p.relative_to(root).as_posix().lower()] = p

    def listing(self) -> dict[str, Entry]:
        out = {}
        for key, p in self._paths.items():
            h = hashlib.sha256()
            with p.open("rb") as f:
                for chunk in iter(lambda: f.read(1 << 20), b""):
                    h.update(chunk)
            out[key] = Entry(p.stat().st_size, h.hexdigest())
        return out

    def read(self, key: str, limit: int | None = None) -> bytes:
        with self._paths[key].open("rb") as f:
            return f.read() if limit is None else f.read(limit)

    def build(self) -> int | None:
        p = self._paths.get("data/global/dataversionbuild.txt")
        if p is None:
            return None
        text = p.read_text(encoding="utf-8", errors="replace").split()
        return int(text[-1]) if text and text[-1].isdigit() else None


class _FindData(ctypes.Structure):
    _fields_ = [("szFileName", ctypes.c_char * 1024), ("CKey", ctypes.c_ubyte * 16), ("EKey", ctypes.c_ubyte * 16),
                ("TagBitMask", ctypes.c_uint64), ("FileSize", ctypes.c_uint64), ("szPlainName", ctypes.c_char_p),
                ("dwFileDataId", ctypes.c_uint32), ("dwLocaleFlags", ctypes.c_uint32),
                ("dwContentFlags", ctypes.c_uint32), ("dwSpanCount", ctypes.c_uint32),
                ("bFileAvailable", ctypes.c_uint32), ("NameType", ctypes.c_int)]


def casc_key(name: str) -> str | None:
    """Normalise a CascLib listing name to a tree key, or None for storage internals.

    D2R lists its game files under the TVFS root ``data:`` with backslashes (``data:data\\global\\...``,
    ``data:locales\\...``); the key is the path after that root with forward slashes, lower case."""
    key = name.replace("\\", "/").lower()
    if key.startswith("data:"):
        key = key[len("data:"):]
    return key if key.startswith(("data/", "locales/")) else None


class CascSource:
    """A CASC install read in place through CascLib (CascOpenStorage / CascFindFirstFile / CascReadFile)."""

    def __init__(self, lib: ctypes.CDLL, root: Path):
        self.lib, self.root = lib, root
        h = ctypes.c_void_p
        lib.CascOpenStorage.argtypes = [ctypes.c_char_p, ctypes.c_uint32, ctypes.POINTER(h)]
        lib.CascFindFirstFile.argtypes = [h, ctypes.c_char_p, ctypes.POINTER(_FindData), ctypes.c_char_p]
        lib.CascFindFirstFile.restype = h
        lib.CascFindNextFile.argtypes = [h, ctypes.POINTER(_FindData)]
        lib.CascFindNextFile.restype = ctypes.c_bool
        lib.CascFindClose.argtypes = [h]
        lib.CascOpenFile.argtypes = [h, ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.POINTER(h)]
        lib.CascReadFile.argtypes = [h, ctypes.c_void_p, ctypes.c_uint32, ctypes.POINTER(ctypes.c_uint32)]
        lib.CascGetFileSize64.argtypes = [h, ctypes.POINTER(ctypes.c_uint64)]
        lib.CascCloseFile.argtypes = [h]
        self.storage = h()
        if not lib.CascOpenStorage(str(root).encode(), 0, ctypes.byref(self.storage)):
            raise OSError("CascOpenStorage failed for %s" % root)
        self._names: dict[str, str] = {}

    def listing(self) -> dict[str, Entry]:
        out: dict[str, Entry] = {}
        fd = _FindData()
        find = self.lib.CascFindFirstFile(self.storage, b"*", ctypes.byref(fd), None)
        while find:
            name = fd.szFileName.decode("utf-8", "replace")
            key = casc_key(name)
            if key is not None:
                out[key] = Entry(int(fd.FileSize), bytes(fd.CKey).hex())
                self._names[key] = name
            if not self.lib.CascFindNextFile(find, ctypes.byref(fd)):
                break
        if find:
            self.lib.CascFindClose(find)
        return out

    def read(self, key: str, limit: int | None = None) -> bytes:
        name = self._names.get(key, key)
        f = ctypes.c_void_p()
        if not any(self.lib.CascOpenFile(self.storage, n.encode(), 0, 0, ctypes.byref(f))
                   for n in (name, "data:" + key)):
            raise OSError("cannot open %s in %s" % (key, self.root))
        try:
            size = ctypes.c_uint64()
            self.lib.CascGetFileSize64(f, ctypes.byref(size))
            want = size.value if limit is None else min(limit, size.value)
            buf = ctypes.create_string_buffer(max(want, 1))
            got = ctypes.c_uint32()
            self.lib.CascReadFile(f, buf, want, ctypes.byref(got))
            return buf.raw[:got.value]
        finally:
            self.lib.CascCloseFile(f)

    def build(self) -> int | None:
        return install_build(self.root)


# ── format checks ────────────────────────────────────────────────────────────────────────────────────────────

@dataclass
class Finding:
    path: str
    family: str
    grade: str  # format | review | info
    detail: str


def _excel_columns(data: bytes) -> list[str]:
    first = data.split(b"\n", 1)[0].rstrip(b"\r")
    return first.decode("latin-1").split("\t")


def check_excel_txt(path: str, old: bytes, new: bytes) -> Finding:
    a, b = _excel_columns(old), _excel_columns(new)
    if a == b:
        return Finding(path, "excel-txt", "info", "same %d columns" % len(a))
    added, removed = [c for c in b if c not in a], [c for c in a if c not in b]
    if not added and not removed:
        return Finding(path, "excel-txt", "info", "columns reordered (read by name)")
    return Finding(path, "excel-txt", "review", "columns added %s removed %s" % (added, removed))


def _bin_record(data: bytes) -> tuple[int, float] | None:
    if len(data) < 4:
        return None
    count = struct.unpack_from("<I", data)[0]
    if count == 0:
        return (0, 0.0)
    return (count, (len(data) - 4) / count)


def check_excel_bin(path: str, old: bytes, new: bytes) -> Finding:
    a, b = _bin_record(old), _bin_record(new)
    if a is None or b is None:
        return Finding(path, "excel-bin", "review", "too short for a record count")
    if a[0] == 0 or b[0] == 0:
        return Finding(path, "excel-bin", "review", "empty table on one side")
    if a[1] != int(a[1]) or b[1] != int(b[1]):
        return Finding(path, "excel-bin", "review", "size is not count * record size")
    if a[1] != b[1]:
        return Finding(path, "excel-bin", "format", "record size %d -> %d" % (a[1], b[1]))
    return Finding(path, "excel-bin", "info", "record size %d, rows %d -> %d" % (a[1], a[0], b[0]))


def json_schema(obj, prefix: str = "") -> set[str]:
    out: set[str] = set()
    if isinstance(obj, dict):
        for k, v in obj.items():
            out.add(prefix + "/" + k)
            out |= json_schema(v, prefix + "/" + k)
    elif isinstance(obj, list):
        for v in obj:
            out |= json_schema(v, prefix + "[]")
    return out


def _load_json(data: bytes):
    return json.loads(data.decode("utf-8-sig"))


def check_json(path: str, old: bytes, new: bytes) -> Finding:
    try:
        a, b = _load_json(old), _load_json(new)
    except ValueError as e:
        return Finding(path, "json", "review", "not parseable JSON (%s)" % type(e).__name__)
    if "/lng/strings/" in path:
        na = len(a) if isinstance(a, list) else 0
        nb = len(b) if isinstance(b, list) else 0
        grade = "info" if json_schema(a) == json_schema(b) else "review"
        return Finding(path, "strings", grade, "entries %d -> %d" % (na, nb))
    sa, sb = json_schema(a), json_schema(b)
    if sa == sb:
        return Finding(path, "json", "info", "same key schema")
    added, removed = sorted(sb - sa), sorted(sa - sb)
    return Finding(path, "json", "review", "keys added %s removed %s" % (added[:6], removed[:6]))


def _header_rule(family: str, spans: list[tuple[int, int]]) -> Callable[[str, bytes, bytes], Finding]:
    def check(path: str, old: bytes, new: bytes) -> Finding:
        for lo, hi in spans:
            if old[lo:hi] != new[lo:hi]:
                return Finding(path, family, "format", "header bytes %d..%d differ" % (lo, hi))
        return Finding(path, family, "info", "same header")
    return check


GRANNY_MAGIC_LEN = 16

# (family, predicate on path, check, needs whole file)
RULES: list[tuple[str, Callable[[str], bool], Callable[[str, bytes, bytes], Finding], bool]] = [
    ("version-stamp", lambda p: p == "data/global/dataversionbuild.txt",
     lambda p, a, b: Finding(p, "version-stamp", "info", "data build stamp"), False),
    ("excel-txt", lambda p: p.startswith("data/global/excel/") and p.endswith(".txt"), check_excel_txt, True),
    ("excel-bin", lambda p: p.startswith("data/global/excel/") and p.endswith(".bin"), check_excel_bin, True),
    ("strings", lambda p: p.startswith("data/local/lng/") and p.endswith(".txt"),
     lambda p, a, b: Finding(p, "strings", "info", "string id bookkeeping"), False),
    ("json", lambda p: p.endswith((".json", ".timelines")), check_json, True),
    # SpA1 magic and its u16 format version
    ("sprite", lambda p: p.endswith(".sprite"), _header_rule("sprite", [(0, 6)]), False),
    # PopcornFX baked-effect magic and runtime version
    ("particles", lambda p: p.endswith(".particles"), _header_rule("particles", [(0, 8)]), False),
    # Granny magic, header size and format, then the file-info format revision
    ("granny", lambda p: p.endswith((".model", ".animations")),
     _header_rule("granny", [(0, GRANNY_MAGIC_LEN + 8), (32, 36)]), False),
    ("texture", lambda p: p.endswith(".texture"), _header_rule("texture", [(0, 8)]), False),
    # cloth has no magic; its leading offset table describes the layout
    ("cloth", lambda p: p.endswith(".cloth"), _header_rule("cloth", [(0, 16)]), False),
    # the HD model LOD descriptor starts with its counts and section offsets
    ("lod-desc", lambda p: p == "data/hd/model_lod_desc.bin", _header_rule("lod-desc", [(0, 32)]), False),
]


def classify(path: str):
    for family, match, check, whole in RULES:
        if match(path):
            return family, check, whole
    return None


# ── comparison ───────────────────────────────────────────────────────────────────────────────────────────────

@dataclass
class Report:
    old_build: int | None
    new_build: int | None
    old_files: int
    new_files: int
    changed: int
    added: list[str] = field(default_factory=list)
    removed: list[str] = field(default_factory=list)
    findings: list[Finding] = field(default_factory=list)

    @property
    def verdict(self) -> str:
        grades = {f.grade for f in self.findings}
        if "format" in grades:
            return "incompatible"
        if "review" in grades or self.removed:
            return "review"
        return "compatible"

    def family_counts(self) -> dict[str, Counter]:
        out: dict[str, Counter] = defaultdict(Counter)
        for f in self.findings:
            out[f.family][f.grade] += 1
        return dict(out)

    def to_json(self) -> dict:
        return {
            "old_build": self.old_build, "new_build": self.new_build, "verdict": self.verdict,
            "old_files": self.old_files, "new_files": self.new_files, "changed": self.changed,
            "added": self.added, "removed": self.removed,
            "families": {k: dict(v) for k, v in sorted(self.family_counts().items())},
            "findings": [f.__dict__ for f in self.findings if f.grade != "info"],
        }


def compare(old, new) -> Report:
    a, b = old.listing(), new.listing()
    if not a or not b:
        raise ValueError("no game files found in %s" % ("OLD" if not a else "NEW"))
    changed = sorted(k for k in a.keys() & b.keys() if a[k].digest != b[k].digest)
    rep = Report(old.build(), new.build(), len(a), len(b), len(changed),
                 added=sorted(b.keys() - a.keys()), removed=sorted(a.keys() - b.keys()))
    for path in changed:
        rule = classify(path)
        if rule is None:
            ext = path.rsplit("/", 1)[-1].split(".", 1)[-1] if "." in path.rsplit("/", 1)[-1] else "(none)"
            ha, hb = old.read(path, 4), new.read(path, 4)
            grade = "info" if ha == hb else "review"
            rep.findings.append(Finding(path, "other:" + ext, grade,
                                        "no format rule; magic %s" % ("same" if ha == hb else "differs")))
            continue
        family, check, whole = rule
        limit = None if whole else HEADER_BYTES
        rep.findings.append(check(path, old.read(path, limit), new.read(path, limit)))
    return rep


def policy_entry(rep: Report, new_build: int) -> str:
    fams = ", ".join("%s %d" % (k, sum(v.values())) for k, v in sorted(rep.family_counts().items()))
    status = "compatible" if rep.verdict == "compatible" else "incompatible"
    note = ("datacompat: %d changed files, %d added, %d removed; %s"
            % (rep.changed, len(rep.added), len(rep.removed), fams or "no changes"))
    return '[[data]]\nbuild = %d\nstatus = "%s"\nnote = "%s"\n' % (new_build, status, note.replace('"', "'"))


def print_report(rep: Report, out) -> None:
    print("old build: %s  new build: %s" % (rep.old_build or "?", rep.new_build or "?"), file=out)
    print("files: old %d, new %d; changed %d, added %d, removed %d"
          % (rep.old_files, rep.new_files, rep.changed, len(rep.added), len(rep.removed)), file=out)
    for fam, counts in sorted(rep.family_counts().items()):
        print("  %-16s %s" % (fam, ", ".join("%s %d" % kv for kv in sorted(counts.items()))), file=out)
    for f in rep.findings:
        if f.grade != "info":
            print("  %-6s %-12s %s: %s" % (f.grade.upper(), f.family, f.path, f.detail), file=out)
    for p in rep.removed[:50]:
        print("  REVIEW removed      %s" % p, file=out)
    print("verdict: %s" % rep.verdict, file=out)


# ── CLI ──────────────────────────────────────────────────────────────────────────────────────────────────────

def _open(path: str, lib):
    root = Path(path)
    if not root.is_dir():
        raise ValueError("not a directory: %s" % path)
    return CascSource(lib, root) if lib is not None else TreeSource(root)


def main(argv: Iterable[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n", 1)[0])
    sub = ap.add_subparsers(dest="cmd", required=True)

    bi = sub.add_parser("buildinfo", help="print the active build of an install (.build.info)")
    bi.add_argument("install")

    cp = sub.add_parser("compare", help="compare the data of two builds")
    cp.add_argument("--old", required=True, help="data of the build the image was made for")
    cp.add_argument("--new", required=True, help="data of the build to run against")
    cp.add_argument("--casclib", help="CascLib shared library: OLD and NEW are then install roots")
    cp.add_argument("--old-build", type=int, help="override the old build number")
    cp.add_argument("--new-build", type=int, help="override the new build number")
    cp.add_argument("--json", action="store_true", help="print the report as JSON")
    cp.add_argument("--policy-entry", action="store_true",
                    help="also print a [[data]] entry for the launcher's --data-policy file")
    args = ap.parse_args(list(argv) if argv is not None else None)

    try:
        if args.cmd == "buildinfo":
            row = parse_build_info((Path(args.install) / ".build.info").read_text(encoding="utf-8"))
            print("version=%s build=%d build_key=%s" % (row.get("Version", ""), build_number(row.get("Version", "")),
                                                        row.get("Build Key", "")))
            return EXIT_COMPATIBLE
        lib = ctypes.CDLL(args.casclib) if args.casclib else None
        rep = compare(_open(args.old, lib), _open(args.new, lib))
    except (OSError, ValueError) as e:
        print("error: %s" % e, file=sys.stderr)
        return EXIT_USAGE

    rep.old_build = args.old_build or rep.old_build
    rep.new_build = args.new_build or rep.new_build
    if args.json:
        print(json.dumps(rep.to_json(), indent=1))
    else:
        print_report(rep, sys.stdout)
    if args.policy_entry:
        if rep.new_build is None:
            print("error: new build unknown; pass --new-build", file=sys.stderr)
            return EXIT_USAGE
        if rep.verdict == "review":
            print("# verdict is review: resolve the REVIEW items before writing a policy entry", file=sys.stderr)
        else:
            print(policy_entry(rep, rep.new_build))
    return {"compatible": EXIT_COMPATIBLE, "incompatible": EXIT_INCOMPATIBLE}.get(rep.verdict, EXIT_REVIEW)


if __name__ == "__main__":
    sys.exit(main())
