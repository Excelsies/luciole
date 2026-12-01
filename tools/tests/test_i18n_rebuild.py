"""The catalog rebuild: upstream's file read from a git ref, the fork's keys added, canonical output."""

import importlib.util
import json
import os
import subprocess
import tempfile
import unittest
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[1] / "i18n-rebuild.py"
spec = importlib.util.spec_from_file_location("i18n_rebuild", SCRIPT)
rebuild = importlib.util.module_from_spec(spec)
spec.loader.exec_module(rebuild)

UPSTREAM = {"app": {"about": {"title": "About", "close": "Close"}}, "common": {"name": "Name"}}
FORK = {"app": {"view": {"workbench": "Wörkbench"}}, "workbench": {"view": {"title": "Workbench"}}}
GIT_ENV = {
    **os.environ,
    "GIT_CONFIG_GLOBAL": "/dev/null",
    "GIT_CONFIG_NOSYSTEM": "1",
    "GIT_AUTHOR_NAME": "t",
    "GIT_AUTHOR_EMAIL": "t@example.invalid",
    "GIT_COMMITTER_NAME": "t",
    "GIT_COMMITTER_EMAIL": "t@example.invalid",
}


def git(root: Path, *args: str) -> None:
    subprocess.run(["git", "-C", str(root), *args], check=True, capture_output=True, env=GIT_ENV)


class Build(unittest.TestCase):
    def test_fork_objects_are_added_beside_upstream_and_the_text_is_canonical(self):
        text = rebuild.build(rebuild.canonical(UPSTREAM), rebuild.canonical(FORK))
        self.assertEqual(
            text,
            '{\n  "app": {\n    "about": {\n      "close": "Close",\n      "title": "About"\n    },\n'
            '    "view": {\n      "workbench": "Wörkbench"\n    }\n  },\n'
            '  "common": {\n    "name": "Name"\n  },\n'
            '  "workbench": {\n    "view": {\n      "title": "Workbench"\n    }\n  }\n}\n',
        )

    def test_an_object_upstream_has_is_refused(self):
        clash = {"app": {"about": {"extra": "More"}}}
        with self.assertRaisesRegex(rebuild.RebuildError, "app.about exists upstream"):
            rebuild.build(rebuild.canonical(UPSTREAM), rebuild.canonical(clash))

    def test_a_fork_entry_without_an_object_is_refused(self):
        with self.assertRaisesRegex(rebuild.RebuildError, "needs a group and an object"):
            rebuild.build(rebuild.canonical(UPSTREAM), rebuild.canonical({"loose": "text"}))

    def test_a_fork_group_that_is_an_entry_upstream_is_refused(self):
        with self.assertRaisesRegex(rebuild.RebuildError, "common is an entry upstream"):
            rebuild.build(rebuild.canonical({"common": "Name"}), rebuild.canonical({"common": {"view": {"a": "b"}}}))

    def test_a_fork_object_without_entries_is_refused(self):
        for empty in ({}, "text"):
            with self.assertRaisesRegex(rebuild.RebuildError, "must hold entries"):
                rebuild.build(rebuild.canonical(UPSTREAM), rebuild.canonical({"workbench": {"view": empty}}))

    def test_a_ref_that_looks_like_an_option_is_refused_before_git_runs(self):
        with self.assertRaisesRegex(rebuild.RebuildError, "not a git ref"):
            rebuild.upstream_catalog(Path("/nonexistent"), "--output=x")

    def test_an_upstream_file_that_is_not_canonical_is_refused(self):
        with self.assertRaisesRegex(rebuild.RebuildError, "not in canonical form"):
            rebuild.build(json.dumps(UPSTREAM), rebuild.canonical(FORK))

    def test_the_fork_file_must_be_canonical_too(self):
        with self.assertRaisesRegex(rebuild.RebuildError, "not in canonical form"):
            rebuild.build(rebuild.canonical(UPSTREAM), '{"workbench": {"view": {"title": "W"}}}')

    def test_the_catalog_cut_to_upstream_keys_is_upstreams_file_byte_for_byte(self):
        upstream_text = rebuild.canonical(UPSTREAM)
        merged = json.loads(rebuild.build(upstream_text, rebuild.canonical(FORK)))
        self.assertEqual(rebuild.canonical(rebuild.restrict(merged, UPSTREAM)), upstream_text)

    def test_the_cut_drops_every_fork_key_and_keeps_every_upstream_key(self):
        merged = rebuild.merge(UPSTREAM, FORK)
        self.assertEqual(rebuild.restrict(merged, UPSTREAM), UPSTREAM)


