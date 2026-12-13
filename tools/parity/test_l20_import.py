"""Tests for l20_replay and l20_imgdiff on invented replay results and image diffs."""

from __future__ import annotations

import contextlib
import hashlib
import io
import json
import os
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import diffcall
import l20_imgdiff as imd
import l20_replay as rep
import parity_report as pr
import parity_schema as ps
from private_case import PrivateTestCase
import run_parity
from test_patchdiff import build_pe, write, write_worker
REF_LABEL = "Ref-1.0 (recorded)"
CORE = "RefCore.dll"

RESULTS = [
    {"seq": 3, "ord": 7002, "phase": "boot", "tid": 1, "status": "differ", "detail": "ret32: want 0x1 got 0x0"},
    {"seq": 1, "ord": 7001, "phase": "boot", "tid": 1, "status": "match", "detail": ""},
    {"seq": 4, "ord": 7003, "phase": "title", "tid": 2, "status": "crash", "detail": "Segmentation fault at 0x0"},
    {"seq": 5, "ord": 7004, "phase": "title", "tid": 1, "status": "unimplemented", "detail": ""},
    {"seq": 6, "ord": 7005, "phase": "title", "tid": 1, "status": "unreplayable", "detail": "ptr arg0"},
    {"seq": 7, "ord": 7002, "phase": "title", "tid": 1, "status": "differ",
     "detail": "returned normally; recording: unwind: c0000005"},
    {"kind": "never_called", "ord": 7100},
]
COUNTS = {"v": 1, "cap": 5, "counts": {"7001": {"1": 9}}, "capped_after": {"7001": 5}}


def write_run(root: Path, results=RESULTS, counts=COUNTS, name: str = "20000101T000000Z") -> Path:
    run = root / name
    (run / "replay").mkdir(parents=True)
    (run / "replay" / "results.jsonl").write_text("".join(json.dumps(r) + "\n" for r in results), encoding="utf-8")
    if counts is not None:
        (run / "counts.json").write_text(json.dumps(counts), encoding="utf-8")
    return run


def rng(at: int, before: str, after: str, code: bool, decoded=None, **kw) -> dict:
    out = {"rva": hex(at), "len": len(before) // 2, "before": before, "after": after, "code": code,
           "section": ".text" if code else ".data", "noise": False, "decoded": decoded or []}
    out.update(kw)
    return out


def dec(at: int, how: str, module, off: int | None = 0x40) -> dict:
    return {"at": hex(at), "how": how, "target": {"module": module, "addr": "0x7f0000001000",
                                                  "rva": hex(off) if off is not None else None}}


DIFF = {
    "v": 1, "image": {"sha256": "ab" * 32, "base": "0x140000000"},
    "modules": [{"name": CORE, "base": "0x7f0000000000", "size": "0x10000"}],
    "snapshot": {"phase": "InitializeGame.ret", "ord": 7001, "seq": 9, "tid": 1, "t": 1},
    "ranges": [
        rng(0x1001, "8bec5d", "000000", True, [dec(0x1000, "jmp", CORE)]),
        rng(0x1100, "4889", "c390", True),
        rng(0x1200, "9090", "9090", True, [dec(0x1200, "call", "image", 0x3000)]),
        rng(0x2000, "1111111111111111", "2222222222222222", False, [dec(0x2000, "ptr", CORE)]),
        rng(0x2008, "00000000000000001111111111111111", "0000000000000000aabbccdd00000000", False),
        rng(0x3000, "1111111111111111", "2222222222222222", False, [dec(0x3000, "ptr", "KERNEL32.dll")],
            section=".rdata"),
        rng(0x3100, "1111111111111111", "2222222222222222", False, [dec(0x3100, "ptr", "KERNEL32.dll")], iat=True),
        rng(0x3200, "1111111111111111", "2222222222222222", False, [dec(0x3200, "ptr", None, None)]),
        rng(0x5010, "00", "ff", False, noise=True),
        rng(0x5020, "0000000000000000", "1111111111111111", False),
    ],
}


