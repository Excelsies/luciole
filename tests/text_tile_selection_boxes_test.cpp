#include "formats/styled_text.h"
#include "imaging/text_tile_renderer.h"
#include "test_check.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <print>
#include <string>
#include <string_view>
#include <vector>

// The boxes of a selected range of a text layout, in device pixels: where the selection's bands go.
namespace {
  using namespace luciole;

  std::shared_ptr<const formats::StyledDocument> document(std::string_view text, std::string_view name) {
    return std::make_shared<const formats::StyledDocument>(formats::styledText(text, formats::fileKind(name)));
  }

  TextTileOptions options(double width = 400.0) {
    TextTileOptions out{.width = width, .scale = 1.0, .theme = {}, .fonts = {}};
    out.theme.roles.fill(rgbHex(0xFFFFFF));
    return out;
  }

  TextBox box(TextTileLayout& layout, const TextPosition& position) {
    const auto found = layout.characterBox(position);
    TEST_CHECK(found.has_value());
    return *found;
  }

  void aRangeOfOneCodeLine() {
    TextTileLayout layout(document("int value = 42;\n", "a.c"), options());
    const auto boxes =
        layout.selectionBoxes({.block = 0, .line = 0, .column = 4}, {.block = 0, .line = 0, .column = 9}, 0, 1000);
    TEST_CHECK(boxes.size() == 1);
    const auto first = box(layout, {.block = 0, .line = 0, .column = 4});
    const auto last = box(layout, {.block = 0, .line = 0, .column = 8});
    TEST_NEAR(boxes[0].x, first.x, 1.0);
    TEST_NEAR(boxes[0].x + boxes[0].width, last.x + last.width, 1.0);
    TEST_NEAR(boxes[0].y, first.y, 1.0);
    TEST_NEAR(boxes[0].height, first.height, 1.0);
  }

  void aRangeOverTwoLinesHasOneBoxEach() {
    TextTileLayout layout(document("first line\nsecond line\nthird\n", "a.c"), options());
    const auto boxes =
        layout.selectionBoxes({.block = 0, .line = 0, .column = 6}, {.block = 0, .line = 2, .column = 2}, 0, 1000);
    TEST_CHECK(boxes.size() == 3);
    const auto tail = box(layout, {.block = 0, .line = 0, .column = 6});
    const auto end = box(layout, {.block = 0, .line = 0, .column = 10}); // the line's end
    TEST_NEAR(boxes[0].x, tail.x, 1.0);
    TEST_NEAR(boxes[0].x + boxes[0].width, end.x, 1.0);
    const auto second = box(layout, {.block = 0, .line = 1, .column = 0});
    TEST_NEAR(boxes[1].x, second.x, 1.0);
    TEST_CHECK(boxes[1].width > boxes[0].width);
    const auto third = box(layout, {.block = 0, .line = 2, .column = 1});
    TEST_NEAR(boxes[2].x + boxes[2].width, third.x + third.width, 1.0);
    TEST_CHECK(boxes[0].y < boxes[1].y && boxes[1].y < boxes[2].y);
  }

  void wrappedProseHasOneBoxPerRow() {
    std::string paragraph;
    for (int i = 0; i < 30; ++i) {
      paragraph += "wrapping words ";
    }
    TextTileLayout layout(document(paragraph + "\n", "a.md"), options(180.0));
    const auto boxes =
        layout.selectionBoxes({.block = 0, .line = 0, .column = 0}, {.block = 0, .line = 0, .column = 400}, 0, 5000);
    TEST_CHECK(boxes.size() >= 3);
    for (std::size_t i = 1; i < boxes.size(); ++i) {
      TEST_CHECK(boxes[i].y > boxes[i - 1].y);
    }
    // The first row starts where the text does.
    const auto start = box(layout, {.block = 0, .line = 0, .column = 0});
    TEST_NEAR(boxes[0].x, start.x, 1.0);
  }

  void aTableCellIsSelectedWhole() {
    TextTileLayout layout(document("| left | b |\n|---|---|\n| 1 | 2 |\n", "a.md"), options());
    // An empty range selects nothing, in a table as in code.
    TEST_CHECK(layout
                   .selectionBoxes({.block = 0, .line = 1, .column = 0}, {.block = 0, .line = 1, .column = 0}, 0, 1000)
                   .empty());
    const auto boxes =
        layout.selectionBoxes({.block = 0, .line = 1, .column = 0}, {.block = 0, .line = 1, .column = 1}, 0, 1000);
    TEST_CHECK(boxes.size() == 1);
    const auto cell = box(layout, {.block = 0, .line = 1, .column = 0});
    TEST_NEAR(boxes[0].x, cell.x, 1.0);
    TEST_NEAR(boxes[0].width, cell.width, 1.0);
    // Two cells of the header row, a row apart from the body.
    const auto row =
        layout.selectionBoxes({.block = 0, .line = 0, .column = 3}, {.block = 0, .line = 1, .column = 0}, 0, 1000);
    TEST_CHECK(row.size() == 2);
    TEST_CHECK(row[0].width > row[1].width); // "left" is whole though the range began inside it
  }

  void onlyTheRowsAskedFor() {
    std::string lines;
    for (int i = 0; i < 100; ++i) {
      lines += "line " + std::to_string(i) + "\n";
    }
    TextTileLayout layout(document(lines, "a.c"), options());
    const auto all = layout.selectionBoxes(
        {.block = 0, .line = 0, .column = 0}, {.block = 0, .line = 99, .column = 4}, 0, layout.height()
    );
    TEST_CHECK(all.size() == 100);
    const auto top = static_cast<int>(all[40].y);
    const auto bottom = static_cast<int>(all[45].y);
    const auto some =
        layout.selectionBoxes({.block = 0, .line = 0, .column = 0}, {.block = 0, .line = 99, .column = 4}, top, bottom);
    TEST_CHECK(some.size() == 5);
    TEST_NEAR(some.front().y, all[40].y, 0.5);
  }

  void nothingToSelect() {
    TextTileLayout layout(document("one\ntwo\n", "a.c"), options());
    TEST_CHECK(layout
                   .selectionBoxes({.block = 0, .line = 0, .column = 2}, {.block = 0, .line = 0, .column = 2}, 0, 1000)
                   .empty());
    TEST_CHECK(layout
                   .selectionBoxes({.block = 7, .line = 0, .column = 0}, {.block = 7, .line = 0, .column = 3}, 0, 1000)
                   .empty());
    // A range given backwards is the same range.
    const auto forward =
        layout.selectionBoxes({.block = 0, .line = 0, .column = 1}, {.block = 0, .line = 1, .column = 2}, 0, 1000);
    const auto backward =
        layout.selectionBoxes({.block = 0, .line = 1, .column = 2}, {.block = 0, .line = 0, .column = 1}, 0, 1000);
    TEST_CHECK(forward.size() == 2 && backward.size() == 2);
    TEST_NEAR(forward[0].x, backward[0].x, 0.01);
    TEST_NEAR(forward[1].width, backward[1].width, 0.01);
    TextTileLayout empty(std::make_shared<const formats::StyledDocument>(), options());
    TEST_CHECK(empty.selectionBoxes({}, {.block = 0, .line = 0, .column = 1}, 0, 100).empty());
  }
} // namespace

int main() {
  aRangeOfOneCodeLine();
  aRangeOverTwoLinesHasOneBoxEach();
  wrappedProseHasOneBoxPerRow();
  aTableCellIsSelectedWhole();
  onlyTheRowsAskedFor();
  nothingToSelect();
  std::println("text-tile-selection-boxes: all checks passed");
  return 0;
}
