"""Real runs of the unsaved-edit questions: Ctrl+Q, and Leave Split in shared tabs with the edit on the page that is
not focused. They guard the application's own wiring, which no test without a window can reach."""

import shutil
import subprocess
import unittest

from e2e_support import command, make_work_folder, private_mounts, private_processes, real_run, result_of
from images import png_pixel, png_region

# A 2400x1000 output, the Workbench view and shared tabs.
SIZE = "2400x1000"
SETTINGS = 'schema_version = 1\n\n[browser]\nview_mode = "workbench"\ntabs_per_pane = false\n'
# The "Save Changes to edit.txt?" question at that size: its Save and No buttons and their fills.
SAVE_BUTTON, NO_BUTTON = (1380, 523), (1323, 523)
SAVE_FILL, NO_FILL = (190, 194, 255), (86, 86, 93)
# Unsplit: the edit.txt row, the Enable Editing button and a spot in the text, then the strip of the editor's header
# that holds the Save button and "Unsaved changes", which only an unsaved edit lights.
ROW, ENABLE, TEXT = "move:1000,497", "move:1861,461", "move:2000,600"
EDITOR = (1810, 420, 270, 26)
# Split, with the focus in the right pane: the same three spots there, then that pane's strip.
SPLIT_BUTTON, SPLIT_ROW, SPLIT_ENABLE, SPLIT_TEXT = "move:2376,24", "move:1883,535", "move:2192,499", "move:2263,650"
SPLIT_EDITOR = (2140, 458, 250, 56)