class Repository(unittest.TestCase):
    """A real git repository whose `upstream/main`-style ref holds the upstream catalog."""

    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.root = Path(self.folder.name)
        (self.root / "assets/translations").mkdir(parents=True)
        (self.root / "tools").mkdir()
        (self.root / rebuild.CATALOG).write_text(rebuild.canonical(UPSTREAM), encoding="utf-8")
        (self.root / rebuild.FORK_KEYS).write_text(rebuild.canonical(FORK), encoding="utf-8")
        git(self.root, "init", "-q", "-b", "main")
        git(self.root, "add", "-A")
        git(self.root, "commit", "-q", "-m", "upstream")
        git(self.root, "branch", "upstream-copy")

    def tearDown(self):
        self.folder.cleanup()

    def test_a_rebuild_writes_the_catalog_and_a_check_then_passes(self):
        self.assertEqual(rebuild.main(["--root", str(self.root), "--upstream", "upstream-copy"]), 0)
        written = (self.root / rebuild.CATALOG).read_text(encoding="utf-8")
        self.assertEqual(written, rebuild.canonical(rebuild.merge(UPSTREAM, FORK)))
        self.assertEqual(rebuild.main(["--root", str(self.root), "--upstream", "upstream-copy", "--check"]), 0)

    def test_a_check_fails_on_a_hand_edited_catalog_and_writes_nothing(self):
        self.assertEqual(rebuild.main(["--root", str(self.root), "--upstream", "upstream-copy"]), 0)
        path = self.root / rebuild.CATALOG
        edited = path.read_text(encoding="utf-8").replace("Close", "Shut")
        path.write_text(edited, encoding="utf-8")
        self.assertEqual(rebuild.main(["--root", str(self.root), "--upstream", "upstream-copy", "--check"]), 1)
        self.assertEqual(path.read_text(encoding="utf-8"), edited)

    def test_a_rebuild_restores_upstreams_text_after_a_hand_edit(self):
        path = self.root / rebuild.CATALOG
        path.write_text(rebuild.canonical({"app": {"about": {"title": "Edited"}}}), encoding="utf-8")
        self.assertEqual(rebuild.main(["--root", str(self.root), "--upstream", "upstream-copy"]), 0)
        merged = json.loads(path.read_text(encoding="utf-8"))
        self.assertEqual(merged["app"]["about"]["title"], "About")

    def test_an_unknown_ref_fails(self):
        self.assertEqual(rebuild.main(["--root", str(self.root), "--upstream", "no-such-ref"]), 1)

    def test_a_missing_catalog_file_makes_a_check_fail(self):
        (self.root / rebuild.CATALOG).unlink()
        self.assertEqual(rebuild.main(["--root", str(self.root), "--upstream", "upstream-copy", "--check"]), 1)


class Defaults(unittest.TestCase):
    """upstream/main moves on after a merge: a check follows the merged point, a rebuild the newest tip."""

    NEWER = {**UPSTREAM, "app": {"about": {"title": "About", "close": "Close", "more": "More"}}}

    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.root = Path(self.folder.name)
        (self.root / "assets/translations").mkdir(parents=True)
        (self.root / "tools").mkdir()
        (self.root / rebuild.CATALOG).write_text(rebuild.canonical(UPSTREAM), encoding="utf-8")
        git(self.root, "init", "-q", "-b", "main")
        git(self.root, "add", "-A")
        git(self.root, "commit", "-q", "-m", "merged upstream point")
        git(self.root, "branch", "upstream/main")
        # The fork's own commit, then upstream moves ahead.
        self.write(UPSTREAM)
        (self.root / "fork.txt").write_text("work", encoding="utf-8")
        git(self.root, "add", "-A")
        git(self.root, "commit", "-q", "-m", "fork")
        git(self.root, "checkout", "-q", "upstream/main")
        (self.root / rebuild.CATALOG).write_text(rebuild.canonical(self.NEWER), encoding="utf-8")
        git(self.root, "commit", "-q", "-am", "newer upstream")
        git(self.root, "checkout", "-q", "main")

    def write(self, upstream):
        merged = rebuild.merge(upstream, FORK)
        (self.root / rebuild.CATALOG).write_text(rebuild.canonical(merged), encoding="utf-8")
        (self.root / rebuild.FORK_KEYS).write_text(rebuild.canonical(FORK), encoding="utf-8")

    def tearDown(self):
        self.folder.cleanup()

    def test_a_check_without_a_ref_uses_the_merged_point_not_the_newest_tip(self):
        self.assertEqual(rebuild.main(["--root", str(self.root), "--check"]), 0)
        self.assertEqual(rebuild.main(["--root", str(self.root), "--upstream", "upstream/main", "--check"]), 1)

    def test_a_rebuild_without_a_ref_writes_against_the_newest_tip(self):
        self.assertEqual(rebuild.main(["--root", str(self.root)]), 0)
        written = json.loads((self.root / rebuild.CATALOG).read_text(encoding="utf-8"))
        self.assertEqual(written["app"]["about"]["more"], "More")

    def test_a_check_without_a_merge_base_fails(self):
        git(self.root, "checkout", "-q", "--orphan", "lonely")
        git(self.root, "commit", "-q", "--allow-empty", "-m", "unrelated")
        self.assertEqual(rebuild.main(["--root", str(self.root), "--check"]), 1)


if __name__ == "__main__":
    unittest.main()
