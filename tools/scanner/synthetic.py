"""Builds small, fully synthetic PE64 images and COFF archives for the scanner tests."""

from __future__ import annotations

import struct
from dataclasses import dataclass, field

SECTION_ALIGNMENT = 0x1000
FILE_ALIGNMENT = 0x200
IMAGE_BASE = 0x140000000
CODE, EXECUTE, READ, WRITE, DATA = 0x20, 0x20000000, 0x40000000, 0x80000000, 0x40
RELOC_OVERFLOW = 0x01000000
BIGOBJ_CLASS_ID = bytes.fromhex("c7a1bad1eebaa94baf20faf66aa4dcb8")

# sub rsp, 0x28 / mov eax, imm32 / add rsp, 0x28 / ret
PROLOGUE = bytes.fromhex("4883ec28")
EPILOGUE = bytes.fromhex("4883c428c3")


def marker(value: int) -> bytes:
    """mov eax, imm32: makes otherwise equal functions distinct."""
    return b"\xb8" + struct.pack("<I", value)


def lea(register: int, label: str) -> tuple:
    return ("lea", register, label)


def call(label: str) -> tuple:
    return ("call", label)


def absolute(label: str) -> tuple:
    """movabs rax, imm64 with a DIR64 base relocation."""
    return ("absolute", label)


@dataclass
class Func:
    name: str
    body: list
    chained_to: str | None = None


@dataclass
class Image:
    data: bytes
    mapped: bytes
    rva: dict = field(default_factory=dict)
    size: dict = field(default_factory=dict)


def _size(item) -> int:
    if isinstance(item, bytes):
        return len(item)
    return {"lea": 7, "call": 5, "absolute": 10}[item[0]]


def _align(value: int, alignment: int) -> int:
    return (value + alignment - 1) // alignment * alignment


