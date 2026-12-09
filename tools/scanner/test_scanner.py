"""Scanner tests on synthetic images only."""

import contextlib
import io
import json
import re
import struct
import sys
import tempfile
import tomllib
import unittest
from pathlib import Path

import crt
import scan
import synthetic as syn
import x64
import xref
from pe64 import Function, PeError, PeImage

PHYSICS = "synthetic\\physics.cpp"
UPDATE = "synthetic assert: frame > 0"
WIDE = "synthetic wide label"
SHARED = "synthetic shared source path"
ABSENT = "synthetic string that no image holds"
KEY = "synthetic-x64"
STRINGS = {"s_physics": PHYSICS, "s_update": UPDATE, "wide": (WIDE, "utf16le"), "shared": SHARED}


def digest(text, encoding="ascii"):
    return xref.text_hashes(text)[encoding]


def standard_functions(update_marker=1, physics_marker=2):
    return [
        syn.Func("update", [syn.PROLOGUE, syn.marker(update_marker), syn.lea(1, "s_update"), syn.lea(2, "shared"),
                            syn.call("physics"), syn.marker(7), syn.EPILOGUE]),
        syn.Func("physics", [syn.PROLOGUE, syn.marker(physics_marker), syn.lea(9, "s_physics"), syn.lea(1, "shared"),
                             syn.lea(8, "wide"), syn.marker(8), syn.EPILOGUE]),
    ]


def standard_image(**kwargs):
    functions = kwargs.pop("functions", None) or standard_functions()
    return syn.build_image(functions, STRINGS, **kwargs)


def shifted_image(**kwargs):
    """Same code as standard_image, moved so that every displacement differs."""
    functions = [syn.Func("inserted", [syn.PROLOGUE, syn.marker(99), syn.marker(98), syn.EPILOGUE]),
                 *standard_functions(**kwargs)]
    strings = {"padding": "synthetic string added by a patch", **STRINGS}
    return syn.build_image(functions, strings, timestamp=0x55667788, text_padding=0x40)


def function_of(built, name):
    return Function(built.rva[name], built.rva[name] + built.size[name])


def anchor(name, section, *texts, **kwargs):
    return scan.Anchor(name, section, tuple(digest(text) for text in texts), **kwargs)


def anchor_toml(anchors):
    lines = ["schema_version = 1"]
    for item in anchors:
        strings = ", ".join(f'"{value}"' for value in item.strings)
        lines += ["", "[[anchor]]", f'name = "{item.name}"', f'section = "{item.section}"', f"strings = [{strings}]"]
        for key in ("length", "mask", "sha256"):
            value = getattr(item, key)
            if value is not None:
                lines.append(f"{key} = {value}" if key == "length" else f'{key} = "{value}"')
    return "\n".join(lines) + "\n"


def run_cli(*argv):
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        try:
            code = scan.main([str(item) for item in argv])
        except SystemExit as exit_:
            code = exit_.code
    return code, out.getvalue(), err.getvalue()


class TempDirTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)

    def write(self, name, content):
        path = self.root / name
        path.write_bytes(content if isinstance(content, bytes) else content.encode())
        return path


class PeParsingTest(TempDirTest):
    def test_identity_sections_and_pdata_bounds(self):
        built = standard_image()
        image = PeImage.load(self.write("synthetic.exe", built.data))
        self.assertEqual(image.time_date_stamp, 0x11223344)
        self.assertEqual(image.image_base, syn.IMAGE_BASE)
        self.assertEqual(image.size_of_image, len(built.mapped))
        self.assertEqual(image.build_key, f"11223344_{len(built.mapped):08x}")
        self.assertEqual([s.name for s in image.sections], [".text", ".rdata", ".data", ".pdata", ".reloc"])
        self.assertEqual(image.functions, (function_of(built, "update"), function_of(built, "physics")))

    def test_function_lookup_is_exact_at_the_bounds(self):
        built = standard_image()
        image = PeImage(built.data)
        update = function_of(built, "update")
        self.assertEqual(image.function_containing(update.begin), update)
        self.assertEqual(image.function_containing(update.end - 1), update)
        self.assertIsNone(image.function_containing(update.end))
        self.assertIsNone(image.function_containing(update.begin - 1))

    def test_mapped_dump_layout_matches_the_file_layout(self):
        built = standard_image()
        on_disk, mapped = PeImage(built.data), PeImage(built.mapped, mapped=True)
        self.assertEqual(on_disk.functions, mapped.functions)
        self.assertEqual(xref.string_xrefs(on_disk), xref.string_xrefs(mapped))

    def test_chained_unwind_fragment_belongs_to_its_primary_function(self):
        functions = [
            syn.Func("primary", [syn.PROLOGUE, syn.marker(1), syn.marker(2), syn.EPILOGUE]),
            syn.Func("fragment", [syn.lea(1, "s_update"), syn.EPILOGUE], chained_to="primary"),
        ]
        built = syn.build_image(functions, {"s_update": UPDATE})
        image = PeImage(built.data)
        primary = function_of(built, "primary")
        self.assertEqual(image.functions, (primary,))
        self.assertEqual(xref.string_xrefs(image)[digest(UPDATE)], {primary})

    def test_endless_unwind_chain_is_refused(self):
        built = syn.build_image([syn.Func("loop", [syn.PROLOGUE, syn.EPILOGUE], chained_to="loop")])
        with self.assertRaisesRegex(PeError, "does not terminate"):
            PeImage(built.data)

    def test_indirect_unwind_bit_points_at_the_primary_entry(self):
        built = syn.build_image([syn.Func("primary", [syn.PROLOGUE, syn.EPILOGUE]),
                                 syn.Func("fragment", [syn.PROLOGUE, syn.EPILOGUE])])
        memory = bytearray(built.mapped)
        struct.pack_into("<I", memory, built.rva["pdata"] + 12 + 8, built.rva["pdata"] | 1)
        image = PeImage(bytes(memory), mapped=True)
        self.assertEqual(image.functions, (function_of(built, "primary"),))
        self.assertEqual(image.function_containing(built.rva["fragment"]), function_of(built, "primary"))

    def test_data_directories_stop_at_the_optional_header_size(self):
        memory = bytearray(standard_image().mapped)
        optional = 0x80 + 24
        table = bytes(memory[optional + 240:optional + 240 + 5 * 40])
        struct.pack_into("<H", memory, 0x80 + 20, 112)
        memory[optional + 112:optional + 112 + len(table)] = table
        image = PeImage(bytes(memory), mapped=True)
        self.assertEqual(len(image.sections), 5)
        self.assertEqual((image.functions, image.relocations), ((), ()))

    def test_rejects_inputs_that_are_not_readable_pe64(self):
        data = standard_image().data
        for broken in (b"", b"MZ", b"ELF" + bytes(200), data[:0x90], data[:0x500]):
            with self.subTest(size=len(broken)), self.assertRaises(PeError):
                PeImage(broken)
        pe32 = bytearray(data)
        pe32[0x80 + 24:0x80 + 26] = (0x10B).to_bytes(2, "little")
        with self.assertRaises(PeError):
            PeImage(bytes(pe32))


