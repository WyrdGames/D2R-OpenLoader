"""Runs only the tests that need private inputs.

Exit: 0 at least one ran and none failed, 1 a failure or a test module that does not import, 77 every one skipped.
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

from private_case import PrivateTestCase

EXIT_SKIP = 77


def _cases(suite: unittest.TestSuite):
    for item in suite:
        if isinstance(item, unittest.TestSuite):
            yield from _cases(item)
        else:
            yield item


def main() -> int:
    here = str(Path(__file__).resolve().parent)
    loader = unittest.TestLoader()
    found = loader.discover(here, top_level_dir=here)
    if loader.errors:
        print("\n".join(loader.errors), file=sys.stderr)
        return 1
    suite = unittest.TestSuite(t for t in _cases(found) if isinstance(t, PrivateTestCase))
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    if not result.wasSuccessful():
        return 1
    return EXIT_SKIP if len(result.skipped) == result.testsRun else 0


if __name__ == "__main__":
    sys.exit(main())
