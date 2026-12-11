"""gap_report tests. Every ordinal, sequence number and detail string here is invented."""

import contextlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import gap_report as gr


def call(seq, ord_, status="match", phase="boot", detail="", tid=1):
    return {"seq": seq, "ord": ord_, "phase": phase, "tid": tid, "status": status, "detail": detail}


def never(ord_):
    return {"kind": "never_called", "ord": ord_}


SAMPLE = [
    call(1, 7001),
    call(9, 7002, "differ", detail="late"),
    call(4, 7003, "crash", detail="early", tid=2),
    call(5, 7002, "unimplemented", detail="stub"),
    call(6, 7002),
    call(20, 7001, phase="title"),
    call(21, 7004, "unreplayable", phase="title", detail="no size"),
    call(30, 7005, phase="save"),
    never(7100),
    never(7099),
    never(7100),
]


class Case(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = Path(tmp.name)

    def write(self, name, text):
        path = self.dir / name
        path.write_text(text, encoding="utf-8")
        return str(path)

    def results(self, records):
        return self.write("results.jsonl", "".join(json.dumps(r) + "\n" for r in records))

    def counts(self, data):
        return self.write("counts.json", json.dumps(data))

    def run_main(self, *argv):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            try:
                code = gr.main(list(argv))
            except SystemExit as exc:
                code = exc.code
        return code, out.getvalue(), err.getvalue()

    def report(self, records, *argv):
        code, out, err = self.run_main(self.results(records), "--json", *argv)
        self.assertEqual(code, 0, err)
        return json.loads(out)


class ReportTest(Case):
    def test_phase_counts_and_order(self):
        phases = self.report(SAMPLE)["phases"]
        self.assertEqual([p["phase"] for p in phases], ["boot", "title", "save"])
        self.assertEqual(phases[0]["counts"],
                         {"match": 2, "differ": 1, "crash": 1, "unimplemented": 1, "unreplayable": 0,
                          "no_comparison": 0, "needs_game": 0, "needs_game_registration": 0, "forwarded": 0,
                          "forward_args_differ": 0, "fake_agrees": 0, "fake_differs": 0})
        self.assertEqual(phases[0]["match_pct"], 40.0)

    def test_failing_ordinals_sorted_by_first_failing_seq(self):
        boot = self.report(SAMPLE)["phases"][0]
        self.assertEqual([(o["ord"], o["first_failing_seq"]) for o in boot["ordinals"]], [(7003, 4), (7002, 5)])
        self.assertEqual(boot["ordinals"][1]["details"], ["stub", "late"])
        self.assertEqual(boot["ordinals"][1]["counts"]["match"], 1)

    def test_first_divergence_is_lowest_seq(self):
        phases = self.report(SAMPLE)["phases"]
        self.assertEqual(phases[0]["first_divergence"],
                         {"seq": 4, "ord": 7003, "tid": 2, "status": "crash", "detail": "early"})
        self.assertIsNone(phases[2]["first_divergence"])
        self.assertEqual(phases[2]["ordinals"], [])

    def test_details_are_distinct_and_capped(self):
        records = [call(i, 7001, "differ", detail=d) for i, d in enumerate(["", "a", "a", "b", "c", "d"])]
        self.assertEqual(self.report(records)["phases"][0]["ordinals"][0]["details"], ["a", "b", "c"])

    def test_never_called_and_single_phase(self):
        report = self.report(SAMPLE)
        self.assertEqual(report["never_called"], [7099, 7100])
        self.assertEqual([(e["ord"], e["phase"]) for e in report["single_phase"]],
                         [(7002, "boot"), (7003, "boot"), (7004, "title"), (7005, "save")])

    def test_phase_filter(self):
        report = self.report(SAMPLE, "--phase", "title")
        self.assertEqual([p["phase"] for p in report["phases"]], ["title"])
        self.assertEqual(report["single_phase"], [{"ord": 7004, "phase": "title"}])
        self.assertEqual(report["never_called"], [7099, 7100])

    def test_top_keeps_earliest_and_counts_the_rest(self):
        boot = self.report(SAMPLE, "--top", "1")["phases"][0]
        self.assertEqual([o["ord"] for o in boot["ordinals"]], [7003])
        self.assertEqual(boot["omitted_ordinals"], 1)
        self.assertEqual(boot["counts"]["differ"], 1)

    def test_needs_game_is_its_own_column_outside_match_pct(self):
        records = [call(1, 7001, "needs_game", detail="needs_game: game.fn.a"), call(2, 7002),
                   call(3, 7003, "differ", detail="d"), call(4, 7001, "needs_game", detail="needs_game: game.fn.a")]
        boot = self.report(records)["phases"][0]
        self.assertEqual(boot["counts"]["needs_game"], 2)
        self.assertEqual(boot["match_pct"], 50.0)
        self.assertEqual(boot["first_divergence"]["seq"], 3)
        self.assertEqual(boot["ordinals"][0]["counts"]["needs_game"], 2)
        out = self.run_main(self.results(records))[1]
        self.assertIn("| boot | 4 | 1 | 1 | 0 | 0 | 0 | 0 | 2 | 0 | 0 | 0 | 0 | 0 | 50.0 | 50.0 | - | 50.0 |", out)

    def test_needs_game_registration_stays_out_of_match_pct_and_the_first_divergence(self):
        records = [call(1, 7001, "needs_game_registration", detail="needs_game_registration: game.const.a"),
                   call(2, 7002), call(3, 7003, "needs_game_registration", detail="needs_game_registration: game.const.a")]
        boot = self.report(records)["phases"][0]
        self.assertEqual(boot["counts"]["needs_game_registration"], 2)
        self.assertEqual((boot["match_pct"], boot["raw_match_pct"]), (100.0, 100.0))
        self.assertIsNone(boot["first_divergence"])
        self.assertEqual([o["ord"] for o in boot["ordinals"]], [7001, 7003])
        out = self.run_main(self.results(records))[1]
        self.assertIn("| boot | 3 | 1 | 0 | 0 | 0 | 0 | 0 | 0 | 2 | 0 | 0 | 0 | 0 | 100.0 | 100.0 | - | 33.3 |", out)
        self.assertIn("`needs_game_registration: game.const.a`", out)

    def test_no_comparison_stays_out_of_match_pct_and_first_divergence(self):
        records = [call(1, 7001, "no_comparison", detail="void(void): nothing to compare"),
                   call(2, 7002),
                   call(3, 7003, "differ", detail="ret32: want 0x1 got 0x2"),
                   call(4, 7004, "no_comparison", detail="void return, no out buffers to compare")]
        boot = self.report(records)["phases"][0]
        self.assertEqual(boot["counts"]["no_comparison"], 2)
        self.assertEqual((boot["match_pct"], boot["raw_match_pct"]), (50.0, 50.0))
        self.assertEqual(boot["first_divergence"]["seq"], 3)
        out = self.run_main(self.results(records))[1]
        self.assertIn("| boot | 4 | 1 | 1 | 0 | 0 | 0 | 2 | 0 | 0 | 0 | 0 | 0 | 0 | 50.0 | 50.0 | - | 50.0 |", out)

    def test_registration_miss_annotation_keeps_the_verdict_and_is_shown(self):
        miss = "game.const.a, game.field.b"
        records = [call(1, 7001, "needs_game_registration", detail="needs_game_registration: " + miss + " (then match)"),
                   call(2, 7001, "differ", detail="ret8: want 0x1 got 0x0"),
                   call(3, 7002, "forwarded", detail="game.slot.s"), call(4, 7003)]
        for record in records[:3]:
            record["registration_miss"] = miss
        boot = self.report(records)["phases"][0]
        self.assertEqual(boot["counts"]["differ"], 1)
        self.assertEqual(boot["counts"]["forwarded"], 1)
        self.assertEqual((boot["match_pct"], boot["forward_pct"]), (50.0, 100.0))
        self.assertEqual(boot["first_divergence"]["seq"], 2)
        self.assertEqual((boot["registration_miss_calls"], boot["registration_miss_ordinals"]), (3, [7001, 7002]))
        self.assertEqual(boot["ordinals"][0]["registration_miss"], [miss])
        out = self.run_main(self.results(records))[1]
        self.assertIn("3 calls, ordinals 7001, 7002, are in groups that missed", out)
        self.assertIn("only a `match` or `fake_agrees` became `needs_game_registration`", out)
        self.assertIn("`registration miss: game.const.a, game.field.b`", out)

    def test_registration_miss_must_be_a_string(self):
        record = call(1, 7001)
        record["registration_miss"] = 3
        code, _, err = self.run_main(self.results([record]))
        self.assertEqual(code, 2)
        self.assertIn("'registration_miss' must be a string", err)

    def test_forwarded_calls_have_their_own_columns_outside_match_pct(self):
        records = [call(1, 7001, "forwarded", detail="game.slot.a"), call(2, 7002),
                   call(3, 7001, "forwarded", detail="game.slot.a"), call(4, 7003, "differ", detail="d"),
                   call(5, 7001, "forward_args_differ", detail="game.slot.a: arg0 core got 0x1, slot got 0x2"),
                   call(6, 7001, "forwarded", detail="game.slot.a")]
        boot = self.report(records)["phases"][0]
        self.assertEqual((boot["counts"]["forwarded"], boot["counts"]["forward_args_differ"]), (3, 1))
        self.assertEqual(boot["match_pct"], 50.0)
        self.assertEqual(boot["forward_pct"], 75.0)
        self.assertEqual(boot["first_divergence"]["seq"], 4)
        self.assertEqual([(o["ord"], o["first_failing_seq"]) for o in boot["ordinals"]], [(7003, 4), (7001, 5)])
        self.assertEqual(boot["ordinals"][1]["details"], ["game.slot.a: arg0 core got 0x1, slot got 0x2"])
        out = self.run_main(self.results(records))[1]
        self.assertIn("| phase | calls | match | differ | crash | unimplemented | unreplayable | no_comparison | needs_game | needs_game_registration | forwarded | "
                      "forward_args_differ | fake_agrees | fake_differs | raw match % | match % excl. fake | forward % | judged % |",
                      out)
        self.assertIn("| boot | 6 | 1 | 1 | 0 | 0 | 0 | 0 | 0 | 0 | 3 | 1 | 0 | 0 | 50.0 | 50.0 | 75.0 | 100.0 |", out)

    def test_fake_data_counts_only_in_raw_match_pct(self):
        records = [call(1, 7001, "fake_agrees", detail="fake data: game.fn.a"), call(2, 7002),
                   call(3, 7001, "fake_agrees", detail="fake data: game.fn.a"),
                   call(4, 7003, "fake_differs", detail="fake data: game.fn.b; ret32: want 0x1 got 0x2"),
                   call(5, 7004, "differ", detail="d")]
        boot = self.report(records)["phases"][0]
        self.assertEqual((boot["counts"]["fake_agrees"], boot["counts"]["fake_differs"]), (2, 1))
        self.assertEqual(boot["match_pct"], 50.0)
        self.assertEqual(boot["raw_match_pct"], 60.0)
        self.assertEqual(boot["first_divergence"]["seq"], 5)
        self.assertEqual([(o["ord"], o["first_failing_seq"]) for o in boot["ordinals"]], [(7003, 4), (7004, 5)])
        out = self.run_main(self.results(records))[1]
        self.assertIn("| boot | 5 | 1 | 1 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 2 | 1 | 60.0 | 50.0 | - | 100.0 |", out)

    def test_unknown_phases_follow_known_ones_by_first_seq(self):
        records = [call(1, 7001, phase="stash"), call(2, 7001, phase="cube"), call(3, 7001, phase="save"),
                   call(4, 7001), call(5, 7001, phase="stash")]
        self.assertEqual([p["phase"] for p in self.report(records)["phases"]], ["boot", "save", "stash", "cube"])
        self.assertEqual([p["phase"] for p in self.report(records, "--phase", "cube")["phases"]], ["cube"])

    def test_top_must_be_positive(self):
        code, _, err = self.run_main(self.results(SAMPLE), "--top", "0")
        self.assertEqual(code, 2)
        self.assertIn("at least 1", err)


class CountsTest(Case):
    def test_accepted_layouts(self):
        want = {7001: 12, 7002: 3}
        for data in (
            {"7001": {"1": 10, "2": 2}, "7002": {"1": 3}},
            {"7001": 12, "7002": 3},
            {"v": 1, "counts": {"7001": {"count": 12}, "7002": 3}},
            {"ords": {"7001": 12, "7002": 3}},
            [{"ord": 7001, "tid": 1, "count": 10}, {"ord": 7001, "tid": 2, "count": 2}, {"ord": 7002, "count": 3}],
        ):
            with self.subTest(data=data):
                self.assertEqual(gr.load_counts(self.counts(data)), want)

    def test_empty_counts(self):
        self.assertEqual(gr.load_counts(self.counts({})), {})

    def test_unrecognised_layout_is_an_error(self):
        for data in ({"total": 5}, {"7001": "many"}, {"7001": -1}, [{"ord": 7001}], 5):
            with self.subTest(data=data), self.assertRaises(gr.InputError):
                gr.load_counts(self.counts(data))

    def test_volume_in_report(self):
        path = self.counts({"7003": {"1": 40}, "7500": 2})
        report = self.report(SAMPLE, "--counts", path)
        self.assertEqual([o["recorded_calls"] for o in report["phases"][0]["ordinals"]], [40, None])
        self.assertEqual(report["recorded_total"], {"calls": 42, "ordinals": 2})
        out = self.run_main(self.results(SAMPLE), "--counts", path)[1]
        self.assertIn("Recorded calls, whole run: 42 across 2 ordinals.", out)
        self.assertIn("| 7003 | 4 | 0 | 0 | 1 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 40 | `early` |", out)
        self.assertIn("| 7002 | 5 | 1 | 1 | 0 | 1 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | - | `stub`<br>`late` |", out)


class MarkdownTest(Case):
    def test_sections(self):
        code, out, _ = self.run_main(self.results(SAMPLE))
        self.assertEqual(code, 0)
        self.assertIn("| boot | 5 | 2 | 1 | 1 | 1 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 40.0 | 40.0 | - | 100.0 |", out)
        self.assertIn("| **total** | 8 | 4 | 1 | 1 | 1 | 1 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 57.1 | 57.1 | - | 87.5 |", out)
        self.assertIn("Judged: 87.5% (7/8).", out)
        self.assertIn("## Top unjudged reasons\n\n| count | reason |\n| --- | --- |\n| 1 | `unreplayable: no size` |", out)
        self.assertIn("First divergence: seq 4, ordinal 7003, thread 2, crash: `early`", out)
        self.assertIn("## Phase: save\n\nFirst divergence: none.", out)
        self.assertIn("## Never called\n\n7099, 7100\n", out)
        self.assertIn("- boot: 7002, 7003\n- title: 7004\n- save: 7005\n", out)
        self.assertNotIn("recorded", out)

    def test_phase_of_only_needs_game_calls_still_lists_ordinals_and_bindings(self):
        records = [call(1, 7001), call(2, 7002, "needs_game", phase="title", detail="needs_game: game.fn.a, game.field.b"),
                   call(3, 7003, "fake_differs", phase="title", detail="fake data: game.fn.c")]
        out = self.run_main(self.results(records))[1]
        title = out.split("## Phase: title\n")[1].split("\n## ")[0]
        self.assertIn("First divergence: none.", title)
        self.assertIn("| ordinal | first failing seq |", title)
        self.assertIn("| 7002 | 2 |", title)
        self.assertIn("`needs_game: game.fn.a, game.field.b`", title)
        self.assertIn("| 7003 | 3 |", title)
        boot = out.split("## Phase: boot\n")[1].split("\n## ")[0]
        self.assertNotIn("| ordinal |", boot)

    def test_detail_cannot_break_the_table(self):
        out = self.run_main(self.results([call(1, 7001, "differ", detail="a|b\nc `d`")]))[1]
        self.assertIn("| `` a\\|b c `d` `` |", out)

    def test_top_note(self):
        out = self.run_main(self.results(SAMPLE), "--top", "1")[1]
        self.assertIn("1 more failing ordinals omitted by `--top`.", out)

    def test_top_unjudged_reasons_normalized_and_capped_at_20(self):
        records = [call(1, 7001), call(2, 7002, "forwarded", detail="game.slot.x")]
        seq = 3
        for idx in range(25):
            copies = 3 if idx == 0 else (2 if idx == 1 else 1)
            for copy in range(copies):
                detail = f"reentrant depth 2 in seq {10 + copy}; needs_game: game.fn.miss_{idx:02d} (then differ: ret32)"
                records.append(call(seq, 7100 + idx, "needs_game", detail=detail))
                seq += 1
        report = self.report(records)
        self.assertEqual(report["judged"], {"judged": 2, "total": 30, "pct": 6.7})
        reasons = report["unjudged_reasons"]
        self.assertEqual(len(reasons), 20)
        self.assertEqual(reasons[0], {"reason": "needs_game: game.fn.miss_00", "count": 3})
        self.assertEqual(reasons[1], {"reason": "needs_game: game.fn.miss_01", "count": 2})
        out = self.run_main(self.results(records))[1]
        self.assertIn("Judged: 6.7% (2/30).", out)
        self.assertIn("## Top unjudged reasons", out)
        self.assertIn("| 3 | `needs_game: game.fn.miss_00` |", out)

    def test_empty_input(self):
        code, out, _ = self.run_main(self.results([]))
        self.assertEqual(code, 0)
        self.assertIn("No replayed calls.", out)
        self.assertIn("## Never called\n\nNone.", out)


class BadInputTest(Case):
    def test_bad_lines_are_reported_with_their_number(self):
        bad = {
            "not JSON": "{",
            "not a JSON object": "[]",
            "unknown kind": json.dumps({"kind": "other", "ord": 1}),
            "'ord' must be": json.dumps(never(-1)),
            "'seq' must be": json.dumps(call(True, 7001)),
            "'phase' must be": json.dumps(call(1, 7001, phase="")),
            "unknown status": json.dumps(call(1, 7001, "ok")),
            "'detail' must be": json.dumps(call(1, 7001, detail=3)),
        }
        for message, line in bad.items():
            with self.subTest(line=line):
                path = self.write("results.jsonl", json.dumps(call(1, 7001)) + "\n" + line + "\n")
                code, out, err = self.run_main(path)
                self.assertEqual((code, out), (2, ""))
                self.assertIn(":2: ", err)
                self.assertIn(message, err)

    def test_missing_file(self):
        code, _, err = self.run_main(str(self.dir / "absent.jsonl"))
        self.assertEqual(code, 2)
        self.assertIn("absent.jsonl", err)


if __name__ == "__main__":
    unittest.main()