class XrefTest(unittest.TestCase):
    def test_ascii_and_utf16_hashes_map_to_the_referencing_functions(self):
        built = standard_image()
        xrefs = xref.string_xrefs(PeImage(built.data))
        update, physics = function_of(built, "update"), function_of(built, "physics")
        self.assertEqual(xrefs[digest(UPDATE)], {update})
        self.assertEqual(xrefs[digest(PHYSICS)], {physics})
        self.assertEqual(xrefs[digest(WIDE, "utf16le")], {physics})
        self.assertEqual(xrefs[digest(SHARED)], {update, physics})
        self.assertNotIn(digest(WIDE), xrefs)
        self.assertNotIn(digest(ABSENT), xrefs)

    def test_string_starts_at_the_target_even_after_printable_bytes(self):
        built = standard_image(rdata_padding=b"\0\0\x80?")
        self.assertIn(digest(PHYSICS), xref.string_xrefs(PeImage(built.data)))
        built = syn.build_image([syn.Func("f", [syn.PROLOGUE, syn.lea(1, "text"), syn.marker(1), syn.EPILOGUE])],
                                {"text": UPDATE}, rdata_padding=b"\x80???")
        self.assertIn(digest(UPDATE), xref.string_xrefs(PeImage(built.data)))

    def test_call_and_jmp_targets_are_reported(self):
        built = standard_image()
        call_site = built.rva["update"] + 4 + 5 + 7 + 7
        self.assertIn((call_site, built.rva["physics"]), set(xref.references(PeImage(built.data))))


class DecoderTest(unittest.TestCase):
    def test_lengths_and_position_dependent_fields(self):
        cases = [
            ("c3", 1, None), ("4883ec28", 4, None), ("48895c2408", 5, None), ("4157", 2, None),
            ("488d0d11223344", 7, 3), ("e811223344", 5, 1), ("e911223344", 5, 1), ("0f8411223344", 6, 2),
            ("ff1511223344", 6, 2), ("488b0511223344", 7, 3), ("c705112233440100000000", 10, 2),
            ("66c705112233440100", 9, 3), ("803d1122334400", 7, 2), ("f6c101", 3, None), ("f7d8", 2, None),
            ("48b81122334455667788", 10, None), ("b811223344", 5, None), ("66b81122", 4, None),
            ("8b848811223344", 7, None), ("8b042511223344", 7, None), ("0f1f440000", 5, None),
            ("f30f1005", 8, 4), ("c5fa100511223344", 8, 4), ("c4e37d19c101", 6, None), ("c5f877", 3, None),
            ("62f17c48100511223344", 10, 6), ("660f3a0fc108", 6, None), ("0f20c0", 3, None),
            ("660f38000511223344", 9, 5), ("660f3a0f051122334408", 10, 5), ("c7f811223344", 6, 2),
        ]
        for encoded, length, relative in cases:
            code = bytes.fromhex(encoded).ljust(length, b"\0")
            with self.subTest(code=encoded):
                self.assertEqual(x64.decode(code), x64.Instruction(length, relative))

    def test_register_addressed_displacements(self):
        table = x64.decode(bytes.fromhex("8b8c82c4100000"))
        self.assertEqual((table.based, table.registers), (3, (2, 0)))
        extended = x64.decode(bytes.fromhex("438b848811223344"))
        self.assertEqual((extended.based, extended.registers), (4, (8, 9)))
        self.assertEqual(x64.decode(bytes.fromhex("4c8d0511223344")).lea_register, 8)
        self.assertIsNone(x64.decode(bytes.fromhex("8b048d11223344")).based)

    def test_unknown_and_truncated_instructions_fail(self):
        for encoded in ("06", "0f04", "e81122", "48", ""):
            with self.subTest(code=encoded), self.assertRaises(x64.DecodeError):
                x64.decode(bytes.fromhex(encoded))


class FingerprintTest(unittest.TestCase):
    def test_masked_hash_survives_shifted_displacements(self):
        old, new = standard_image(), shifted_image()
        old_image, new_image = PeImage(old.data), PeImage(new.data)
        for name in ("update", "physics"):
            with self.subTest(function=name):
                before = function_of(old, name)
                after = function_of(new, name)
                self.assertNotEqual(old_image.read(before.begin, before.size), new_image.read(after.begin, after.size))
                first = xref.fingerprint(old_image, before)
                second = xref.fingerprint(new_image, after)
                self.assertEqual(first, second)
                self.assertIn(0, first.mask)

    def test_explicit_mask_hex(self):
        built = standard_image()
        image = PeImage(built.data)
        function = function_of(built, "update")
        derived = xref.fingerprint(image, function, 21)
        explicit = xref.fingerprint(image, function, 21, derived.mask.hex())
        self.assertEqual(derived, explicit)
        data = bytearray(image.read(function.begin, 21))
        for index, keep in enumerate(derived.mask):
            data[index] &= keep
        self.assertEqual(explicit.sha256, xref.sha256_hex(bytes(data)))
        for bad in ("ff", "zz" * 21, "0f" * 21):
            with self.subTest(mask=bad[:4]), self.assertRaises(xref.FingerprintError):
                xref.fingerprint(image, function, 21, bad)

    def test_unmasked_byte_changes_change_the_hash(self):
        old = standard_image()
        new = standard_image(functions=standard_functions(update_marker=3))
        self.assertNotEqual(xref.fingerprint(PeImage(old.data), function_of(old, "update")).sha256,
                            xref.fingerprint(PeImage(new.data), function_of(new, "update")).sha256)

    def test_base_relocated_bytes_are_masked(self):
        built = syn.build_image([syn.Func("f", [syn.PROLOGUE, syn.absolute("data"), syn.marker(1), syn.EPILOGUE])])
        image = PeImage(built.data)
        self.assertEqual(image.relocations, (built.rva["f"] + 6,))
        mask = xref.fingerprint(image, function_of(built, "f")).mask
        self.assertEqual(mask[6:14], bytes(8))
        self.assertEqual(mask.count(0), 8)

    def test_explicit_mask_must_not_keep_a_relocated_byte(self):
        built = syn.build_image([syn.Func("f", [syn.PROLOGUE, syn.absolute("data"), syn.marker(1), syn.EPILOGUE])])
        image = PeImage(built.data)
        function = function_of(built, "f")
        for length in (24, 10):
            with self.subTest(length=length):
                with self.assertRaisesRegex(xref.FingerprintError, "base-relocated byte 6"):
                    xref.fingerprint(image, function, length, "ff" * length)
        derived = xref.fingerprint(image, function, 24)
        self.assertEqual(xref.fingerprint(image, function, 24, derived.mask.hex()), derived)
        self.assertEqual(list(xref.relocated_offsets(image, function.begin + 8, 16)), list(range(6)))

    def test_image_base_relative_table_offsets_are_masked(self):
        def switch(table_rva, lea_target_is_base):
            built = syn.build_image([syn.Func("f", [syn.PROLOGUE, b"\x48\x8d\x15" + bytes(4),
                                                    b"\x8b\x8c\x82" + struct.pack("<I", table_rva), syn.EPILOGUE])])
            memory = bytearray(built.mapped)
            lea_end = built.rva["f"] + 4 + 7
            struct.pack_into("<i", memory, lea_end - 4, (0 if lea_target_is_base else built.rva["data"]) - lea_end)
            image = PeImage(bytes(memory), mapped=True)
            return xref.fingerprint(image, function_of(built, "f"))

        self.assertEqual(switch(0x10C4, True), switch(0x22F8, True))
        self.assertEqual(switch(0x10C4, True).mask[14:18], bytes(4))
        self.assertNotEqual(switch(0x10C4, False).sha256, switch(0x22F8, False).sha256)

    def test_windows_that_prove_nothing_are_refused(self):
        built = syn.build_image([syn.Func("tiny", [syn.lea(1, "text"), b"\xc3"])], {"text": UPDATE})
        image = PeImage(built.data)
        with self.assertRaises(xref.FingerprintError):
            xref.fingerprint(image, function_of(built, "tiny"))
        with self.assertRaises(xref.FingerprintError):
            xref.fingerprint(image, function_of(built, "tiny"), 64)


