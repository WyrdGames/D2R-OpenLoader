"""x86-64 instruction length decoder that locates rel32 and RIP-relative disp32 fields."""

from __future__ import annotations

from dataclasses import dataclass, field

LEGACY_PREFIXES = frozenset((0x26, 0x2E, 0x36, 0x3E, 0x64, 0x65, 0x66, 0x67, 0xF0, 0xF2, 0xF3))
INVALID_ONE_BYTE = frozenset((0x06, 0x07, 0x0E, 0x16, 0x17, 0x1E, 0x1F, 0x27, 0x2F, 0x37, 0x3F,
                              0x60, 0x61, 0x82, 0x9A, 0xCE, 0xD4, 0xD5, 0xD6, 0xEA))
MAX_INSTRUCTION = 15


class DecodeError(ValueError):
    """The bytes are not an instruction this decoder knows."""


@dataclass(frozen=True)
class Instruction:
    length: int
    relative: int | None  # offset of a 4-byte position-dependent field
    lea_register: int | None = field(default=None, compare=False)  # destination of a RIP-relative LEA
    based: int | None = field(default=None, compare=False)  # offset of a disp32 added to `registers`
    registers: tuple[int, ...] = field(default=(), compare=False)


def _one_byte_shape() -> dict[int, tuple[bool, str]]:
    shape: dict[int, tuple[bool, str]] = {}
    for base in range(0x00, 0x40, 8):
        for low in range(4):
            shape[base + low] = (True, "")
        shape[base + 4] = (False, "b")
        shape[base + 5] = (False, "z")
    for opcodes, modrm, imm in (
        ((*range(0x50, 0x60), *range(0x6C, 0x70), *range(0x90, 0x9A), *range(0x9B, 0xA0),
          *range(0xA4, 0xA8), *range(0xAA, 0xB0), 0xC3, 0xC9, 0xCB, 0xCC, 0xCF, 0xD7,
          *range(0xEC, 0xF0), 0xF1, 0xF4, 0xF5, *range(0xF8, 0xFE)), False, ""),
        ((0x63, *range(0x84, 0x90), *range(0xD0, 0xD4), *range(0xD8, 0xE0), 0xF6, 0xF7, 0xFE, 0xFF), True, ""),
        ((0x6A, *range(0x70, 0x80), 0xA8, *range(0xB0, 0xB8), 0xCD, *range(0xE0, 0xE8), 0xEB), False, "b"),
        ((0x6B, 0x80, 0x83, 0xC0, 0xC1, 0xC6), True, "b"),
        ((0x68, 0xA9), False, "z"),
        ((0x69, 0x81, 0xC7), True, "z"),
        (range(0xA0, 0xA4), False, "moffs"),
        (range(0xB8, 0xC0), False, "v"),
        ((0xC2, 0xCA), False, "w"),
        ((0xC8,), False, "enter"),
        ((0xE8, 0xE9), False, "rel32"),
    ):
        for opcode in opcodes:
            shape[opcode] = (modrm, imm)
    return shape


ONE_BYTE = _one_byte_shape()
TWO_BYTE_NO_MODRM = frozenset((0x05, 0x06, 0x07, 0x08, 0x09, 0x0B, 0x0E, *range(0x30, 0x38), 0x77,
                               0xA0, 0xA1, 0xA2, 0xA8, 0xA9, 0xAA, *range(0xC8, 0xD0)))
TWO_BYTE_IMM8 = frozenset((0x0F, 0x70, 0x71, 0x72, 0x73, 0xA4, 0xAC, 0xBA, 0xC2, 0xC4, 0xC5, 0xC6))
TWO_BYTE_INVALID = frozenset((0x04, 0x0A, 0x0C, 0x24, 0x25, 0x26, 0x27, 0x36, 0x39, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F))


def decode(code: bytes, start: int = 0) -> Instruction:
    """Decodes the instruction at `code[start]`."""
    try:
        instruction = _decode(code, start)
    except IndexError:
        raise DecodeError(f"instruction at offset {start} is truncated") from None
    if instruction.length > MAX_INSTRUCTION or start + instruction.length > len(code):
        raise DecodeError(f"instruction at offset {start} is truncated or too long")
    return instruction


