#include "editing/row_cells.h"
#include "editing/unseen.h"
#include "test_check.h"

#include <array>
#include <cstdint>
#include <glib.h>
#include <print>
#include <string>
#include <utility>
#include <vector>

using namespace luciole::editing;

namespace {
  // Unicode's Default_Ignorable_Code_Point, all of it.
  constexpr std::array<std::pair<std::uint32_t, std::uint32_t>, 17> kIgnorable{{
      {0x00AD, 0x00AD},
      {0x034F, 0x034F},
      {0x061C, 0x061C},
      {0x115F, 0x1160},
      {0x17B4, 0x17B5},
      {0x180B, 0x180F},
      {0x200B, 0x200F},
      {0x202A, 0x202E},
      {0x2060, 0x206F},
      {0x3164, 0x3164},
      {0xFE00, 0xFE0F},
      {0xFEFF, 0xFEFF},
      {0xFFA0, 0xFFA0},
      {0xFFF0, 0xFFF8},
      {0x1BCA0, 0x1BCA3},
      {0x1D173, 0x1D17A},
      {0xE0000, 0xE0FFF},
  }};

  std::string utf8(std::u32string_view text) {
    std::string out;
    for (const char32_t c : text) {
      std::array<char, 6> bytes{};
      out.append(bytes.data(), static_cast<std::size_t>(g_unichar_to_utf8(c, bytes.data())));
    }
    return out;
  }

  // The signs that the scripts of the Near East and India write around or over digits: of Unicode's category Format,
  // and seen.
  void signsAreSeen() {
    for (const char32_t c :
         {0x0600, 0x0601, 0x0602, 0x0603, 0x0604, 0x0605, 0x06DD, 0x070F, 0x0890, 0x0891, 0x08E2, 0x110BD, 0x110CD}) {
      const auto sign = utf8(std::u32string(1, c) + U"\u0661\u0662");
      const auto alone = utf8(std::u32string(1, c));
      TEST_CHECK(!drawnOtherwise(sign, 0, alone.size()) && !drawnOtherwise(alone, 0, alone.size()));
    }
  }

  // Whether something is told of in one of the characters that touch the bytes [begin, end).
  bool told(std::string_view text, std::size_t begin, std::size_t end) {
    bool found = false;
    const RowCells cells(text);
    for (const auto& cell : cells.between(0, cells.columns() + 1)) {
      if (cell.byte < end && cell.end > begin) {
        const auto other = drawnOtherwise(text, cell.byte, cell.end);
        found = found || (other && (other->hides || other->stands));
      }
    }
    return found;
  }

  void noneIsSilent() {
    std::size_t looked = 0;
    for (const auto& [first, last] : kIgnorable) {
      for (auto c = first; c <= last; ++c) {
        for (const std::u32string before : {U"a", U"n\u0303", U"1", U" ", U"\t", U"\U0001F44D", U"\u4E2D ", U""}) {
          for (const std::u32string after : {U"x", U" ", U"", U"1", U"\u0628", U"\U0001F44D"}) {
            const auto start = utf8(before);
            const auto one = utf8(std::u32string(1, static_cast<char32_t>(c)));
            const bool form = before == U"\U0001F44D" && (c == 0xFE0E || c == 0xFE0F);
            const bool joins = before == U"\U0001F44D" && after == before && c == 0x200D;
            const bool is = told(start + one + utf8(after), start.size(), start.size() + one.size());
            if (is == (form || joins)) {
              std::println(stderr, "U+{:04X} after '{}' and before '{}'", c, start, utf8(after));
            }
            TEST_CHECK(is != (form || joins));
            ++looked;
          }
        }
      }
    }
    TEST_CHECK(looked == std::size_t{4174} * 8 * 6);
  }

  bool silent(std::u32string_view text) {
    const auto bytes = utf8(text);
    return !told(bytes, 0, bytes.size());
  }

  Drawn drawn(std::u32string_view text) {
    const auto bytes = utf8(text);
    const auto out = drawnOtherwise(bytes, 0, bytes.size());
    TEST_CHECK(out.has_value());
    return *out;
  }

