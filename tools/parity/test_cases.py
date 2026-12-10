"""Lane G case sources on an invented sigtable, an invented PE header and an invented trace; no real data."""

from __future__ import annotations

import json
import shutil
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

import cases_synth
import cases_trace
import parity_schema

BASE = 0x500000000
TEXT = (0x1000, 0x2000)
DATA = (0x2000, 0x3000)
SIZE = 0x3000
CLOCK_UNIX = 1_000_000_000_000


def i(size, t="uint32_t"):
    return {"kind": "int", "size": size, "type": t}


def ptr(const=False):
    return {"kind": "ptr", "type": "void *", "const": const}


def cstr(const=True):
    return {"kind": "cstr", "elem": 1, "max": 256, "const": const, "type": "const char *" if const else "char *"}


def fixed(size, const=False):
    return {"kind": "fixed", "size": size, "dump": size, "const": const, "type": "struct S *"}


def sig_entry(args=(), ret=None, variadic=False):
    return {"args": list(args), "ret": ret or {"kind": "void", "type": "void"}, "sret": False, "variadic": variadic}


INT4 = {"kind": "int", "size": 4, "type": "uint32_t"}
BOOL = {"kind": "int", "size": 1, "type": "bool"}
CSTR_RET = {"kind": "cstr", "elem": 1, "max": 256, "const": True, "type": "const char *"}


def invented_sig() -> dict:
    o = {str(n): sig_entry(ret=INT4) for n in (1, 2, 3, 7, 13, 126, 127, 2073, 2074)}
    o["1"] = sig_entry(ret=CSTR_RET)
    o["2"] = sig_entry(ret=BOOL)
    o["1344"] = sig_entry([ptr(True), i(4), ptr(True), i(4)], INT4)
    for n in (220, 221, 222):
        o[str(n)] = sig_entry([i(8, "intptr_t")] * 2)
    o["1200"] = sig_entry([i(1, "uint8_t")], INT4)
    o["1201"] = sig_entry([ptr(True)], CSTR_RET)
    o["1202"] = sig_entry([i(4)], CSTR_RET)
    o["1203"] = sig_entry([ptr(True)], INT4)
    o["1204"] = sig_entry([ptr(True), i(4)], INT4)
    o["1205"] = sig_entry([i(4)], CSTR_RET)
    o["168"] = sig_entry([i(8, "intptr_t")] * 4, {"kind": "int", "size": 8, "type": "intptr_t"})
    o["1025"] = sig_entry([BOOL])
    o["1038"] = sig_entry([i(4), cstr(), ptr(), ptr(), ptr(), i(8, "size_t"), ptr()])
    o["1040"] = sig_entry([i(1, "uint8_t"), cstr(), ptr()])
    for n in (1162, 1163, 1075):
        o[str(n)] = sig_entry([i(1, "uint8_t")])
    o["500"] = sig_entry([i(4), cstr()], INT4)
    o["501"] = sig_entry([fixed(8)], {"kind": "fixed", "size": 8, "dump": 8})
    o["502"] = sig_entry([ptr()], INT4)
    o["503"] = sig_entry([i(4)], {"kind": "ptr", "type": "void *"})
    o["504"] = sig_entry([i(4)], INT4, variadic=True)
    o["505"] = sig_entry([{"kind": "float", "type": "float"}, cstr(False)], INT4)
    o["600"] = sig_entry([i(4)], INT4)
    o["700"] = sig_entry([i(4), cstr(), ptr(), fixed(4)] + [i(4)] * 3 + [{"kind": "float", "type": "double"}],
                         INT4)
    o["701"] = sig_entry([cstr(False)], INT4)
    o["2040"] = sig_entry()
    o["2042"] = sig_entry([ptr(), i(8), {"kind": "wstr", "elem": 2, "max": 512, "const": True}, i(4)], INT4)
    return {"v": 1, "ordinals": o}


def invented_coverage() -> dict[int, dict]:
    areas = {1: "plugin", 2: "plugin", 3: "plugin", 7: "plugin", 13: "plugin", 126: "boot", 127: "boot",
             2073: "boot", 2074: "boot", 1344: "tables", 220: "render", 221: "render", 222: "render", 168: "boot",
             500: "units", 501: "units", 502: "units", 503: "ui", 504: "ui", 505: "session", 600: "save",
             700: "units", 701: "units", 2040: "boot", 2042: "boot"}
    for n in range(1200, 1206):
        areas[n] = "strings"
    for n in (1025, 1038, 1040, 1162, 1163, 1075):
        areas[n] = "tables"
    return {o: {"ordinal": o, "name": f"Fn{o}", "group": "g", "area": a, "class": "a"} for o, a in areas.items()}


