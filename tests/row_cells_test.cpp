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
    const RowCells far("\ta\tb", 8);
    TEST_CHECK(far.columns() == 17 && far.columnAt(1) == 8 && far.columnAt(3) == 16);
    TEST_CHECK(RowCells("a\tb", 1).columns() == 3);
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

  // Marks of other scripts stand on their letter, so the caret has no place between the two.
  void marksOfEveryScript() {
    const std::string thai = "\xE0\xB8\x97\xE0\xB8\xB5\xE0\xB9\x88"; // a letter, a vowel over it and a tone mark
    const RowCells cells(thai + "x");
    TEST_CHECK(cells.columns() == 2 && cells.between(0, 1).front().end == 9 && cells.byteNear(0.9) == 9);
    // A letter of Hebrew with a point, one of Hindi with a virama, and a syllable of Hangul in three parts.
    TEST_CHECK(RowCells("\xD7\xA0\xD6\xB4").columns() == 1 && RowCells("\xE0\xA4\x95\xE0\xA5\x8D").columns() == 1);
    TEST_CHECK(RowCells("\xE1\x84\x92\xE1\x85\xA1\xE1\x86\xAB").between(0, 9).size() == 1);
    // A vowel sign beside its letter has a cell, as has a mark without a letter; one that is unseen joins nothing.
    TEST_CHECK(RowCells("\xE0\xA4\x95\xE0\xA4\xBE").columns() == 2 && RowCells("\xE0\xB8\xB5").columns() == 1);
    TEST_CHECK(RowCells("a\xE2\x80\x8B").between(0, 9).size() == 2);
    TEST_CHECK(RowCells("a\xE2\x80\x8C").between(0, 9).size() == 1);
    // Two letters with a joiner between them have a cell each, and so has a blank after one, or a tab.
    TEST_CHECK(RowCells("a\xE2\x80\x8D\x62").columns() == 2 && RowCells("a\xE2\x80\x8D ").columns() == 2);
    TEST_CHECK((RowCells("a\xE2\x80\x8D b").between(1, 2) == std::vector<RowCell>{{.byte = 4, .end = 5, .column = 1}}));
    TEST_CHECK(RowCells("a\xE2\x80\x8D\tb").columns() == 5 && RowCells(" \xE2\x80\x8D b").columns() == 3);
  }

  // The engine takes a blank after a joiner for a part of the letter before it.
  void blanksGivenWithALetter() {
    const std::string text = "a\xE2\x80\x8D b\xE2\x80\x8D c";
    const std::string characters = "\x05\x01\x05\x01\x01\x01";
    const RowCells roomy(text, characters, 2, 7);
    TEST_CHECK(roomy.columns() == 7 && roomy.columnAt(4) == 3 && roomy.columnAt(5) == 4 && roomy.columnAt(10) == 6);
    // Each has a cell as long as there is room for one more.
    const RowCells tight(text, characters, 2, 6);
    TEST_CHECK(tight.columns() == 6 && tight.columnAt(4) == 3 && tight.columnAt(9) == 4 && tight.columnAt(10) == 5);
    TEST_CHECK(RowCells(text, characters, 2, 5).columns() == 5 && RowCells(text, characters, 2).columns() == 5);
  }

  void cellsGivenByTheEngine() {
    const RowCells plain("let x", {}, 4);
    TEST_CHECK(plain.plain() && plain.columns() == 9 && plain.columnAt(0) == 4 && plain.columnAt(9) == 9);
    TEST_CHECK(
        plain.byteNear(1) == 0 && plain.byteNear(4.6) == 1 && plain.byteNear(20) == 5 && plain.byteNear(-1) == 0
    );
    TEST_CHECK(plain.byteUnder(0) == 0 && plain.byteUnder(5.9) == 1 && plain.byteUnder(9) == 5);
    TEST_CHECK((plain.between(0, 5) == std::vector<RowCell>{{.byte = 0, .end = 1, .column = 4}}));
    TEST_CHECK(plain.between(8, 20).size() == 1 && plain.between(9, 20).empty());
    TEST_CHECK(RowCells("", {}, 4).columns() == 4 && RowCells("", {}, 4).byteNear(9) == 0);

    // A tab, a letter with an accent, a wide character of three cells for once, one without a cell and a letter.
    const std::string_view text = "\te\xCC\x81\xE4\xB8\xAD\xE2\x80\x8Bz";
    const std::string_view characters("\1\2\3\1\3\3\3\0\1\1", 10);
    const RowCells cells(text, characters, 2);
    TEST_CHECK(!cells.plain() && cells.columns() == 9);
    TEST_CHECK(cells.columnAt(0) == 2 && cells.columnAt(1) == 4 && cells.columnAt(4) == 5 && cells.columnAt(7) == 8);
    TEST_CHECK(cells.columnAt(10) == 8 && cells.columnAt(11) == 9);
    // Behind the wide one is also behind the one without a cell.
    TEST_CHECK(cells.byteNear(6.4) == 4 && cells.byteNear(6.6) == 10 && cells.byteNear(8.4) == 10);
    TEST_CHECK(cells.byteNear(0) == 0 && cells.byteNear(9) == 11 && cells.byteUnder(7.9) == 4);
    const auto last = cells.between(8, 9);
    TEST_CHECK(last.size() == 2 && last[0].cells == 0 && last[0].column == 8 && last[1].byte == 10);
    // One at the end or the start of a row is drawn as well.
    const RowCells ends("a\xCC\x81", std::string_view("\1\1\2\0", 4), 0);
    TEST_CHECK(ends.columns() == 1 && ends.between(0, 1).size() == 2 && ends.byteNear(0.9) == 3);
    const RowCells starts(
        "\xCC\x81"
        "a",
        std::string_view("\2\0\1\1", 4), 0
    );
    TEST_CHECK(starts.between(0, 1).size() == 2 && starts.columnAt(2) == 0 && starts.byteUnder(0.5) == 2);
  }

  void textPutIn() {
    const auto plain = RowCells("abc", {}, 2).with(1, "xy");
    TEST_CHECK(plain.plain() && plain.columns() == 7 && plain.columnAt(3) == 5);
    const auto wide = RowCells("abc", {}, 2).with(1, "\xE4\xB8\xAD");
    TEST_CHECK(!wide.plain() && wide.columns() == 7 && wide.columnAt(1) == 3 && wide.columnAt(4) == 5);
    const auto given = RowCells("\tb", std::string_view("\1\2\1\1", 4), 1);
    TEST_CHECK(given.with(0, "z").columnAt(1) == 2 && given.with(0, "z").columnAt(2) == 4);
    TEST_CHECK(given.with(2, "z").columnAt(2) == 4 && given.with(2, "z").columns() == 5);
    TEST_CHECK(RowCells("", {}, 3).with(0, "z").columns() == 4);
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
  marksOfEveryScript();
  cellsGivenByTheEngine();
  blanksGivenWithALetter();
  textPutIn();
  runs();
  return 0;
}