  void whatBelongsIsNoNews() {
    // Persian and Hindi with a joiner or its opposite, Sinhala, Syriac, N'Ko and Mongolian with one of its forms.
    TEST_CHECK(silent(U"\u0645\u06CC\u200C\u062E\u0648\u0627\u0647\u0645"));
    TEST_CHECK(silent(U"\u0628\u064E\u200C\u0628") && silent(U"\u0915\u094D\u200D\u0937\u093E\u200C\u0915"));
    TEST_CHECK(silent(U"\u0DC1\u0DCA\u200D\u0DBB\u0DD3") && silent(U"\u0710\u200C\u0712\u200D\u0713"));
    TEST_CHECK(silent(U"\u07CA\u200D\u07CB") && silent(U"\u182D\u180B\u1820"));
    TEST_CHECK(silent(U"\u182D\u180B\u200D\u1820") && silent(U"\u0628\u064E\u200D\u0628"));
    // A family, a heart, a flag of colors, a key, a region's flag, and a hand with a color of skin.
    TEST_CHECK(silent(U"\U0001F468\u200D\U0001F469\U0001F3FD\u200D\U0001F467") && silent(U"\u2764\uFE0F \u263A\uFE0E"));
    TEST_CHECK(
        silent(U"\U0001F3F3\uFE0F\u200D\U0001F308") && silent(U"1\uFE0F\u20E3") && silent(U"\U0001F44D\U0001F3FD")
    );
    TEST_CHECK(silent(U"\U0001F3F4\U000E0067\U000E0062\U000E0073\U000E0063\U000E0074\U000E007F"));
    // Another form of a Chinese letter, of its comma and of a sign, and syllables of Hangul in parts.
    TEST_CHECK(silent(U"\u8FBB\U000E0100\u4E2D\uFE00\u3001\uFE01\u2229\uFE00"));
    TEST_CHECK(silent(U"\u1112\u1161\u11AB\u1112\u1160\u115F\u1161") && silent(U"n\u0303 \u4E2D\u0E17\u0E35\u0E48"));
  }

  // The forms that letters without their vowel have at the end of a word: each chillu of Malayalam, and the ta of
  // Bengali, with a blank, a mark, a digit or nothing after them. The blank is a character of its own.
  void endsOfWords() {
    for (const char32_t letter : {0x0D15, 0x0D23, 0x0D28, 0x0D30, 0x0D32, 0x0D33}) {
      const auto word = std::u32string(U"\u0D05\u0D35") + letter + U"\u0D4D\u200D";
      TEST_CHECK(silent(word) && silent(word + U" \u0D35") && silent(word + U".") && silent(word + U"\u0D35"));
      TEST_CHECK(!silent(word + U"\u200D") && !silent(word + U"a") && !silent(word + U"\u0915"));
      TEST_CHECK(RowCells(utf8(word + U" \u0D35")).columns() == 5);
    }
    TEST_CHECK(silent(U"\u09B9\u09A4\u09CD\u200D \u0995") && silent(U"\u09A4\u09CD\u200D"));
    // Others have none, and neither has a letter with its vowel.
    TEST_CHECK(!silent(U"\u0D24\u0D4D\u200D ") && !silent(U"\u0D28\u200D ") && !silent(U"\u0995\u09CD\u200D "));
    TEST_CHECK(!silent(U"\u09A4\u09CD\u200C ") && !silent(U"\u0915\u094D\u200D ") && !silent(U"\u0D4D\u200D "));
    TEST_CHECK(!silent(U"\u09A4\u0D4D\u200D ") && !silent(U"\u0D28\u09CD\u200D "));
  }

  // Where a line goes on in another row, that tells as well.
  void whatFollowsInTheNextRow() {
    const auto row = utf8(U"\u0645\u06CC\u200C");
    const auto last = [&](std::u32string_view next) { return drawnOtherwise(row, 2, row.size(), utf8(next)); };
    TEST_CHECK(!last(U"\u062E\u0648") && last(U"x\u062E") && last(U" ") && last(U""));
  }