def build_pe(base=BASE) -> bytes:
    pe = 0x40
    opt_size = 240
    data = bytearray(0x400)
    data[:2] = b"MZ"
    struct.pack_into("<I", data, 0x3C, pe)
    data[pe:pe + 4] = b"PE\0\0"
    struct.pack_into("<HHIIIHH", data, pe + 4, 0x8664, 2, 0, 0, 0, opt_size, 0x22)
    opt = pe + 24
    struct.pack_into("<H", data, opt, 0x20B)
    struct.pack_into("<Q", data, opt + 24, base)
    struct.pack_into("<I", data, opt + 56, SIZE)
    sec = opt + opt_size
    for n, (name, (lo, hi), chars) in enumerate(((b".text", TEXT, 0x60000020), (b".data", DATA, 0xC0000040))):
        off = sec + 40 * n
        data[off:off + 8] = name.ljust(8, b"\0")
        struct.pack_into("<IIII", data, off + 8, hi - lo, lo, 0, 0)
        struct.pack_into("<I", data, off + 36, chars)
    return bytes(data)


def h(v: int) -> str:
    return hex(v)


def call(seq, ordinal, a=(0, 0, 0, 0), s=(0,) * 8, x=(0,) * 4, depth=0, t=None, ret_addr=BASE + 0x1100, ins=None):
    rec = {"k": "call", "seq": seq, "tid": 7, "depth": depth, "ord": ordinal, "t": seq * 1000 if t is None else t,
           "a": [h(v) for v in a], "s": [h(v) for v in s], "x": [h(v) for v in x], "ret_addr": h(ret_addr)}
    if ins:
        rec["in"] = ins
    return rec


def ret(seq, ordinal, rax=1, out=None):
    rec = {"k": "ret", "seq": seq, "tid": 7, "ord": ordinal, "t": seq * 1000 + 1, "rax": h(rax), "x0": "0x0"}
    if out:
        rec["out"] = out
    return rec


def header(ordinals, data_exports=()):
    exports = [{"ord": o, "rva": h(0x1000 + o), "exec": True} for o in ordinals]
    exports += [{"ord": o, "rva": h(0x9000 + o), "exec": False} for o in data_exports]
    return {"k": "header", "v": 1, "shim": "test/1", "core_sha256": "00" * 32, "core_size": 1, "exports": exports,
            "pid": 1}