def ours_patchsites() -> dict:
    def site(at: int, family: str, kind: str, target: dict | None, phase: str = "initialize") -> dict:
        return {"site": hex(at), "family": family, "kind": kind, "section": ".text", "func": hex(at),
                "func_name": f"fn_{at:x}", "by": {"ours": {"phase": phase, "kind": kind, "target": target}},
                "verdict": "ref_only"}
    sites = [site(0x1000, "code", "inline_hook", {"space": "core", "ord": 12}),
             site(0x2000, "slot", "fnptr", {"space": "core", "ord": 13}),
             site(0x1100, "code", "code_patch", None),
             site(0x4000, "code", "inline_hook", {"space": "core", "ord": 14}),
             site(0x6000, "code", "inline_hook", {"space": "host", "module": "w"}, phase="host")]
    return {"v": 1, "image": {"sha256": "ab" * 32}, "labels": ["ours"], "na": {"rr": "core-only"},
            "volatile_pages": {"ours": []}, "sites": sites, "summary": {"by_verdict": {}, "by_kind": {}, "by_section": {}}}


class ReplayTest(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self._tmp.name)

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def test_rows(self) -> None:
        run = write_run(self.dir)
        rows, meta = rep.convert(run, REF_LABEL, {7001: {"area": "boot"}}, ours="ours")
        self.assertEqual([r["seq"] for r in rows], [1, 3, 4, 5, 6, 7])
        for r in rows:
            self.assertEqual(ps.validate_call(r), [])
            self.assertEqual(r["ref"], REF_LABEL)
            self.assertNotIn(REF_LABEL, r["verdicts"])
        by_seq = {r["seq"]: r for r in rows}
        self.assertEqual(by_seq[1]["area"], "boot")
        self.assertEqual(by_seq[3]["area"], "unmapped")
        self.assertEqual(by_seq[1]["case"], "recorded/20000101T000000Z/7001/000001")
        self.assertEqual(by_seq[1]["source"], "trace:20000101T000000Z#1")
        self.assertEqual(by_seq[4]["phase"], "title")
        self.assertEqual(by_seq[4]["tid"], 2)
        self.assertEqual({s: by_seq[s]["verdicts"]["ours"]["status"] for s in by_seq},
                         {1: "match", 3: "differ", 4: "crash", 5: "unimplemented", 6: "unreplayable", 7: "differ"})
        self.assertEqual({s: by_seq[s]["results"]["ours"] for s in by_seq},
                         {1: "ok", 3: "ok", 4: "exception", 5: "missing_export", 6: None, 7: "ok"})
        self.assertEqual(by_seq[7]["results"][REF_LABEL], "exception")
        self.assertEqual(by_seq[3]["results"][REF_LABEL], "ok")
        self.assertIsNone(by_seq[1]["verdicts"]["ours"]["detail"])
        self.assertIn("capped this ordinal after 5 calls", by_seq[1]["reason"])
        self.assertIsNone(by_seq[3]["reason"])
        self.assertEqual(meta["capped"], {"7001": 5})
        self.assertEqual(meta["never_called"], [7100])
        self.assertEqual(meta["by_phase"]["title"], {"crash": 1, "differ": 1, "unimplemented": 1, "unreplayable": 1})
        self.assertEqual((meta["calls"], meta["ordinals"]), (6, 5))

    def test_counts_absent(self) -> None:
        rows, meta = rep.convert(write_run(self.dir, counts=None), REF_LABEL)
        self.assertEqual(meta["capped"], {})
        self.assertTrue(all(r["reason"] is None for r in rows))

    def test_results_absent(self) -> None:
        with self.assertRaises(FileNotFoundError):
            rep.convert(self.dir, REF_LABEL)
        self.assertEqual(rep.main(["--run", str(self.dir), "--reference", "Ref-1.0", "--out", str(self.dir / "c.jsonl")]), rep.EXIT_SKIP)

    def test_bad_line(self) -> None:
        run = write_run(self.dir, results=[RESULTS[0], {"seq": 2, "ord": 1, "status": "weird"}])
        with self.assertRaisesRegex(rep.ImportError_, r"results\.jsonl:2"):
            rep.convert(run, REF_LABEL)

    def test_main_writes_rows_and_meta(self) -> None:
        run = write_run(self.dir)
        out = self.dir / "o" / "calls.jsonl"
        self.assertEqual(rep.main(["--run", str(run), "--reference", "Ref-1.0", "--out", str(out)]), 0)
        self.assertEqual(len(out.read_text(encoding="utf-8").splitlines()), 6)
        self.assertEqual(json.loads((self.dir / "o" / "calls.meta.json").read_text())["never_called"], [7100])


