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

    def test_dropped_duplicate_column_is_not_a_reorder(self):
        old, new = base_tree(self), base_tree(self)
        old.put("data/global/excel/runes.txt", excel_txt(["Name", "Rune1", "Name"], []))
        new.put("data/global/excel/runes.txt", excel_txt(["Rune1", "Name"], []))
        code, out, _ = run(old, new)
        self.assertEqual(code, dc.EXIT_REVIEW, out)
        self.assertIn("removed ['Name']", out)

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


def fp_tree(test, build="1000"):
    t = base_tree(test, build)
    t.put("data/global/excel/itemscode.bin", b"\x07\x05\x00\x08\xee")
    t.put("data/hd/env/a.cloth", struct.pack("<4I", 400, 0, 1296, 0) + b"\0" * 32)
    return t


def call(*argv):
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        code = dc.main([str(a) for a in argv])
    return code, out.getvalue(), err.getvalue()


class FingerprintVerifyTests(unittest.TestCase):
    def schema_of(self, tree):
        path = Tree(self).root / "schema.toml"
        code, out, err = call("fingerprint", tree.root, "-o", path)
        self.assertEqual(code, dc.EXIT_COMPATIBLE, err)
        return path

    def verify(self, schema, tree, *extra):
        return call("verify", tree.root, "--schema", schema, *extra)

    def test_schema_records_tables_and_headers(self):
        fp = dc.load_schema(self.schema_of(fp_tree(self)).read_text())
        self.assertEqual(fp["build"], 1000)
        self.assertEqual(fp["tables"]["data/global/excel/runes.txt"], {"columns": ["Name", "Rune1", "T1Code1"]})
        self.assertEqual(fp["tables"]["data/global/excel/runes.bin"], {"record_size": 232})
        self.assertEqual(fp["tables"]["data/global/excel/itemscode.bin"], {"layout": "irregular"})
        self.assertEqual(fp["headers"]["sprite"], [dc.header_value("sprite", sprite())])
        self.assertEqual(sorted(fp["headers"]), ["granny", "particles", "sprite"])
        self.assertEqual(list(fp["files"]), ["data/hd/env/a.cloth"])
        self.assertEqual(sorted(fp["json"]), ["data/hd/layout/a.json", "data/local/lng/strings/ui.json"])
        self.assertTrue(fp["json"]["data/hd/layout/a.json"].startswith("keys:"))
        self.assertEqual(fp["magic"], {"data/hd/same.bin": b"unch".hex()})
        self.assertNotIn("data/global/dataversionbuild.txt", str(fp))

    def test_same_data_is_compatible(self):
        tree = fp_tree(self)
        code, out, _ = self.verify(self.schema_of(tree), tree)
        self.assertEqual(code, dc.EXIT_COMPATIBLE, out)
        self.assertIn("differ 0, added 0, removed 0", out)

    def test_content_only_changes_are_compatible_and_emit_a_policy_entry(self):
        schema, new = self.schema_of(fp_tree(self)), fp_tree(self, build="1100")
        new.put("data/global/excel/runes.txt", excel_txt(["Rune1", "Name", "T1Code1"], [["r02", "b", "x"]]))
        new.put("data/global/excel/runes.bin", excel_bin(5, 232))
        new.put("data/global/excel/itemscode.bin", b"\x07\x06\x00\x08\xee\x01")
        new.put("data/hd/layout/a.json", json.dumps({"dependencies": {"textures": [{"path": "y"}, {"path": "z"}]}}))
        new.put("data/hd/same.bin", b"unchanged, longer")
        new.put("data/hd/global/ui/a.sprite", sprite(width=9, tail=b"\1" * 32))
        new.put("data/hd/char/b.model", granny(body=b"\3" * 40))
        code, out, _ = self.verify(schema, new, "--policy-entry")
        self.assertEqual(code, dc.EXIT_COMPATIBLE, out)
        self.assertIn("schema build: 1000  data build: 1100", out)
        self.assertIn('[[data]]\nbuild = 1100\nstatus = "compatible"', out)
        self.assertIn("against the schema of build 1000", out)

    def test_format_changes_are_incompatible(self):
        cases = (("data/global/excel/runes.bin", excel_bin(1, 240), "record size 232 -> 240"),
                 ("data/hd/global/ui/a.sprite", sprite(version=32), "is not in the schema"),
                 ("data/hd/char/a.model", granny(revision=8), "is not in the schema"),
                 ("data/hd/env/a.cloth", struct.pack("<4I", 404, 0, 1296, 0), "header differs from the schema"))
        for rel, data, detail in cases:
            with self.subTest(rel=rel):
                schema, new = self.schema_of(fp_tree(self)), fp_tree(self)
                new.put(rel, data)
                code, out, _ = self.verify(schema, new, "--policy-entry", "--build", "1200")
                self.assertEqual(code, dc.EXIT_INCOMPATIBLE, out)
                self.assertIn(detail, out)
                self.assertIn('build = 1200\nstatus = "incompatible"', out)

    def test_column_change_or_removed_table_needs_review(self):
        schema = self.schema_of(fp_tree(self))
        new = fp_tree(self).put("data/global/excel/runes.txt", excel_txt(["Name", "Rune1"], [["a", "r"]]))
        code, out, err = self.verify(schema, new, "--policy-entry")
        self.assertEqual(code, dc.EXIT_REVIEW, out)
        self.assertIn("removed ['T1Code1']", out)
        self.assertNotIn("[[data]]", out)
        self.assertIn("resolve the REVIEW items", err)

        new = fp_tree(self)
        (new.root / "data/global/excel/runes.bin").unlink()
        code, out, _ = self.verify(schema, new)
        self.assertEqual(code, dc.EXIT_REVIEW, out)
        self.assertIn("REVIEW removed      data/global/excel/runes.bin", out)

    def test_code_table_gaining_a_record_layout_needs_review(self):
        schema = self.schema_of(fp_tree(self))
        code, out, _ = self.verify(schema, fp_tree(self).put("data/global/excel/itemscode.bin", excel_bin(2, 8)))
        self.assertEqual(code, dc.EXIT_REVIEW, out)
        self.assertIn("old: size is not count * record size; new: record size 8", out)

    def test_irregular_tables_need_review_unless_code_tables_keep_their_layout(self):
        base = fp_tree(self).put("data/global/excel/odd.bin", struct.pack("<I", 2) + b"\0" * 5)
        schema = self.schema_of(base)
        new = fp_tree(self).put("data/global/excel/odd.bin", struct.pack("<I", 2) + b"\0" * 7)
        code, out, _ = self.verify(schema, new)
        self.assertEqual(code, dc.EXIT_REVIEW, out)
        self.assertIn("odd.bin: old: size is not count * record size; new: size is not count * record size", out)
        self.assertNotIn("itemscode", out)

        new = fp_tree(self).put("data/global/excel/odd.bin", struct.pack("<I", 2) + b"\0" * 5)
        new.put("data/global/excel/itemscode.bin", b"\x07\x05")
        code, out, _ = self.verify(schema, new)
        self.assertEqual(code, dc.EXIT_REVIEW, out)
        self.assertIn("itemscode.bin: old: size is not count * record size; new: too short", out)

    def test_json_key_schema_and_unknown_magic_changes_need_review(self):
        schema = self.schema_of(fp_tree(self).put("data/hd/broken.json", b"{not json"))
        cases = (("data/hd/layout/a.json", json.dumps({"dependencies": {"meshes": []}}), "key schema differs"),
                 ("data/local/lng/strings/ui.json", json.dumps([{"id": 1, "Key": "a"}]), "key schema differs"),
                 ("data/hd/broken.json", b"{still not json", "key schema differs"),
                 ("data/hd/same.bin", b"CHANGED", "magic differs from the schema"))
        for rel, data, detail in cases:
            with self.subTest(rel=rel):
                new = fp_tree(self).put("data/hd/broken.json", b"{not json").put(rel, data)
                code, out, _ = self.verify(schema, new)
                self.assertEqual(code, dc.EXIT_REVIEW, out)
                self.assertIn(detail, out)
        new = fp_tree(self).put("data/hd/broken.json", b"{not json")
        self.assertEqual(self.verify(schema, new)[0], dc.EXIT_COMPATIBLE)
        (new.root / "data/hd/broken.json").unlink()
        code, out, _ = self.verify(schema, new)
        self.assertEqual(code, dc.EXIT_REVIEW)
        self.assertIn("REVIEW removed      data/hd/broken.json", out)

    def test_dropped_duplicate_column_needs_review(self):
        schema = self.schema_of(fp_tree(self).put("data/global/excel/dup.txt", excel_txt(["A", "B", "A"], [])))
        code, out, _ = self.verify(schema, fp_tree(self).put("data/global/excel/dup.txt", excel_txt(["B", "A"], [])))
        self.assertEqual(code, dc.EXIT_REVIEW, out)
        self.assertIn("columns added [] removed ['A']", out)

    def test_added_files_of_covered_families_do_not_block(self):
        schema = self.schema_of(fp_tree(self))
        new = fp_tree(self).put("data/global/excel/newtable.txt", excel_txt(["A"], []))
        new.put("data/hd/env/b.cloth", b"\1" * 16).put("data/hd/new.json", "{}").put("data/hd/new.bin", b"x")
        code, out, _ = self.verify(schema, new)
        self.assertEqual(code, dc.EXIT_COMPATIBLE, out)
        self.assertIn("added 4", out)

    def test_families_the_schema_does_not_cover_need_review(self):
        schema = self.schema_of(fp_tree(self))
        for rel, family in (("data/hd/a.texture", "texture"), ("data/hd/a.flac", "other:flac")):
            with self.subTest(rel=rel):
                code, out, _ = self.verify(schema, fp_tree(self).put(rel, b"TEXTURE!" + b"\0" * 8))
                self.assertEqual(code, dc.EXIT_REVIEW, out)
                self.assertIn("REVIEW %-12s (1 files): the schema has no files of this family" % family, out)

    def test_fingerprint_names_header_families_it_has_no_files_of(self):
        code, out, _ = call("fingerprint", fp_tree(self).root, "-o", Tree(self).root / "s.toml")
        self.assertEqual(code, dc.EXIT_COMPATIBLE)
        self.assertIn("note: no files of lod-desc, texture", out)

    def test_json_report(self):
        schema, new = self.schema_of(fp_tree(self)), fp_tree(self)
        new.put("data/global/excel/runes.bin", excel_bin(1, 240))
        code, out, _ = self.verify(schema, new, "--json")
        self.assertEqual(code, dc.EXIT_INCOMPATIBLE)
        rep = json.loads(out)
        self.assertEqual((rep["verdict"], rep["old_build"]), ("incompatible", 1000))
        self.assertEqual([f["family"] for f in rep["findings"]], ["excel-bin"])

    def test_toml_strings_round_trip(self):
        cols = ['quo"te', "back\\slash", "caf\xe9", "del\x7f", "tab\tin"]
        fp = {"schema": 1, "build": None, "build_key": "ab", "tables": {"data/global/excel/x.txt": {"columns": cols}},
              "headers": {}, "files": {}, "json": {}, "magic": {}}
        self.assertEqual(dc.load_schema(dc.schema_toml(fp))["tables"]["data/global/excel/x.txt"]["columns"], cols)

    def test_bad_schemas_are_input_errors(self):
        tree = fp_tree(self)
        good = self.schema_of(tree).read_text()
        bad = {"version": good.replace("schema = 1", "schema = 2"),
               "unknown key": good + "\nextra = 1\n",
               "table key": good.replace("record_size = 232", "rows = 232"),
               "record size zero": good.replace("record_size = 232", "record_size = 0"),
               "record size negative": good.replace("record_size = 232", "record_size = -4"),
               "record size bool": good.replace("record_size = 232", "record_size = true"),
               "record size text": good.replace("record_size = 232", 'record_size = "232"'),
               "layout": good.replace('layout = "irregular"', 'layout = "code"'),
               "columns not strings": good.replace('columns = ["Name"', 'columns = [1, "Name"'),
               "columns not a list": good.replace('columns = ["Name", "Rune1", "T1Code1"]', 'columns = "Name"'),
               "json path": good.replace("[json]", '[json]\n"data/hd/a.sprite" = "keys:00"'),
               "magic path": good.replace("[magic]", '[magic]\n"data/hd/a.json" = "00"'),
               "syntax": good + "\n[tables\n",
               "no tables": "schema = 1\n",
               "header family": good.replace("[headers]", '[headers]\n"cloth" = ["00"]'),
               "per-file path": good.replace("[files]", '[files]\n"data/hd/a.sprite" = "00"')}
        for name, text in bad.items():
            with self.subTest(name=name):
                path = Tree(self).root / "s.toml"
                path.write_text(text)
                code, _, err = self.verify(path, tree)
                self.assertEqual(code, dc.EXIT_USAGE, name)
                self.assertIn("schema", err)

    def test_fingerprint_needs_tables(self):
        code, _, err = call("fingerprint", Tree(self).put("data/hd/a.sprite", sprite()).root, "-o",
                            Tree(self).root / "s.toml")
        self.assertEqual(code, dc.EXIT_USAGE)
        self.assertIn("no Excel tables", err)