class SynthTest(unittest.TestCase):
    def setUp(self):
        self.sig = invented_sig()
        self.cov = invented_coverage()
        self.tmp = Path(tempfile.mkdtemp())

    def tearDown(self):
        shutil.rmtree(self.tmp)

    def assert_valid(self, cases):
        for c in cases:
            self.assertEqual(parity_schema.validate_case(c), [], c["case"])
        self.assertEqual(len({c["case"] for c in cases}), len(cases))

    def test_w1_batches_ids_and_deny(self):
        cases = cases_synth.generate(self.sig, self.cov, {13}, "W1", None)
        self.assert_valid(cases)
        self.assertNotIn(13, {c["ord"] for c in cases})
        batches = list(dict.fromkeys(c["batch"] for c in cases))
        self.assertEqual(batches, ["plugin/synthetic", "boot/synthetic", "render/synthetic"])
        first = cases[0]
        self.assertEqual((first["case"], first["ord"], first["source"]), ("plugin/synthetic/1/0000", 1, "synthetic"))
        self.assertEqual(first["ret"], {"kind": "cstr", "size": 256})
        c1344 = [c for c in cases if c["ord"] == 1344]
        self.assertEqual({c["area"] for c in c1344}, {"tables"})
        self.assertEqual({c["batch"] for c in c1344}, {"boot/synthetic"})
        self.assertTrue(all(c["args"][0] == {"k": "null"} for c in c1344))
        self.assertFalse(any(c["prelude"] for c in cases))

    def test_w2_preludes_first_and_overlays(self):
        lines = [
            {"k": "case", "ord": 168, "prelude": True, "args": [{"k": "int", "v": "0x10"}] * 4, "bufs": {}},
            {"k": "case", "ord": 1201, "args": [{"k": "buf", "buf": "b0"}], "bufs": {"b0": {"size": 16, "hex": "61"}}},
            {"k": "case", "ord": 1203, "args": [{"k": "null"}], "bufs": {}},
            {"k": "case", "ord": 500, "args": [], "bufs": {}},
        ]
        (self.tmp / "overlay-strings.jsonl").write_text("".join(json.dumps(r) + "\n" for r in lines))
        cases = cases_synth.generate(self.sig, self.cov, {1203}, "W2", self.tmp)
        self.assert_valid(cases)
        for batch in ("strings/synthetic", "tables/synthetic"):
            flags = [c["prelude"] for c in cases if c["batch"] == batch]
            self.assertEqual(flags, sorted(flags, reverse=True), batch)
        tables = [c for c in cases if c["batch"] == "tables/synthetic"]
        self.assertEqual([(c["ord"], c["prelude"]) for c in tables[:2]], [(168, True), (1025, True)])
        self.assertEqual(tables[0]["args"][0], {"k": "int", "v": "0x10"})
        self.assertEqual(sum(1 for c in cases if c["ord"] == 168), 1)
        strings = [c for c in cases if c["batch"] == "strings/synthetic"]
        self.assertEqual((strings[0]["ord"], strings[0]["args"]), (1200, [{"k": "int", "v": "0x0"}]))
        self.assertEqual(strings[-1]["bufs"], {"b0": {"size": 16, "hex": "61"}})
        self.assertNotIn(1203, {c["ord"] for c in cases})
        self.assertNotIn(500, {c["ord"] for c in cases})

    def test_w4_fully_typed_in_areas(self):
        self.sig["ordinals"]["13"] = sig_entry(ret=BOOL)
        self.sig["ordinals"]["601"] = sig_entry([i(4)], INT4)
        self.cov[601] = dict(self.cov[600], ordinal=601, area="plugin")
        cases = cases_synth.generate(self.sig, self.cov, {600}, "W4", None)
        self.assert_valid(cases)
        self.assertEqual(sorted({c["ord"] for c in cases}), [500, 501, 505, 601, 701])
        self.assertEqual(list(dict.fromkeys(c["batch"] for c in cases)),
                         ["plugin/synthetic", "session/synthetic", "units/synthetic"])
        everything = cases_synth.generate(self.sig, self.cov, set(), "W4", None)
        self.assertEqual(sorted({c["ord"] for c in everything}), [500, 501, 505, 600, 601, 701])

    def test_values(self):
        vals = cases_synth.arg_values
        self.assertEqual([v.arg["v"] for v in vals(BOOL)], ["0x0", "0x1"])
        self.assertEqual([v.arg["v"] for v in vals(i(1, "uint8_t"))], ["0x0", "0x1", "0xff", "0x2"])
        self.assertEqual([v.arg["v"] for v in vals(i(4))], ["0x0", "0x1", "0xffffffff", "0x2", "0x7fffffff"])
        strings = [v.arg["s"] for v in vals(cstr())]
        self.assertEqual(strings[:3], ["", "a", "abc"])
        self.assertEqual(len(strings[3]), 255)
        out = vals(cstr(False))
        self.assertTrue(all(v.arg == {"k": "buf"} and v.buf["size"] == 256 for v in out))
        self.assertEqual([v.buf["hex"] for v in vals(fixed(4))], ["", "a5a5a5a5", "00010203"])
        self.assertEqual(vals({"kind": "float", "type": "float"})[1].arg, {"k": "f32", "v": "0x3f800000"})
        self.assertEqual(vals({"kind": "float", "type": "double"})[1].arg, {"k": "f64", "v": "0x3ff0000000000000"})
        many = sig_entry([i(4)] * 10, INT4)
        self.assertEqual(len(cases_synth.ordinal_arg_sets(many)), cases_synth.MAX_CASES_PER_ORDINAL)

    def test_errors(self):
        with self.assertRaises(ValueError):
            cases_synth.generate(self.sig, self.cov, set(), "W3", None)
        del self.sig["ordinals"]["7"]
        with self.assertRaises(ValueError):
            cases_synth.generate(self.sig, self.cov, set(), "W1", None)


