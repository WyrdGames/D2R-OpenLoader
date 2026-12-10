"""Unit tests for datacompat. Every tree here is synthetic: made-up tables, headers and build numbers."""
import contextlib
import io
import json
import struct
import tempfile
import unittest
from pathlib import Path

import datacompat as dc

BUILD_INFO = (
    "Branch!STRING:0|Active!DEC:1|Build Key!HEX:16|Version!STRING:0\n"
    "eu|0|00000000000000000000000000000000|1.0.900\n"
    "eu|1|0123456789abcdef0123456789abcdef|1.1.1000\n"
)


def excel_txt(cols, rows):
    return ("\t".join(cols) + "\r\n" + "".join("\t".join(r) + "\r\n" for r in rows)).encode("latin-1")


def excel_bin(count, record):
    return struct.pack("<I", count) + b"\0" * (count * record)


def sprite(version=31, width=4, tail=b"\0" * 32):
    return b"SpA1" + struct.pack("<HH", version, width) + tail


def particles(version=b"\x02\x09\x05\x01", body=b"\0" * 40):
    return b"\x11\x0b\x00\xca" + version + body


def granny(revision=7, body=b"\0" * 40):
    head = b"\xe5\x9bI^oc\x1f\x14" + b"\0" * 8 + struct.pack("<II", 456, 0) + b"\0" * 8
    return head + struct.pack("<I", revision) + body


class Tree:
    def __init__(self, test):
        self._tmp = tempfile.TemporaryDirectory()
        test.addCleanup(self._tmp.cleanup)
        self.root = Path(self._tmp.name)

    def put(self, rel, data):
        p = self.root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data if isinstance(data, bytes) else data.encode("utf-8"))
        return self


def base_tree(test, build="1000"):
    t = Tree(test)
    t.put("data/global/dataversionbuild.txt", build)
    t.put("data/global/excel/runes.txt", excel_txt(["Name", "Rune1", "T1Code1"], [["a", "r01", "dmg"]]))
    t.put("data/global/excel/runes.bin", excel_bin(1, 232))
    t.put("data/hd/global/ui/a.sprite", sprite())
    t.put("data/hd/vfx/a.particles", particles())
    t.put("data/hd/char/a.model", granny())
    t.put("data/hd/layout/a.json", json.dumps({"dependencies": {"textures": [{"path": "x"}]}}))
    t.put("data/local/lng/strings/ui.json", json.dumps([{"id": 1, "Key": "a", "enUS": "A"}]))
    t.put("data/hd/same.bin", b"unchanged")
    return t


def run(old, new, *extra):
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        code = dc.main(["compare", "--old", str(old.root), "--new", str(new.root), *extra])
    return code, out.getvalue(), err.getvalue()


class BuildInfoTests(unittest.TestCase):
    def test_active_row_and_build_number(self):
        row = dc.parse_build_info(BUILD_INFO)
        self.assertEqual(row["Version"], "1.1.1000")
        self.assertEqual(dc.build_number(row["Version"]), 1000)

    def test_single_row_without_active(self):
        row = dc.parse_build_info("A!STRING:0|Active!DEC:1|Version!STRING:0\nx|0|2.0.5\n")
        self.assertEqual(dc.build_number(row["Version"]), 5)

    def test_malformed(self):
        with self.assertRaises(ValueError):
            dc.parse_build_info("A!STRING:0\n")
        with self.assertRaises(ValueError):
            dc.parse_build_info("A|Active\nx|0\ny|0\n")
        with self.assertRaises(ValueError):
            dc.build_number("1.2.x")

    def test_buildinfo_command(self):
        t = Tree(self).put(".build.info", BUILD_INFO)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(dc.main(["buildinfo", str(t.root)]), 0)
        self.assertIn("build=1000", out.getvalue())


class CascKeyTests(unittest.TestCase):
    def test_tvfs_names(self):
        self.assertEqual(dc.casc_key("data:data\\Global\\Excel\\runes.bin"), "data/global/excel/runes.bin")
        self.assertEqual(dc.casc_key("data:locales\\audio\\x.flac"), "locales/audio/x.flac")
        self.assertEqual(dc.casc_key("data/global/a.txt"), "data/global/a.txt")
        for internal in ("vfs-root", "data:", "ENCODING", "binaries\\x86_64\\game.exe"):
            self.assertIsNone(dc.casc_key(internal))


