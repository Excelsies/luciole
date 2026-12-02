"""The accuracy fixture on two small cases: a built case verifies, a locked folder is relocked, a vanished one is reported."""

import os
import shutil
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import accuracy_fixture as af  # noqa: E402

TWO_CASES = {name: af.CASES[name] for name in ("case02_hardlinks_same", "case07_mode000")}


class BuiltCases(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.root = Path(self.directory.name)
        patch = mock.patch.dict(af.CASES, TWO_CASES, clear=True)
        patch.start()
        self.addCleanup(patch.stop)
        self.addCleanup(self.directory.cleanup)
        self.addCleanup(af.unlock, self.root)
        for name in TWO_CASES:
            af.build_case(self.root, name)

    def mode(self, relative: str) -> int:
        return os.stat(self.root / relative).st_mode & 0o777

    def test_hard_linked_names_count_once_in_the_truth(self):
        truth = af.json.loads((self.root / f"case02_hardlinks_same.{af.TRUTH}").read_text())
        self.assertEqual(truth["regular_names"], 5)
        self.assertEqual(truth["distinct_regular"], 2)
        self.assertEqual(truth["apparent_regular"], 10_500)

    def test_verify_matches_and_leaves_the_locked_folder_locked(self):
        self.assertEqual(af.verify(self.root), [])
        self.assertEqual(self.mode("case07_mode000/locked"), 0)

    def test_verify_reports_a_vanished_locked_folder_without_failing(self):
        af.unlock(self.root)
        shutil.rmtree(self.root / "case07_mode000" / "locked")
        problems = af.verify(self.root)
        self.assertTrue(any(problem.startswith("case07_mode000.entries") for problem in problems), problems)


if __name__ == "__main__":
    unittest.main()
