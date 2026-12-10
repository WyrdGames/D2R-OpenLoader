"""Tests for diffcall and compare (lane F) with a fake worker: a Python script speaking PROTOCOL.md, run without Wine."""

from __future__ import annotations

import contextlib
import io
import json
import os
import sys
import tempfile
import time
import unittest
from pathlib import Path, PurePosixPath, PureWindowsPath
from unittest import mock

import compare as cmp
import diffcall
import parity_schema as ps
import private_out
import run_parity
from test_cases import build_pe, call, header, invented_sig

FAKE_WORKER = r'''
import json, os, sys, time
args = sys.argv[1:]
def opt(name, default=None):
    return args[args.index(name) + 1] if name in args else default
def host(p):
    return p[2:].replace("\\", "/") if p.startswith("Z:") else p
label = opt("--label")
spec = json.load(open(dict(kv.split("=", 1) for kv in opt("--driver-config").split(";"))["spec"]))
mine = spec.get("labels", {}).get(label, {})
out = host(opt("--out"))
log = open(spec["log"], "a")
log.write(json.dumps({"pid": os.getpid(), "label": label, "argv": args}) + "\n")
log.flush()
mode = "core-only" if "--core-only" in args else "image"
if "fatal" in mine:
    print(json.dumps({"k": "fatal", "exit": mine["fatal"], "why": "fake fatal"}), flush=True)
    sys.exit(mine["fatal"])
if "--serve" not in args:
    if not mine.get("no_worker_json"):
        os.makedirs(out, exist_ok=True)
        json.dump({"v": 1, "label": label, "mode": mode, "driver": opt("--driver"),
                   "core": {"path": opt("--core"), "base": "0x180000000"},
                   "image": {"path": opt("--image"), "sha256": "00", "base": "0x140000000", "size": "0x100000"},
                   "arena": {"base": "0x60000000000", "size": "0x4000000"}, "settle_ms": 0,
                   "phases": [{"phase": p, "status": "ok", "ms": 0} for p in mine.get("phases", ["load"])],
                   "volatile_pages": mine.get("volatile", []), "exit": 0,
                   **({"partial": True} if mine.get("partial") else {})}, open(os.path.join(out, "worker.json"), "w"))
    sys.exit(mine.get("exit", 0))
print(json.dumps({"k": "ready", "label": label, "mode": mode, "phases": {"load": "ok"}}), flush=True)
for line in sys.stdin:
    case = json.loads(line)
    log.write(json.dumps({"pid": os.getpid(), "label": label, "case": case["case"]}) + "\n")
    log.flush()
    b = dict(spec.get("default", {}))
    b.update(spec.get("ords", {}).get(str(case["ord"]), {}))
    b.update(mine.get("ords", {}).get(str(case["ord"]), {}))
    if "crash" in b:
        os._exit(b["crash"])
    if "hang" in b:
        time.sleep(b["hang"])
    if "garbage" in b:
        print(b["garbage"], flush=True)
        continue
    res = {"k": "result", "case": case["case"], "label": label, "status": "ok", "rax": b.get("rax", "0x0"),
           "xmm0": "0x0", "ret_ptr": None, "ret_deref": None,
           "bufs": {n: b.get("bufs", {}).get(n, v["hex"].ljust(2 * v["size"], "0")) for n, v in case["bufs"].items()},
           "image_writes": b.get("writes", []), "image_writes_total": len(b.get("writes", [])), "ms": 0.1}
    if b.get("timeout"):
        res = {"k": "result", "case": case["case"], "label": label, "status": "timeout", "ms": 2000}
    if "exc" in b:
        res = {"k": "result", "case": case["case"], "label": label, "status": "exception", "ms": 1,
               "exc": {"code": b["exc"], "space": "core", "rva": "0x10"}}
    if b.get("missing"):
        res = {"k": "result", "case": case["case"], "label": label, "status": "missing_export", "ms": 0}
    if "bad_case" in b:
        res = {"k": "result", "case": case["case"], "label": label, "status": "bad_case", "ms": 0,
               "reason": b["bad_case"]}
    if "ret_ptr" in b:
        res["ret_ptr"] = b["ret_ptr"]
    print(json.dumps(res), flush=True)
    if b.get("timeout"):
        sys.exit(66)
'''


def case(cid, ord_, batch="plugin/synthetic", prelude=False, ret=None, args=None, bufs=None, **kw):
    rec = {"k": "case", "case": cid, "ord": ord_, "area": batch.split("/")[0], "batch": batch, "prelude": prelude,
           "source": "synthetic", "args": args or [], "bufs": bufs or {}, "ret": ret or {"kind": "int", "size": 4}}
    rec.update(kw)
    return rec


def res(label="ref", status="ok", **kw):
    rec = {"k": "result", "case": "c", "label": label, "status": status, "ms": 0.1}
    if status == "ok":
        rec.update(rax="0x0", xmm0="0x0", ret_ptr=None, ret_deref=None, bufs={}, image_writes=[],
                   image_writes_total=0)
    rec.update(kw)
    return rec


OTHER = ("other", None, None)


