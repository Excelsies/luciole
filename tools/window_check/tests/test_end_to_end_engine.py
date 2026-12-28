"""Real runs with and without --engine: what lies beside the binary in the running app's file system view."""

import os
import shutil
import subprocess
import unittest
from pathlib import Path

from e2e_support import (command, make_work_folder, private_named, real_run, result_of, stop, wait_for_app)


@real_run
class EngineEndToEnd(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.work, cls.binary, cls.folder = make_work_folder()
        # An engine the host has beside the binary, and another one to give the tool.
        cls.beside = cls.work / "incant-engine"
        cls.given = cls.work / "engines" / "incant-engine"
        cls.given.parent.mkdir()
        for path, name in ((cls.beside, "beside"), (cls.given, "given")):
            path.write_text(f"#!/bin/sh\necho {name}\n")
            path.chmod(0o755)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.work)

    def app_view(self, name: str, *options: str) -> tuple[str | None, dict]:
        """The engine beside the binary as the running app sees it, or None, and the run's result."""
        output = self.work / name
        words = command(self.binary, self.folder, output, *options, "wait:10000")
        tool = subprocess.Popen(words, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
        self.addCleanup(stop, tool)
        wait_for_app()
        root = Path(f"/proc/{private_named('luciole')[0]}/root")
        path = root / self.beside.relative_to("/")
        seen = path.read_text() if os.path.lexists(path) else None
        _, errors = tool.communicate(timeout=120)
        self.assertEqual(tool.returncode, 0, errors)
        return seen, result_of(output)

    def test_the_given_engine_is_beside_the_binary_and_named_in_the_result(self):
        seen, result = self.app_view("with", "--engine", str(self.given))
        self.assertEqual(seen, self.given.read_text())
        self.assertEqual(result["engine"], str(self.given))

    def test_without_the_option_there_is_no_engine_and_the_result_says_so(self):
        seen, result = self.app_view("without")
        self.assertIsNone(seen)
        self.assertEqual(result["engine"], "")


if __name__ == "__main__":
    unittest.main()