class ScanTest(TempDirTest):
    ANCHORS = [anchor("frame_update", "core", UPDATE), anchor("physics_step", "lifecycle", PHYSICS, SHARED),
               scan.Anchor("wide_user", "boot", (digest(WIDE, "utf16le"),))]

    def scan_cli(self, built, anchors, out="out", extra=()):
        image = self.write(f"{out}.exe", built.data)
        anchor_file = self.write(f"{out}.anchors.toml", anchor_toml(anchors))
        code, stdout, stderr = run_cli("--image", image, "--anchors", anchor_file, "--out-dir", self.root / out,
                                       "--image-key", KEY, *extra)
        return code, stdout, stderr, self.root / out

    def test_emits_one_hash_only_file_per_section(self):
        built = standard_image()
        code, stdout, _, out = self.scan_cli(built, self.ANCHORS)
        self.assertEqual(code, 0, stdout)
        self.assertEqual(sorted(p.name for p in out.iterdir()), ["boot.toml", "core.toml", "lifecycle.toml"])
        image = PeImage(built.data)
        for path in out.iterdir():
            text = path.read_text()
            manifest = tomllib.loads(text)
            self.assertEqual(manifest["schema_version"], 2)
            self.assertEqual(manifest["build"], {"time_date_stamp": 0x11223344, "size_of_image": len(built.mapped)})
            for forbidden in ("expected_bytes", PHYSICS, UPDATE, WIDE, SHARED):
                self.assertNotIn(forbidden, text)
            for entry in manifest["entry"]:
                self.assertEqual(set(entry), {"name", "side", "rva", "length", "mask", "sha256"})
                self.assertEqual(entry["side"], "client")
                mask = xref.parse_mask(entry["mask"], entry["length"])
                self.assertEqual(xref.masked_sha256(image.read(entry["rva"], entry["length"]), mask), entry["sha256"])
        self.assertEqual(tomllib.loads((out / "core.toml").read_text())["entry"][0]["rva"], built.rva["update"])

    ALLOWED_LINE = re.compile(
        r"# Draft written by tools/scanner; review before use\.|schema_version = 2|\[image\]|\[build\]|\[\[entry\]\]"
        r'|key = "[A-Za-z0-9_.-]{1,64}"'
        r"|time_date_stamp = 0x[0-9a-f]{8}|size_of_image = 0x[0-9a-f]{8}"
        r"|# UNRESOLVED [A-Za-z0-9_.-]+: (missing|ambiguous|unusable)"
        r"|# REVIEW [A-Za-z0-9_.-]+: prologue differs from the anchor file"
        r'|name = "[A-Za-z0-9_.-]+"|side = "client"|rva = 0x[0-9a-f]{8}|length = [0-9]+'
        r'|mask = "[0-9a-f]+"|sha256 = "[0-9a-f]{64}"|')

    def test_output_holds_only_hashes_masks_lengths_and_rvas(self):
        built = standard_image()
        items = [*self.ANCHORS, anchor("shared_user", "core", SHARED), anchor("gone", "core", ABSENT)]
        code, stdout, stderr, out = self.scan_cli(built, items)
        self.assertEqual(code, 1)
        image = PeImage(built.data)
        raw_strings = [text.encode("ascii") for text in (PHYSICS, UPDATE, SHARED)]
        raw_strings.append(WIDE.encode("utf-16-le"))
        code_bytes = image.read(built.rva["update"], built.size["update"])
        for path in out.iterdir():
            data = path.read_bytes()
            for line in data.decode("ascii").splitlines():
                self.assertIsNotNone(self.ALLOWED_LINE.fullmatch(line), f"{path.name}: unexpected line shape")
            for needle in raw_strings:
                self.assertNotIn(needle, data)
                self.assertNotIn(needle.hex().encode(), data.lower())
            for start in range(len(code_bytes) - 7):
                self.assertNotIn(code_bytes[start:start + 8].hex().encode(), data.lower())
        for text in (stdout, stderr):
            for needle in (PHYSICS, UPDATE, WIDE, SHARED):
                self.assertNotIn(needle, text)

    def test_real_image_output_may_not_go_into_the_repository(self):
        for sub in ("manifests/builds/11223344_00006000", "manifests", "tools/scanner", "."):
            with self.subTest(sub):
                with self.assertRaisesRegex(scan.ScanError, "inside the open repository"):
                    scan.check_out_dir(scan.REPO_ROOT / sub)
        self.assertEqual(scan.check_out_dir(scan.REPO_ROOT / "manifests" / "fakegame" / "sub", "fakegame"),
                         scan.IN_REPO_OUTPUT / "sub")
        with self.assertRaisesRegex(scan.ScanError, "only --side fakegame"):
            scan.check_out_dir(scan.REPO_ROOT / "manifests" / "fakegame" / "sub")
        self.assertEqual(scan.check_out_dir(self.root / "out"), (self.root / "out").resolve())
        image = self.write("a.exe", standard_image().data)
        anchors = self.write("a.toml", anchor_toml([anchor("frame_update", "core", UPDATE)]))
        target = scan.REPO_ROOT / "manifests" / "builds" / "11223344_00006000"
        code, _, stderr = run_cli("--image", image, "--anchors", anchors, "--out-dir", target, "--image-key", KEY)
        self.assertEqual(code, 2, stderr)
        self.assertFalse(target.exists())

    def test_tool_and_docs_name_no_in_repo_build_directory(self):
        here = Path(__file__).resolve().parent
        for path in [*here.glob("*.py"), here / "README.md"]:
            if path.name != Path(__file__).name:
                self.assertNotIn("manifests/builds", path.read_text(), path.name)

    def test_recorded_hash_picks_one_of_several_candidates_after_a_shift(self):
        old = standard_image()
        recorded = xref.fingerprint(PeImage(old.data), function_of(old, "physics"))
        item = anchor("physics_step", "core", SHARED, length=recorded.length, sha256=recorded.sha256)
        new = shifted_image()
        code, stdout, _, out = self.scan_cli(new, [item])
        self.assertEqual(code, 0, stdout)
        self.assertEqual(tomllib.loads((out / "core.toml").read_text())["entry"][0]["rva"], new.rva["physics"])

    def test_ambiguous_and_missing_anchors_emit_no_entry(self):
        items = [anchor("shared_user", "core", SHARED), anchor("gone", "core", ABSENT),
                 anchor("split", "core", UPDATE, PHYSICS)]
        code, stdout, _, out = self.scan_cli(standard_image(), items)
        self.assertEqual(code, 1)
        text = (out / "core.toml").read_text()
        self.assertNotIn("entry", tomllib.loads(text))
        self.assertIn("# UNRESOLVED shared_user: ambiguous", text)
        self.assertIn("# UNRESOLVED gone: missing", text)
        self.assertIn("# UNRESOLVED split: missing", text)
        self.assertIn("2 candidates", stdout)

    def test_reference_from_code_without_pdata_is_named_as_such(self):
        built = syn.build_image([syn.Func("bounded", [syn.PROLOGUE, syn.marker(1), syn.marker(2), syn.EPILOGUE]),
                                 syn.Func("leaf", [syn.lea(1, "text"), b"\xc3"])], {"text": UPDATE})
        data = bytearray(built.data)
        entry = built.rva["leaf"].to_bytes(4, "little") + (built.rva["leaf"] + built.size["leaf"]).to_bytes(4, "little")
        start = data.index(entry)
        data[start:start + 12] = bytes(12)
        built.data = bytes(data)
        code, stdout, _, _ = self.scan_cli(built, [anchor("leaf_user", "core", UPDATE)])
        self.assertEqual(code, 1)
        self.assertIn("only by code without .pdata bounds", stdout)

    def test_several_candidates_with_the_recorded_hash_are_ambiguous(self):
        body = [syn.PROLOGUE, syn.lea(1, "shared"), syn.marker(1), syn.marker(2), syn.EPILOGUE]
        built = syn.build_image([syn.Func("first", body), syn.Func("second", body)], {"shared": SHARED})
        recorded = xref.fingerprint(PeImage(built.data), function_of(built, "first"))
        item = anchor("twin", "core", SHARED, length=recorded.length, sha256=recorded.sha256)
        code, stdout, _, out = self.scan_cli(built, [item])
        self.assertEqual(code, 1)
        self.assertIn("ambiguous core/twin", stdout)
        self.assertNotIn("entry", tomllib.loads((out / "core.toml").read_text()))

    def test_out_dir_of_another_build_is_left_untouched(self):
        anchors = [anchor("frame_update", "core", UPDATE)]
        self.assertEqual(self.scan_cli(standard_image(), anchors, "shared_out")[0], 0)
        self.assertEqual(self.scan_cli(standard_image(), anchors, "shared_out")[0], 0)
        before = (self.root / "shared_out" / "core.toml").read_bytes()
        for section in ("core", "boot"):
            with self.subTest(section=section):
                other = [anchor("frame_update", section, UPDATE)]
                code, _, stderr, out = self.scan_cli(shifted_image(), other, "shared_out")
                self.assertEqual(code, 2)
                self.assertIn("belongs to build 11223344_", stderr)
                self.assertEqual([p.name for p in out.iterdir()], ["core.toml"])
                self.assertEqual((out / "core.toml").read_bytes(), before)

    def test_diff_refuses_a_directory_that_mixes_builds(self):
        anchors = [anchor("frame_update", "core", UPDATE)]
        old = self.scan_cli(standard_image(), anchors, "old")[3]
        new = self.scan_cli(shifted_image(), [anchor("frame_update", "boot", UPDATE)], "new")[3]
        (old / "boot.toml").write_bytes((new / "boot.toml").read_bytes())
        for order in ((old, new), (new, old)):
            code, _, stderr = run_cli("--diff", *order)
            self.assertEqual(code, 2)
            self.assertIn("mixes builds", stderr)

    def test_changed_prologue_is_emitted_and_flagged_for_review(self):
        old = standard_image()
        recorded = xref.fingerprint(PeImage(old.data), function_of(old, "update"))
        item = anchor("frame_update", "core", UPDATE, length=recorded.length, sha256=recorded.sha256)
        new = standard_image(functions=standard_functions(update_marker=3))
        code, stdout, _, out = self.scan_cli(new, [item])
        self.assertEqual(code, 1)
        self.assertIn("drifted", stdout)
        text = (out / "core.toml").read_text()
        self.assertIn("# REVIEW frame_update", text)
        self.assertNotEqual(tomllib.loads(text)["entry"][0]["sha256"], recorded.sha256)

    def test_mapped_dump_option(self):
        built = standard_image()
        image = self.write("dump.bin", built.mapped)
        anchors = self.write("a.toml", anchor_toml(self.ANCHORS))
        code, stdout, _ = run_cli("--image", image, "--mapped", "--anchors", anchors, "--out-dir", self.root / "m",
                                  "--image-key", KEY)
        self.assertEqual(code, 0, stdout)

    def test_anchor_file_refuses_raw_data_and_server_entries(self):
        good = anchor_toml([anchor("a", "core", UPDATE)])
        bad = {
            "raw bytes": good + 'expected_bytes = "90 90"\n',
            "raw text": good + 'text = "synthetic"\n',
            "server side": good + 'side = "server"\n',
            "plain string": good.replace(digest(UPDATE), UPDATE),
            "path section": good.replace('"core"', '"../core"'),
            "hash without length": good + f'sha256 = "{digest(UPDATE)}"\n',
            "duplicate": good + good.split("\n", 2)[2],
            "schema": good.replace("schema_version = 1", "schema_version = 9"),
        }
        image = self.write("a.exe", standard_image().data)
        for label, content in bad.items():
            with self.subTest(label):
                anchors = self.write("bad.toml", content)
                code, _, stderr = run_cli("--image", image, "--anchors", anchors, "--out-dir", self.root / "bad",
                                          "--image-key", KEY)
                self.assertEqual(code, 2, stderr)
                self.assertFalse((self.root / "bad").exists())

    def test_usage_errors_and_string_hashing(self):
        self.assertEqual(run_cli("--image", "x.exe")[0], 2)
        self.assertEqual(run_cli("--diff", self.root, self.root)[0], 2)
        code, stdout, _ = run_cli("--hash-string", UPDATE)
        self.assertEqual(code, 0)
        self.assertIn(digest(UPDATE), stdout)
        self.assertIn(digest(UPDATE, "utf16le"), stdout)

    def test_diff_reports_added_changed_and_missing(self):
        old_anchors = [anchor("frame_update", "core", UPDATE), anchor("physics_step", "core", PHYSICS)]
        new_anchors = [anchor("frame_update", "core", UPDATE), scan.Anchor("wide_user", "boot", (digest(WIDE, "utf16le"),))]
        old = self.scan_cli(standard_image(), old_anchors, "old")[3]
        new = self.scan_cli(shifted_image(), new_anchors, "new")[3]
        code, stdout, _ = run_cli("--diff", old, new)
        self.assertEqual(code, 1)
        self.assertIn("added    boot/wide_user", stdout)
        self.assertIn("missing  core/physics_step", stdout)
        shifted = next(line for line in stdout.splitlines() if line.startswith("shifted  core/frame_update"))
        self.assertIn("rva 0x", shifted)
        self.assertNotIn("sha256", shifted)
        self.assertIn("1 added, 0 changed, 1 shifted, 1 missing, 0 unchanged", stdout)
        code, stdout, _ = run_cli("--diff", old, old)
        self.assertEqual(code, 0)
        self.assertIn("0 added, 0 changed, 0 shifted, 0 missing, 2 unchanged", stdout)


