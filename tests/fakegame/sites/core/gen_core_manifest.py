#!/usr/bin/env python3
"""Writes or checks manifests/fakegame/core.toml from a built core-sites image (hash-only, schema v2)."""
from __future__ import annotations

import argparse
import hashlib
import struct
import sys
from pathlib import Path

IMAGE_KEY = "fakegame-x64"
MASK_CALL = "ff" * 5 + "00" * 4 + "ff" * 5
SITES = (
    ("core_add", "site_core_add", "function", 9, ""),
    ("core_call", "site_core_call", "function", 14, MASK_CALL),
    ("core_slot", "site_core_slot", "pointer_slot", 8, "00" * 8),
)


def exports(data: bytes) -> dict[str, int]:
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    nsec, = struct.unpack_from("<H", data, pe + 6)
    opt_size, = struct.unpack_from("<H", data, pe + 20)
    opt = pe + 24
    exp_rva, = struct.unpack_from("<I", data, opt + 112)
    secs = [struct.unpack_from("<xxxxxxxxIIII", data, opt + opt_size + 40 * i) for i in range(nsec)]

    def off(rva: int) -> int:
        for vsize, va, rawsize, rawoff in secs:
            if va <= rva < va + max(vsize, rawsize):
                return rawoff + rva - va
        raise ValueError(f"rva {rva:#x} not in a section")

    e = off(exp_rva)
    count, funcs, names, ords = struct.unpack_from("<I", data, e + 24)[0], *struct.unpack_from("<III", data, e + 28)
    result = {}
    for i in range(count):
        name_rva, = struct.unpack_from("<I", data, off(names) + 4 * i)
        ordinal, = struct.unpack_from("<H", data, off(ords) + 2 * i)
        func, = struct.unpack_from("<I", data, off(funcs) + 4 * ordinal)
        start = off(name_rva)
        result[data[start:data.index(b"\0", start)].decode()] = func
    return result, off


def render(image: Path) -> str:
    data = image.read_bytes()
    table, off = exports(data)
    lines = ["schema_version = 2", "", "[image]", f'key = "{IMAGE_KEY}"']
    for name, symbol, kind, length, mask in SITES:
        rva = table[symbol]
        raw = data[off(rva):off(rva) + length]
        kept = bytes(b & m for b, m in zip(raw, bytes.fromhex(mask) if mask else b"\xff" * length))
        lines += ["", "[[entry]]", f'name = "{name}"', 'side = "fakegame"', f'kind = "{kind}"',
                  f"rva = 0x{rva:08X}", f"length = {length}"]
        if mask:
            lines.append(f'mask = "{mask}"')
        lines.append(f'sha256 = "{hashlib.sha256(kept).hexdigest()}"')
    return "\n".join(lines) + "\n"


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("image", type=Path)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    text = render(args.image)
    if args.check:
        if args.manifest.read_text(encoding="utf-8") != text:
            print(f"{args.manifest} is out of date; regenerate it from {args.image}", file=sys.stderr)
            return 1
        return 0
    args.manifest.write_text(text, encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
