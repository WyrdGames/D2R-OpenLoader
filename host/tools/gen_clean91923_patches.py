#!/usr/bin/env python3
# Generates clean91923 .olpatch v1 binary patch tables from patch-catalog.json and clean/patched PEs.

import argparse
import hashlib
import json
import os
import re
import struct
import sys
import tomllib
from bisect import bisect_right
from pathlib import Path

EXPECTED_IMAGE_BASE = 0x140000000
EXPECTED_TIME_DATE_STAMP = 0x69A774A9
EXPECTED_SIZE_OF_IMAGE = 0x03E27000
EXPECTED_EXTENDED_SIZE_OF_IMAGE = 0x03E2F000
EXPECTED_MANIFEST_IMAGE_KEY = "d2r-91923-clean"
EXPECTED_MANIFEST_IMAGE_SHA256 = "2655f60692ece1e7ba01a53b1242c94ff324d18176893ac905a9d9501fbd68a4"
OVERLAY_SECTION_RVA = 0x03E27000
OVERLAY_SECTION_SIZE = 0x00008000
IAT_BASE_RVA = 0x03E29000
AUX_DATA_BASE_RVA = 0x03E2C000
CAVE_BASE_RVA = 0x03E2D000
NO_THUNK_SLOT = 0xFFFF
NGX_EXPORT_NAME = "D2RCore_InitializeNgxD3D12"
NGX_COMPAT_ORDINAL = 2041

EXCLUDED_ORDINALS = frozenset({114, 118, 119, 120, 125, 195, 1001})
EXCLUDED_CAVE_ENTRIES = frozenset({0x03E2D000, 0x03E2D140, 0x03E2D150, 0x03E2D190})
OEP_WIPER_CALLER_RVA = 0x00078D31
ALLOWED_WIPED_CODECAVE_RANGE = (0x00A168F0, 0x00A16A2A)

# Half-open offsets inside the cave section (0x03e2d000) wiped with 0xCC (OEP header wiper + 3 excluded caves).
EXCLUDED_CAVE_WIPED_RANGES = (
    (0x000, 0x110),
    (0x140, 0x150),
    (0x150, 0x190),
    (0x190, 0x230),
)

PRESERVED_CAVE_STRINGS = (
    (0x1070, b"Channel            : %s\x00"),
    (0x1088, b"Release\x00"),
)

KERNEL32_OVERRIDE_SPECS = (
    ("GetModuleFileNameW", 2109),
    ("GetCommandLineA", 2073),
    ("GetModuleFileNameA", 2108),
    ("GetCommandLineW", 2074),
)

RELOC_RIP32_TO_COMPAT_IAT = 0
RELOC_RIP32_TO_THUNK_SLOT = 1
RELOC_RIP32_TO_CAVE = 2
RELOC_IMAGEREL32_TO_CAVE = 3

OLPATCH_MAGIC = b"OLPT"
OLPATCH_VERSION = 1
OLPATCH_HEADER_SIZE = 120
OLPATCH_MAX_FILE_SIZE = 16 * 1024 * 1024
OLPATCH_MAX_K32_OVERRIDES = 64
OLPATCH_IAT_REGION_START = 0x1000
OLPATCH_IAT_CODE_REGION_END = 0x3000

_HEADER_PREFIX_FMT = "<4s21I"
_HEADER_PREFIX_SIZE = struct.calcsize(_HEADER_PREFIX_FMT)
_THUNK_SLOT_FMT = "<HHHH"
_CAVE_RELOC_FMT = "<HHI"
_BYTE_PATCH_FMT = "<IIHHHBB"
_TEXT_RELOC_FMT = "<HBBII"
_PTR_SLOT_FMT = "<IIHBB"
_K32_HEADER_FMT = "<IHH"

_MODEL_PUBLIC_KEYS = (
    "expectedTimeDateStamp",
    "expectedSizeOfImage",
    "expectedExtendedSizeOfImage",
    "overlaySectionRva",
    "overlaySectionSize",
    "iatBaseRva",
    "auxDataBaseRva",
    "caveBaseRva",
    "excludedSiteCount",
    "thunkSlots",
    "caveBytes",
    "caveRelocs",
    "cleanBytes",
    "patchBytes",
    "bytePatches",
    "textRelocs",
    "ptrSlotPatches",
    "kernel32Overrides",
)