# ---- Scanner v2: [image] key, fakegame side, and --diff on two synthetic fakegame builds -------

FAKE_KEY = "fakegame-synth-x64"
BOOT = "synthetic fakegame boot banner"
LEGACY = "synthetic fakegame legacy path"
CHAT = "synthetic fakegame chat channel"
MOVER = "synthetic fakegame section mover"
FAKE_STRINGS = {"s_boot": BOOT, "s_legacy": LEGACY, "s_chat": CHAT, "s_mover": MOVER}


def _validator():
    """tools/manifest_validate, imported by path (it is a sibling tool, not a package)."""
    import importlib.util
    path = Path(__file__).resolve().parents[1] / "manifest_validate" / "manifest_validate.py"
    spec = importlib.util.spec_from_file_location("manifest_validate_for_scanner_tests", path)
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module  # dataclasses resolve their module by name
    spec.loader.exec_module(module)
    return module


def fakegame_v1():
    """Build 1 of the synthetic fakegame: boot first, then update, physics, legacy and mover."""
    return syn.build_image([
        syn.Func("boot", [syn.PROLOGUE, syn.marker(11), syn.lea(1, "s_boot"), syn.marker(12), syn.EPILOGUE]),
        *standard_functions(),
        syn.Func("legacy", [syn.PROLOGUE, syn.marker(21), syn.lea(1, "s_legacy"), syn.marker(22), syn.EPILOGUE]),
        syn.Func("mover", [syn.PROLOGUE, syn.marker(31), syn.lea(1, "s_mover"), syn.marker(32), syn.EPILOGUE]),
    ], {**STRINGS, **FAKE_STRINGS}, timestamp=0x00000001)


