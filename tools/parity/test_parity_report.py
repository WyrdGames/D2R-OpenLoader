"""Tests for parity_report.build on invented coverage, surface, patchsites and calls records."""

from __future__ import annotations

import json
import tempfile
import unittest
from pathlib import Path

import parity_report as pr
import parity_schema as ps

COVERAGE = [
    (1, "Alpha", "pluginsdk", "plugin", "a"),
    (2, "Beta", "pluginsdk", "plugin", "a"),
    (3, "Gamma", "noname", "boot", "c"),
    (4, "Delta", "noname", "save", "d"),
    (5, "Epsilon", "noname", "units", "a"),
    (6, "Zeta", "noname", "ui", "a"),
    (7, "Eta", "noname", "strings", "a"),
    (8, "Theta", "kernel32", "tables", "b"),
    (9, "Iota", "noname", "network", "a"),
    (10, "Kappa", "noname", "render", "a"),
]
SIG = {"ordinals": {str(o): {"args": [], "ret": "int"} for o in (1, 2, 3, 4, 5, 6, 9, 10)}}
NA = "image build 1 != 2"


def call(ordinal: int, n: int, ours: str, rr: str = "n/a", **kw) -> dict:
    rec = {"k": "call", "case": f"x/synthetic/{ordinal}/{n:04d}", "ord": ordinal, "area": "x", "batch": "x/synthetic",
           "source": "synthetic", "ref": "ref", "results": {"ref": "ok", "ours": "ok", "rr": None},
           "verdicts": {"ours": {"status": ours, "detail": None}, "rr": {"status": rr, "detail": NA}}}
    rec.update(kw)
    return rec


CALLS = [
    call(1, 0, "match"), call(1, 1, "match", fidelity="recorded_match"),
    call(2, 0, "match"), call(2, 1, "differ"),
    call(3, 0, "crash"),
    call(4, 0, "unimplemented"), call(4, 1, "unimplemented"),
    call(5, 0, "differ"),
    call(6, 0, "denied"),
    call(10, 0, "unreplayable"),
]


def site(rva: str, verdict: str, ref_ord: int | None, ours_by: dict | None = None, **kw) -> dict:
    ref_by = None if ref_ord is None else {"phase": "prepare", "kind": "inline_hook",
                                           "target": {"space": "core", "ord": ref_ord}}
    rec = {"site": rva, "family": "code", "kind": "inline_hook", "section": ".text", "func": "0x1000",
           "func_name": "game_fn", "by": {"ref": ref_by, "ours": ours_by}, "verdict": verdict}
    rec.update(kw)
    return rec


PATCHSITES = {
    "v": 1, "image": {"sha256": "ab" * 32}, "labels": ["ref", "ours"], "na": {"rr": NA},
    "volatile_pages": {"ref": ["0x5000"], "ours": []},
    "sites": [
        site("0x1a2b30", "ref_only", 5),
        site("0x1a2c00", "ours_only", None, {"phase": "initialize", "kind": "inline_hook",
                                             "target": {"space": "core", "ord": 9}}),
        site("0x1a2d00", "match", 1, {"phase": "prepare", "kind": "inline_hook",
                                      "target": {"space": "core", "ord": 1}}),
        site("0x1a2e00", "ref_only", 9),
    ],
    "summary": {"by_verdict": {}, "by_kind": {}, "by_section": {}},
}


def export(o: int, name: str, cls: str, area: str, **kw) -> dict:
    return {"ordinal": o, "name": name, "area": area, "class": cls, **kw}


SURFACE = {
    "ours": {"total": 10, "classes": {}},
    "cores": {
        "ref": {"identity": {"sha256": "cd" * 32, "file": "ref.dll"}, "exports": [
            export(1, "Alpha", "real", "plugin"),
            export(8, "Theta", "forwarded", "tables", forwarder="KERNEL32.Theta"),
            export(11, "Lambda", "missing", "unmapped"),
        ]},
        "rr": {"identity": {"sha256": "ef" * 32, "file": "rr.dll"}, "exports": [export(1, "Alpha", "real", "plugin")]},
    },
    "image": None, "compositions": [], "extras": [],
}