def build_image(functions: list[Func], strings: dict | None = None, *, timestamp: int = 0x11223344,
                rdata_padding: bytes = bytes(16), text_padding: int = 0) -> Image:
    """`strings` maps a label to text, or to (text, "utf16le"), laid out in .rdata."""
    labels = [function.name for function in functions] + list(strings or {}) + ["data", "pdata"]
    if len(labels) != len(set(labels)):
        raise ValueError("function names and string labels must be distinct")
    rva, size = {}, {}
    text_rva = SECTION_ALIGNMENT
    cursor = text_rva + text_padding
    for function in functions:
        rva[function.name] = cursor
        size[function.name] = sum(map(_size, function.body))
        cursor = _align(cursor + size[function.name], 16)
    text_size = cursor - text_rva

    rdata_rva = _align(text_rva + text_size, SECTION_ALIGNMENT)
    rdata = bytearray(rdata_padding)
    for label, value in (strings or {}).items():
        text, encoding = value if isinstance(value, tuple) else (value, "ascii")
        if encoding == "utf16le" and len(rdata) % 2:
            rdata += b"\0"
        rva[label] = rdata_rva + len(rdata)
        rdata += text.encode("utf-16-le" if encoding == "utf16le" else "ascii")
        rdata += bytes(2 if encoding == "utf16le" else 1)
    rdata += bytes(-len(rdata) % 4)

    unwind = {}
    for function in functions:
        unwind[function.name] = rdata_rva + len(rdata)
        if function.chained_to:
            parent = function.chained_to
            rdata += struct.pack("<BBBBIII", 0x21, 0, 0, 0, rva[parent], rva[parent] + size[parent], unwind[parent])
        else:
            rdata += bytes.fromhex("01000000")

    data_rva = _align(rdata_rva + len(rdata), SECTION_ALIGNMENT)
    data_section = bytes(64)
    rva["data"] = data_rva

    text = bytearray(b"\xcc" * text_size)
    relocations = []
    for function in functions:
        position = rva[function.name]
        for item in function.body:
            if isinstance(item, bytes):
                encoded = item
            elif item[0] == "lea":
                _, register, label = item
                encoded = bytes((0x48 if register < 8 else 0x4C, 0x8D, 0x05 | (register & 7) << 3))
                encoded += struct.pack("<i", rva[label] - (position + 7))
            elif item[0] == "call":
                encoded = b"\xe8" + struct.pack("<i", rva[item[1]] - (position + 5))
            else:
                encoded = b"\x48\xb8" + struct.pack("<Q", IMAGE_BASE + rva[item[1]])
                relocations.append(position + 2)
            text[position - text_rva:position - text_rva + len(encoded)] = encoded
            position += len(encoded)

    pdata_rva = rva["pdata"] = _align(data_rva + len(data_section), SECTION_ALIGNMENT)
    pdata = b"".join(struct.pack("<III", rva[f.name], rva[f.name] + size[f.name], unwind[f.name]) for f in functions)

    reloc_rva = _align(pdata_rva + len(pdata), SECTION_ALIGNMENT)
    reloc = bytearray()
    for page in sorted({address & ~0xFFF for address in relocations}):
        entries = [0xA000 | (address & 0xFFF) for address in relocations if address & ~0xFFF == page]
        entries += [0] * (len(entries) % 2)
        reloc += struct.pack(f"<II{len(entries)}H", page, 8 + 2 * len(entries), *entries)

    sections = [
        (b".text", text_rva, bytes(text), CODE | EXECUTE | READ),
        (b".rdata", rdata_rva, bytes(rdata), DATA | READ),
        (b".data", data_rva, data_section, DATA | READ | WRITE),
        (b".pdata", pdata_rva, pdata, DATA | READ),
        (b".reloc", reloc_rva, bytes(reloc) or bytes(4), DATA | READ),
    ]
    size_of_image = _align(sections[-1][1] + len(sections[-1][2]), SECTION_ALIGNMENT)
    headers_size = FILE_ALIGNMENT * 2
    directories = [(0, 0)] * 16
    directories[3] = (pdata_rva, len(pdata))
    if reloc:
        directories[5] = (reloc_rva, len(reloc))

    dos = bytearray(0x80)
    dos[:2] = b"MZ"
    struct.pack_into("<I", dos, 0x3C, len(dos))
    file_header = struct.pack("<HHIIIHH", 0x8664, len(sections), timestamp, 0, 0, 240, 0x22)
    optional = bytearray(240)
    struct.pack_into("<H", optional, 0, 0x20B)
    struct.pack_into("<I", optional, 16, rva[functions[0].name])
    struct.pack_into("<Q", optional, 24, IMAGE_BASE)
    struct.pack_into("<II", optional, 32, SECTION_ALIGNMENT, FILE_ALIGNMENT)
    struct.pack_into("<H", optional, 48, 6)
    struct.pack_into("<II", optional, 56, size_of_image, headers_size)
    struct.pack_into("<H", optional, 68, 3)
    struct.pack_into("<I", optional, 108, 16)
    for index, entry in enumerate(directories):
        struct.pack_into("<II", optional, 112 + 8 * index, *entry)

    table, body = bytearray(), bytearray()
    for name, address, content, flags in sections:
        raw_size = _align(len(content), FILE_ALIGNMENT)
        table += struct.pack("<8sIIIIIIHHI", name, len(content), address, raw_size,
                             headers_size + len(body), 0, 0, 0, 0, flags)
        body += content.ljust(raw_size, b"\0")

    header = (bytes(dos) + b"PE\0\0" + file_header + bytes(optional) + bytes(table)).ljust(headers_size, b"\0")
    mapped = bytearray(size_of_image)
    mapped[:len(header)] = header
    for _, address, content, _ in sections:
        mapped[address:address + len(content)] = content
    return Image(header + bytes(body), bytes(mapped), rva, size)


def build_library(objects: list[tuple[bytes, list[tuple[int, int]]]], *, bigobj: bool = False,
                  overflow: bool = False) -> bytes:
    """A COFF archive; each object is (code, [(offset, AMD64 relocation type)])."""
    archive = bytearray(b"!<arch>\n")

    def member(name: bytes, content: bytes) -> None:
        archive.extend(b"%-16s%-12d%-6d%-6d%-8d%-10d`\n" % (name, 0, 0, 0, 0, len(content)))
        archive.extend(content)
        archive.extend(b"\n" * (len(content) & 1))

    member(b"/", bytes(4))
    for index, (code, relocations) in enumerate(objects):
        if bigobj:
            header = struct.pack("<HHHHI16sIIIIIII", 0, 0xFFFF, 2, 0x8664, 0, BIGOBJ_CLASS_ID, 0, 0, 0, 0, 1, 0, 0)
        else:
            header = struct.pack("<HHIIIHH", 0x8664, 1, 0, 0, 0, 0, 0)
        raw = len(header) + 40
        count, flags = len(relocations), CODE | EXECUTE | READ
        records = [(offset, kind) for offset, kind in relocations]
        if overflow:
            records.insert(0, (len(relocations) + 1, 0))
            count, flags = 0xFFFF, flags | RELOC_OVERFLOW
        content = header + struct.pack("<8sIIIIIIHHI", b".text$mn", 0, 0, len(code), raw, raw + len(code), 0,
                                       count, 0, flags)
        content += code
        content += b"".join(struct.pack("<IIH", offset, 0, kind) for offset, kind in records)
        member(b"synthetic%d.obj/" % index, content)
    return bytes(archive)