def fakegame_v2():
    """Build 2: a patch inserts a function after boot (every later site shifts), changes physics'
    prologue, drops legacy and adds chat. boot stays where it was."""
    return syn.build_image([
        syn.Func("boot", [syn.PROLOGUE, syn.marker(11), syn.lea(1, "s_boot"), syn.marker(12), syn.EPILOGUE]),
        syn.Func("inserted", [syn.PROLOGUE, syn.marker(99), syn.marker(98), syn.marker(97), syn.EPILOGUE]),
        *standard_functions(physics_marker=5),
        syn.Func("chat", [syn.PROLOGUE, syn.marker(41), syn.lea(1, "s_chat"), syn.marker(42), syn.EPILOGUE]),
        syn.Func("mover", [syn.PROLOGUE, syn.marker(31), syn.lea(1, "s_mover"), syn.marker(32), syn.EPILOGUE]),
    ], {**STRINGS, **FAKE_STRINGS, "padding": "synthetic string added by the patch"}, timestamp=0x00000002)


V1_ANCHORS = [anchor("boot_banner", "boot", BOOT), anchor("frame_update", "core", UPDATE),
              anchor("physics_step", "core", PHYSICS), anchor("legacy_path", "core", LEGACY),
              anchor("mover", "core", MOVER)]
V2_ANCHORS = [anchor("boot_banner", "boot", BOOT), anchor("frame_update", "core", UPDATE),
              anchor("physics_step", "core", PHYSICS), anchor("chat_channel", "core", CHAT),
              anchor("mover", "boot", MOVER)]


def entry_toml(name, rva, sha="a" * 64, length=16, kind=None, side="fakegame"):
    lines = ["[[entry]]", f'name = "{name}"', f'side = "{side}"']
    if kind:
        lines.append(f'kind = "{kind}"')
    lines += [f"rva = 0x{rva:08x}", f"length = {length}", f'sha256 = "{sha}"', ""]
    return "\n".join(lines)


def section_toml(*entries, key=FAKE_KEY, build=None):
    head = ["schema_version = 2", "", "[image]", f'key = "{key}"', ""]
    if build:
        head += ["[build]", f"time_date_stamp = 0x{build[0]:08x}", f"size_of_image = 0x{build[1]:08x}", ""]
    return "\n".join(head) + "\n" + "\n".join(entries)


