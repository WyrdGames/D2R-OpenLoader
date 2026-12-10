"""Read-only PE surface reader: headers, sections, exports, imports, version resource and hashes. No code is read."""

from __future__ import annotations

import hashlib
import struct
from dataclasses import dataclass, field
from pathlib import Path

DIR_EXPORT = 0
DIR_IMPORT = 1
DIR_RESOURCE = 2
DIR_DEBUG = 6
DIR_DELAY_IMPORT = 13
RT_VERSION = 16
DEBUG_CODEVIEW = 2
MAX_NAME = 512
MAX_ENTRIES = 1 << 16


class PeError(ValueError):
    """The input is not a PE image this reader can parse."""


@dataclass(frozen=True)
class Section:
    name: str
    rva: int
    virtual_size: int
    raw_offset: int
    raw_size: int
    characteristics: int


@dataclass(frozen=True)
class Export:
    ordinal: int
    name: str | None
    forwarder: str | None


@dataclass(frozen=True)
class Import:
    dll: str
    ordinal: int | None
    name: str | None
    delayed: bool


@dataclass
class Surface:
    path: str
    size: int
    sha256: str
    machine: int
    pe32_plus: bool
    timestamp: int
    characteristics: int
    subsystem: int
    sections: list[Section] = field(default_factory=list)
    export_dll_name: str | None = None
    export_timestamp: int = 0
    exports: list[Export] = field(default_factory=list)
    imports: list[Import] = field(default_factory=list)
    version_fixed: dict[str, str] = field(default_factory=dict)
    version_strings: dict[str, str] = field(default_factory=dict)
    pdb_path: str | None = None

    @property
    def is_dll(self) -> bool:
        return bool(self.characteristics & 0x2000)

    def imports_from(self, dll: str) -> list[Import]:
        return [i for i in self.imports if i.dll.lower() == dll.lower()]

    def import_dlls(self) -> list[str]:
        seen: dict[str, None] = {}
        for i in self.imports:
            seen.setdefault(i.dll, None)
        return list(seen)


class _Reader:
    def __init__(self, data: bytes) -> None:
        self.data = data
        if data[:2] != b"MZ":
            raise PeError("missing MZ signature")
        (pe,) = self._at("<I", 0x3C)
        if data[pe:pe + 4] != b"PE\0\0":
            raise PeError("missing PE signature")
        machine, nsec, self.timestamp, _, _, opt_size, self.characteristics = self._at("<HHIIIHH", pe + 4)
        self.machine = machine
        opt = pe + 24
        (magic,) = self._at("<H", opt)
        if magic not in (0x10B, 0x20B):
            raise PeError(f"unknown optional header magic {magic:#x}")
        self.pe32_plus = magic == 0x20B
        (self.subsystem,) = self._at("<H", opt + 68)
        dir_off = opt + (112 if self.pe32_plus else 96)
        (ndirs,) = self._at("<I", dir_off - 4)
        self.dirs = [self._at("<II", dir_off + 8 * i) for i in range(min(ndirs, 16))]
        self.sections = []
        sec = opt + opt_size
        for i in range(nsec):
            raw = data[sec + 40 * i: sec + 40 * i + 40]
            if len(raw) < 40:
                raise PeError("truncated section table")
            name = raw[:8].rstrip(b"\0").decode("latin-1")
            vsize, rva, rsize, roff = struct.unpack_from("<IIII", raw, 8)
            (chars,) = struct.unpack_from("<I", raw, 36)
            self.sections.append(Section(name, rva, vsize, roff, rsize, chars))

    def _at(self, layout: str, off: int):
        try:
            return struct.unpack_from(layout, self.data, off)
        except struct.error as exc:
            raise PeError(f"read past end at {off:#x}") from exc

    def directory(self, index: int) -> tuple[int, int]:
        return self.dirs[index] if index < len(self.dirs) else (0, 0)

    def off(self, rva: int) -> int:
        for s in self.sections:
            if s.rva <= rva < s.rva + max(s.virtual_size, s.raw_size):
                delta = rva - s.rva
                if delta >= s.raw_size:
                    raise PeError(f"rva {rva:#x} lies in uninitialised data")
                return s.raw_offset + delta
        if rva < len(self.data) and (not self.sections or rva < self.sections[0].raw_offset):
            return rva
        raise PeError(f"rva {rva:#x} outside every section")

    def u(self, layout: str, rva: int):
        return self._at(layout, self.off(rva))

    def cstr(self, rva: int) -> str:
        start = self.off(rva)
        end = self.data.find(b"\0", start, start + MAX_NAME)
        if end < 0:
            raise PeError(f"unterminated string at rva {rva:#x}")
        return self.data[start:end].decode("latin-1")


def _exports(r: _Reader) -> tuple[str | None, int, list[Export]]:
    rva, size = r.directory(DIR_EXPORT)
    if not rva:
        return None, 0, []
    _, stamp, _, _, name_rva, base, nfuncs, nnames, funcs, names, ords = r.u("<IIHHIIIIIII", rva)
    if nfuncs > MAX_ENTRIES or nnames > MAX_ENTRIES:
        raise PeError("export table too large")
    by_index: dict[int, str] = {}
    for i in range(nnames):
        (nrva,) = r.u("<I", names + 4 * i)
        (idx,) = r.u("<H", ords + 2 * i)
        by_index[idx] = r.cstr(nrva)
    out = []
    for i in range(nfuncs):
        (frva,) = r.u("<I", funcs + 4 * i)
        if frva == 0:
            continue
        fwd = r.cstr(frva) if rva <= frva < rva + size else None
        out.append(Export(base + i, by_index.get(i), fwd))
    return (r.cstr(name_rva) if name_rva else None), stamp, out


