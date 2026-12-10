"""Tests for the private-only runner's exit status, on synthetic stand-ins for the private inputs."""

from __future__ import annotations

import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

from test_l20_import import write_run

RUNNER = Path(__file__).resolve().parent / "run_private_tests.py"


class RunPrivateTests(unittest.TestCase):
    def run_with(self, **private: str) -> subprocess.CompletedProcess:
        env = {k: v for k, v in os.environ.items() if not k.startswith("OL_PARITY_")}
        env.update(private, PYTHONDONTWRITEBYTECODE="1")
        return subprocess.run([sys.executable, str(RUNNER)], env=env, capture_output=True, text=True, timeout=120)

    def test_exit_status(self):
        with tempfile.TemporaryDirectory() as tmp:
            skipped = self.run_with()
            self.assertEqual(skipped.returncode, 77, skipped.stderr)
            self.assertIn("test_private_replay_converts", skipped.stderr)
            self.assertIn("test_reference_cores_resolve", skipped.stderr)
            self.assertNotIn("test_kinds_and_targets", skipped.stderr)
            run = write_run(Path(tmp))
            passed = self.run_with(OL_PARITY_L20_RUN=str(run))
            self.assertEqual(passed.returncode, 0, passed.stderr)
            (run / "replay" / "results.jsonl").write_text("not json\n")
            self.assertEqual(self.run_with(OL_PARITY_L20_RUN=str(run)).returncode, 1)


if __name__ == "__main__":
    unittest.main()