class ImageKeyAndSideTest(TempDirTest):
    def scan_to(self, built, anchors, out, *extra):
        image = self.write(f"{out}.exe", built.data)
        anchor_file = self.write(f"{out}.anchors.toml", anchor_toml(anchors))
        return run_cli("--image", image, "--anchors", anchor_file, "--out-dir", self.root / out, *extra)

    def test_sections_carry_the_image_key_and_side(self):
        code, stdout, _ = self.scan_to(fakegame_v1(), V1_ANCHORS, "v1", "--image-key", FAKE_KEY, "--side", "fakegame")
        self.assertEqual(code, 0, stdout)
        for path in (self.root / "v1").iterdir():
            manifest = tomllib.loads(path.read_text())
            self.assertEqual(manifest["image"], {"key": FAKE_KEY})
            self.assertEqual({entry["side"] for entry in manifest["entry"]}, {"fakegame"})

    def test_scanner_output_passes_the_manifest_validator(self):
        validator = _validator()
        for side, flags in (("client", ()), ("fakegame", ("--fakegame",))):
            with self.subTest(side=side):
                out = f"out_{side}"
                code, stdout, _ = self.scan_to(fakegame_v1(), V1_ANCHORS, out, "--image-key", FAKE_KEY, "--side", side)
                self.assertEqual(code, 0, stdout)
                report = validator.validate([self.root / out], validator.Options(fakegame=bool(flags)))
                self.assertEqual(report.errors, [])
                self.assertEqual(sum(len(m.sites) for m in report.manifests), len(V1_ANCHORS))
                buffer = io.StringIO()
                with contextlib.redirect_stdout(buffer):
                    self.assertEqual(validator.main([*flags, "--strict", str(self.root / out)]), 0, buffer.getvalue())

    def test_client_output_never_validates_as_a_fakegame_manifest(self):
        validator = _validator()
        self.assertEqual(self.scan_to(fakegame_v1(), V1_ANCHORS, "c", "--image-key", FAKE_KEY)[0], 0)
        report = validator.validate([self.root / "c"], validator.Options(fakegame=True))
        self.assertTrue(any(f.rule == "MV-FAKEGAME" for f in report.errors))

    def test_image_key_is_required_and_checked(self):
        self.assertEqual(self.scan_to(fakegame_v1(), V1_ANCHORS, "a")[0], 2)
        for bad in ("", "has space", "x" * 65, "../up"):
            with self.subTest(bad=bad):
                code, _, stderr = self.scan_to(fakegame_v1(), V1_ANCHORS, "b", "--image-key", bad)
                self.assertEqual(code, 2, stderr)
                self.assertFalse((self.root / "b").exists())

    def test_out_dir_of_another_image_key_is_left_untouched(self):
        self.assertEqual(self.scan_to(fakegame_v1(), V1_ANCHORS, "same", "--image-key", "first-key")[0], 0)
        before = {p.name: p.read_bytes() for p in (self.root / "same").iterdir()}
        code, _, stderr = self.scan_to(fakegame_v1(), V1_ANCHORS, "same", "--image-key", "second-key")
        self.assertEqual(code, 2)
        self.assertIn("image key 'first-key'", stderr)
        self.assertEqual({p.name: p.read_bytes() for p in (self.root / "same").iterdir()}, before)

    def test_hand_written_section_without_build_is_not_overwritten(self):
        out = self.root / "hand"
        out.mkdir()
        (out / "core.toml").write_text(section_toml(entry_toml("core_add", 0x1000)))
        code, _, stderr = self.scan_to(fakegame_v1(), V1_ANCHORS, "hand", "--image-key", FAKE_KEY)
        self.assertEqual(code, 2)
        self.assertIn("belongs to build None", stderr)

    def test_client_side_output_may_not_go_into_manifests_fakegame(self):
        target = scan.IN_REPO_OUTPUT / "scanner-test-never-written"
        image = self.write("x.exe", fakegame_v1().data)
        anchors = self.write("x.toml", anchor_toml(V1_ANCHORS))
        code, _, stderr = run_cli("--image", image, "--anchors", anchors, "--out-dir", target, "--image-key", FAKE_KEY)
        self.assertEqual(code, 2, stderr)
        self.assertIn("only --side fakegame", stderr)
        self.assertFalse(target.exists())

    def test_options_that_belong_to_another_mode_are_usage_errors(self):
        for argv in (("--hash-string", "x", "--image-key", FAKE_KEY), ("--hash-string", "x", "--side", "fakegame"),
                     ("--hash-string", "x", "--format", "json"), ("--hash-string", "x", "--shift-ok"),
                     ("--diff", self.root, self.root, "--image-key", FAKE_KEY)):
            with self.subTest(argv=argv):
                self.assertEqual(run_cli(*argv)[0], 2)