  void whatDoesNotIs() {
    // Joiners at the end of a word, twice, and between a letter that joins and one that does not or is of another kind.
    TEST_CHECK(!silent(U"\u0628\u200C") && !silent(U"\u0628\u200C \u0628") && !silent(U"\u0628\u200C\u200C\u0628"));
    TEST_CHECK(!silent(U"\u0628\u200Ca") && !silent(U"\u0628\u200C\u0915") && !silent(U"a\u200D\u0628"));
    TEST_CHECK(!silent(U"\u05D0\u200C\u05D1") && !silent(U"\u4E2D\u200D\u4E2D") && !silent(U"a\u200Db"));
    // More than one selector, or one that its character does not take.
    TEST_CHECK(!silent(U"\u2764\uFE0F\uFE0F") && !silent(U"\u2764\uFE0F\U000E0101") && !silent(U"\u2764\uFE01"));
    TEST_CHECK(
        !silent(U"1\uFE0F") && !silent(U"a\uFE0F\u20E3") && !silent(U"\u4E2D\uFE0F") && !silent(U"\u1820\uFE00")
    );
    TEST_CHECK(!silent(U"\u4E2D\U000E0100\U000E0101") && !silent(U"\u182D\u180B\u180B") && !silent(U"\u0628\uFE00"));
    TEST_CHECK(!silent(U"\u4E2D\uFE05") && !silent(U"\u4E2D\u180B") && !silent(U"\u0966\u200D\u0915"));
    TEST_CHECK(!silent(U"\u2764\u200D\u200D\U0001F525") && !silent(U"\u2764\u200D"));
    // A sentence in tags, also with a flag before it, and without its end.
    const std::u32string says = U"\U000E0068\U000E0069\U000E0064\U000E0065\U000E006E\U000E0021\U000E007F";
    TEST_CHECK(!silent(U"a" + says) && !silent(U"\U0001F3F4" + says) && !silent(U"\U0001F44D" + says));
    TEST_CHECK(!silent(U"\U0001F3F4\U000E0067\U000E0062\U000E0073"));
    TEST_CHECK(!silent(U"\U0001F3F4\U000E0067\U000E0062\U000E007F"));
    TEST_CHECK(!silent(U"\U0001F3F4\U000E0061\U000E0061\U000E0061\U000E0061\U000E0061\U000E0061\U000E0061\U000E007F"));
    TEST_CHECK(drawn(U"\U0001F44D\U000E0067\U000E0062\U000E0073\U000E0063\U000E0074\U000E007F").hides);
    TEST_CHECK(!silent(U"\U0001F44D\U000E0067\U000E0062\U000E0073\U000E0063\U000E0074\U000E007F"));
    // Fillers alone, together and with half of a syllable.
    TEST_CHECK(!silent(U"\u115F\u1160") && !silent(U"\u1161\u1160") && !silent(U"\u115F") && !silent(U"\uAC00\u1160"));
    TEST_CHECK(drawn(U"\u115F\u1100\u1161").hides);
  }

  // In whole lines a flag is one character, and each tag that is none of a flag has a cell with a sign.
  void tagsInWholeLines() {
    const auto flag = utf8(U"\U0001F3F4\U000E0067\U000E0062\U000E0073\U000E0063\U000E0074\U000E007F");
    const RowCells cells(flag + "x");
    TEST_CHECK(cells.columns() == 3 && cells.columnAt(flag.size()) == 2);
    TEST_CHECK(flagEnd(flag + "x", 0) == flag.size() && flagEnd("x" + flag, 0) == 0 && flagEnd(flag, 4) == 4);
    TEST_CHECK(RowCells(utf8(U"a\U000E0068\U000E0069")).columns() == 3);
  }

  void isDrawnWithoutThem() {
    TEST_CHECK(drawn(U"n\u200C").text == "n" && drawn(U"n\u1160").text == "n" && drawn(U" \uFE0F").text == " ");
    TEST_CHECK(
        drawn(U"a\u200Db").text == "ab"
        && drawn(U"a\u200D ").text == "a"
        && drawn(U"n\u200C\u0303").text == utf8(U"n\u0303")
    );
    TEST_CHECK(drawn(U"\u2764\uFE0F\uFE0F").text == utf8(U"\u2764\uFE0F") && drawn(U"n\u200C\uFE0F").text == "n");
    TEST_CHECK(drawn(U"n\u200C").hides && !drawn(U"n\u200C").stands);
    TEST_CHECK(drawn(U"\x1B").text == utf8(U"\u241B") && drawn(U"\x7F").text == utf8(U"\u2421"));
    TEST_CHECK(drawn(U"\u202E").text == utf8(U"\uFFFD") && drawn(U"\uFE0F").text == utf8(U"\uFFFD"));
    TEST_CHECK(drawn(U"\u200C\u200C").text == utf8(U"\uFFFD") && drawn(U"\u202E").stands && !drawn(U"\u202E").hides);
    TEST_CHECK(!drawnOtherwise("a", 0, 1) && !drawnOtherwise(" ", 0, 1) && !drawnOtherwise("ab", 1, 2));
  }
} // namespace

int main() {
  noneIsSilent();
  whatBelongsIsNoNews();
  signsAreSeen();
  endsOfWords();
  whatFollowsInTheNextRow();
  whatDoesNotIs();
  tagsInWholeLines();
  isDrawnWithoutThem();
  return 0;
}
