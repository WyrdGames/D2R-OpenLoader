"""Parity surface tests on synthetic PE images; the private-input check skips unless OL_PARITY_* paths exist."""

import json
import os
import struct
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import surface
from private_case import PrivateTestCase
from pe_surface import PeError, read_surface

SECTION_RVA = 0x1000
SECTION_RAW = 0x400


class Blob:
    def __init__(self) -> None:
        self.buf = bytearray()

    def add(self, data: bytes, align: int = 8) -> int:
        self.buf += b"\0" * (-len(self.buf) % align)
        rva = SECTION_RVA + len(self.buf)
        self.buf += data
        return rva

    def put(self, rva: int, data: bytes) -> None:
        off = rva - SECTION_RVA
        self.buf[off:off + len(data)] = data


def version_node(key, value=b"", vtype=0, children=(), vlen=None):
    body = struct.pack("<HHH", 0, 0, vtype) + key.encode("utf-16-le") + b"\0\0"
    body += b"\0" * (-len(body) % 4) + value
    for child in children:
        body += b"\0" * (-len(body) % 4) + child
    if vlen is None:
        vlen = len(value) // 2 if vtype == 1 else len(value)
    return struct.pack("<HH", len(body), vlen) + body[4:]


def version_blob(strings):
    fixed = struct.pack("<13I", 0xFEEF04BD, 0x10000, (1 << 16) | 2, (3 << 16) | 4, (1 << 16) | 2, (3 << 16) | 4,
                        0, 0, 4, 2, 0, 0, 0)
    entries = [version_node(k, (v + "\0").encode("utf-16-le"), 1) for k, v in strings.items()]
    table = version_node("040904b0", children=entries, vtype=1)
    sfi = version_node("StringFileInfo", children=[table], vtype=1)
    var = version_node("VarFileInfo", vtype=1, children=[version_node("Translation", struct.pack("<HH", 0x409, 1200))])
    return version_node("VS_VERSION_INFO", fixed, 0, [sfi, var])


def build_pe(*, dll_name="Core.dll", exports=(), base=1, imports=None, version=None, pdb=None):
    """exports: list of (ordinal, name or None, forwarder or None); imports: {dll: [ordinal int or name str]}."""
    blob = Blob()
    dirs = [(0, 0)] * 16
    if exports:
        last = max(o for o, _, _ in exports)
        nfuncs = last - base + 1
        start = blob.add(b"\0" * 40, 4)
        name_rva = blob.add(dll_name.encode() + b"\0", 1)
        funcs = blob.add(b"\0" * 4 * nfuncs, 4)
        named = sorted((n, o) for o, n, _ in exports if n)
        names = blob.add(b"\0" * 4 * len(named), 4)
        ords = blob.add(b"\0" * 2 * len(named), 2)
        for o, _, fwd in exports:
            target = blob.add(fwd.encode() + b"\0", 1) if fwd else 0x5000 + o
            blob.put(funcs + 4 * (o - base), struct.pack("<I", target))
        for i, (n, o) in enumerate(named):
            blob.put(names + 4 * i, struct.pack("<I", blob.add(n.encode() + b"\0", 1)))
            blob.put(ords + 2 * i, struct.pack("<H", o - base))
        end = SECTION_RVA + len(blob.buf)
        blob.put(start, struct.pack("<IIHHIIIIIII", 0, 0x1234, 0, 0, name_rva, base, nfuncs, len(named), funcs,
                                    names, ords))
        dirs[0] = (start, end - start)
    if imports:
        desc = blob.add(b"\0" * 20 * (len(imports) + 1), 4)
        for i, (dll, entries) in enumerate(imports.items()):
            thunks = []
            for e in entries:
                if isinstance(e, int):
                    thunks.append((1 << 63) | e)
                else:
                    thunks.append(blob.add(struct.pack("<H", 0) + e.encode() + b"\0", 2))
            oft = blob.add(b"".join(struct.pack("<Q", t) for t in thunks) + b"\0" * 8, 8)
            dname = blob.add(dll.encode() + b"\0", 1)
            blob.put(desc + 20 * i, struct.pack("<IIIII", oft, 0, 0, dname, oft))
        dirs[1] = (desc, 20 * (len(imports) + 1))
    if version is not None:
        data = version_blob(version)
        res = blob.add(b"\0" * (16 + 8) * 3 + b"\0" * 16, 4)
        rel = lambda x: x - res
        data_rva = blob.add(data, 4)
        root, by_name, by_lang, leaf = res, res + 24, res + 48, res + 72
        blob.put(root, struct.pack("<IIHHHH", 0, 0, 0, 0, 0, 1) + struct.pack("<II", 16, 0x80000000 | rel(by_name)))
        blob.put(by_name, struct.pack("<IIHHHH", 0, 0, 0, 0, 0, 1) + struct.pack("<II", 1, 0x80000000 | rel(by_lang)))
        blob.put(by_lang, struct.pack("<IIHHHH", 0, 0, 0, 0, 0, 1) + struct.pack("<II", 0x409, rel(leaf)))
        blob.put(leaf, struct.pack("<IIII", data_rva, len(data), 0, 0))
        dirs[2] = (res, len(blob.buf) - (res - SECTION_RVA))
    if pdb is not None:
        cv = b"RSDS" + b"\0" * 20 + pdb.encode() + b"\0"
        cv_rva = blob.add(cv, 4)
        dbg = blob.add(b"\0" * 28, 4)
        blob.put(dbg, struct.pack("<IIHHIIII", 0, 0, 0, 0, 2, len(cv), cv_rva, SECTION_RAW + cv_rva - SECTION_RVA))
        dirs[6] = (dbg, 28)
    raw = bytes(blob.buf) + b"\0" * (-len(blob.buf) % 0x200)
    coff = struct.pack("<4sHHIIIHH", b"PE\0\0", 0x8664, 1, 0x5EED, 0, 0, 240, 0x2022)
    opt = bytearray(240)
    struct.pack_into("<H", opt, 0, 0x20B)
    struct.pack_into("<H", opt, 68, 2)
    struct.pack_into("<I", opt, 108, 16)
    for i, (rva, size) in enumerate(dirs):
        struct.pack_into("<II", opt, 112 + 8 * i, rva, size)
    section = struct.pack("<8sIIIIIIHHI", b".data", len(raw), SECTION_RVA, len(raw), SECTION_RAW, 0, 0, 0, 0,
                          0x40000040)
    header = bytearray(SECTION_RAW)
    header[0:2] = b"MZ"
    struct.pack_into("<I", header, 0x3C, 0x40)
    hdr = coff + bytes(opt) + section
    header[0x40:0x40 + len(hdr)] = hdr
    return bytes(header) + raw


