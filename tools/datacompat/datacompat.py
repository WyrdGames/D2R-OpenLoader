#!/usr/bin/env python3
"""Compare the game data of two D2R builds and say whether an image built for the old one can read the new one.

Stdlib only (Python 3.11+). Three commands do the work:

* ``compare OLD NEW``: diff two builds' data directly;
* ``fingerprint DATA -o schema.toml``: record the format of one build the image is known to read (Excel table
  columns and BIN record sizes, the table list, and the header fields of the format families below);
* ``verify DATA --schema schema.toml``: check another build against that fingerprint, with no old install.

Two input modes:

* extracted trees (default): OLD and NEW are directories holding files at their CASC paths (``data/global/...``);
* installs (``--casclib PATH``): OLD and NEW are install roots (``.build.info`` + ``Data/``), read in place
  through a CascLib shared library the caller supplies. Nothing is written into either install.

Only files whose content differs are examined. Each one is checked by format family (Excel tables, JSON
descriptors, sprites, particles, Granny models, textures, cloth); the check looks at structure (columns,
record sizes, key schemas, magic and version fields), never at game values. Findings are graded:

* ``format``: a layout change the old image cannot read (verdict ``incompatible``);
* ``review``: a change a person should look at (verdict ``review``);
* ``info``: content-only change.

Exit codes: 0 compatible, 1 incompatible, 3 review, 2 usage or input error. A schema fingerprint is derived
from game data: keep it with the owner's data policy, never in this repository.
"""
from __future__ import annotations

import argparse
import ctypes
import hashlib
import json
import os
import struct
import sys
import tomllib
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

    def paths(self) -> list[str]:
        return list(self._paths)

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

    def build_key(self) -> str | None:
        return None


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

    def paths(self) -> list[str]:
        return list(self.listing())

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

    def build_key(self) -> str | None:
        return parse_build_info((self.root / ".build.info").read_text(encoding="utf-8")).get("Build Key") or None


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
    return check_columns(path, _excel_columns(old), _excel_columns(new))


def check_columns(path: str, a: list[str], b: list[str]) -> Finding:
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


def record_size(data: bytes) -> tuple[int | None, str]:
    """The BIN record size, or None and the reason it cannot be derived from the u32 row-count header."""
    rec = _bin_record(data)
    if rec is None:
        return None, "too short for a record count"
    if rec[0] == 0:
        return None, "empty table"
    if rec[1] != int(rec[1]):
        return None, "size is not count * record size"
    return int(rec[1]), ""


def check_record_size(path: str, a: tuple[int | None, str], b: tuple[int | None, str]) -> Finding:
    if a[0] is None or b[0] is None:
        return Finding(path, "excel-bin", "review", "old: %s; new: %s" % (a[1] or "ok", b[1] or "ok"))
    if a[0] != b[0]:
        return Finding(path, "excel-bin", "format", "record size %d -> %d" % (a[0], b[0]))
    return Finding(path, "excel-bin", "info", "record size %d" % a[0])


def check_excel_bin(path: str, old: bytes, new: bytes) -> Finding:
    return check_record_size(path, record_size(old), record_size(new))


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


GRANNY_MAGIC_LEN = 16

HEADER_SPANS: dict[str, list[tuple[int, int]]] = {
    # SpA1 magic and its u16 format version
    "sprite": [(0, 6)],
    # PopcornFX baked-effect magic and runtime version
    "particles": [(0, 8)],
    # Granny magic, header size and format, then the file-info format revision
    "granny": [(0, GRANNY_MAGIC_LEN + 8), (32, 36)],
    "texture": [(0, 8)],
    # cloth has no magic; its leading offset table describes the layout
    "cloth": [(0, 16)],
    # the HD model LOD descriptor starts with its counts and section offsets
    "lod-desc": [(0, 32)],
}
# these spans are per-file offset tables, not format stamps shared by the family, so a fingerprint keeps them per file
PER_FILE_HEADERS = {"cloth", "lod-desc"}


def header_value(family: str, data: bytes) -> str:
    return "-".join(data[lo:hi].hex() for lo, hi in HEADER_SPANS[family])


def _header_rule(family: str) -> Callable[[str, bytes, bytes], Finding]:
    def check(path: str, old: bytes, new: bytes) -> Finding:
        for lo, hi in HEADER_SPANS[family]:
            if old[lo:hi] != new[lo:hi]:
                return Finding(path, family, "format", "header bytes %d..%d differ" % (lo, hi))
        return Finding(path, family, "info", "same header")
    return check