class CompareTests(unittest.TestCase):
    def test_identical_trees_are_compatible(self):
        code, out, _ = run(base_tree(self), base_tree(self))
        self.assertEqual(code, dc.EXIT_COMPATIBLE)
        self.assertIn("changed 0", out)

    def test_content_only_changes_are_compatible_and_emit_a_policy_entry(self):
        old, new = base_tree(self), base_tree(self, build="1100")
        new.put("data/global/excel/runes.txt", excel_txt(["Name", "Rune1", "T1Code1"], [["a", "r02", "dmg"]]))
        new.put("data/global/excel/runes.bin", excel_bin(2, 232))
        new.put("data/hd/global/ui/a.sprite", sprite(width=8, tail=b"\1" * 32))
        new.put("data/hd/vfx/a.particles", particles(body=b"\1" * 60))
        new.put("data/hd/char/a.model", granny(body=b"\2" * 40))
        new.put("data/hd/layout/a.json", json.dumps({"dependencies": {"textures": [{"path": "y"}]}}))
        new.put("data/local/lng/strings/ui.json",
                json.dumps([{"id": 1, "Key": "a", "enUS": "A"}, {"id": 2, "Key": "b", "enUS": "B"}]))
        code, out, _ = run(old, new, "--policy-entry")
        self.assertEqual(code, dc.EXIT_COMPATIBLE, out)
        self.assertIn("old build: 1000  new build: 1100", out)
        self.assertIn("verdict: compatible", out)
        self.assertIn("[[data]]\nbuild = 1100\nstatus = \"compatible\"", out)
        self.assertIn("changed 8", out)

    def test_bin_record_size_change_is_incompatible(self):
        old, new = base_tree(self), base_tree(self)
        new.put("data/global/excel/runes.bin", excel_bin(1, 240))
        code, out, _ = run(old, new, "--policy-entry", "--new-build", "1200")
        self.assertEqual(code, dc.EXIT_INCOMPATIBLE)
        self.assertIn("FORMAT excel-bin", out)
        self.assertIn("record size 232 -> 240", out)
        self.assertIn('status = "incompatible"', out)

    def test_header_version_changes_are_incompatible(self):
        for rel, data in (("data/hd/global/ui/a.sprite", sprite(version=32)),
                          ("data/hd/vfx/a.particles", particles(version=b"\x02\x0a\x00\x00")),
                          ("data/hd/char/a.model", granny(revision=8))):
            with self.subTest(rel=rel):
                old, new = base_tree(self), base_tree(self)
                new.put(rel, data)
                code, out, _ = run(old, new)
                self.assertEqual(code, dc.EXIT_INCOMPATIBLE, out)
                self.assertIn("header bytes", out)

    def test_column_and_schema_changes_need_review(self):
        old, new = base_tree(self), base_tree(self)
        new.put("data/global/excel/runes.txt", excel_txt(["Name", "Rune1", "T1Code1", "NewCol"], [["a", "r", "d", "1"]]))
        code, out, _ = run(old, new)
        self.assertEqual(code, dc.EXIT_REVIEW)
        self.assertIn("NewCol", out)

        old, new = base_tree(self), base_tree(self)
        new.put("data/hd/layout/a.json", json.dumps({"dependencies": {"meshes": []}}))
        code, out, err = run(old, new, "--policy-entry", "--new-build", "1300")
        self.assertEqual(code, dc.EXIT_REVIEW)
        self.assertIn("REVIEW json", out)
        self.assertNotIn("[[data]]", out)
        self.assertIn("resolve the REVIEW items", err)

    def test_reordered_columns_are_content_only(self):
        old, new = base_tree(self), base_tree(self)
        new.put("data/global/excel/runes.txt", excel_txt(["Rune1", "Name", "T1Code1"], [["r01", "a", "dmg"]]))
        self.assertEqual(run(old, new)[0], dc.EXIT_COMPATIBLE)

    def test_removed_file_needs_review_added_file_does_not(self):
        old, new = base_tree(self), base_tree(self)
        new.put("data/hd/new.sprite", sprite())
        code, out, _ = run(old, new)
        self.assertEqual(code, dc.EXIT_COMPATIBLE)
        self.assertIn("added 1", out)

        old.put("data/hd/gone.sprite", sprite())
        code, out, _ = run(old, new)
        self.assertEqual(code, dc.EXIT_REVIEW)
        self.assertIn("REVIEW removed      data/hd/gone.sprite", out)

    def test_unknown_format_with_new_magic_needs_review(self):
        old, new = base_tree(self), base_tree(self)
        old.put("data/hd/thing.blob", b"ABCD1234")
        new.put("data/hd/thing.blob", b"WXYZ1234")
        code, out, _ = run(old, new)
        self.assertEqual(code, dc.EXIT_REVIEW)
        self.assertIn("other:blob", out)

    def test_empty_side_is_an_input_error_not_a_pass(self):
        empty = Tree(self)
        code, _, err = run(empty, base_tree(self))
        self.assertEqual(code, dc.EXIT_USAGE)
        self.assertIn("no game files", err)

    def test_json_report(self):
        old, new = base_tree(self), base_tree(self, build="1100")
        new.put("data/global/excel/runes.bin", excel_bin(1, 240))
        code, out, _ = run(old, new, "--json")
        self.assertEqual(code, dc.EXIT_INCOMPATIBLE)
        rep = json.loads(out)
        self.assertEqual(rep["verdict"], "incompatible")
        self.assertEqual(rep["new_build"], 1100)
        self.assertEqual(rep["families"]["excel-bin"], {"format": 1})
        self.assertEqual([f["family"] for f in rep["findings"]], ["excel-bin"])


if __name__ == "__main__":
    unittest.main()
