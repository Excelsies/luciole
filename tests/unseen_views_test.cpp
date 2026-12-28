#include "desktop_palette_fixtures.h"
#include "diff_view_rig.h"
#include "editing/unseen.h"
#include "engine_editor_wrap_rig.h"
#include "markdown_view_rig.h"

#include <array>
#include <functional>
#include <glib.h>
#include <print>
#include <set>

// A character nobody can see is told of wherever source is shown: in the editor with whole lines and with broken ones,
// in the view of changes and in the code of a formatted Markdown text.
using namespace luciole::test::engine;

namespace {
  std::string utf8(char32_t c) {
    std::array<char, 6> bytes{};
    return {bytes.data(), static_cast<std::size_t>(g_unichar_to_utf8(c, bytes.data()))};
  }

  // With a letter: joiners, selectors, fillers, tags, and marks of other scripts that show as nothing. The others have
  // a cell where lines are whole.
  constexpr std::array<char32_t, 9> kJoined{0x200C, 0x200D, 0xFE01, 0xE0100, 0x034F, 0x1160, 0x180B, 0x17B5, 0xE0041};
  constexpr std::array<char32_t, 9> kAlone{0x200B, 0x2060, 0xFEFF, 0x00AD, 0x115F, 0x3164, 0x202E, 0xE0000, 0xFFF0};

  constexpr std::string_view kPlain = "isAdmin = 1;";

  std::vector<std::string> lines() {
    std::vector<std::string> out{std::string(kPlain)};
    for (const char32_t c : kJoined) {
      out.push_back("isAdmin" + utf8(c) + " = 1;");
    }
    for (const char32_t c : kAlone) {
      out.push_back("isAdmin" + utf8(c) + " = 1;");
    }
    // A sentence for a program, and one character that belongs.
    std::string says = "isAdmin";
    for (const char c : std::string_view("obey")) {
      says += utf8(0xE0000U + static_cast<unsigned char>(c));
    }
    out.push_back(says + " = 1;");
    // At the start of a line there is no letter it could be with.
    out.push_back(utf8(0x200B) + std::string(kPlain));
    return out;
  }

  std::string source() {
    std::string out;
    for (const auto& line : lines()) {
      out += line + "\n";
    }
    return out;
  }

  // `placeOf` gives the place of the first character of one of the lines, with the width of a cell.
  void tellsOfEach(
      const ::test::GlPixels& pixels, const std::function<LayoutRect(std::uint32_t)>& placeOf, bool wrapped = false
  ) {
    const auto plain = placeOf(0);
    const auto count = lines().size();
    // Whether a stretch of cells is drawn as in the plain line.
    const auto same = [&](std::uint32_t line, float from, float to) {
      const auto at = placeOf(line);
      for (int y = 0; y < static_cast<int>(at.height); ++y) {
        for (int x = static_cast<int>(from * at.width); x < static_cast<int>(to * at.width); ++x) {
          const auto left = static_cast<int>(std::round(at.x)) + x;
          if (pixels.at(left, static_cast<int>(std::round(at.y)) + y)
              != pixels.at(left, static_cast<int>(std::round(plain.y)) + y)) {
            return false;
          }
        }
      }
      return true;
    };
    for (std::uint32_t line = 1; line < count; ++line) {
      if (same(line, 0, 12)) {
        std::println(stderr, "line {} tells of nothing", line);
      }
      TEST_CHECK(!same(line, 0, 12));
      TEST_CHECK(line > kJoined.size() || same(line, 0, 6.9F)); // the letters are as they are without it
    }
    // Nothing but the line is drawn where there is no cell.
    TEST_CHECK(!wrapped || same(static_cast<std::uint32_t>(count) - 1, 1.0F / plain.width, 12));
  }

  void inTheEditor(::test::SceneCapture& capture) {
    for (const bool wrapped : {false, true}) {
      Rig rig(capture, source());
      rig.height = 600;
      rig.view->setWrapped(wrapped);
      rig.settle();
      rig.select({caret(static_cast<std::uint32_t>(source().size()))});
      const auto pixels = rig.settle();
      keep(pixels, wrapped ? "unseen-editor-wrapped" : "unseen-editor", 1);
      tellsOfEach(pixels, [&](std::uint32_t line) { return *rig.view->cellRect(line, 0); }, wrapped);
      // One without a letter before it has a cell in whole lines only.
      const auto last = static_cast<std::uint32_t>(lines().size()) - 1;
      const auto start = *rig.view->cellRect(last, 0);
      TEST_CHECK(rig.view->cellRect(last, 3)->x == start.x + (wrapped ? 0 : start.width));
    }
  }