class PEImage:
    def __init__(self, path: str) -> None:
        self.path = path
        with open(path, "rb") as f:
            self.data = f.read()
        if self.data[:2] != b"MZ":
            raise ValueError(f"{path}: missing MZ signature")
        e_lfanew = struct.unpack_from("<I", self.data, 0x3C)[0]
        sig, _machine, num_sec, self.time_date_stamp, _, _, opt_sz, _ = struct.unpack_from(
            "<IHHIIIHH", self.data, e_lfanew
        )
        if sig != 0x00004550:
            raise ValueError(f"{path}: missing PE signature")
        opt_off = e_lfanew + 24
        magic = struct.unpack_from("<H", self.data, opt_off)[0]
        if magic != 0x20B:
            raise ValueError(f"{path}: expected PE32+ (0x20b), got 0x{magic:x}")
        self.entry_rva = struct.unpack_from("<I", self.data, opt_off + 16)[0]
        self.image_base = struct.unpack_from("<Q", self.data, opt_off + 24)[0]
        self.size_of_image = struct.unpack_from("<I", self.data, opt_off + 56)[0]
        self.size_of_headers = struct.unpack_from("<I", self.data, opt_off + 60)[0]
        self.imp_rva, self.imp_sz = struct.unpack_from("<II", self.data, opt_off + 112 + 8)
        self.exc_rva, self.exc_sz = struct.unpack_from("<II", self.data, opt_off + 112 + 24)
        self.secs = {}
        self.sec_list = []
        sec_off = opt_off + opt_sz
        for i in range(num_sec):
            name_raw, vsz, vrva, rsz, rptr, _, _, _, _, chars = struct.unpack_from(
                "<8sIIIIIIHHI", self.data, sec_off + i * 40
            )
            name = name_raw.rstrip(b"\x00").decode("latin1")
            sec = {"name": name, "vrva": vrva, "vsz": vsz, "rptr": rptr, "rsz": rsz, "chars": chars}
            self.secs[name] = sec
            self.sec_list.append(sec)

    def section_at_rva(self, rva: int) -> dict:
        for s in self.sec_list:
            if s["vrva"] == rva:
                return s
        raise ValueError(f"{self.path}: no section starting at RVA 0x{rva:x}")

    def rva_to_off(self, rva: int) -> int:
        for s in self.sec_list:
            span = max(s["vsz"], s["rsz"])
            if s["vrva"] <= rva < s["vrva"] + span:
                delta = rva - s["vrva"]
                if delta < s["rsz"]:
                    return s["rptr"] + delta
                raise ValueError(f"{self.path}: RVA 0x{rva:x} is in zero-filled BSS tail of {s['name']}")
        raise ValueError(f"{self.path}: RVA 0x{rva:x} outside all sections")

    def read_rva(self, rva: int, length: int) -> bytes:
        off = self.rva_to_off(rva)
        if off + length > len(self.data):
            raise ValueError(f"{self.path}: read out of file bounds at RVA 0x{rva:x} len {length}")
        return self.data[off : off + length]

    def read_cstr(self, rva: int) -> str:
        off = self.rva_to_off(rva)
        end = self.data.index(b"\x00", off)
        return self.data[off:end].decode("latin1")

    def section_of_rva(self, rva: int):
        for s in self.sec_list:
            if s["vrva"] <= rva < s["vrva"] + max(s["vsz"], s["rsz"]):
                return s["name"]
        return None

    def map_virtual_image(self) -> bytearray:
        img = bytearray(self.size_of_image)
        hdr_len = min(self.size_of_headers, len(self.data), self.size_of_image)
        img[:hdr_len] = self.data[:hdr_len]
        for s in self.sec_list:
            copy_len = min(s["rsz"], s["vsz"] if s["vsz"] else s["rsz"], self.size_of_image - s["vrva"])
            if copy_len > 0:
                img[s["vrva"] : s["vrva"] + copy_len] = self.data[s["rptr"] : s["rptr"] + copy_len]
        return img

    def parse_pdata(self):
        off = self.rva_to_off(self.exc_rva)
        ranges = []
        for i in range(self.exc_sz // 12):
            begin_rva, end_rva, _unwind = struct.unpack_from("<III", self.data, off + i * 12)
            if begin_rva or end_rva:
                ranges.append((begin_rva, end_rva))
        ranges.sort()
        return [r[0] for r in ranges], ranges

    def parse_imports(self):
        imports = {}
        rva = self.imp_rva
        while True:
            ilt_rva, _ts, _fwd, name_rva, iat_rva = struct.unpack_from("<IIIII", self.data, self.rva_to_off(rva))
            if ilt_rva == 0 and name_rva == 0 and iat_rva == 0:
                break
            dll = self.read_cstr(name_rva)
            tbl_rva = ilt_rva if ilt_rva else iat_rva
            idx = 0
            while True:
                val = struct.unpack_from("<Q", self.data, self.rva_to_off(tbl_rva + idx * 8))[0]
                if val == 0:
                    break
                slot_rva = iat_rva + idx * 8
                if val & (1 << 63):
                    imports.setdefault(dll, []).append((slot_rva, "ord", val & 0xFFFF))
                else:
                    name = self.read_cstr((val & 0x7FFFFFFF) + 2)
                    imports.setdefault(dll, []).append((slot_rva, "name", name))
                idx += 1
            rva += 20
        return imports


def parse_compat_exports(compat_table_path: str):
    with open(compat_table_path, "r", encoding="utf-8") as f:
        text = f.read()
    by_ord = {}
    by_name = {}
    for m in re.finditer(r'\{(\d+),\s*\d+,\s*(?:true|false),\s*"([^"]+)"\}', text):
        ord_val, name = int(m.group(1)), m.group(2)
        by_ord[ord_val] = name
        by_name[name] = ord_val
    for m in re.finditer(r'\{(\d+),\s*"([^"]+)"\}', text):
        ord_val, name = int(m.group(1)), m.group(2)
        by_ord[ord_val] = name
        by_name[name] = ord_val
    return by_ord, by_name


def parse_hex_or_null(val) -> int:
    if val is None or val == 0:
        return 0
    s = str(val).strip()
    if s.startswith("0x0 ") or s in ("0x0", "0x00000000", "0", "None"):
        return 0
    return int(s.split()[0], 16)


def _entry_thunk_rva(entry: dict, iat_vrva: int, iat_vsz: int) -> int:
    if "thunk_rva" in entry:
        return int(entry["thunk_rva"], 16)
    fallback = None
    for k, v in entry.items():
        if k.endswith("_rva") and k not in ("slot_rva", "orig_rva") and isinstance(v, str):
            try:
                val = int(v, 16)
            except ValueError:
                continue
            if iat_vrva <= val < iat_vrva + iat_vsz:
                return val
            if fallback is None:
                fallback = val
    if fallback is not None:
        return fallback
    raise ValueError(f"missing thunk RVA in catalog entry: {sorted(entry.keys())}")


def _run_targets_oep_cave(run: dict) -> bool:
    if run.get("cave_rva") == "0x03e2d000":
        return True
    return any(k.endswith("_cave_rva") and v == "0x03e2d000" for k, v in run.items())


def find_pdata_fn(pbegins, pranges, rva: int):
    idx = bisect_right(pbegins, rva) - 1
    if idx >= 0 and pranges[idx][0] <= rva < pranges[idx][1]:
        return pranges[idx]
    return None


def decode_overlapping_insns(md, pe: PEImage, pbegins, pranges, rva: int, length: int):
    from capstone.x86 import X86_OP_IMM, X86_OP_MEM, X86_REG_RIP

    run_end = rva + length
    text_sec = pe.secs[".text"]
    text_base = text_sec["vrva"]
    text_end = text_base + text_sec["vsz"]

    fn = find_pdata_fn(pbegins, pranges, rva)
    if fn is not None:
        fn_b, fn_e = fn
        dec_end = min(text_end, max(fn_e, run_end + 16))
        buf = pe.read_rva(fn_b, dec_end - fn_b)
        insns = []
        pos = 0
        while fn_b + pos < run_end:
            decoded_any = False
            for ins in md.disasm(buf[pos:], fn_b + pos):
                decoded_any = True
                if ins.address + ins.size > rva and ins.address < run_end:
                    insns.append(ins)
                pos = (ins.address + ins.size) - fn_b
                if ins.address + ins.size >= run_end:
                    break
            if not decoded_any:
                pos += 1
        if insns and any(ins.address <= rva < ins.address + ins.size for ins in insns):
            return insns

    best = None
    for back in range(0, 32):
        start = rva - back
        if start < text_base:
            break
        buf = pe.read_rva(start, min(text_end - start, back + length + 32))
        insns = []
        for ins in md.disasm(buf, start):
            if ins.address + ins.size > rva and ins.address < run_end:
                insns.append(ins)
            if ins.address + ins.size >= run_end:
                break
        if insns and insns[0].address <= rva and insns[-1].address + insns[-1].size >= run_end:
            if back == 0:
                best = insns
            elif insns[0].address < rva:
                for op in insns[0].operands:
                    if (op.type == X86_OP_MEM and op.mem.base == X86_REG_RIP) or op.type == X86_OP_IMM:
                        return insns
    return best or []


def build_table_model(catalog: dict, clean_pe: PEImage, patch_pe: PEImage, compat_table_path: str):
    from capstone import CS_ARCH_X86, CS_MODE_64, Cs
    from capstone.x86 import X86_OP_IMM, X86_OP_MEM, X86_REG_RIP

    if clean_pe.time_date_stamp != EXPECTED_TIME_DATE_STAMP:
        raise ValueError(
            f"clean PE TimeDateStamp 0x{clean_pe.time_date_stamp:08x} != 0x{EXPECTED_TIME_DATE_STAMP:08x}"
        )
    if clean_pe.size_of_image != EXPECTED_SIZE_OF_IMAGE:
        raise ValueError(
            f"clean PE SizeOfImage 0x{clean_pe.size_of_image:08x} != 0x{EXPECTED_SIZE_OF_IMAGE:08x}"
        )
    if clean_pe.image_base != EXPECTED_IMAGE_BASE or patch_pe.image_base != EXPECTED_IMAGE_BASE:
        raise ValueError("PE ImageBase mismatch; expected 0x140000000")

    compat_by_ord = None
    compat_by_name = None
    if compat_table_path and os.path.isfile(compat_table_path):
        compat_by_ord, compat_by_name = parse_compat_exports(compat_table_path)
        if compat_by_name.get(NGX_EXPORT_NAME) != NGX_COMPAT_ORDINAL:
            raise ValueError(
                f"compat table mismatch for {NGX_EXPORT_NAME}: got {compat_by_name.get(NGX_EXPORT_NAME)}"
            )

    catalog_ord_map = {}
    for entry in catalog["d2rcore_compat_summary"]["ordinals"]:
        catalog_ord_map[entry["ordinal"]] = entry

    iat_sec = patch_pe.section_at_rva(IAT_BASE_RVA)
    cave_sec = patch_pe.section_at_rva(CAVE_BASE_RVA)
    aux_sec = patch_pe.section_at_rva(AUX_DATA_BASE_RVA)
    iat_vrva, iat_vsz = iat_sec["vrva"], iat_sec["vsz"]
    cave_vrva, cave_vsz = cave_sec["vrva"], cave_sec["vsz"]
    aux_vrva, aux_vsz = aux_sec["vrva"], aux_sec["vsz"]

    if iat_vrva != IAT_BASE_RVA:
        raise ValueError(f"unexpected IAT section RVA 0x{iat_vrva:x}, expected 0x{IAT_BASE_RVA:x}")
    if aux_vrva != AUX_DATA_BASE_RVA:
        raise ValueError(f"unexpected aux_data section RVA 0x{aux_vrva:x}, expected 0x{AUX_DATA_BASE_RVA:x}")
    if cave_vrva != CAVE_BASE_RVA:
        raise ValueError(f"unexpected cave section RVA 0x{cave_vrva:x}, expected 0x{CAVE_BASE_RVA:x}")
    if cave_vsz != 0x10A7:
        raise ValueError(f"unexpected cave virtual size 0x{cave_vsz:x}, expected 0x10a7")
    if OVERLAY_SECTION_RVA != EXPECTED_SIZE_OF_IMAGE or (
        OVERLAY_SECTION_RVA + OVERLAY_SECTION_SIZE != EXPECTED_EXTENDED_SIZE_OF_IMAGE
    ):
        raise ValueError("overlay section range does not match extended SizeOfImage")

    patch_imports = patch_pe.parse_imports()
    iat_slot_to_ord = {}
    ord_to_iat_slot = {}
    for slot_rva, kind, val in patch_imports.get("D2RCore.dll", ()):
        if iat_vrva <= slot_rva < iat_vrva + iat_vsz:
            if kind == "ord":
                ord_val = val
            elif kind == "name" and val == NGX_EXPORT_NAME:
                ord_val = NGX_COMPAT_ORDINAL
            else:
                raise ValueError(f"unexpected named IAT section import at 0x{slot_rva:x}: {val}")
            if ord_val in ord_to_iat_slot:
                raise ValueError(f"duplicate IAT section ordinal {ord_val}")
            iat_slot_to_ord[slot_rva] = ord_val
            ord_to_iat_slot[ord_val] = slot_rva

    if len(iat_slot_to_ord) != 472:
        raise ValueError(f"expected 472 IAT section slots, found {len(iat_slot_to_ord)}")

    iat_bytes = patch_pe.read_rva(iat_vrva, iat_vsz)
    thunk_to_ord = {}
    ord_to_thunks = {}
    for off in range(0, iat_vsz - 5):
        if iat_bytes[off] == 0xFF and iat_bytes[off + 1] == 0x25:
            disp = struct.unpack_from("<i", iat_bytes, off + 2)[0]
            target = iat_vrva + off + 6 + disp
            if target in iat_slot_to_ord:
                ord_val = iat_slot_to_ord[target]
                thunk_rva = iat_vrva + off
                thunk_to_ord[thunk_rva] = ord_val
                ord_to_thunks.setdefault(ord_val, []).append(thunk_rva)

    if (iat_vrva + iat_vsz - 6) not in thunk_to_ord:
        raise ValueError(f"final thunk at 0x{iat_vrva + iat_vsz - 6:x} missing")

    pbegins, pranges = clean_pe.parse_pdata()
    md = Cs(CS_ARCH_X86, CS_MODE_64)
    md.detail = True

    active_text_runs = []
    excluded_text_ranges = []
    skipped_text_ranges = []
    skipped_breakdown = {"excluded": 0, "wiped": 0, "wiped_allowed": 0, "aux_data": 0, "oep_wiper": 0}

    for run in catalog["text_runs"]:
        rva = run["rva_int"]
        length = run["len"]
        subcat = run["subcategory"]
        if run["excluded"]:
            excluded_text_ranges.append((rva, rva + length))
            skipped_breakdown["excluded"] += 1
            continue
        if subcat == "wiped_replaced_game_fn":
            lo_allow, hi_allow = ALLOWED_WIPED_CODECAVE_RANGE
            if lo_allow <= rva < hi_allow:
                assert not run["excluded"], f"allowlisted wiped run 0x{rva:x} is marked excluded"
                if rva + length > hi_allow:
                    raise ValueError(f"allowlisted wiped run 0x{rva:x}+{length} exceeds 0x{hi_allow:x}")
                active_text_runs.append(run)
                skipped_breakdown["wiped_allowed"] += 1
                continue
            skipped_text_ranges.append((rva, rva + length))
            skipped_breakdown["wiped"] += 1
            continue
        if subcat.startswith("2d_") and subcat.endswith("_data_ref"):
            skipped_text_ranges.append((rva, rva + length))
            skipped_breakdown["aux_data"] += 1
            continue
        if rva == OEP_WIPER_CALLER_RVA or _run_targets_oep_cave(run):
            excluded_text_ranges.append((rva, rva + length))
            skipped_breakdown["oep_wiper"] += 1
            continue
        active_text_runs.append(run)

    if skipped_breakdown["excluded"] != 30:
        raise ValueError(f"expected 30 excluded text runs, found {skipped_breakdown['excluded']}")
    if skipped_breakdown["wiped"] != 42:
        raise ValueError(f"expected 42 skipped wiped text runs, found {skipped_breakdown['wiped']}")
    if skipped_breakdown["wiped_allowed"] != 4:
        raise ValueError(f"expected 4 allowlisted wiped text runs, found {skipped_breakdown['wiped_allowed']}")
    if skipped_breakdown["aux_data"] != 16:
        raise ValueError(f"expected 16 aux_data text runs, found {skipped_breakdown['aux_data']}")
    if skipped_breakdown["oep_wiper"] != 1:
        raise ValueError(f"expected 1 OEP wiper text run, found {skipped_breakdown['oep_wiper']}")

    raw_text_spans = []
    cave_active_entries = set()
    used_ordinals = set()
    referenced_thunks = {}

    for run in active_text_runs:
        rva = run["rva_int"]
        length = run["len"]
        subcat = run["subcategory"]
        if subcat == "wiped_replaced_game_fn":
            lo_allow, hi_allow = ALLOWED_WIPED_CODECAVE_RANGE
            assert not run["excluded"], f"wiped run 0x{rva:x} must not be excluded"
            if not (lo_allow <= rva and rva + length <= hi_allow):
                raise ValueError(f"wiped run 0x{rva:x}+{length} outside allowlist [0x{lo_allow:x}, 0x{hi_allow:x})")
            patch_bytes = patch_pe.read_rva(rva, length)
            if not all(b == 0xCC for b in patch_bytes):
                raise ValueError(f"allowlisted wiped run 0x{rva:x}+{length} contains non-0xCC patch byte")
            raw_text_spans.append((rva, rva + length, []))
            continue
        if subcat.startswith("2c_") and subcat.endswith("_jmptbl_cave"):
            lo = rva & ~3
            hi = (rva + length + 3) & ~3
            rels = []
            for slot in range(lo, hi, 4):
                c_val = struct.unpack_from("<I", clean_pe.read_rva(slot, 4), 0)[0]
                p_val = struct.unpack_from("<I", patch_pe.read_rva(slot, 4), 0)[0]
                if c_val != p_val:
                    if not (cave_vrva <= p_val < cave_vrva + cave_vsz):
                        raise ValueError(f"jmptbl 0x{slot:x} target 0x{p_val:x} outside cave section")
                    if p_val in EXCLUDED_CAVE_ENTRIES:
                        raise ValueError(f"jmptbl 0x{slot:x} targets excluded cave 0x{p_val:x}")
                    cave_active_entries.add(p_val)
                    rels.append((slot, RELOC_IMAGEREL32_TO_CAVE, 0, p_val - cave_vrva))
            if not rels:
                raise ValueError(f"jmptbl run 0x{rva:x} produced no relocations")
            raw_text_spans.append((lo, hi, rels))
            continue

        insns = decode_overlapping_insns(md, patch_pe, pbegins, pranges, rva, length)
        if not insns:
            raise ValueError(f"failed to decode active .text run 0x{rva:x}+{length} ({subcat})")

        lo, hi = rva, rva + length
        rels = []
        for ins in insns:
            has_rip_mem = any(op.type == X86_OP_MEM and op.mem.base == X86_REG_RIP for op in ins.operands)
            is_rel_branch = (
                (ins.mnemonic.startswith("j") or ins.mnemonic == "call")
                and len(ins.operands) == 1
                and ins.operands[0].type == X86_OP_IMM
            )
            if has_rip_mem:
                if ins.disp_size != 4:
                    raise ValueError(f"unexpected RIP disp_size={ins.disp_size} at 0x{ins.address:x}")
                disp_rva = ins.address + ins.disp_offset
                disp_val = struct.unpack_from("<i", ins.bytes, ins.disp_offset)[0]
                next_rva = ins.address + ins.size
                target = next_rva + disp_val
                if iat_vrva <= target < iat_vrva + iat_vsz:
                    if target in iat_slot_to_ord:
                        ord_val = iat_slot_to_ord[target]
                        if ord_val in EXCLUDED_ORDINALS:
                            raise ValueError(f"active .text 0x{ins.address:x} hits excluded ordinal #{ord_val}")
                        used_ordinals.add(ord_val)
                        rels.append((disp_rva, RELOC_RIP32_TO_COMPAT_IAT, next_rva, ord_val))
                    elif target in thunk_to_ord:
                        ord_val = thunk_to_ord[target]
                        if ord_val in EXCLUDED_ORDINALS:
                            raise ValueError(f"active .text 0x{ins.address:x} hits excluded ordinal #{ord_val}")
                        used_ordinals.add(ord_val)
                        referenced_thunks.setdefault(ord_val, set()).add(target)
                        rels.append((disp_rva, RELOC_RIP32_TO_THUNK_SLOT, next_rva, ord_val))
                    else:
                        raise ValueError(f"unresolved IAT section target 0x{target:x} at 0x{ins.address:x}")
                    lo = min(lo, disp_rva)
                    hi = max(hi, disp_rva + 4)
                elif cave_vrva <= target < cave_vrva + cave_vsz:
                    if target in EXCLUDED_CAVE_ENTRIES:
                        raise ValueError(f"active .text 0x{ins.address:x} hits excluded cave 0x{target:x}")
                    cave_active_entries.add(target)
                    rels.append((disp_rva, RELOC_RIP32_TO_CAVE, next_rva, target - cave_vrva))
                    lo = min(lo, disp_rva)
                    hi = max(hi, disp_rva + 4)
                elif aux_vrva <= target < aux_vrva + aux_vsz:
                    raise ValueError(f"unexpected aux_data ref 0x{target:x} in active run 0x{rva:x}")
                elif target >= clean_pe.size_of_image:
                    raise ValueError(f"out-of-image RIP target 0x{target:x} at 0x{ins.address:x}")
            elif is_rel_branch:
                target = ins.operands[0].imm
                next_rva = ins.address + ins.size
                if ins.imm_size == 4:
                    disp_rva = ins.address + ins.imm_offset
                    if iat_vrva <= target < iat_vrva + iat_vsz:
                        if target not in thunk_to_ord:
                            raise ValueError(f"branch at 0x{ins.address:x} targets non-thunk IAT RVA 0x{target:x}")
                        ord_val = thunk_to_ord[target]
                        if ord_val in EXCLUDED_ORDINALS:
                            raise ValueError(f"active .text 0x{ins.address:x} hits excluded ordinal #{ord_val}")
                        used_ordinals.add(ord_val)
                        referenced_thunks.setdefault(ord_val, set()).add(target)
                        rels.append((disp_rva, RELOC_RIP32_TO_THUNK_SLOT, next_rva, ord_val))
                        lo = min(lo, disp_rva)
                        hi = max(hi, disp_rva + 4)
                    elif cave_vrva <= target < cave_vrva + cave_vsz:
                        if target in EXCLUDED_CAVE_ENTRIES:
                            raise ValueError(f"active .text 0x{ins.address:x} hits excluded cave 0x{target:x}")
                        cave_active_entries.add(target)
                        rels.append((disp_rva, RELOC_RIP32_TO_CAVE, next_rva, target - cave_vrva))
                        lo = min(lo, disp_rva)
                        hi = max(hi, disp_rva + 4)
                    elif target >= clean_pe.size_of_image:
                        raise ValueError(f"out-of-image branch target 0x{target:x} at 0x{ins.address:x}")
                elif target >= clean_pe.size_of_image:
                    raise ValueError(f"short branch out of image at 0x{ins.address:x} -> 0x{target:x}")

        if run["category"] in ("cat1_direct_d2rcore_iat", "cat2_extra_section") and not rels:
            raise ValueError(f"{subcat} run 0x{rva:x}+{length} produced no relocations")
        raw_text_spans.append((lo, hi, rels))

    raw_text_spans.sort(key=lambda item: item[0])
    merged_text_spans = []
    for lo, hi, rels in raw_text_spans:
        if merged_text_spans and lo <= merged_text_spans[-1][1]:
            prev_lo, prev_hi, prev_rels = merged_text_spans[-1]
            combined_rels = sorted(set(prev_rels) | set(rels))
            merged_text_spans[-1] = (prev_lo, max(prev_hi, hi), combined_rels)
        else:
            merged_text_spans.append((lo, hi, sorted(set(rels))))

    excluded_rdata_ranges = [
        (int(s["rva"], 16), int(s["rva"], 16) + s["len"])
        for s in catalog["rdata_summary"].get("static_non_path_non_vtable_samples", ())
        if s.get("kind") == "excluded_endpoint_or_telemetry_string"
    ]
    if len(excluded_rdata_ranges) != 24:
        raise ValueError(f"expected 24 excluded .rdata endpoint/telemetry strings, found {len(excluded_rdata_ranges)}")

    # Build .rdata (sectionKind=0) and .data (sectionKind=1) PtrSlotPatches.
    ptr_slot_patches_raw = []
    excluded_data_slots = set()
    rdata_vts = catalog["rdata_summary"]["vtable_redirects"]
    if len(rdata_vts) != 105:
        raise ValueError(f"expected 105 .rdata vtable redirects, found {len(rdata_vts)}")
    for vt in rdata_vts:
        if vt.get("excluded") or vt["d2rcore_import"].get("excluded"):
            raise ValueError(f"unexpected excluded .rdata vtable entry: {vt}")
        slot_rva = int(vt["slot_rva"], 16)
        orig_rva = int(vt["orig_rva"], 16)
        thunk_rva = _entry_thunk_rva(vt, iat_vrva, iat_vsz)
        ord_val = vt["d2rcore_import"]["ordinal"]
        if ord_val in EXCLUDED_ORDINALS:
            raise ValueError(f".rdata slot 0x{slot_rva:x} uses excluded ordinal #{ord_val}")
        if thunk_to_ord.get(thunk_rva) != ord_val:
            raise ValueError(f".rdata slot 0x{slot_rva:x} thunk_rva 0x{thunk_rva:x} ordinal mismatch")
        c_qword = struct.unpack_from("<Q", clean_pe.read_rva(slot_rva, 8), 0)[0]
        p_qword = struct.unpack_from("<Q", patch_pe.read_rva(slot_rva, 8), 0)[0]
        if c_qword != EXPECTED_IMAGE_BASE + orig_rva:
            raise ValueError(f".rdata slot 0x{slot_rva:x} clean value 0x{c_qword:x} != 0x{EXPECTED_IMAGE_BASE + orig_rva:x}")
        if p_qword != EXPECTED_IMAGE_BASE + thunk_rva:
            raise ValueError(f".rdata slot 0x{slot_rva:x} patch value 0x{p_qword:x} != 0x{EXPECTED_IMAGE_BASE + thunk_rva:x}")
        used_ordinals.add(ord_val)
        referenced_thunks.setdefault(ord_val, set()).add(thunk_rva)
        ptr_slot_patches_raw.append((slot_rva, orig_rva, ord_val, 0))

    data_ptr_map = {}
    data_byte_patches_raw = []
    for entry in catalog["data_summary"]["static_patches"]:
        kind = entry["kind"]
        if kind.startswith("static_excluded_fnptr_to_") or entry.get("excluded"):
            excluded_data_slots.add(int(entry["slot_rva"], 16))
            continue
        if kind.startswith("static_fnptr_table_to_"):
            slot_rva = int(entry["slot_rva"], 16)
            orig_rva = parse_hex_or_null(entry["orig_rva"])
            thunk_rva = _entry_thunk_rva(entry, iat_vrva, iat_vsz)
            ord_val = entry["d2rcore_import"]["ordinal"]
            if ord_val in EXCLUDED_ORDINALS:
                raise ValueError(f".data slot 0x{slot_rva:x} uses excluded ordinal #{ord_val}")
            if thunk_to_ord.get(thunk_rva) != ord_val:
                raise ValueError(f".data slot 0x{slot_rva:x} thunk_rva 0x{thunk_rva:x} ordinal mismatch")
            c_qword = struct.unpack_from("<Q", clean_pe.read_rva(slot_rva, 8), 0)[0]
            p_qword = struct.unpack_from("<Q", patch_pe.read_rva(slot_rva, 8), 0)[0]
            exp_clean = 0 if orig_rva == 0 else EXPECTED_IMAGE_BASE + orig_rva
            if c_qword != exp_clean:
                raise ValueError(f".data slot 0x{slot_rva:x} clean value 0x{c_qword:x} != 0x{exp_clean:x}")
            if p_qword != EXPECTED_IMAGE_BASE + thunk_rva:
                raise ValueError(f".data slot 0x{slot_rva:x} patch value 0x{p_qword:x} != 0x{EXPECTED_IMAGE_BASE + thunk_rva:x}")
            rec = (orig_rva, ord_val)
            if slot_rva in data_ptr_map:
                if data_ptr_map[slot_rva] != rec:
                    raise ValueError(f"conflicting duplicate .data slot 0x{slot_rva:x}")
            else:
                data_ptr_map[slot_rva] = rec
            used_ordinals.add(ord_val)
            referenced_thunks.setdefault(ord_val, set()).add(thunk_rva)
        elif kind == "packet_table_size_bump":
            rva = int(entry["rva"], 16)
            cb = clean_pe.read_rva(rva, 1)
            pb = patch_pe.read_rva(rva, 1)
            if cb[0] != entry["orig_byte"] or pb[0] != entry["patch_byte"]:
                raise ValueError(f".data byte patch mismatch at 0x{rva:x}")
            data_byte_patches_raw.append((rva, cb, pb))
        elif kind == "other_static_data":
            rva = int(entry["rva"], 16)
            length = entry["len"]
            cb = clean_pe.read_rva(rva, length)
            pb = patch_pe.read_rva(rva, length)
            if cb.hex() != entry["orig_hex"] or pb.hex() != entry["patch_hex"]:
                raise ValueError(f".data static constant mismatch at 0x{rva:x}")
            data_byte_patches_raw.append((rva, cb, pb))
        else:
            raise ValueError(f"unexpected .data static patch kind: {kind}")

    if len(excluded_data_slots) != 13:
        raise ValueError(f"expected 13 excluded .data #119 slots, found {len(excluded_data_slots)}")
    if len(data_ptr_map) != 23:
        raise ValueError(f"expected 23 unique .data PtrSlotPatches, found {len(data_ptr_map)}")
    if len(data_byte_patches_raw) != 10:
        raise ValueError(f"expected 10 .data BytePatchEntries, found {len(data_byte_patches_raw)}")

    for slot_rva, (orig_rva, ord_val) in sorted(data_ptr_map.items()):
        ptr_slot_patches_raw.append((slot_rva, orig_rva, ord_val, 1))
    ptr_slot_patches_raw.sort(key=lambda item: (item[3], item[0]))

    # Finalize sorted unique thunkSlots entries and verify against OpenLoaderCompatCore exports.
    compat_ordinals = sorted(used_ordinals)
    if len(compat_ordinals) != 463:
        raise ValueError(f"expected 463 unique in-scope ordinals, found {len(compat_ordinals)}")
    if set(compat_ordinals) & EXCLUDED_ORDINALS:
        raise ValueError(f"excluded ordinals leaked into thunkSlots: {set(compat_ordinals) & EXCLUDED_ORDINALS}")
    thunk_slots = []
    for ord_val in compat_ordinals:
        if compat_by_ord is not None and ord_val not in compat_by_ord:
            raise ValueError(f"ordinal #{ord_val} is not exported by OpenLoaderCompatCore.dll")
        if ord_val in catalog_ord_map and catalog_ord_map[ord_val].get("excluded"):
            raise ValueError(f"ordinal #{ord_val} is marked excluded in catalog")
        iat_off = ord_to_iat_slot[ord_val] - IAT_BASE_RVA
        if not (0x1000 <= iat_off < 0x1FF0) or (iat_off % 8) != 0:
            raise ValueError(f"ordinal #{ord_val} IAT offset 0x{iat_off:x} out of [0x1000, 0x1ff0) or unaligned")
        ref_ths = referenced_thunks.get(ord_val)
        if ref_ths:
            if len(ref_ths) != 1:
                raise ValueError(f"ordinal #{ord_val} has multiple referenced thunks: {[hex(x) for x in sorted(ref_ths)]}")
            thunk_rva = next(iter(ref_ths))
            if thunk_rva not in ord_to_thunks.get(ord_val, ()):
                raise ValueError(f"ordinal #{ord_val} referenced thunk 0x{thunk_rva:x} missing from IAT section")
            thunk_off = thunk_rva - IAT_BASE_RVA
            if not (0x1FF0 <= thunk_off <= 0x3000 - 6):
                raise ValueError(f"ordinal #{ord_val} thunk offset 0x{thunk_off:x} out of [0x1ff0, 0x2ffa]")
        elif ord_to_thunks.get(ord_val):
            thunk_off = ord_to_thunks[ord_val][0] - IAT_BASE_RVA
            if not (0x1FF0 <= thunk_off <= 0x3000 - 6):
                raise ValueError(f"ordinal #{ord_val} thunk offset 0x{thunk_off:x} out of [0x1ff0, 0x2ffa]")
        else:
            thunk_off = NO_THUNK_SLOT
        thunk_slots.append((ord_val, iat_off, thunk_off))
    ord_to_slot_index = {ord_val: idx for idx, ord_val in enumerate(compat_ordinals)}

    # Build KERNEL32.dll IAT overrides directly from clean_pe import table.
    clean_imports = clean_pe.parse_imports()
    k32_slots = {
        name: slot_rva
        for slot_rva, kind, name in clean_imports.get("KERNEL32.dll", ())
        if kind == "name"
    }
    kernel32_overrides = []
    for name, expected_ord in KERNEL32_OVERRIDE_SPECS:
        if name not in k32_slots:
            raise ValueError(f"KERNEL32.dll import {name} not found in clean PE")
        if compat_by_name is not None and compat_by_name.get(name) != expected_ord:
            raise ValueError(f"compat ordinal mismatch for {name}: got {compat_by_name.get(name)}")
        if expected_ord in EXCLUDED_ORDINALS:
            raise ValueError(f"KERNEL32 override {name} has excluded ordinal {expected_ord}")
        kernel32_overrides.append((k32_slots[name], expected_ord, name))
    kernel32_overrides.sort(key=lambda item: item[0])

    # CFG-trace all in-scope caves and build contiguous caveBytes + caveRelocs.
    cave_entries = catalog.get("cave_entries")
    if cave_entries is None:
        cave_entries = next((v for k, v in catalog.items() if k.endswith("_caves")), None)
    if cave_entries is None:
        raise ValueError("catalog missing cave_entries / *_caves list")

    cat_in_scope_caves = {
        int(c["cave_rva"], 16)
        for c in cave_entries
        if not c["excluded"] and c["cave_rva"] != "0x03e2d000"
    }
    if not cat_in_scope_caves.issubset(cave_active_entries):
        missing = sorted(cat_in_scope_caves - cave_active_entries)
        raise ValueError(f"in-scope catalog caves not reached from active .text: {[hex(x) for x in missing]}")
    if len(cave_active_entries) != 114:
        raise ValueError(f"expected 114 active caves, found {len(cave_active_entries)}")

    cave_raw = patch_pe.read_rva(cave_vrva, cave_vsz)
    visited_insns = {}
    worklist = sorted(cave_active_entries)
    cave_relocs = []

    while worklist:
        addr = worklist.pop()
        while cave_vrva <= addr < cave_vrva + cave_vsz and addr not in visited_insns:
            off = addr - cave_vrva
            for ex_lo, ex_hi in EXCLUDED_CAVE_WIPED_RANGES:
                if ex_lo <= off < ex_hi:
                    raise ValueError(f"in-scope cave CFG entered excluded range at 0x{addr:x}")
            insns = list(md.disasm(cave_raw[off : min(off + 16, cave_vsz)], addr, count=1))
            if not insns:
                raise ValueError(f"failed to decode cave instruction at 0x{addr:x}")
            ins = insns[0]
            visited_insns[addr] = ins
            mnem = ins.mnemonic
            next_addr = ins.address + ins.size

            if any(op.type == X86_OP_MEM and op.mem.base == X86_REG_RIP for op in ins.operands):
                if ins.disp_size != 4:
                    raise ValueError(f"cave 0x{addr:x}: unexpected RIP disp_size={ins.disp_size}")
                disp_val = struct.unpack_from("<i", ins.bytes, ins.disp_offset)[0]
                target = next_addr + disp_val
                if cave_vrva <= target < cave_vrva + cave_vsz:
                    tgt_off = target - cave_vrva
                    for ex_lo, ex_hi in EXCLUDED_CAVE_WIPED_RANGES:
                        if ex_lo <= tgt_off < ex_hi:
                            raise ValueError(f"cave 0x{addr:x} references excluded cave 0x{target:x}")
                elif target < clean_pe.size_of_image:
                    sec_name = clean_pe.section_of_rva(target)
                    if sec_name not in (".text", ".rdata", ".data"):
                        raise ValueError(f"cave 0x{addr:x} references disallowed section {sec_name} at 0x{target:x}")
                    cave_relocs.append((addr + ins.disp_offset - cave_vrva, next_addr - cave_vrva, target))
                else:
                    raise ValueError(f"cave 0x{addr:x} references out-of-image target 0x{target:x}")

            if mnem in ("jmp", "call") or mnem.startswith("j") or mnem.startswith("loop"):
                if len(ins.operands) == 1 and ins.operands[0].type == X86_OP_IMM:
                    target = ins.operands[0].imm
                    if cave_vrva <= target < cave_vrva + cave_vsz:
                        tgt_off = target - cave_vrva
                        for ex_lo, ex_hi in EXCLUDED_CAVE_WIPED_RANGES:
                            if ex_lo <= tgt_off < ex_hi:
                                raise ValueError(f"cave 0x{addr:x} branches to excluded cave 0x{target:x}")
                        if target not in visited_insns:
                            worklist.append(target)
                    else:
                        if ins.imm_size != 4:
                            raise ValueError(
                                f"cave 0x{addr:x}: short branch (imm_size={ins.imm_size}) leaves cave -> 0x{target:x}"
                            )
                        if target >= clean_pe.size_of_image:
                            raise ValueError(f"cave 0x{addr:x}: branch target 0x{target:x} hits extra section")
                        sec_name = clean_pe.section_of_rva(target)
                        if sec_name != ".text":
                            raise ValueError(f"cave 0x{addr:x}: branch target 0x{target:x} in {sec_name}")
                        cave_relocs.append((addr + ins.imm_offset - cave_vrva, next_addr - cave_vrva, target))
                    if mnem == "jmp":
                        break
                elif mnem == "jmp":
                    raise ValueError(f"cave 0x{addr:x}: unexpected indirect jmp {ins.op_str}")
            elif mnem in ("ret", "retn", "ud2", "int3"):
                break
            addr = next_addr

    cave_relocs.sort(key=lambda item: item[0])
    for i in range(len(cave_relocs) - 1):
        if cave_relocs[i][0] + 4 > cave_relocs[i + 1][0]:
            raise ValueError(f"overlapping caveRelocs at 0x{cave_relocs[i][0]:x}")

    # Verify every non-zero byte in the cave section is traced code, preserved string, or excluded cave.
    covered = bytearray(cave_vsz)
    for addr, ins in visited_insns.items():
        off = addr - cave_vrva
        for b in range(off, off + ins.size):
            covered[b] = 1
    for ex_lo, ex_hi in EXCLUDED_CAVE_WIPED_RANGES:
        for b in range(ex_lo, ex_hi):
            if covered[b]:
                raise ValueError(f"active cave instruction overlaps excluded byte 0x{cave_vrva + b:x}")
            covered[b] = 2
    for str_off, str_bytes in PRESERVED_CAVE_STRINGS:
        if cave_raw[str_off : str_off + len(str_bytes)] != str_bytes:
            raise ValueError(f"expected cave string at 0x{cave_vrva + str_off:x} mismatch")
        for b in range(str_off, str_off + len(str_bytes)):
            if covered[b]:
                raise ValueError(f"cave string at 0x{cave_vrva + b:x} overlaps code or excluded range")
            covered[b] = 3
    uncovered = [b for b in range(cave_vsz) if covered[b] == 0 and cave_raw[b] != 0]
    if uncovered:
        raise ValueError(f"uncovered non-zero cave bytes starting at 0x{cave_vrva + uncovered[0]:x} (count={len(uncovered)})")

    cave_bytes = bytearray(cave_raw)
    for ex_lo, ex_hi in EXCLUDED_CAVE_WIPED_RANGES:
        cave_bytes[ex_lo:ex_hi] = b"\xCC" * (ex_hi - ex_lo)
    for disp_off, _next_off, _tgt_rva in cave_relocs:
        cave_bytes[disp_off : disp_off + 4] = b"\x00\x00\x00\x00"

    # Assemble cleanBytes, patchBytes, BytePatchEntry list (.text then .data), and textRelocs.
    clean_blob = bytearray()
    patch_blob = bytearray()
    byte_patches = []
    text_relocs = []

    for lo, hi, rels in merged_text_spans:
        length = hi - lo
        if length < 1 or length > 0xFFFF:
            raise ValueError(f"invalid .text BytePatchEntry length {length} at 0x{lo:x}")
        c_bytes = clean_pe.read_rva(lo, length)
        p_bytes = bytearray(patch_pe.read_rva(lo, length))
        blob_offset = len(clean_blob)
        reloc_start = len(text_relocs) if rels else 0
        if reloc_start > 0xFFFF or len(rels) > 0xFFFF:
            raise ValueError("textRelocs index overflows uint16_t")

        for i, (disp_rva, kind, next_rva, raw_target) in enumerate(rels):
            off_in_patch = disp_rva - lo
            if off_in_patch < 0 or off_in_patch + 4 > length:
                raise ValueError(f"reloc 0x{disp_rva:x} outside patch [0x{lo:x}, 0x{hi:x})")
            if i > 0 and rels[i - 1][0] + 4 > disp_rva:
                raise ValueError(f"overlapping relocs in patch 0x{lo:x}")
            if kind in (RELOC_RIP32_TO_COMPAT_IAT, RELOC_RIP32_TO_THUNK_SLOT):
                target_index = ord_to_slot_index[raw_target]
            else:
                target_index = raw_target
            p_bytes[off_in_patch : off_in_patch + 4] = b"\x00\x00\x00\x00"
            text_relocs.append((off_in_patch, kind, next_rva, target_index))

        clean_blob.extend(c_bytes)
        patch_blob.extend(p_bytes)
        byte_patches.append((lo, blob_offset, length, reloc_start, len(rels), 0))

    data_byte_patches_raw.sort(key=lambda item: item[0])
    for rva, c_bytes, p_bytes in data_byte_patches_raw:
        blob_offset = len(clean_blob)
        clean_blob.extend(c_bytes)
        patch_blob.extend(p_bytes)
        byte_patches.append((rva, blob_offset, len(c_bytes), 0, 0, 1))

    ptr_slot_patches = [
        (slot_rva, orig_rva, ord_to_slot_index[ord_val], sec_kind)
        for slot_rva, orig_rva, ord_val, sec_kind in ptr_slot_patches_raw
    ]

    return {
        "expectedTimeDateStamp": EXPECTED_TIME_DATE_STAMP,
        "expectedSizeOfImage": EXPECTED_SIZE_OF_IMAGE,
        "expectedExtendedSizeOfImage": EXPECTED_EXTENDED_SIZE_OF_IMAGE,
        "overlaySectionRva": OVERLAY_SECTION_RVA,
        "overlaySectionSize": OVERLAY_SECTION_SIZE,
        "iatBaseRva": IAT_BASE_RVA,
        "auxDataBaseRva": AUX_DATA_BASE_RVA,
        "caveBaseRva": CAVE_BASE_RVA,
        "excludedSiteCount": 0,
        "thunkSlots": thunk_slots,
        "caveBytes": bytes(cave_bytes),
        "caveRelocs": cave_relocs,
        "cleanBytes": bytes(clean_blob),
        "patchBytes": bytes(patch_blob),
        "bytePatches": byte_patches,
        "textRelocs": text_relocs,
        "ptrSlotPatches": ptr_slot_patches,
        "kernel32Overrides": kernel32_overrides,
        "_meta": {
            "activeTextRunsRaw": len(active_text_runs),
            "mergedTextEntries": len(merged_text_spans),
            "dataByteEntries": len(data_byte_patches_raw),
            "rdataPtrSlots": len(rdata_vts),
            "dataPtrSlots": len(data_ptr_map),
            "activeCaveEntries": len(cave_active_entries),
            "caveTracedInsns": len(visited_insns),
            "excludedTextRanges": excluded_text_ranges,
            "skippedTextRanges": skipped_text_ranges,
            "excludedRdataRanges": excluded_rdata_ranges,
            "excludedDataSlots": excluded_data_slots,
            "iatSlots": len(iat_slot_to_ord),
            "thunks": len(thunk_to_ord),
            "inScopeThunks": sum(1 for _, _, th in thunk_slots if th != NO_THUNK_SLOT),
            "ordToIatSlot": ord_to_iat_slot,
            "ordToThunks": ord_to_thunks,
            "caveVrva": cave_vrva,
            "activeTextRuns": active_text_runs,
        },
    }


def _validate_uint(val: int, bits: int, name: str) -> int:
    if not isinstance(val, int) or isinstance(val, bool) or val < 0 or val >= (1 << bits):
        raise ValueError(f"{name} out of uint{bits} range: {val!r}")
    return val


def _validate_k32_name_bytes(name_bytes: bytes) -> str:
    if not (1 <= len(name_bytes) <= 255):
        raise ValueError(f"invalid kernel32Override name length: {len(name_bytes)}")
    for b in name_bytes:
        if not (0x21 <= b <= 0x7E):
            raise ValueError(f"invalid kernel32Override name byte: 0x{b:02x}")
    return name_bytes.decode("ascii")


def _encode_k32_name(name: str) -> bytes:
    if not isinstance(name, str):
        raise ValueError(f"kernel32Override name must be str, got {type(name).__name__}")
    try:
        raw = name.encode("ascii")
    except UnicodeEncodeError as exc:
        raise ValueError(f"non-ASCII kernel32Override name: {name!r}") from exc
    _validate_k32_name_bytes(raw)
    return raw


def _validate_bytes_like(val, name: str) -> bytes:
    if not isinstance(val, (bytes, bytearray, memoryview)):
        raise ValueError(f"{name} must be bytes-like, got {type(val).__name__}")
    return bytes(val)


def _validate_olpatch_model(model: dict) -> None:
    _validate_uint(model["expectedTimeDateStamp"], 32, "expectedTimeDateStamp")
    _validate_uint(model["expectedSizeOfImage"], 32, "expectedSizeOfImage")
    expected_ext_soi = _validate_uint(model["expectedExtendedSizeOfImage"], 32, "expectedExtendedSizeOfImage")
    if expected_ext_soi == 0:
        raise ValueError("expectedExtendedSizeOfImage must be > 0")
    overlay_rva = _validate_uint(model["overlaySectionRva"], 32, "overlaySectionRva")
    overlay_size = _validate_uint(model["overlaySectionSize"], 32, "overlaySectionSize")
    if overlay_rva + overlay_size > 0xFFFFFFFF:
        raise ValueError(
            f"overlaySectionRva + overlaySectionSize overflows uint32: 0x{overlay_rva:x} + 0x{overlay_size:x}"
        )
    _validate_uint(model["iatBaseRva"], 32, "iatBaseRva")
    _validate_uint(model["auxDataBaseRva"], 32, "auxDataBaseRva")
    _validate_uint(model["caveBaseRva"], 32, "caveBaseRva")
    excluded_site_count = _validate_uint(model["excludedSiteCount"], 32, "excludedSiteCount")
    if excluded_site_count != 0:
        raise ValueError(f"excludedSiteCount must be 0, got {excluded_site_count}")

    thunk_slots = model["thunkSlots"]
    cave_bytes = _validate_bytes_like(model["caveBytes"], "caveBytes")
    cave_relocs = model["caveRelocs"]
    clean_bytes = _validate_bytes_like(model["cleanBytes"], "cleanBytes")
    patch_bytes = _validate_bytes_like(model["patchBytes"], "patchBytes")
    byte_patches = model["bytePatches"]
    text_relocs = model["textRelocs"]
    ptr_slot_patches = model["ptrSlotPatches"]
    k32_overrides = model["kernel32Overrides"]

    if len(clean_bytes) != len(patch_bytes):
        raise ValueError(f"cleanBytes length {len(clean_bytes)} != patchBytes length {len(patch_bytes)}")

    thunk_slot_count = _validate_uint(len(thunk_slots), 32, "thunkSlotCount")
    cave_size = _validate_uint(len(cave_bytes), 32, "caveSize")
    _validate_uint(len(cave_relocs), 32, "caveRelocCount")
    _validate_uint(len(byte_patches), 32, "bytePatchCount")
    byte_blob_size = _validate_uint(len(clean_bytes), 32, "byteBlobSize")
    text_reloc_count = _validate_uint(len(text_relocs), 32, "textRelocCount")
    _validate_uint(len(ptr_slot_patches), 32, "ptrSlotPatchCount")
    k32_count = _validate_uint(len(k32_overrides), 32, "kernel32OverrideCount")
    if k32_count > OLPATCH_MAX_K32_OVERRIDES:
        raise ValueError(f"kernel32OverrideCount {k32_count} exceeds {OLPATCH_MAX_K32_OVERRIDES}")

    prev_ord = None
    for i, (ord_val, iat_off, thunk_off) in enumerate(thunk_slots):
        _validate_uint(ord_val, 16, f"thunkSlot[{i}].ordinal")
        _validate_uint(iat_off, 16, f"thunkSlot[{i}].iatOffset")
        _validate_uint(thunk_off, 16, f"thunkSlot[{i}].thunkOffset")
        if ord_val == 0:
            raise ValueError(f"thunkSlot[{i}] has zero ordinal")
        if prev_ord is not None and ord_val <= prev_ord:
            raise ValueError(f"thunkSlot[{i}] ordinal {ord_val} is not strictly increasing (prev {prev_ord})")
        prev_ord = ord_val
        if not (OLPATCH_IAT_REGION_START <= iat_off <= OLPATCH_IAT_CODE_REGION_END - 8) or (iat_off % 8) != 0:
            raise ValueError(f"thunkSlot[{i}] iatOffset 0x{iat_off:04x} out of range or unaligned")
        if thunk_off != NO_THUNK_SLOT and not (
            OLPATCH_IAT_REGION_START <= thunk_off <= OLPATCH_IAT_CODE_REGION_END - 6
        ):
            raise ValueError(f"thunkSlot[{i}] thunkOffset 0x{thunk_off:04x} out of range")

    for i, (disp_off, next_off, tgt_rva) in enumerate(cave_relocs):
        _validate_uint(disp_off, 16, f"caveReloc[{i}].dispOffset")
        _validate_uint(next_off, 16, f"caveReloc[{i}].nextInsnOffset")
        _validate_uint(tgt_rva, 32, f"caveReloc[{i}].targetImageRva")
        if disp_off + 4 > cave_size:
            raise ValueError(f"caveReloc[{i}] dispOffset 0x{disp_off:x}+4 exceeds caveSize {cave_size}")
        if next_off > cave_size:
            raise ValueError(f"caveReloc[{i}] nextInsnOffset 0x{next_off:x} exceeds caveSize {cave_size}")
        if tgt_rva >= expected_ext_soi:
            raise ValueError(
                f"caveReloc[{i}] targetImageRva 0x{tgt_rva:08x} out of image bounds 0x{expected_ext_soi:08x}"
            )

    for i, (rva, blob_off, length, reloc_start, reloc_count, sec_kind) in enumerate(byte_patches):
        _validate_uint(rva, 32, f"bytePatch[{i}].rva")
        _validate_uint(blob_off, 32, f"bytePatch[{i}].blobOffset")
        _validate_uint(length, 16, f"bytePatch[{i}].length")
        _validate_uint(reloc_start, 16, f"bytePatch[{i}].relocStart")
        _validate_uint(reloc_count, 16, f"bytePatch[{i}].relocCount")
        _validate_uint(sec_kind, 8, f"bytePatch[{i}].sectionKind")
        if length < 1:
            raise ValueError(f"bytePatch[{i}] has zero length")
        if sec_kind > 1:
            raise ValueError(f"bytePatch[{i}] has invalid sectionKind {sec_kind}")
        if blob_off + length > byte_blob_size:
            raise ValueError(f"bytePatch[{i}] blob range exceeds byteBlobSize {byte_blob_size}")
        if reloc_start + reloc_count > text_reloc_count:
            raise ValueError(f"bytePatch[{i}] reloc range exceeds textRelocCount {text_reloc_count}")
        if rva + length > expected_ext_soi:
            raise ValueError(
                f"bytePatch[{i}] RVA 0x{rva:08x} len {length} exceeds image bounds 0x{expected_ext_soi:08x}"
            )

    for i, (off_in_patch, kind, next_rva, target_index) in enumerate(text_relocs):
        _validate_uint(off_in_patch, 16, f"textReloc[{i}].offsetInPatch")
        _validate_uint(kind, 8, f"textReloc[{i}].kind")
        _validate_uint(next_rva, 32, f"textReloc[{i}].nextInsnRva")
        _validate_uint(target_index, 32, f"textReloc[{i}].targetIndex")
        if kind > RELOC_IMAGEREL32_TO_CAVE:
            raise ValueError(f"textReloc[{i}] has invalid kind {kind}")
        if kind in (RELOC_RIP32_TO_COMPAT_IAT, RELOC_RIP32_TO_THUNK_SLOT):
            if target_index >= thunk_slot_count:
                raise ValueError(f"textReloc[{i}] targetIndex {target_index} >= thunkSlotCount {thunk_slot_count}")
            if next_rva > expected_ext_soi:
                raise ValueError(
                    f"textReloc[{i}] nextInsnRva 0x{next_rva:08x} exceeds image bounds 0x{expected_ext_soi:08x}"
                )
            if kind == RELOC_RIP32_TO_THUNK_SLOT and thunk_slots[target_index][2] == NO_THUNK_SLOT:
                raise ValueError(f"textReloc[{i}] targets thunkSlot[{target_index}] without thunk")
        elif kind == RELOC_RIP32_TO_CAVE:
            if target_index >= cave_size:
                raise ValueError(f"textReloc[{i}] targetIndex {target_index} >= caveSize {cave_size}")
            if next_rva > expected_ext_soi:
                raise ValueError(
                    f"textReloc[{i}] nextInsnRva 0x{next_rva:08x} exceeds image bounds 0x{expected_ext_soi:08x}"
                )
        else:
            if target_index >= cave_size:
                raise ValueError(f"textReloc[{i}] targetIndex {target_index} >= caveSize {cave_size}")
            if next_rva != 0:
                raise ValueError(f"textReloc[{i}] ImageRel32ToCave must have nextInsnRva == 0, got 0x{next_rva:08x}")

    for i, (_rva, _blob_off, length, reloc_start, reloc_count, _sec_kind) in enumerate(byte_patches):
        for j in range(reloc_count):
            rel_idx = reloc_start + j
            off_in_patch = text_relocs[rel_idx][0]
            if off_in_patch + 4 > length:
                raise ValueError(
                    f"textReloc[{rel_idx}] offsetInPatch {off_in_patch}+4 exceeds bytePatch[{i}] length {length}"
                )

    for i, (slot_rva, orig_rva, slot_index, sec_kind) in enumerate(ptr_slot_patches):
        _validate_uint(slot_rva, 32, f"ptrSlotPatch[{i}].slotRva")
        _validate_uint(orig_rva, 32, f"ptrSlotPatch[{i}].expectedOrigRva")
        _validate_uint(slot_index, 16, f"ptrSlotPatch[{i}].slotIndex")
        _validate_uint(sec_kind, 8, f"ptrSlotPatch[{i}].sectionKind")
        if sec_kind > 1:
            raise ValueError(f"ptrSlotPatch[{i}] has invalid sectionKind {sec_kind}")
        if (slot_rva % 8) != 0:
            raise ValueError(f"ptrSlotPatch[{i}] slotRva 0x{slot_rva:08x} is not 8-byte aligned")
        if slot_rva + 8 > expected_ext_soi:
            raise ValueError(
                f"ptrSlotPatch[{i}] slotRva 0x{slot_rva:08x} exceeds image bounds 0x{expected_ext_soi:08x}"
            )
        if slot_index >= thunk_slot_count:
            raise ValueError(f"ptrSlotPatch[{i}] slotIndex {slot_index} >= thunkSlotCount {thunk_slot_count}")
        if thunk_slots[slot_index][2] == NO_THUNK_SLOT:
            raise ValueError(f"ptrSlotPatch[{i}] references thunkSlot[{slot_index}] without thunk")

    for i, (iat_rva, compat_ord, name) in enumerate(k32_overrides):
        _validate_uint(iat_rva, 32, f"kernel32Override[{i}].iatRva")
        _validate_uint(compat_ord, 16, f"kernel32Override[{i}].compatOrdinal")
        if (iat_rva % 8) != 0:
            raise ValueError(f"kernel32Override[{i}] iatRva 0x{iat_rva:08x} is not 8-byte aligned")
        if iat_rva + 8 > expected_ext_soi:
            raise ValueError(
                f"kernel32Override[{i}] iatRva 0x{iat_rva:08x} exceeds image bounds 0x{expected_ext_soi:08x}"
            )
        if compat_ord == 0:
            raise ValueError(f"kernel32Override[{i}] has zero compatOrdinal")
        _encode_k32_name(name)


def serialize_olpatch(model: dict) -> bytes:
    _validate_olpatch_model(model)

    thunk_slots = model["thunkSlots"]
    cave_bytes = bytes(model["caveBytes"])
    cave_relocs = model["caveRelocs"]
    clean_bytes = bytes(model["cleanBytes"])
    patch_bytes = bytes(model["patchBytes"])
    byte_patches = model["bytePatches"]
    text_relocs = model["textRelocs"]
    ptr_slot_patches = model["ptrSlotPatches"]
    k32_overrides = model["kernel32Overrides"]

    payload = bytearray()

    for ord_val, iat_off, thunk_off in thunk_slots:
        payload.extend(struct.pack(_THUNK_SLOT_FMT, ord_val, iat_off, thunk_off, 0))

    payload.extend(cave_bytes)

    for disp_off, next_off, tgt_rva in cave_relocs:
        payload.extend(struct.pack(_CAVE_RELOC_FMT, disp_off, next_off, tgt_rva))

    for rva, blob_off, length, reloc_start, reloc_count, sec_kind in byte_patches:
        payload.extend(struct.pack(_BYTE_PATCH_FMT, rva, blob_off, length, reloc_start, reloc_count, sec_kind, 0))

    payload.extend(clean_bytes)
    payload.extend(patch_bytes)

    for off_in_patch, kind, next_rva, target_index in text_relocs:
        payload.extend(struct.pack(_TEXT_RELOC_FMT, off_in_patch, kind, 0, next_rva, target_index))

    for slot_rva, orig_rva, slot_index, sec_kind in ptr_slot_patches:
        payload.extend(struct.pack(_PTR_SLOT_FMT, slot_rva, orig_rva, slot_index, sec_kind, 0))

    for iat_rva, compat_ord, name in k32_overrides:
        name_bytes = _encode_k32_name(name)
        payload.extend(struct.pack(_K32_HEADER_FMT, iat_rva, compat_ord, len(name_bytes)))
        payload.extend(name_bytes)

    header_prefix = struct.pack(
        _HEADER_PREFIX_FMT,
        OLPATCH_MAGIC,
        OLPATCH_VERSION,
        0,
        OLPATCH_HEADER_SIZE,
        model["expectedTimeDateStamp"],
        model["expectedSizeOfImage"],
        model["expectedExtendedSizeOfImage"],
        model["overlaySectionRva"],
        model["overlaySectionSize"],
        model["iatBaseRva"],
        model["auxDataBaseRva"],
        model["caveBaseRva"],
        0,
        len(thunk_slots),
        len(cave_bytes),
        len(cave_relocs),
        len(byte_patches),
        len(clean_bytes),
        len(text_relocs),
        len(ptr_slot_patches),
        len(k32_overrides),
        0,
    )
    assert len(header_prefix) == _HEADER_PREFIX_SIZE == 88
    content_sha256 = hashlib.sha256(header_prefix + payload).digest()
    blob = header_prefix + content_sha256 + bytes(payload)
    if len(blob) > OLPATCH_MAX_FILE_SIZE:
        raise ValueError(f".olpatch size {len(blob)} exceeds max {OLPATCH_MAX_FILE_SIZE}")
    return blob


def parse_olpatch(data: bytes) -> dict:
    if not isinstance(data, (bytes, bytearray, memoryview)):
        raise ValueError(f"expected bytes-like input, got {type(data).__name__}")
    raw = bytes(data)
    if len(raw) < OLPATCH_HEADER_SIZE:
        raise ValueError(f"truncated .olpatch header: {len(raw)} < {OLPATCH_HEADER_SIZE}")
    if len(raw) > OLPATCH_MAX_FILE_SIZE:
        raise ValueError(f".olpatch exceeds max size: {len(raw)} > {OLPATCH_MAX_FILE_SIZE}")

    (
        magic,
        version,
        flags,
        header_size,
        expected_tds,
        expected_soi,
        expected_ext_soi,
        overlay_rva,
        overlay_size,
        iat_base_rva,
        aux_data_base_rva,
        cave_base_rva,
        excluded_site_count,
        thunk_slot_count,
        cave_size,
        cave_reloc_count,
        byte_patch_count,
        byte_blob_size,
        text_reloc_count,
        ptr_slot_patch_count,
        k32_override_count,
        reserved,
    ) = struct.unpack_from(_HEADER_PREFIX_FMT, raw, 0)

    if magic != OLPATCH_MAGIC:
        raise ValueError(f"bad .olpatch magic: {magic!r}")
    if version != OLPATCH_VERSION:
        raise ValueError(f"unsupported .olpatch version: {version}")
    if flags != 0:
        raise ValueError(f"non-zero .olpatch flags: 0x{flags:x}")
    if header_size != OLPATCH_HEADER_SIZE:
        raise ValueError(f"unexpected .olpatch headerSize: {header_size}")
    if excluded_site_count != 0:
        raise ValueError(f"non-zero excludedSiteCount: {excluded_site_count}")
    if reserved != 0:
        raise ValueError(f"non-zero .olpatch reserved header field: 0x{reserved:x}")
    if k32_override_count > OLPATCH_MAX_K32_OVERRIDES:
        raise ValueError(f"kernel32OverrideCount {k32_override_count} exceeds {OLPATCH_MAX_K32_OVERRIDES}")

    stored_sha256 = raw[_HEADER_PREFIX_SIZE:OLPATCH_HEADER_SIZE]
    computed_sha256 = hashlib.sha256(raw[:_HEADER_PREFIX_SIZE] + raw[OLPATCH_HEADER_SIZE:]).digest()
    if stored_sha256 != computed_sha256:
        raise ValueError("contentSha256 mismatch")

    min_payload_size = (
        thunk_slot_count * 8
        + cave_size
        + cave_reloc_count * 8
        + byte_patch_count * 16
        + byte_blob_size * 2
        + text_reloc_count * 12
        + ptr_slot_patch_count * 12
        + k32_override_count * 8
    )
    if OLPATCH_HEADER_SIZE + min_payload_size > len(raw):
        raise ValueError(
            f"truncated .olpatch payload or count overflow: need at least {OLPATCH_HEADER_SIZE + min_payload_size} bytes, got {len(raw)}"
        )

    pos = OLPATCH_HEADER_SIZE

    thunk_slots = []
    for i in range(thunk_slot_count):
        ord_val, iat_off, thunk_off, rec_res = struct.unpack_from(_THUNK_SLOT_FMT, raw, pos)
        pos += 8
        if rec_res != 0:
            raise ValueError(f"non-zero reserved field in thunkSlot[{i}]: 0x{rec_res:x}")
        thunk_slots.append((ord_val, iat_off, thunk_off))

    cave_bytes = raw[pos : pos + cave_size]
    pos += cave_size

    cave_relocs = []
    for i in range(cave_reloc_count):
        disp_off, next_off, tgt_rva = struct.unpack_from(_CAVE_RELOC_FMT, raw, pos)
        pos += 8
        cave_relocs.append((disp_off, next_off, tgt_rva))

    byte_patches = []
    for i in range(byte_patch_count):
        rva, blob_off, length, reloc_start, reloc_count, sec_kind, rec_res = struct.unpack_from(_BYTE_PATCH_FMT, raw, pos)
        pos += 16
        if rec_res != 0:
            raise ValueError(f"non-zero reserved field in bytePatch[{i}]: 0x{rec_res:x}")
        byte_patches.append((rva, blob_off, length, reloc_start, reloc_count, sec_kind))

    clean_bytes = raw[pos : pos + byte_blob_size]
    pos += byte_blob_size
    patch_bytes = raw[pos : pos + byte_blob_size]
    pos += byte_blob_size

    text_relocs = []
    for i in range(text_reloc_count):
        off_in_patch, kind, rec_res, next_rva, target_index = struct.unpack_from(_TEXT_RELOC_FMT, raw, pos)
        pos += 12
        if rec_res != 0:
            raise ValueError(f"non-zero reserved field in textReloc[{i}]: 0x{rec_res:x}")
        text_relocs.append((off_in_patch, kind, next_rva, target_index))

    ptr_slot_patches = []
    for i in range(ptr_slot_patch_count):
        slot_rva, orig_rva, slot_index, sec_kind, rec_res = struct.unpack_from(_PTR_SLOT_FMT, raw, pos)
        pos += 12
        if rec_res != 0:
            raise ValueError(f"non-zero reserved field in ptrSlotPatch[{i}]: 0x{rec_res:x}")
        ptr_slot_patches.append((slot_rva, orig_rva, slot_index, sec_kind))

    k32_overrides = []
    for i in range(k32_override_count):
        if pos + 8 > len(raw):
            raise ValueError(f"truncated kernel32Override[{i}] header")
        iat_rva, compat_ord, name_len = struct.unpack_from(_K32_HEADER_FMT, raw, pos)
        pos += 8
        if not (1 <= name_len <= 255):
            raise ValueError(f"invalid kernel32Override[{i}] nameLen: {name_len}")
        if pos + name_len > len(raw):
            raise ValueError(f"truncated kernel32Override[{i}] name")
        name = _validate_k32_name_bytes(raw[pos : pos + name_len])
        pos += name_len
        k32_overrides.append((iat_rva, compat_ord, name))

    if pos != len(raw):
        raise ValueError(f"unexpected trailing bytes in .olpatch: {len(raw) - pos}")

    model = {
        "expectedTimeDateStamp": expected_tds,
        "expectedSizeOfImage": expected_soi,
        "expectedExtendedSizeOfImage": expected_ext_soi,
        "overlaySectionRva": overlay_rva,
        "overlaySectionSize": overlay_size,
        "iatBaseRva": iat_base_rva,
        "auxDataBaseRva": aux_data_base_rva,
        "caveBaseRva": cave_base_rva,
        "excludedSiteCount": excluded_site_count,
        "thunkSlots": thunk_slots,
        "caveBytes": cave_bytes,
        "caveRelocs": cave_relocs,
        "cleanBytes": clean_bytes,
        "patchBytes": patch_bytes,
        "bytePatches": byte_patches,
        "textRelocs": text_relocs,
        "ptrSlotPatches": ptr_slot_patches,
        "kernel32Overrides": k32_overrides,
    }
    _validate_olpatch_model(model)
    return model


def format_olpatch_summary(data: bytes, model: dict) -> str:
    file_sha256 = hashlib.sha256(data).hexdigest()
    content_sha256 = data[_HEADER_PREFIX_SIZE:OLPATCH_HEADER_SIZE].hex() if len(data) >= OLPATCH_HEADER_SIZE else ""
    return (
        f"bytes={len(data)} "
        f"sha256={file_sha256} "
        f"contentSha256={content_sha256} "
        f"thunkSlots={len(model['thunkSlots'])} "
        f"caveBytes={len(model['caveBytes'])} "
        f"caveRelocs={len(model['caveRelocs'])} "
        f"bytePatches={len(model['bytePatches'])} "
        f"byteBlobSize={len(model['cleanBytes'])} "
        f"textRelocs={len(model['textRelocs'])} "
        f"ptrSlotPatches={len(model['ptrSlotPatches'])} "
        f"kernel32Overrides={len(model['kernel32Overrides'])}"
    )


def write_olpatch_file(out_path: Path, blob: bytes) -> None:
    out_path.parent.mkdir(parents=True, exist_ok=True)
    if os.name == "posix":
        fd = os.open(out_path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
        with os.fdopen(fd, "wb") as f:
            f.write(blob)
        os.chmod(out_path, 0o600)
    else:
        out_path.write_bytes(blob)


def simulate_patched_image(model: dict, clean_pe: PEImage) -> tuple[bytearray, bytearray]:
    clean_img = clean_pe.map_virtual_image()
    assert len(clean_img) == EXPECTED_SIZE_OF_IMAGE
    sim_img = bytearray(EXPECTED_EXTENDED_SIZE_OF_IMAGE)
    sim_img[:EXPECTED_SIZE_OF_IMAGE] = clean_img
    image_base = EXPECTED_IMAGE_BASE
    ov_rva = model["overlaySectionRva"]
    ov_size = model["overlaySectionSize"]
    iat_base = model["iatBaseRva"]
    aux_base = model["auxDataBaseRva"]
    cave_base = model["caveBaseRva"]
    tslots = model["thunkSlots"]
    bp = model["bytePatches"]
    trels = model["textRelocs"]
    ps = model["ptrSlotPatches"]

    # Stage 1: read-only verification of zeroed .olovl and all clean bytes/slots.
    assert all(b == 0 for b in sim_img[ov_rva : ov_rva + ov_size]), ".olovl must start zeroed"
    for rva, blob_off, length, _rs, _rc, _sk in bp:
        expected_clean = model["cleanBytes"][blob_off : blob_off + length]
        actual_clean = bytes(sim_img[rva : rva + length])
        assert actual_clean == expected_clean, f"clean byte mismatch at 0x{rva:x}"
    for slot_rva, orig_rva, _slot_idx, _sk in ps:
        actual_qword = struct.unpack_from("<Q", sim_img, slot_rva)[0]
        expected_qword = 0 if orig_rva == 0 else image_base + orig_rva
        assert actual_qword == expected_qword, f"clean ptr slot mismatch at 0x{slot_rva:x}"

    # Stage 2: populate in-image .olovl (IAT/thunks, zero aux_data, relocated cave) and patch .text/.rdata/.data.
    sim_img[iat_base + 0x1FF0 : aux_base] = b"\xCC" * (aux_base - (iat_base + 0x1FF0))
    for ord_val, iat_off, thunk_off in tslots:
        sentinel = 0x7FFF000000000000 | ord_val
        struct.pack_into("<Q", sim_img, iat_base + iat_off, sentinel)
        if thunk_off != NO_THUNK_SLOT:
            disp = iat_off - (thunk_off + 6)
            assert -0x80000000 <= disp <= 0x7FFFFFFF
            sim_img[iat_base + thunk_off : iat_base + thunk_off + 2] = b"\xFF\x25"
            struct.pack_into("<i", sim_img, iat_base + thunk_off + 2, disp)

    sim_img[cave_base : ov_rva + ov_size] = b"\xCC" * (ov_rva + ov_size - cave_base)
    sim_img[cave_base : cave_base + len(model["caveBytes"])] = model["caveBytes"]
    for disp_off, next_off, tgt_rva in model["caveRelocs"]:
        disp = (image_base + tgt_rva) - (image_base + cave_base + next_off)
        assert -0x80000000 <= disp <= 0x7FFFFFFF, f"cave disp32 out of range: {disp}"
        struct.pack_into("<i", sim_img, cave_base + disp_off, disp)

    for rva, blob_off, length, rstart, rcount, _sk in bp:
        sim_img[rva : rva + length] = model["patchBytes"][blob_off : blob_off + length]
        for j in range(rcount):
            off_in_patch, kind, next_rva, tidx = trels[rstart + j]
            if kind == RELOC_RIP32_TO_COMPAT_IAT:
                target_rva = iat_base + tslots[tidx][1]
                disp = target_rva - next_rva
                assert -0x80000000 <= disp <= 0x7FFFFFFF
                struct.pack_into("<i", sim_img, rva + off_in_patch, disp)
            elif kind == RELOC_RIP32_TO_THUNK_SLOT:
                target_rva = iat_base + tslots[tidx][2]
                disp = target_rva - next_rva
                assert -0x80000000 <= disp <= 0x7FFFFFFF
                struct.pack_into("<i", sim_img, rva + off_in_patch, disp)
            elif kind == RELOC_RIP32_TO_CAVE:
                target_rva = cave_base + tidx
                disp = target_rva - next_rva
                assert -0x80000000 <= disp <= 0x7FFFFFFF
                struct.pack_into("<i", sim_img, rva + off_in_patch, disp)
            elif kind == RELOC_IMAGEREL32_TO_CAVE:
                rel_u32 = cave_base + tidx
                assert 0 < rel_u32 < EXPECTED_EXTENDED_SIZE_OF_IMAGE
                struct.pack_into("<I", sim_img, rva + off_in_patch, rel_u32)
            else:
                raise AssertionError(f"unknown reloc kind {kind}")

    for slot_rva, _orig_rva, slot_idx, _sk in ps:
        thunk_va = image_base + iat_base + tslots[slot_idx][2]
        struct.pack_into("<Q", sim_img, slot_rva, thunk_va)

    return clean_img, sim_img


def _masked_sha256(img: bytearray, rva: int, length: int, mask_hex: str | None) -> str:
    raw = img[rva : rva + length]
    if len(raw) != length:
        raise ValueError(f"manifest range 0x{rva:x}+{length} exceeds image bounds")
    if mask_hex:
        mask = bytes.fromhex(mask_hex)
        if len(mask) != length:
            raise ValueError(f"manifest mask length {len(mask)} != entry length {length} at 0x{rva:x}")
        raw = bytes(a & b for a, b in zip(raw, mask))
    return hashlib.sha256(raw).hexdigest()


def update_manifest_dir(manifest_dir: str, model: dict, clean_img: bytearray, sim_img: bytearray) -> None:
    root = Path(manifest_dir)
    toml_files = sorted(root.glob("*.toml"))
    if not toml_files:
        raise ValueError(f"no *.toml manifest files found in {root}")

    k32_ranges = [(iat_rva, iat_rva + 8) for iat_rva, _ord, _name in model["kernel32Overrides"]]
    sha_line_re = re.compile(r'^(\s*sha256\s*=\s*")([0-9a-f]{64})(".*)$', re.DOTALL)

    total_entries = 0
    overlapping_entries = 0
    updated_entries = 0
    overlapping_unchanged = 0
    files_modified = 0

    for path in toml_files:
        text = path.read_text(encoding="utf-8")
        doc = tomllib.loads(text)
        img_tbl = doc.get("image", {})
        bld_tbl = doc.get("build", {})
        if img_tbl.get("key") != EXPECTED_MANIFEST_IMAGE_KEY:
            raise ValueError(f"{path}: unexpected [image] key {img_tbl.get('key')!r}")
        if img_tbl.get("sha256") != EXPECTED_MANIFEST_IMAGE_SHA256:
            raise ValueError(f"{path}: unexpected [image] sha256 {img_tbl.get('sha256')!r}")
        if bld_tbl.get("time_date_stamp") != EXPECTED_TIME_DATE_STAMP:
            raise ValueError(f"{path}: unexpected [build] time_date_stamp {bld_tbl.get('time_date_stamp')!r}")
        if bld_tbl.get("size_of_image") != EXPECTED_SIZE_OF_IMAGE:
            raise ValueError(f"{path}: unexpected [build] size_of_image {bld_tbl.get('size_of_image')!r}")

        entries = doc.get("entry", [])
        lines = text.splitlines(keepends=True)
        entry_starts = [idx for idx, line in enumerate(lines) if line.strip() == "[[entry]]"]
        if len(entry_starts) != len(entries):
            raise ValueError(f"{path}: [[entry]] header count {len(entry_starts)} != parsed {len(entries)}")

        dirty = False
        for idx, entry in enumerate(entries):
            total_entries += 1
            rva = entry["rva"]
            length = entry["length"]
            mask_hex = entry.get("mask")
            for k_lo, k_hi in k32_ranges:
                if rva < k_hi and k_lo < rva + length:
                    raise ValueError(f"{path}:{entry['name']}: overlaps KERNEL32 IAT override at 0x{k_lo:x}")
            clean_slice = bytes(clean_img[rva : rva + length])
            post_slice = bytes(sim_img[rva : rva + length])
            clean_hash = _masked_sha256(clean_img, rva, length, mask_hex)
            post_hash = _masked_sha256(sim_img, rva, length, mask_hex)
            overlaps = clean_slice != post_slice

            cur_hash = entry["sha256"]
            if cur_hash not in (clean_hash, post_hash):
                raise ValueError(
                    f"{path}:{entry['name']}: current sha256 {cur_hash} matches neither clean ({clean_hash}) nor post ({post_hash})"
                )
            if overlaps:
                overlapping_entries += 1
                if cur_hash != post_hash:
                    block_start = entry_starts[idx]
                    block_end = entry_starts[idx + 1] if idx + 1 < len(entry_starts) else len(lines)
                    replaced = False
                    for li in range(block_start + 1, block_end):
                        m = sha_line_re.match(lines[li])
                        if m:
                            if m.group(2) != cur_hash:
                                raise ValueError(f"{path}:{entry['name']}: line {li + 1} sha256 mismatch")
                            lines[li] = f"{m.group(1)}{post_hash}{m.group(3)}"
                            replaced = True
                            break
                    if not replaced:
                        raise ValueError(f"{path}:{entry['name']}: failed to locate sha256 line")
                    updated_entries += 1
                    dirty = True
                else:
                    overlapping_unchanged += 1
            elif cur_hash != post_hash:
                raise ValueError(f"{path}:{entry['name']}: non-overlapping entry hash differs from post_hash")

        if dirty:
            with open(path, "w", encoding="utf-8", newline="") as f:
                f.write("".join(lines))
            files_modified += 1

    if overlapping_entries != 31:
        raise ValueError(f"expected 31 overlapping manifest entries, found {overlapping_entries}")

    for path in toml_files:
        doc = tomllib.loads(path.read_text(encoding="utf-8"))
        assert doc["image"]["key"] == EXPECTED_MANIFEST_IMAGE_KEY
        assert doc["image"]["sha256"] == EXPECTED_MANIFEST_IMAGE_SHA256
        assert doc["build"]["size_of_image"] == EXPECTED_SIZE_OF_IMAGE
        for entry in doc.get("entry", []):
            want = _masked_sha256(sim_img, entry["rva"], entry["length"], entry.get("mask"))
            assert entry["sha256"] == want, f"{path}:{entry['name']}: post-write sha256 mismatch"

    print(
        f"MANIFEST UPDATE OK: dir={root} total={total_entries} overlapping={overlapping_entries} "
        f"updated={updated_entries} overlapping_unchanged={overlapping_unchanged} "
        f"untouched={total_entries - overlapping_entries} files_modified={files_modified}"
    )


def verify_model(
    model: dict,
    clean_pe: PEImage,
    patch_pe: PEImage,
    out_path: str | None = None,
    sim_img: bytearray | None = None,
) -> None:
    meta = model["_meta"]
    assert model["excludedSiteCount"] == 0, "excludedSiteCount must be 0"
    assert model["expectedExtendedSizeOfImage"] == 0x03E2F000
    assert model["overlaySectionRva"] == 0x03E27000
    assert model["overlaySectionSize"] == 0x00008000
    assert model["iatBaseRva"] == 0x03E29000
    assert model["auxDataBaseRva"] == 0x03E2C000
    assert model["caveBaseRva"] == 0x03E2D000
    assert len(model["cleanBytes"]) == len(model["patchBytes"])

    # 1. Verify hard exclusion invariant across all tables.
    tslots = model["thunkSlots"]
    ords = [o for o, _, _ in tslots]
    assert len(tslots) == 463, f"expected 463 thunkSlots, found {len(tslots)}"
    assert ords == sorted(set(ords)), "thunkSlots ordinals not strictly sorted unique"
    assert not (set(ords) & EXCLUDED_ORDINALS), "excluded ordinal in thunkSlots"

    iat_offs = sorted(iat_off for _, iat_off, _ in tslots)
    for a, b in zip(iat_offs, iat_offs[1:]):
        assert a + 8 <= b, f"overlapping IAT offsets 0x{a:x} and 0x{b:x}"
    for _, iat_off, thunk_off in tslots:
        assert 0x1000 <= iat_off < 0x1FF0 and (iat_off % 8) == 0
        if thunk_off != NO_THUNK_SLOT:
            assert 0x1FF0 <= thunk_off <= 0x3000 - 6
    thunk_offs = sorted(th for _, _, th in tslots if th != NO_THUNK_SLOT)
    for a, b in zip(thunk_offs, thunk_offs[1:]):
        assert a + 6 <= b, f"overlapping thunk offsets 0x{a:x} and 0x{b:x}"

    k32_ords = {o for _, o, _ in model["kernel32Overrides"]}
    assert not (k32_ords & EXCLUDED_ORDINALS), "excluded ordinal in kernel32Overrides"

    for ex_lo, ex_hi in EXCLUDED_CAVE_WIPED_RANGES:
        assert all(b == 0xCC for b in model["caveBytes"][ex_lo:ex_hi]), (
            f"excluded cave range [0x{ex_lo:x}, 0x{ex_hi:x}) not wiped with 0xCC"
        )
    for str_off, str_bytes in PRESERVED_CAVE_STRINGS:
        assert model["caveBytes"][str_off : str_off + len(str_bytes)] == str_bytes, (
            f"preserved cave string at 0x{str_off:x} corrupted"
        )

    for disp_off, _next_off, tgt_rva in model["caveRelocs"]:
        for ex_lo, ex_hi in EXCLUDED_CAVE_WIPED_RANGES:
            assert not (ex_lo <= disp_off < ex_hi), f"caveReloc inside excluded range: 0x{disp_off:x}"
        assert tgt_rva < clean_pe.size_of_image, f"caveReloc target out of clean image: 0x{tgt_rva:x}"

    # 2. Verify strictly sorted, non-overlapping BytePatchEntry and PtrSlotPatch tables, and no excluded RVAs.
    bp = model["bytePatches"]
    trels = model["textRelocs"]
    excluded_all_text = meta["excludedTextRanges"] + meta["skippedTextRanges"]
    for i, (rva, blob_off, length, rstart, rcount, sec_kind) in enumerate(bp):
        assert length >= 1
        assert blob_off + length <= len(model["cleanBytes"])
        if i > 0:
            prev_rva, _, prev_len, _, _, _ = bp[i - 1]
            assert prev_rva + prev_len <= rva, f"overlapping BytePatchEntries at 0x{prev_rva:x} and 0x{rva:x}"
        if sec_kind == 0:
            for ex_lo, ex_hi in excluded_all_text:
                assert not (rva < ex_hi and ex_lo < rva + length), (
                    f"BytePatchEntry [0x{rva:x}, 0x{rva + length:x}) overlaps excluded/skipped [0x{ex_lo:x}, 0x{ex_hi:x})"
                )
        for j in range(rcount):
            off_in_patch, kind, next_rva, tidx = trels[rstart + j]
            assert off_in_patch + 4 <= length
            if kind == RELOC_RIP32_TO_COMPAT_IAT:
                assert 0 <= tidx < len(tslots)
            elif kind == RELOC_RIP32_TO_THUNK_SLOT:
                assert 0 <= tidx < len(tslots)
                assert tslots[tidx][2] != NO_THUNK_SLOT, f"Rip32ToThunkSlot targets slot without thunk: ord #{tslots[tidx][0]}"
            else:
                assert 0 <= tidx < len(model["caveBytes"])
                for ex_lo, ex_hi in EXCLUDED_CAVE_WIPED_RANGES:
                    assert not (ex_lo <= tidx < ex_hi), f"text reloc targets excluded cave offset 0x{tidx:x}"
                if kind == RELOC_IMAGEREL32_TO_CAVE:
                    assert next_rva == 0

    ps = model["ptrSlotPatches"]
    for i, (slot_rva, orig_rva, slot_idx, sec_kind) in enumerate(ps):
        assert slot_rva % 8 == 0
        assert 0 <= slot_idx < len(tslots)
        assert tslots[slot_idx][2] != NO_THUNK_SLOT, f"PtrSlotPatch 0x{slot_rva:x} targets slot without thunk: ord #{tslots[slot_idx][0]}"
        assert slot_rva not in meta["excludedDataSlots"], f"excluded .data slot 0x{slot_rva:x} emitted"
        for ex_lo, ex_hi in meta["excludedRdataRanges"]:
            assert not (slot_rva < ex_hi and ex_lo < slot_rva + 8), (
                f"PtrSlotPatch 0x{slot_rva:x} overlaps excluded .rdata string [0x{ex_lo:x}, 0x{ex_hi:x})"
            )
        if i > 0:
            assert ps[i - 1][0] < slot_rva, f"PtrSlotPatches not strictly sorted at 0x{slot_rva:x}"
    for iat_rva, _ord_val, _name in model["kernel32Overrides"]:
        for ex_lo, ex_hi in meta["excludedRdataRanges"]:
            assert not (iat_rva < ex_hi and ex_lo < iat_rva + 8), (
                f"Kernel32IatOverride 0x{iat_rva:x} overlaps excluded .rdata string [0x{ex_lo:x}, 0x{ex_hi:x})"
            )

    # 3. Direct extended in-image .olovl simulation [0..0x03e2f000) with exact reference PE parity.
    ov_rva = model["overlaySectionRva"]
    ov_size = model["overlaySectionSize"]
    iat_base = model["iatBaseRva"]
    aux_base = model["auxDataBaseRva"]
    cave_base = model["caveBaseRva"]
    if sim_img is None:
        _, sim_img = simulate_patched_image(model, clean_pe)

    # 4. Assert 100% bit-for-bit parity against the reference patched PE directly on sim_img.
    assert all(b == 0 for b in sim_img[ov_rva : iat_base + 0x1000]), "gap and IAT section header must remain zero"
    assert all(b == 0 for b in sim_img[aux_base : cave_base]), "aux_data must remain all zero"

    for ord_val, _iat_off, thunk_off in tslots:
        if thunk_off != NO_THUNK_SLOT:
            sim_thunk = bytes(sim_img[iat_base + thunk_off : iat_base + thunk_off + 6])
            orig_thunk = patch_pe.read_rva(iat_base + thunk_off, 6)
            assert sim_thunk == orig_thunk, (
                f"thunk mismatch for ord #{ord_val} at +0x{thunk_off:x}: "
                f"sim={sim_thunk.hex()} orig={orig_thunk.hex()}"
            )

    ord_to_iat_slot = meta["ordToIatSlot"]
    ord_to_thunks = meta["ordToThunks"]
    for ex_ord in sorted(EXCLUDED_ORDINALS):
        ex_iat = ord_to_iat_slot[ex_ord]
        assert struct.unpack_from("<Q", sim_img, ex_iat)[0] == 0, (
            f"excluded ord #{ex_ord} IAT slot 0x{ex_iat:x} is non-zero"
        )
        for ex_th in ord_to_thunks.get(ex_ord, ()):
            assert bytes(sim_img[ex_th : ex_th + 6]) == b"\xCC" * 6, (
                f"excluded ord #{ex_ord} thunk 0x{ex_th:x} is not 0xCC"
            )

    orig_cave = patch_pe.read_rva(cave_base, len(model["caveBytes"]))
    excluded_mask = bytearray(len(model["caveBytes"]))
    for ex_lo, ex_hi in EXCLUDED_CAVE_WIPED_RANGES:
        excluded_mask[ex_lo:ex_hi] = b"\x01" * (ex_hi - ex_lo)
    for b_idx in range(len(model["caveBytes"])):
        sim_b = sim_img[cave_base + b_idx]
        if excluded_mask[b_idx]:
            assert sim_b == 0xCC, f"excluded cave byte at +0x{b_idx:x} is 0x{sim_b:02x}, expected 0xCC"
        else:
            assert sim_b == orig_cave[b_idx], (
                f"cave parity mismatch at offset 0x{b_idx:x}: sim=0x{sim_b:02x} orig=0x{orig_cave[b_idx]:02x}"
            )
    assert all(b == 0xCC for b in sim_img[cave_base + len(model["caveBytes"]) : ov_rva + ov_size]), (
        "cave tail padding must be 0xCC"
    )

    for rva, _blob_off, length, _rstart, _rcount, _sk in bp:
        orig_chunk = patch_pe.read_rva(rva, length)
        sim_chunk = bytes(sim_img[rva : rva + length])
        assert sim_chunk == orig_chunk, f"exact BytePatchEntry parity mismatch at 0x{rva:x}+{length}"

    for run in meta["activeTextRuns"]:
        rva = run["rva_int"]
        length = run["len"]
        assert bytes(sim_img[rva : rva + length]) == patch_pe.read_rva(rva, length), (
            f"active .text run 0x{rva:x}+{length} not reproduced bit-for-bit"
        )

    lo_allow, hi_allow = ALLOWED_WIPED_CODECAVE_RANGE
    assert all(b == 0xCC for b in sim_img[lo_allow:hi_allow]), (
        f"allowlisted wiped codecave [0x{lo_allow:x}, 0x{hi_allow:x}) is not all 0xCC in sim_img"
    )

    for slot_rva, _orig_rva, slot_idx, _sk in ps:
        sim_qword = struct.unpack_from("<Q", sim_img, slot_rva)[0]
        orig_qword = struct.unpack_from("<Q", patch_pe.read_rva(slot_rva, 8), 0)[0]
        assert sim_qword == orig_qword, (
            f"exact PtrSlotPatch parity mismatch at 0x{slot_rva:x} for ord #{tslots[slot_idx][0]}: "
            f"sim=0x{sim_qword:x} orig=0x{orig_qword:x}"
        )

    clean_k32 = {
        slot_rva: name
        for slot_rva, kind, name in clean_pe.parse_imports().get("KERNEL32.dll", ())
        if kind == "name"
    }
    patch_d2r = {
        slot_rva: name
        for slot_rva, kind, name in patch_pe.parse_imports().get("D2RCore.dll", ())
        if kind == "name"
    }
    for iat_rva, _compat_ord, name in model["kernel32Overrides"]:
        assert clean_k32.get(iat_rva) == name, f"clean PE KERNEL32 IAT mismatch at 0x{iat_rva:x}"
        assert patch_d2r.get(iat_rva) == name, f"patch PE D2RCore IAT mismatch at 0x{iat_rva:x}"

    if out_path:
        assert os.path.isfile(out_path) and os.path.getsize(out_path) > 0, f"missing generated file {out_path}"
        parsed_disk = parse_olpatch(Path(out_path).read_bytes())
        expected_public = {k: model[k] for k in _MODEL_PUBLIC_KEYS}
        assert parsed_disk == expected_public, f"on-disk .olpatch round-trip mismatch for {out_path}"

    print(
        f"VERIFY OK: excludedSiteCount=0, thunkSlots={len(tslots)} (thunks={meta['inScopeThunks']}), "
        f"extendedSizeOfImage=0x{model['expectedExtendedSizeOfImage']:08x}, "
        f"olovl=0x{ov_rva:08x}+0x{ov_size:x}, "
        f"caveSize=0x{len(model['caveBytes']):x} ({len(model['caveBytes'])} B), "
        f"caveRelocs={len(model['caveRelocs'])}, "
        f"activeCaveEntries={meta['activeCaveEntries']}, "
        f"bytePatches={len(bp)} (text={meta['mergedTextEntries']} from {meta['activeTextRunsRaw']} runs, "
        f"data={meta['dataByteEntries']}), "
        f"byteBlobSize={len(model['cleanBytes'])}, "
        f"textRelocs={len(trels)}, "
        f"ptrSlotPatches={len(ps)} (rdata={meta['rdataPtrSlots']}, data={meta['dataPtrSlots']}), "
        f"kernel32Overrides={len(model['kernel32Overrides'])}, "
        f"parity=BIT_EXACT"
    )


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Generate or inspect clean91923 .olpatch v1 binary patch tables.")
    ap.add_argument("--inspect", default="", help="Verify and print summary for an existing .olpatch file")
    ap.add_argument("--catalog", default="", help="Path to patch-catalog.json")
    ap.add_argument("--clean-pe", default="", help="Path to d2r-91923-clean.exe")
    ap.add_argument("--patch-pe", default="", help="Path to reference patched PE")
    ap.add_argument("--out", default="", help="Output path for .olpatch binary file")
    ap.add_argument("--compat-table", default="", help="Optional path to olp_compat_table.gen.cpp")
    ap.add_argument(
        "--update-manifest-dir",
        default="",
        help="Optional owner-manifests directory to update overlapping entry sha256 values to post-patch hashes",
    )
    ap.add_argument("--verify", action="store_true", help="Run full offline verification and simulation")
    args = ap.parse_args(argv)

    if args.inspect:
        if any((args.catalog, args.clean_pe, args.patch_pe, args.out, args.update_manifest_dir)):
            ap.error("--inspect cannot be combined with generation arguments")
        inspect_path = Path(args.inspect)
        blob = inspect_path.read_bytes()
        parsed = parse_olpatch(blob)
        print(f"OLPATCH OK: path={inspect_path} {format_olpatch_summary(blob, parsed)}")
        return 0

    if not (args.catalog and args.clean_pe and args.patch_pe):
        ap.error("--catalog, --clean-pe, and --patch-pe are required unless --inspect is provided")
    if not args.out and not args.update_manifest_dir:
        ap.error("--out is required unless --update-manifest-dir is provided")

    with open(args.catalog, "r", encoding="utf-8") as f:
        catalog = json.load(f)

    compat_table_path = args.compat_table or catalog.get("meta", {}).get("compat_table_source", "")
    clean_pe = PEImage(args.clean_pe)
    patch_pe = PEImage(args.patch_pe)

    model = build_table_model(catalog, clean_pe, patch_pe, compat_table_path)

    out_path = None
    if args.out:
        blob = serialize_olpatch(model)
        parsed = parse_olpatch(blob)
        expected_public = {k: model[k] for k in _MODEL_PUBLIC_KEYS}
        if parsed != expected_public:
            raise ValueError(".olpatch round-trip verification failed")
        out_path = Path(args.out)
        write_olpatch_file(out_path, blob)
        print(f"Generated {out_path}: {format_olpatch_summary(blob, model)}")

    clean_img = None
    sim_img = None
    if args.update_manifest_dir or args.verify:
        clean_img, sim_img = simulate_patched_image(model, clean_pe)

    if args.update_manifest_dir:
        update_manifest_dir(args.update_manifest_dir, model, clean_img, sim_img)

    if args.verify:
        verify_model(model, clean_pe, patch_pe, str(out_path) if out_path else None, sim_img=sim_img)
    return 0


if __name__ == "__main__":
    sys.exit(main())
