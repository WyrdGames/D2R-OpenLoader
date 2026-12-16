#!/usr/bin/env python3
"""PRIVATE. Check the private OpenLoaderCompatCore.dll exports.

1. `dumpbin /exports` output against the generated .def (every name, ordinal, NONAME flag, forwarder).
2. Optionally an image's D2RCore.dll import list (--image, --mapped for a memory-layout dump): every
   import, by name or by ordinal, must resolve to an export of the DLL.
Prints counts only (no addresses).
"""
from __future__ import annotations

import argparse
import re
import struct
import sys

DEF_RE = re.compile(r"^\s+(\S+)=(\S+) @(\d+)( NONAME)?$")
EXTRA_DEF_RE = re.compile(r"^\s+([A-Za-z_][A-Za-z0-9_]*)(?:=(\S+))?$")


def parse_def(path: str) -> tuple[dict[int, tuple[str, bool, str | None]], dict[str, str | None]]:
    by_ordinal: dict[int, tuple[str, bool, str | None]] = {}
    extra_named: dict[str, str | None] = {}
    for line in open(path, encoding="utf-8"):
        stripped = line.rstrip("\r\n")
        if not stripped.strip() or stripped.lstrip().startswith(";") or stripped.strip().upper() == "EXPORTS":
            continue
        m = DEF_RE.match(stripped)
        if m:
            name, target, ordinal, noname = m.groups()
            fwd = target if "." in target else None
            by_ordinal[int(ordinal)] = (name, bool(noname), fwd)
            continue
        m = EXTRA_DEF_RE.match(stripped)
        if m:
            name, target = m.groups()
            fwd = target if target and "." in target else None
            extra_named[name] = fwd
    return by_ordinal, extra_named


def parse_dumpbin(path: str) -> dict[int, tuple[str, str | None]]:
    out = {}
    started = False
    for line in open(path, encoding="utf-8", errors="replace"):
        if "ordinal hint RVA" in line:
            started = True
            continue
        if not started:
            continue
        if line.strip().startswith("Summary"):
            break
        m = re.match(r"^\s+(\d+)\s+(.*)$", line)
        if not m:
            continue
        ordinal, rest = int(m.group(1)), m.group(2)
        fwd = re.search(r"\(forwarded to (\S+)\)", rest)
        if "[NONAME]" in rest:
            out[ordinal] = ("[NONAME]", None)
            continue
        tokens = rest.split()
        # rest is "hint RVA name = sym" or "hint name (forwarded to X)"
        name = tokens[2] if not fwd else tokens[1]
        out[ordinal] = (name, fwd.group(1) if fwd else None)
    return out


def rva_reader(data: bytes, mapped: bool):
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    nsec = struct.unpack_from("<H", data, pe + 6)[0]
    opt_size = struct.unpack_from("<H", data, pe + 20)[0]
    sec_off = pe + 24 + opt_size
    sections = [struct.unpack_from("<IIII", data, sec_off + 40 * i + 8) for i in range(nsec)]

    def off(rva: int) -> int:
        if mapped:
            return rva
        for vsize, va, raw_size, raw_ptr in sections:
            if va <= rva < va + max(vsize, raw_size):
                return raw_ptr + (rva - va)
        raise ValueError("rva not in a section")

    return pe, off


def image_d2rcore_imports(path: str, mapped: bool) -> list[tuple[str, int | str]]:
    data = open(path, "rb").read()
    pe, off = rva_reader(data, mapped)
    imp_rva = struct.unpack_from("<I", data, pe + 24 + 120)[0]
    if imp_rva == 0:
        raise SystemExit("image has no import directory (a memory dump?); use the PV-IMAGE file-layout image")
    found = []
    d = off(imp_rva)
    while True:
        oft, _, _, name_rva, ft = struct.unpack_from("<IIIII", data, d)
        if name_rva == 0:
            break
        dll = data[off(name_rva):].split(b"\0", 1)[0].decode("ascii")
        if dll.lower() == "d2rcore.dll":
            t = off(oft or ft)
            while True:
                (thunk,) = struct.unpack_from("<Q", data, t)
                if thunk == 0:
                    break
                if thunk & (1 << 63):
                    found.append(("ordinal", thunk & 0xFFFF))
                else:
                    found.append(("name", data[off(thunk & 0x7FFFFFFF) + 2:].split(b"\0", 1)[0].decode("ascii")))
                t += 8
        d += 20
    return found


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--def", dest="def_path", required=True)
    ap.add_argument("--dumpbin", required=True)
    ap.add_argument("--image")
    ap.add_argument("--mapped", action="store_true")
    a = ap.parse_args()

    expected, extra_named = parse_def(a.def_path)
    actual = parse_dumpbin(a.dumpbin)
    problems = 0
    for ordinal, (name, noname, fwd) in expected.items():
        got = actual.get(ordinal)
        want_name = "[NONAME]" if noname else name
        if got is None or got[0] != want_name or (fwd and got[1] != fwd):
            problems += 1
    actual_by_name = {name: fwd for name, fwd in actual.values() if name != "[NONAME]"}
    missing_extra = [
        name for name, fwd in extra_named.items()
        if name not in actual_by_name or (fwd and actual_by_name[name] != fwd)
    ]
    problems += len(missing_extra)
    d2r = {o: v for o, v in actual.items() if o in expected}
    named = sum(1 for _, (n, nn, _f) in expected.items() if not nn)
    extra_found = len(extra_named) - len(missing_extra)
    print(f"def entries={len(expected)} dumpbin D2RCore exports={len(d2r)} named={named} "
          f"noname={sum(1 for v in expected.values() if v[1])} forwarders={sum(1 for v in expected.values() if v[2])} "
          f"extra_named={extra_found}/{len(extra_named)} mismatches={problems}")
    if missing_extra:
        print(f"missing extra named exports: {', '.join(sorted(missing_extra))}", file=sys.stderr)
    if a.image:
        by_name = {v[0] for v in expected.values() if not v[1]}
        imports = image_d2rcore_imports(a.image, a.mapped)
        unresolved = [i for i in imports if (i[0] == "ordinal" and i[1] not in expected) or
                      (i[0] == "name" and i[1] not in by_name)]
        print(f"image D2RCore imports={len(imports)} by_name={sum(1 for i in imports if i[0] == 'name')} "
              f"by_ordinal={sum(1 for i in imports if i[0] == 'ordinal')} unresolved={len(unresolved)}")
        problems += len(unresolved)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
