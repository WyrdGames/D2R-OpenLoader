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
    """Game files (``data/``, ``locales/``) under a directory, keyed by lower-case forward-slash path."""

    def __init__(self, root: Path):
        self.root = root
        self._paths: dict[str, Path] = {}
        for dirpath, _dirs, files in os.walk(root):
            for name in files:
                p = Path(dirpath) / name
                key = p.relative_to(root).as_posix().lower()
                if key.startswith(("data/", "locales/")):
                    self._paths[key] = p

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
    ca, cb = Counter(a), Counter(b)
    if ca == cb:
        return Finding(path, "excel-txt", "info", "columns reordered (read by name)")
    added, removed = sorted((cb - ca).elements()), sorted((ca - cb).elements())
    return Finding(path, "excel-txt", "review", "columns added %s removed %s" % (added, removed))


def _bin_record(data: bytes) -> tuple[int, float] | None:
    if len(data) < 4:
        return None
    count = struct.unpack_from("<I", data)[0]
    if count == 0:
        return (0, 0.0)
    return (count, (len(data) - 4) / count)


LAYOUTS = {"short": "too short for a record count", "empty": "empty table",
           "irregular": "size is not count * record size"}


def record_size(data: bytes) -> tuple[int | None, str]:
    """The BIN record size, or None and why (a LAYOUTS key) it cannot be derived from the u32 row-count header."""
    rec = _bin_record(data)
    if rec is None:
        return None, "short"
    if rec[0] == 0:
        return None, "empty"
    if rec[1] != int(rec[1]):
        return None, "irregular"
    return int(rec[1]), ""


def check_record_size(path: str, a: tuple[int | None, str], b: tuple[int | None, str]) -> Finding:
    if a[0] is None or b[0] is None:
        return Finding(path, "excel-bin", "review", "old: %s; new: %s"
                       % (LAYOUTS.get(a[1], "record size %s" % a[0]), LAYOUTS.get(b[1], "record size %s" % b[0])))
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


def family_of(path: str) -> str:
    rule = classify(path)
    if rule is not None:
        return rule[0]
    name = path.rsplit("/", 1)[-1]
    return "other:" + (name.rsplit(".", 1)[-1] if "." in name else "(none)")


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
            ha, hb = old.read(path, 4), new.read(path, 4)
            grade = "info" if ha == hb else "review"
            rep.findings.append(Finding(path, family_of(path), grade,
                                        "no format rule; magic %s" % ("same" if ha == hb else "differs")))
            continue
        family, check, whole = rule
        limit = None if whole else HEADER_BYTES
        rep.findings.append(check(path, old.read(path, limit), new.read(path, limit)))
    return rep


# ── schema fingerprint ───────────────────────────────────────────────────────────────────────────────────────

SCHEMA_VERSION = 1
MAGIC_BYTES = 4
# compare grades these info whatever changes, so verify does not need a baseline for them
EXEMPT_FAMILIES = {"version-stamp", "strings"}
# the compiled formula tables (itemscode.bin, ...) hold bytecode, not count * record-size rows
CODE_TABLE_SUFFIX = "code.bin"


def json_digest(data: bytes) -> str:
    """A digest of a JSON file's key schema, or of its bytes when it does not parse."""
    try:
        keys = "\n".join(sorted(json_schema(_load_json(data))))
    except ValueError:
        return "raw:" + hashlib.sha256(data).hexdigest()[:32]
    return "keys:" + hashlib.sha256(keys.encode("utf-8")).hexdigest()[:32]


def _table_entry(data: bytes) -> dict:
    size, layout = record_size(data)
    return {"record_size": size} if size is not None else {"layout": layout}


def fingerprint(src) -> dict:
    """The format facts of one build's data: what ``verify`` later checks another build against."""
    fp: dict = {"schema": SCHEMA_VERSION, "build": src.build(), "build_key": src.build_key(),
                "tables": {}, "headers": defaultdict(set), "files": {}, "json": {}, "magic": {}}
    for path in sorted(src.paths()):
        family = family_of(path)
        if family in EXEMPT_FAMILIES:
            continue
        if family == "excel-txt":
            fp["tables"][path] = {"columns": _excel_columns(src.read(path))}
        elif family == "excel-bin":
            fp["tables"][path] = _table_entry(src.read(path))
        elif family in PER_FILE_HEADERS:
            fp["files"][path] = header_value(family, src.read(path, HEADER_BYTES))
        elif family in HEADER_SPANS:
            fp["headers"][family].add(header_value(family, src.read(path, HEADER_BYTES)))
        elif family == "json":
            fp["json"][path] = json_digest(src.read(path))
        else:
            fp["magic"][path] = src.read(path, MAGIC_BYTES).hex()
    if not fp["tables"]:
        raise ValueError("no Excel tables (data/global/excel/) found to fingerprint")
    fp["headers"] = {k: sorted(v) for k, v in fp["headers"].items()}
    return fp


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
    for section in ("files", "json", "magic"):
        out += ["", "[%s]" % section]
        out += ["%s = %s" % (_toml_str(k), _toml_str(v)) for k, v in sorted(fp[section].items())]
    for path, t in sorted(fp["tables"].items()):
        out += ["", "[tables.%s]" % _toml_str(path)]
        if "columns" in t:
            out.append("columns = %s" % _toml_list(t["columns"]))
        elif "record_size" in t:
            out.append("record_size = %d" % t["record_size"])
        else:
            out.append("layout = %s  # %s" % (_toml_str(t["layout"]), LAYOUTS[t["layout"]]))
    return "\n".join(out) + "\n"