class ImgDiffTest(unittest.TestCase):
    def sites(self, ours: dict | None = None) -> dict[tuple[str, str], dict]:
        out = imd.convert(json.loads(json.dumps(DIFF)), REF_LABEL, CORE, ours, source="x")
        self.assertEqual(ps.validate_patchsites(out), [])
        return {(s["site"], s["family"]): s for s in out["sites"]}

    def test_kinds_and_targets(self) -> None:
        s = self.sites()
        ref = {k: (v["by"][REF_LABEL]["kind"], v["by"][REF_LABEL]["target"]) for k, v in s.items()}
        self.assertEqual(ref[("0x1000", "code")], ("inline_hook", {"space": "core", "rva": "0x40"}))
        self.assertEqual(ref[("0x1100", "code")], ("ret_patch", None))
        self.assertEqual(ref[("0x1200", "code")], ("inline_hook", {"space": "image", "rva": "0x3000"}))
        self.assertEqual(ref[("0x2000", "slot")], ("fnptr", {"space": "core", "rva": "0x40"}))
        self.assertEqual(ref[("0x2010", "slot")], ("data", {"space": "heap", "bytes": "aabbccdd00000000"}))
        self.assertNotIn(("0x2008", "slot"), s)
        self.assertEqual(ref[("0x3000", "slot")], ("vtable", {"space": "system", "module": "KERNEL32.dll"}))
        self.assertNotIn(("0x3100", "slot"), s)
        self.assertEqual(ref[("0x3200", "slot")], ("data_ptr", {"space": "heap"}))
        self.assertTrue(all(v["by"][REF_LABEL]["phase"] == "initialize" for v in s.values()))
        self.assertTrue(all(v["verdict"] == "inapplicable" for v in s.values()))

    def test_noise_pages_are_volatile_and_excluded(self) -> None:
        out = imd.convert(json.loads(json.dumps(DIFF)), REF_LABEL, CORE)
        self.assertEqual(out["volatile_pages"], {REF_LABEL: ["0x5000"]})
        self.assertFalse([x for x in out["sites"] if x["site"].startswith("0x50")])
        self.assertEqual(out["recorded"]["snapshot"]["phase"], "InitializeGame.ret")

    def test_join_with_ours(self) -> None:
        s = self.sites(ours_patchsites())
        verdicts = {k: v["verdict"] for k, v in s.items()}
        self.assertEqual(verdicts[("0x1000", "code")], "match")
        self.assertEqual(verdicts[("0x2000", "slot")], "match")
        self.assertEqual(verdicts[("0x1100", "code")], "differ")
        self.assertEqual(verdicts[("0x4000", "code")], "ours_only")
        self.assertEqual(verdicts[("0x6000", "code")], "host_only")
        self.assertEqual(verdicts[("0x1200", "code")], "ref_only")
        self.assertEqual(s[("0x1000", "code")]["func_name"], "fn_1000")
        self.assertEqual(s[("0x4000", "code")]["by"][REF_LABEL], None)

    def test_no_evidence_for_ours_compares_nothing(self) -> None:
        core_only = dict(ours_patchsites(), labels=["ref"], na={"ours": "core-only"})
        out = imd.convert(DIFF, REF_LABEL, CORE, core_only)
        self.assertEqual(ps.validate_patchsites(out), [])
        self.assertEqual(out["labels"], [REF_LABEL])
        self.assertEqual(out["inapplicable"], "no local patch evidence for ours: core-only")
        self.assertEqual({s["verdict"] for s in out["sites"]}, {"inapplicable"})

    def test_a_different_image_compares_nothing_and_decodes_nothing(self) -> None:
        class Other(HeaderlessImage):
            sha256 = "cd" * 32

            def func(self, rva: int):
                raise AssertionError("another image's functions must not decode the recording")

        local = dict(ours_patchsites(), image={"sha256": "cd" * 32})
        for sites, img, why in ((local, None, "the local patch evidence"), (ours_patchsites(), Other(), "the configured one"),
                                (None, Other(), "the configured one")):
            out = imd.convert(DIFF, REF_LABEL, CORE, sites, img=img)
            self.assertEqual(out["inapplicable"], f"the recording is of a different image than {why}")
            self.assertEqual(out["labels"], [REF_LABEL])
            self.assertEqual({s["verdict"] for s in out["sites"]}, {"inapplicable"})

    def test_bad_range(self) -> None:
        bad = json.loads(json.dumps(DIFF))
        bad["ranges"][0]["after"] = "00"
        with self.assertRaisesRegex(imd.DiffError, r"ranges\[0\]"):
            imd.convert(bad, REF_LABEL, CORE)

    def test_field_table_covers_the_format(self) -> None:
        self.assertEqual(imd.F["trva"], "rva")
        self.assertEqual(set(imd.F.values()) - set(json.dumps(DIFF).replace('"', " ").split()), set())