@real_run
class LeavingEndToEnd(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.work, cls.binary, _ = make_work_folder()
        cls.settings = cls.work / "workbench.toml"
        cls.settings.write_text(SETTINGS)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.work)

    def fixture(self, name: str):
        """A fresh folder with edit.txt, which the steps edit and never save, and a copy of its bytes."""
        folder = self.work / f"fixture-{name}"
        (folder / "sub").mkdir(parents=True)
        (folder / "other").mkdir()
        for file in ("edit.txt", "notes.txt"):
            (folder / file).write_text("".join(f"line {line} of {file} the quick brown fox\n" for line in range(1, 13)))
        (folder / "sub" / "a.txt").write_text("hello\n")
        (folder / "other" / "o.txt").write_text("o\n")
        (folder / "sized.txt").write_text("size test\n")
        return folder, (folder / "edit.txt").read_bytes()

    def run_steps(self, name: str, folder, *steps: str) -> tuple[subprocess.CompletedProcess, dict]:
        output = self.work / name
        words = command(self.binary, folder, output, "--settings", str(self.settings), "--size", SIZE, *steps)
        run = subprocess.run(words, capture_output=True, text=True, timeout=180)
        return run, result_of(output)

    def asks(self, name: str, shot: str) -> bool:
        """Whether the screenshot shows the question; a run that ended before the shot did not show it."""
        screenshot = self.work / name / f"{shot}.png"
        if not screenshot.is_file():
            return False
        return png_pixel(screenshot, *SAVE_BUTTON) == SAVE_FILL and png_pixel(screenshot, *NO_BUTTON) == NO_FILL

    def region(self, name: str, shot: str, rectangle) -> bytes:
        return png_region(self.work / name / f"{shot}.png", *rectangle)

    def assert_clean(self, result: dict) -> None:
        self.assertTrue(result["leftover_check"]["ok"], result["leftover_check"])
        self.assertEqual(private_processes(), [])
        self.assertEqual(private_mounts(), [])

    def edit_steps(self, row: str, enable: str, text: str) -> list[str]:
        """Select edit.txt, turn editing on, click into the text and type one character."""
        return ["settle", row, "click:left", "wait:800", "settle", enable, "click:left", "wait:600", "settle",
                text, "click:left", "type:T", "wait:300", "settle"]

    def test_escape_on_the_quit_question_keeps_the_app_and_the_edit(self):
        name = "quit-escape"
        folder, original = self.fixture(name)
        run, result = self.run_steps(name, folder, *self.edit_steps(ROW, ENABLE, TEXT), "shot:edited", "key:ctrl+q",
                                     "wait:1500", "settle", "shot:question", "key:Escape", "wait:800", "settle",
                                     "shot:kept", "wait:2000", "shot:later")
        self.assertEqual(run.returncode, 0, f"{result.get('error')}\n{run.stderr}")
        self.assertFalse(self.asks(name, "edited"), "the question was open before Ctrl+Q")
        self.assertTrue(self.asks(name, "question"), "Ctrl+Q did not ask about the unsaved edit")
        self.assertFalse(self.asks(name, "kept"), "Escape left the question open")
        self.assertEqual(result["app_exit"], {"close_requested": False, "exited": False, "code": None})
        self.assertEqual(self.region(name, "kept", EDITOR), self.region(name, "edited", EDITOR),
                         "the edit in the editor changed")
        self.assertEqual(self.region(name, "later", EDITOR), self.region(name, "kept", EDITOR))
        self.assertFalse(self.asks(name, "later"), "the question came back")
        self.assertEqual((folder / "edit.txt").read_bytes(), original)
        self.assert_clean(result)

    def test_no_on_the_quit_question_quits_and_the_file_stays_as_it_was(self):
        name = "quit-no"
        folder, original = self.fixture(name)
        run, result = self.run_steps(name, folder, *self.edit_steps(ROW, ENABLE, TEXT), "key:ctrl+q", "wait:1500",
                                     "settle", "shot:question", f"move:{NO_BUTTON[0]},{NO_BUTTON[1]}", "click:left",
                                     "wait:2500")
        self.assertTrue(self.asks(name, "question"), f"Ctrl+Q did not ask about the unsaved edit: {result.get('error')}")
        # The tool fails a run in which the app exits without a close request from it; the exit is the point here.
        self.assertEqual(run.returncode, 1)
        self.assertEqual(result["app_exit"], {"close_requested": False, "exited": True, "code": 0})
        self.assertEqual((folder / "edit.txt").read_bytes(), original)
        self.assert_clean(result)

    def test_escape_on_leave_split_keeps_the_split_and_the_edit_of_the_page_that_is_not_focused(self):
        name = "leave-split"
        folder, original = self.fixture(name)
        run, result = self.run_steps(
            name, folder, "settle", SPLIT_BUTTON, "click:left", "wait:800",
            *self.edit_steps(SPLIT_ROW, SPLIT_ENABLE, SPLIT_TEXT), "key:F6", "wait:800", "settle", "shot:split",
            "key:F3", "wait:1500", "settle", "shot:question", "key:Escape", "wait:800", "settle", "shot:kept",
            "wait:3000", "shot:later")
        self.assertEqual(run.returncode, 0, f"{result.get('error')}\n{run.stderr}")
        self.assertFalse(self.asks(name, "split"), "the question was open before Leave Split")
        self.assertTrue(self.asks(name, "question"), "Leave Split did not ask about the unsaved edit")
        self.assertFalse(self.asks(name, "kept"), "Escape left the question open")
        self.assertEqual(result["app_exit"], {"close_requested": False, "exited": False, "code": None})
        # Unsplit, the page would fill the window and its editor header would sit elsewhere.
        self.assertEqual(self.region(name, "kept", SPLIT_EDITOR), self.region(name, "split", SPLIT_EDITOR),
                         "the split or the edit changed")
        self.assertEqual(self.region(name, "later", SPLIT_EDITOR), self.region(name, "kept", SPLIT_EDITOR))
        self.assertFalse(self.asks(name, "later"), "the question came back")
        self.assertEqual((folder / "edit.txt").read_bytes(), original)
        self.assert_clean(result)


if __name__ == "__main__":
    unittest.main()