  void inTheViewOfChanges(::test::SceneCapture& capture) {
    luciole::test::diff::Rig rig(capture, "", source());
    rig.height = 600;
    const auto pixels = rig.settle();
    keep(pixels, "unseen-diff", 1);
    tellsOfEach(pixels, [&](std::uint32_t line) { return rig.cell(luciole::editing::DiffSide::Newer, line, 0); });
  }

  void inCode(::test::SceneCapture& capture) {
    Shown shown(capture, "```\n" + source() + "```\n");
    const auto pixels = shown.settle();
    keep(pixels, "unseen-code", 1);
    float width = 0;
    {
      Rig rig(capture, "a");
      rig.settle();
      width = rig.view->cellRect(0, 0)->width;
    }
    tellsOfEach(pixels, [&](std::uint32_t line) {
      auto at = shown.at(2); // the row of the block's first line has its edge as well
      at.x += 6;
      at.y += (static_cast<float>(line) - 1) * at.height;
      at.width = width;
      return at;
    });
  }

  // The engine counts a long run of marks as several characters, of which only the first has a cell. A line tells of
  // the others, and none of them is drawn on a letter beside it, also where the font has a place for it on the one
  // before.
  void marksWithoutACell(::test::SceneCapture& capture, char32_t last) {
    const auto marked = [&](int marks) {
      std::string out = "a";
      for (int i = 0; i < marks; ++i) {
        out += utf8(i < 127 ? 0x0301 : last);
      }
      return out;
    };
    // An empty line between them: marks piled on a letter reach into the line above.
    const auto text = marked(130) + "bc\n\n" + marked(127) + "bc\n"; // 255 bytes are one character
    Rig rig(capture, text);
    rig.view->setWrapped(true);
    rig.settle();
    const auto& characters = rig.text->rows().rows.front().characters;
    TEST_CHECK(characters.size() == 8 && characters[1] == 1 && characters[3] == 0);
    rig.select({caret(static_cast<std::uint32_t>(text.size()))});
    const auto pixels = rig.settle();
    const auto one = *rig.view->cellRect(0, 1 + (130 * 2));
    const auto other = *rig.view->cellRect(2, 1 + (127 * 2));
    for (int y = 0; y < static_cast<int>(one.height); ++y) {
      const auto edge = static_cast<int>(std::round(one.x));
      // The line, which the other has none of. A letter starts here too, so the color is not the same all the way down.
      TEST_CHECK(
          pixels.at(edge, static_cast<int>(std::round(one.y)) + y)
          != pixels.at(edge, static_cast<int>(std::round(other.y)) + y)
      );
      for (int x = -static_cast<int>(one.width); x < static_cast<int>(one.width * 2); x += x == -1 ? 2 : 1) {
        const auto left = edge + x;
        TEST_CHECK(
            pixels.at(left, static_cast<int>(std::round(one.y)) + y)
            == pixels.at(left, static_cast<int>(std::round(other.y)) + y)
        );
      }
    }
  }

  // A word that ends in a joiner has its blank, with whole lines and with broken ones.
  void keepsTheBlankAfterAWord(::test::SceneCapture& capture) {
    const auto word = utf8(0x0D28) + utf8(0x0D4D) + utf8(0x200D);
    for (const bool wrapped : {false, true}) {
      Rig rig(capture, word + " a\n");
      rig.view->setWrapped(wrapped);
      rig.settle();
      const auto first = *rig.view->cellRect(0, 0);
      const auto next = *rig.view->cellRect(0, static_cast<std::uint32_t>(word.size()) + 1);
      TEST_CHECK(std::abs(next.x - first.x - (2 * first.width)) < 0.1F);
    }
  }

