"""Patchdiff tests on a synthetic PE image and synthetic worker output (no real image, core or trace)."""

from __future__ import annotations

import hashlib
import json
import struct
import tempfile
import unittest
from pathlib import Path

import parity_schema as ps
import parity_report
import patchdiff

BASE = 0x140000000
CORE = 0x180000000
REGION = 0x7FF000000000
SECTIONS = [(".text", 0x1000, 0x60000020), (".rdata", 0x2000, 0xC0000040), (".data", 0x3000, 0xC0000040),
            (".pdata", 0x4000, 0x40000040)]
FUNCS = [(0x1000, 0x1040), (0x1040, 0x1100), (0x1100, 0x1140), (0x1140, 0x1180)]
VT_OLD = BASE + 0x1040
MAPPED = bytearray(0x5000)


def build_pe() -> bytes:
    raw = {name: bytearray(0x200) for name, _, _ in SECTIONS}

    def put(rva: int, data: bytes) -> None:
        for name, srva, _ in SECTIONS:
            if srva <= rva < srva + 0x200:
                raw[name][rva - srva:rva - srva + len(data)] = data
                MAPPED[rva:rva + len(data)] = data
                return
        raise AssertionError(hex(rva))

    put(0x2000, struct.pack("<QQQ", 0x2180, 1 << 63 | 5, 0))
    put(0x2040, struct.pack("<QQQ", 0x2180, 1 << 63 | 5, 0))
    put(0x2100, struct.pack("<IIIII", 0x2040, 0, 0, 0x21A0, 0x2000) + bytes(20))
    put(0x2180, b"\0\0Foo\0")
    put(0x21A0, b"core.dll\0")
    put(0x21C0, struct.pack("<Q", VT_OLD))
    put(0x1100, b"\x48\x89\x5c\x24\x08")
    put(0x1140, jmp_rel(0x1140, BASE + 0x1000))
    put(0x1180, b"\xe8" + jmp_rel(0x1180, BASE + 0x1040)[1:])
    put(0x11C0, b"\xff\x25" + bytes(4) + struct.pack("<Q", BASE + 0x1000))
    put(0x11E0, b"\xe8\x11\x74\x22")
    put(0x4000, b"".join(struct.pack("<III", b, e, 0) for b, e in FUNCS))

    dirs = [(0, 0)] * 16
    dirs[1] = (0x2100, 40)
    dirs[3] = (0x4000, 12 * len(FUNCS))
    dirs[12] = (0x2000, 0x18)
    opt = bytearray(240)
    struct.pack_into("<H", opt, 0, 0x20B)
    struct.pack_into("<Q", opt, 24, BASE)
    struct.pack_into("<I", opt, 56, 0x5000)
    struct.pack_into("<H", opt, 68, 2)
    struct.pack_into("<I", opt, 108, 16)
    for i, (rva, size) in enumerate(dirs):
        struct.pack_into("<II", opt, 112 + 8 * i, rva, size)
    hdr = bytearray(0x400)
    struct.pack_into("<2s58xI", hdr, 0, b"MZ", 0x80)
    hdr[0x80:0x84] = b"PE\0\0"
    struct.pack_into("<HHIIIHH", hdr, 0x84, 0x8664, len(SECTIONS), 0, 0, 0, len(opt), 0x22)
    hdr[0x98:0x98 + len(opt)] = opt
    sec = 0x98 + len(opt)
    for i, (name, rva, chars) in enumerate(SECTIONS):
        struct.pack_into("<8sIIII12xI", hdr, sec + 40 * i, name.encode(), 0x200, rva, 0x200, 0x400 + 0x200 * i, chars)
    return bytes(hdr) + b"".join(bytes(raw[n]) for n, _, _ in SECTIONS)


def memmap_phase(phase: str) -> dict:
    return {"phase": phase, "image": {"base": hex(BASE), "size": "0x5000"},
            "modules": [{"name": "core.dll", "role": "core", "base": hex(CORE), "size": "0x10000"},
                        {"name": "kernel32.dll", "role": "system", "base": "0x7ffa00000000", "size": "0x100000"}],
            "exec_regions": [{"base": hex(REGION), "size": "0x1000", "protect": "RX", "alloc_base": hex(REGION)}],
            "core_exports": [{"ord": 7, "rva": "0x1230"}]}