def _is_str_list(v) -> bool:
    return isinstance(v, list) and all(isinstance(i, str) for i in v)


def _bad_table(path: str, t) -> bool:
    if not isinstance(t, dict):
        return True
    if family_of(path) == "excel-txt":
        return set(t) != {"columns"} or not _is_str_list(t["columns"])
    if family_of(path) != "excel-bin":
        return True
    if set(t) == {"record_size"}:
        v = t["record_size"]
        return not isinstance(v, int) or isinstance(v, bool) or v <= 0
    return set(t) != {"layout"} or t["layout"] not in LAYOUTS


def load_schema(text: str) -> dict:
    try:
        fp = tomllib.loads(text)
    except tomllib.TOMLDecodeError as e:
        raise ValueError("schema: %s" % e) from None
    if fp.get("schema") != SCHEMA_VERSION:
        raise ValueError("schema: schema must be %d" % SCHEMA_VERSION)
    unknown = set(fp) - {"schema", "build", "build_key", "tables", "headers", "files", "json", "magic"}
    if unknown:
        raise ValueError("schema: unknown keys %s" % sorted(unknown))
    for section in ("headers", "files", "json", "magic"):
        fp.setdefault(section, {})
        if not isinstance(fp[section], dict):
            raise ValueError("schema: %s must be a table" % section)
    if not fp.get("tables") or not isinstance(fp["tables"], dict):
        raise ValueError("schema: no [tables.*] entries")
    for path, t in fp["tables"].items():
        if _bad_table(path, t):
            raise ValueError("schema: bad table entry %s" % path)
    for family, values in fp["headers"].items():
        if family not in HEADER_SPANS or family in PER_FILE_HEADERS or not _is_str_list(values):
            raise ValueError("schema: [headers] has no family %s" % family)
    belongs = {"files": lambda p: family_of(p) in PER_FILE_HEADERS,
               "json": lambda p: family_of(p) == "json",
               "magic": lambda p: family_of(p).startswith("other:")}
    for section, check in belongs.items():
        for path, value in fp[section].items():
            if not check(path) or not isinstance(value, str):
                raise ValueError("schema: [%s] entry %s does not belong there" % (section, path))
    return fp


def _verify_file(fp: dict, path: str, family: str, src) -> Finding:
    if family == "excel-txt":
        return check_columns(path, fp["tables"][path]["columns"], _excel_columns(src.read(path)))
    if family == "excel-bin":
        base = fp["tables"][path]
        base_size = (base.get("record_size"), base.get("layout", ""))
        size = record_size(src.read(path))
        if base_size[0] is None and base_size == size and path.endswith(CODE_TABLE_SUFFIX):
            return Finding(path, family, "info", "formula code table (%s)" % LAYOUTS[size[1]])
        return check_record_size(path, base_size, size)
    if family in PER_FILE_HEADERS:
        same = header_value(family, src.read(path, HEADER_BYTES)) == fp["files"][path]
        return Finding(path, family, "info" if same else "format",
                       "same header" if same else "header differs from the schema")
    if family == "json":
        same = json_digest(src.read(path)) == fp["json"][path]
        return Finding(path, family, "info" if same else "review",
                       "same key schema" if same else "key schema differs from the schema")
    same = src.read(path, MAGIC_BYTES).hex() == fp["magic"][path]
    return Finding(path, family, "info" if same else "review",
                   "no format rule; magic %s" % ("same" if same else "differs from the schema"))


def verify(fp: dict, src) -> Report:
    """Grade one build's data against a fingerprint: anything the schema does not cover needs review."""
    paths = set(src.paths())
    if not paths:
        raise ValueError("no game files found")
    entries = set(fp["tables"]) | set(fp["files"]) | set(fp["json"]) | set(fp["magic"])
    covered = {family_of(p) for p in entries} | set(fp["headers"])
    rep = Report(fp.get("build"), src.build(), len(entries), len(paths), 0, kind="verify")
    uncovered: Counter = Counter()
    for path in sorted(paths):
        family = family_of(path)
        if family in EXEMPT_FAMILIES:
            continue
        if family not in covered:
            uncovered[family] += 1
        elif family in fp["headers"]:
            value = header_value(family, src.read(path, HEADER_BYTES))
            known = value in fp["headers"][family]
            rep.findings.append(Finding(path, family, "info" if known else "format",
                                        "known header" if known else "header %s is not in the schema" % value))
        elif path not in entries:
            rep.added.append(path)
        else:
            rep.findings.append(_verify_file(fp, path, family, src))
    for family, n in sorted(uncovered.items()):
        rep.findings.append(Finding("(%d files)" % n, family, "review", "the schema has no files of this family"))
    rep.removed = sorted(entries - paths)
    rep.changed = sum(1 for f in rep.findings if f.grade != "info")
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
            print("schema: %d tables, header families %s, %d per-file headers, %d JSON, %d other files -> %s"
                  % (len(fp["tables"]), ", ".join("%s %d" % (k, len(v)) for k, v in sorted(fp["headers"].items()))
                     or "none", len(fp["files"]), len(fp["json"]), len(fp["magic"]), args.output))
            missing = sorted(set(HEADER_SPANS) - set(fp["headers"]) - {family_of(p) for p in fp["files"]})
            if missing:
                print("note: no files of %s: verify grades data that has them as review" % ", ".join(missing))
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
