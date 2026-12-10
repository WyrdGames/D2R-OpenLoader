"""Marks the tests that need private inputs; run_private_tests.py runs exactly these."""

from __future__ import annotations

import unittest


class PrivateTestCase(unittest.TestCase):
    """Each test skips itself unless the private files it reads exist."""
