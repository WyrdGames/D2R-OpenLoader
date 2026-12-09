#!/usr/bin/env python3
from __future__ import annotations

import argparse
import hashlib
import struct
import sys
from pathlib import Path

MACHINE_AMD64 = 0x8664
PE32_PLUS_MAGIC = 0x020B
SITES = (
    ("site_frame", True),
    ("site_ui", False),
    ("site_create", False),
    ("site_destroy", False),
)


def rva_to_offset(rva: int, size_of_headers: int, sections: list[tuple[int, int, int, int]], file_len: int) -> int:
    if rva < size_of_headers and rva < file_len:
        return rva
    for va, vsize, raw_off, raw_size in sections:
        span = max(vsize, raw_size)
        if va <= rva < va + span:
            delta = rva - va
            if delta >= raw_size:
                break
            off = raw_off + delta
            if off < file_len:
                return off
    raise ValueError(f"RVA 0x{rva:08X} does not map to file data")


def read_cstring(data: bytes, offset: int) -> str:
    end = data.find(b"\0", offset, min(len(data), offset + 256))
    if end < 0:
        raise ValueError(f"unterminated string at offset 0x{offset:X}")
    return data[offset:end].decode("ascii")


def parse_exports(data: bytes) -> tuple[dict[str, int], int, list[tuple[int, int, int, int]]]:
    if len(data) < 0x40 or data[:2] != b"MZ":
        raise ValueError("invalid DOS header")
    (pe_off,) = struct.unpack_from("<I", data, 0x3C)
    if pe_off + 24 > len(data) or data[pe_off:pe_off + 4] != b"PE\0\0":
        raise ValueError("invalid PE signature")

    machine, sec_count, _, _, _, opt_size, _ = struct.unpack_from("<HHIIIHH", data, pe_off + 4)
    opt_off = pe_off + 24
    if opt_off + opt_size > len(data) or opt_size < 120:
        raise ValueError("truncated optional header")
    (magic,) = struct.unpack_from("<H", data, opt_off)
    if machine != MACHINE_AMD64 or magic != PE32_PLUS_MAGIC:
        raise ValueError("not an AMD64 PE64 image")

    (size_of_headers,) = struct.unpack_from("<I", data, opt_off + 60)
    exp_rva, exp_size = struct.unpack_from("<II", data, opt_off + 112)
    if exp_rva == 0 or exp_size < 40:
        raise ValueError("PE64 image has no export directory")

    sec_off = opt_off + opt_size
    sections: list[tuple[int, int, int, int]] = []
    for i in range(sec_count):
        base = sec_off + i * 40
        _, vsize, va, raw_size, raw_off = struct.unpack_from("<8sIIII", data, base)
        sections.append((va, vsize, raw_off, raw_size))

    exp_off = rva_to_offset(exp_rva, size_of_headers, sections, len(data))
    _, _, _, _, _, _, num_funcs, num_names, funcs_rva, names_rva, ords_rva = struct.unpack_from(
        "<IIHHIIIIIII", data, exp_off
    )
    funcs_off = rva_to_offset(funcs_rva, size_of_headers, sections, len(data))
    names_off = rva_to_offset(names_rva, size_of_headers, sections, len(data))
    ords_off = rva_to_offset(ords_rva, size_of_headers, sections, len(data))

    exports: dict[str, int] = {}
    for i in range(num_names):
        (name_rva,) = struct.unpack_from("<I", data, names_off + i * 4)
        (ord_idx,) = struct.unpack_from("<H", data, ords_off + i * 2)
        if ord_idx >= num_funcs:
            continue
        (func_rva,) = struct.unpack_from("<I", data, funcs_off + ord_idx * 4)
        name = read_cstring(data, rva_to_offset(name_rva, size_of_headers, sections, len(data)))
        exports[name] = func_rva

    return exports, size_of_headers, sections


def main() -> int:
    parser = argparse.ArgumentParser(description="Generate fakegame manifest from a built PE64.")
    parser.add_argument("pe_path", type=Path)
    parser.add_argument("output_path", type=Path)
    parser.add_argument("--image-key", default="fakegame-phase0-x64")
    parser.add_argument("--length", type=int, default=24)
    args = parser.parse_args()

    data = args.pe_path.read_bytes()
    exports, size_of_headers, sections = parse_exports(data)

    lines = [
        "schema_version = 1",
        f'image_key = "{args.image_key}"',
    ]
    for name, hook in SITES:
        if name not in exports:
            raise SystemExit(f"gen_manifest: missing export {name!r} in {args.pe_path}")
        rva = exports[name]
        off = rva_to_offset(rva, size_of_headers, sections, len(data))
        if off + args.length > len(data):
            raise SystemExit(f"gen_manifest: export {name!r} truncated in {args.pe_path}")
        digest = hashlib.sha256(data[off:off + args.length]).hexdigest()
        lines.extend([
            "",
            "[[sites]]",
            f'name = "{name}"',
            f"rva = 0x{rva:08X}",
            f"length = {args.length}",
            f'sha256 = "{digest}"',
            f"hook = {'true' if hook else 'false'}",
        ])

    args.output_path.parent.mkdir(parents=True, exist_ok=True)
    args.output_path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