OURS_TSV = (
    "# ordinal\tname\tgroup\tarea\tclass\n"
    "1\tAlpha\tg1\tstrings\ta\n"
    "2\tBeta\tg1\ttables\tb\n"
    "3\tGamma\tg2\ttables\tc\n"
    "5\tFwdThing\tk32\tboot\ta\n"
    "9\tOursOnly\tg2\tui\td\n"
)

REF_EXPORTS = [(1, "Alpha", None), (2, None, None), (3, "Gamma", None), (4, "Delta", None),
               (5, "FwdThing", "KERNEL32.FwdThing")]


class PeSurfaceTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def write(self, name, data):
        path = self.dir / name
        path.write_bytes(data)
        return path

    def test_exports_imports_version_pdb(self):
        s = read_surface(self.write("core.dll", build_pe(
            exports=REF_EXPORTS, imports={"KERNEL32.dll": ["CloseHandle", 7]},
            version={"ProductName": "Synthetic", "FileVersion": "9.9-test"}, pdb="C:\\x\\core.pdb")))
        self.assertTrue(s.is_dll)
        self.assertEqual(s.export_dll_name, "Core.dll")
        self.assertEqual([(e.ordinal, e.name, e.forwarder) for e in s.exports], REF_EXPORTS)
        self.assertEqual([(i.dll, i.ordinal, i.name) for i in s.imports],
                         [("KERNEL32.dll", None, "CloseHandle"), ("KERNEL32.dll", 7, None)])
        self.assertEqual(s.version_strings, {"ProductName": "Synthetic", "FileVersion": "9.9-test"})
        self.assertEqual(s.version_fixed["FileVersion"], "1.2.3.4")
        self.assertEqual(s.pdb_path, "C:\\x\\core.pdb")

    def test_ordinal_base(self):
        s = read_surface(self.write("b.dll", build_pe(exports=[(100, "A", None), (102, None, None)], base=100)))
        self.assertEqual([(e.ordinal, e.name) for e in s.exports], [(100, "A"), (102, None)])

    def test_rejects_non_pe(self):
        with self.assertRaises(PeError):
            read_surface(self.write("x.bin", b"not a pe" * 20))

    def test_build_classifies_against_ours(self):
        ref = read_surface(self.write("Core.dll", build_pe(exports=REF_EXPORTS)))
        twin = read_surface(self.write("Core2.dll", build_pe(dll_name="Core2.dll",
                                                            exports=REF_EXPORTS + [(60001, "Extra", None)])))
        image = read_surface(self.write("game.exe", build_pe(dll_name="game.exe",
                                                            imports={"CORE.DLL": [2, 4, "FwdThing", 77]})))
        ours = surface.load_ours(self.write("ours.tsv", OURS_TSV.encode()))
        rep = surface.build({"ref": ref, "twin": twin}, image, None, [], ours)

        s = rep["cores"]["ref"]["summary"]
        self.assertEqual(s["classes"], {"real": 2, "forwarded": 1, "stub": 1, "unbound": 0, "missing": 1})
        self.assertEqual(s["areas"]["tables"], {"real": 0, "forwarded": 1, "stub": 1, "unbound": 0, "missing": 0,
                                                "total": 2})
        self.assertEqual(s["areas"][surface.UNMAPPED]["missing"], 1)
        self.assertEqual([r["ordinal"] for r in rep["cores"]["ref"]["ours_not_in_reference"]], [9])

        imp = rep["image"]["by_core"]["ref"]
        self.assertEqual(imp["dll_names"], ["CORE.DLL"])
        self.assertEqual(imp["summary"]["classes"]["missing"], 2)
        self.assertEqual(imp["unresolved_in_reference"], 1)
        self.assertEqual(rep["image"]["by_core"]["twin"]["summary"]["total"], 0)

        comp = rep["compositions"][0]
        self.assertEqual((comp["ordinals_common"], comp["ordinals_only_b"], comp["ordinal_and_name_equal"]), (5, 1, 5))
        self.assertEqual(comp["names_only_b"], ["Extra"])
        self.assertTrue(comp["forwarders_equal"])
        self.assertIn("| ref exports | 5 | 2 | 1 | 1 | 0 | 1 | 0 |", surface.render_md(rep))

    def test_bad_class_rejected(self):
        with self.assertRaises(ValueError):
            surface.load_ours(self.write("bad.tsv", b"1\tA\tg\tarea\tz\n"))

    def test_main_writes_outputs_and_refuses_repo(self):
        core = self.write("Core.dll", build_pe(exports=REF_EXPORTS))
        ours = self.write("ours.tsv", OURS_TSV.encode())
        out = self.dir / "out"
        self.assertEqual(surface.main(["--core", f"ref={core}", "--ours", str(ours), "--out-dir", str(out)]), 0)
        self.assertEqual(json.loads((out / "surface.json").read_text())["cores"]["ref"]["summary"]["total"], 5)
        (self.dir / "tree" / ".git").mkdir(parents=True)
        self.assertEqual(surface.main(["--core", f"ref={core}", "--ours", str(ours), "--out-dir",
                                       str(self.dir / "tree" / "out")]), 2)
        self.assertFalse((self.dir / "tree" / "out").exists())


