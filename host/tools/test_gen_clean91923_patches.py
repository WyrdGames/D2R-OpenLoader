#!/usr/bin/env python3

import contextlib
import hashlib
import importlib
import io
import os
import re
import stat
import struct
import sys
import tempfile
import unittest
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import gen_clean91923_patches as mod


def _rehash_olpatch(buf: bytearray) -> bytes:
    digest = hashlib.sha256(bytes(buf[:88]) + bytes(buf[120:])).digest()
    buf[88:120] = digest
    return bytes(buf)


def _patch_header_u32(blob: bytes, offset: int, value: int, *, rehash: bool = True) -> bytes:
    buf = bytearray(blob)
    struct.pack_into("<I", buf, offset, value)
    return _rehash_olpatch(buf) if rehash else bytes(buf)


def _pack_raw_olpatch(model: dict) -> bytes:
    payload = bytearray()
    for ord_val, iat_off, thunk_off in model["thunkSlots"]:
        payload.extend(struct.pack("<HHHH", ord_val, iat_off, thunk_off, 0))
    cave_bytes = bytes(model["caveBytes"])
    payload.extend(cave_bytes)
    for disp_off, next_off, tgt_rva in model["caveRelocs"]:
        payload.extend(struct.pack("<HHI", disp_off, next_off, tgt_rva))
    for rva, blob_off, length, reloc_start, reloc_count, sec_kind in model["bytePatches"]:
        payload.extend(struct.pack("<IIHHHBB", rva, blob_off, length, reloc_start, reloc_count, sec_kind, 0))
    clean_bytes = bytes(model["cleanBytes"])
    patch_bytes = bytes(model["patchBytes"])
    payload.extend(clean_bytes)
    payload.extend(patch_bytes)
    for off_in_patch, kind, next_rva, target_index in model["textRelocs"]:
        payload.extend(struct.pack("<HBBII", off_in_patch, kind, 0, next_rva, target_index))
    for slot_rva, orig_rva, slot_index, sec_kind in model["ptrSlotPatches"]:
        payload.extend(struct.pack("<IIHBB", slot_rva, orig_rva, slot_index, sec_kind, 0))
    for iat_rva, compat_ord, name in model["kernel32Overrides"]:
        name_bytes = name.encode("latin1")
        payload.extend(struct.pack("<IHH", iat_rva, compat_ord, len(name_bytes)))
        payload.extend(name_bytes)
    header_prefix = struct.pack(
        "<4s21I",
        mod.OLPATCH_MAGIC,
        mod.OLPATCH_VERSION,
        0,
        mod.OLPATCH_HEADER_SIZE,
        model["expectedTimeDateStamp"],
        model["expectedSizeOfImage"],
        model["expectedExtendedSizeOfImage"],
        model["overlaySectionRva"],
        model["overlaySectionSize"],
        model["iatBaseRva"],
        model["auxDataBaseRva"],
        model["caveBaseRva"],
        model["excludedSiteCount"],
        len(model["thunkSlots"]),
        len(cave_bytes),
        len(model["caveRelocs"]),
        len(model["bytePatches"]),
        len(clean_bytes),
        len(model["textRelocs"]),
        len(model["ptrSlotPatches"]),
        len(model["kernel32Overrides"]),
        0,
    )
    digest = hashlib.sha256(header_prefix + payload).digest()
    return header_prefix + digest + bytes(payload)


def _empty_model() -> dict:
    return {
        "expectedTimeDateStamp": 1,
        "expectedSizeOfImage": 2,
        "expectedExtendedSizeOfImage": 3,
        "overlaySectionRva": 4,
        "overlaySectionSize": 5,
        "iatBaseRva": 6,
        "auxDataBaseRva": 7,
        "caveBaseRva": 8,
        "excludedSiteCount": 0,
        "thunkSlots": [],
        "caveBytes": b"",
        "caveRelocs": [],
        "cleanBytes": b"",
        "patchBytes": b"",
        "bytePatches": [],
        "textRelocs": [],
        "ptrSlotPatches": [],
        "kernel32Overrides": [],
    }