class InstallTests(unittest.TestCase):
    def install(self):
        t = Tree(self).put(".build.info", BUILD_INFO)
        for rel in ("Data/data/data.000", "Data/indices/a.index", "Data/config/ab/cd/abcd", "Data/ecache/0.idx",
                    "Data/osi/0.idx"):
            t.put(rel, b"x")
        return t

    def test_install_without_casclib_is_refused(self):
        t = self.install()
        code, _, err = call("verify", t.root, "--schema", t.root / "missing.toml")
        self.assertEqual(code, dc.EXIT_USAGE)
        self.assertIn("pass --casclib", err)
        code, _, err = call("fingerprint", t.root, "-o", Tree(self).root / "s.toml")
        self.assertEqual(code, dc.EXIT_USAGE)
        self.assertIn("pass --casclib", err)

    def test_loose_files_outside_casc_storage_are_reported(self):
        t = self.install()
        self.assertEqual(dc.loose_files(t.root), [])
        self.assertIsNone(dc.loose_note(t.root))
        t.put("Data/global/excel/base/armor.bin", b"x").put("Data/global/excel/runes.bin", b"x")
        self.assertEqual(dc.loose_files(t.root), ["Data/global/excel/base/armor.bin", "Data/global/excel/runes.bin"])
        self.assertIn("2 loose files under Data/ were not read", dc.loose_note(t.root))


if __name__ == "__main__":
    unittest.main()
