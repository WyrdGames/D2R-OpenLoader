"""Tests for the guarded output writer and every tool that writes through it, on synthetic work trees."""

from __future__ import annotations

import contextlib
import io
import json
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import diffcall
import l20_imgdiff as imd
import l20_replay as rep
import private_out
import surface
from test_l20_import import DIFF, write_run
from test_surface import OURS_TSV, REF_EXPORTS, build_pe

TRACKED = "tracked file\n"


class WorkTreeFixture(unittest.TestCase):
    """A fake git work tree holding one tracked file, and a directory outside it."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name).resolve()
        self.tree = self.root / "tree"
        (self.tree / ".git").mkdir(parents=True)
        self.tracked = self.tree / "tracked.txt"
        self.tracked.write_text(TRACKED)
        self.outside = self.root / "outside"
        self.outside.mkdir()

    def tearDown(self):
        self.tmp.cleanup()

    def link(self, name: str, target: Path) -> Path:
        path = self.outside / name
        path.symlink_to(target)
        return path

    def quiet(self, fn, argv):
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            return fn(argv)


class GuardTests(WorkTreeFixture):
    def test_work_tree_paths_are_refused(self):
        linked = self.root / "linked"
        linked.mkdir()
        (linked / ".git").write_text("gitdir: elsewhere\n")
        for path in (self.tracked, self.tree / "new" / "out.json", self.tree / ".git" / "config", linked / "out"):
            with self.assertRaises(private_out.OutputRefused):
                private_out.write_text(path, "private")
        self.assertEqual(self.tracked.read_text(), TRACKED)
        self.assertFalse((self.tree / "new").exists())

    def test_symlinks_cannot_redirect_into_a_work_tree(self):
        for path in (self.link("to-file", self.tracked), self.link("dangling", self.tree / "not-yet"),
                     self.link("to-dir", self.tree) / "out.json"):
            with self.assertRaises(private_out.OutputRefused):
                private_out.write_text(path, "private")
        self.assertEqual(self.tracked.read_text(), TRACKED)
        self.assertFalse((self.tree / "not-yet").exists())

    def test_hard_links_keep_their_content(self):
        def linked(name: str) -> Path:
            path = self.outside / name
            os.link(self.tracked, path)
            return path

        private_out.write_text(linked("a"), "private")
        with private_out.replacing(linked("b")) as fh:
            fh.write("private")
        with private_out.new_log(linked("c")) as log:
            log.write(b"private")
        self.assertEqual(self.tracked.read_text(), TRACKED)
        self.assertEqual({(self.outside / n).read_text() for n in "abc"}, {"private"})
        self.assertEqual(sorted(p.name for p in self.outside.iterdir()), ["a", "b", "c"])

    def test_a_failed_write_leaves_the_earlier_file(self):
        path = self.outside / "calls.jsonl"
        private_out.write_text(path, "earlier")
        with self.assertRaises(RuntimeError), private_out.replacing(path) as fh:
            fh.write("half")
            raise RuntimeError
        self.assertEqual(path.read_text(), "earlier")
        self.assertEqual([p.name for p in self.outside.iterdir()], ["calls.jsonl"])

    def test_remove_drops_a_link_not_its_target(self):
        link = self.link("patchsites.json", self.tracked)
        private_out.remove(link)
        self.assertFalse(link.is_symlink())
        self.assertEqual(self.tracked.read_text(), TRACKED)

    def test_components(self):
        for name in ("..", ".", "", "/abs", "a/b", "..\\x", "C:\\x", "C:x", "trailing/"):
            with self.assertRaises(private_out.OutputRefused, msg=repr(name)):
                private_out.join(self.outside, name)
        self.assertEqual(private_out.join(self.outside, "Ref-1.0", "a b"), self.outside / "Ref-1.0" / "a b")

    def test_core_labels_cannot_leave_the_output_directory(self):
        for label in (str(self.root / "escaped"), "../../escaped"):
            core = {"stage": str(self.outside), "driver": "handoff", "core": "c.dll", "mode": "image"}
            cfg = {"reference": label, "cores": {label: core}}
            with self.assertRaises(private_out.OutputRefused):
                diffcall.run_tier2(cfg, self.outside / "out")
        self.assertFalse((self.root / "escaped").exists())
        self.assertFalse((self.outside / "escaped").exists())


class ImporterOutputTests(WorkTreeFixture):
    def test_l20_replay(self):
        run = write_run(self.outside)
        argv = ["--run", str(run), "--reference", "Ref-1.0", "--out"]
        for out in (self.tracked, self.link("calls.jsonl", self.tracked)):
            self.assertEqual(self.quiet(rep.main, argv + [str(out)]), 2)
        self.link("c2.meta.json", self.tracked)
        self.assertEqual(self.quiet(rep.main, argv + [str(self.outside / "c2.jsonl")]), 2)
        self.assertEqual(self.tracked.read_text(), TRACKED)

    def test_l20_imgdiff(self):
        diff = self.outside / imd.DIFF_NAME
        diff.write_text(json.dumps(DIFF))
        argv = ["--diff", str(diff), "--reference", "r", "--core-module", "RefCore.dll", "--out"]
        for out in (self.tracked, self.link("patchsites.json", self.tracked)):
            self.assertEqual(self.quiet(imd.main, argv + [str(out)]), 2)
        self.assertEqual(self.tracked.read_text(), TRACKED)

    def test_surface_symlinked_file(self):
        core, ours = self.outside / "Core.dll", self.outside / "ours.tsv"
        core.write_bytes(build_pe(exports=REF_EXPORTS))
        ours.write_text(OURS_TSV)
        argv = ["--core", f"ref={core}", "--ours", str(ours), "--out-dir", str(self.outside)]
        for name in ("surface.json", "surface.md"):
            link = self.link(name, self.tracked)
            self.assertEqual(self.quiet(surface.main, argv), 2)
            link.unlink()
        self.assertEqual(self.tracked.read_text(), TRACKED)


    def test_hard_linked_outputs(self):
        run = write_run(self.outside)
        out = self.outside / "calls.jsonl"
        os.link(self.tracked, out)
        self.assertEqual(self.quiet(rep.main, ["--run", str(run), "--reference", "r", "--out", str(out)]), 0)
        self.assertEqual(self.tracked.read_text(), TRACKED)


class E2eWorkDirTests(unittest.TestCase):
    def test_e2e_output_is_outside_the_checkout(self):
        tests = Path(__file__).resolve().parents[2] / "compat" / "parity" / "tests"
        with mock.patch("sys.path", [str(tests), *sys.path]):
            import e2e_parity
        seen: list[Path] = []

        def stage(args, work):
            seen.append(work)
            raise e2e_parity.Failed("stop after staging")

        argv = [x for flag in ("--worker", "--tls-host", "--refcore", "--ourscore", "--make-image")
                for x in (flag, "unused")] + ["--wine", "unused"]
        with mock.patch.object(e2e_parity, "stage", stage), contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(e2e_parity.main(argv), 1)
        self.addCleanup(seen[0].rmdir)
        private_out.resolve(seen[0] / "out")


if __name__ == "__main__":
    unittest.main()