def write(rva: int, new: bytes, old: bytes | None = None, phase: str = "prepare", mem: bytes = MAPPED) -> dict:
    """A tier-2 write whose ctx is the worker's window over mem (the mapped image by default) with this run applied."""
    old = old if old is not None else bytes(len(new))
    start = rva & ~7
    stop = min((max(rva + len(new), rva + 32) + 7) & ~7, start + ps.CTX_BYTES, len(mem))
    post = bytearray(mem)
    post[rva:rva + len(new)] = new
    slots = [{"off": hex(q), "space": "other", "offset": None, "ord": None} for q in range(start, stop - 7, 8)]
    return {"k": "write", "phase": phase, "rva": hex(rva), "len": len(new), "old": old.hex(), "new": new.hex(),
            "ctx_rva": hex(start), "ctx": post[start:stop].hex(), "sec": None, "slots": slots}


def jmp_rel(src: int, dst: int) -> bytes:
    return b"\xe9" + struct.pack("<i", dst - (BASE + src + 5))


def mov_jmp(dst: int) -> bytes:
    return b"\x48\xb8" + struct.pack("<Q", dst) + b"\xff\xe0"


def patch(rva: int, new: bytes, mem: bytearray | None = None, phase: str = "prepare") -> dict:
    """Write new at rva the way the worker records it: one run from the first to the last changed byte."""
    mem = mem if mem is not None else bytearray(MAPPED)
    diff = [i for i, b in enumerate(new) if mem[rva + i] != b]
    lo, hi = rva + diff[0], rva + diff[-1] + 1
    rec = write(lo, new[lo - rva:hi - rva], old=bytes(mem[lo:hi]), phase=phase, mem=mem)
    mem[lo:hi] = new[lo - rva:hi - rva]
    return rec


def write_worker(d: Path, label: str, sha: str, writes: list[dict], volatile: list[str] = ()) -> Path:
    d.mkdir(parents=True)
    phases = [{"phase": p, "status": "ok", "ms": 1.0} for p in ps.PHASES]
    (d / "worker.json").write_text(json.dumps({
        "v": 1, "label": label, "mode": "image", "driver": "handoff", "core": {"path": "core.dll", "base": hex(CORE)},
        "image": {"path": "img.exe", "sha256": sha, "base": hex(BASE), "size": "0x5000"},
        "arena": {"base": "0x60000000000", "size": "0x4000000"}, "settle_ms": 250, "phases": phases,
        "volatile_pages": list(volatile), "exit": 0}))
    (d / "memmap.json").write_text(json.dumps({"v": 1, "phases": [memmap_phase(p) for p in ps.PHASES]}))
    for phase in ps.DIFF_PHASES:
        lines = [json.dumps(w) for w in writes if w["phase"] == phase]
        (d / f"writes-{phase}.jsonl").write_text("".join(line + "\n" for line in lines))
    return d


class DecodeTests(unittest.TestCase):
    def test_forms(self):
        self.assertEqual(patchdiff.decode_hook(b"\xe9\x10\x00\x00\x00", 0x1000), ("abs", 0x1015, 5))
        self.assertEqual(patchdiff.decode_hook(b"\xe8\xfb\xff\xff\xff", 0x1000), ("abs", 0x1000, 5))
        self.assertEqual(patchdiff.decode_hook(b"\xeb\xfe", 0x1000), ("abs", 0x1000, 2))
        self.assertEqual(patchdiff.decode_hook(b"\xff\x25\x00\x00\x00\x00", 0x1000), ("slot", 0x1006, 6))
        imm = struct.pack("<Q", 0x123456789A)
        self.assertEqual(patchdiff.decode_hook(b"\x48\xb8" + imm + b"\xff\xe0", 0), ("abs", 0x123456789A, 12))
        self.assertEqual(patchdiff.decode_hook(b"\x49\xbb" + imm + b"\x41\xff\xe3", 0), ("abs", 0x123456789A, 13))
        push = b"\x68" + struct.pack("<I", 0x9A785634) + b"\xc7\x44\x24\x04" + struct.pack("<I", 0x12) + b"\xc3"
        self.assertEqual(patchdiff.decode_hook(push, 0), ("abs", 0x129A785634, 14))
        self.assertIsNone(patchdiff.decode_hook(b"\x48\x89\x5c\x24", 0))
        self.assertIsNone(patchdiff.decode_hook(b"\xe9\x00", 0))


class ClassifyTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        data = build_pe()
        self.image = self.root / "img.exe"
        self.image.write_bytes(data)
        self.sha = hashlib.sha256(data).hexdigest()
        self.names = self.root / "names.tsv"
        self.names.write_text("# rva\tname\n0x1000\tHookedStart\n0x1040\tOther\n")

    def tearDown(self):
        self.tmp.cleanup()

    def run_both(self, ref: list[dict], ours: list[dict], **kw) -> dict:
        sub = self.root / kw.get("sub", "w")
        dirs = {"ref": write_worker(sub / "ref", "ref", self.sha, ref, kw.get("ref_volatile", ())),
                "ours": write_worker(sub / "ours", "ours", self.sha, ours)}
        out = patchdiff.classify(dirs, self.image, kw.get("names", self.names), {"rr": "image build differs"}, "ref")
        self.assertEqual(ps.validate_patchsites(out), [])
        return out

    @staticmethod
    def site(out: dict, rva: int) -> dict:
        return next(s for s in out["sites"] if s["site"] == hex(rva))

    def test_three_way_join(self):
        export = jmp_rel(0x1000, CORE + 0x1230)
        abs_alloc = b"\x48\xb8" + struct.pack("<Q", REGION + 0x40) + b"\xff\xe0"
        ff25 = b"\xff\x25\x00\x00\x00\x00" + struct.pack("<Q", REGION + 0x80)
        ref = [
            write(0x1000, export),
            write(0x1050, abs_alloc),
            write(0x1080, ff25),
            write(0x2008, struct.pack("<Q", CORE + 0x2000), old=struct.pack("<Q", 0x7FFA00001000)),
            write(0x3010, b"\x01\x00\x00\x00"),
            write(0x3100, b"\x02", phase="host"),
        ]
        ours = [
            write(0x1000, export),
            write(0x1080, ff25[:6] + struct.pack("<Q", REGION + 0x200)),
            write(0x2008, struct.pack("<Q", CORE + 0x1230), old=struct.pack("<Q", 0x7FFA00001000)),
            write(0x21C0, struct.pack("<Q", CORE + 0x500), old=struct.pack("<Q", VT_OLD)),
            write(0x3010, b"\x01\x00\x00\x00"),
            write(0x10C0, b"\xc3"),
            write(0x10D0, b"\x90\x90\x90"),
        ]
        out = self.run_both(ref, ours)
        self.assertEqual(out["labels"], ["ref", "ours"])
        self.assertEqual(out["na"], {"rr": "image build differs"})

        s = self.site(out, 0x1000)
        self.assertEqual((s["kind"], s["verdict"], s["func"], s["func_name"]), ("inline_hook", "match", "0x1000",
                                                                               "HookedStart"))
        self.assertEqual(s["by"]["ref"]["target"], {"space": "core", "ord": 7})

        s = self.site(out, 0x1050)
        self.assertEqual((s["kind"], s["verdict"], s["func"]), ("inline_hook_mid", "ref_only", "0x1040"))
        self.assertEqual(s["by"]["ref"]["target"], {"space": "alloc", "region": hex(REGION), "offset": "0x40"})
        self.assertIsNone(s["by"]["ours"])

        s = self.site(out, 0x1080)
        self.assertEqual(s["by"]["ref"]["target"], {"space": "alloc", "region": hex(REGION), "offset": "0x80"})
        self.assertEqual(s["verdict"], "match")

        s = self.site(out, 0x2008)
        self.assertEqual((s["kind"], s["family"], s["verdict"], s["func_name"]), ("iat", "slot", "differ", "core.dll#5"))
        self.assertEqual(s["by"]["ref"]["target"], {"space": "core", "rva": "0x2000"})

        s = self.site(out, 0x21C0)
        self.assertEqual((s["kind"], s["verdict"], s["section"]), ("vtable", "ours_only", ".rdata"))

        s = self.site(out, 0x3010)
        self.assertEqual((s["kind"], s["verdict"]), ("data", "match"))
        self.assertEqual(s["by"]["ref"]["target"], {"space": "heap", "bytes": "0100000000000000"})

        self.assertEqual(self.site(out, 0x3100)["verdict"], "host_only")
        self.assertEqual((self.site(out, 0x10C0)["kind"], self.site(out, 0x10C0)["verdict"]), ("ret_patch", "ours_only"))
        self.assertEqual(self.site(out, 0x10D0)["kind"], "nop_patch")
        self.assertEqual(out["summary"]["by_verdict"],
                         {"match": 3, "ref_only": 1, "differ": 1, "ours_only": 3, "host_only": 1})

        md = patchdiff.render_markdown(out)
        self.assertLess(md.index("## ref_only"), md.index("## differ"))
        self.assertLess(md.index("## differ"), md.index("## match"))
        self.assertIn("`rr`: image build differs", md)
        self.assertIn(f"alloc {hex(REGION)}+0x40", md)
        self.assertIn("core#7", md)

    def test_fnptr_and_data_ptr(self):
        ref = [
            write(0x3200, struct.pack("<Q", CORE + 0x1230), old=struct.pack("<Q", BASE + 0x1000)),
            write(0x3300, struct.pack("<Q", BASE + 0x3400)),
            write(0x3308, struct.pack("<Q", 0x7FFA00000010)),
        ]
        out = self.run_both(ref, [], names=None)
        self.assertEqual(self.site(out, 0x3200)["kind"], "fnptr")
        self.assertEqual(self.site(out, 0x3200)["by"]["ref"]["target"], {"space": "core", "ord": 7})
        self.assertEqual(self.site(out, 0x3300)["kind"], "data_ptr")
        self.assertEqual(self.site(out, 0x3308)["by"]["ref"]["target"], {"space": "system", "module": "kernel32.dll"})
        self.assertTrue(all(s["func_name"] is None for s in out["sites"]))

    def test_unaligned_run_splits_into_qwords(self):
        out = self.run_both([write(0x3006, b"\x01\x02\x03\x04")], [])
        self.assertEqual([s["site"] for s in out["sites"]], ["0x3000", "0x3008"])
        self.assertEqual(self.site(out, 0x3000)["by"]["ref"]["target"]["bytes"], "0000000000000102")

    def test_low_byte_slot_write_rebuilds_from_ctx(self):
        rec = write(0x21C1, b"\x11", old=b"\x10")
        self.assertEqual(rec["ctx_rva"], "0x21c0")
        out = self.run_both([rec], [], names=None)
        self.assertEqual(self.site(out, 0x21C0)["kind"], "vtable")
        self.assertEqual(self.site(out, 0x21C0)["by"]["ref"]["target"], {"space": "image", "rva": "0x1140"})

    def test_post_splices_run_past_ctx(self):
        rec = write(0x3003, bytes(range(1, 71)))
        start, post = patchdiff._post(rec)
        self.assertEqual((start, len(rec["ctx"]) // 2), (0x3000, ps.CTX_BYTES))
        self.assertEqual(post, bytes(3) + bytes(range(1, 71)))

    def test_ff25_slot_resolution(self):
        near = b"\xff\x25" + struct.pack("<i", 0x200)
        out = self.run_both([write(0x1000, near)], [], sub="unwritten")
        self.assertIsNone(self.site(out, 0x1000)["by"]["ref"]["target"])
        out = self.run_both([write(0x1000, near), write(0x1206, struct.pack("<Q", CORE + 0x1230))], [], sub="written")
        self.assertEqual(self.site(out, 0x1000)["by"]["ref"]["target"], {"space": "core", "ord": 7})
        far = b"\xff\x25" + struct.pack("<i", CORE + 0x3000 - (BASE + 0x1000 + 6))
        out = self.run_both([write(0x1000, far)], [], sub="outside")
        self.assertEqual(self.site(out, 0x1000)["by"]["ref"]["target"], {"space": "core", "rva": "0x3000"})

    def code_sites(self, out: dict) -> list[tuple[str, str]]:
        return [(s["site"], s["kind"]) for s in out["sites"] if s["family"] == "code"]

    def test_hook_with_unchanged_first_byte_keys_at_hook_start(self):
        mov = patch(0x1100, mov_jmp(CORE + 0x1230))
        thunk = patch(0x1140, jmp_rel(0x1140, CORE + 0x1230))
        self.assertEqual([r["rva"] for r in (mov, thunk)], ["0x1101", "0x1141"])
        out = self.run_both([mov, thunk], [])
        self.assertEqual(self.code_sites(out), [("0x1100", "inline_hook"), ("0x1140", "inline_hook")])
        self.assertTrue(all(s["by"]["ref"]["target"] == {"space": "core", "ord": 7} for s in out["sites"]))

    def test_unchanged_call_at_ctx_start_is_not_a_hook(self):
        mem = bytearray(MAPPED)
        flip = patch(0x11E0, b"\xe8\x11\xeb\x22", mem)
        self.assertEqual((flip["rva"], flip["ctx_rva"]), ("0x11e2", "0x11e0"))
        call = patch(0x11E8, b"\xe8" + jmp_rel(0x11E8, CORE + 0x1230)[1:], mem)
        out = self.run_both([flip, call], [])
        self.assertEqual(self.code_sites(out), [("0x11e2", "code_patch"), ("0x11e8", "inline_hook_mid")])

    def test_hook_split_over_two_writes_reads_earlier_bytes(self):
        mem = bytearray(MAPPED)
        hook = mov_jmp(REGION + 0x40)
        first = patch(0x1100, hook[:10], mem)
        second = patch(0x110A, hook[10:], mem)
        self.assertEqual((first["rva"], second["rva"], second["ctx_rva"]), ("0x1101", "0x110a", "0x1108"))
        out = self.run_both([first, second], [])
        self.assertEqual(self.code_sites(out), [("0x1100", "inline_hook")])
        self.assertEqual(out["sites"][0]["by"]["ref"]["target"], {"space": "alloc", "region": hex(REGION),
                                                                   "offset": "0x40"})

    def test_hook_styles_at_one_function_join(self):
        rel = patch(0x1100, jmp_rel(0x1100, CORE + 0x1230))
        mov = patch(0x1100, mov_jmp(CORE + 0x1230))
        self.assertEqual((rel["rva"], mov["rva"]), ("0x1100", "0x1101"))
        out = self.run_both([rel], [mov], sub="match")
        self.assertEqual(self.code_sites(out), [("0x1100", "inline_hook")])
        self.assertEqual(out["sites"][0]["verdict"], "match")
        out = self.run_both([rel], [patch(0x1100, mov_jmp(REGION + 0x40))], sub="differ")
        self.assertEqual(self.code_sites(out), [("0x1100", "inline_hook")])
        self.assertEqual(out["sites"][0]["verdict"], "differ")

    def test_worker_labelled_heap_qword_is_opaque_data_ptr(self):
        def rec(value: int, space: str | None) -> dict:
            r = write(0x3010, struct.pack("<Q", value))
            if space is not None:
                r["slots"][0]["space"] = space
            return r
        out = self.run_both([rec(0x2A0000123450, "heap")], [rec(0x2B0000999990, "heap")], sub="heap")
        s = self.site(out, 0x3010)
        self.assertEqual((s["kind"], s["verdict"], s["by"]["ref"]["target"]), ("data_ptr", "match", {"space": "heap"}))
        out = self.run_both([rec(0x2A0000123450, "alloc")], [rec(0x2B0000999990, "heap")], sub="mixed")
        self.assertEqual(self.site(out, 0x3010)["verdict"], "match")
        out = self.run_both([rec(0x2A0000123450, None)], [rec(0x2B0000999990, None)], sub="unlabelled")
        s = self.site(out, 0x3010)
        self.assertEqual((s["kind"], s["verdict"]), ("data", "differ"))

    def test_volatile_pages_and_bulk(self):
        bulk = {"k": "bulk", "phase": "initialize", "rva": "0x1000", "len": 4097, "pages": 2, "fnv_new": "0xabc",
                "slots": []}
        ref = [write(0x3010, b"\x01"), bulk]
        ours = [write(0x3018, b"\x01"), dict(bulk, fnv_new="0xdef")]
        out = self.run_both(ref, ours, ref_volatile=["0x3000"])
        self.assertEqual([s["site"] for s in out["sites"]], ["0x1000"])
        self.assertEqual(out["sites"][0]["kind"], "code_patch")
        self.assertEqual(out["sites"][0]["verdict"], "differ")
        self.assertEqual(out["volatile_pages"], {"ref": ["0x3000"], "ours": []})

    def test_timed_out_phase_uses_previous_map(self):
        rec = dict(write(0x1000, jmp_rel(0x1000, CORE + 0x1230), phase="initialize"), partial=True)
        d = write_worker(self.root / "ref", "ref", self.sha, [rec])
        worker = json.loads((d / "worker.json").read_text())
        worker["phases"] = [dict(p, status="timeout") if p["phase"] == "initialize" else p
                            for p in worker["phases"] if p["phase"] != "settle"]
        (d / "worker.json").write_text(json.dumps(worker))
        prev = memmap_phase("prepare")
        prev["core_exports"] = [{"ord": 9, "rva": "0x1230"}]
        early = [memmap_phase(p) for p in ps.PHASES[:3]]
        (d / "memmap.json").write_text(json.dumps({"v": 1, "phases": early + [prev]}))
        out = patchdiff.classify({"ref": d}, self.image, self.names, {}, "ref")
        self.assertEqual(self.site(out, 0x1000)["by"]["ref"]["target"], {"space": "core", "ord": 9})
        (d / "memmap.json").write_text(json.dumps({"v": 1, "phases": early}))
        with self.assertRaises(patchdiff.PatchdiffError):
            patchdiff.classify({"ref": d}, self.image, self.names, {}, "ref")

    def test_a_core_only_reference_keeps_its_role_and_nothing_is_compared(self):
        writes = [write(0x1000, jmp_rel(0x1000, CORE + 0x1230)), write(0x10C0, b"\xc3")]
        ours = {"ours": write_worker(self.root / "ours", "ours", self.sha, writes)}
        alone = {"ref": write_worker(self.root / "ref", "ref", self.sha, writes)}
        coverage = self.root / "coverage.tsv"
        coverage.write_text("7\tSeven\tg\tplugin\ta\n")
        for dirs, na, unread in ((ours, {"ref": "core-only"}, "ref"), (alone, {"ours": "core-only"}, "ours")):
            out = patchdiff.classify(dirs, self.image, None, na, "ref")
            self.assertEqual(ps.validate_patchsites(out), [])
            self.assertEqual(out["labels"][0], "ref")
            self.assertEqual({s["verdict"] for s in out["sites"]}, {"inapplicable"})
            sites = self.root / "patchsites.json"
            sites.write_text(json.dumps(out))
            parity, md = parity_report.build(coverage, None, sites, None, {})
            self.assertEqual(parity["inputs"]["reference"], "ref")
            self.assertEqual(parity["inputs"]["tiers"]["t2"], "inapplicable")
            self.assertEqual(parity["takeovers_ref_only"], [])
            self.assertEqual(parity["ordinals"][0]["t2"]["verdict"], "inapplicable")
            self.assertIn(f"Inapplicable: no patch evidence for {unread}", md)
            self.assertNotIn("None.\n\n## Ours only", md)

    def test_rejects_other_image(self):
        dirs = {"ref": write_worker(self.root / "ref", "ref", "00" * 32, [])}
        with self.assertRaises(patchdiff.PatchdiffError):
            patchdiff.classify(dirs, self.image, None, {}, "ref")

    def test_missing_writes_file(self):
        d = write_worker(self.root / "ref", "ref", self.sha, [])
        (d / "writes-prepare.jsonl").unlink()
        with self.assertRaises(patchdiff.PatchdiffError):
            patchdiff.classify({"ref": d}, self.image, None, {}, "ref")


if __name__ == "__main__":
    unittest.main()
