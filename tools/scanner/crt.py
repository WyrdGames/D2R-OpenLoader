"""Identifies MSVC runtime functions by relocation-masked matching against COFF .lib archives."""

from __future__ import annotations

import struct
from collections.abc import Iterator
from pathlib import Path

from pe64 import MACHINE_AMD64, Function, PeImage
from xref import MIN_UNMASKED, masked_sha256

MIN_SIGNATURE = 16
ARCHIVE_MAGIC = b"!<arch>\n"
SECTION_CODE = 0x00000020
RELOC_OVERFLOW = 0x01000000
# AMD64 COFF relocation type -> patched width in bytes
RELOC_WIDTHS = {0x1: 8, 0x2: 4, 0x3: 4, 0x4: 4, 0x5: 4, 0x6: 4, 0x7: 4, 0x8: 4, 0x9: 4, 0xA: 2, 0xB: 4, 0xC: 1}
BIGOBJ_CLASS_ID = bytes.fromhex("c7a1bad1eebaa94baf20faf66aa4dcb8")

Signatures = dict[int, dict[bytes, set[str]]]


class LibraryError(ValueError):
    """The input is not a readable COFF archive."""


def _members(data: bytes) -> Iterator[bytes]:
    if not data.startswith(ARCHIVE_MAGIC):
        raise LibraryError("not a COFF archive")
    offset = len(ARCHIVE_MAGIC)
    while offset + 60 <= len(data):
        header = data[offset:offset + 60]
        if header[58:] != b"`\n":
            raise LibraryError(f"bad archive member header at {offset}")
        name, size_field = header[:16].rstrip(), header[48:58].strip()
        offset += 60
        if not size_field.isdigit() or offset + int(size_field) > len(data):
            raise LibraryError(f"archive member at {offset - 60} has a bad or truncated size")
        size = int(size_field)
        if name not in (b"/", b"//", b"/<ECSYMBOLS>/"):
            yield data[offset:offset + size]
        offset += size + (size & 1)
    if offset < len(data):
        raise LibraryError(f"truncated archive member header at {offset}")


def _require(member: bytes, offset: int, size: int, what: str) -> None:
    if offset + size > len(member):
        raise LibraryError(f"{what} runs past the end of its archive member")


def _code_sections(member: bytes) -> Iterator[tuple[bytes, bytes]]:
    """(code, mask) for every x86-64 code section of one object file."""
    if member[:4] == b"\0\0\xff\xff":
        if member[12:28] != BIGOBJ_CLASS_ID or struct.unpack_from("<H", member, 6)[0] != MACHINE_AMD64:
            return
        (count,) = struct.unpack_from("<I", member, 44)
        table = 56
    else:
        machine, count, _, _, _, optional_size, _ = struct.unpack_from("<HHIIIHH", member)
        if machine != MACHINE_AMD64:
            return
        table = 20 + optional_size
    _require(member, table, 40 * count, "section table")
    for index in range(count):
        fields = struct.unpack_from("<8sIIIIIIHHI", member, table + 40 * index)
        size, raw, relocations, relocation_count, flags = fields[3], fields[4], fields[5], fields[7], fields[9]
        if not flags & SECTION_CODE or not size or not raw:
            continue
        _require(member, raw, size, "section data")
        first = 0
        if flags & RELOC_OVERFLOW and relocation_count == 0xFFFF:
            (relocation_count,) = struct.unpack_from("<I", member, relocations)
            first = 1
        _require(member, relocations, 10 * relocation_count, "relocation table")
        mask = bytearray(b"\xff" * size)
        for entry in range(first, relocation_count):
            address, _, kind = struct.unpack_from("<IIH", member, relocations + 10 * entry)
            width = RELOC_WIDTHS.get(kind, 0)
            _require(member[raw:raw + size], address, width, "relocation target")
            for position in range(address, address + width):
                mask[position] = 0
        yield member[raw:raw + size], bytes(mask)


def library_signatures(paths: list[str | Path]) -> Signatures:
    signatures: Signatures = {}
    for path in paths:
        data = Path(path).read_bytes()
        try:
            for member in _members(data):
                for code, mask in _code_sections(member):
                    if len(code) >= MIN_SIGNATURE and mask.count(0xFF) >= MIN_UNMASKED:
                        signatures.setdefault(len(code), {}).setdefault(mask, set()).add(masked_sha256(code, mask))
        except (struct.error, LibraryError) as error:
            raise LibraryError(f"{Path(path).name}: {error}") from None
    return signatures


def runtime_functions(image: PeImage, signatures: Signatures) -> frozenset[Function]:
    found = set()
    for function in image.functions:
        masks = signatures.get(function.size)
        if not masks:
            continue
        code = image.read(function.begin, function.size)
        if any(masked_sha256(code, mask) in digests for mask, digests in masks.items()):
            found.add(function)
    return frozenset(found)