def ptr_table(at: int, n: int, module) -> tuple[str, str, list[dict]]:
    after = "".join(f"{0x7f0000001000 + 16 * i:016x}" for i in range(n))
    return "00" * 8 * n, after, [dec(at + 8 * i, "ptr", module, 0x40 + 16 * i) for i in range(n)]


def classify(*ranges: dict, img=None) -> dict:
    diff = {"v": 1, "image": {"sha256": "ab" * 32}, "ranges": list(ranges)}
    out = imd.convert(diff, REF_LABEL, CORE, img=img, source="x")
    assert ps.validate_patchsites(out) == [], ps.validate_patchsites(out)
    return out


class HeaderlessImage:
    """Stands in for patchdiff.Image: one section from 0x1000, a single function start."""

    sha256 = "ab" * 32

    class Sec:
        name = ".text"

    def section(self, rva: int):
        return self.Sec() if rva >= 0x1000 else None

    def func(self, rva: int):
        return rva

    def in_iat(self, rva: int) -> bool:
        return False


class ImgDiffRulesTest(unittest.TestCase):
    def test_iat_bound_to_system_is_import_binding(self) -> None:
        out = classify(rng(0x3100, "11" * 24, "22" * 24, False,
                           [dec(0x3100, "ptr", "KERNEL32.dll"), dec(0x3108, "ptr", CORE), dec(0x3110, "ptr", "user32.dll")],
                           iat=True, section=".rdata"))
        self.assertEqual([(s["site"], s["kind"], s["by"][REF_LABEL]["target"]["space"]) for s in out["sites"]],
                         [("0x3108", "iat", "core")])
        self.assertEqual(out["summary"]["excluded"]["iat_system"], 2)

    def test_pointer_table_in_code_section_is_slots(self) -> None:
        before, after, decoded = ptr_table(0x8000, 6, CORE)
        out = classify(rng(0x8000, before, after, True, decoded, section=".tbl"))
        self.assertEqual(len(out["sites"]), 6)
        self.assertEqual({(s["family"], s["kind"]) for s in out["sites"]}, {("slot", "fnptr")})
        self.assertEqual(out["summary"]["by_kind"], {"fnptr": 6})
        self.assertEqual(out["summary"]["tables"],
                         [{"section": ".tbl", "start": "0x8000", "entries": 6, "target_space": "core"}])

    def test_tables_split_on_gap_and_target_space(self) -> None:
        b1, a1, d1 = ptr_table(0x8000, 4, CORE)
        b2, a2, d2 = ptr_table(0x8020, 4, "image")
        b3, a3, d3 = ptr_table(0x8100, 2, CORE)
        out = classify(rng(0x8000, b1 + b2, a1 + a2, False, d1 + d2, section=".tbl"),
                       rng(0x8100, b3, a3, False, d3, section=".tbl"))
        self.assertEqual([(t["start"], t["entries"], t["target_space"]) for t in out["summary"]["tables"]],
                         [("0x8000", 4, "core"), ("0x8020", 4, "image")])

    def test_unexplained_bytes_after_a_table_are_a_code_patch(self) -> None:
        before, after, decoded = ptr_table(0x8000, 2, CORE)
        out = classify(rng(0x8000, before + "4889", after + "c390", True, decoded))
        code = [s for s in out["sites"] if s["family"] == "code"]
        self.assertEqual([(s["site"], s["kind"]) for s in code], [("0x8010", "ret_patch")])

    def test_pe_header_ranges_are_excluded(self) -> None:
        hdr = [rng(0x2, "00" * 4, "11" * 4, False, section=None),
               rng(0x80, "00" * 8, "11" * 8, False, [dec(0x80, "ptr", "image", 0)], section=None)]
        for img in (None, HeaderlessImage()):
            out = classify(*hdr, rng(0x2000, "00" * 8, "11" * 8, False), img=img)
            self.assertEqual([s["site"] for s in out["sites"]], ["0x2000"])
            self.assertEqual(out["summary"]["excluded"]["pe_header"], 2)

    def test_core_pointer_in_noise_range_is_signal(self) -> None:
        out = classify(rng(0x5000, "00" * 10, "11" * 10, False,
                           [dec(0x5000, "ptr", CORE), dec(0x5008, "ptr", None, None)], noise=True),
                       rng(0x5100, "00", "ff", False, noise=True),
                       rng(0x6000, "00" * 8, "11" * 8, False, [dec(0x6000, "ptr", "user32.dll")], noise=True))
        self.assertEqual([(s["site"], s["kind"], s["by"][REF_LABEL]["target"]) for s in out["sites"]],
                         [("0x5000", "fnptr", {"space": "core", "rva": "0x40"})])
        self.assertEqual(out["volatile_pages"][REF_LABEL], ["0x5000", "0x6000"])
        self.assertEqual(out["summary"]["excluded"]["noise"], 2)

    def test_summary_lines(self) -> None:
        before, after, decoded = ptr_table(0x8000, 4, CORE)
        lines = imd.summary_lines(classify(rng(0x8000, before, after, True, decoded, section=".tbl"))["summary"])
        self.assertIn("4-entry pointer table in .tbl at 0x8000 -> core", lines)