  // A joiner at the end of a row is read with the row the line goes on in.
  void readsOnInTheNextRow(::test::SceneCapture& capture) {
    std::string word;
    for (int i = 0; i < 30; ++i) {
      word += utf8(0x0645) + utf8(0x06CC) + utf8(0x200C) + utf8(0x062E);
    }
    std::size_t ends = 0;
    for (const int width : {200, 209, 218, 227}) {
      Rig rig(capture, word + "\n" + utf8(0x0645) + utf8(0x200C) + "\n" + utf8(0x062E) + "\n");
      rig.view->setWrapped(true);
      rig.width = width;
      const auto pixels = rig.settle();
      const auto& rows = rig.text->rows().rows;
      const auto cell = *rig.view->cellRect(0, 0);
      // The line that tells of one is where the next character would start.
      const auto told = [&](std::size_t row, std::uint32_t columns) {
        const auto x = static_cast<int>(std::round(cell.x + (static_cast<float>(columns) * cell.width)));
        const auto y = static_cast<int>(std::round(cell.y + (static_cast<float>(row) * cell.height)));
        for (int down = 0; down < static_cast<int>(cell.height); ++down) {
          if (pixels.at(x, y + down) == pixels.at(x + 3, y + down)) {
            return false;
          }
        }
        return true;
      };
      for (std::size_t i = 0; i < rows.size(); ++i) {
        const luciole::editing::RowCells cells(rows[i].text, rows[i].characters, 0);
        if (rows[i].text.ends_with(utf8(0x200C))) {
          ends += rows[i].goesOn ? 1 : 0;
          TEST_CHECK(told(i, cells.columns()) == !rows[i].goesOn);
        }
      }
    }
    TEST_CHECK(ends > 0);
  }

  // All that Unicode lists to be ignored, in the characters as the engine cuts them for broken lines.
  void inEachRowOfTheEngine(::test::SceneCapture& capture) {
    std::string text;
    std::size_t count = 0;
    for (char32_t c = 0xA0; c < 0xE1000; ++c) {
      const bool listed = c == 0xAD
          || c == 0x34F
          || c == 0x61C
          || c == 0x115F
          || c == 0x1160
          || c == 0x17B4
          || c == 0x17B5
          || (c >= 0x180B && c <= 0x180F)
          || (c >= 0x200B && c <= 0x200F)
          || (c >= 0x202A && c <= 0x202E)
          || (c >= 0x2060 && c <= 0x206F)
          || c == 0x3164
          || (c >= 0xFE00 && c <= 0xFE0F)
          || c == 0xFEFF
          || c == 0xFFA0
          || (c >= 0xFFF0 && c <= 0xFFF8)
          || (c >= 0x1BCA0 && c <= 0x1BCA3)
          || (c >= 0x1D173 && c <= 0x1D17A)
          || c >= 0xE0000;
      if (listed) {
        text += "a" + utf8(c) + "1" + utf8(c) + " " + utf8(c);
        text += ++count % 8 == 0 ? "\n" : "x";
      }
    }
    WrapRig rig(capture, text);
    rig.width = 1400;
    rig.height = 40; // rows out of view are known as well
    rig.settle();
    std::size_t looked = 0;
    for (std::uint32_t place = 0; place < text.size();) {
      rig.view->goTo(place);
      rig.settle();
      for (const auto& row : rig.rows().rows) {
        if (row.position < place || row.goneOn || row.goesOn) {
          continue;
        }
        const luciole::editing::RowCells cells(row.text, row.characters, 0);
        std::set<std::uint32_t> told;
        for (const auto& cell : cells.between(0, cells.columns() + 1)) {
          if (luciole::editing::drawnOtherwise(row.text, cell.byte, cell.end)) {
            for (auto at = cell.byte; at < cell.end; ++at) {
              told.insert(at);
            }
          }
        }
        for (std::uint32_t at = 0; at < row.text.size(); ++at) {
          const auto byte = static_cast<unsigned char>(row.text[at]);
          if (byte >= 0xC0) {
            TEST_CHECK(told.contains(at));
            ++looked;
          }
        }
      }
      const auto& last = rig.rows().rows.back();
      place = std::max(place + 1, last.position + static_cast<std::uint32_t>(last.text.size()) + 1);
    }
    TEST_CHECK(count == 4174 && looked >= count * 3);
  }
} // namespace

int main() {
  if (!program()) {
    return 77;
  }
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return 77;
  }
  setPalette(luciole::test::tiles::testPalette());
  inTheEditor(*capture);
  inTheViewOfChanges(*capture);
  inCode(*capture);
  if (const Rig rig(*capture, "a"); rig.view->mayWrap()) {
    marksWithoutACell(*capture, 0x0301);
    marksWithoutACell(*capture, 0x0483);
    keepsTheBlankAfterAWord(*capture);
    readsOnInTheNextRow(*capture);
    inEachRowOfTheEngine(*capture);
  }
  return 0;
}