def _sample_model() -> dict:
    return {
        "expectedTimeDateStamp": mod.EXPECTED_TIME_DATE_STAMP,
        "expectedSizeOfImage": mod.EXPECTED_SIZE_OF_IMAGE,
        "expectedExtendedSizeOfImage": mod.EXPECTED_EXTENDED_SIZE_OF_IMAGE,
        "overlaySectionRva": mod.OVERLAY_SECTION_RVA,
        "overlaySectionSize": mod.OVERLAY_SECTION_SIZE,
        "iatBaseRva": mod.IAT_BASE_RVA,
        "auxDataBaseRva": mod.AUX_DATA_BASE_RVA,
        "caveBaseRva": mod.CAVE_BASE_RVA,
        "excludedSiteCount": 0,
        "thunkSlots": [
            (10, 0x1000, 0x1FF0),
            (25, 0x1008, mod.NO_THUNK_SLOT),
            (2041, 0x1010, 0x1FF6),
        ],
        "caveBytes": bytes([0xE9, 0, 0, 0, 0, 0x90, 0xC3, 0xCC, 0x48, 0x8B, 0x05, 0, 0, 0, 0, 0xC3]),
        "caveRelocs": [
            (1, 5, 0x00012340),
            (11, 15, 0x01A00010),
        ],
        "cleanBytes": b"\x48\x89\x5C\x24\x08\xE8\x11\x22\x33\x44\x90\x90\x41\x42\x43\x44\x01\x02",
        "patchBytes": b"\x48\x8B\x05\x00\x00\x00\x00\xE8\x00\x00\x00\x00\x00\x00\x00\x00\x03\x04",
        "bytePatches": [
            (0x00010000, 0, 12, 0, 2, 0),
            (0x00020000, 12, 4, 2, 1, 0),
            (0x02100000, 16, 2, 0, 0, 1),
        ],
        "textRelocs": [
            (3, mod.RELOC_RIP32_TO_COMPAT_IAT, 0x00010007, 1),
            (8, mod.RELOC_RIP32_TO_THUNK_SLOT, 0x0001000C, 0),
            (0, mod.RELOC_IMAGEREL32_TO_CAVE, 0, 8),
        ],
        "ptrSlotPatches": [
            (0x01800100, 0x00040000, 0, 0),
            (0x02200200, 0, 2, 1),
        ],
        "kernel32Overrides": [
            (0x01700010, 2073, "GetCommandLineA"),
            (0x01700018, 2109, "GetModuleFileNameW"),
        ],
    }


