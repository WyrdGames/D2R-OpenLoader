"""Read-only PE64 parser: identity, sections, .pdata function bounds and base relocations."""

from __future__ import annotations

import bisect
import struct
from dataclasses import dataclass
from pathlib import Path

MACHINE_AMD64 = 0x8664
PE32_PLUS_MAGIC = 0x20B
SECTION_EXECUTE = 0x20000000
DIRECTORY_EXCEPTION = 3
DIRECTORY_BASERELOC = 5
RELOC_DIR64 = 10
UNWIND_CHAINED = 0x4
MAX_IMAGE_SIZE = 1 << 30
MAX_CHAIN_DEPTH = 32


class PeError(ValueError):
    """The input is not a PE64 image this scanner can read."""


@dataclass(frozen=True)
class Section:
    name: str
    rva: int
    virtual_size: int
    raw_offset: int
    raw_size: int
    characteristics: int

    @property
    def end(self) -> int:
        return self.rva + self.virtual_size

    @property
    def executable(self) -> bool:
        return bool(self.characteristics & SECTION_EXECUTE)


@dataclass(frozen=True, order=True)
class Function:
    begin: int
    end: int

    @property
    def size(self) -> int:
        return self.end - self.begin


class PeImage:
    """A PE64 image laid out by RVA; `mapped` means the input is a memory image, not a file."""

    def __init__(self, data: bytes, *, mapped: bool = False) -> None:
        header = _unpacker(data)
        if data[:2] != b"MZ":
            raise PeError("missing MZ signature")
        (pe_offset,) = header("<I", 0x3C)
        if data[pe_offset:pe_offset + 4] != b"PE\0\0":
            raise PeError("missing PE signature")
        machine, section_count, self.time_date_stamp, _, _, optional_size, _ = header("<HHIIIHH", pe_offset + 4)
        optional = pe_offset + 24
        (magic,) = header("<H", optional)
        if machine != MACHINE_AMD64 or magic != PE32_PLUS_MAGIC:
            raise PeError("not an x86-64 PE32+ image")
        (self.image_base,) = header("<Q", optional + 24)
        self.size_of_image, size_of_headers = header("<II", optional + 56)
        if not 0 < self.size_of_image <= MAX_IMAGE_SIZE:
            raise PeError(f"implausible SizeOfImage 0x{self.size_of_image:x}")
        (directory_count,) = header("<I", optional + 108)
        directory_count = min(directory_count, 16, max(0, (optional_size - 112) // 8))
        directories = [header("<II", optional + 112 + 8 * i) for i in range(directory_count)]

        sections = []
        for index in range(section_count):
            fields = header("<8sIIIIIIHHI", optional + optional_size + 40 * index)
            name = fields[0].rstrip(b"\0").decode("latin-1")
            virtual_size = fields[1] or fields[3]
            section = Section(name, fields[2], virtual_size, fields[4], fields[3], fields[9])
            if section.end > self.size_of_image:
                raise PeError(f"section {name!r} ends beyond SizeOfImage")
            sections.append(section)
        self.sections: tuple[Section, ...] = tuple(sections)

        self._memory = self._lay_out(data, size_of_headers, mapped)
        self._load_functions(*_directory(directories, DIRECTORY_EXCEPTION))
        self.relocations = self._load_relocations(*_directory(directories, DIRECTORY_BASERELOC))

    @classmethod
    def load(cls, path: str | Path, *, mapped: bool = False) -> "PeImage":
        return cls(Path(path).read_bytes(), mapped=mapped)

    @property
    def build_key(self) -> str:
        return f"{self.time_date_stamp:08x}_{self.size_of_image:08x}"

    def section(self, name: str) -> Section:
        for section in self.sections:
            if section.name == name:
                return section
        raise PeError(f"image has no {name} section")

    def read(self, rva: int, length: int) -> bytes:
        if rva < 0 or length < 0 or rva + length > self.size_of_image:
            raise PeError(f"read of {length} bytes at 0x{rva:x} leaves the image")
        return bytes(self._memory[rva:rva + length])

    def section_bytes(self, section: Section) -> bytes:
        return self.read(section.rva, section.virtual_size)

    def function_containing(self, rva: int) -> Function | None:
        """The primary function owning `rva`, following chained unwind fragments."""
        index = bisect.bisect_right(self._range_starts, rva) - 1
        if index < 0:
            return None
        end, primary = self._ranges[index]
        return primary if rva < end else None

    def _lay_out(self, data: bytes, size_of_headers: int, mapped: bool) -> bytearray:
        if mapped:
            if len(data) < self.size_of_image:
                raise PeError("mapped image is shorter than SizeOfImage")
            return bytearray(data[:self.size_of_image])
        memory = bytearray(self.size_of_image)
        headers = data[:min(size_of_headers, self.size_of_image)]
        memory[:len(headers)] = headers
        for section in self.sections:
            length = min(section.raw_size, section.virtual_size)
            if section.raw_offset + length > len(data):
                raise PeError(f"section {section.name!r} is truncated in the file")
            memory[section.rva:section.rva + length] = data[section.raw_offset:section.raw_offset + length]
        return memory

    def _runtime_function(self, rva: int) -> tuple[int, int, int]:
        begin, end, unwind = struct.unpack("<III", self.read(rva, 12))
        if not begin < end <= self.size_of_image:
            raise PeError(f"bad RUNTIME_FUNCTION at 0x{rva:x}")
        return begin, end, unwind

    def _primary(self, begin: int, end: int, unwind: int) -> Function:
        for _ in range(MAX_CHAIN_DEPTH):
            if unwind & 1:
                begin, end, unwind = self._runtime_function(unwind & ~1)
                continue
            version_flags, _, code_count = self.read(unwind, 3)
            if not (version_flags >> 3) & UNWIND_CHAINED:
                return Function(begin, end)
            begin, end, unwind = self._runtime_function(unwind + 4 + ((code_count + 1) & ~1) * 2)
        raise PeError(f"unwind chain at 0x{begin:x} does not terminate")

    def _load_functions(self, rva: int, size: int) -> None:
        ranges = []
        for offset in range(0, size - size % 12, 12):
            if self.read(rva + offset, 12) == bytes(12):
                continue
            begin, end, unwind = self._runtime_function(rva + offset)
            ranges.append((begin, end, self._primary(begin, end, unwind)))
        ranges.sort()
        self._range_starts = [begin for begin, _, _ in ranges]
        self._ranges = [(end, primary) for _, end, primary in ranges]
        self.functions: tuple[Function, ...] = tuple(sorted({primary for _, _, primary in ranges}))

    def _load_relocations(self, rva: int, size: int) -> tuple[int, ...]:
        found = []
        offset = 0
        while offset + 8 <= size:
            page, block_size = struct.unpack("<II", self.read(rva + offset, 8))
            if block_size == 0:
                break
            if block_size < 8 or offset + block_size > size:
                raise PeError("malformed base relocation block")
            entries = self.read(rva + offset + 8, (block_size - 8) // 2 * 2)
            for (entry,) in struct.iter_unpack("<H", entries):
                if entry >> 12 == RELOC_DIR64:
                    found.append(page + (entry & 0xFFF))
            offset += block_size
        return tuple(sorted(found))


def _unpacker(data: bytes):
    def unpack(layout: str, offset: int):
        if offset + struct.calcsize(layout) > len(data):
            raise PeError("truncated PE headers")
        return struct.unpack_from(layout, data, offset)

    return unpack


def _directory(directories: list, index: int) -> tuple[int, int]:
    return directories[index] if index < len(directories) else (0, 0)