class BuildTest(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self._tmp.name)
        lines = ["# ordinal\tname\tgroup\tarea\tclass\timported_by_image"]
        lines += ["\t".join(map(str, row)) + "\ty" for row in COVERAGE]
        self.coverage = self.dir / "coverage.tsv"
        self.coverage.write_text("\n".join(lines) + "\n", encoding="utf-8")
        self.surface = self._json("surface.json", SURFACE)
        self.patchsites = self._json("patchsites.json", PATCHSITES)
        self.calls = self.dir / "calls.jsonl"
        self.calls.write_text("".join(json.dumps(c) + "\n" for c in CALLS), encoding="utf-8")

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def _json(self, name: str, obj: dict) -> Path:
        p = self.dir / name
        p.write_text(json.dumps(obj), encoding="utf-8")
        return p

    def full(self) -> tuple[dict, str]:
        parity, md = pr.build(self.coverage, self.surface, self.patchsites, self.calls, SIG)
        self.assertEqual(ps.validate_parity(parity), [])
        return parity, md

    def rows(self, parity: dict) -> dict[int, dict]:
        return {r["ordinal"]: r for r in parity["ordinals"]}

    def test_patchsites_fixture_is_valid(self) -> None:
        self.assertEqual(ps.validate_patchsites(PATCHSITES), [])
        for c in CALLS:
            self.assertEqual(ps.validate_call(c), [])

    def test_headline_math(self) -> None:
        parity, md = self.full()
        h = parity["headline"]
        self.assertEqual((h["match"], h["mismatch"], h["missing"], h["tested"], h["untested"]), (1, 1, 3, 5, 6))
        self.assertEqual(h["pct"], 20.0)
        self.assertEqual(h["denominator"], 8)
        self.assertEqual(h["coverage_pct"], 62.5)
        line = ps.headline_line(h)
        self.assertEqual(line, "PARITY headline=20.0% (match 1 / mismatch 1 / missing 3 of 5 tested; 6 untested)")
        self.assertEqual(md.rstrip().splitlines()[-1], line)

    def test_rollup_statuses(self) -> None:
        rows = self.rows(self.full()[0])
        want = {1: "match", 2: "mismatch", 3: "missing", 4: "missing", 5: "missing", 6: "untested",
                7: "untested", 8: "untested", 9: "untested", 10: "untested", 11: "untested"}
        self.assertEqual({o: r["status"] for o, r in rows.items()}, want)

    def test_unimplemented_only_rolls_up_to_missing_even_for_real_class(self) -> None:
        coverage = self.dir / "cov-a.tsv"
        coverage.write_text("4\tDelta\tnoname\tsave\ta\n", encoding="utf-8")
        calls = self.dir / "calls-a.jsonl"
        calls.write_text(json.dumps(call(4, 0, "unimplemented")) + "\n", encoding="utf-8")
        parity, _ = pr.build(coverage, None, None, calls, SIG)
        self.assertEqual(parity["ordinals"][0]["status"], "missing")

    def test_ref_only_site_turns_real_class_failure_into_missing(self) -> None:
        r = self.rows(self.full()[0])[5]
        self.assertEqual(r["class"], "real")
        self.assertEqual(r["t2"], {"sites": ["0x1a2b30"], "verdict": "ref_only"})

    def test_untested_reasons(self) -> None:
        rows = self.rows(self.full()[0])
        got = {o: rows[o]["untested_reason"] for o in (6, 7, 8, 9, 10)}
        self.assertEqual(got, {6: "denied", 7: "no typed signature", 8: "forwarder", 9: "no cases", 10: "unreplayable"})
        self.assertIsNone(rows[1]["untested_reason"])

    def test_reference_only_export_gets_a_row(self) -> None:
        r = self.rows(self.full()[0])[11]
        self.assertEqual((r["name"], r["area"], r["class"]), ("Lambda", None, None))
        self.assertIn("unmapped", self.full()[0]["areas"])

    def test_areas(self) -> None:
        areas = self.full()[0]["areas"]
        self.assertEqual((areas["plugin"]["match"], areas["plugin"]["mismatch"], areas["plugin"]["pct"]), (1, 1, 50.0))
        self.assertEqual(areas["plugin"]["coverage_pct"], 100.0)
        self.assertEqual(areas["save"]["missing"], 1)
        self.assertIsNone(areas["ui"]["pct"])

    def test_other_core_is_na_with_reason(self) -> None:
        parity, md = self.full()
        self.assertEqual(parity["inputs"]["others"], ["rr"])
        self.assertEqual(self.rows(parity)[1]["t3"]["others"]["rr"], {"status": "n/a", "reason": NA})
        self.assertIn(f"n/a ({NA})", md)

    def test_takeovers_and_gaps(self) -> None:
        parity, md = self.full()
        self.assertEqual([t["site"] for t in parity["takeovers_ref_only"]], ["0x1a2b30", "0x1a2e00"])
        self.assertEqual(parity["takeovers_ref_only"][0]["target_ord"], 5)
        self.assertIn("## Game functions ref takes over that ours doesn't", md)
        self.assertIn("| 0x1a2c00 | game_fn | inline_hook | initialize |", md)
        gaps = [(g["ordinal"], g["kind"], g["score"]) for g in pr._gaps(parity["ordinals"])]
        self.assertEqual(gaps, [(4, "missing", 15), (3, "missing", 15), (5, "missing", 12),
                                (2, "mismatch", 10), (9, "takeover", 3)])
        self.assertIn("| 1 | 4 | Delta | save | missing | 15 | 2 |", md)

    def test_t3_detail(self) -> None:
        r = self.rows(self.full()[0])[4]
        self.assertEqual(r["t3"]["by_status"], {"unimplemented": 2})
        self.assertEqual(r["t3"]["examples"], ["x/synthetic/4/0000", "x/synthetic/4/0001"])
        self.assertEqual(self.rows(self.full()[0])[1]["t3"]["fidelity"], {"recorded_match": 1})

    def test_without_optional_inputs(self) -> None:
        parity, md = pr.build(self.coverage, None, None, None, SIG)
        self.assertEqual(ps.validate_parity(parity), [])
        h = parity["headline"]
        self.assertEqual((h["tested"], h["untested"], h["pct"], h["coverage_pct"]), (0, 10, None, 0.0))
        self.assertEqual(parity["inputs"]["tiers"], {"t1": "not run", "t2": "not run", "t3": "not run"})
        self.assertTrue(all(r["surface"] is None and r["t2"] is None and r["t3"] is None for r in parity["ordinals"]))
        self.assertEqual(parity["takeovers_ref_only"], [])
        self.assertIn("Tier 2 not run.", md)
        self.assertIn("Tier 3 not run.", md)
        self.assertEqual(md.rstrip().splitlines()[-1], ps.headline_line(h))

    def test_without_sigtable_denominator_is_all_rows(self) -> None:
        parity, md = pr.build(self.coverage, None, None, self.calls, {})
        self.assertEqual(parity["headline"]["denominator"], 10)
        self.assertIn("ordinal rows (no sigtable)", md)

    def test_bad_calls_line_is_rejected(self) -> None:
        bad = self.dir / "bad.jsonl"
        bad.write_text(json.dumps({"k": "call", "ord": 1}) + "\n", encoding="utf-8")
        with self.assertRaisesRegex(ValueError, r"bad\.jsonl:1"):
            pr.build(self.coverage, None, None, bad, SIG)

    def test_recorded_session_has_its_own_headline(self) -> None:
        rec_label = "rec"
        recs = [dict(call(1, 0, "match"), ref=rec_label, phase="boot"), dict(call(2, 0, "crash"), ref=rec_label),
                dict(call(99, 0, "differ"), ref=rec_label)]
        rec_calls = self.dir / "rec.jsonl"
        rec_calls.write_text("".join(json.dumps(r) + "\n" for r in recs), encoding="utf-8")
        rec_sites = dict(PATCHSITES, labels=[rec_label, "ours"], volatile_pages={rec_label: [], "ours": []},
                         sites=[dict(site("0x1a2b30", "ref_only", 5), by={rec_label: {
                             "phase": "initialize", "kind": "inline_hook", "target": {"space": "core", "rva": "0x40"}},
                             "ours": None})])
        meta = {"run": "R1", "by_phase": {"boot": {"match": 1}}, "capped": {"1": 5}, "never_called": [7]}
        parity, md = pr.build(self.coverage, self.surface, self.patchsites, self.calls, SIG,
                              recorded={"calls": rec_calls, "patchsites": self._json("rec-sites.json", rec_sites),
                                        "meta": meta},
                              image_mode_na="not reproducible here")
        self.assertEqual(ps.validate_parity(parity), [])
        rec = parity["recorded"]
        self.assertEqual((rec["headline"]["match"], rec["headline"]["mismatch"]), (1, 1))
        self.assertEqual(rec["inputs"]["reference"], rec_label)
        self.assertEqual(rec["outside_coverage"], {"ordinals": 1, "calls": 1})
        self.assertEqual([t["site"] for t in rec["takeovers_ref_only"]], ["0x1a2b30"])
        self.assertEqual(parity["headline"]["match"], 1)
        self.assertIn("## Recorded session (real launcher)", md)
        self.assertIn(pr.recorded_line(rec["headline"]), md)
        self.assertIn("In-worker ref image mode: not reproducible here.", md)
        self.assertIn("Capped by the recorder (calls kept, a lower bound): 1 (5).", md)
        self.assertIn("| 0x1a2b30 | game_fn | inline_hook | core+0x40 |", md)
        self.assertEqual(md.rstrip().splitlines()[-1], ps.headline_line(parity["headline"]))

    def test_opaque_is_counted_apart_from_the_headline(self) -> None:
        coverage = self.dir / "cov-o.tsv"
        coverage.write_text("1\tAlpha\tpluginsdk\tplugin\ta\n2\tBeta\tpluginsdk\tplugin\ta\n"
                            "3\tGamma\tnoname\tboot\ta\n4\tDelta\tnoname\tboot\ta\n", encoding="utf-8")
        calls = self.dir / "calls-o.jsonl"
        recs = [call(1, 0, "opaque", rr="opaque"), call(1, 1, "opaque", rr="opaque"),
                call(2, 0, "match"), call(2, 1, "opaque"),
                call(3, 0, "bad_case"), call(4, 0, "differ")]
        calls.write_text("".join(json.dumps(r) + "\n" for r in recs), encoding="utf-8")
        sig = {"ordinals": {str(o): {"args": [], "ret": "int"} for o in (1, 2, 3, 4)}}
        parity, md = pr.build(coverage, None, None, calls, sig)
        self.assertEqual(ps.validate_parity(parity), [])
        rows = self.rows(parity)
        self.assertEqual({o: r["status"] for o, r in rows.items()},
                         {1: "opaque", 2: "match", 3: "untested", 4: "mismatch"})
        self.assertEqual(rows[3]["untested_reason"], "bad case")
        self.assertEqual(rows[1]["t3"]["others"]["rr"], {"status": "opaque"})
        h = parity["headline"]
        self.assertEqual((h["match"], h["mismatch"], h["opaque"], h["tested"], h["untested"], h["pct"]),
                         (1, 1, 1, 2, 1, 50.0))
        self.assertEqual(parity["areas"]["plugin"]["opaque"], 1)
        self.assertEqual(parity["areas"]["plugin"]["pct"], 100.0)
        self.assertIn("opaque (not comparable under D-3): 1 ordinals", md)
        self.assertIn("| plugin | 2 | 1 | 0 | 0 | 1 | 0 | 100.0% |", md)
        self.assertIn("| bad case | 1 |", md)
        self.assertIn("| rr | 0 | 0 | 1 |", md)


if __name__ == "__main__":
    unittest.main()