# (family, predicate on path, check, needs whole file)
RULES: list[tuple[str, Callable[[str], bool], Callable[[str, bytes, bytes], Finding], bool]] = [
    ("version-stamp", lambda p: p == "data/global/dataversionbuild.txt",
     lambda p, a, b: Finding(p, "version-stamp", "info", "data build stamp"), False),
    ("excel-txt", lambda p: p.startswith("data/global/excel/") and p.endswith(".txt"), check_excel_txt, True),
    ("excel-bin", lambda p: p.startswith("data/global/excel/") and p.endswith(".bin"), check_excel_bin, True),
    ("strings", lambda p: p.startswith("data/local/lng/") and p.endswith(".txt"),
     lambda p, a, b: Finding(p, "strings", "info", "string id bookkeeping"), False),
    ("json", lambda p: p.endswith((".json", ".timelines")), check_json, True),
    ("sprite", lambda p: p.endswith(".sprite"), _header_rule("sprite"), False),
    ("particles", lambda p: p.endswith(".particles"), _header_rule("particles"), False),
    ("granny", lambda p: p.endswith((".model", ".animations")), _header_rule("granny"), False),
    ("texture", lambda p: p.endswith(".texture"), _header_rule("texture"), False),
    ("cloth", lambda p: p.endswith(".cloth"), _header_rule("cloth"), False),
    ("lod-desc", lambda p: p == "data/hd/model_lod_desc.bin", _header_rule("lod-desc"), False),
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
    notes: list[str] = field(default_factory=list)
    kind: str = "compare"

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
            "findings": [f.__dict__ for f in self.findings if f.grade != "info"], "notes": self.notes,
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


# ── schema fingerprint ───────────────────────────────────────────────────────────────────────────────────────

SCHEMA_VERSION = 1
TABLE_FAMILIES = ("excel-txt", "excel-bin")


def fingerprint(src) -> dict:
    """The format facts of one build's data: what ``verify`` later checks another build against."""
    tables: dict[str, dict] = {}
    headers: dict[str, set[str]] = defaultdict(set)
    files: dict[str, str] = {}
    for path in sorted(src.paths()):
        rule = classify(path)
        family = rule[0] if rule else None
        if family == "excel-txt":
            tables[path] = {"columns": _excel_columns(src.read(path))}
        elif family == "excel-bin":
            tables[path] = {"record_size": record_size(src.read(path))[0] or 0}
        elif family in HEADER_SPANS:
            value = header_value(family, src.read(path, HEADER_BYTES))
            if family in PER_FILE_HEADERS:
                files[path] = value
            else:
                headers[family].add(value)
    if not tables:
        raise ValueError("no Excel tables (data/global/excel/) found to fingerprint")
    return {"schema": SCHEMA_VERSION, "build": src.build(), "build_key": src.build_key(),
            "tables": tables, "headers": {k: sorted(v) for k, v in headers.items()}, "files": files}


def _toml_str(s: str) -> str:
    return json.dumps(s).replace("\x7f", "\\u007f")


def _toml_list(items) -> str:
    return "[" + ", ".join(_toml_str(i) for i in items) + "]"


def schema_toml(fp: dict) -> str:
    out = ["# datacompat schema fingerprint. It is derived from game data: keep it private, next to the data policy.",
           "schema = %d" % fp["schema"]]
    if fp.get("build") is not None:
        out.append("build = %d" % fp["build"])
    if fp.get("build_key"):
        out.append("build_key = %s" % _toml_str(fp["build_key"]))
    out += ["", "[headers]"]
    out += ["%s = %s" % (_toml_str(k), _toml_list(v)) for k, v in sorted(fp["headers"].items())]
    out += ["", "[files]"]
    out += ["%s = %s" % (_toml_str(k), _toml_str(v)) for k, v in sorted(fp["files"].items())]
    for path, t in sorted(fp["tables"].items()):
        out += ["", "[tables.%s]" % _toml_str(path)]
        if "columns" in t:
            out.append("columns = %s" % _toml_list(t["columns"]))
        else:
            out.append("record_size = %d  # 0: no count * record-size layout (empty, or compiled formula code)"
                       % t["record_size"])
    return "\n".join(out) + "\n"


def load_schema(text: str) -> dict:
    try:
        fp = tomllib.loads(text)
    except tomllib.TOMLDecodeError as e:
        raise ValueError("schema: %s" % e) from None
    if fp.get("schema") != SCHEMA_VERSION:
        raise ValueError("schema: schema must be %d" % SCHEMA_VERSION)
    unknown = set(fp) - {"schema", "build", "build_key", "tables", "headers", "files"}
    if unknown:
        raise ValueError("schema: unknown keys %s" % sorted(unknown))
    fp.setdefault("headers", {})
    fp.setdefault("files", {})
    if not fp.get("tables"):
        raise ValueError("schema: no [tables.*] entries")
    for path, t in fp["tables"].items():
        want, key = ("excel-txt", "columns") if path.endswith(".txt") else ("excel-bin", "record_size")
        rule = classify(path)
        if rule is None or rule[0] != want or set(t) != {key}:
            raise ValueError("schema: bad table entry %s" % path)
    for family in fp["headers"]:
        if family not in HEADER_SPANS or family in PER_FILE_HEADERS:
            raise ValueError("schema: [headers] has no family %s" % family)
    for path in fp["files"]:
        if (classify(path) or ("",))[0] not in PER_FILE_HEADERS:
            raise ValueError("schema: [files] entry %s is not a per-file header" % path)
    return fp


def verify(fp: dict, src) -> Report:
    paths = set(src.paths())
    if not paths:
        raise ValueError("no game files found")
    tables, headers, files = fp["tables"], fp["headers"], fp["files"]
    rep = Report(fp.get("build"), src.build(), len(tables) + len(files), len(paths), 0, kind="verify")
    present_tables, unchecked = set(), Counter()
    file_families = {classify(p)[0] for p in files}
    for path in sorted(paths):
        rule = classify(path)
        family = rule[0] if rule else None
        if family in TABLE_FAMILIES:
            base = tables.get(path)
            if base is None:
                rep.added.append(path)
                continue
            present_tables.add(path)
            if family == "excel-txt":
                rep.findings.append(check_columns(path, base["columns"], _excel_columns(src.read(path))))
                continue
            size = record_size(src.read(path))
            if base["record_size"] == 0 and size[0] is None:
                rep.findings.append(Finding(path, "excel-bin", "info", "no record layout in either build"))
            else:
                base_size = (base["record_size"] or None, "" if base["record_size"] else "no record layout")
                rep.findings.append(check_record_size(path, base_size, size))
        elif family in PER_FILE_HEADERS:
            if family not in file_families:
                unchecked[family] += 1
            elif path not in files:
                rep.added.append(path)
            elif header_value(family, src.read(path, HEADER_BYTES)) != files[path]:
                rep.findings.append(Finding(path, family, "format", "header differs from the schema"))
            else:
                rep.findings.append(Finding(path, family, "info", "same header"))
        elif family in HEADER_SPANS:
            if family not in headers:
                unchecked[family] += 1
                continue
            value = header_value(family, src.read(path, HEADER_BYTES))
            if value in headers[family]:
                rep.findings.append(Finding(path, family, "info", "known header"))
            else:
                rep.findings.append(Finding(path, family, "format", "header %s is not in the schema" % value))
    rep.removed = sorted((set(tables) - present_tables) | (set(files) - paths))
    rep.changed = sum(1 for f in rep.findings if f.grade != "info")
    if unchecked:
        rep.notes.append("not covered by the schema, not checked: %s"
                         % ", ".join("%s %d files" % kv for kv in sorted(unchecked.items())))
    return rep


def policy_entry(rep: Report, new_build: int) -> str:
    fams = ", ".join("%s %d" % (k, sum(v.values())) for k, v in sorted(rep.family_counts().items()))
    status = "compatible" if rep.verdict == "compatible" else "incompatible"
    if rep.kind == "verify":
        note = ("datacompat verify against the schema of build %s: %d differ, %d added, %d removed; checked %s"
                % (rep.old_build or "?", rep.changed, len(rep.added), len(rep.removed), fams or "nothing"))
    else:
        note = ("datacompat: %d changed files, %d added, %d removed; %s"
                % (rep.changed, len(rep.added), len(rep.removed), fams or "no changes"))
    return '[[data]]\nbuild = %d\nstatus = "%s"\nnote = "%s"\n' % (new_build, status, note.replace('"', "'"))


def print_report(rep: Report, out) -> None:
    if rep.kind == "verify":
        print("schema build: %s  data build: %s" % (rep.old_build or "?", rep.new_build or "?"), file=out)
        print("schema entries %d, data files %d; differ %d, added %d, removed %d"
              % (rep.old_files, rep.new_files, rep.changed, len(rep.added), len(rep.removed)), file=out)
    else:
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
    for n in rep.notes:
        print("note: %s" % n, file=out)
    print("verdict: %s" % rep.verdict, file=out)


# ── CLI ──────────────────────────────────────────────────────────────────────────────────────────────────────

CASC_STORAGE_DIRS = {"data", "indices", "config", "ecache", "osi"}


def loose_files(root: Path) -> list[str]:
    """Files under an install's Data/ outside the CASC storage folders, which the game reads instead of these."""
    out = []
    for top in sorted(root.iterdir()):
        if not (top.is_dir() and top.name.lower() == "data"):
            continue
        for dirpath, dirs, names in os.walk(top):
            if Path(dirpath) == top:
                dirs[:] = [d for d in dirs if d.lower() not in CASC_STORAGE_DIRS]
            out += [(Path(dirpath) / n).relative_to(root).as_posix() for n in names]
    return sorted(out)


def loose_note(root: Path) -> str | None:
    loose = loose_files(root)
    if not loose:
        return None
    return ("%d loose files under Data/ were not read (for example %s): the game reads its data from CASC and "
            "only uses loose files when started with -direct" % (len(loose), ", ".join(loose[:3])))


def _open(path: str, lib):
    root = Path(path)
    if not root.is_dir():
        raise ValueError("not a directory: %s" % path)
    if lib is None and (root / ".build.info").is_file():
        raise ValueError("%s is an install: pass --casclib to read its CASC data the way the game does" % path)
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

    fpp = sub.add_parser("fingerprint", help="record the data format of one build as a schema TOML")
    fpp.add_argument("data", help="data of a build the image is known to read")
    fpp.add_argument("-o", "--output", required=True, help="schema file to write")
    fpp.add_argument("--casclib", help="CascLib shared library: DATA is then an install root")
    fpp.add_argument("--build", type=int, help="override the build number recorded in the schema")

    vp = sub.add_parser("verify", help="check one build's data against a schema fingerprint")
    vp.add_argument("data", help="data of the build to run against")
    vp.add_argument("--schema", required=True, help="schema file written by fingerprint")
    vp.add_argument("--casclib", help="CascLib shared library: DATA is then an install root")
    vp.add_argument("--build", type=int, help="override the data build number")
    vp.add_argument("--json", action="store_true", help="print the report as JSON")
    vp.add_argument("--policy-entry", action="store_true",
                    help="also print a [[data]] entry for the launcher's --data-policy file")
    args = ap.parse_args(list(argv) if argv is not None else None)

    try:
        if args.cmd == "buildinfo":
            row = parse_build_info((Path(args.install) / ".build.info").read_text(encoding="utf-8"))
            print("version=%s build=%d build_key=%s" % (row.get("Version", ""), build_number(row.get("Version", "")),
                                                        row.get("Build Key", "")))
            return EXIT_COMPATIBLE
        lib = ctypes.CDLL(args.casclib) if args.casclib else None
        if args.cmd == "fingerprint":
            fp = fingerprint(_open(args.data, lib))
            fp["build"] = args.build or fp["build"]
            Path(args.output).write_text(schema_toml(fp), encoding="utf-8")
            print("schema: %d tables, header families %s, %d per-file headers -> %s"
                  % (len(fp["tables"]), ", ".join("%s %d" % (k, len(v)) for k, v in sorted(fp["headers"].items()))
                     or "none", len(fp["files"]), args.output))
            note = loose_note(Path(args.data)) if lib is not None else None
            if note:
                print("note: %s" % note)
            return EXIT_COMPATIBLE
        if args.cmd == "verify":
            src = _open(args.data, lib)
            rep = verify(load_schema(Path(args.schema).read_text(encoding="utf-8")), src)
            note = loose_note(Path(args.data)) if lib is not None else None
            if note:
                rep.notes.append(note)
            rep.new_build = args.build or rep.new_build
        else:
            rep = compare(_open(args.old, lib), _open(args.new, lib))
            rep.old_build = args.old_build or rep.old_build
            rep.new_build = args.new_build or rep.new_build
    except (OSError, ValueError) as e:
        print("error: %s" % e, file=sys.stderr)
        return EXIT_USAGE

    if args.json:
        print(json.dumps(rep.to_json(), indent=1))
    else:
        print_report(rep, sys.stdout)
    if args.policy_entry:
        if rep.new_build is None:
            print("error: data build unknown; pass %s" % ("--build" if rep.kind == "verify" else "--new-build"),
                  file=sys.stderr)
            return EXIT_USAGE
        if rep.verdict == "review":
            print("# verdict is review: resolve the REVIEW items before writing a policy entry", file=sys.stderr)
        else:
            print(policy_entry(rep, rep.new_build))
    return {"compatible": EXIT_COMPATIBLE, "incompatible": EXIT_INCOMPATIBLE}.get(rep.verdict, EXIT_REVIEW)


if __name__ == "__main__":
    sys.exit(main())