def iw(rva: int, new: bytes, old: bytes | None = None, post: bytes = b"", slots: dict | None = None) -> dict:
    """One result image write; post is the qword-aligned post-write window, zeros by default.

    slots: qword index in the window -> (space, offset, ord); unnamed qwords are labelled ("other", None, None).
    """
    old = old if old is not None else bytes(len(new))
    start = rva & ~7
    if not post:
        post = bytes(rva - start) + new + bytes(-(rva + len(new)) % 8)
    labels = [(slots or {}).get(i, OTHER) for i in range(len(post) // 8)]
    return {"rva": hex(rva), "old": old.hex(), "new": new.hex(), "ctx_rva": hex(start), "ctx": post.hex(),
            "slots": [{"off": hex(start + 8 * i), "space": sp, "offset": off, "ord": o}
                      for i, (sp, off, o) in enumerate(labels)]}


def bulk(rva: int, n: int, fnv: str) -> dict:
    return {"rva": hex(rva), "len": n, "fnv_new": fnv, "slots": []}


def wres(*writes: dict, **kw) -> dict:
    r = res(image_writes=list(writes), image_writes_total=len(writes), **kw)
    assert ps.validate_result(r) == [], ps.validate_result(r)
    return r


def verdict(c, ref, ours, sig=None, **kw):
    call = cmp.compare(c, {"ref": ref, "ours": ours}, sig, "ref", **kw)
    assert ps.validate_call(call) == [], ps.validate_call(call)
    v = call["verdicts"]["ours"]
    return v["status"], v["detail"]


class CompareTests(unittest.TestCase):
    def test_int_is_compared_at_its_size(self):
        c = case("c", 1)
        self.assertEqual(verdict(c, res(rax="0xffffffff00000005"), res(rax="0x5"))[0], "match")
        self.assertEqual(verdict(c, res(rax="0x5"), res(rax="0x6")), ("differ", "ret: ref 0x5, ours 0x6"))

    def test_bool_compares_low_byte_truth(self):
        sig = {"ret": {"kind": "int", "size": 1, "type": "bool"}, "args": []}
        self.assertEqual(verdict(case("c", 1), res(rax="0x1"), res(rax="0xff"), sig)[0], "match")
        self.assertEqual(verdict(case("c", 1), res(rax="0x100"), res(rax="0x1"), sig)[0], "differ")

    def test_void_skips_the_return(self):
        sig = {"ret": {"kind": "void"}, "args": []}
        self.assertEqual(verdict(case("c", 1), res(rax="0x1"), res(rax="0x2"), sig)[0], "match")

    def test_float_is_bitwise(self):
        c = case("c", 1, ret={"kind": "f32", "size": 4})
        self.assertEqual(verdict(c, res(xmm0="0x13f800000"), res(xmm0="0x3f800000"))[0], "match")
        self.assertEqual(verdict(c, res(xmm0="0x80000000"), res(xmm0="0x0"))[0], "differ")

    def test_ptr_by_space(self):
        c = case("c", 1, ret={"kind": "ptr", "size": 8})
        img = {"space": "image", "rva": "0x10", "ord": None}
        self.assertEqual(verdict(c, res(rax="0x140000010", ret_ptr=img), res(rax="0x150000010", ret_ptr=img))[0],
                         "match")
        heap = {"space": "heap", "rva": None, "ord": None}
        self.assertEqual(verdict(c, res(rax="0x1234", ret_ptr=heap), res(rax="0x9999", ret_ptr=heap)),
                         ("opaque", "opaque: ret heap"))
        core = lambda o: {"space": "core", "rva": "0x50", "ord": o}
        self.assertEqual(verdict(c, res(ret_ptr=core(7)), res(ret_ptr=core(7)))[0], "match")
        self.assertEqual(verdict(c, res(ret_ptr=core(7)), res(ret_ptr=core(8))), ("differ", "ret: ref core:7, ours core:8"))
        self.assertEqual(verdict(c, res(ret_ptr=core(None)), res(ret_ptr=core(None))), ("opaque", "opaque: ret core"))
        self.assertEqual(verdict(c, res(ret_ptr={"space": "null", "rva": None, "ord": None}), res(ret_ptr=img))[0],
                         "differ")

    def test_ret_other_compares_rax_by_value(self):
        c = case("c", 1, ret={"kind": "ptr", "size": 8})
        other = {"space": "other", "rva": None, "ord": None}
        self.assertEqual(verdict(c, res(rax="0x7ff000", ret_ptr=other), res(rax="0x7ff008", ret_ptr=other)),
                         ("differ", "ret: ref raw:0x7ff000, ours raw:0x7ff008"))
        self.assertEqual(verdict(c, res(rax="0x7ff000", ret_ptr=other), res(rax="0x7ff000", ret_ptr=other)),
                         ("match", None))
        self.assertEqual(verdict(c, res(rax="0x5", ret_ptr=None), res(rax="0x6", ret_ptr=None))[0], "differ")

    def test_opaque_spaces_never_match_across_spaces(self):
        c = case("c", 1, ret={"kind": "ptr", "size": 8})
        sp = lambda s: {"space": s, "rva": "0x10" if s == "alloc" else None, "ord": None}
        self.assertEqual(verdict(c, res(ret_ptr=sp("alloc")), res(ret_ptr=sp("alloc"))), ("opaque", "opaque: ret alloc"))
        self.assertEqual(verdict(c, res(ret_ptr=sp("heap")), res(ret_ptr=sp("alloc")))[0], "differ")
        self.assertEqual(verdict(c, res(rax="0x1", ret_ptr=sp("heap")), res(rax="0x1", ret_ptr=sp("other")))[0],
                         "differ")

    def test_opaque_with_concrete_evidence_is_a_match(self):
        c = case("c", 1, ret={"kind": "ptr", "size": 8}, args=[{"k": "buf", "buf": "b0"}],
                 bufs={"b0": {"size": 4, "hex": ""}})
        heap = {"space": "heap", "rva": None, "ord": None}
        a = res(rax="0x1234", ret_ptr=heap, bufs={"b0": "01020304"})
        b = res(rax="0x9999", ret_ptr=heap, bufs={"b0": "01020304"})
        self.assertEqual(verdict(c, a, b), ("match", "match-opaque: ret heap"))

    def test_cstr_compares_to_the_terminator(self):
        sig = {"ret": {"kind": "cstr", "max": 256}, "args": []}
        p = {"space": "image", "rva": "0x10", "ord": None}
        same = verdict(case("c", 1), res(ret_ptr=p, ret_deref="61620041"), res(ret_ptr=p, ret_deref="61620042"), sig)
        self.assertEqual(same[0], "match")
        self.assertEqual(verdict(case("c", 1), res(ret_deref="616200"), res(ret_deref="616300"), sig)[0], "differ")
        wsig = {"ret": {"kind": "wstr"}, "args": []}
        self.assertEqual(verdict(case("c", 1), res(ret_deref="610000007a00"), res(ret_deref="610000007b00"), wsig)[0],
                         "match")

    def test_bufs_byte_for_byte_and_string_typed(self):
        c = case("c", 1, args=[{"k": "buf", "buf": "b0"}], bufs={"b0": {"size": 4, "hex": ""}})
        status, detail = verdict(c, res(bufs={"b0": "41420000"}), res(bufs={"b0": "41430000"}))
        self.assertEqual((status, detail), ("differ", "buf b0[0x1]: ref 420000, ours 430000"))
        sig = {"ret": {"kind": "int", "size": 4}, "args": [{"kind": "cstr", "const": False}]}
        self.assertEqual(verdict(c, res(bufs={"b0": "41004242"}), res(bufs={"b0": "41000000"}), sig)[0], "match")
        self.assertEqual(verdict(c, res(bufs={"b0": "41004242"}), res(bufs={"b0": "41000000"}))[0], "differ")

    def test_sret_buffer_is_argument_zero(self):
        sig = {"ret": {"kind": "sret", "size": 8}, "sret": True, "args": [{"kind": "cstr"}]}
        c = case("c", 1, ret={"kind": "ptr", "size": 8},
                 args=[{"k": "buf", "buf": "r"}, {"k": "buf", "buf": "s"}],
                 bufs={"r": {"size": 4, "hex": ""}, "s": {"size": 4, "hex": ""}})
        arena = {"space": "arena", "rva": "0x0", "ord": None}
        a = res(ret_ptr=arena, bufs={"r": "01020304", "s": "41000000"})
        self.assertEqual(verdict(c, a, res(ret_ptr=arena, bufs={"r": "01020304", "s": "4100ffff"}), sig)[0], "match")
        self.assertEqual(verdict(c, a, res(ret_ptr=arena, bufs={"r": "01020305", "s": "41000000"}), sig)[0], "differ")

    def test_image_writes_exclude_volatile_pages(self):
        c = case("c", 1)
        a = res(image_writes=[iw(0x2010, b"\x01")], image_writes_total=1)
        b = res(image_writes=[iw(0x2010, b"\x02")], image_writes_total=1)
        self.assertEqual(verdict(c, a, b), ("differ", "image writes differ at 0x2010"))
        self.assertEqual(verdict(c, a, b, volatile={0x2000})[0], "match")
        self.assertEqual(verdict(c, a, res())[0], "differ")

    def test_image_slots_compare_by_worker_label(self):
        void = {"ret": {"kind": "void"}, "args": []}
        c = case("c", 1)
        q = lambda v, label: wres(iw(0x3000, v.to_bytes(8, "little"), slots={0: label}))
        core7 = ("core", "0x100", 7)
        self.assertEqual(verdict(c, q(0x180000100, core7), q(0x190000100, core7)), ("match", None))
        self.assertEqual(verdict(c, q(0x180000100, core7), q(0x190000100, ("core", "0x100", 8))),
                         ("differ", "image writes differ at 0x3000"))
        self.assertEqual(verdict(c, q(0x180000100, core7), q(0x140000100, ("image", "0x100", None)))[0], "differ")
        img = lambda off: ("image", off, None)
        self.assertEqual(verdict(c, q(0x140000200, img("0x200")), q(0x140000200, img("0x200")))[0], "match")
        self.assertEqual(verdict(c, q(0x140000200, img("0x200")), q(0x140000208, img("0x208")))[0], "differ")
        arena = lambda off: ("arena", off, None)
        self.assertEqual(verdict(c, q(0x60000000010, arena("0x10")), q(0x60000000010, arena("0x10")))[0], "match")
        heap = ("heap", None, None)
        self.assertEqual(verdict(c, q(0x2000000, heap), q(0x3000000, heap), void), ("opaque", "opaque: image heap"))
        self.assertEqual(verdict(c, q(0x2000000, heap), q(0x3000000, heap)), ("match", "match-opaque: image heap"))
        self.assertEqual(verdict(c, q(0x2000000, heap), q(0x3000000, ("alloc", "0x10", None)), void)[0], "differ")
        host = ("host", "0x10", None)
        self.assertEqual(verdict(c, q(0x7ff000010, host), q(0x7ff100010, host))[0], "differ")
        self.assertEqual(verdict(c, q(0x7ff000010, host), q(0x7ff000010, host))[0], "match")
        self.assertEqual(verdict(c, q(0x5, OTHER), q(0x6, OTHER))[0], "differ")

    def test_void_heap_pointer_with_unchanged_ctx_neighbours_is_opaque(self):
        void = {"ret": {"kind": "void"}, "args": []}
        heap = ("heap", None, None)
        neighbours = bytes(range(1, 25))
        q = lambda v: wres(iw(0x3000, v.to_bytes(8, "little"), post=v.to_bytes(8, "little") + neighbours,
                              slots={0: heap}))
        self.assertEqual(verdict(case("c", 1), q(0x2000000), q(0x3000000), void), ("opaque", "opaque: image heap"))

    def test_slot_written_on_one_side_compares_by_value(self):
        heap = ("heap", None, None)
        a = wres(iw(0x3000, (0x2000000).to_bytes(8, "little"), slots={0: heap}))
        self.assertEqual(verdict(case("c", 1), a, wres())[0], "differ")

    def test_low_byte_pointer_writes_use_the_slot_label(self):
        before = (0x140001000).to_bytes(8, "little")

        def low(v: int, label) -> dict:
            post = v.to_bytes(8, "little")
            lo, hi = 1, 4
            self.assertEqual(before[:lo] + before[hi:], post[:lo] + post[hi:])
            return wres(iw(0x3000 + lo, post[lo:hi], before[lo:hi], post, slots={0: label}))

        c = case("c", 1)
        self.assertEqual(verdict(c, low(0x140100100, ("core", "0x100", 7)), low(0x140200100, ("core", "0x100", 7)))[0],
                         "match")
        self.assertEqual(verdict(c, low(0x140100100, ("core", "0x100", 7)), low(0x140200200, ("core", "0x200", 9))),
                         ("differ", "image writes differ at 0x3000"))

    def test_bulk_writes_compare_len_and_fnv(self):
        c = case("c", 1)
        b1 = bulk(0x10000, 5000, "0xabc")
        self.assertEqual(verdict(c, wres(b1), wres(bulk(0x10000, 5000, "0xabc"))), ("match", None))
        self.assertEqual(verdict(c, wres(b1), wres(bulk(0x10000, 5000, "0xabd"))),
                         ("differ", "image bulk write at 0x10000: ref len 5000 fnv 0xabc, ours len 5000 fnv 0xabd"))
        self.assertEqual(verdict(c, wres(b1), wres(bulk(0x10000, 5008, "0xabc")))[0], "differ")
        self.assertEqual(verdict(c, wres(b1), wres()), ("differ", "image bulk write at 0x10000 on ref only"))
        self.assertEqual(verdict(c, wres(), wres(b1)), ("differ", "image bulk write at 0x10000 on ours only"))
        self.assertEqual(verdict(c, wres(b1), wres(), volatile={0x10000, 0x11000})[0], "match")

    def test_bad_case(self):
        c = case("c", 1)
        bad = res(status="bad_case", reason="buf b9 not in bufs")
        self.assertEqual(verdict(c, res(), bad), ("bad_case", "this core rejected the case: buf b9 not in bufs"))
        self.assertEqual(verdict(c, bad, res())[0], "bad_case")

    def test_truncated_image_writes(self):
        many = [iw(0x1000 + 16 * i, b"\x01") for i in range(64)]
        self.assertEqual(verdict(case("c", 1), res(image_writes=many, image_writes_total=70),
                                 res(image_writes=many, image_writes_total=71)),
                         ("differ", "image: 70 write runs on ref, 71 on ours"))

    def test_fault_statuses(self):
        c = case("c", 1)
        exc = lambda code: res(status="exception", exc={"code": code, "space": "core", "rva": "0x1"})
        self.assertEqual(verdict(c, exc("0xc0000005"), exc("0xc0000005"))[0], "match")
        self.assertEqual(verdict(c, exc("0xc0000005"), exc("0xc0000094"))[0], "crash")
        self.assertEqual(verdict(c, res(), exc("0xc0000005"))[0], "crash")
        self.assertEqual(verdict(c, exc("0xc0000005"), res())[0], "differ")
        self.assertEqual(verdict(c, res(), res(status="timeout"))[0], "timeout")
        self.assertEqual(verdict(c, res(status="timeout"), res(status="timeout"))[0], "match")
        self.assertEqual(verdict(c, res(status="timeout"), res())[0], "differ")
        self.assertEqual(verdict(c, res(), res(status="missing_export"))[0], "unimplemented")
        self.assertEqual(verdict(c, res(), res(status="denied"))[0], "denied")
        self.assertEqual(verdict(c, res(), None)[0], "n/a")
        self.assertEqual(verdict(c, None, res())[0], "n/a")
        self.assertEqual(verdict(c, res(status="missing_export"), res())[0], "n/a")

    def test_fidelity_against_the_recording(self):
        c = case("c", 1, args=[{"k": "buf", "buf": "b0"}], bufs={"b0": {"size": 4, "hex": ""}},
                 recorded={"rax": "0x100000001", "out": {"0": {"n": 2, "hex": "4142"}}})
        call = lambda r: cmp.compare(c, {"ref": r, "ours": r}, None, "ref")["fidelity"]
        self.assertEqual(call(res(rax="0x1", bufs={"b0": "41420000"})), "recorded_match")
        self.assertEqual(call(res(rax="0x2", bufs={"b0": "41420000"})), "recorded_differ")
        self.assertEqual(call(res(rax="0x1", bufs={"b0": "41430000"})), "recorded_differ")
        self.assertEqual(call(res(status="exception", exc={"code": "0x1", "space": "other", "rva": None})),
                         "recorded_differ")
        self.assertIsNone(cmp.compare(case("c", 1), {"ref": res()}, None, "ref")["fidelity"])


class WorkerFixture(unittest.TestCase):
    """A temp root with fake-worker stages for ref, ours (image) and rr (core-only)."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.out = self.root / "out"
        self.out.mkdir()
        self.log = self.root / "log.jsonl"
        self.allow = self.root / "allow.txt"
        self.allow.write_text("1 pure getter\n# comment\n")

    def tearDown(self):
        self.tmp.cleanup()

    def config(self, spec: dict) -> dict:
        spec = dict(spec, log=str(self.log))
        (self.root / "spec.json").write_text(json.dumps(spec))
        cores = {}
        for label, mode in (("ref", "image"), ("ours", "image"), ("rr", "core-only")):
            stage = self.root / "stage" / label
            stage.mkdir(parents=True, exist_ok=True)
            (stage / diffcall.WORKER_EXE).write_text(FAKE_WORKER)
            (stage / f"{label}.dll").write_bytes(b"MZ")
            cores[label] = {"stage": str(stage), "driver": "handoff", "core": f"{label}.dll", "mode": mode,
                            "driver_config": f"spec={self.root / 'spec.json'}"}
        cores["rr"].update(allow=str(self.allow), na_reason="image build differs")
        (self.root / "img.pe").write_bytes(b"MZ")
        return {"v": 1, "wine": [sys.executable], "env": {"FAKE_ENV": "1"},
                "image": {"path": str(self.root / "img.pe"), "sha256": "ab", "import_name": "core.dll"},
                "game_dir": str(self.root), "reference": "ref", "cores": cores}

    def tier2(self, cfg: dict, out: Path | None = None) -> diffcall.Tier2Run:
        return diffcall.run_tier2(cfg, private_out.new_dir((out or self.out) / "workers"))

    def tier3(self, cases: list[dict], cfg: dict, jobs: int) -> Path:
        return diffcall.run(cases, cfg, self.out, jobs, private_out.new_dir(self.out / "workers-t3"))

    def log_lines(self) -> list[dict]:
        return [json.loads(line) for line in self.log.read_text().splitlines()]

    def calls(self, path: Path) -> dict[str, dict]:
        rows = [json.loads(line) for line in path.read_text().splitlines()]
        for row in rows:
            self.assertEqual(ps.validate_call(row), [])
        return {row["case"]: row for row in rows}


class DiffcallTests(WorkerFixture):
    def test_worker_command(self):
        cfg = self.config({})
        argv, env, cwd = diffcall.worker_command(cfg, "ref", self.out / "w", serve=True)
        self.assertEqual(argv[:2], [sys.executable, str(self.root / "stage" / "ref" / diffcall.WORKER_EXE)])
        image = str((self.root / "img.pe").resolve())
        self.assertEqual(argv[argv.index("--image") + 1], image if os.name == "nt" else "Z:" + image.replace("/", "\\"))
        self.assertEqual(argv[argv.index("--import-name") + 1], "core.dll")
        self.assertIn("--serve", argv)
        self.assertEqual(env["FAKE_ENV"], "1")
        self.assertEqual(cwd, self.root / "stage" / "ref")
        rr, _, _ = diffcall.worker_command(cfg, "rr", self.out / "w", serve=False)
        self.assertIn("--core-only", rr)
        self.assertNotIn("--image", rr)
        self.assertNotIn("--serve", rr)

    def test_windows_path(self):
        self.assertEqual(diffcall.windows_path(PureWindowsPath("C:/work/img.pe")), "C:\\work\\img.pe")
        self.assertEqual(diffcall.windows_path(PureWindowsPath("//host/share/img.pe")), "\\\\host\\share\\img.pe")
        self.assertEqual(diffcall.windows_path(PurePosixPath("/work/img.pe")), "Z:\\work\\img.pe")

    def test_batches_put_preludes_first(self):
        got = diffcall.batches([case("a", 1), case("b", 2, batch="x/s"), case("p", 3, prelude=True)])
        self.assertEqual({k: [c["case"] for c in v] for k, v in got.items()},
                         {"plugin/synthetic": ["p", "a"], "x/s": ["b"]})
        with self.assertRaises(ValueError):
            diffcall.batches([case("a", 1), case("a", 2)])

    def test_tier2(self):
        cfg = self.config({"labels": {"ref": {"volatile": ["0x5000"]}}})
        run = self.tier2(cfg)
        self.assertEqual(list(run.dirs), ["ref", "ours"])
        self.assertEqual(run.exits, {"ref": 0, "ours": 0})
        self.assertTrue((run.dirs["ref"] / "worker.json").is_file())
        self.assertFalse(any("--serve" in r["argv"] for r in self.log_lines()))
        cfg = self.config({"labels": {"ours": {"no_worker_json": True}}})
        with self.assertRaisesRegex(RuntimeError, "ours wrote no worker.json"):
            self.tier2(cfg, self.root / "out2")

    def test_run_match_differ_crash_timeout_na(self):
        cfg = self.config({
            "default": {"rax": "0x1"},
            "labels": {"ours": {"ords": {"2": {"rax": "0x2"}, "3": {"crash": 5}, "4": {"timeout": True},
                                         "6": {"missing": True}}}},
        })
        cases = [case("A/p", 100, batch="A/s", prelude=True), case("A/1", 1, batch="A/s"),
                 case("A/2", 2, batch="A/s"), case("A/3", 3, batch="A/s"), case("A/4", 4, batch="A/s"),
                 case("A/5", 5, batch="A/s"), case("A/6", 6, batch="A/s"),
                 case("B/1", 1, batch="B/s"), case("B/7", 7, batch="B/s")]
        t0 = time.monotonic()
        calls = self.calls(self.tier3(cases, cfg, 2))
        self.assertLess(time.monotonic() - t0, 20)
        status = {cid: row["verdicts"]["ours"]["status"] for cid, row in calls.items()}
        self.assertEqual(status, {"A/p": "match", "A/1": "match", "A/2": "differ", "A/3": "crash", "A/4": "timeout",
                                  "A/5": "match", "A/6": "unimplemented", "B/1": "match", "B/7": "match"})
        self.assertEqual(calls["A/3"]["verdicts"]["ours"]["detail"], "ref ok, ours raised 0x5 in other (worker died)")
        self.assertEqual(calls["A/3"]["results"], {"ref": "ok", "ours": "exception", "rr": None})
        self.assertEqual(calls["A/1"]["verdicts"]["rr"], {"status": "match", "detail": None})
        self.assertEqual(calls["A/2"]["verdicts"]["rr"], {"status": "n/a", "detail": "image build differs"})
        self.assertEqual(list(calls), [c["case"] for c in cases])

        served = [r for r in self.log_lines() if r["label"] == "ours" and "case" in r]
        pids: dict[int, list[str]] = {}
        for r in served:
            pids.setdefault(r["pid"], []).append(r["case"])
        a_runs = [v for v in pids.values() if v[0] == "A/p"]
        self.assertEqual(a_runs, [["A/p", "A/1", "A/2", "A/3"], ["A/p", "A/4"], ["A/p", "A/5", "A/6"]])
        rr_cases = [r["case"] for r in self.log_lines() if r["label"] == "rr" and "case" in r]
        self.assertEqual(sorted(rr_cases), ["A/1", "B/1"])

    def test_fatal_worker_marks_cases_na(self):
        cfg = self.config({"labels": {"ours": {"fatal": 61}}})
        calls = self.calls(self.tier3([case("a", 1), case("b", 2)], cfg, 1))
        self.assertEqual(calls["a"]["verdicts"]["ours"],
                         {"status": "n/a", "detail": "ours worker fatal exit 61: fake fatal"})
        self.assertIsNone(calls["a"]["results"]["ours"])

    def test_reference_fatal_sets_reason(self):
        cfg = self.config({"labels": {"ref": {"fatal": 63}}})
        calls = self.calls(self.tier3([case("a", 1)], cfg, 1))
        self.assertEqual(calls["a"]["reason"], "ref worker fatal exit 63: fake fatal")
        self.assertEqual(calls["a"]["verdicts"]["ours"]["status"], "n/a")

    def test_hung_worker_is_killed(self):
        cfg = self.config({"labels": {"ours": {"ords": {"2": {"hang": 30}}}}})
        with mock.patch.object(diffcall, "CALL_TIMEOUT_S", 1.0):
            calls = self.calls(self.tier3([case("a", 2), case("b", 1)], cfg, 1))
        self.assertEqual(calls["a"]["verdicts"]["ours"]["status"], "timeout")
        self.assertEqual(calls["b"]["verdicts"]["ours"]["status"], "match")

    def test_volatile_pages_from_tier2_are_excluded(self):
        w = [iw(0x5010, b"\x01")]
        cfg = self.config({"labels": {"ref": {"volatile": ["0x5000"], "ords": {"1": {"writes": w}}}}})
        (self.out / "patchsites.json").write_text(json.dumps({"volatile_pages": {"ref": ["0x5000"], "ours": []}}))
        calls = self.calls(self.tier3([case("a", 1)], cfg, 1))
        self.assertEqual(calls["a"]["verdicts"]["ours"]["status"], "match")
        (self.out / "patchsites.json").unlink()
        calls = self.calls(self.tier3([case("a", 1)], cfg, 1))
        self.assertEqual(calls["a"]["verdicts"]["ours"]["status"], "differ")

    def test_bad_case_result_keeps_the_worker(self):
        cfg = self.config({"labels": {"ours": {"ords": {"2": {"bad_case": "arg 3 out of range"}}}}})
        calls = self.calls(self.tier3([case("a", 2), case("b", 1)], cfg, 1))
        self.assertEqual(calls["a"]["verdicts"]["ours"],
                         {"status": "bad_case", "detail": "this core rejected the case: arg 3 out of range"})
        self.assertEqual(calls["a"]["results"]["ours"], "bad_case")
        self.assertEqual(calls["b"]["verdicts"]["ours"]["status"], "match")
        pids = {r["pid"] for r in self.log_lines() if r["label"] == "ours" and "case" in r}
        self.assertEqual(len(pids), 1)

    def test_protocol_error_abandons_only_that_batch(self):
        cfg = self.config({"labels": {"ours": {"ords": {"2": {"garbage": "not json"}}}}})
        cases = [case("A/1", 1, batch="A/s"), case("A/2", 2, batch="A/s"), case("A/3", 3, batch="A/s"),
                 case("B/1", 1, batch="B/s")]
        calls = self.calls(self.tier3(cases, cfg, 1))
        status = {cid: row["verdicts"]["ours"]["status"] for cid, row in calls.items()}
        self.assertEqual(status, {"A/1": "match", "A/2": "crash", "A/3": "unreplayable", "B/1": "match"})
        self.assertIn("non-JSON line", calls["A/2"]["verdicts"]["ours"]["detail"])
        self.assertTrue(calls["A/3"]["verdicts"]["ours"]["detail"].startswith("batch abandoned: "))
        self.assertIsNone(calls["A/2"]["results"]["ours"])

    def test_reference_protocol_error_is_unreplayable_for_all(self):
        cfg = self.config({"labels": {"ref": {"ords": {"2": {"garbage": "{\"k\":\"result\"}"}}}}})
        calls = self.calls(self.tier3([case("a", 2), case("b", 1)], cfg, 1))
        for cid in ("a", "b"):
            self.assertEqual(calls[cid]["verdicts"]["ours"]["status"], "unreplayable")
            self.assertTrue(calls[cid]["reason"].startswith("reference worker protocol error: "))
        self.assertEqual(calls["a"]["verdicts"]["rr"]["status"], "unreplayable")


class RunParityExitTests(WorkerFixture):
    """run_parity maps tier 2 failures to exit codes instead of tracebacks."""

    def run_cfg(self, spec: dict, command: str = "tier2", *extra: str, edit=None) -> int:
        cfg = self.config(spec)
        return self.run_written(cfg, command, *extra, edit=edit)

    def run_written(self, cfg: dict, command: str, *extra: str, edit=None) -> int:
        for name in ("sigtable", "coverage"):
            path = self.root / name
            path.write_text("{\"ordinals\": {}}" if name == "sigtable" else "")
            cfg[name] = str(path)
        if edit:
            edit(cfg)
        cfg_path = self.root / "cfg.json"
        cfg_path.write_text(json.dumps(cfg))
        self.stdout, self.stderr = io.StringIO(), io.StringIO()
        with contextlib.redirect_stderr(self.stderr), contextlib.redirect_stdout(self.stdout):
            return run_parity.main([command, "--config", str(cfg_path), "--out", str(self.out), *extra])

    def test_partial_reference_fails_the_gate(self):
        ok = ["load", "map", "prepare", "initialize"]
        for command in ("tier2", "all"):
            self.assertEqual(self.run_cfg({"labels": {"ref": {"phases": ok, "partial": True}}}, command),
                             run_parity.EXIT_GATE)
        self.assertEqual(self.run_cfg({"labels": {"ref": {"phases": ["load", "map"]}}}), run_parity.EXIT_GATE)
        self.assertEqual(self.run_cfg({"labels": {"ref": {"no_worker_json": True}}}), run_parity.EXIT_GATE)

    def test_an_earlier_runs_worker_json_does_not_pass_the_gate(self):
        import patchdiff
        ok = {"phases": ["load", "map", "prepare", "initialize"]}
        sites = {"v": 1, "image": {"sha256": "ab" * 32}, "labels": ["ref"], "na": {}, "volatile_pages": {},
                 "sites": [], "summary": {"by_verdict": {}, "by_kind": {}, "by_section": {}}}
        with mock.patch.object(patchdiff, "classify", return_value=sites), \
                mock.patch.object(patchdiff, "render_markdown", return_value=""):
            self.assertEqual(self.run_cfg({"labels": {"ref": ok}}), run_parity.EXIT_OK)
            self.assertTrue((self.out / "patchsites.json").is_file())
            self.assertEqual(self.run_cfg({"labels": {"ref": {"no_worker_json": True}}}), run_parity.EXIT_GATE)
        self.assertFalse((self.out / "patchsites.json").exists())

    @contextlib.contextmanager
    def synthetic_tiers(self):
        """One matching tier 3 case and an empty patch diff, so a full run reports 100%."""
        import patchdiff
        sites = {"v": 1, "image": {"sha256": "ab" * 32}, "labels": ["ref"], "na": {}, "volatile_pages": {},
                 "sites": [], "summary": {"by_verdict": {}, "by_kind": {}, "by_section": {}}}
        one = lambda sig, cov, deny, wave, overlays: [case("A/1", 1)] if wave == "W1" else []
        with mock.patch.object(patchdiff, "classify", return_value=sites), \
                mock.patch.object(patchdiff, "render_markdown", return_value=""), \
                mock.patch("cases_synth.generate", side_effect=one):
            yield

    def stage(self, command: str, ref_fails: bool = False) -> int:
        ref = {"no_worker_json": True} if ref_fails else {"phases": ["load", "map", "prepare", "initialize"]}
        cover = lambda cfg: Path(cfg["coverage"]).write_text("1\tOne\tg\tplugin\ta\n")
        return self.run_cfg({"labels": {"ref": ref}}, command, edit=cover)

    def test_report_after_a_failed_run_is_refused(self):
        with self.synthetic_tiers():
            self.assertEqual(self.stage("all"), run_parity.EXIT_OK)
            self.assertIn("headline=100.0%", self.stdout.getvalue())
            self.assertEqual(self.stage("all", ref_fails=True), run_parity.EXIT_GATE)
            for name in ("calls.jsonl", "patchsites.json", "parity.json", "REPORT.md"):
                self.assertFalse((self.out / name).exists(), name)
            self.assertEqual(self.stage("report"), run_parity.EXIT_GATE)
            self.assertNotIn("headline", self.stdout.getvalue())
            with mock.patch.object(diffcall, "run", side_effect=RuntimeError("tier 3 broke")):
                self.assertEqual(self.stage("all"), run_parity.EXIT_INPUT)
            self.assertEqual(self.stage("report"), run_parity.EXIT_GATE)

    def test_report_needs_every_input_from_one_run(self):
        with self.synthetic_tiers():
            for name in ("run.json", "calls.jsonl", "patchsites.json"):
                self.assertEqual(self.stage("all"), run_parity.EXIT_OK)
                (self.out / name).unlink()
                self.assertEqual(self.stage("report"), run_parity.EXIT_GATE, name)
                self.assertFalse((self.out / "parity.json").exists())
            for name in ("calls.jsonl", "patchsites.json"):
                self.assertEqual(self.stage("all"), run_parity.EXIT_OK)
                (self.out / name).write_text((self.out / name).read_text() + "\n")
                self.assertEqual(self.stage("report"), run_parity.EXIT_GATE, name)

    def test_staged_commands_share_a_run(self):
        run_id = lambda: json.loads((self.out / "run.json").read_text())["run"]
        mine = self.out / "workers" / "mine"
        mine.mkdir(parents=True)
        with self.synthetic_tiers():
            self.assertEqual(self.stage("tier2"), run_parity.EXIT_OK)
            first = run_id()
            self.assertEqual(self.stage("report"), run_parity.EXIT_GATE)
            self.assertEqual(self.stage("tier3"), run_parity.EXIT_OK)
            self.assertEqual(run_id(), first)
            self.assertEqual(self.stage("report"), run_parity.EXIT_OK)
            self.assertEqual(self.stage("tier3"), run_parity.EXIT_OK)
            self.assertNotEqual(run_id(), first)
            self.assertEqual(self.stage("report"), run_parity.EXIT_GATE)
            self.assertEqual(self.stage("all"), run_parity.EXIT_OK)
            self.assertEqual(self.stage("tier2"), run_parity.EXIT_OK)
            self.assertFalse((self.out / "calls.jsonl").exists())
            self.assertEqual(self.stage("report"), run_parity.EXIT_GATE)
        self.assertEqual(len([p for p in (self.out / "workers").iterdir() if p != mine]), 1)
        self.assertTrue(mine.is_dir())

    def test_a_new_run_removes_only_what_the_earlier_run_recorded(self):
        kept = ["workers/20261210T010203Z-manual-backup/notes", "workers-t3/20261210T010203Z-mine/notes",
                "workers/mine/notes", "cases/trace-mine.jsonl", "cases/synthetic-W9.jsonl"]
        for rel in kept:
            (self.out / rel).parent.mkdir(parents=True, exist_ok=True)
            (self.out / rel).write_text("mine")
        created = lambda: json.loads((self.out / "run.json").read_text())["created"]
        with self.synthetic_tiers():
            self.assertEqual(self.stage("all"), run_parity.EXIT_OK)
            self.assertEqual([rel for rel in kept if not (self.out / rel).is_file()], [])
            first = created()
            self.assertEqual({e.split("/")[0] for e in first}, {"cases", "workers", "workers-t3"})
            self.assertTrue(all((self.out / e).exists() for e in first))
            self.assertEqual(self.stage("all"), run_parity.EXIT_OK)
        self.assertEqual([e for e in first if e.startswith("workers") and (self.out / e).exists()], [])
        self.assertEqual([rel for rel in kept if not (self.out / rel).is_file()], [])

    def test_tier3_and_report_refuse_binaries_other_than_those_of_the_run(self):
        ok = {"labels": {"ref": {"phases": ["load", "map", "prepare", "initialize"]}}}

        def stages(cfg):
            return {label: Path(core["stage"]) for label, core in cfg["cores"].items()}

        def build(cfg):
            Path(cfg["coverage"]).write_text("1\tOne\tg\tplugin\ta\n")
            for label, stage in stages(cfg).items():
                (stage / cfg["cores"][label]["core"]).write_bytes(f"MZ {label}".encode())

        def swapped_core(cfg):
            build(cfg)
            (stages(cfg)["ours"] / "ours.dll").write_bytes(b"MZ ref")

        def rewrite(rel):
            def edit(cfg):
                build(cfg)
                (stages(cfg)["ours"] / rel).write_bytes(b"MZ other build")
            return edit

        def other_image(cfg):
            build(cfg)
            Path(cfg["image"]["path"]).write_bytes(b"MZ other image")

        def other_reference(cfg):
            build(cfg)
            cfg["reference"] = "ours"

        def other_driver_config(cfg):
            build(cfg)
            cfg["cores"]["ours"]["driver_config"] = "k=v"

        changes = {"cores.ours.core": swapped_core, "cores.ours.worker": rewrite(diffcall.WORKER_EXE),
                   "cores.ours.library.helper.dll": rewrite("helper.dll"), "image": other_image,
                   "reference": other_reference, "cores.ours": other_driver_config}
        helper = self.root / "stage" / "ours" / "helper.dll"
        with self.synthetic_tiers():
            for what, edit in changes.items():
                helper.unlink(missing_ok=True)
                self.assertEqual(self.run_cfg(ok, "tier2", edit=build), run_parity.EXIT_OK, what)
                before = (self.out / "run.json").read_bytes()
                self.assertEqual(self.run_cfg(ok, "tier3", edit=edit), run_parity.EXIT_GATE, what)
                self.assertIn(what, self.stderr.getvalue())
                self.assertEqual((self.out / "run.json").read_bytes(), before, what)
                helper.unlink(missing_ok=True)
                self.assertEqual(self.run_cfg(ok, "all", edit=build), run_parity.EXIT_OK, what)
                self.assertEqual(self.run_cfg(ok, "report", edit=edit), run_parity.EXIT_GATE, what)
                self.assertIn(what, self.stderr.getvalue())
                self.assertFalse((self.out / "parity.json").exists(), what)

    def test_a_binary_replaced_during_a_tier_leaves_it_incomplete(self):
        ok = {"labels": {"ref": {"phases": ["load", "map", "prepare", "initialize"]}}}

        def replace_core(*args, **kwargs):
            (self.root / "stage" / "ours" / "ours.dll").write_bytes(b"MZ rebuilt")
            return []

        with self.synthetic_tiers(), mock.patch("cases_synth.generate", side_effect=replace_core):
            self.assertEqual(self.run_cfg(ok, "all"), run_parity.EXIT_GATE)
        self.assertNotIn("tier3", json.loads((self.out / "run.json").read_text())["stages"])

    def test_an_explicit_trace_wave_with_no_usable_trace_is_an_input_error(self):
        traces = self.root / "traces"
        for name, text in (("empty", ""), ("headerless", '{"k":"call","seq":1,"ret_addr":"0x1000"}\n')):
            (traces / name).mkdir(parents=True)
            (traces / name / "trace.jsonl").write_text(text)
        ok = {"labels": {"ref": {"phases": ["load", "map", "prepare", "initialize"]}}}

        def recorded(cfg):
            cfg["traces"] = str(traces)
            Path(cfg["image"]["path"]).write_bytes(build_pe())
            Path(cfg["coverage"]).write_text("1\tOne\tg\tplugin\ta\n")

        with self.synthetic_tiers():
            for command in ("tier3", "all"):
                self.assertEqual(self.run_cfg(ok, command, "--wave", "W3", edit=recorded), run_parity.EXIT_INPUT)
                self.assertIn("empty: bad_header; headerless: bad_header", self.stderr.getvalue())
                self.assertNotIn("tier3", json.loads((self.out / "run.json").read_text())["stages"])
                self.assertFalse((self.out / "parity.json").exists())
            self.assertEqual(self.run_cfg(ok, "all", edit=recorded), run_parity.EXIT_OK)
            usable = lambda run_dir, *args: ([case(f"T/{run_dir.name}", 1)], {"refused": None})
            with mock.patch("cases_trace.from_run", side_effect=usable):
                self.assertEqual(self.run_cfg(ok, "all", "--wave", "W3", edit=recorded), run_parity.EXIT_OK)

    def test_a_malformed_trace_is_recorded_and_the_others_still_run(self):
        traces = self.root / "traces"
        broken = call(1, 500, a=(5, 0, 0, 0))
        del broken["ret_addr"]
        for name, record in (("a-broken", broken), ("b-good", call(1, 500, a=(5, 0, 0, 0)))):
            (traces / name).mkdir(parents=True)
            (traces / name / "trace.jsonl").write_text("".join(json.dumps(r) + "\n" for r in (header([500]), record)))
        ok = {"labels": {"ref": {"phases": ["load", "map", "prepare", "initialize"]}}}

        def recorded(cfg):
            cfg["traces"] = str(traces)
            Path(cfg["image"]["path"]).write_bytes(build_pe())
            Path(cfg["sigtable"]).write_text(json.dumps(invented_sig()))
            Path(cfg["coverage"]).write_text("500\tFive\tg\tplugin\ta\n")

        with self.synthetic_tiers():
            self.assertEqual(self.run_cfg(ok, "all", "--wave", "W3", edit=recorded), run_parity.EXIT_OK)
            self.assertIn("trace a-broken refused: bad_record: call.ret_addr", self.stdout.getvalue())
            stats = json.loads((self.out / "cases" / "trace-stats.json").read_text())
            self.assertEqual(stats["a-broken"]["refused"], "bad_record: call.ret_addr")
            self.assertEqual((stats["b-good"]["refused"], stats["b-good"]["cases"]), (None, 1))
            (traces / "b-good" / "trace.jsonl").write_text("")
            self.assertEqual(self.run_cfg(ok, "all", "--wave", "W3", edit=recorded), run_parity.EXIT_INPUT)
            self.assertIn("a-broken: bad_record: call.ret_addr; b-good: bad_header", self.stderr.getvalue())

    def test_a_tampered_run_record_deletes_nothing_outside_the_run_outputs(self):
        (self.root / "precious").mkdir()
        (self.out / "mine").mkdir()
        for entry in ("../precious", "mine/x", "workers/..", "workers/../mine", str(self.root / "precious")):
            (self.out / "run.json").write_text(json.dumps({"v": 1, "run": "x", "created": [entry], "stages": {}}))
            self.assertEqual(self.stage("tier2"), run_parity.EXIT_INPUT, entry)
            self.assertTrue((self.root / "precious").is_dir() and (self.out / "mine").is_dir(), entry)

    def test_reference_worker_must_exit_0(self):
        spec = {"labels": {"ref": {"phases": ["load", "map", "prepare", "initialize"], "exit": 65}}}
        self.assertEqual(self.run_cfg(spec), run_parity.EXIT_GATE)

    def test_trace_wave_without_traces_is_a_skip(self):
        (self.root / "empty-traces").mkdir()
        for traces in (None, "absent-traces", "empty-traces"):
            edit = lambda cfg: cfg.update(traces=str(self.root / traces)) if traces else None
            for command in ("tier3", "all"):
                self.assertEqual(self.run_cfg({}, command, "--wave", "W3", edit=edit), run_parity.EXIT_SKIP)
                self.assertEqual(len(self.stdout.getvalue().splitlines()), 1)
        self.assertFalse((self.out / "calls.jsonl").exists())
        self.assertEqual(self.log.exists(), False)

    def test_absent_staged_file_is_a_skip(self):
        driver = lambda cfg: cfg["cores"]["ref"].update(driver="driver.dll")
        for name, edit in (("ref.dll", None), (diffcall.WORKER_EXE, None), ("driver.dll", driver)):
            for command in ("tier2", "all"):
                cfg = self.config({})
                if edit:
                    edit(cfg)
                (self.root / "stage" / "ref" / name).unlink(missing_ok=True)
                self.assertEqual(self.run_written(cfg, command), run_parity.EXIT_SKIP, name)
                self.assertIn(name, self.stdout.getvalue())
        self.assertFalse(self.log.exists())

    def test_absent_allow_list_is_a_skip(self):
        self.allow.unlink()
        for command in ("tier2", "tier3", "report", "all"):
            self.assertEqual(self.run_cfg({}, command), run_parity.EXIT_SKIP)
            self.assertIn("cores.rr.allow", self.stdout.getvalue())

    def test_core_only_config_has_no_tier2(self):
        def core_only(cfg):
            cfg["cores"] = {"rr": cfg["cores"]["rr"]}
            cfg["reference"] = "rr"
            del cfg["image"], cfg["game_dir"]
            (self.root / "traces" / "run").mkdir(parents=True, exist_ok=True)
            (self.root / "traces" / "run" / "trace.jsonl").write_text("")
            cfg["traces"] = str(self.root / "traces")

        self.out.joinpath("patchsites.json").write_text("from an earlier image-mode run")
        self.assertEqual(self.run_cfg({}, "tier2", edit=core_only), run_parity.EXIT_OK)
        self.assertIn("tier2: not applicable", self.stdout.getvalue())
        self.assertFalse((self.out / "patchsites.json").exists())
        with mock.patch("cases_synth.generate", return_value=[]):
            self.assertEqual(self.run_cfg({}, "all", edit=core_only), run_parity.EXIT_OK)
        self.assertIn("tier2: not applicable", self.stdout.getvalue())
        self.assertIn("W3 not run", self.stdout.getvalue())
        self.assertTrue((self.out / "parity.json").is_file())

    def test_tool_errors_exit_2(self):
        ok = {"phases": ["load", "map", "prepare", "initialize"]}
        self.assertEqual(self.run_cfg({"labels": {"ref": ok, "ours": {"no_worker_json": True}}}),
                         run_parity.EXIT_INPUT)
        import patchdiff
        for exc in (patchdiff.PatchdiffError("bad"), diffcall.WorkerProtocolError("bad"), RuntimeError("bad")):
            with mock.patch.object(patchdiff, "classify", side_effect=exc):
                self.assertEqual(self.run_cfg({"labels": {"ref": ok}}), run_parity.EXIT_INPUT)


if __name__ == "__main__":
    unittest.main()