class SyntheticBuildDiffTest(TempDirTest):
    """--diff on two synthetic fakegame builds whose sites moved: never on a real image."""

    def build_dirs(self):
        v1, v2 = fakegame_v1(), fakegame_v2()
        dirs = []
        for label, built, anchors in (("v1", v1, V1_ANCHORS), ("v2", v2, V2_ANCHORS)):
            image = self.write(f"{label}.exe", built.data)
            anchor_file = self.write(f"{label}.anchors.toml", anchor_toml(anchors))
            out = self.root / label
            code, stdout, _ = run_cli("--image", image, "--anchors", anchor_file, "--out-dir", out,
                                      "--image-key", FAKE_KEY, "--side", "fakegame")
            self.assertEqual(code, 0, stdout)
            dirs.append(out)
        return v1, v2, *dirs

    def test_fixture_builds_shift_the_sites(self):
        v1, v2 = fakegame_v1(), fakegame_v2()
        self.assertEqual(v1.rva["boot"], v2.rva["boot"])
        for name in ("update", "physics", "mover"):
            self.assertNotEqual(v1.rva[name], v2.rva[name], name)

    def test_classifies_added_changed_shifted_missing_and_unchanged(self):
        v1, v2, old, new = self.build_dirs()
        code, stdout, stderr = run_cli("--diff", old, new)
        self.assertEqual(code, 1, stderr)
        lines = stdout.splitlines()
        self.assertEqual(lines[0], f"old: 00000001_{len(v1.mapped):08x} key={FAKE_KEY} (5 entries)")
        self.assertEqual(lines[1], f"new: 00000002_{len(v2.mapped):08x} key={FAKE_KEY} (5 entries)")
        delta = v2.rva["update"] - v1.rva["update"]
        self.assertIn(f"added    core/chat_channel at 0x{v2.rva['chat']:08x}", lines)
        self.assertIn(f"shifted  core/frame_update: rva 0x{v1.rva['update']:08x} -> 0x{v2.rva['update']:08x} "
                      f"(+0x{delta:x})", lines)
        self.assertIn(f"missing  core/legacy_path (was 0x{v1.rva['legacy']:08x})", lines)
        physics = next(line for line in lines if line.startswith("changed  core/physics_step: "))
        self.assertIn(f"rva 0x{v1.rva['physics']:08x} -> 0x{v2.rva['physics']:08x}", physics)
        self.assertIn("sha256 ", physics)
        mover = next(line for line in lines if line.startswith("changed  boot/mover: "))
        self.assertIn("section core -> boot", mover)
        self.assertNotIn("sha256", mover)
        self.assertEqual(lines[-1], "1 added, 2 changed, 1 shifted, 1 missing, 1 unchanged")
        self.assertFalse(any("boot_banner" in line for line in lines))

    def test_text_output_is_hash_only(self):
        v1, v2, old, new = self.build_dirs()
        _, stdout, _ = run_cli("--diff", old, new)
        self.assertIsNone(re.search(r"[0-9a-f]{13,}", stdout), "full hashes or byte runs in diff text")
        for built in (v1, v2):
            code = PeImage(built.data).read(built.rva["physics"], built.size["physics"])
            for start in range(len(code) - 3):
                self.assertNotIn(code[start:start + 4].hex(), stdout)
        for text in (PHYSICS, UPDATE, BOOT, LEGACY, CHAT, MOVER):
            self.assertNotIn(text, stdout)

    def test_json_output(self):
        v1, v2, old, new = self.build_dirs()
        code, stdout, _ = run_cli("--diff", old, new, "--format", "json")
        self.assertEqual(code, 1)
        result = json.loads(stdout)
        self.assertEqual(result["old"], {"build": f"00000001_{len(v1.mapped):08x}", "image_key": FAKE_KEY, "entries": 5})
        self.assertEqual([item["name"] for item in result["added"]], ["chat_channel"])
        self.assertEqual([item["name"] for item in result["missing"]], ["legacy_path"])
        self.assertEqual(result["shifted"], [{"name": "frame_update", "section": "core", "old_rva": v1.rva["update"],
                                              "new_rva": v2.rva["update"],
                                              "delta": v2.rva["update"] - v1.rva["update"]}])
        changed = {item["name"]: item["fields"] for item in result["changed"]}
        self.assertEqual(set(changed), {"physics_step", "mover"})
        self.assertEqual(set(changed["physics_step"]), {"rva", "sha256"})
        self.assertEqual(changed["mover"]["section"], {"old": "core", "new": "boot"})
        self.assertEqual(result["unchanged"], 1)
        self.assertTrue(result["differs"])

    def test_shift_ok_accepts_a_build_that_only_moved(self):
        old = self.root / "old"
        new = self.root / "new"
        old.mkdir(), new.mkdir()
        (old / "core.toml").write_text(section_toml(entry_toml("a", 0x1000), entry_toml("b", 0x2000, "b" * 64)))
        (new / "core.toml").write_text(section_toml(entry_toml("a", 0x1040), entry_toml("b", 0x1ff0, "b" * 64)))
        code, stdout, _ = run_cli("--diff", old, new)
        self.assertEqual(code, 1)
        self.assertIn("shifted  core/a: rva 0x00001000 -> 0x00001040 (+0x40)", stdout)
        self.assertIn("shifted  core/b: rva 0x00002000 -> 0x00001ff0 (-0x10)", stdout)
        self.assertIn("0 added, 0 changed, 2 shifted, 0 missing, 0 unchanged", stdout)
        self.assertEqual(run_cli("--diff", old, new, "--shift-ok")[0], 0)
        (new / "core.toml").write_text(section_toml(entry_toml("a", 0x1040), entry_toml("b", 0x1ff0, "c" * 64)))
        self.assertEqual(run_cli("--diff", old, new, "--shift-ok")[0], 1)

    def test_shift_ok_on_the_synthetic_builds_still_flags_review(self):
        _, _, old, new = self.build_dirs()
        self.assertEqual(run_cli("--diff", old, new, "--shift-ok")[0], 1)

    def test_rename_with_equal_content_is_pointed_out(self):
        old, new = self.root / "old", self.root / "new"
        old.mkdir(), new.mkdir()
        (old / "core.toml").write_text(section_toml(entry_toml("old_name", 0x1000)))
        (new / "core.toml").write_text(section_toml(entry_toml("new_name", 0x1000)))
        _, stdout, _ = run_cli("--diff", old, new)
        self.assertIn("added    core/new_name at 0x00001000 (same content as missing core/old_name)", stdout)
        self.assertIn("missing  core/old_name (was 0x00001000)", stdout)

    def pair(self, name="core.toml"):
        """Two single section files with one stem, so they compare as the same section."""
        (self.root / "old").mkdir(exist_ok=True)
        (self.root / "new").mkdir(exist_ok=True)
        return self.root / "old" / name, self.root / "new" / name

    def test_kind_length_and_side_changes_are_changes(self):
        old, new = self.pair()
        old.write_text(section_toml(entry_toml("a", 0x10), entry_toml("b", 0x20), entry_toml("c", 0x30),
                                    entry_toml("d", 0x40, kind="function")))
        new.write_text(section_toml(entry_toml("a", 0x10, kind="pointer_slot", length=8), entry_toml("b", 0x20, length=24),
                                    entry_toml("c", 0x30, side="client"), entry_toml("d", 0x40)))
        _, stdout, _ = run_cli("--diff", old, new)
        self.assertIn("changed  core/a: kind function -> pointer_slot, length 16 -> 8", stdout)
        self.assertIn("length 16 -> 24", stdout)
        self.assertIn("side fakegame -> client", stdout)
        self.assertIn("1 unchanged", stdout)  # an explicit kind = "function" equals the default

    def test_single_section_files_and_hand_written_manifests_without_build(self):
        old, new = self.pair()
        old.write_text(section_toml(entry_toml("a", 0x1000)))
        new.write_text(section_toml(entry_toml("a", 0x1000)))
        code, stdout, _ = run_cli("--diff", old, new)
        self.assertEqual(code, 0, stdout)
        self.assertIn(f"old: - key={FAKE_KEY} (1 entries)", stdout)

    def test_image_key_change_is_noted(self):
        old, new = self.pair()
        old.write_text(section_toml(entry_toml("a", 0x1000), key="fakegame-one"))
        new.write_text(section_toml(entry_toml("a", 0x1000), key="fakegame-two"))
        code, stdout, _ = run_cli("--diff", old, new)
        self.assertEqual(code, 0)
        self.assertIn("note: image key fakegame-one -> fakegame-two", stdout)

    def test_unusable_directories_exit_2(self):
        cases = {
            "mixed keys": {"a.toml": section_toml(entry_toml("a", 0x10), key="k1"),
                           "b.toml": section_toml(entry_toml("b", 0x20), key="k2")},
            "mixed build presence": {"a.toml": section_toml(entry_toml("a", 0x10), build=(1, 0x1000)),
                                     "b.toml": section_toml(entry_toml("b", 0x20))},
            "name in two sections": {"a.toml": section_toml(entry_toml("x", 0x10)),
                                     "b.toml": section_toml(entry_toml("x", 0x20))},
            "duplicate in one section": {"a.toml": section_toml(entry_toml("x", 0x10), entry_toml("x", 0x20))},
            "not toml": {"a.toml": "schema_version = ["},
            "entry without rva": {"a.toml": section_toml('[[entry]]\nname = "x"\n')},
            "bad name": {"a.toml": section_toml(entry_toml("x", 0x10).replace('"x"', '"../x"'))},
        }
        good = self.root / "good"
        good.mkdir()
        (good / "core.toml").write_text(section_toml(entry_toml("a", 0x10)))
        for label, files in cases.items():
            with self.subTest(label):
                bad = self.root / label.replace(" ", "_")
                bad.mkdir()
                for name, text in files.items():
                    (bad / name).write_text(text)
                for order in ((good, bad), (bad, good)):
                    code, _, stderr = run_cli("--diff", *order)
                    self.assertEqual(code, 2, stderr)
                    self.assertTrue(stderr.startswith("error: "))
        empty = self.root / "empty"
        empty.mkdir()
        self.assertEqual(run_cli("--diff", good, empty)[0], 2)

    def test_compare_api_matches_the_cli(self):
        _, _, old, new = self.build_dirs()
        result = scan.compare(old, new)
        self.assertTrue(result.differs)
        self.assertFalse(result.only_shifts)
        lines, differs = scan.diff(old, new)
        self.assertTrue(differs)
        self.assertEqual(lines, scan.render_diff(result))
        same = scan.compare(old, old)
        self.assertFalse(same.differs)
        self.assertEqual(same.unchanged, 5)