def _thunks(r: _Reader, dll: str, rva: int, delayed: bool) -> list[Import]:
    width, flag = (8, 1 << 63) if r.pe32_plus else (4, 1 << 31)
    out = []
    for i in range(MAX_ENTRIES):
        (v,) = r.u("<Q" if r.pe32_plus else "<I", rva + width * i)
        if v == 0:
            return out
        if v & flag:
            out.append(Import(dll, v & 0xFFFF, None, delayed))
        else:
            out.append(Import(dll, None, r.cstr((v & 0x7FFFFFFF) + 2), delayed))
    raise PeError("import thunk list too long")


def _imports(r: _Reader) -> list[Import]:
    out: list[Import] = []
    rva, _ = r.directory(DIR_IMPORT)
    while rva:
        oft, _, _, name_rva, ft = r.u("<IIIII", rva)
        if not (oft or name_rva or ft):
            break
        out += _thunks(r, r.cstr(name_rva), oft or ft, False)
        rva += 20
    rva, _ = r.directory(DIR_DELAY_IMPORT)
    while rva:
        attrs, name_rva, _, _, int_rva = r.u("<IIIII", rva)[:5]
        if not name_rva:
            break
        if not attrs & 1:
            raise PeError("legacy VA-based delay import descriptor")
        out += _thunks(r, r.cstr(name_rva), int_rva, True)
        rva += 32
    return out


def _resource_leaf(r: _Reader, base: int, type_id: int) -> tuple[int, int] | None:
    def entries(dir_rva: int):
        named, ids = r.u("<HH", base + dir_rva + 12)
        for i in range(named + ids):
            yield r.u("<II", base + dir_rva + 16 + 8 * i)

    for ident, off in entries(0):
        if ident != type_id or not off & 0x80000000:
            continue
        node = off & 0x7FFFFFFF
        while True:
            first = next(entries(node), None)
            if first is None:
                return None
            if first[1] & 0x80000000:
                node = first[1] & 0x7FFFFFFF
                continue
            data_rva, size = r.u("<II", base + first[1])
            return data_rva, size
    return None


def _version(r: _Reader) -> tuple[dict[str, str], dict[str, str]]:
    base, _ = r.directory(DIR_RESOURCE)
    if not base:
        return {}, {}
    leaf = _resource_leaf(r, base, RT_VERSION)
    if not leaf:
        return {}, {}
    start = r.off(leaf[0])
    blob = r.data[start:start + leaf[1]]
    fixed: dict[str, str] = {}
    strings: dict[str, str] = {}

    def node(pos: int, end: int, depth: int) -> None:
        while pos + 6 <= end:
            length, vlen, vtype = struct.unpack_from("<HHH", blob, pos)
            if length == 0:
                return
            stop = min(pos + length, end)
            kend = pos + 6
            while kend + 1 < stop and blob[kend:kend + 2] != b"\0\0":
                kend += 2
            key = blob[pos + 6:kend].decode("utf-16-le", "replace")
            vpos = (kend + 2 + 3) & ~3
            if key == "VS_VERSION_INFO" and vlen >= 52:
                sig, _, fvms, fvls, pvms, pvls = struct.unpack_from("<IIIIII", blob, vpos)
                if sig == 0xFEEF04BD:
                    fixed["FileVersion"] = f"{fvms >> 16}.{fvms & 0xFFFF}.{fvls >> 16}.{fvls & 0xFFFF}"
                    fixed["ProductVersion"] = f"{pvms >> 16}.{pvms & 0xFFFF}.{pvls >> 16}.{pvls & 0xFFFF}"
                node((vpos + vlen + 3) & ~3, stop, depth + 1)
            elif depth >= 3 and vtype == 1:
                raw = blob[vpos:min(vpos + 2 * vlen, stop)]
                strings[key] = raw.decode("utf-16-le", "replace").split("\0", 1)[0]
            elif key in ("StringFileInfo",) or depth == 2:
                node(vpos, stop, depth + 1)
            pos = (pos + length + 3) & ~3

    node(0, len(blob), 0)
    return fixed, strings


def _pdb(r: _Reader) -> str | None:
    rva, size = r.directory(DIR_DEBUG)
    for i in range(size // 28 if rva else 0):
        _, _, _, _, dtype, dsize, _, raw = r.u("<IIHHIIII", rva + 28 * i)
        if dtype == DEBUG_CODEVIEW and r.data[raw:raw + 4] == b"RSDS":
            path = r.data[raw + 24:raw + dsize].split(b"\0", 1)[0]
            return path.decode("utf-8", "replace")
    return None


def read_surface(path: str | Path) -> Surface:
    p = Path(path)
    data = p.read_bytes()
    r = _Reader(data)
    s = Surface(str(p), len(data), hashlib.sha256(data).hexdigest(), r.machine, r.pe32_plus,
                r.timestamp, r.characteristics, r.subsystem, list(r.sections))
    s.export_dll_name, s.export_timestamp, s.exports = _exports(r)
    s.imports = _imports(r)
    s.version_fixed, s.version_strings = _version(r)
    s.pdb_path = _pdb(r)
    return s
