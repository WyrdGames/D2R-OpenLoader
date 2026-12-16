#!/usr/bin/env python3
"""Check every rva binding against the d2r-91923-clean image (file or mapped layout): fn in an executable section, var in a data section, no thunk into a D2RCore import."""

import argparse
from pathlib import Path
import re
import struct
import sys
import tomllib


def sections(img):
    lf = struct.unpack_from("<I", img, 0x3C)[0]
    nsec = struct.unpack_from("<H", img, lf + 6)[0]
    stamp = struct.unpack_from("<I", img, lf + 8)[0]
    optsz = struct.unpack_from("<H", img, lf + 20)[0]
    size_of_image = struct.unpack_from("<I", img, lf + 24 + 56)[0]
    out = []
    base = lf + 24 + optsz
    for i in range(nsec):
        name, vsize, va, rawsz, rawptr, _, _, _, _, chars = struct.unpack_from("<8sIIIIIIHHI", img, base + 40 * i)
        out.append((name.rstrip(b"\0").decode(errors="replace"), va, vsize, chars, rawptr, rawsz))
    return stamp, size_of_image, out


def reader(img, secs, mapped):
    def read(rva, n):
        if mapped:
            return img[rva:rva + n]
        for _, va, vsize, _, rawptr, rawsz in secs:
            if va <= rva and rva + n <= va + min(vsize, rawsz):
                return img[rawptr + rva - va:rawptr + rva - va + n]
        return b""
    return read


def d2rcore_iat_slots(path):
    slots = set()
    for line in open(path, encoding="utf-8"):
        if line.startswith("#") or not line.strip():
            continue
        parts = line.rstrip("\n").split("\t")
        slots.add(int(parts[2], 16))
    return slots


def check_witnesses(path, table, read, dump, errors):
    """Fail closed: a witnessed field must be bound, non-zero, and equal the disp32 inside an image instruction that reads it."""
    fields = {b["name"]: b for b in table.get("binding", []) if b.get("kind") == "field"}
    count = 0
    for line in open(path, encoding="utf-8"):
        if line.startswith("#") or not line.strip():
            continue
        name, rva_s, off_s, hexbytes = line.rstrip("\n").split("\t")[:4]
        rva, off, want = int(rva_s, 16), int(off_s), bytes.fromhex(hexbytes)
        count += 1
        b = fields.get(name)
        if b is None:
            errors.append(f"{name}: witnessed field is not bound as a field")
            continue
        value = b["value"]
        if value == 0:
            errors.append(f"{name}: witnessed field value is zero")
        if int.from_bytes(want[off:off + 4], "little", signed=True) != value:
            errors.append(f"{name}: value {value:#x} differs from the disp32 in the witness at {rva:#x}")
        if read(rva, len(want)) != want:
            errors.append(f"{name}: witness bytes at {rva:#x} differ from the image")
        if dump is not None and dump[rva:rva + len(want)] != want:
            errors.append(f"{name}: witness bytes at {rva:#x} differ from the dump")
    return count


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--image", required=True, help="image the host maps (file layout), or a mapped-layout dump; read only")
    ap.add_argument("--dump", help="mapped-layout dump the RVAs were taken from; each fn's first bytes must match the image")
    ap.add_argument("--table", required=True)
    ap.add_argument("--imports", required=True, help="rebuild core/dll/game_d2rcore_imports.tsv, read only")
    ap.add_argument("--witnesses", default=str(Path(__file__).with_name("field_witnesses.tsv")),
                    help="field offset witnesses: image instructions that carry a bound field's offset as a disp32")
    args = ap.parse_args()

    img = open(args.image, "rb").read()
    table = tomllib.load(open(args.table, "rb"))
    stamp, soi, secs = sections(img)
    errors = []
    if stamp != table["image"]["time_date_stamp"] or soi != table["image"]["size_of_image"]:
        errors.append("image identity differs from [image]")
    iat = d2rcore_iat_slots(args.imports)
    read = reader(img, secs, len(img) == soi)
    dump = open(args.dump, "rb").read() if args.dump else None
    compared = hooked = 0

    checked = {"fn": 0, "var": 0}
    for b in table.get("binding", []):
        if "rva" not in b:
            continue
        rva, kind, name = b["rva"], b["kind"], b["name"]
        sec = next((s for s in secs if s[1] <= rva < s[1] + s[2]), None)
        if sec is None:
            errors.append(f"{name}: rva outside every section")
            continue
        executable = bool(sec[3] & 0x20000000)
        if kind == "fn":
            if not executable:
                errors.append(f"{name}: fn rva not in an executable section")
            code = read(rva, 16)
            if len(code) != 16:
                errors.append(f"{name}: fn rva has no file bytes")
                continue
            if dump is not None:
                compared += 1
                seen = dump[rva:rva + 16]
                if seen != code and seen[0] == 0xE9 and seen[5:] == code[5:]:
                    hooked += 1  # the dump was taken with the shipped core's 5-byte jmp hook on this entry
                elif seen != code:
                    errors.append(f"{name}: fn bytes differ from the dump")
            if code[:2] == b"\xff\x25":
                target = rva + 6 + struct.unpack_from("<i", code, 2)[0]
                if target in iat:
                    errors.append(f"{name}: fn is a thunk into a D2RCore import")
        elif kind == "var" and executable:
            errors.append(f"{name}: var rva in an executable section")
        checked[kind] += 1

    witnessed = check_witnesses(args.witnesses, table, read, dump, errors)

    for e in errors:
        print("error:", e, file=sys.stderr)
    print(f"checked {checked['fn']} fn and {checked['var']} var rva bindings against the image: "
          f"{compared} fn compared with the dump ({hooked} hooked there), {witnessed} field witnesses, {len(errors)} problem(s)")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
