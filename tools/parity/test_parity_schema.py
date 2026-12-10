"""Self-tests for parity_schema validators and the run_parity CLI seam (synthetic records only)."""

from __future__ import annotations

import contextlib
import io
import json
import os
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import parity_schema as ps
import diffcall
import run_parity


def write_rec(**kw):
    rec = {"k": "write", "phase": "prepare", "rva": "0x1a2b30", "len": 2, "old": "4889", "new": "e900",
           "ctx_rva": "0x1a2b30", "ctx": "e900000000000000", "sec": ".text",
           "slots": [{"off": "0x1a2b30", "space": "other", "offset": None, "ord": None}]}
    rec.update(kw)
    return rec


def case_rec(**kw):
    rec = {"k": "case", "case": "strings/synthetic/1202/0003", "ord": 1202, "area": "strings",
           "batch": "strings/synthetic", "prelude": False, "source": "synthetic",
           "args": [{"k": "int", "v": "0x5"}, {"k": "f64", "v": "0x3ff0000000000000"}, {"k": "cstr", "s": "abc"},
                    {"k": "wstr", "s": "abc"}, {"k": "buf", "buf": "b0"}, {"k": "img", "rva": "0x1234"},
                    {"k": "null"}],
           "bufs": {"b0": {"size": 4, "hex": "a5a5"}}, "ret": {"kind": "int", "size": 4}}
    rec.update(kw)
    return rec


def result_rec(**kw):
    rec = {"k": "result", "case": "c", "label": "ref", "status": "ok", "rax": "0x1", "xmm0": "0x0",
           "ret_ptr": None, "ret_deref": None, "bufs": {"b0": "00ff"},
           "image_writes": [{"rva": "0x13", "old": "00", "new": "01", "ctx_rva": "0x10", "ctx": "0000000100000000",
                             "slots": [{"off": "0x10", "space": "other", "offset": None, "ord": None}]}],
           "image_writes_total": 1, "ms": 1.2}
    rec.update(kw)
    return rec


def worker_rec(**kw):
    rec = {"v": 1, "label": "ref", "mode": "image", "driver": "handoff",
           "core": {"path": "core.dll", "base": "0x20000000"},
           "image": {"path": "img.pe", "sha256": "00", "base": "0x10000000", "size": "0x1000"},
           "arena": {"base": "0x60000000000", "size": "0x4000000"}, "settle_ms": 250,
           "phases": [{"phase": "load", "status": "ok", "ms": 1.0, "threads": 1},
                      {"phase": "map", "status": "ok", "ms": 2.0},
                      {"phase": "host", "status": "skipped", "ms": 0}],
           "volatile_pages": ["0x3000"], "exit": 0}
    rec.update(kw)
    return rec