def _decode(code: bytes, start: int) -> Instruction:
    position = start
    operand16 = address32 = rex_w = False
    extension = 0  # REX-style R (4), X (2) and B (1) register extension bits
    while code[position] in LEGACY_PREFIXES:
        operand16 |= code[position] == 0x66
        address32 |= code[position] == 0x67
        position += 1
    if 0x40 <= code[position] <= 0x4F:
        rex_w = bool(code[position] & 8)
        extension = code[position] & 7
        position += 1

    opcode = code[position]
    position += 1
    opcode_map = 0
    if opcode in (0xC4, 0xC5, 0x62):
        extension = (~code[position] >> 5) & (4 if opcode == 0xC5 else 7)
        if opcode == 0xC5:
            opcode_map, position = 1, position + 1
        elif opcode == 0xC4:
            opcode_map, position = code[position] & 0x1F, position + 2
        else:
            opcode_map, position = code[position] & 0x07, position + 3
        opcode = code[position]
        position += 1
        modrm = not (opcode_map == 1 and opcode == 0x77)
        imm = "b" if opcode_map == 3 or (opcode_map == 1 and opcode in TWO_BYTE_IMM8) else ""
        if opcode_map not in (1, 2, 3, 5, 6):
            raise DecodeError(f"unknown vector opcode map {opcode_map} at offset {start}")
    elif opcode == 0x0F:
        opcode = code[position]
        position += 1
        if opcode in (0x38, 0x3A):
            modrm, imm = True, "b" if opcode == 0x3A else ""
            position += 1
        elif opcode in TWO_BYTE_INVALID:
            raise DecodeError(f"unknown opcode 0f {opcode:02x} at offset {start}")
        elif 0x80 <= opcode <= 0x8F:
            modrm, imm = False, "rel32"
        else:
            modrm = opcode not in TWO_BYTE_NO_MODRM
            imm = "b" if opcode in TWO_BYTE_IMM8 else ""
        opcode_map = 1
    else:
        if opcode in INVALID_ONE_BYTE or opcode not in ONE_BYTE:
            raise DecodeError(f"unknown opcode {opcode:02x} at offset {start}")
        modrm, imm = ONE_BYTE[opcode]

    relative = lea_register = based = None
    registers: tuple[int, ...] = ()
    if modrm:
        byte = code[position]
        position += 1
        mod, reg, rm = byte >> 6, (byte >> 3) & 7, byte & 7
        if opcode_map == 0 and opcode in (0xF6, 0xF7) and reg < 2:
            imm = "b" if opcode == 0xF6 else "z"
        if opcode_map == 1 and 0x20 <= opcode <= 0x23:
            mod = 3
        if opcode_map == 0 and opcode == 0xC7 and byte == 0xF8 and not operand16:
            imm = "rel32"  # XBEGIN
        if mod != 3:
            if rm == 4:
                sib = code[position]
                position += 1
                index = (sib >> 3 & 7) | (extension & 2) << 2
                registers = ((sib & 7) | (extension & 1) << 3, *(() if index == 4 else (index,)))
                if mod == 0 and sib & 7 == 5:
                    position += 4
            elif mod == 0 and rm == 5:
                relative = position - start
                position += 4
                if opcode_map == 0 and opcode == 0x8D:
                    lea_register = reg | (extension & 4) << 1
            else:
                registers = (rm | (extension & 1) << 3,)
            if mod == 2:
                based = position - start
            position += {1: 1, 2: 4}.get(mod, 0)

    operand_size = 2 if operand16 and not rex_w else 4
    if imm == "rel32":
        relative = position - start
        position += 4
    elif imm:
        position += {"b": 1, "w": 2, "enter": 3, "z": operand_size,
                     "v": 8 if rex_w else operand_size, "moffs": 4 if address32 else 8}[imm]
    return Instruction(position - start, relative, lea_register, based, registers)
