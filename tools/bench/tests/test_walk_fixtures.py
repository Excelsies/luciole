"""The walk benchmark trees on a small profile: counts match the manifest, depth is reached, a second build is a no-op."""

import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import walk_fixtures as wf  # noqa: E402

SMALL = {"entries": 4000, "seed": 7, "big": (1, 300, 400), "min_free": 0}


class SmallTree(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.root = Path(self.directory.name)
        wf.PROFILES["small-test"] = SMALL
        self.addCleanup(wf.PROFILES.pop, "small-test")
        self.addCleanup(self.directory.cleanup)

    def test_the_tree_has_the_planned_entries_depth_and_a_big_folder(self):
        wf.build_one(self.root, "small-test")
        manifest = json.loads((self.root / "small-test" / wf.MANIFEST).read_text())
        self.assertEqual(manifest["entries"], 4000)
        self.assertEqual(manifest["max_folder_depth"], wf.MAX_DEPTH)
        self.assertGreaterEqual(manifest["largest_folder_entries"], 300)
        self.assertGreater(manifest["extra_hard_link_names"], 0)
        self.assertEqual(wf.verify(self.root / "small-test"), [])

    def test_a_second_build_changes_nothing(self):
        wf.build_one(self.root, "small-test")
        before = (self.root / "small-test" / wf.MANIFEST).read_text()
        self.assertIn("nothing built", wf.build_one(self.root, "small-test"))
        self.assertEqual((self.root / "small-test" / wf.MANIFEST).read_text(), before)


if __name__ == "__main__":
    unittest.main()