class SchemaTests(unittest.TestCase):
    def test_write_records(self):
        self.assertEqual(ps.validate_write_record(write_rec()), [])
        self.assertTrue(ps.validate_write_record(write_rec(len=3)))
        self.assertTrue(ps.validate_write_record(write_rec(rva="1a2b30")))
        self.assertTrue(ps.validate_write_record(write_rec(phase="boot")))
        self.assertEqual(ps.validate_write_record(write_rec(rva="0x1a2b37")), [])
        self.assertTrue(ps.validate_write_record(write_rec(ctx_rva="0x1a2b28")))
        self.assertTrue(ps.validate_write_record(write_rec(ctx_rva="0x1a2b31")))
        self.assertTrue(ps.validate_write_record(write_rec(ctx="00" * (ps.CTX_BYTES + 1))))
        self.assertTrue(ps.validate_write_record(write_rec(slots=[])))
        self.assertTrue(ps.validate_write_record({k: v for k, v in write_rec().items() if k != "slots"}))
        bulk = {"k": "bulk", "phase": "initialize", "rva": "0x2000", "len": 8192, "pages": 2, "fnv_new": "0xabc",
                "slots": []}
        self.assertEqual(ps.validate_write_record(bulk), [])
        self.assertTrue(ps.validate_write_record(dict(bulk, slots=write_rec()["slots"])))
        self.assertTrue(ps.validate_write_record(dict(bulk, len=16)))
        self.assertEqual(ps.validate_write_record(dict(bulk, partial=True)), [])
        self.assertTrue(ps.validate_write_record(write_rec(partial=False)))
        prot = {"k": "protect", "phase": "prepare", "rva": "0x1000", "size": 4096, "old": "RX", "new": "RWX"}
        self.assertEqual(ps.validate_write_record(prot), [])
        self.assertTrue(ps.validate_write_record(dict(prot, new="rwx")))
        self.assertTrue(ps.validate_write_record({"k": "other"}))

    def test_memmap(self):
        phase = {"phase": "initialize", "image": {"base": "0x10000000", "size": "0x2000"},
                 "modules": [{"name": "core.dll", "role": "core", "base": "0x20000000", "size": "0x1000"}],
                 "exec_regions": [{"base": "0x7ff000000", "size": "0x1000", "protect": "RX", "alloc_base": "0x7ff000000"}],
                 "core_exports": [{"ord": 1, "rva": "0x1010"}]}
        self.assertEqual(ps.validate_memmap({"v": 1, "phases": [phase]}), [])
        self.assertEqual(ps.validate_memmap_phase(dict(phase, image=None)), [])
        self.assertTrue(ps.validate_memmap_phase(dict(phase, modules=[{"name": "x", "role": "dll", "base": "0x1",
                                                                     "size": "0x1"}])))

    def test_worker(self):
        self.assertEqual(ps.validate_worker(worker_rec()), [])
        self.assertTrue(ps.validate_worker(worker_rec(image=None)))
        self.assertEqual(ps.validate_worker(worker_rec(mode="core-only", image=None)), [])
        out_of_order = worker_rec(phases=[{"phase": "map", "status": "ok", "ms": 1}])
        self.assertTrue(ps.validate_worker(out_of_order))

    def test_stdout_lines(self):
        ready = {"k": "ready", "label": "ref", "mode": "image", "phases": {"load": "ok", "prepare": "returned_zero"}}
        self.assertEqual(ps.validate_worker_line(ready), [])
        self.assertTrue(ps.validate_worker_line(dict(ready, phases={"boot": "ok"})))
        self.assertEqual(ps.validate_worker_line({"k": "fatal", "exit": 61, "why": "image base"}), [])
        self.assertEqual(ps.validate_worker_line(result_rec()), [])
        self.assertTrue(ps.validate_worker_line(result_rec(status="exception")))
        exc = {"code": "0xc0000005", "space": "core", "rva": None}
        self.assertEqual(ps.validate_result(result_rec(status="exception", exc=exc)), [])
        self.assertTrue(ps.validate_result(result_rec(image_writes_total=0)))
        w = result_rec()["image_writes"][0]
        no_ctx = {k: v for k, v in w.items() if not k.startswith("ctx")}
        self.assertTrue(ps.validate_result(result_rec(image_writes=[no_ctx])))
        self.assertTrue(ps.validate_result(result_rec(image_writes=[dict(w, ctx_rva="0x8")])))
        self.assertTrue(ps.validate_result(result_rec(image_writes=[dict(w, slots=[])])))
        heap_slot = {"off": "0x10", "space": "heap", "offset": None, "ord": None}
        self.assertEqual(ps.validate_result(result_rec(image_writes=[dict(w, slots=[heap_slot])])), [])
        self.assertTrue(ps.validate_result(result_rec(image_writes=[dict(w, slots=[dict(heap_slot, space="stack")])])))
        self.assertTrue(ps.validate_result(result_rec(image_writes=[dict(w, slots=[dict(heap_slot, off="0x18")])])))
        bulk = {"rva": "0x2000", "old": "", "new": "", "len": 8192, "fnv_new": "0xabc", "slots": []}
        self.assertEqual(ps.validate_result(result_rec(image_writes=[bulk])), [])
        bare = {k: v for k, v in bulk.items() if k not in ("old", "new")}
        self.assertEqual(ps.validate_result(result_rec(image_writes=[bare])), [])
        self.assertTrue(ps.validate_result(result_rec(image_writes=[dict(bulk, ctx_rva="0x2000", ctx="")])))
        self.assertTrue(ps.validate_result(result_rec(image_writes=[dict(bulk, len=16)])))
        self.assertTrue(ps.validate_result(result_rec(image_writes=[dict(bulk, slots=[heap_slot])])))
        self.assertTrue(ps.validate_result(result_rec(image_writes=[{"rva": "0x2000", "old": "", "new": "",
                                                                     "slots": []}])))
        ret_alloc = {"space": "alloc", "rva": None, "ord": None}
        self.assertEqual(ps.validate_result(result_rec(ret_ptr=ret_alloc)), [])
        bad = {"k": "result", "case": "", "label": "ref", "status": "bad_case", "reason": "bad case line", "ms": 0}
        self.assertEqual(ps.validate_worker_line(bad), [])
        self.assertTrue(ps.validate_result({k: v for k, v in bad.items() if k != "reason"}))
        too_many = [w] * 65
        self.assertTrue(ps.validate_result(result_rec(image_writes=too_many, image_writes_total=65)))
        self.assertTrue(ps.validate_worker_line({"k": "nope"}))

    def test_case(self):
        self.assertEqual(ps.validate_case(case_rec()), [])
        self.assertEqual(ps.validate_case(case_rec(source="trace:20000101T000000Z#42",
                                                   recorded={"rax": "0x1", "out": {"5": {"n": 2, "hex": "abcd"}}})), [])
        self.assertTrue(ps.validate_case(case_rec(source="trace:x")))
        self.assertTrue(ps.validate_case(case_rec(args=[{"k": "buf", "buf": "b9"}])))
        self.assertTrue(ps.validate_case(case_rec(args=[{"k": "int", "v": "0x1"}] * 13)))
        self.assertTrue(ps.validate_case(case_rec(args=[{"k": "ptr"}])))
        self.assertTrue(ps.validate_case(case_rec(ret={"kind": "struct"})))

    def test_call(self):
        call = {"k": "call", "case": "c", "ord": 1, "area": "plugin", "batch": "plugin/synthetic", "source": "synthetic",
                "ref": "ref", "results": {"ref": "ok", "ours": "ok", "rr": None},
                "verdicts": {"ours": {"status": "match", "detail": None}, "rr": {"status": "n/a"}}, "fidelity": None}
        self.assertEqual(ps.validate_call(call), [])
        self.assertTrue(ps.validate_call(dict(call, verdicts={"ref": {"status": "match"}})))
        self.assertTrue(ps.validate_call(dict(call, verdicts={"ours": {"status": "same"}})))
        for status in ("opaque", "bad_case"):
            self.assertEqual(ps.validate_call(dict(call, verdicts={"ours": {"status": status}})), [])
        self.assertEqual(ps.validate_call(dict(call, results={"ref": "bad_case", "ours": "ok"})), [])

    def test_patchsites(self):
        site = {"site": "0x1000", "family": "code", "kind": "inline_hook", "section": ".text", "func": "0x1000",
                "func_name": None,
                "by": {"ref": {"phase": "prepare", "kind": "inline_hook", "target": {"space": "core", "ord": 7}},
                       "ours": None},
                "verdict": "ref_only"}
        doc = {"v": 1, "image": {"sha256": "00"}, "labels": ["ref", "ours"], "na": {"rr": "core-only"},
               "volatile_pages": {"ref": [], "ours": ["0x2000"]}, "sites": [site],
               "summary": {"by_verdict": {"ref_only": 1}, "by_kind": {"inline_hook": 1}, "by_section": {".text": 1}}}
        self.assertEqual(ps.validate_patchsites(doc), [])
        self.assertTrue(ps.validate_patchsites(dict(doc, sites=[dict(site, family="slot")])))
        self.assertTrue(ps.validate_patchsites(dict(doc, sites=[dict(site, verdict="gone")])))

    def test_parity_and_headline(self):
        counts = {"match": 3, "mismatch": 1, "missing": 0, "untested": 6, "tested": 4, "pct": 75.0, "coverage_pct": 0.8}
        doc = {"v": 1, "generated": "now", "inputs": {}, "headline": counts, "areas": {"boot": counts},
               "ordinals": [{"ordinal": 1, "name": "Version", "area": "plugin", "status": "match"}],
               "takeovers_ref_only": []}
        self.assertEqual(ps.validate_parity(doc), [])
        opaque_row = {"ordinal": 2, "name": None, "area": None, "status": "opaque"}
        self.assertEqual(ps.validate_parity(dict(doc, ordinals=[opaque_row])), [])
        self.assertTrue(ps.validate_parity(dict(doc, ordinals=[{"ordinal": 1, "name": None, "area": None,
                                                                "status": "ok"}])))
        self.assertEqual(ps.headline_line(counts),
                         "PARITY headline=75.0% (match 3 / mismatch 1 / missing 0 of 4 tested; 6 untested)")
        self.assertIn("headline=n/a", ps.headline_line(dict(counts, pct=None)))


