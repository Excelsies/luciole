#include "editing/row_cells.h"
#include "test_check.h"

#include <string>
#include <utility>
#include <vector>

using namespace luciole::editing;

namespace {
  void plainText() {
    const RowCells cells("let x");
    TEST_CHECK(cells.plain() && cells.columns() == 5);
    TEST_CHECK(cells.columnAt(3) == 3 && cells.columnAt(5) == 5 && cells.columnAt(99) == 5);
    TEST_CHECK(
        cells.byteNear(1.4) == 1 && cells.byteNear(1.6) == 2 && cells.byteNear(-3) == 0 && cells.byteNear(80) == 5
    );
    TEST_CHECK(cells.byteUnder(1.6) == 1 && cells.byteUnder(5) == 5);
    TEST_CHECK(
        (cells.between(1, 3)
         == std::vector<RowCell>{{.byte = 1, .end = 2, .column = 1}, {.byte = 2, .end = 3, .column = 2}})
    );
    TEST_CHECK(RowCells("").columns() == 0 && RowCells("").byteNear(2) == 0 && RowCells("").between(0, 9).empty());
  }

  void tabsGoToTheNextStop() {
    const RowCells cells("\ta\tb");
    TEST_CHECK(!cells.plain() && cells.columns() == 9);
    TEST_CHECK(cells.columnAt(1) == 4 && cells.columnAt(2) == 5 && cells.columnAt(3) == 8);
    TEST_CHECK(cells.byteNear(1.9) == 0 && cells.byteNear(2.1) == 1 && cells.byteUnder(3.9) == 0);
  }

  void wideAndJoinedCharacters() {
    // One letter with an accent in two code points, a Chinese character, a flag, a picture made with a selector, and a
    // family joined from three pictures.
    const std::string accent = "e\xCC\x81";
    const std::string wide = "\xE4\xB8\xAD";
    const std::string flag = "\xF0\x9F\x87\xB3\xF0\x9F\x87\xB1";
    const std::string heart = "\xE2\x9D\xA4\xEF\xB8\x8F";
    const std::string family = "\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7";
    const RowCells cells(accent + wide + flag + heart + family + "z");
    const auto all = cells.between(0, 100);
    TEST_CHECK(all.size() == 6 && cells.columns() == 1 + 2 + 2 + 2 + 2 + 1);
    TEST_CHECK(all[0].cells == 1 && all[0].end == 3);
    TEST_CHECK(all[1].column == 1 && all[1].cells == 2 && all[2].column == 3 && all[3].cells == 2 && all[4].cells == 2);
    // A byte inside a character stands at its start.
    TEST_CHECK(
        cells.columnAt(all[2].byte + 4) == 3 && cells.byteNear(1.9) == all[1].byte && cells.byteNear(2.1) == all[1].end
    );
    TEST_CHECK(cells.between(2, 3).size() == 1); // half of a wide character counts
  }

  void nothingIsInvisible() {
    TEST_CHECK(standInFor("a").empty() && standInFor("\xE4\xB8\xAD").empty() && standInFor(" ").empty());
    TEST_CHECK(standInFor("\x1B") == "\xE2\x90\x9B" && standInFor("\x7F") == "\xE2\x90\xA1");
    TEST_CHECK(standInFor("\xE2\x80\xAE") == "\xEF\xBF\xBD"); // the mark that turns the text after it around
  }

  void runs() {
    TEST_CHECK((runAround("let some_name = 1;", 6) == std::pair<std::size_t, std::size_t>{4, 13}));
    TEST_CHECK((runAround("a  b", 1) == std::pair<std::size_t, std::size_t>{1, 3}));
    TEST_CHECK((runAround("a();", 4) == std::pair<std::size_t, std::size_t>{1, 4}));
    TEST_CHECK((runAround("", 0) == std::pair<std::size_t, std::size_t>{0, 0}));
  }
} // namespace

int main() {
  plainText();
  tabsGoToTheNextStop();
  wideAndJoinedCharacters();
  nothingIsInvisible();
  runs();
  return 0;
}
