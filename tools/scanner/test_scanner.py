"""Scanner tests on synthetic images only."""

import contextlib
import io
import re
import struct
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
        code, stdout, stderr = run_cli("--image", image, "--anchors", anchor_file, "--out-dir", self.root / out, *extra)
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
        r"# Draft written by tools/scanner; review before use\.|schema_version = 2|\[build\]|\[\[entry\]\]"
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
                self.assertRegex(line, self.ALLOWED_LINE, path.name)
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
        self.assertEqual(scan.check_out_dir(scan.REPO_ROOT / "manifests" / "fakegame" / "sub"),
                         scan.IN_REPO_OUTPUT / "sub")
        self.assertEqual(scan.check_out_dir(self.root / "out"), (self.root / "out").resolve())
        image = self.write("a.exe", standard_image().data)
        anchors = self.write("a.toml", anchor_toml([anchor("frame_update", "core", UPDATE)]))
        target = scan.REPO_ROOT / "manifests" / "builds" / "11223344_00006000"
        code, _, stderr = run_cli("--image", image, "--anchors", anchors, "--out-dir", target)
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
        code, stdout, _ = run_cli("--image", image, "--mapped", "--anchors", anchors, "--out-dir", self.root / "m")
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
                code, _, stderr = run_cli("--image", image, "--anchors", anchors, "--out-dir", self.root / "bad")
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
        changed = next(line for line in stdout.splitlines() if line.startswith("changed  core/frame_update"))
        self.assertIn("rva 0x", changed)
        self.assertNotIn("sha256", changed)
        self.assertIn("1 added, 1 changed, 1 missing, 0 unchanged", stdout)
        code, stdout, _ = run_cli("--diff", old, old)
        self.assertEqual(code, 0)
        self.assertIn("0 added, 0 changed, 0 missing, 2 unchanged", stdout)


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
        arguments = ("--image", exe, "--anchors", anchors, "--out-dir", self.root / "o")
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
                code, _, stderr = run_cli("--image", exe, "--anchors", anchors, "--out-dir", self.root / "o",
                                          "--crt-lib", library)
                self.assertEqual(code, 2)
                self.assertIn("error: bad.lib:", stderr)

    def test_non_archive_is_an_error(self):
        with self.assertRaises(crt.LibraryError):
            crt.library_signatures([self.write("not.lib", b"nope")])


if __name__ == "__main__":
    unittest.main()
