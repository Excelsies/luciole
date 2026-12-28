#include "core/input/key_modifiers.h"
#include "core/input/key_symbols.h"
#include "desktop_palette_fixtures.h"
#include "engine_editor_wrap_rig.h"
#include "ui/controls/box.h"
#include "ui/controls/find_bar.h"
#include "ui/controls/name_list.h"
#include "ui/controls/row_painter.h"
#include "ui/text_input_client.h"

#include <csignal>
#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon-keysyms.h>

// Lines broken at the width of the view: what is drawn, where the caret goes and what stays in view.
using namespace luciole::test::engine;
namespace incant = luciole::incant;
using luciole::test::tiles::bytesOf;
using luciole::test::tiles::inkIn;

namespace {
  constexpr int kUp = XKB_KEY_Up;
  constexpr int kDown = XKB_KEY_Down;

  // A line of three rows between two short ones; the numbers below are bytes into it.
  constexpr std::string_view kBefore = "first\n";
  const std::string kWords = "one two three four five six seven eight nine ten eleven twelve thirteen fourteen "
                             "fifteen sixteen seventeen eighteen nineteen";
  constexpr std::uint32_t kLine = kBefore.size();
  std::string threeLines() { return std::string(kBefore) + kWords + "\nlast\n"; }

  LayoutRect across(const LayoutRect& cell, float width) {
    return {.x = cell.x, .y = cell.y, .width = width, .height = cell.height};
  }

  luciole::test::tiles::Pixel selectionColor() {
    luciole::RowPainter painter;
    painter.readPalette(std::array{palette.surfaceContainerLow, palette.surfaceContainer});
    return bytesOf(painter.selectionColor());
  }

  void breaksAtTheWidth(::test::SceneCapture& capture) {
    WrapRig rig(capture, threeLines());
    rig.focus();
    const auto pixels = rig.settle();
    keep(pixels, "engine-editor-wrap", 1);
    TEST_CHECK(rig.rows().layout != 0 && rig.rows().lineCount == 4 && rig.rows().rowCount == 6);
    TEST_CHECK(rig.view->maxScrollX() == 0 && rig.view->maxScrollY() == 0);
    const auto& rows = rig.rows().rows;
    const float right = 400 - Style::scrollbarWidth;
    for (std::size_t i = 1; i < rows.size(); ++i) {
      const auto here = rig.cellAt(rows[i].position);
      const auto above = rig.cellAt(rows[i - 1].position);
      TEST_NEAR(here->y, above->y + above->height, 0.01F);
      const auto end = here->x + (static_cast<float>(rows[i].text.size()) * here->width);
      TEST_CHECK(end <= right);
      // Each row has its text, and each line one number.
      const auto top = static_cast<int>(here->y);
      const auto bottom = static_cast<int>(here->y + here->height) - 1;
      const bool drawn = inkIn(pixels, static_cast<int>(here->x), 400, top, bottom) > 0;
      TEST_CHECK(drawn == !rows[i].text.empty());
      TEST_CHECK((inkIn(pixels, 0, static_cast<int>(here->x) - 8, top, bottom) > 0) == !rows[i].goneOn);
    }
    // The same as if it never was, once it is over.
    rig.view->setWrapped(false);
    const auto ended = rig.settle();
    TEST_CHECK(rig.rows().layout == 0 && rig.view->maxScrollX() > 0);
    Rig never(capture, threeLines());
    never.focus();
    TEST_CHECK(never.settle().rgba == ended.rgba);
  }

  // Characters of every width, on rows that go on and rows that are indented.
  void pointsAndPlaces(::test::SceneCapture& capture) {
    const std::string text = "\ttab\tand \xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E wide e\xCC\x81 accents "
                             "\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD pictures \xF0\x9F\x87\xB3\xF0\x9F\x87\xB1 flags and "
                             "more \xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E end\n";
    WrapRig rig(capture, text);
    rig.width = 220;
    rig.focus();
    keep(rig.settle(), "engine-editor-wrap-characters", 1);
    TEST_CHECK(rig.rows().rowCount > 5 && rig.rows().rows[1].indent > 0);
    std::size_t tried = 0;
    const auto rows = rig.rows().rows;
    for (const auto& row : rows) {
      std::uint32_t at = 0;
      for (std::size_t i = 0; at < row.text.size(); ++i) {
        rig.clickOn(row.position + at);
        TEST_CHECK(rig.head() == row.position + at);
        // The caret is drawn where the character starts.
        const auto cell = rig.cellAt(row.position + at);
        TEST_NEAR(rig.view->caretRect()->x, cell->x, 0.01F);
        TEST_NEAR(rig.view->caretRect()->y, cell->y, 0.01F);
        at += row.characters.empty() ? 1 : static_cast<unsigned char>(row.characters[i * 2]);
        ++tried;
      }
    }
    TEST_CHECK(tried > 60);
    // Left of an indented row is its start, and right of one that goes on its end, where End goes.
    const auto second = rig.cellAt(rows[1].position);
    rig.click(second->x - (second->width * 2), second->y + 2);
    TEST_CHECK(rig.head() == rows[1].position);
    rig.select({caret(rows[1].position)});
    rig.key(XKB_KEY_End);
    const auto end = rig.head();
    TEST_CHECK(end < rows[2].position && end > rows[1].position);
    rig.select({caret(0)});
    rig.click(215, second->y + 2);
    TEST_CHECK(rig.head() == end);
    TEST_CHECK(rig.view->caretRect()->y == second->y);
  }