class TestOlpatchFormat(unittest.TestCase):
    def test_round_trip_all_seven_sections(self) -> None:
        model = _sample_model()
        blob = mod.serialize_olpatch(model)

        expected_size = (
            mod.OLPATCH_HEADER_SIZE
            + len(model["thunkSlots"]) * 8
            + len(model["caveBytes"])
            + len(model["caveRelocs"]) * 8
            + len(model["bytePatches"]) * 16
            + len(model["cleanBytes"])
            + len(model["patchBytes"])
            + len(model["textRelocs"]) * 12
            + len(model["ptrSlotPatches"]) * 12
            + sum(8 + len(name) for _rva, _ord, name in model["kernel32Overrides"])
        )
        self.assertEqual(len(blob), expected_size)
        self.assertEqual(blob[:4], b"OLPT")
        self.assertEqual(struct.unpack_from("<III", blob, 4), (1, 0, 120))
        self.assertEqual(blob[88:120], hashlib.sha256(blob[:88] + blob[120:]).digest())

        parsed = mod.parse_olpatch(blob)
        self.assertEqual(parsed, model)

        summary = mod.format_olpatch_summary(blob, parsed)
        self.assertIn(f"bytes={len(blob)}", summary)
        self.assertIn(f"sha256={hashlib.sha256(blob).hexdigest()}", summary)
        self.assertIn("thunkSlots=3", summary)
        self.assertIn("caveBytes=16", summary)
        self.assertIn("caveRelocs=2", summary)
        self.assertIn("bytePatches=3", summary)
        self.assertIn("byteBlobSize=18", summary)
        self.assertIn("textRelocs=3", summary)
        self.assertIn("ptrSlotPatches=2", summary)
        self.assertIn("kernel32Overrides=2", summary)

    def test_round_trip_rip32_to_cave_and_empty_tables(self) -> None:
        model = _sample_model()
        model["textRelocs"] = [
            (3, mod.RELOC_RIP32_TO_CAVE, 0x00010007, 4),
            (8, mod.RELOC_RIP32_TO_THUNK_SLOT, 0x0001000C, 0),
            (0, mod.RELOC_IMAGEREL32_TO_CAVE, 0, 8),
        ]
        self.assertEqual(mod.parse_olpatch(mod.serialize_olpatch(model)), model)

        empty = {
            "expectedTimeDateStamp": 1,
            "expectedSizeOfImage": 2,
            "expectedExtendedSizeOfImage": 3,
            "overlaySectionRva": 4,
            "overlaySectionSize": 5,
            "iatBaseRva": 6,
            "auxDataBaseRva": 7,
            "caveBaseRva": 8,
            "excludedSiteCount": 0,
            "thunkSlots": [],
            "caveBytes": b"",
            "caveRelocs": [],
            "cleanBytes": b"",
            "patchBytes": b"",
            "bytePatches": [],
            "textRelocs": [],
            "ptrSlotPatches": [],
            "kernel32Overrides": [],
        }
        blob = mod.serialize_olpatch(empty)
        self.assertEqual(len(blob), mod.OLPATCH_HEADER_SIZE)
        self.assertEqual(mod.parse_olpatch(blob), empty)

    def test_inspect_cli_and_file_permissions(self) -> None:
        model = _sample_model()
        blob = mod.serialize_olpatch(model)
        with tempfile.TemporaryDirectory() as tmpdir:
            path = Path(tmpdir) / "sample.olpatch"
            mod.write_olpatch_file(path, blob)
            if os.name == "posix":
                self.assertEqual(stat.S_IMODE(path.stat().st_mode), 0o600)
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                rc = mod.main(["--inspect", str(path)])
            self.assertEqual(rc, 0)
            text = out.getvalue()
            self.assertIn("OLPATCH OK:", text)
            self.assertIn(hashlib.sha256(blob).hexdigest(), text)
            self.assertIn("kernel32Overrides=2", text)

    def test_bad_magic(self) -> None:
        blob = mod.serialize_olpatch(_sample_model())
        buf = bytearray(blob)
        buf[:4] = b"NOPE"
        with self.assertRaisesRegex(ValueError, "magic"):
            mod.parse_olpatch(_rehash_olpatch(buf))

    def test_bad_version(self) -> None:
        blob = mod.serialize_olpatch(_sample_model())
        for bad_ver in (0, 2, 99):
            with self.assertRaisesRegex(ValueError, "version"):
                mod.parse_olpatch(_patch_header_u32(blob, 0x04, bad_ver))

    def test_nonzero_flags_header_size_excluded_and_reserved(self) -> None:
        blob = mod.serialize_olpatch(_sample_model())
        with self.assertRaisesRegex(ValueError, "flags"):
            mod.parse_olpatch(_patch_header_u32(blob, 0x08, 1))
        with self.assertRaisesRegex(ValueError, "headerSize"):
            mod.parse_olpatch(_patch_header_u32(blob, 0x0C, 124))
        with self.assertRaisesRegex(ValueError, "excludedSiteCount"):
            mod.parse_olpatch(_patch_header_u32(blob, 0x30, 1))
        with self.assertRaisesRegex(ValueError, "reserved"):
            mod.parse_olpatch(_patch_header_u32(blob, 0x54, 1))

        bad_model = _sample_model()
        bad_model["excludedSiteCount"] = 1
        with self.assertRaisesRegex(ValueError, "excludedSiteCount"):
            mod.serialize_olpatch(bad_model)

    def test_nonzero_record_reserved_fields(self) -> None:
        model = _sample_model()
        blob = mod.serialize_olpatch(model)
        # Thunk slot 0 reserved uint16 at 120 + 6.
        buf = bytearray(blob)
        struct.pack_into("<H", buf, 120 + 6, 1)
        with self.assertRaisesRegex(ValueError, "thunkSlot"):
            mod.parse_olpatch(_rehash_olpatch(buf))

        # BytePatch 0 reserved uint8.
        bp_off = 120 + len(model["thunkSlots"]) * 8 + len(model["caveBytes"]) + len(model["caveRelocs"]) * 8
        buf = bytearray(blob)
        buf[bp_off + 15] = 1
        with self.assertRaisesRegex(ValueError, "bytePatch"):
            mod.parse_olpatch(_rehash_olpatch(buf))

        # TextReloc 0 reserved uint8.
        tr_off = bp_off + len(model["bytePatches"]) * 16 + len(model["cleanBytes"]) * 2
        buf = bytearray(blob)
        buf[tr_off + 3] = 1
        with self.assertRaisesRegex(ValueError, "textReloc"):
            mod.parse_olpatch(_rehash_olpatch(buf))

        # PtrSlotPatch 0 reserved uint8.
        ps_off = tr_off + len(model["textRelocs"]) * 12
        buf = bytearray(blob)
        buf[ps_off + 11] = 1
        with self.assertRaisesRegex(ValueError, "ptrSlotPatch"):
            mod.parse_olpatch(_rehash_olpatch(buf))

    def test_section_at_rva_helper(self) -> None:
        pe = mod.PEImage.__new__(mod.PEImage)
        pe.path = "synthetic.exe"
        pe.sec_list = [
            {"name": ".iat", "vrva": mod.IAT_BASE_RVA, "vsz": 0x3000, "rptr": 0, "rsz": 0, "chars": 0},
            {"name": ".aux", "vrva": mod.AUX_DATA_BASE_RVA, "vsz": 0x1000, "rptr": 0, "rsz": 0, "chars": 0},
            {"name": ".cave", "vrva": mod.CAVE_BASE_RVA, "vsz": 0x10A7, "rptr": 0, "rsz": 0, "chars": 0},
        ]
        self.assertEqual(pe.section_at_rva(mod.IAT_BASE_RVA)["vsz"], 0x3000)
        self.assertEqual(pe.section_at_rva(mod.AUX_DATA_BASE_RVA)["vsz"], 0x1000)
        self.assertEqual(pe.section_at_rva(mod.CAVE_BASE_RVA)["vsz"], 0x10A7)
        with self.assertRaisesRegex(ValueError, "no section starting at RVA"):
            pe.section_at_rva(0x00001000)

    def test_one_bit_flip_anywhere_fails_sha256(self) -> None:
        blob = mod.serialize_olpatch(_sample_model())
        for offset in (0x10, 88, 119, 120, len(blob) - 1):
            buf = bytearray(blob)
            buf[offset] ^= 0x01
            with self.assertRaisesRegex(ValueError, "contentSha256"):
                mod.parse_olpatch(bytes(buf))

    def test_truncated_header(self) -> None:
        blob = mod.serialize_olpatch(_sample_model())
        for cut in (0, 4, 88, 119):
            with self.assertRaisesRegex(ValueError, "truncated"):
                mod.parse_olpatch(blob[:cut])

    def test_truncated_sections(self) -> None:
        blob = mod.serialize_olpatch(_sample_model())
        for cut in (120, 130, 200, len(blob) - 1):
            with self.assertRaisesRegex(ValueError, "truncated"):
                mod.parse_olpatch(_rehash_olpatch(bytearray(blob[:cut])))
            with self.assertRaisesRegex(ValueError, "contentSha256"):
                mod.parse_olpatch(blob[:cut])

    def test_trailing_byte(self) -> None:
        blob = mod.serialize_olpatch(_sample_model())
        with self.assertRaisesRegex(ValueError, "trailing"):
            mod.parse_olpatch(_rehash_olpatch(bytearray(blob + b"\x00")))
        with self.assertRaisesRegex(ValueError, "contentSha256"):
            mod.parse_olpatch(blob + b"\x00")

    def test_huge_count_overflow(self) -> None:
        blob = mod.serialize_olpatch(_sample_model())
        for off in (0x34, 0x38, 0x3C, 0x40, 0x44, 0x48, 0x4C):
            with self.assertRaisesRegex(ValueError, "overflow|truncated"):
                mod.parse_olpatch(_patch_header_u32(blob, off, 0xFFFFFFFF))
        with self.assertRaisesRegex(ValueError, "kernel32OverrideCount"):
            mod.parse_olpatch(_patch_header_u32(blob, 0x50, mod.OLPATCH_MAX_K32_OVERRIDES + 1))

    def test_invalid_k32_names_serialize_and_parse(self) -> None:
        bad_names = ["", "A" * 256, "Bad\x00Name", "Bad Name", "Bad\x7fName", "Bad\u00e9"]
        for bad_name in bad_names:
            m = _sample_model()
            m["kernel32Overrides"] = [(0x01700010, 2073, bad_name)]
            with self.assertRaises(ValueError):
                mod.serialize_olpatch(m)

        base_model = _sample_model()
        base_model["kernel32Overrides"] = [(0x01700010, 2073, "ValidName")]
        valid_blob = mod.serialize_olpatch(base_model)
        k32_hdr_off = len(valid_blob) - (8 + len("ValidName"))

        # Wire-forged empty name (nameLen=0).
        empty_buf = bytearray(valid_blob[:k32_hdr_off])
        empty_buf.extend(struct.pack("<IHH", 0x01700010, 2073, 0))
        with self.assertRaisesRegex(ValueError, "nameLen"):
            mod.parse_olpatch(_rehash_olpatch(empty_buf))

        # Wire-forged overlong name (nameLen=256).
        long_buf = bytearray(valid_blob[:k32_hdr_off])
        long_buf.extend(struct.pack("<IHH", 0x01700010, 2073, 256))
        long_buf.extend(b"A" * 256)
        with self.assertRaisesRegex(ValueError, "nameLen"):
            mod.parse_olpatch(_rehash_olpatch(long_buf))

        # Wire-forged NUL, space, DEL, and non-ASCII bytes inside name.
        for bad_wire in (b"Foo\x00Bar", b"Foo Bar", b"Foo\x7fBar", b"Foo\x80Bar"):
            buf = bytearray(valid_blob[:k32_hdr_off])
            buf.extend(struct.pack("<IHH", 0x01700010, 2073, len(bad_wire)))
            buf.extend(bad_wire)
            with self.assertRaisesRegex(ValueError, "name byte"):
                mod.parse_olpatch(_rehash_olpatch(buf))

    def _assert_both_reject(self, bad_model: dict, pattern: str) -> None:
        with self.assertRaisesRegex(ValueError, pattern):
            mod.serialize_olpatch(bad_model)
        with self.assertRaisesRegex(ValueError, pattern):
            mod.parse_olpatch(_pack_raw_olpatch(bad_model))

    def test_header_invariants_serialize_and_parse(self) -> None:
        self.assertEqual(_pack_raw_olpatch(_sample_model()), mod.serialize_olpatch(_sample_model()))

        m = _empty_model()
        m["expectedExtendedSizeOfImage"] = 0
        self._assert_both_reject(m, "expectedExtendedSizeOfImage")

        m = _empty_model()
        m["overlaySectionRva"] = 0xFFFFF000
        m["overlaySectionSize"] = 0x1000
        self._assert_both_reject(m, "overlaySection")

        m = _empty_model()
        m["overlaySectionRva"] = 0xFFFFF000
        m["overlaySectionSize"] = 0x0FFF
        self.assertEqual(mod.parse_olpatch(mod.serialize_olpatch(m)), m)

    def test_thunk_slot_invariants_serialize_and_parse(self) -> None:
        cases = (
            ([(0, 0x1000, 0x1FF0)], "zero ordinal"),
            ([(10, 0x1000, 0x1FF0), (10, 0x1008, 0x1FF6)], "strictly increasing"),
            ([(25, 0x1000, 0x1FF0), (10, 0x1008, 0x1FF6)], "strictly increasing"),
            ([(10, 0x0FF8, 0x1FF0)], "iatOffset"),
            ([(10, 0x3000, 0x1FF0)], "iatOffset"),
            ([(10, 0x1004, 0x1FF0)], "iatOffset"),
            ([(10, 0x1000, 0x0FFF)], "thunkOffset"),
            ([(10, 0x1000, 0x2FFB)], "thunkOffset"),
            ([(10, 0x1000, 0xFFFE)], "thunkOffset"),
        )
        for slots, pattern in cases:
            m = _empty_model()
            m["thunkSlots"] = slots
            self._assert_both_reject(m, pattern)

        ok = _empty_model()
        ok["thunkSlots"] = [(1, 0x1000, 0x1000), (2, 0x2FF8, 0x2FFA), (3, 0x2FF0, mod.NO_THUNK_SLOT)]
        self.assertEqual(mod.parse_olpatch(mod.serialize_olpatch(ok)), ok)

    def test_cave_reloc_invariants_serialize_and_parse(self) -> None:
        base = _sample_model()
        cave_len = len(base["caveBytes"])
        ext_soi = base["expectedExtendedSizeOfImage"]
        cases = (
            ([(cave_len - 3, cave_len, 0x1000)], "dispOffset"),
            ([(0, cave_len + 1, 0x1000)], "nextInsnOffset"),
            ([(0, 4, ext_soi)], "targetImageRva"),
            ([(0, 4, ext_soi + 0x100)], "targetImageRva"),
        )
        for relocs, pattern in cases:
            m = _sample_model()
            m["caveRelocs"] = relocs
            self._assert_both_reject(m, pattern)

        ok = _sample_model()
        ok["caveRelocs"] = [(cave_len - 4, cave_len, ext_soi - 1)]
        self.assertEqual(mod.parse_olpatch(mod.serialize_olpatch(ok)), ok)

    def test_byte_patch_invariants_serialize_and_parse(self) -> None:
        ext_soi = mod.EXPECTED_EXTENDED_SIZE_OF_IMAGE
        cases = (
            ([(0x00010000, 0, 0, 0, 0, 0)], "zero length"),
            ([(0x00010000, 0, 4, 0, 0, 2)], "sectionKind"),
            ([(ext_soi - 2, 0, 4, 0, 0, 0)], "exceeds image bounds"),
            ([(ext_soi, 0, 1, 0, 0, 0)], "exceeds image bounds"),
            ([(0x00010000, 16, 4, 0, 0, 0)], "byteBlobSize"),
            ([(0x00010000, 0, 4, 2, 2, 0)], "textRelocCount"),
        )
        for patches, pattern in cases:
            m = _sample_model()
            m["bytePatches"] = patches
            self._assert_both_reject(m, pattern)

        m = _sample_model()
        m["textRelocs"][0] = (9, mod.RELOC_RIP32_TO_COMPAT_IAT, 0x00010007, 1)
        self._assert_both_reject(m, "offsetInPatch")

        ok = _sample_model()
        ok["bytePatches"][2] = (ext_soi - 2, 16, 2, 0, 0, 1)
        self.assertEqual(mod.parse_olpatch(mod.serialize_olpatch(ok)), ok)

    def test_text_reloc_invariants_serialize_and_parse(self) -> None:
        ext_soi = mod.EXPECTED_EXTENDED_SIZE_OF_IMAGE
        cave_len = len(_sample_model()["caveBytes"])
        cases = (
            (0, (3, 4, 0x00010007, 0), "invalid kind"),
            (0, (3, mod.RELOC_RIP32_TO_COMPAT_IAT, 0x00010007, 3), "thunkSlotCount"),
            (0, (3, mod.RELOC_RIP32_TO_COMPAT_IAT, ext_soi + 1, 1), "nextInsnRva"),
            (1, (8, mod.RELOC_RIP32_TO_THUNK_SLOT, 0x0001000C, 3), "thunkSlotCount"),
            (1, (8, mod.RELOC_RIP32_TO_THUNK_SLOT, ext_soi + 1, 0), "nextInsnRva"),
            (1, (8, mod.RELOC_RIP32_TO_THUNK_SLOT, 0x0001000C, 1), "without thunk"),
            (0, (3, mod.RELOC_RIP32_TO_CAVE, 0x00010007, cave_len), "caveSize"),
            (0, (3, mod.RELOC_RIP32_TO_CAVE, ext_soi + 1, 0), "nextInsnRva"),
            (2, (0, mod.RELOC_IMAGEREL32_TO_CAVE, 0, cave_len), "caveSize"),
            (2, (0, mod.RELOC_IMAGEREL32_TO_CAVE, 1, 8), "nextInsnRva == 0"),
        )
        for idx, reloc, pattern in cases:
            m = _sample_model()
            m["textRelocs"][idx] = reloc
            self._assert_both_reject(m, pattern)

    def test_ptr_slot_patch_invariants_serialize_and_parse(self) -> None:
        ext_soi = mod.EXPECTED_EXTENDED_SIZE_OF_IMAGE
        cases = (
            ((0x01800100, 0x00040000, 0, 2), "sectionKind"),
            ((0x01800104, 0x00040000, 0, 0), "8-byte aligned"),
            ((ext_soi, 0x00040000, 0, 0), "exceeds image bounds"),
            ((0x01800100, 0x00040000, 3, 0), "thunkSlotCount"),
            ((0x01800100, 0x00040000, 1, 0), "without thunk"),
        )
        for entry, pattern in cases:
            m = _sample_model()
            m["ptrSlotPatches"] = [entry]
            self._assert_both_reject(m, pattern)

        m = _sample_model()
        m["expectedExtendedSizeOfImage"] = 0x03E2F004
        m["ptrSlotPatches"] = [(0x03E2F000, 0, 0, 0)]
        self._assert_both_reject(m, "exceeds image bounds")

        ok = _sample_model()
        ok["ptrSlotPatches"] = [(ext_soi - 8, 0, 0, 0)]
        self.assertEqual(mod.parse_olpatch(mod.serialize_olpatch(ok)), ok)

    def test_kernel32_override_invariants_serialize_and_parse(self) -> None:
        ext_soi = mod.EXPECTED_EXTENDED_SIZE_OF_IMAGE
        cases = (
            ([(0x01700014, 2073, "GetCommandLineA")], "8-byte aligned"),
            ([(ext_soi, 2073, "GetCommandLineA")], "exceeds image bounds"),
            ([(0x01700010, 0, "GetCommandLineA")], "zero compatOrdinal"),
            (
                [(0x01700000 + i * 8, 1 + i, f"Fn{i}") for i in range(mod.OLPATCH_MAX_K32_OVERRIDES + 1)],
                "kernel32OverrideCount",
            ),
        )
        for overrides, pattern in cases:
            m = _sample_model()
            m["kernel32Overrides"] = overrides
            self._assert_both_reject(m, pattern)

        m = _sample_model()
        m["expectedExtendedSizeOfImage"] = 0x03E2F004
        m["kernel32Overrides"] = [(0x03E2F000, 2073, "GetCommandLineA")]
        self._assert_both_reject(m, "exceeds image bounds")

        ok = _sample_model()
        ok["kernel32Overrides"] = [(ext_soi - 8, 2073, "GetCommandLineA")]
        self.assertEqual(mod.parse_olpatch(mod.serialize_olpatch(ok)), ok)

    def test_lazy_capstone_import(self) -> None:
        saved = {k: sys.modules[k] for k in list(sys.modules) if k == "capstone" or k.startswith("capstone.")}
        try:
            for k in list(saved):
                del sys.modules[k]
            sys.modules["capstone"] = None  # type: ignore[assignment]
            reloaded = importlib.reload(mod)
            blob = reloaded.serialize_olpatch(_sample_model())
            self.assertEqual(reloaded.parse_olpatch(blob), _sample_model())
        finally:
            sys.modules.pop("capstone", None)
            sys.modules.update(saved)
            importlib.reload(mod)

    def test_hygiene_zero_banned_identifiers_and_no_hex_blobs(self) -> None:
        banned = ("ma" + "ho", "koi" + "shi", "sei" + "ja")
        banned_re = re.compile("|".join(banned), re.IGNORECASE)
        hex_blob_re = re.compile(
            r"(?:0x[0-9A-Fa-f]{2}\s*,\s*){31,}0x[0-9A-Fa-f]{2}"
            r"|(?:\\x[0-9A-Fa-f]{2}){32,}"
            r"|(?<![0-9A-Fa-f])(?:[0-9A-Fa-f]{2}[ ,]+){31,}[0-9A-Fa-f]{2}(?![0-9A-Fa-f])"
            r"|(?<![0-9A-Fa-f])[0-9A-Fa-f]{256,}(?![0-9A-Fa-f])"
        )

        for filename in ("gen_clean91923_patches.py", "test_gen_clean91923_patches.py"):
            text = (TOOLS_DIR / filename).read_text(encoding="utf-8")
            self.assertIsNone(banned_re.search(text), f"banned identifier found in {filename}")
            self.assertIsNone(hex_blob_re.search(text), f"IMG-HEX-BLOB pattern found in {filename}")


if __name__ == "__main__":
    unittest.main()