class RuntimeFilterTest(TempDirTest):
    def test_library_functions_are_identified_and_excluded(self):
        functions = [
            syn.Func("game", [syn.PROLOGUE, syn.lea(1, "shared"), syn.marker(1), syn.marker(2), syn.EPILOGUE]),
            syn.Func("runtime", [syn.PROLOGUE, syn.lea(1, "shared"), syn.marker(3), syn.marker(4), syn.EPILOGUE]),
        ]
        built = syn.build_image(functions, {"shared": SHARED})
        image = PeImage(built.data)
        code = bytearray(image.read(built.rva["runtime"], built.size["runtime"]))
        code[7:11] = bytes(4)
        library = self.write("synthetic.lib", syn.build_library([(bytes(code), [(7, 0x4)])]))
        found = crt.runtime_functions(image, crt.library_signatures([library]))
        self.assertEqual(found, {function_of(built, "runtime")})

        exe = self.write("a.exe", built.data)
        anchors = self.write("a.toml", anchor_toml([anchor("game_user", "core", SHARED)]))
        arguments = ("--image", exe, "--anchors", anchors, "--out-dir", self.root / "o", "--image-key", KEY)
        self.assertEqual(run_cli(*arguments)[0], 1)
        code_, stdout, _ = run_cli(*arguments, "--crt-lib", library)
        self.assertEqual(code_, 0, stdout)
        self.assertIn("excluded 1 runtime library functions", stdout)

    CODE = bytes.fromhex("4883ec28" "488d0d00000000" "b801000000" "b802000000" "4883c428c3")

    def test_bigobj_and_relocation_overflow_give_the_same_signatures(self):
        objects = [(self.CODE, [(7, 0x4)])]
        plain = crt.library_signatures([self.write("plain.lib", syn.build_library(objects))])
        self.assertEqual(list(plain), [len(self.CODE)])
        self.assertEqual(next(iter(plain[len(self.CODE)]))[7:11], bytes(4))
        for options in ({"bigobj": True}, {"overflow": True}, {"bigobj": True, "overflow": True}):
            with self.subTest(**options):
                path = self.write("variant.lib", syn.build_library(objects, **options))
                self.assertEqual(crt.library_signatures([path]), plain)

    def test_truncated_library_never_escapes_as_another_error(self):
        for options in ({}, {"bigobj": True, "overflow": True}):
            data = syn.build_library([(self.CODE, [(7, 0x4)])], **options)
            boundaries = {len(b"!<arch>\n"), len(b"!<arch>\n") + 60 + 4, len(data)}
            for size in range(len(data) + 1):
                path = self.write("cut.lib", data[:size])
                try:
                    crt.library_signatures([path])
                except crt.LibraryError:
                    continue
                self.assertIn(size, boundaries, options)

    def test_malformed_library_exits_with_status_2(self):
        data = syn.build_library([(self.CODE, [(7, 0x4)])])
        member = data.index(b"synthetic0.obj/") + 60
        patches = {
            "member size": (member - 12, b"junk      "),
            "section count": (member + 2, b"\xff\xff"),
            "section size": (member + 20 + 16, b"\xff\xff\xff\x7f"),
            "section data offset": (member + 20 + 20, b"\xff\xff\xff\x7f"),
            "relocation count": (member + 20 + 32, b"\xfe\xff"),
            "relocation target": (member + 60 + len(self.CODE), b"\xff\xff\0\0"),
        }
        exe = self.write("a.exe", standard_image().data)
        anchors = self.write("a.toml", anchor_toml([anchor("a", "core", UPDATE)]))
        truncated = {"truncated": data[:member + 30]}
        broken = {name: data[:at] + value + data[at + len(value):] for name, (at, value) in patches.items()}
        for name, content in {**broken, **truncated}.items():
            with self.subTest(name):
                library = self.write("bad.lib", content)
                code, _, stderr = run_cli("--image", exe, "--anchors", anchors, "--out-dir", self.root / "o", "--image-key", KEY,
                                          "--crt-lib", library)
                self.assertEqual(code, 2)
                self.assertIn("error: bad.lib:", stderr)

    def test_non_archive_is_an_error(self):
        with self.assertRaises(crt.LibraryError):
            crt.library_signatures([self.write("not.lib", b"nope")])


if __name__ == "__main__":
    unittest.main()