class TraceTest(unittest.TestCase):
    def setUp(self):
        self.sig = invented_sig()
        self.cov = invented_coverage()
        self.tmp = Path(tempfile.mkdtemp())
        self.image = self.tmp / "image.exe"
        self.image.write_bytes(build_pe())
        self.run = self.tmp / "20000101T000000Z"
        self.run.mkdir()
        marks = [{"k": "mark", "unix_ns": CLOCK_UNIX - 5, "phase": "boot", "note": "start"},
                 {"k": "mark", "unix_ns": CLOCK_UNIX + 50_000, "phase": "title", "note": "later"}]
        (self.run / "marks.jsonl").write_text("".join(json.dumps(m) + "\n" for m in marks))
        (self.run / "counts.json").write_text("{}")

    def tearDown(self):
        shutil.rmtree(self.tmp)

    def records(self):
        heap = 0x7000000
        text = "abc".encode().hex()
        recs = [
            header([500, 501, 502, 504, 505, 600, 700, 2042], data_exports=[900]),
            {"k": "clock", "t": 0, "unix_ns": CLOCK_UNIX},
            call(1, 500, a=(5, heap, 0, 0), ins={"1": {"p": h(heap), "n": 3, "hex": text}}),
            call(2, 502, a=(BASE + 0x2010, 0, 0, 0)),
            call(3, 502, a=(heap, 0, 0, 0)),
            call(4, 500, a=(5, heap, 0, 0), ins={"1": {"p": h(heap), "n": 3, "hex": text}}),
            call(5, 600, depth=1),
            call(6, 2042),
            call(7, 900),
            call(8, 504),
            call(9, 501, a=(heap, 0, 0, 0), ins={"0": {"p": h(heap), "n": 8, "hex": "11" * 8}}),
            call(10, 505, a=(0, 0, 0, 0), x=(0x3f800000aaaaaaaa, 0, 0, 0)),
            call(11, 600, a=(0xdead00000009, 0, 0, 0)),
            call(60, 700, a=(1, 0, BASE + 0x1500, heap), s=(2, 3, 4, 0x4000000000000000, 0, 0, 0, 0),
                 ins={"3": {"p": h(heap), "n": 4, "hex": "01020304"}}),
            call(12, 777),
            call(13, 500, a=(6, BASE + 0x2020, 0, 0), ins={"1": {"p": h(BASE + 0x2020), "n": 2, "hex": "6869"}}),
            {"k": "drop", "ord": 500, "tid": 7, "since_seq": 1, "count": 9},
            ret(9, 501, rax=heap, out={"0": {"p": h(heap), "n": 8, "hex": "22" * 8}}),
            ret(1, 500, rax=0x1_0000_0002),
            ret(60, 700, rax=3),
        ]
        return recs

    def write(self, recs, name="trace.jsonl", tail=""):
        (self.run / name).write_text("".join(json.dumps(r) + "\n" for r in recs) + tail)

    def test_cases_and_stats(self):
        self.write(self.records(), tail='{"k":"call","seq":')
        cases, stats = cases_trace.from_run(self.run, self.sig, self.cov, {600}, self.image)
        for c in cases:
            self.assertEqual(parity_schema.validate_case(c), [], c["case"])
        self.assertIsNone(stats["refused"])
        self.assertEqual(stats["calls"], 14)
        self.assertEqual(stats["dump_over_image"], 1)
        self.assertEqual(stats["cases"], len(cases))
        by = {int(c["source"].split("#")[1]): c for c in cases}
        self.assertEqual(sorted(by), [1, 2, 9, 10, 13, 60])
        self.assertEqual(by[13]["args"][1], {"k": "buf", "buf": "b0"})
        self.assertEqual([c["source"] for c in cases], [f"trace:{self.run.name}#{s}" for s in (1, 2, 9, 13, 10, 60)])
        c1 = by[1]
        self.assertEqual(c1["args"], [{"k": "int", "v": "0x5"}, {"k": "buf", "buf": "b0"}])
        self.assertEqual(c1["bufs"], {"b0": {"size": 256, "hex": "616263"}})
        self.assertEqual(c1["recorded"], {"rax": "0x100000002"})
        self.assertEqual(c1["batch"], f"units/trace:{self.run.name}/boot")
        self.assertEqual(by[2]["args"], [{"k": "img", "rva": "0x2010"}])
        self.assertNotIn("recorded", by[2])
        self.assertEqual(by[9]["recorded"]["out"], {"0": {"n": 8, "hex": "22" * 8}})
        self.assertEqual(by[10]["args"][0], {"k": "f32", "v": "0xaaaaaaaa"})
        self.assertEqual(by[10]["args"][1], {"k": "null"})
        c60 = by[60]
        self.assertEqual(c60["batch"], f"units/trace:{self.run.name}/title")
        self.assertEqual(c60["args"][2], {"k": "img", "rva": "0x1500"})
        self.assertEqual(c60["args"][3], {"k": "buf", "buf": "b0"})
        self.assertEqual(c60["args"][4:7], [{"k": "int", "v": h(v)} for v in (2, 3, 4)])
        self.assertEqual(c60["args"][7], {"k": "f64", "v": "0x4000000000000000"})
        sk = stats["skipped"]
        for reason, n in (("foreign_pointer", 1), ("duplicate", 1), ("reentrant", 0), ("denied", 2),
                          ("phase_export", 1), ("data_export", 1), ("variadic", 1), ("unknown_export", 1),
                          ("shim_cap", 9), ("torn_line", 1)):
            self.assertEqual(sk.get(reason, 0), n, reason)
        self.assertEqual(stats["by_ordinal"]["502"], {"foreign_pointer": 1})
        self.assertNotIn(600, {c["ord"] for c in cases})

    def test_reentrant_and_cap(self):
        recs = [header([500, 600]), {"k": "clock", "t": 0, "unix_ns": CLOCK_UNIX}, call(1, 600, depth=1)]
        recs += [call(10 + n, 600, a=(n, 0, 0, 0)) for n in range(5)]
        self.write(recs)
        cases, stats = cases_trace.from_run(self.run, self.sig, self.cov, set(), self.image, max_per_ordinal=3)
        self.assertEqual(len(cases), 3)
        self.assertEqual(stats["by_ordinal"]["600"], {"reentrant": 1, "cap": 2})

    def test_base_refused(self):
        recs = self.records()
        recs.append(call(99, 500, ret_addr=BASE + 0x2100))
        self.write(recs)
        cases, stats = cases_trace.from_run(self.run, self.sig, self.cov, set(), self.image)
        self.assertEqual((cases, stats["refused"]), ([], "image_base_unverified"))
        moved = self.tmp / "moved.exe"
        moved.write_bytes(build_pe(base=0x600000000))
        self.write(self.records())
        cases, stats = cases_trace.from_run(self.run, self.sig, self.cov, set(), moved)
        self.assertEqual((cases, stats["refused"]), ([], "image_base_unverified"))

    def test_missing_header_refused(self):
        self.write(self.records()[1:])
        self.assertEqual(cases_trace.from_run(self.run, self.sig, self.cov, set(), self.image)[1]["refused"],
                         "bad_header")

    def test_a_record_missing_a_field_refuses_the_run_naming_it(self):
        def without(kind, field):
            recs = self.records()
            del next(r for r in recs if r["k"] == kind and r.get("seq", 1) == 1)[field]
            return recs

        for kind, field in (("call", "ret_addr"), ("call", "ord"), ("call", "seq"), ("call", "t"), ("call", "a"),
                            ("ret", "rax"), ("clock", "unix_ns")):
            self.write(without(kind, field))
            cases, stats = cases_trace.from_run(self.run, self.sig, self.cov, set(), self.image)
            self.assertEqual((cases, stats["refused"]), ([], f"bad_record: {kind}.{field}"))
        recs = self.records()
        recs[2]["in"]["1"]["hex"] = "zz"
        self.write(recs)
        self.assertEqual(cases_trace.from_run(self.run, self.sig, self.cov, set(), self.image)[1]["refused"],
                         "bad_record: call.in")
        recs = self.records()
        next(r for r in recs if r["k"] == "ret" and r.get("seq") == 1)["out"] = {"0": {"n": 1, "hex": "zz"}}
        self.write(recs)
        self.assertEqual(cases_trace.from_run(self.run, self.sig, self.cov, set(), self.image)[1]["refused"],
                         "bad_record: ret.out")
        self.write(self.records())
        (self.run / "marks.jsonl").write_text('{"k":"mark","t":1}\n')
        self.assertEqual(cases_trace.from_run(self.run, self.sig, self.cov, set(), self.image)[1]["refused"],
                         "bad_record: mark.phase")

    def test_zst_matches_plain(self):
        if shutil.which("zstd") is None:
            self.skipTest("zstd is not on PATH")
        self.write(self.records())
        plain = cases_trace.from_run(self.run, self.sig, self.cov, set(), self.image)
        subprocess.run(["zstd", "-q", "--rm", str(self.run / "trace.jsonl")], check=True)
        self.assertTrue((self.run / "trace.jsonl.zst").is_file())
        self.assertEqual(cases_trace.from_run(self.run, self.sig, self.cov, set(), self.image), plain)
        (self.run / "trace.jsonl.zst").write_bytes(b"not zstd")
        self.assertEqual(cases_trace.from_run(self.run, self.sig, self.cov, set(), self.image)[1]["refused"],
                         "decompress_failed")


if __name__ == "__main__":
    unittest.main()
