#include "formats/styled_text.h"
#include "test_check.h"
#include "ui/controls/text_tile_selection.h"

#include <print>
#include <string>
#include <string_view>

// The selection of a text document: positions, keys and the text a copy gives.
namespace {
  using namespace luciole;
  using Move = TextTileSelection::Move;

  formats::StyledDocument styled(std::string_view text, std::string_view name) {
    return formats::styledText(text, formats::fileKind(name));
  }

  std::string repeat(std::string_view piece, int count) {
    std::string out;
    for (int i = 0; i < count; ++i) {
      out += piece;
    }
    return out;
  }

  void allTextIsTheDocumentsText() {
    const auto code = styled("alpha\nbeta\n\ngamma\n", "a.c");
    TextTileSelection selection;
    selection.selectAll(code);
    TEST_CHECK(!selection.empty());
    TEST_CHECK(selection.text(code) == "alpha\nbeta\n\ngamma");
    TEST_CHECK(documentText(code) == "alpha\nbeta\n\ngamma");
    // Rendered Markdown: what is shown, not the markup.
    const auto markdown = styled("# Head\n\nsome *words* here\n", "a.md");
    selection.selectAll(markdown);
    TEST_CHECK(selection.text(markdown) == "Head\nsome words here");
    // A table copies as rows of cells split by tabs.
    const auto table = styled("| a | b |\n|---|---|\n| c | d |\n", "a.md");
    selection.selectAll(table);
    TEST_CHECK(selection.text(table) == "a\tb\nc\td");
    // The segments of one long line join with nothing between them.
    const auto prose = styled(repeat("word ", 600), "a.txt");
    TEST_CHECK(prose.blocks[0].lines.size() > 1);
    selection.selectAll(prose);
    TEST_CHECK(selection.text(prose) == repeat("word ", 600));
    const auto empty = styled("", "a.txt");
    selection.selectAll(empty);
    TEST_CHECK(selection.empty() && selection.text(empty).empty() && !selection.range());
  }

  void aRangeTakesCharactersNotBytes() {
    const auto doc = styled("héllo wörld\nsecond\nthird line\n", "a.c");
    TextTileSelection selection;
    selection.press({.block = 0, .line = 0, .column = 1});
    TEST_CHECK(selection.empty());
    selection.drag({.block = 0, .line = 0, .column = 4});
    TEST_CHECK(selection.text(doc) == "éll");
    selection.drag({.block = 0, .line = 2, .column = 5});
    TEST_CHECK(selection.text(doc) == "éllo wörld\nsecond\nthird");
    // Dragging back past the anchor gives the same range, in order.
    selection.press({.block = 0, .line = 2, .column = 5});
    selection.drag({.block = 0, .line = 0, .column = 1});
    TEST_CHECK(selection.text(doc) == "éllo wörld\nsecond\nthird");
    const auto range = selection.range();
    TEST_CHECK(range && range->first == (TextPosition{.block = 0, .line = 0, .column = 1}));
    TEST_CHECK(range && range->second == (TextPosition{.block = 0, .line = 2, .column = 5}));
  }

  void aTableIsTakenWholeCellByCell() {
    const auto table = styled("| left | b |\n|---|---|\n| c | dd |\n", "a.md");
    TextTileSelection selection;
    selection.press({.block = 0, .line = 0, .column = 2});
    selection.drag({.block = 0, .line = 3, .column = 1});
    TEST_CHECK(selection.text(table) == "left\tb\nc\tdd");
  }

  void keysMoveTheCaretAndStopAtTheEnds() {
    const auto doc = styled("ab\ncde\n\nf\n", "a.c");
    TextTileSelection selection;
    selection.extend(Move::Left, doc); // nothing before the top
    TEST_CHECK(selection.empty());
    selection.extend(Move::Right, doc);
    TEST_CHECK(selection.text(doc) == "a");
    selection.extend(Move::Right, doc);
    selection.extend(Move::Right, doc); // over the line break
    TEST_CHECK(selection.text(doc) == "ab\n");
    selection.extend(Move::Right, doc);
    TEST_CHECK(selection.text(doc) == "ab\nc");
    selection.extend(Move::Left, doc);
    selection.extend(Move::Left, doc);
    selection.extend(Move::Left, doc);
    selection.extend(Move::Left, doc);
    TEST_CHECK(selection.empty()); // back at the anchor
    selection.extend(Move::LineEnd, doc);
    TEST_CHECK(selection.text(doc) == "ab");
    selection.extend(Move::Down, doc);
    TEST_CHECK(selection.text(doc) == "ab\ncd");
    selection.extend(Move::Down, doc);
    selection.extend(Move::Down, doc);
    selection.extend(Move::Down, doc); // past the last line: stays on it
    TEST_CHECK(selection.text(doc) == "ab\ncde\n\nf");
    selection.extend(Move::Up, doc);
    selection.extend(Move::Up, doc);
    selection.extend(Move::Up, doc);
    selection.extend(Move::Up, doc);
    selection.extend(Move::Up, doc); // the first line: to its start
    TEST_CHECK(selection.empty());
    selection.extend(Move::LineStart, doc);
    TEST_CHECK(selection.empty());
    selection.selectAll(doc);
    selection.clear();
    TEST_CHECK(selection.empty() && selection.text(doc).empty());
  }

  void upAndDownKeepTheirColumn() {
    const auto doc = styled("abcdef\nab\nabcdef\n", "a.c");
    TextTileSelection selection;
    selection.press({.block = 0, .line = 0, .column = 5});
    selection.extend(Move::Down, doc);
    TEST_CHECK(selection.range()->second == (TextPosition{.block = 0, .line = 1, .column = 2}));
    selection.extend(Move::Down, doc);
    TEST_CHECK(selection.range()->second == (TextPosition{.block = 0, .line = 2, .column = 5}));
  }
} // namespace

int main() {
  allTextIsTheDocumentsText();
  aRangeTakesCharactersNotBytes();
  aTableIsTakenWholeCellByCell();
  keysMoveTheCaretAndStopAtTheEnds();
  upAndDownKeepTheirColumn();
  std::println("text-tile-selection: all checks passed");
  return 0;
}