class RunParityL20Test(unittest.TestCase):
    def inputs(self, root: Path) -> tuple[Path, Path]:
        """A recorded run with both files, and a config whose only core is a core-only reference."""
        run = write_run(root)
        (run / imd.DIFF_NAME).write_text(json.dumps(DIFF), encoding="utf-8")
        cov = root / "coverage.tsv"
        cov.write_text("".join(f"{o}\tN{o}\tnoname\tboot\ta\n" for o in (7001, 7002, 7003, 7004, 7005)),
                       encoding="utf-8")
        sig = root / "sig.json"
        sig.write_text(json.dumps({"ordinals": {str(o): {"args": [], "ret": "int"} for o in (7001, 7002)}}))
        stage = root / "stage"
        stage.mkdir()
        for name in (diffcall.WORKER_EXE, CORE):
            (stage / name).write_bytes(b"MZ")
        cfg = {"v": 1, "wine": "w", "reference": "Ref-1.0", "sigtable": str(sig), "coverage": str(cov),
               "cores": {"Ref-1.0": {"stage": str(stage), "driver": "handoff", "core": str(stage / CORE), "mode": "core-only"}}}
        cfg_path = root / "cfg.json"
        cfg_path.write_text(json.dumps(cfg))
        return run, cfg_path

    def test_a_recording_alone_is_reported_without_a_local_headline(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            run, cfg_path = self.inputs(root)
            out = root / "out"
            report = ["report", "--config", str(cfg_path), "--out", str(out), "--l20-run"]
            stdout = io.StringIO()
            with contextlib.redirect_stdout(stdout):
                self.assertEqual(run_parity.main([*report, str(run)]), 0)
            self.assertIn("RECORDED headline=25.0%", stdout.getvalue())
            self.assertNotIn("PARITY headline", stdout.getvalue())
            md = (out / "REPORT.md").read_text()
            self.assertTrue(md.startswith("# Loader parity report (recorded session only)"))
            self.assertNotIn("PARITY headline", md)
            self.assertNotIn("headline above", md)
            parity = json.loads((out / "parity.json").read_text())
            self.assertEqual(ps.validate_parity(parity), [])
            self.assertEqual(set(parity["inputs"]["tiers"].values()), {"not run"})
            self.assertFalse((out / "run.json").exists())
            (root / "nothing").mkdir()
            self.assertEqual(run_parity.main([*report, str(root / "nothing")]), run_parity.EXIT_INPUT)
            (out / "run.json").write_text(json.dumps({"v": 1, "run": "x", "created": [], "stages": {}}))
            self.assertEqual(run_parity.main([*report, str(run)]), run_parity.EXIT_GATE)
            self.assertFalse((out / "parity.json").exists())

    def full_run(self, root: Path, ours_mode: str, recorded_sha: str | None = None) -> tuple[int, dict, str]:
        """all --l20-run with an image-mode reference; the tier 2 workers are written in place of running them."""
        run, cfg_path = self.inputs(root)
        image = root / "img.exe"
        image.write_bytes(build_pe())
        sha = hashlib.sha256(image.read_bytes()).hexdigest()
        diff = dict(DIFF, image={"sha256": recorded_sha or sha})
        (run / imd.DIFF_NAME).write_text(json.dumps(diff), encoding="utf-8")
        cfg = json.loads(cfg_path.read_text())
        cfg["cores"]["Ref-1.0"]["mode"] = "image"
        cfg["cores"]["ours"] = dict(cfg["cores"]["Ref-1.0"], mode=ours_mode)
        cfg.update(game_dir=str(root), image={"path": str(image), "sha256": sha, "import_name": "core.dll"})
        cfg_path.write_text(json.dumps(cfg))

        def workers(config: dict, into: Path) -> diffcall.Tier2Run:
            labels = [label for label, core in config["cores"].items() if core["mode"] == "image"]
            dirs = {label: write_worker(into / label, label, sha, [write(0x1050, b"\xc3")]) for label in labels}
            return diffcall.Tier2Run(dirs, dict.fromkeys(labels, 0))

        out = root / "out"
        with mock.patch.object(diffcall, "run_tier2", side_effect=workers), \
                mock.patch("cases_synth.generate", return_value=[]):
            code = run_parity.main(["all", "--config", str(cfg_path), "--out", str(out), "--l20-run", str(run)])
        if code != 0:
            return code, {}, ""
        return code, json.loads((out / "parity.json").read_text()), (out / "REPORT.md").read_text()

    def assert_not_compared(self, parity: dict, md: str, why: str) -> None:
        recorded = parity["recorded"]
        self.assertEqual(recorded["inputs"]["tiers"]["t2"], "inapplicable")
        self.assertEqual(recorded["takeovers_ref_only"], [])
        self.assertTrue(recorded["patched"])
        self.assertIn(f"Game functions {REF_LABEL} patches: {len(recorded['patched'])}. Not compared: {why}.", md)
        self.assertIn("| 0x1000 |", md)
        self.assertEqual(recorded["headline"]["tested"], 4)
        self.assertIn("## Per area", md)

    def test_a_core_only_ours_leaves_the_recording_uncompared(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            code, parity, md = self.full_run(Path(tmp), "core-only")
            self.assertEqual(code, 0)
            self.assert_not_compared(parity, md, "no local patch evidence for ours: core-only")

    def test_a_recording_of_another_image_is_not_compared(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            code, parity, md = self.full_run(Path(tmp), "image")
            self.assertEqual((code, parity["recorded"]["inputs"]["tiers"]["t2"]), (0, "ok"))
            self.assertIn(f"{REF_LABEL} takes over that ours doesn't", md)
        with tempfile.TemporaryDirectory() as tmp:
            code, parity, md = self.full_run(Path(tmp), "image", recorded_sha="cd" * 32)
            self.assertEqual(code, 0)
            self.assert_not_compared(parity, md, "the recording is of a different image than the configured one")
            self.assertEqual(parity["inputs"]["tiers"]["t2"], "ok")

    def test_report_imports_both(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            run, cfg_path = self.inputs(root)
            out = root / "out"
            with mock.patch("cases_synth.generate", return_value=[]):
                self.assertEqual(run_parity.main(["tier3", "--config", str(cfg_path), "--out", str(out)]), 0)
            self.assertEqual(run_parity.main(["report", "--config", str(cfg_path), "--out", str(out),
                                              "--l20-run", str(run)]), 0)
            parity = json.loads((out / "parity.json").read_text())
            self.assertEqual(ps.validate_parity(parity), [])
            self.assertEqual(parity["recorded"]["inputs"]["reference"], REF_LABEL)
            self.assertTrue((out / "recorded" / "calls.jsonl").is_file())
            self.assertTrue((out / "recorded" / "patchsites.json").is_file())
            md = (out / "REPORT.md").read_text()
            self.assertIn("| 0x1000 |", md)
            self.assertIn(f"Game functions {REF_LABEL} patches: ", md)
            self.assertNotIn(f"{REF_LABEL} takes over", md)
            self.assertEqual(parity["recorded"]["takeovers_ref_only"], [])
            self.assertIn("## Recorded session (real launcher)", md)
            self.assertIn(run_parity.IMAGE_MODE_NA, md)


class PrivateRunTest(PrivateTestCase):
    def private_file(self, relative: Path) -> Path:
        raw = os.environ.get("OL_PARITY_L20_RUN")
        if not raw:
            self.skipTest("OL_PARITY_L20_RUN unset (private recorded run)")
        if not (Path(raw) / relative).is_file():
            self.skipTest(f"private input {Path(raw) / relative} is absent")
        return Path(raw)

    def test_private_replay_converts(self) -> None:
        run = self.private_file(rep.RESULTS)
        rows, meta = rep.convert(run, REF_LABEL)
        self.assertEqual(meta["calls"], len(rows))

    def test_private_image_diff_converts(self) -> None:
        run = self.private_file(Path(imd.DIFF_NAME))
        out = imd.convert(imd.load_diff(run / imd.DIFF_NAME), REF_LABEL, os.environ.get("OL_PARITY_L20_CORE", CORE))
        self.assertEqual(ps.validate_patchsites(out), [])


class PrivateRunSkipTests(unittest.TestCase):
    def test_absent_inputs_skip_before_asserting(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            for raw in (tmp, str(Path(tmp) / "absent"), ""):
                result = unittest.TestResult()
                with mock.patch.dict(os.environ, {"OL_PARITY_L20_RUN": raw}):
                    unittest.defaultTestLoader.loadTestsFromTestCase(PrivateRunTest).run(result)
                self.assertEqual((len(result.skipped), result.errors, result.failures), (2, [], []), raw)


class TrampolineTargetTests(unittest.TestCase):
    def test_moduleless_target_joins_ours_alloc_as_opaque(self):
        rec = imd.map_target({"module": None, "addr": "0x7f0000001000", "rva": None}, "core.dll")
        self.assertEqual(rec, {"space": "heap"})
        ours = {"space": "alloc", "base": "0x7e0000000000", "offset": "0x40"}
        self.assertEqual(imd._target_key(rec), imd._target_key(ours))
        self.assertEqual(imd._target_key({"space": "heap"}), imd._target_key(ours))


class NeedsGameStatusTests(unittest.TestCase):
    def test_needs_game_maps_to_unreplayable_and_keeps_reason(self):
        rec = {"seq": 7, "ord": 13, "phase": "ingame", "tid": 1, "status": "needs_game", "detail": "no world"}
        row = rep.to_row(rec, "stamp", "ref", "ours", "plugin", {})
        self.assertIsNone(row["results"]["ours"])
        self.assertEqual(row["verdicts"]["ours"]["status"], "unreplayable")
        self.assertEqual(row["verdicts"]["ours"]["detail"], "needs_game: no world")


class ReplayStatusesTests(unittest.TestCase):
    EXPECTED = {
        "match": ("ok", "match", None),
        "differ": ("ok", "differ", "ret32: want 0x1 got 0x0"),
        "crash": ("exception", "crash", "Segmentation fault at 0x0"),
        "unimplemented": ("missing_export", "unimplemented", None),
        "unreplayable": (None, "unreplayable", "ptr arg0"),
        "no_comparison": ("ok", "n/a", "no_comparison: void(void): nothing to compare"),
        "needs_game": (None, "unreplayable", "needs_game: unbound fn"),
        "needs_game_registration": ("ok", "unreplayable", "needs_game_registration: missing const (then match)"),
        "forwarded": ("ok", "n/a", "forwarded: game.slot.alpha"),
        "forward_args_differ": ("ok", "differ", "forward_args_differ: game.slot.beta: arg0 differs"),
        "fake_agrees": ("ok", "unreplayable", "fake_agrees: fake data: synth_a"),
        "fake_differs": ("ok", "unreplayable", "fake_differs: fake data: synth_b; ret differs"),
    }

    def test_all_twelve_statuses_convert_and_validate(self) -> None:
        self.assertEqual(set(rep.REPLAY_STATUSES), set(self.EXPECTED))
        details = {
            "match": "",
            "differ": "ret32: want 0x1 got 0x0",
            "crash": "Segmentation fault at 0x0",
            "unimplemented": "",
            "unreplayable": "ptr arg0",
            "no_comparison": "void(void): nothing to compare",
            "needs_game": "needs_game: unbound fn",
            "needs_game_registration": "needs_game_registration: missing const (then match)",
            "forwarded": "game.slot.alpha",
            "forward_args_differ": "game.slot.beta: arg0 differs",
            "fake_agrees": "fake data: synth_a",
            "fake_differs": "fake data: synth_b; ret differs",
        }
        records = [
            {"seq": i, "ord": 7100 + i, "phase": "boot", "tid": 1, "status": status, "detail": details[status]}
            for i, status in enumerate(rep.REPLAY_STATUSES, 1)
        ]
        with tempfile.TemporaryDirectory() as tmp:
            run = write_run(Path(tmp), results=records, counts=None)
            rows, meta = rep.convert(run, REF_LABEL)
        self.assertEqual(len(rows), 12)
        self.assertEqual(meta["by_phase"]["boot"], {s: 1 for s in rep.REPLAY_STATUSES})
        for status, row in zip(rep.REPLAY_STATUSES, rows):
            self.assertEqual(ps.validate_call(row), [], status)
            want_result, want_verdict, want_detail = self.EXPECTED[status]
            self.assertEqual(row["results"]["ours"], want_result, status)
            self.assertEqual(row["verdicts"]["ours"]["status"], want_verdict, status)
            self.assertEqual(row["verdicts"]["ours"]["detail"], want_detail, status)

    def test_mapped_status_with_empty_detail_keeps_status_name(self) -> None:
        for status, verdict in rep.VERDICT_STATUS.items():
            rec = {"seq": 1, "ord": 7200, "phase": "boot", "tid": 1, "status": status, "detail": ""}
            row = rep.to_row(rec, "stamp", REF_LABEL, "ours", "boot", {})
            self.assertEqual(ps.validate_call(row), [], status)
            self.assertEqual(row["verdicts"]["ours"], {"status": verdict, "detail": status})

    def test_unknown_status_with_valid_fields_raises(self) -> None:
        bad = [{"seq": 1, "ord": 7201, "phase": "boot", "tid": 1, "status": "not_a_real_status", "detail": ""}]
        with tempfile.TemporaryDirectory() as tmp:
            run = write_run(Path(tmp), results=bad, counts=None)
            with self.assertRaisesRegex(rep.ImportError_, r"results\.jsonl:1: not a replay result line"):
                rep.convert(run, REF_LABEL)

    def test_rollup_excludes_non_verdicts_and_counts_forward_args_differ(self) -> None:
        records = [
            {"seq": i, "ord": 7100 + i, "phase": "boot", "tid": 1, "status": status, "detail": "d"}
            for i, status in enumerate(rep.REPLAY_STATUSES, 1)
        ]
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            run = write_run(root, results=records, counts=None)
            rows, _ = rep.convert(run, REF_LABEL)
            calls_path = root / "calls.jsonl"
            calls_path.write_text("".join(json.dumps(r) + "\n" for r in rows), encoding="utf-8")
            cov = root / "coverage.tsv"
            cov.write_text("".join(f"{7100 + i}\tN{i}\tnoname\tboot\ta\n" for i in range(1, 13)), encoding="utf-8")
            parity, _ = pr.build(cov, None, None, calls_path, {})
        self.assertEqual(ps.validate_parity(parity), [])
        by_status = {status: parity["ordinals"][i]["status"] for i, status in enumerate(rep.REPLAY_STATUSES)}
        self.assertEqual(by_status, {
            "match": "match",
            "differ": "mismatch",
            "crash": "mismatch",
            "unimplemented": "missing",
            "unreplayable": "untested",
            "no_comparison": "untested",
            "needs_game": "untested",
            "needs_game_registration": "untested",
            "forwarded": "untested",
            "forward_args_differ": "mismatch",
            "fake_agrees": "untested",
            "fake_differs": "untested",
        })
        h = parity["headline"]
        self.assertEqual((h["match"], h["mismatch"], h["missing"], h["tested"], h["untested"], h["opaque"], h["pct"]),
                         (1, 3, 1, 5, 7, 0, 20.0))


if __name__ == "__main__":
    unittest.main()