def run_cli(*argv: str, env: dict | None = None) -> tuple[int, str, str]:
    out, err = io.StringIO(), io.StringIO()
    environ = {k: v for k, v in os.environ.items() if k != run_parity.CONFIG_ENV}
    environ.update(env or {})
    with mock.patch.dict(os.environ, environ, clear=True), contextlib.redirect_stdout(out), \
            contextlib.redirect_stderr(err):
        code = run_parity.main(list(argv))
    return code, out.getvalue(), err.getvalue()


class RunParityTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def make_config(self, **overrides) -> Path:
        stage = self.root / "stage"
        stage.mkdir(exist_ok=True)
        for name in (diffcall.WORKER_EXE, "core.dll"):
            (stage / name).write_bytes(b"MZ")
        (self.root / "sig.json").write_text(json.dumps({"ordinals": {}}), encoding="utf-8")
        (self.root / "cov.tsv").write_text("# ordinal\tname\tgroup\tarea\tclass\textra\n1\tVersion\tg\tplugin\ta\tx\n",
                                           encoding="utf-8")
        cfg = {"v": 1, "wine": [], "env": {}, "reference": "ref",
               "cores": {"ref": {"stage": str(stage), "driver": "handoff", "core": "core.dll", "mode": "core-only"}},
               "sigtable": str(self.root / "sig.json"), "coverage": str(self.root / "cov.tsv")}
        cfg.update(overrides)
        path = self.root / "config.json"
        path.write_text(json.dumps(cfg), encoding="utf-8")
        return path

    def test_skip_without_config(self):
        for cmd in ("tier2", "tier3", "report", "all"):
            code, out, _ = run_cli(cmd, "--out", str(self.root / "out"))
            self.assertEqual(code, 77)
            self.assertEqual(len(out.strip().splitlines()), 1)
            self.assertIn(run_parity.CONFIG_ENV, out)

    def test_skip_when_config_or_input_missing(self):
        code, out, _ = run_cli("all", "--out", str(self.root / "out"),
                               env={run_parity.CONFIG_ENV: str(self.root / "nope.json")})
        self.assertEqual(code, 77)
        self.assertIn("nope.json", out)
        cfg = self.make_config(sigtable=str(self.root / "missing-sig.json"))
        code, out, _ = run_cli("all", "--config", str(cfg), "--out", str(self.root / "out"))
        self.assertEqual(code, 77)
        self.assertIn("missing-sig.json", out)

    def test_out_inside_a_work_tree_is_refused(self):
        cfg = self.make_config()
        (self.root / "tree" / ".git").mkdir(parents=True)
        code, _, err = run_cli("report", "--config", str(cfg), "--out", str(self.root / "tree" / "build" / "out"))
        self.assertEqual(code, 2)
        self.assertIn("inside the git work tree", err)
        self.assertFalse((self.root / "tree" / "build").exists())

    def test_core_label_that_is_a_path_is_input_error(self):
        core = {"stage": str(self.root), "driver": "handoff", "core": "core.dll", "mode": "core-only"}
        for label in ("../up", str(self.root / "abs")):
            cfg = self.make_config(reference=label, cores={label: core})
            code, _, err = run_cli("report", "--config", str(cfg), "--out", str(self.root / "out"))
            self.assertEqual(code, 2)
            self.assertIn("cannot name an output", err)

    def test_bad_config_is_input_error(self):
        cfg = self.make_config(reference="other")
        code, _, err = run_cli("report", "--config", str(cfg), "--out", str(self.root / "out"))
        self.assertEqual(code, 2)
        self.assertIn("reference", err)

    def test_image_mode_needs_import_name(self):
        img = self.root / "img.pe"
        img.write_bytes(b"MZ")
        cfg = self.make_config(cores={"ref": {"stage": str(self.root), "driver": "handoff", "core": "c.dll", "mode": "image"}},
                               image={"path": str(img), "sha256": "00"}, game_dir=str(self.root))
        code, _, err = run_cli("report", "--config", str(cfg), "--out", str(self.root / "out"))
        self.assertEqual(code, 2)
        self.assertIn("import_name", err)

    def test_report_runs_and_bad_sigtable_is_input_error(self):
        cfg = self.make_config()
        with mock.patch("cases_synth.generate", return_value=[]):
            self.assertEqual(run_cli("tier3", "--config", str(cfg), "--out", str(self.root / "out"))[0], 0)
        code, out, _ = run_cli("report", "--config", str(cfg), "--out", str(self.root / "out"))
        self.assertEqual(code, 0)
        self.assertTrue(out.startswith("PARITY headline="))
        (self.root / "bad-sig.json").write_text(json.dumps({"rows": []}), encoding="utf-8")
        cfg = self.make_config(sigtable=str(self.root / "bad-sig.json"))
        code, _, err = run_cli("report", "--config", str(cfg), "--out", str(self.root / "out"))
        self.assertEqual(code, 2)
        self.assertIn("ordinals", err)

    def test_loaders(self):
        self.make_config()
        cov = run_parity.load_coverage(self.root / "cov.tsv")
        self.assertEqual(cov[1]["area"], "plugin")
        self.assertEqual(cov[1]["extra"], "x")
        deny = self.root / "deny.txt"
        deny.write_text("# permanent\n1001 re-auth\n0x6b\n\n", encoding="utf-8")
        self.assertEqual(run_parity.load_deny(deny), {1001: "re-auth", 107: "denied"})
        self.assertEqual(run_parity.load_deny(None), {})


if __name__ == "__main__":
    unittest.main()
