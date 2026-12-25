"""A real run of the Workbench's hover: the hover looks that follow the pointer, the column that a rest on a row
reveals, and the pin that keeps it. The dwell-reveal and pin checks depend on the update-only frame (a frame that asks
for no layout, which no test without a window reaches): the dwell timer ends with no input event, so only that path
repaints it. The hover-look checks are repainted by the input frames themselves and guard the hover look."""

import shutil
import subprocess
import unittest

from e2e_support import command, make_work_folder, private_mounts, private_processes, real_run, result_of
from images import png_region

# A 2400x1000 output in the Workbench view; the places below are in logical pixels.
SIZE = "2400x1000"
SETTINGS = 'schema_version = 1\n\n[browser]\nview_mode = "workbench"\ntabs_per_pane = false\n'
IDLE = "move:1500,900"  # over the empty part of the list: no row, no hover
# The first Jump ahead row, the "wide" row of the first column ahead, and the first column's "deep" row with its pin.
JUMP_ROW, COLUMN_ROW, DEEP_ROW, DEEP_PIN = "move:244,696", "move:2120,420", "move:1856,398", "move:1991,398"
# Their rectangles, and the second and third columns ahead.
JUMP_RECT, COLUMN_ROW_RECT = (226, 684, 440, 56), (2090, 408, 200, 26)
SECOND_RECT, THIRD_RECT = (2070, 340, 200, 160), (2280, 340, 120, 160)


@real_run
class WorkbenchHoverEndToEnd(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.work, cls.binary, _ = make_work_folder()
        cls.settings = cls.work / "workbench.toml"
        cls.settings.write_text(SETTINGS)
        # big holds deep (q.txt) and wide (w1.txt and wsub with x.txt): the columns ahead follow wide at rest, and
        # a rest on deep swaps the second column for deep's and drops the third.
        cls.folder = cls.work / "fixture-hover"
        for path in ("big/deep", "big/wide/wsub", "other", "sub/deep"):
            (cls.folder / path).mkdir(parents=True)
        for path in ("big/deep/q.txt", "big/wide/w1.txt", "big/wide/wsub/x.txt", "other/o.txt", "sub/deep/z.txt",
                     "a.txt", "b.txt", "c.txt"):
            (cls.folder / path).write_text("x\n")
        cls.name = "hover"
        steps = ["settle", IDLE, "wait:600", "settle", "shot:rest",
                 JUMP_ROW, "wait:600", "settle", "shot:jump", IDLE, "wait:600", "settle", "shot:jumpoff",
                 # Taken after the rest time: matches the rest shot apart from hover, as this row is the resting target.
                 COLUMN_ROW, "wait:600", "settle", "shot:column", IDLE, "wait:600", "settle", "shot:columnoff",
                 DEEP_ROW, "wait:800", "settle", "shot:dwell", IDLE, "wait:800", "settle", "shot:dwelloff",
                 DEEP_ROW, "wait:800", "settle", DEEP_PIN, "wait:300", "click:left", "wait:600", "settle", IDLE,
                 "wait:800", "settle", "shot:pinned"]
        output = cls.work / cls.name
        words = command(cls.binary, cls.folder, output, "--settings", str(cls.settings), "--size", SIZE, *steps,
                        time_limit=120)
        cls.ran = subprocess.run(words, capture_output=True, text=True, timeout=180)
        cls.result = result_of(output)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.work)

    def region(self, shot: str, rectangle) -> bytes:
        return png_region(self.work / self.name / f"{shot}.png", *rectangle)

    def assertSame(self, shot: str, other: str, rectangle, message: str) -> None:
        """Compares the pixels without printing them."""
        self.assertTrue(self.region(shot, rectangle) == self.region(other, rectangle), message)

    def assertDiffers(self, shot: str, other: str, rectangle, message: str) -> None:
        self.assertTrue(self.region(shot, rectangle) != self.region(other, rectangle), message)

    def test_the_run_completed_and_left_nothing_behind(self):
        self.assertEqual(self.ran.returncode, 0, f"{self.result.get('error')}\n{self.ran.stderr}")
        self.assertTrue(self.result["leftover_check"]["ok"], self.result["leftover_check"])
        self.assertEqual(private_processes(), [])
        self.assertEqual(private_mounts(), [])

    def test_the_hover_look_of_a_jump_row_follows_the_pointer(self):
        self.assertDiffers("jump", "rest", JUMP_RECT, "the row did not light up")
        self.assertSame("jumpoff", "rest", JUMP_RECT, "the row stayed lit")

    def test_the_hover_look_of_a_column_row_follows_the_pointer(self):
        self.assertDiffers("column", "rest", COLUMN_ROW_RECT, "the row did not light up")
        self.assertSame("columnoff", "rest", COLUMN_ROW_RECT, "the row stayed lit")

    def test_resting_on_a_column_row_reveals_its_column_and_leaving_restores_the_columns(self):
        self.assertDiffers("dwell", "rest", SECOND_RECT, "the rest did not swap the second column")
        self.assertDiffers("dwell", "rest", THIRD_RECT, "the rest left the third column that deep does not have")
        self.assertSame("dwelloff", "rest", SECOND_RECT, "leaving did not restore the second column")
        self.assertSame("dwelloff", "rest", THIRD_RECT, "leaving did not restore the third column")

    def test_the_pin_keeps_the_revealed_column_after_the_pointer_leaves(self):
        # The pinned shot shows what the rest on deep showed, with the pointer gone.
        self.assertSame("pinned", "dwell", SECOND_RECT, "the pin did not keep the second column")
        self.assertSame("pinned", "dwell", THIRD_RECT, "the pin did not keep the third column away")
        self.assertDiffers("pinned", "rest", SECOND_RECT, "the pinned columns are the resting ones")


if __name__ == "__main__":
    unittest.main()