  void movesByRows(::test::SceneCapture& capture) {
    WrapRig rig(capture, threeLines());
    rig.focus();
    rig.settle();
    const auto rows = rig.rows().rows;
    rig.select({caret(rows[1].position + 5)});
    rig.key(kDown);
    TEST_CHECK(rig.head() == rows[2].position + 5);
    rig.key(kDown);
    rig.key(kUp);
    rig.key(kUp);
    TEST_CHECK(rig.head() == rows[1].position + 5);
    rig.key(XKB_KEY_End);
    TEST_CHECK(rig.head() < rows[2].position && rig.head() > rows[2].position - 3);
    rig.key(XKB_KEY_End);
    TEST_CHECK(rig.head() == kLine + kWords.size());
    rig.key(XKB_KEY_Home);
    TEST_CHECK(rig.head() == rows[3].position);
    rig.key(XKB_KEY_Home);
    TEST_CHECK(rig.head() == rows[1].position);

    WrapRig pages(capture, prose(20'000));
    pages.focus();
    pages.settle();
    const auto high = pages.cellAt(0)->height;
    const auto page = static_cast<std::uint32_t>(300 / high) - 1;
    pages.key(XKB_KEY_Page_Down);
    pages.settle();
    pages.key(XKB_KEY_Page_Down);
    pages.settle();
    TEST_CHECK(pages.rows().caretRow == 2 * page && pages.view->scrollY() > 300);
    pages.key(XKB_KEY_Page_Up);
    pages.settle();
    TEST_CHECK(pages.rows().caretRow == page);
    pages.key(XKB_KEY_End, KeyMod::Ctrl);
    pages.settle();
    TEST_CHECK(pages.rows().caretRow == pages.rows().rowCount - 1 && pages.view->caretRect()->y > 0);
    TEST_NEAR(pages.view->scrollY(), pages.view->maxScrollY(), 0.01);
  }

  void selectsOverRows(::test::SceneCapture& capture) {
    auto distinct = luciole::test::tiles::testPalette();
    distinct.primaryContainer = rgbHex(0x204080);
    setPalette(distinct);
    WrapRig rig(capture, threeLines());
    rig.focus();
    rig.settle();
    const auto rows = rig.rows().rows;
    const auto selected = [&](const ::test::GlPixels& pixels, std::size_t row) {
      return pixelsOf(pixels, across(*rig.cellAt(rows[row].position), 330), 1, selectionColor(), 6);
    };
    rig.select({{.anchor = rows[1].position + 4, .head = rows[3].position + 3}});
    auto pixels = rig.settle();
    keep(pixels, "engine-editor-wrap-selection", 1);
    TEST_CHECK(selected(pixels, 0) == 0 && selected(pixels, 2) > selected(pixels, 1) && selected(pixels, 3) > 50);
    // To the view's edge behind a row that goes on.
    auto edge = *rig.cellAt(rows[1].position);
    edge.x = 380;
    TEST_CHECK(pixelsOf(pixels, across(edge, 10), 1, selectionColor(), 6) > 50);
    // One that ends with its row is not on the next one, and one that starts there not on the one before.
    rig.select({{.anchor = rows[1].position, .head = rows[2].position}});
    pixels = rig.settle();
    TEST_CHECK(selected(pixels, 1) > 0 && selected(pixels, 2) == 0);
    rig.select({{.anchor = rows[2].position, .head = rows[2].position + 3}});
    pixels = rig.settle();
    TEST_CHECK(selected(pixels, 1) == 0 && selected(pixels, 2) > 0);
    TEST_CHECK(pixelsOf(pixels, across(edge, 10), 1, selectionColor(), 6) == 0);
    setPalette(luciole::test::tiles::testPalette());

    // A drag past the bottom scrolls, and what it selects goes on.
    WrapRig drags(capture, prose(20'000));
    drags.focus();
    drags.settle();
    const auto start = drags.cellAt(drags.rows().rows[2].position);
    drags.press(start->x + 1, start->y + 2);
    drags.dispatcher.pointerMotion(200, 330, ++drags.serial);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (drags.view->scrollY() < 600 && std::chrono::steady_clock::now() < deadline) {
      (void)drags.frame();
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    drags.release(200, 330);
    TEST_CHECK(drags.view->scrollY() >= 600);
    const auto& selection = drags.selections().front();
    TEST_CHECK(selection.anchor == drags.rows().selections.front().anchor && selection.head > selection.anchor + 1000);
  }

  void dragsWordsAndLines(::test::SceneCapture& capture) {
    const std::string longWord(150, 'w');
    WrapRig rig(capture, "aa " + longWord + " bb\n" + prose(3000) + "end\n");
    rig.focus();
    rig.settle();
    const auto rows = rig.rows().rows;
    TEST_CHECK(rows[1].goesOn && rows[2].goneOn);
    // A word that goes over rows is taken whole.
    const auto first = *rig.cellAt(0);
    rig.click(first.x + 1, first.y + 2);
    rig.press(first.x + 1, first.y + 2);
    const auto inWord = *rig.cellAt(rows[2].position + 5);
    rig.dispatcher.pointerMotion(inWord.x + 1, inWord.y + 2, ++rig.serial);
    rig.settle();
    rig.release(inWord.x + 1, inWord.y + 2);
    TEST_CHECK((rig.selections().front() == Selection{.anchor = 0, .head = 3 + 150}));
    rig.click(first.x + 200, first.y + 2); // or the next presses count on from the ones before
    // Lines, to one whose end is not known.
    const auto last = std::ranges::find_if(rows, [&](const auto& row) { return row.line == 2 && !row.goneOn; });
    TEST_CHECK(last != rows.end());
    rig.click(first.x + 1, first.y + 2);
    rig.click(first.x + 1, first.y + 2);
    rig.press(first.x + 1, first.y + 2);
    const auto to = *rig.cellAt(std::next(last)->position);
    rig.dispatcher.pointerMotion(to.x + 1, to.y + 2, ++rig.serial);
    rig.settle();
    rig.release(to.x + 1, to.y + 2);
    const auto next = std::ranges::find(rows, 3U, &incant::Row::line)->position;
    TEST_CHECK((rig.selections().front() == Selection{.anchor = 0, .head = next}));

    // One line larger than what is known around the view.
    WrapRig large(capture, "x\n" + std::string(100'000, 'y') + "\nz\n");
    large.focus();
    large.settle();
    const auto top = *large.cellAt(0);
    large.click(top.x + 1, top.y + 2);
    large.click(top.x + 1, top.y + 2);
    large.press(top.x + 1, top.y + 2);
    large.dispatcher.pointerMotion(top.x + 1, top.y + 60, ++large.serial);
    Rig::until([&] {
      (void)large.frame();
      return large.rows().selections.front().head == 100'003;
    });
    large.release(top.x + 1, top.y + 60);
    TEST_CHECK((large.selections().front() == Selection{.anchor = 0, .head = 100'003}));

    // A click before that end is known ends the drag.
    large.view->scrollTo(0, 0);
    large.settle();
    large.click(top.x + 200, top.y + 2);
    large.settle();
    large.click(top.x + 1, top.y + 2);
    large.click(top.x + 1, top.y + 2);
    large.press(top.x + 1, top.y + 2);
    large.settle();
    large.dispatcher.pointerMotion(top.x + 1, top.y + 60, ++large.serial);
    large.release(top.x + 1, top.y + 60);
    large.click(top.x + 200, top.y + 2);
    large.settle();
    TEST_CHECK(large.selections().front() == caret(1));
  }

  // Marks, matches, brackets, the link under the pointer and the names' numbers on rows that go on.
  // A drag or a Shift+click past the end of a row that goes on takes its last character, whichever way the selection
  // goes, while a click there stays where End goes.
  void takesTheLastCharacterOfARow(::test::SceneCapture& capture) {
    std::string word;
    std::string wide;
    for (int i = 0; i < 200; ++i) {
      word += static_cast<char>('a' + (i % 26));
      wide += "\u6f22";
    }
    for (const auto& content : {word, prose(300), wide}) {
      WrapRig rig(capture, content);
      rig.focus();
      rig.settle();
      TEST_CHECK(rig.rows().rows.size() > 2 && rig.rows().rows[0].goesOn);
      const auto next = rig.rows().rows[1].position;
      rig.select({caret(0)});
      rig.key(XKB_KEY_End);
      const auto last = rig.head(); // where its last character starts
      const auto inside = rig.cellAt(3);
      const auto below = rig.cellAt(next + 3);
      const auto end = rig.cellAt(last);
      TEST_CHECK(inside.has_value() && below.has_value() && end.has_value());
      const float right = static_cast<float>(rig.width) - 2;
      const float y = end->y + (end->height / 2);
      const float start = inside->x + (inside->width * 0.3F);
      const float under = below->y + (below->height / 2);
      const auto apart = [] { std::this_thread::sleep_for(std::chrono::milliseconds(410)); };
      const auto copied = [&](std::size_t from, std::size_t to) {
        rig.clipboard.text.reset();
        rig.settle();
        rig.key('c', KeyMod::Ctrl);
        rig.settle();
        return rig.clipboard.text == std::optional(content.substr(from, to - from));
      };
      const auto drag = [&](float fromX, float fromY, float toX, float toY) {
        apart();
        rig.select({caret(0)});
        rig.press(fromX, fromY);
        rig.settle();
        rig.dispatcher.pointerMotion(toX, toY, ++rig.serial);
        rig.release(toX, toY);
        rig.settle();
      };
      drag(start, y, right, y);
      TEST_CHECK(copied(3, next));
      // On the right half of the last cell, and further right from there.
      apart();
      rig.select({caret(0)});
      rig.press(start, y);
      rig.settle();
      const float cells = content == wide ? 2 : 1; // that its last character takes
      rig.dispatcher.pointerMotion(end->x + (end->width * cells * 0.8F), y, ++rig.serial);
      rig.settle();
      TEST_CHECK(copied(3, next));
      rig.dispatcher.pointerMotion(right, y, ++rig.serial);
      rig.release(right, y);
      TEST_CHECK(copied(3, next));
      // From past the end back, on the row and up from the next one's direction.
      drag(right, y, start, y);
      TEST_CHECK(copied(3, next));
      drag(below->x + (below->width * 0.3F), under, right, y);
      TEST_CHECK(copied(last, next + 3));
      // And further out of the pane from there.
      const float outside = static_cast<float>(rig.width) + 20;
      apart();
      rig.select({caret(0)});
      rig.press(below->x + (below->width * 0.3F), under);
      rig.settle();
      rig.dispatcher.pointerMotion(right, y, ++rig.serial);
      rig.settle();
      rig.dispatcher.pointerMotion(outside, y, ++rig.serial);
      rig.release(outside, y);
      TEST_CHECK(copied(last, next + 3));
      // A shaking hand past the end selects nothing.
      drag(right, y, right - 1, y);
      TEST_CHECK(rig.selections().front() == caret(last));
      // Out of the pane is as past the end inside it.
      drag(right, y, outside, y);
      TEST_CHECK(rig.selections().front() == caret(last));
      // Shift+click, forward and from a selection back to the row's end.
      for (const std::size_t from : {std::size_t{3}, static_cast<std::size_t>(next + 3)}) {
        apart();
        rig.select({caret(static_cast<std::uint32_t>(from))});
        rig.held = KeyMod::Shift;
        rig.click(right, y);
        rig.held = 0;
        TEST_CHECK(from < next ? copied(from, next) : copied(last, from));
      }
      // A click stays where End goes.
      apart();
      rig.click(right, y);
      TEST_CHECK(rig.head() == last && rig.selections().front().empty());
    }
  }

  void marksRows(::test::SceneCapture& capture) {
    WrapRig rig(capture, threeLines());
    rig.view->hooks.focusWanted = [&](InputArea& area) { rig.dispatcher.setFocus(&area); };
    rig.focus();
    rig.settle();
    const auto rows = rig.rows().rows;
    const auto id = rig.view->extend({});
    // From the end of a row into the next one, and a change of the whole line.
    const auto edge = rows[2].position;
    TEST_CHECK(rig.view->setMarks(
        id, rig.text->revision(), {{.start = edge - 4, .end = edge + 3, .kind = EditorMarkKind::Error, .message = "no"}}
    ));
    TEST_CHECK(rig.view->setLineMarks(
        id, rig.text->revision(),
        {{.first = 1, .count = 1, .kind = EditorMarkKind::Changed, .message = "changed"},
         {.first = 2, .count = 0, .kind = EditorMarkKind::Removed, .message = "gone"}}
    ));
    Rig::until([&] {
      (void)rig.frame();
      return rig.rows().marks.size() == 3;
    });
    auto pixels = rig.settle();
    keep(pixels, "engine-editor-wrap-marks", 1);
    const auto bar = [&](std::size_t row) {
      const auto middle = static_cast<int>(rig.cellAt(rows[row].position)->y) + 6; // the sign between lines is no bar
      return inkIn(pixels, 0, 2, middle, middle + 1) > 0;
    };
    TEST_CHECK(!bar(0) && bar(1) && bar(2) && bar(3) && !bar(4));
    const auto underlined = [&](std::uint32_t position) {
      auto cell = *rig.cellAt(position);
      cell.y += cell.height - 1;
      cell.height = 1;
      return pixelsOf(pixels, cell, 1, bytesOf(palette.error)) > 3;
    };
    TEST_CHECK(!underlined(edge - 5) && underlined(edge - 4) && underlined(edge) && underlined(edge + 2));
    TEST_CHECK(!underlined(edge + 3) && !underlined(rows[1].position));
  }

  // Characters whose glyphs are not as wide as their cells, and scripts whose letters join or carry marks.
  void drawsEveryScript(::test::SceneCapture& capture) {
    const std::string text = "circled |①|②|⑳|Ⓐ| arrows |⟶|⟹|→|↔|⇒| signs |…|\u2014|№|™|℃|㏒|½|\n"
                             "你好，世界。「中文」 日本語のテキスト、カタカナ。 한국어 텍스트 |字|\n"
                             "हिन्दी में लिखा हुआ पाठ क्षेत्र स्त्री |कि|की|\n"
                             "எழுதப்பட்ட தமிழ் |ப்|ட்|\n"
                             "ภาษาไทยที่มีวรรณยุกต์ น้ำผึ้ง ผู้ใหญ่ |กี่|\n"
                             "هذا نص عربي للتجربة مع كلمات لا طويلة\n"
                             "עברית עם נִקּוּד\n"
                             "é ế n̈ g̃ Z̴a |x̲|\n"
                             "a\xE2\x80\x8B|b\xE2\x80\xAE|c\xEF\xBB\xBF| unseen, \xE0\xB8\xB5 alone\n"
                             "👍🏽 👨‍👩‍👧‍👦 🇳🇱 ❤️ 1️⃣ ☺ |😀|\n";
    Rig lines(capture, text);
    lines.width = 760;
    lines.scale = 2;
    keep(lines.settle(), "engine-editor-scripts-lines", 2);
    WrapRig rig(capture, text);
    rig.width = 760;
    rig.scale = 2;
    keep(rig.settle(), "engine-editor-scripts-wrapped", 2);
    rig.width = 260;
    keep(rig.settle(), "engine-editor-scripts-narrow", 2);
  }

  // Rows measured here have their characters where the engine has them, so the caret of whole lines and of broken ones
  // stops at the same places.
  void agreesOnCharacters(::test::SceneCapture& capture) {
    std::string text;
    const auto put = [&](std::uint32_t c) {
      std::array<char, 6> bytes{};
      text.append(bytes.data(), static_cast<std::size_t>(g_unichar_to_utf8(c, bytes.data())));
    };
    // Each mark and each unseen character after a letter, and some of the others; not what the library here does not
    // know yet.
    std::size_t inLine = 0;
    for (std::uint32_t c = 0xA1; c < 0x20000; ++c) {
      const auto type = g_unichar_type(c);
      const bool joins = type == G_UNICODE_NON_SPACING_MARK
          || type == G_UNICODE_ENCLOSING_MARK
          || type == G_UNICODE_SPACING_MARK
          || type == G_UNICODE_FORMAT
          || g_unichar_iszerowidth(c) != FALSE;
      const bool known = type != G_UNICODE_UNASSIGNED && type != G_UNICODE_SURROGATE && type != G_UNICODE_PRIVATE_USE;
      if (!known || (!joins && c % 97 != 0)) {
        continue;
      }
      text += 'a';
      put(c);
      text += ++inLine % 16 == 0 ? "\n" : "";
    }
    WrapRig rig(capture, text);
    rig.width = 1400;
    rig.height = 40; // fonts are slow to find for each of these, and rows out of view are known as well
    rig.settle();
    std::size_t compared = 0;
    std::set<std::uint32_t> other;
    for (std::uint32_t place = 0; place < text.size();) {
      rig.view->goTo(place);
      rig.settle();
      for (const auto& row : rig.rows().rows) {
        if (row.position < place || row.goneOn || row.goesOn || row.characters.empty()) {
          continue;
        }
        const luciole::editing::RowCells here(row.text);
        const luciole::editing::RowCells there(row.text, row.characters, 0);
        const auto ends = [](const luciole::editing::RowCells& cells) {
          std::set<std::uint32_t> out;
          for (const auto& cell : cells.between(0, cells.columns() + 1)) {
            out.insert(cell.end);
          }
          return out;
        };
        const auto [ours, theirs] = std::pair(ends(here), ends(there));
        for (std::uint32_t end = 1; end <= row.text.size(); ++end) {
          if (ours.contains(end) != theirs.contains(end)) {
            other.insert(g_utf8_get_char(row.text.data() + end));
          }
        }
        ++compared;
      }
      const auto& last = rig.rows().rows.back();
      place = std::max(place + 1, last.position + static_cast<std::uint32_t>(last.text.size()) + 1);
    }
    for (const auto c : other) {
      std::println(stderr, "U+{:04X} ends elsewhere", c);
    }
    TEST_CHECK(compared > 200 && other.empty());
  }

  // A mark is drawn with its character and takes no room, and what cannot be seen shows between its neighbors.
  void drawsMarksWithTheirCharacter(::test::SceneCapture& capture) {
    WrapRig rig(capture, "xo\u0302x\nx\u00F4x\na\u200Bb\nab\n\n");
    rig.settle();
    rig.select({caret(rig.rows().rows[4].position)});
    const auto pixels = rig.settle();
    const auto& rows = rig.rows().rows;
    const auto at = [&](std::size_t row, std::uint32_t byte) { return *rig.cellAt(rows[row].position + byte); };
    // The letter with its mark is what the font has as one, and the next one stands where it does after that.
    for (const auto& [apart, whole] : {std::pair{1U, 1U}, std::pair{4U, 3U}}) {
      const auto one = at(0, apart);
      const auto other = at(1, whole);
      TEST_CHECK(one.x == other.x);
      for (int y = 0; y < static_cast<int>(one.height); ++y) {
        for (int x = 0; x < static_cast<int>(other.width); ++x) {
          const auto left = static_cast<int>(one.x) + x;
          TEST_CHECK(pixels.at(left, static_cast<int>(one.y) + y) == pixels.at(left, static_cast<int>(other.y) + y));
        }
      }
    }
    // The line stands where the cell of the next character begins, as high as the row.
    const auto background = pixels.at(pixels.width - 2, pixels.height - 2);
    const auto lined = [&](LayoutRect cell) {
      cell.width = 1;
      return pixelsOf(pixels, cell, 1, background, 20) == 0;
    };
    TEST_CHECK(at(2, 4).x == at(3, 1).x && lined(at(2, 4)) && !lined(at(3, 1)));
  }

  // Counts what the text of a view with a find bar, a link and brackets draws where they go over a row's end.
  void framesOverRows(::test::SceneCapture& capture) {
    const std::string source =
        "f(aaaa, bbbb, cccc, dddd, eeee, ffff, gggg, a_long_name_that_ends_up_alone_on_its_row_since_"
        "it_is_long, hhhh, last)\nx\n";
    WrapRig rig(capture, source, "a.py");
    rig.width = 330;
    rig.view->hooks.focusWanted = [&](InputArea& area) { rig.dispatcher.setFocus(&area); };
    rig.focus();
    rig.settle();
    const auto& rows = rig.rows().rows;
    const auto name = static_cast<std::uint32_t>(source.find("a_long"));
    const auto after = static_cast<std::uint32_t>(source.find(", hhhh"));
    TEST_CHECK(rig.rowOf(name).position != rig.rowOf(after - 1).position); // the name is on two rows
    // The bracket at the caret and its partner, three rows below.
    rig.select({caret(2)});
    auto pixels = rig.settle();
    TEST_CHECK(rig.view->bracket() && rig.view->bracket()->partner == source.find(")\n"));
    const auto framed = [&](std::uint32_t position, ColorRole role) {
      auto cell = *rig.cellAt(position);
      cell.width = 1;
      return pixelsOf(pixels, cell, 1, bytesOf(colorForRole(role)), 20) > static_cast<std::size_t>(cell.height * 0.8F);
    };
    keep(pixels, "engine-editor-wrap-bracket", 1);
    TEST_CHECK(
        framed(1, ColorRole::OnSurfaceVariant) && framed(rig.view->bracket()->partner, ColorRole::OnSurfaceVariant)
    );

    // A link under the pointer is underlined on both rows, and leads to its name from either.
    const auto line = [&](std::uint32_t position) {
      auto cell = *rig.cellAt(position);
      cell.y += cell.height - 1;
      cell.height = 1;
      return pixelsOf(pixels, cell, 1, bytesOf(palette.primary)) > 4;
    };
    rig.held = KeyMod::Ctrl;
    const auto cell = *rig.cellAt(after - 1);
    rig.dispatcher.pointerMotion(cell.x + 2, cell.y + 3, ++rig.serial);
    pixels = rig.settle();
    TEST_CHECK(line(name) && line(after - 1) && !line(after) && !line(name - 2));
    rig.held = 0;
    rig.dispatcher.pointerMotion(200, 280, ++rig.serial);

    // A match on both rows has a frame on each.
    rig.select({{.anchor = name, .head = after}});
    rig.key('f', KeyMod::Ctrl, 'f');
    pixels = rig.settle();
    Rig::until([&] {
      pixels = rig.frame();
      return rig.view->findBar()->outcome() == "1 of 1";
    });
    pixels = rig.settle();
    keep(pixels, "engine-editor-wrap-match", 1);
    TEST_CHECK(framed(name, ColorRole::Primary) && framed(rig.rowOf(after - 1).position, ColorRole::Primary));
    TEST_CHECK(!framed(rows[0].position, ColorRole::Primary));
  }

  // A press beside what is composed is on the character drawn there, on a later row of its line and also where that row
  // gave way.
  void pressesBesideWhatIsComposed(::test::SceneCapture& capture) {
    WrapRig rig(capture, "before\n" + kWords + "\nafter\n");
    rig.focus();
    rig.settle();
    const auto start = rig.rows().rows[1].position;
    const auto next = rig.rows().rows[2].position;
    TEST_CHECK(rig.rows().rows[2].goneOn && next - start > 20);
    const auto presses = [&](std::uint32_t at, std::string_view text, std::int32_t cells) {
      rig.select({caret(at)});
      TextInputEdit composing;
      composing.preeditText = text;
      composing.preeditCursorBegin = composing.preeditCursorEnd = static_cast<std::int32_t>(text.size());
      composing.hasPreedit = true;
      rig.view->textInputApplyEdit(composing);
      rig.settle();
      const auto shown = *rig.view->caretRect();
      const float width = rig.cellAt(start)->width;
      const auto behind =
          cells < 0 ? static_cast<float>(cells) - static_cast<float>(text.size()) : static_cast<float>(cells);
      rig.click(shown.x + ((behind + 0.3F) * width), shown.y + 2);
      rig.settle();
      TEST_CHECK(rig.selections() == std::vector{caret(at + static_cast<std::uint32_t>(cells))});
    };
    presses(next + 5, "abc", 2);
    presses(next + 5, "abc", -2);
    presses(next - 3, "a composed text of some length", -2);
  }

  void composesOnRows(::test::SceneCapture& capture) {
    const std::string source = "before\n" + kWords + "\nafter\n";
    WrapRig rig(capture, source);
    rig.focus();
    rig.settle();
    const auto rows = rig.rows().rows;
    const auto end = rows[2].position; // of a row that goes on
    rig.select({caret(end - 3)});
    auto state = rig.view->textInputState();
    TEST_CHECK(state.surroundingText == kWords && state.cursor == static_cast<std::int32_t>(end - 3 - 7));
    TEST_NEAR(state.cursorRectX, rig.cellAt(end - 3)->x, 1);
    TEST_NEAR(state.cursorRectY, rig.cellAt(end - 3)->y, 1);
    // What is composed near the right edge stays in view with its caret, and nothing else moves.
    TextInputEdit composing;
    composing.preeditText = "a composed text of some length";
    composing.preeditCursorBegin = -1;
    composing.hasPreedit = true;
    const auto place = rig.cellAt(rows[3].position);
    rig.view->textInputApplyEdit(composing);
    const auto pixels = rig.settle();
    keep(pixels, "engine-editor-wrap-composing", 1);
    const auto at = *rig.view->caretRect();
    TEST_CHECK(at.x > 300 && at.x < 400 - Style::scrollbarWidth && at.y == rig.cellAt(rows[1].position)->y);
    TEST_CHECK(pixelsOf(pixels, at, 1, bytesOf(palette.primary)) > 5);
    TEST_CHECK(rig.cellAt(rows[3].position)->x == place->x && rig.view->maxScrollX() == 0);
    TEST_NEAR(rig.view->textInputState().cursorRectX, at.x, 1);
    // Deleting goes by the line, over the row's start as well.
    TextInputEdit replace;
    replace.commitText = "XY";
    replace.hasCommitText = true;
    replace.hasDelete = true;
    replace.deleteBeforeLength = static_cast<std::uint32_t>(end - 3 - rows[1].position + 0);
    replace.deleteAfterLength = 6;
    rig.view->textInputApplyEdit(replace);
    rig.settle();
    auto expected = source;
    expected.replace(rows[1].position, end + 3 - rows[1].position, "XY");
    TEST_CHECK(rig.content() == expected);

    // Of a line that is larger than an input method is told, a part around the caret.
    WrapRig large(capture, std::string(100'000, 'y') + "\n");
    large.width = 1600;
    large.focus();
    large.settle();
    large.select({caret(50'000)});
    state = large.view->textInputState();
    TEST_CHECK(state.surroundingText.size() > 200 && state.surroundingText.size() <= 4000);
    TEST_CHECK(state.cursor > 0 && state.cursor < std::ssize(state.surroundingText));
  }

  struct Placed {
    Box* box = nullptr;
    std::uint32_t id = 0;
  };
  Placed add(Rig& rig, std::uint32_t owner, std::uint32_t line, EditorElement::Place place, float width, float height) {
    auto box = std::make_unique<Box>();
    auto* const raw = box.get();
    raw->setFill(colorSpecFromRole(ColorRole::Tertiary));
    const auto id = rig.view->addElement(
        owner, {.line = line, .place = place, .width = width, .height = height, .node = std::move(box)}
    );
    return {.box = raw, .id = id};
  }

  // Folds and elements between lines that are broken themselves.
  void hidesAndMakesRoom(::test::SceneCapture& capture) {
    const std::string words = "    \"" + kWords + "\",\n";
    const std::string source = "one = [\n" + words + words + "]\ntwo = \"" + kWords + "\"\nthree = [\n" + words + "]\n";
    WrapRig rig(capture, source, "a.py");
    rig.focus();
    rig.settle();
    const float high = rig.cellAt(0)->height;
    const auto top = [&](std::uint32_t line) { return rig.view->cellRect(line, 0)->y; };
    const auto whole = rig.rows().rowCount;
    const auto of = [&](std::uint32_t line) {
      return static_cast<std::uint32_t>(std::ranges::count(rig.rows().rows, line, &incant::Row::line));
    };
    const auto first = of(1) + of(2);
    TEST_CHECK(of(1) > 2 && of(4) > 2 && of(6) > 2);
    TEST_NEAR(top(3), top(0) + (static_cast<float>(1 + first) * high), 0.01F);
    const auto id = rig.view->extend({});
    const auto below = add(rig, id, 4, EditorElement::Place::Below, 0, 50);
    const auto beside = add(rig, id, 4, EditorElement::Place::Beside, 30, 0);
    const auto hidden = add(rig, id, 1, EditorElement::Place::Below, 0, 20);
    TEST_CHECK(below.id != 0 && hidden.id != 0);
    auto pixels = rig.settle();
    keep(pixels, "engine-editor-wrap-elements", 1);
    TEST_NEAR(top(2), top(1) + (static_cast<float>(of(1)) * high) + 20, 0.01F);
    TEST_NEAR(top(5), top(4) + (static_cast<float>(of(4)) * high) + 50, 0.01F);
    float x = 0;
    float y = 0;
    Node::absolutePosition(below.box, x, y);
    TEST_NEAR(y, top(5) - 50, 0.01F);
    Node::absolutePosition(beside.box, x, y);
    TEST_NEAR(y, top(5) - 50 - high, 0.01F); // on the last row of its line

    rig.view->fold(); // the list the caret is at
    pixels = rig.settle();
    keep(pixels, "engine-editor-wrap-fold", 1);
    TEST_CHECK(rig.view->lineHidden(1) && rig.view->lineHidden(2) && !hidden.box->parent()->visible());
    TEST_CHECK(rig.rows().rowCount == whole - rig.rows().rows[0].line - first - (rig.view->lineHidden(3) ? 1 : 0));
    const std::uint32_t next = rig.view->lineHidden(3) ? 4 : 3;
    TEST_NEAR(top(next), top(0) + high, 0.01F);
    TEST_NEAR(top(5), top(4) + (static_cast<float>(of(4)) * high) + 50, 0.01F);
    // It stays closed while lines come above it, and with another width.
    rig.text->edit(request::insert("\n\n"));
    rig.settle();
    TEST_CHECK(!rig.view->lineHidden(2) && rig.view->lineHidden(3) && rig.view->lineHidden(4));
    TEST_NEAR(top(7), top(6) + (static_cast<float>(of(6)) * high) + 50, 0.01F);
    rig.width = 250;
    rig.settle();
    TEST_CHECK(rig.view->lineHidden(3) && rig.view->lineHidden(4));
    TEST_NEAR(top(7), top(6) + (static_cast<float>(of(6)) * high) + 50, 0.01F);
    // An edit in it opens it, and a click on its sign.
    rig.key('z', KeyMod::Ctrl, 'z');
    rig.settle();
    TEST_CHECK(rig.view->lineHidden(1));
    rig.view->unfoldAll();
    rig.settle();
    TEST_CHECK(!rig.view->lineHidden(1) && of(1) > 0 && hidden.box->parent()->visible());
    // Lines wrapped or not, the folds stay as they are.
    rig.view->foldAll();
    rig.settle();
    TEST_CHECK(rig.view->lineHidden(1) && rig.view->lineHidden(6));
    rig.view->setWrapped(false);
    rig.settle();
    TEST_CHECK(rig.view->lineHidden(1) && rig.view->lineHidden(6) && rig.rows().layout == 0);
    TEST_NEAR(top(5), top(4) + high + 50, 0.01F);
    rig.view->setWrapped(true);
    rig.settle();
    TEST_CHECK(rig.view->lineHidden(1) && rig.view->lineHidden(6) && rig.rows().layout != 0);
  }

  // A drag by whole lines that ends before hidden ones takes what it takes where lines are whole, and opens nothing
  // more.
  void dragsLinesBesideHiddenOnes(::test::SceneCapture& capture) {
    std::vector<Selection> taken;
    std::vector<bool> closed;
    for (const bool wrapped : {false, true}) {
      WrapRig rig(capture, "before\none = [\n  1,\n  2,\n]\nafter\n", "a.py");
      rig.view->setWrapped(wrapped);
      rig.focus();
      rig.settle();
      rig.select({caret(9)});
      rig.view->fold();
      rig.settle();
      TEST_CHECK(rig.view->lineHidden(2));
      const auto from = *rig.view->cellRect(0, 0);
      const auto to = *rig.view->cellRect(1, 0);
      rig.click(from.x + 1, from.y + 2);
      rig.click(from.x + 1, from.y + 2);
      rig.press(from.x + 1, from.y + 2);
      rig.dispatcher.pointerMotion(to.x + 1, to.y + 2, ++rig.serial);
      rig.settle();
      rig.release(to.x + 1, to.y + 2);
      rig.settle();
      taken.push_back(rig.selections().front());
      closed.push_back(rig.view->lineHidden(2));
    }
    TEST_CHECK(taken[0] == taken[1] && closed[0] == closed[1] && !taken[0].empty());
  }

  // An engine that is busy holds the picture for a moment only, and what it has then is shown.
  void goesOnWithoutAnAnswer(::test::SceneCapture& capture) {
    WrapRig rig(capture, prose(300'000));
    rig.settle();
    const auto pid = incant::Engine::shared(program().value()).value()->pid();
    const auto first = rig.cellAt(0)->y;
    TEST_CHECK(::kill(pid, SIGSTOP) == 0);
    rig.view->scrollTo(0, 20'000);
    (void)rig.frame();
    const bool held = rig.cellAt(0)->y == first;
    Rig::until([&] {
      (void)rig.frame();
      return rig.cellAt(0)->y < first - 19'000;
    });
    TEST_CHECK(::kill(pid, SIGCONT) == 0);
    TEST_CHECK(held);
    rig.settle();
    TEST_CHECK(rig.top() > 1000);

    // Also when it is a layout with other room between the lines that does not come.
    const auto at = rig.rows().rows[20].position;
    const auto stood = rig.cellAt(at)->y;
    const auto id = rig.view->extend({});
    (void)add(rig, id, rig.rowOf(at).line, EditorElement::Place::Below, 0, 20);
    rig.view->scrollTo(0, rig.view->scrollY() + 30);
    (void)rig.content(); // answered after the element's line is known
    TEST_CHECK(::kill(pid, SIGSTOP) == 0);
    Rig::until([&] {
      (void)rig.frame();
      return rig.cellAt(at)->y == stood - 30;
    });
    TEST_CHECK(::kill(pid, SIGCONT) == 0);
    rig.settle();
  }

  // More elements below lines than a layout follows: those have no room and do not cover the text.
  void leavesOutTooManyElements(::test::SceneCapture& capture) {
    std::string text;
    for (int i = 0; i < 1010; ++i) {
      text += kWords + "\n";
    }
    WrapRig rig(capture, text);
    rig.settle();
    const auto id = rig.view->extend({});
    std::vector<Placed> all;
    all.reserve(1003);
    for (std::uint32_t line = 0; line < 1003; ++line) {
      all.push_back(add(rig, id, line, EditorElement::Place::Below, 0, 20));
    }
    rig.settle();
    rig.view->scrollToLine(998);
    rig.settle();
    TEST_CHECK(rig.rows().layout != 0 && rig.view->maxScrollX() == 0);
    TEST_CHECK(all[998].box->parent()->visible() && all[999].box->parent()->visible());
    TEST_CHECK(!all[1000].box->parent()->visible() && !all[1002].box->parent()->visible());
  }

  // What is at the top stays there: through any width and back again, wrapped or not, and through edits elsewhere.
  void keepsItsPlace(::test::SceneCapture& capture) {
    WrapRig rig(capture, prose(60'000));
    rig.settle();
    rig.view->scrollTo(0, 7003);
    rig.settle();
    const auto place = rig.top();
    const auto stands = rig.view->scrollY();
    const auto holds = [&](std::uint32_t position) {
      rig.settle();
      const auto& row = rig.rowOf(rig.top());
      return position >= row.position && position < row.position + std::max<std::size_t>(row.text.size(), 1);
    };
    for (const int width : {390, 310, 200, 500, 760, 350, 400}) {
      rig.width = width;
      TEST_CHECK(holds(place));
    }
    TEST_CHECK(rig.top() == place && rig.view->scrollY() == stands);
    // Many widths with no time between them, as a pane's border is dragged.
    for (int width = 400; width > 150; width -= 7) {
      rig.width = width;
      (void)rig.frame();
    }
    TEST_CHECK(holds(place));
    rig.width = 400;
    TEST_CHECK(holds(place) && rig.view->scrollY() == stands);
    const auto line = rig.rowOf(place).line;
    TEST_CHECK(rig.view->topLine() == line);
    rig.view->setWrapped(false);
    rig.settle();
    TEST_CHECK(rig.view->topLine() == line);
    rig.view->setWrapped(true);
    TEST_CHECK(holds(place));
    rig.view->setTextSize(18);
    TEST_CHECK(holds(place));
    // A line brought to the top starts there, near and far, also when the layout is not there yet.
    for (const std::uint32_t to : {line + 2, 3U, 300U, 0U}) {
      rig.view->scrollToLine(to);
      rig.settle();
      TEST_CHECK(rig.view->topLine() == to && rig.view->cellRect(to, 0)->y >= 0);
    }
    WrapRig fresh(capture, prose(60'000));
    (void)fresh.frame();
    fresh.view->scrollToLine(200); // the layout is on its way
    fresh.settle();
    TEST_CHECK(fresh.view->topLine() == 200);
  }

  // Tab stops, in rows and in whole lines, in those the engine gives because of a fold too.
  void drawsTabs(::test::SceneCapture& capture) {
    std::string source = "one = [\n";
    for (int i = 0; i < 1200; ++i) {
      source += "  1,\n";
    }
    source += "]\n" + std::string("k\tx\ty = ") + kWords + "\n";
    for (const bool wrapped : {true, false}) {
      WrapRig rig(capture, source, "a.py");
      rig.view->setWrapped(wrapped);
      rig.settle();
      rig.view->fold();
      rig.settle();
      const auto cellsTo = [&](std::uint32_t byte, std::source_location caller = std::source_location::current()) {
        const auto from = rig.view->cellRect(1202, 0);
        const auto to = rig.view->cellRect(1202, byte);
        luciole::test::check(from && to, "the tabs are in view", caller);
        return std::lround((to->x - from->x) / from->width);
      };
      TEST_CHECK(cellsTo(2) == 4 && cellsTo(4) == 8);
      rig.view->setTabWidth(8);
      TEST_CHECK(!rig.view->settled());
      const auto pixels = rig.settle();
      keep(pixels, wrapped ? "engine-editor-wrap-tabs" : "engine-editor-whole-tabs", 1);
      TEST_CHECK(cellsTo(2) == 8 && cellsTo(4) == 16);
      rig.view->setTabWidth(8);
      TEST_CHECK(rig.view->settled());
      rig.view->setTabWidth(400);
      rig.settle();
      TEST_CHECK(cellsTo(2) == 16);
      rig.view->setTabWidth(0);
      TEST_CHECK(rig.settle().rgba != pixels.rgba && cellsTo(2) == 4);
    }
    // What is at the top stays there.
    WrapRig rig(capture, "\ta\tb\tc\td\n" + prose(20'000));
    rig.settle();
    rig.view->scrollTo(0, 3000);
    const auto top = rig.top();
    rig.view->setTabWidth(8);
    TEST_CHECK(rig.top() == top);
  }

  // Edits of the whole text and going to a place, which speak of lines and not of rows, do the same as in whole lines.
  void changesWhatIsFolded(::test::SceneCapture& capture) {
    const std::string total = "total = \"" + kWords + "\"  \n";
    const std::string source =
        "one = [\n  total,\n  total,  \n]\n" + total + "two = [\n  total,\n  2,\n]\nprint(total)\n";
    const auto last = static_cast<std::uint32_t>(source.rfind("total"));
    std::vector<std::uint32_t> places;
    for (auto at = source.find("total"); at != std::string::npos; at = source.find("total", at + 1)) {
      places.push_back(static_cast<std::uint32_t>(at));
    }
    std::string laidOut = source;
    laidOut.replace(laidOut.find("  total,\n"), 2, "      ");
    laidOut.insert(laidOut.find("two"), "\n");
    struct Told {
      std::string text;
      std::vector<bool> hidden;
      std::uint32_t caret = 0;
      std::uint32_t line = 0;
      std::size_t places = 0;
      bool operator==(const Told&) const = default;
    };
    const std::vector<std::function<void(Rig&)>> changes{
        [&](Rig& rig) { rig.text->edit(request::changePlaces("total", "a_much_longer_name_than_that", places)); },
        [&](Rig& rig) { rig.text->edit(request::replaceAll(laidOut)); },
        [&](Rig& rig) { rig.text->edit(request::tidy({.lineEnds = true, .textEnd = true})); },
        [&](Rig& rig) { rig.text->reload(laidOut); },
        [&](Rig& rig) { rig.view->goTo(places[1]); },
        [&](Rig& rig) {
          rig.text->edit(request::changePlaces("total", "sum", places));
          rig.text->edit(request::undo());
        },
    };
    for (const auto& change : changes) {
      std::vector<Told> told;
      for (const bool wrapped : {false, true}) {
        WrapRig rig(capture, source, "a.py");
        rig.view->setWrapped(wrapped);
        rig.focus();
        rig.settle();
        rig.view->foldAll();
        rig.settle();
        TEST_CHECK(rig.view->lineHidden(1) && rig.view->lineHidden(6));
        rig.select({caret(last)});
        change(rig);
        rig.settle();
        Told out;
        out.text = rig.content();
        for (std::uint32_t line = 0; line < rig.view->lineCount(); ++line) {
          out.hidden.push_back(rig.view->lineHidden(line));
        }
        out.caret = rig.head();
        out.line = rig.rows().caretLine;
        TEST_CHECK(rig.view->caretRect().has_value());
        rig.view->hooks.usesWanted = [&](const incant::Places& uses) { out.places = uses.places.size(); };
        rig.key(XKB_KEY_F12, KeyMod::Shift);
        rig.settle();
        Rig::until([&] { return out.places > 0; });
        told.push_back(std::move(out));
      }
      TEST_CHECK(told[0] == told[1]);
    }
  }

  // The names offered in a row that goes on are under it, where the name starts, and in view when it starts before it.
  void offersNamesOnRows(::test::SceneCapture& capture) {
    const std::string wide(60, 'w');
    const std::string source = "let twelve_months = 1;\nlet " + wide + " = 2;\nlet all = \"" + kWords + "\"; twe\n";
    WrapRig rig(capture, source, "a.rs");
    rig.focus();
    rig.settle();
    const auto offered = [&](std::uint32_t at) {
      rig.select({caret(at)});
      rig.key(XKB_KEY_space, KeyMod::Ctrl);
      Rig::until([&] { return rig.view->names() != nullptr; });
      const auto pixels = rig.settle();
      const auto caretAt = rig.view->caretRect();
      TEST_CHECK(rig.rowOf(at).goneOn && caretAt && rig.view->names()->visible());
      TEST_CHECK(rig.view->names()->y() >= caretAt->y + caretAt->height);
      keep(pixels, std::format("engine-editor-wrap-names-{}", at), 1);
      return rig.view->names()->x();
    };
    const auto last = static_cast<std::uint32_t>(source.size()) - 1;
    TEST_CHECK(offered(last) == rig.cellAt(last - 3)->x);
    rig.key(XKB_KEY_Return);
    TEST_CHECK(rig.content().ends_with("; twelve_months\n"));
    rig.key(XKB_KEY_End, KeyMod::Ctrl);
    rig.type("\n" + wide.substr(1));
    const auto end = rig.head();
    const float x = offered(end);
    TEST_CHECK(rig.rowOf(end).position > end - 59 && x >= 0 && x + rig.view->names()->width() <= 400);
  }

  // Where even the shortest rows do not fit, the view goes sideways to their ends, as it does for whole lines.
  void goesSidewaysWhereRowsDoNotFit(::test::SceneCapture& capture) {
    WrapRig rig(capture, "abcdefghijklmnopqrstuvwxyz\nshort\n" + prose(4000));
    rig.view->setTextSize(26);
    rig.width = 208;
    rig.focus();
    rig.settle();
    TEST_CHECK(rig.rows().rows[1].position == 10 && rig.view->maxScrollX() > 0 && rig.view->scrollX() == 0);
    const auto inView = [&](const std::optional<LayoutRect>& at) {
      const float right = 208 - Style::scrollbarWidth;
      return at && at->x >= 0 && at->x + at->width <= right && at->y >= 0 && at->y + at->height <= 300;
    };
    // The caret at the end of a full row and of a line, and back at its start.
    TEST_CHECK(!inView(rig.cellAt(9)));
    for (const std::uint32_t at : {9U, 26U, 32U}) {
      rig.view->goTo(0);
      rig.settle();
      TEST_CHECK(rig.view->scrollX() == 0);
      rig.view->goTo(at);
      const auto pixels = rig.settle();
      keep(pixels, std::format("engine-editor-wrap-sideways-{}", at), 1);
      TEST_CHECK(inView(rig.view->caretRect()));
    }
    rig.view->goTo(9);
    rig.settle();
    const auto stood = rig.view->scrollX();
    TEST_CHECK(stood > 0 && stood <= rig.view->maxScrollX());
    // What is typed, and what is being composed, is in view as well.
    rig.key(XKB_KEY_Left);
    rig.type("Z");
    rig.settle();
    TEST_CHECK(inView(rig.view->caretRect()) && rig.view->scrollX() > 0);
    TextInputEdit composing;
    composing.preeditText = "abcdef";
    composing.preeditCursorBegin = 6;
    composing.preeditCursorEnd = 6;
    composing.hasPreedit = true;
    rig.view->textInputApplyEdit(composing);
    rig.settle();
    TEST_CHECK(inView(rig.view->caretRect()));
    rig.view->textInputApplyEdit({});
    rig.settle();
    // Its row moves only for what the rows have no room for.
    composing.preeditText = "a";
    composing.preeditCursorBegin = 1;
    composing.preeditCursorEnd = 1;
    rig.view->textInputApplyEdit(composing);
    rig.settle();
    TEST_CHECK(rig.rows().caretPosition == 9 && rig.cellAt(0)->x == rig.cellAt(10)->x);
    rig.view->textInputApplyEdit({});
    rig.settle();
    // By the wheel, no further than the rows go, and a click there finds its character.
    rig.wheel(150, 100, false, 50);
    rig.settle();
    TEST_CHECK(rig.view->scrollX() == rig.view->maxScrollX() && inView(rig.cellAt(8)));
    rig.clickOn(8);
    TEST_CHECK(rig.head() == 8);
    rig.wheel(150, 100, false, -50);
    rig.settle();
    TEST_CHECK(rig.view->scrollX() == 0);
    // With room again there is nothing sideways, not even while the layout for it is on its way.
    rig.view->goTo(9);
    rig.settle();
    TEST_CHECK(rig.view->scrollX() > 0);
    rig.width = 400;
    (void)rig.frame();
    rig.settle();
    TEST_CHECK(rig.view->scrollX() == 0 && rig.view->maxScrollX() == 0);
    for (const int width : {600, 350, 300}) {
      rig.width = width;
      (void)rig.frame();
      TEST_CHECK(rig.text->laysOut() && rig.view->maxScrollX() == 0);
      rig.settle();
    }
    // Whole lines that were scrolled start at their start once they are broken.
    rig.width = 208;
    rig.view->setWrapped(false);
    rig.settle();
    rig.view->scrollTo(600, 0);
    rig.settle();
    TEST_CHECK(rig.view->scrollX() == 600);
    rig.view->setWrapped(true);
    rig.settle();
    TEST_CHECK(rig.view->scrollX() == 0 && rig.view->maxScrollX() > 0);
    // As far as whole lines of that length.
    const std::string full = "0123456789\n";
    WrapRig broken(capture, full);
    Rig whole(capture, full);
    for (Rig* const one : {static_cast<Rig*>(&broken), &whole}) {
      one->view->setTextSize(26);
      one->width = 208;
      one->settle();
    }
    TEST_CHECK(broken.view->maxScrollX() > 0 && broken.view->maxScrollX() == whole.view->maxScrollX());
  }

  // A jump leads to rows that were not known, and shows the caret's row.
  // A line of more rows than a screen and the rows asked for beside it: its first row comes to the top, and then
  // nothing more is asked for. A line hidden in a fold stands at its header, however many rows that takes.
  void reachesAVeryLongLine(::test::SceneCapture& capture) {
    const std::string words = prose(20'000);
    std::string line = words;
    std::ranges::replace(line, '\n', ' ');
    std::string lines;
    for (int i = 0; i < 40; ++i) {
      lines += "short\n";
    }
    for (const bool folded : {false, true}) {
      std::string source = lines;
      source += folded ? "one = [\"" : "";
      source += line;
      source += folded ? "\",\n  2,\n  3,\n]\n" : "\n";
      source += lines;
      WrapRig rig(capture, source, folded ? "a.py" : "notes.txt");
      rig.settle();
      if (folded) {
        rig.view->foldAll();
        rig.settle();
        TEST_CHECK(rig.view->lineHidden(42));
      }
      TEST_CHECK(rig.view->maxScrollY() > 0);
      rig.view->scrollToLine(folded ? 42 : 40);
      rig.settle();
      const auto first = rig.view->cellRect(40, 0);
      TEST_CHECK(rig.view->topLine() == 40 && first && first->y >= 0 && first->y < first->height);
      const auto frames = rig.framesAsked;
      const auto heard = rig.text->heard(); // of looks as well, which sent() does not count
      for (int i = 0; i < 50; ++i) {
        (void)rig.frame();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      TEST_CHECK(rig.framesAsked == frames && rig.text->heard() == heard);
    }
  }

  // Past the last line, as from the end of the formatted text, when that line has more rows than are asked for.
  void stopsAtAVeryLongLastLine(::test::SceneCapture& capture) {
    std::string line = prose(20'000);
    std::ranges::replace(line, '\n', ' ');
    std::string source;
    for (int i = 0; i < 40; ++i) {
      source += "short\n";
    }
    source += line;
    for (const std::uint32_t goal : {40U, 41U, 1000U}) {
      WrapRig rig(capture, source);
      rig.settle();
      rig.view->scrollToLine(goal);
      rig.settle();
      const auto first = rig.view->cellRect(40, 0);
      TEST_CHECK(rig.view->topLine() == 40 && first && first->y >= 0 && first->y < first->height);
      const auto frames = rig.framesAsked;
      const auto heard = rig.text->heard();
      for (int i = 0; i < 50; ++i) {
        (void)rig.frame();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      TEST_CHECK(rig.framesAsked == frames && rig.text->heard() == heard);
    }
  }

  // A last line without an end that is longer than a read gives: where it ends is not told, so a place by its share is
  // not guessed, and the line's start is shown. With an end after it, the share is found.
  void guessesNoEndOfAVeryLongLastLine(::test::SceneCapture& capture) {
    std::string line = prose(30'000);
    std::ranges::replace(line, '\n', ' ');
    std::string before;
    for (int i = 0; i < 40; ++i) {
      before += "short\n";
    }
    for (const bool ended : {false, true}) {
      WrapRig rig(capture, before + line + (ended ? "\n" : ""));
      rig.settle();
      luciole::LinePlace half(40);
      half.part = 0.5;
      rig.view->scrollToLine(half);
      rig.settle();
      for (int i = 0; i < 50; ++i) {
        (void)rig.frame();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      rig.settle();
      const auto top = rig.view->topLine();
      TEST_CHECK(top.line == 40);
      const auto start = static_cast<std::uint32_t>(before.size());
      if (ended) {
        // Inside the line, about halfway.
        TEST_CHECK(top.position && *top.position > start + 14'000 && *top.position <= start + 15'100);
      } else {
        TEST_CHECK(!top.position); // its start
      }
    }
  }

  void goesFar(::test::SceneCapture& capture) {
    WrapRig rig(capture, prose(300'000));
    rig.focus();
    rig.settle();
    for (const std::uint32_t to : {150'000U, 299'000U, 10U, 149'990U}) {
      rig.view->goTo(to);
      rig.settle();
      const auto at = rig.view->caretRect();
      TEST_CHECK(rig.head() == to && at && at->y >= 0 && at->y + at->height <= 300);
      TEST_CHECK(at->y == rig.cellAt(to)->y && at->x == rig.cellAt(to)->x);
    }
    // The middle may be at half a pixel, which another width keeps as well.
    rig.height = (21 * static_cast<int>(rig.view->caretRect()->height)) + 1;
    rig.settle();
    rig.view->goTo(200'000);
    rig.settle();
    const auto at = rig.view->scrollY();
    TEST_CHECK(at != std::round(at));
    for (const int width : {300, 400}) {
      rig.width = width;
      rig.settle();
    }
    TEST_CHECK(rig.view->scrollY() == at);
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
  if (const Rig rig(*capture, "a"); !rig.view->mayWrap()) {
    std::println("skipped, as this engine breaks no lines");
    return 77;
  }
  breaksAtTheWidth(*capture);
  pointsAndPlaces(*capture);
  movesByRows(*capture);
  selectsOverRows(*capture);
  dragsWordsAndLines(*capture);
  takesTheLastCharacterOfARow(*capture);
  marksRows(*capture);
  drawsEveryScript(*capture);
  agreesOnCharacters(*capture);
  drawsMarksWithTheirCharacter(*capture);
  framesOverRows(*capture);
  composesOnRows(*capture);
  pressesBesideWhatIsComposed(*capture);
  hidesAndMakesRoom(*capture);
  dragsLinesBesideHiddenOnes(*capture);
  leavesOutTooManyElements(*capture);
  goesOnWithoutAnAnswer(*capture);
  keepsItsPlace(*capture);
  goesFar(*capture);
  reachesAVeryLongLine(*capture);
  stopsAtAVeryLongLastLine(*capture);
  guessesNoEndOfAVeryLongLastLine(*capture);
  goesSidewaysWhereRowsDoNotFit(*capture);
  drawsTabs(*capture);
  changesWhatIsFolded(*capture);
  offersNamesOnRows(*capture);
  return 0;
}
