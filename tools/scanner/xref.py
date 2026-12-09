"""String-hash cross references and relocation-masked function fingerprints."""

from __future__ import annotations

import bisect
import hashlib
import re
import struct
from collections.abc import Iterator
from dataclasses import dataclass

import x64
from pe64 import Function, PeImage

MIN_STRING_CHARS = 4
MAX_STRING_CHARS = 4096
DEFAULT_LENGTH = 32
MAX_LENGTH = 4096
MIN_UNMASKED = 8

_CHAR = rb"[\t\n\r\x20-\x7e]"
_ASCII = re.compile(rb"(%s{%d,%d})\0" % (_CHAR, MIN_STRING_CHARS, MAX_STRING_CHARS))
_UTF16 = re.compile(rb"((?:%s\0){%d,%d})\0\0" % (_CHAR, MIN_STRING_CHARS, MAX_STRING_CHARS))
# Lookaheads so that a candidate starting inside another candidate is still seen.
_LEA = re.compile(rb"(?=[\x48\x4c]\x8d[\x05\x0d\x15\x1d\x25\x2d\x35\x3d].{4})", re.DOTALL)
_BRANCH = re.compile(rb"(?=[\xe8\xe9].{4})", re.DOTALL)


class FingerprintError(ValueError):
    """A function window cannot be turned into a usable masked hash."""


@dataclass(frozen=True)
class Fingerprint:
    length: int
    mask: bytes
    sha256: str

    @property
    def mask_hex(self) -> str | None:
        return None if self.mask == b"\xff" * self.length else self.mask.hex()


def sha256_hex(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def text_hashes(text: str) -> dict[str, str]:
    """Hashes of `text` as it would be stored in an image, without the terminator."""
    return {"ascii": sha256_hex(text.encode("ascii")), "utf16le": sha256_hex(text.encode("utf-16-le"))}


def references(image: PeImage) -> Iterator[tuple[int, int]]:
    """(instruction RVA, target RVA) of every RIP-relative LEA and rel32 CALL/JMP candidate."""
    for section in image.sections:
        if not section.executable:
            continue
        code = image.section_bytes(section)
        for pattern, size in ((_LEA, 7), (_BRANCH, 5)):
            for match in pattern.finditer(code):
                offset = match.start()
                (displacement,) = struct.unpack_from("<i", code, offset + size - 4)
                yield section.rva + offset, section.rva + offset + size + displacement


def string_xrefs(image: PeImage) -> dict[str, frozenset[Function]]:
    """Hash of each referenced .rdata string -> referencing functions; empty if only code without .pdata does."""
    rdata = image.section(".rdata")
    data = image.section_bytes(rdata)
    hashes: dict[int, tuple[str, ...]] = {}
    found: dict[str, set[Function]] = {}
    for source, target in references(image):
        if not rdata.rva <= target < rdata.end:
            continue
        if target not in hashes:
            offset = target - rdata.rva
            matches = (pattern.match(data, offset) for pattern in (_ASCII, _UTF16))
            hashes[target] = tuple(sha256_hex(match.group(1)) for match in matches if match)
        if not hashes[target]:
            continue
        function = image.function_containing(source)
        for digest in hashes[target]:
            functions = found.setdefault(digest, set())
            if function is not None:
                functions.add(function)
    return {digest: frozenset(functions) for digest, functions in found.items()}


def parse_mask(mask_hex: str, length: int) -> bytes:
    """One byte per hashed byte: ff keeps it, 00 zeroes it before hashing."""
    try:
        mask = bytes.fromhex(mask_hex)
    except ValueError:
        raise FingerprintError("mask is not hexadecimal") from None
    if len(mask) != length or len(mask_hex) != 2 * length:
        raise FingerprintError(f"mask must be exactly {2 * length} hex digits")
    if any(byte not in (0x00, 0xFF) for byte in mask):
        raise FingerprintError("mask bytes must be 00 or ff")
    return mask


def masked_sha256(data: bytes, mask: bytes) -> str:
    if len(data) != len(mask):
        raise FingerprintError("mask and data lengths differ")
    return sha256_hex(bytes(byte & keep for byte, keep in zip(data, mask)))


def relocated_offsets(image: PeImage, rva: int, length: int) -> Iterator[int]:
    """Window offsets covered by a DIR64 base relocation."""
    first = bisect.bisect_left(image.relocations, rva - 7)
    for relocation in image.relocations[first:bisect.bisect_left(image.relocations, rva + length)]:
        yield from range(max(relocation - rva, 0), min(relocation - rva + 8, length))


def derive_mask(image: PeImage, rva: int, length: int) -> bytes:
    """Zeroes the position-dependent bytes of the window: relative fields, image offsets and relocations."""
    mask = bytearray(b"\xff" * length)

    def clear(first: int, size: int) -> None:
        for index in range(first, min(first + size, length)):
            mask[index] = 0

    code = image.read(rva, min(length + x64.MAX_INSTRUCTION, image.size_of_image - rva))
    offset = 0
    image_base_registers: set[int] = set()
    while offset < length:
        try:
            instruction = x64.decode(code, offset)
        except x64.DecodeError as error:
            raise FingerprintError(f"cannot derive a mask at 0x{rva:x}: {error}; give an explicit mask") from None
        if instruction.relative is not None:
            clear(offset + instruction.relative, 4)
        # MSVC reaches switch tables and global arrays as [register holding __ImageBase + index + RVA].
        if instruction.based is not None and image_base_registers.intersection(instruction.registers):
            clear(offset + instruction.based, 4)
        if instruction.lea_register is not None:
            at = offset + instruction.relative
            if rva + offset + instruction.length + int.from_bytes(code[at:at + 4], "little", signed=True) == 0:
                image_base_registers.add(instruction.lea_register)
            else:
                image_base_registers.discard(instruction.lea_register)
        offset += instruction.length
    for position in relocated_offsets(image, rva, length):
        mask[position] = 0
    return bytes(mask)


def fingerprint(image: PeImage, function: Function, length: int | None = None,
                mask_hex: str | None = None) -> Fingerprint:
    if length is None:
        length = min(DEFAULT_LENGTH, function.size)
    if length > function.size:
        raise FingerprintError(f"length {length} exceeds the {function.size}-byte function at 0x{function.begin:x}")
    if mask_hex is None:
        mask = derive_mask(image, function.begin, length)
    else:
        mask = parse_mask(mask_hex, length)
        if kept := [offset for offset in relocated_offsets(image, function.begin, length) if mask[offset]]:
            raise FingerprintError(f"mask keeps base-relocated byte {kept[0]} of the function at 0x{function.begin:x}")
    if mask.count(0xFF) < MIN_UNMASKED:
        raise FingerprintError(f"fewer than {MIN_UNMASKED} unmasked bytes at 0x{function.begin:x}")
    return Fingerprint(length, mask, masked_sha256(image.read(function.begin, length), mask))