class PrivateInputTests(PrivateTestCase):
    def setUp(self):
        env = os.environ
        if not all(env.get(k) for k in ("OL_PARITY_CORES", "OL_PARITY_OURS")):
            self.skipTest("private inputs: set OL_PARITY_CORES and OL_PARITY_OURS (and optionally OL_PARITY_IMAGE)")
        named = [spec.partition("=")[2] for spec in surface._split(env["OL_PARITY_CORES"])]
        named += surface._split(env.get("OL_PARITY_EXTRA"))
        named += [env[k] for k in ("OL_PARITY_OURS", "OL_PARITY_IMAGE", "OL_PARITY_IMAGE_FILE") if env.get(k)]
        absent = [p for p in named if not Path(p).is_file()]
        if absent:
            self.skipTest(f"private inputs are absent: {', '.join(absent)}")

    def test_reference_cores_resolve(self):
        with tempfile.TemporaryDirectory() as tmp:
            self.assertEqual(surface.main(["--out-dir", tmp]), 0)
            rep = json.loads((Path(tmp) / "surface.json").read_text())
        for label, core in rep["cores"].items():
            self.assertGreater(core["summary"]["total"], 0, label)
        if rep["image"]:
            for label, b in rep["image"]["by_core"].items():
                self.assertEqual(b["unresolved_in_reference"], 0, label)


class PrivateInputSkipTests(unittest.TestCase):
    def test_absent_inputs_skip_before_asserting(self):
        with tempfile.TemporaryDirectory() as tmp:
            core = Path(tmp) / "Core.dll"
            core.write_bytes(build_pe(exports=REF_EXPORTS))
            absent = str(Path(tmp) / "absent")
            for env in ({"OL_PARITY_CORES": f"ref={absent}", "OL_PARITY_OURS": absent},
                        {"OL_PARITY_CORES": f"ref={core}", "OL_PARITY_OURS": absent},
                        {"OL_PARITY_CORES": f"ref={core}", "OL_PARITY_OURS": str(core), "OL_PARITY_IMAGE": tmp}):
                result = unittest.TestResult()
                with mock.patch.dict(os.environ, env, clear=True):
                    unittest.defaultTestLoader.loadTestsFromTestCase(PrivateInputTests).run(result)
                self.assertEqual((len(result.skipped), result.errors, result.failures), (1, [], []), env)


if __name__ == "__main__":
    unittest.main()
