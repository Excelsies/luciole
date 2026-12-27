#include "core/input/key_modifiers.h"
#include "core/input/key_symbols.h"
#include "engine_editor_rig.h"
#include "ui/palette.h"

#include <algorithm>
#include <cstdlib>
#include <format>
#include <linux/input-event-codes.h>
#include <random>
#include <string>
#include <vector>

// What can be folded, what a closed fold hides, and what keeps it closed.
using luciole::test::engine::caret;
using luciole::test::engine::keep;
using luciole::test::engine::pixelsOf;
using luciole::test::engine::program;
using luciole::test::engine::Rig;
using luciole::test::engine::Selection;
using luciole::test::tiles::Pixel;
namespace request = luciole::incant::request;
namespace incant = luciole::incant;

namespace {
  constexpr auto kCtrlShift = KeyMod::Ctrl | KeyMod::Shift;
  constexpr std::string_view kSource = "int one() {\n"    // 0
                                       "  int a = 1;\n"   // 1
                                       "  if (a) {\n"     // 2
                                       "    a = 2;\n"     // 3
                                       "    a = 3;\n"     // 4
                                       "  }\n"            // 5
                                       "  return a;\n"    // 6
                                       "}\n"              // 7
                                       "int two() {\n"    // 8
                                       "  return 2;\n"    // 9
                                       "}\n"              // 10
                                       "int three = 3;\n" // 11
      ;

  Pixel pixelOf(const Color& color) {
    const auto part = [](float value) { return static_cast<std::uint8_t>(std::lround(value * 255)); };
    return {part(color.r), part(color.g), part(color.b)};
  }

  // The lines that have a place, up to `count`.
  std::vector<std::uint32_t> shown(const Rig& rig) {
    std::vector<std::uint32_t> out;
    for (std::uint32_t line = 0; line < rig.view->lineCount(); ++line) {
      if (!rig.view->lineHidden(line)) {
        out.push_back(line);
      }
    }
    return out;
  }
  using Lines = std::vector<std::uint32_t>;

  std::uint32_t at(Rig& rig, std::uint32_t line, std::uint32_t byte) {
    const auto& known = rig.text->rows().rows;
    const auto row = std::ranges::lower_bound(known, line, {}, &incant::Row::line);
    if (row != known.end() && row->line == line && !row->goneOn) {
      return row->position + byte;
    }
    // Rows of broken lines leave out the hidden ones.
    const auto content = rig.content();
    std::size_t start = 0;
    for (std::uint32_t i = 0; i < line; ++i) {
      start = content.find('\n', start) + 1;
    }
    return static_cast<std::uint32_t>(start) + byte;
  }

  // A place on the sign beside a line.
  std::pair<float, float> signOf(Rig& rig, std::uint32_t line) {
    const auto [x, y] = rig.placeOf(line, 0);
    return {x - 8 - (rig.view->cellRect(line, 0)->width * 0.8F), y};
  }

  void toggle(Rig& rig, std::uint32_t line) {
    const auto [x, y] = signOf(rig, line);
    rig.click(x, y);
    rig.settle();
  }

  // What is at the top of the view stays there when lines above it are hidden and shown.
  void keepsTheTop(::test::SceneCapture& capture) {
    std::string source = "void a() {\n";
    for (int i = 0; i < 30; ++i) {
      source += "  work();\n";
    }
    source += "}\n";
    for (int i = 0; i < 100; ++i) {
      source += std::format("int value{};\n", i);
    }
    Rig rig(capture, source, "a.cpp");
    rig.settle();
    rig.view->goTo(static_cast<std::uint32_t>(source.find("value40")));
    rig.settle();
    const auto line = rig.text->rows().caretLine;
    const auto place = rig.view->cellRect(line, 0)->y;
    TEST_CHECK(rig.view->scrollY() > 0);
    rig.view->foldAll();
    rig.settle();
    TEST_CHECK(rig.view->lineHidden(20) && std::abs(rig.view->cellRect(line, 0)->y - place) < 1);
    rig.view->unfoldAll();
    rig.settle();
    TEST_CHECK(!rig.view->lineHidden(20) && std::abs(rig.view->cellRect(line, 0)->y - place) < 1);
  }

  // Under the last line, a press is one at its end and not on what is beside it or behind it.
  void leavesFoldsAboveAPress(::test::SceneCapture& capture) {
    Rig rig(capture, "def two():\n  a = 1\n  return a", "a.py");
    rig.settle();
    rig.view->foldAll();
    rig.settle();
    TEST_CHECK((shown(rig) == Lines{0}));
    const auto cell = *rig.view->cellRect(0, 0);
    rig.click(cell.x + (cell.width * 11.5F), cell.y + (cell.height * 3));
    rig.settle();
    TEST_CHECK((shown(rig) == Lines{0}) && rig.selections() == std::vector{caret(10)});
    rig.click(cell.x + (cell.width * 11.5F), cell.y + 2);
    rig.settle();
    TEST_CHECK((shown(rig) == Lines{0, 1, 2}));
  }

  void foldsBesideTheNumbers(::test::SceneCapture& capture) {
    Rig rig(capture, kSource, "a.cpp");
    const auto rest = rig.settle();
    const auto [x, y] = signOf(rig, 0);
    rig.dispatcher.pointerMotion(x, y, ++rig.serial);
    const auto over = rig.settle();
    const auto sign = [&](const ::test::GlPixels& pixels, std::uint32_t line) {
      const auto cell = *rig.view->cellRect(line, 0);
      const auto back = pixels.at(static_cast<int>(x), rig.height - 2);
      const LayoutRect room{.x = cell.x - 8 - cell.width, .y = cell.y, .width = cell.width, .height = cell.height};
      const Pixel behind{back[0], back[1], back[2]};
      return static_cast<std::size_t>(room.width * room.height) - pixelsOf(pixels, room, 1, behind, 30);
    };
    // Signs are there only while the pointer is over the numbers.
    TEST_CHECK(sign(rest, 0) < 3 && sign(over, 0) > 8 && sign(over, 2) > 8 && sign(over, 1) < 3);
    const auto cell = *rig.view->cellRect(0, 0);
    toggle(rig, 0);
    TEST_CHECK((shown(rig) == Lines{0, 7, 8, 9, 10, 11, 12}));
    TEST_CHECK(std::abs(rig.view->cellRect(7, 0)->y - cell.y - cell.height) < 0.1F && !rig.view->cellRect(3, 0));
    // What is hidden stays marked without the pointer.
    rig.dispatcher.pointerMotion(200, 200, ++rig.serial);
    const auto closed = rig.settle();
    keep(over, "engine-folds-open", 1);
    keep(closed, "engine-folds-closed", 1);
    TEST_CHECK(sign(closed, 0) > 8 && sign(closed, 8) < 3);
    const LayoutRect after{
        .x = cell.x + (cell.width * 11), .y = cell.y, .width = cell.width * 3, .height = cell.height
    };
    TEST_CHECK(
        pixelsOf(closed, after, 1, pixelOf(colorForRole(ColorRole::SurfaceContainerLow)), 30)
        < static_cast<std::size_t>(after.width * after.height) - 4
    );
    // A press on the line below is one there, and one on the dots shows the lines again.
    rig.clickAt(7, 0);
    TEST_CHECK(rig.selections() == std::vector{caret(at(rig, 7, 0))});
    rig.click(cell.x + (cell.width * 12.5F), cell.y + 2);
    rig.settle();
    TEST_CHECK(shown(rig).size() == 13);
    // Where no dots were drawn yet, it is one past the end of the line.
    const auto other = *rig.view->cellRect(8, 0);
    rig.view->foldAll();
    rig.click(other.x + (other.width * 12.5F), other.y + 2);
    rig.settle();
    TEST_CHECK((shown(rig) == Lines{0, 7, 8, 10, 11, 12}) && rig.selections() == std::vector{caret(at(rig, 8, 11))});
    rig.view->unfoldAll();
    rig.settle();
    // Beside a line where nothing starts, a press puts the caret there.
    toggle(rig, 11);
    TEST_CHECK(shown(rig).size() == 13 && rig.selections() == std::vector{caret(at(rig, 11, 0))});
    // After an edit the engine is asked again only once the pointer is over the numbers.
    rig.dispatcher.pointerMotion(200, 200, ++rig.serial);
    rig.text->edit(request::insert("x"));
    rig.settle();
    rig.dispatcher.pointerMotion(210, 200, ++rig.serial);
    TEST_CHECK(rig.view->settled());
    rig.dispatcher.pointerMotion(x, y, ++rig.serial);
    TEST_CHECK(!rig.view->settled());
    rig.settle();
  }

  void foldsByCommand(::test::SceneCapture& capture) {
    Rig rig(capture, kSource, "a.cpp");
    rig.settle();
    rig.focus();
    rig.select({caret(at(rig, 3, 5))});
    rig.key(XKB_KEY_braceleft, kCtrlShift);
    TEST_CHECK(rig.selections() == std::vector{caret(at(rig, 2, 10))}); // at the end of the line that stays
    TEST_CHECK((shown(rig) == Lines{0, 1, 2, 5, 6, 7, 8, 9, 10, 11, 12}));
    rig.key(XKB_KEY_bracketleft, kCtrlShift);
    rig.settle();
    TEST_CHECK((shown(rig) == Lines{0, 7, 8, 9, 10, 11, 12}) && rig.text->rows().caretLine == 0);
    // Without Shift as well, for a keyboard that has the brackets on another level.
    rig.key(XKB_KEY_bracketright, KeyMod::Ctrl);
    rig.settle();
    TEST_CHECK((shown(rig) == Lines{0, 1, 2, 5, 6, 7, 8, 9, 10, 11, 12}));
    rig.key(XKB_KEY_bracketleft, KeyMod::Ctrl);
    rig.settle();
    TEST_CHECK((shown(rig) == Lines{0, 7, 8, 9, 10, 11, 12}));
    // Of two inside each other the inner one stays as it was.
    rig.key(XKB_KEY_braceright, kCtrlShift);
    rig.settle();
    TEST_CHECK((shown(rig) == Lines{0, 1, 2, 5, 6, 7, 8, 9, 10, 11, 12}));
    rig.view->unfoldAll();
    rig.settle();
    TEST_CHECK(shown(rig).size() == 13);
    rig.view->foldAll();
    rig.settle();
    rig.view->foldAll(); // finds nothing more to do
    rig.settle();
    std::optional<std::size_t> marks;
    rig.text->ask(request::marks(1), [&](const incant::Reply& reply) {
      marks = std::get<incant::Marks>(reply).marks.size();
    });
    Rig::until([&] { return marks.has_value(); });
    TEST_CHECK(marks == 6); // two for each fold
    TEST_CHECK((shown(rig) == Lines{0, 7, 8, 10, 11, 12}));
    rig.key(XKB_KEY_bracketright, kCtrlShift);
    rig.settle();
    TEST_CHECK((shown(rig) == Lines{0, 1, 2, 5, 6, 7, 8, 10, 11, 12}));
    TEST_CHECK(rig.content() == kSource); // none of it is an edit
    // What can be folded is asked for again when an edit comes before the answer.
    rig.view->unfoldAll();
    rig.settle();
    rig.select({caret(0)});
    rig.text->edit(request::insert("\n"));
    rig.settle();
    rig.view->foldAll();
    rig.text->edit(request::insert("\n"));
    rig.settle();
    TEST_CHECK((shown(rig) == Lines{0, 1, 2, 9, 10, 12, 13, 14}));
  }

  void keysPassHiddenLines(::test::SceneCapture& capture) {
    Rig rig(capture, kSource, "a.cpp");
    rig.settle();
    rig.focus();
    toggle(rig, 0);
    rig.select({caret(at(rig, 0, 1))});
    // The key after it waits for the line it leads to.
    rig.key(XKB_KEY_Down);
    rig.key(XKB_KEY_Down);
    rig.type("x");
    TEST_CHECK(rig.selections() == std::vector{caret(at(rig, 8, 2))});
    TEST_CHECK(rig.content().contains("}\nixnt two"));
    rig.key(XKB_KEY_Up);
    rig.key(XKB_KEY_Up, KeyMod::Shift);
    TEST_CHECK((rig.selections() == std::vector<Selection>{{.anchor = at(rig, 7, 1), .head = at(rig, 0, 2)}}));
    rig.key(XKB_KEY_Next);
    rig.settle();
    TEST_CHECK(rig.text->rows().caretLine == 12);
    rig.key(XKB_KEY_Prior);
    rig.settle();
    TEST_CHECK(rig.text->rows().caretLine == 0 && rig.view->lineHidden(3));
    // To go on into the hidden lines shows them.
    rig.key(XKB_KEY_End);
    rig.key(XKB_KEY_Right);
    rig.settle();
    TEST_CHECK(rig.text->rows().caretLine == 1 && shown(rig).size() == 13);
  }

  // The last lines of a text can be hidden as well.
  void endsHidden(::test::SceneCapture& capture) {
    Rig rig(capture, "a:\n  b: 1\n  c: 2", "a.yaml");
    rig.settle();
    rig.focus();
    rig.view->foldAll();
    rig.settle();
    TEST_CHECK((shown(rig) == Lines{0}));
    rig.click(200, 250);
    TEST_CHECK(rig.selections() == std::vector{caret(2)});
    rig.key(XKB_KEY_Down);
    TEST_CHECK(rig.selections() == std::vector{caret(2)} && (shown(rig) == Lines{0}));
  }

  void opensForTheCaret(::test::SceneCapture& capture) {
    Rig rig(capture, kSource, "a.cpp");
    rig.settle();
    rig.view->foldAll();
    rig.settle();
    rig.view->goTo(at(rig, 0, 0) + 40); // in line 3, which two folds hide
    rig.settle();
    TEST_CHECK(rig.text->rows().caretLine == 3);
    TEST_CHECK((shown(rig) == Lines{0, 1, 2, 3, 4, 5, 6, 7, 8, 10, 11, 12}));
    TEST_CHECK(rig.view->caretRect().has_value());
  }

  // Whatever way the caret goes into hidden lines, they are shown.
  void opensForEveryWay(::test::SceneCapture& capture) {
    using incant::Direction;
    using incant::MoveUnit;
    const auto move = [](Direction to, MoveUnit unit, bool extend = false) {
      return request::move(to, unit, 1, extend);
    };
    struct Way {
      std::string_view name;
      Selection from;
      incant::Request request;
      std::uint32_t line; // where it leads
      std::uint8_t needs = 0;
    };
    constexpr std::uint32_t kEnd = 11; // of the first line, with the hidden ones after it
    const auto after = static_cast<std::uint32_t>(kSource.find("}\nint two"));
    const std::vector<Way> ways{
        {.name = "right", .from = caret(kEnd), .request = move(Direction::Forward, MoveUnit::Character), .line = 1},
        {.name = "right, selecting",
         .from = caret(kEnd),
         .request = move(Direction::Forward, MoveUnit::Character, true),
         .line = 1},
        {.name = "left", .from = caret(after), .request = move(Direction::Backward, MoveUnit::Character), .line = 6},
        {.name = "word right", .from = caret(kEnd), .request = move(Direction::Forward, MoveUnit::Word), .line = 1},
        {.name = "word left", .from = caret(after), .request = move(Direction::Backward, MoveUnit::Word), .line = 6},
        {.name = "go", .from = caret(0), .request = request::go(3, 2), .line = 3, .needs = request::kGo},
        {.name = "occurrence",
         .from = {.anchor = 0, .head = 3},
         .request = request::occurrence(),
         .line = 1,
         .needs = request::kOccurrence},
        {.name = "select", .from = caret(0), .request = request::select({caret(0), caret(40)}), .line = 3},
        {.name = "select from there",
         .from = caret(0),
         .request = request::select({{.anchor = 40, .head = 0}}),
         .line = 0},
        {.name = "word", .from = caret(0), .request = request::pick(40, incant::PickUnit::Word, false), .line = 3},
        {.name = "line", .from = caret(0), .request = request::pick(40, incant::PickUnit::Line, false), .line = 4},
        {.name = "one more", .from = caret(0), .request = request::pick(40, incant::PickUnit::Cursor, true), .line = 3},
    };
    for (const auto& way : ways) {
      Rig rig(capture, kSource, "a.cpp");
      rig.settle();
      if (way.needs != 0 && !rig.text->offers(way.needs)) {
        continue;
      }
      rig.view->foldAll();
      rig.settle();
      rig.select({way.from});
      TEST_CHECK(rig.view->lineHidden(1) && rig.view->lineHidden(6));
      rig.text->move(way.request);
      rig.settle();
      const auto shows = rig.view->caretRect();
      const bool right = !rig.view->lineHidden(1)
          && !rig.view->lineHidden(way.line)
          && rig.text->rows().caretLine == way.line
          && shows
          && shows->y >= 0
          && shows->y == rig.view->cellRect(way.line, 0)->y;
      if (!right) {
        std::println(stderr, "wrong: {}", way.name);
      }
      TEST_CHECK(right);
    }
    // To the end of a text whose end is hidden, and all of a text whose folds stay.
    Rig ends(capture, "a:\n  b: 1\n  c: 2", "a.yaml");
    ends.settle();
    ends.view->foldAll();
    ends.settle();
    TEST_CHECK(ends.view->lineHidden(2));
    ends.text->move(move(Direction::Forward, MoveUnit::Document));
    ends.settle();
    TEST_CHECK(!ends.view->lineHidden(2) && ends.text->rows().caretLine == 2 && ends.view->caretRect().has_value());
    Rig all(capture, kSource, "a.cpp");
    all.settle();
    all.view->foldAll();
    all.settle();
    all.text->move(request::pick(40, incant::PickUnit::Document, false));
    all.settle();
    TEST_CHECK(all.view->lineHidden(1) && all.text->rows().caretLine == 12);
  }

  void staysOnItsTextThroughEdits(::test::SceneCapture& capture) {
    Rig rig(capture, kSource, "a.cpp");
    rig.settle();
    rig.focus();
    toggle(rig, 2);
    toggle(rig, 8);
    rig.select({caret(0)});
    const auto before = rig.settle();
    rig.text->edit(request::insert("\n\n"));
    keepsPicture(rig, before);
    rig.settle();
    TEST_CHECK((shown(rig) == Lines{0, 1, 2, 3, 4, 7, 8, 9, 10, 12, 13, 14}));
    // Typing in the line that stays keeps the rest hidden.
    rig.select({caret(at(rig, 4, 4))});
    rig.type("(");
    rig.settle();
    TEST_CHECK(rig.view->lineHidden(5) && rig.view->lineHidden(6));
    rig.key('z', KeyMod::Ctrl, 'z');
    rig.settle();
    // A line put between the two shows what was hidden.
    rig.key(XKB_KEY_End);
    rig.key(XKB_KEY_Return);
    rig.settle();
    TEST_CHECK((shown(rig) == Lines{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 14, 15}));
    // Also when the caret in view is elsewhere.
    toggle(rig, 4);
    TEST_CHECK(rig.view->lineHidden(5) && rig.view->lineHidden(7));
    const auto end = at(rig, 4, 0) + static_cast<std::uint32_t>(rig.text->rows().rows[4].text.size());
    rig.select({caret(end), caret(0)});
    TEST_CHECK(rig.text->rows().caretLine == 0);
    rig.text->edit(request::insert("\n"));
    rig.settle();
    TEST_CHECK(!rig.view->lineHidden(6) && !rig.view->lineHidden(7) && !rig.view->lineHidden(9));
    rig.text->edit(request::undo());
    rig.settle();
    // So does a change of the hidden text itself.
    rig.select({caret(0)});
    const auto place = static_cast<std::uint32_t>(rig.content().find("return 2;"));
    rig.text->move(request::select({{.anchor = place, .head = place + 9}, caret(0)}));
    rig.text->edit(request::insert("\n"));
    rig.settle();
    TEST_CHECK(shown(rig).size() == rig.view->lineCount());
    // What can be folded is looked for anew after an edit.
    toggle(rig, 3);
    TEST_CHECK(rig.view->lineHidden(4) && !rig.view->lineHidden(3));
  }

  // Lines so far below hidden ones that the engine's window ends before them.
  void showsLinesFarBelow(::test::SceneCapture& capture) {
    std::string source = "void a() {\n";
    for (int i = 0; i < 3000; ++i) {
      source += "  work(1);\n";
    }
    source += "}\nint after = 1;\nvoid b() {\n";
    for (int i = 0; i < 3000; ++i) {
      source += "  work(2);\n";
    }
    source += "}\nint last = 2;\n";
    Rig rig(capture, source, "a.cpp");
    rig.settle();
    rig.focus();
    rig.view->foldAll();
    auto pixels = rig.settle();
    TEST_CHECK((shown(rig) == Lines{0, 3001, 3002, 3003, 6004, 6005, 6006}));
    TEST_CHECK(rig.view->maxScrollY() == 0);
    const auto ink = [&](std::uint32_t line) {
      const auto cell = *rig.view->cellRect(line, 0);
      const LayoutRect word{.x = cell.x, .y = cell.y, .width = cell.width * 8, .height = cell.height};
      return static_cast<std::size_t>(word.width * word.height)
          - pixelsOf(pixels, word, 1, pixelOf(colorForRole(ColorRole::SurfaceContainerLow)), 30);
    };
    TEST_CHECK(ink(3002) > 40 && ink(6005) > 40);
    // They take the caret, what is typed, and marks.
    rig.clickAt(6005, 4);
    const auto start = static_cast<std::uint32_t>(source.find("int last"));
    TEST_CHECK(rig.selections() == std::vector{caret(start + 4)});
    pixels = rig.settle();
    rig.text->edit(request::insert("xy"));
    keepsPicture(rig, pixels);
    pixels = rig.settle();
    TEST_CHECK(rig.content().find("int xylast") == start && ink(6005) > 40);
    const auto width = rig.view->cellRect(6005, 0)->width;
    TEST_NEAR(rig.view->cellRect(6005, 15)->x - rig.view->cellRect(6005, 0)->x, 15 * width, 0.1F);
    TEST_CHECK(rig.view->caretRect()->y == rig.view->cellRect(6005, 6)->y);
    const auto extension = rig.view->extend({});
    TEST_CHECK(rig.view->setLineMarks(
        extension, rig.text->revision(), {{.first = 6005, .count = 1, .kind = EditorMarkKind::Error}}
    ));
    Rig::until([&] {
      pixels = rig.frame();
      const LayoutRect bar{.x = 0, .y = rig.view->cellRect(6005, 0)->y + 2, .width = 3, .height = 8};
      return pixelsOf(pixels, bar, 1, pixelOf(colorForRole(ColorRole::Error))) >= 20;
    });
    // What another program wrote to the file is shown there as well.
    const auto saved = rig.content();
    rig.text->saved(rig.text->revision());
    Rig::until([&] { return !rig.text->modified(); });
    auto other = saved;
    other.replace(other.find("int xylast = 2"), 14, "              ");
    rig.text->reload(other);
    pixels = rig.settle();
    TEST_CHECK(
        rig.view->lineHidden(2000)
        && ink(6005) < 20 // the caret
        && ink(3002) > 40
    );
    rig.text->edit(request::undo());
    pixels = rig.settle();
    TEST_CHECK(ink(6005) > 40);
    // Enter there moves only what is below.
    rig.clickAt(6005, 0);
    rig.key(XKB_KEY_Home);
    rig.key(XKB_KEY_Return);
    rig.settle();
    TEST_CHECK((shown(rig) == Lines{0, 3001, 3002, 3003, 6004, 6005, 6006, 6007}));
    rig.key(XKB_KEY_Up);
    rig.key(XKB_KEY_Up);
    rig.key(XKB_KEY_Up);
    rig.settle();
    TEST_CHECK(rig.text->rows().caretLine == 3003);
    rig.view->unfoldAll();
    rig.settle();
    TEST_CHECK(shown(rig).size() == rig.view->lineCount() && rig.view->caretRect().has_value());
  }

  // Room under lines and hidden lines in one view.
  void hidesWhatIsUnderHiddenLines(::test::SceneCapture& capture) {
    Rig rig(capture, kSource, "a.cpp");
    rig.settle();
    const auto extension = rig.view->extend({});
    const auto add = [&](std::uint32_t line) {
      auto node = std::make_unique<Node>();
      auto* const raw = node.get();
      TEST_CHECK(rig.view->addElement(extension, {.line = line, .height = 30, .node = std::move(node)}) != 0);
      return raw;
    };
    auto* const kept = add(0);
    auto* const gone = add(4);
    rig.settle();
    TEST_CHECK(kept->parent()->visible() && gone->parent()->visible());
    toggle(rig, 0);
    const auto cell = *rig.view->cellRect(0, 0);
    TEST_CHECK(kept->parent()->visible() && !gone->parent()->visible());
    TEST_CHECK(std::abs(rig.view->cellRect(7, 0)->y - cell.y - cell.height - 30) < 0.1F);
  }

  // A press with Alt adds a caret.
  void clicks(Rig& rig, std::initializer_list<std::pair<std::uint32_t, std::uint32_t>> places) {
    for (const auto& [line, byte] : places) {
      rig.clickAt(line, byte);
      rig.held = KeyMod::Alt;
    }
    rig.held = 0;
    rig.settle();
  }

  // Carets and selections in lines that are being hidden go to the line that stays, and the others stay.
  void movesCaretsOut(::test::SceneCapture& capture) {
    const std::vector<std::pair<std::uint32_t, std::string_view>> keys{
        {XKB_KEY_BackSpace, "int one() \n  int a"},
        {XKB_KEY_Return, "int one() {\n"},
        {XKB_KEY_Delete, "int one() {  int a"}
    };
    for (const auto& [key, expected] : keys) {
      Rig rig(capture, kSource, "a.cpp");
      rig.settle();
      rig.focus();
      clicks(rig, {{1, 6}, {3, 4}, {11, 4}});
      TEST_CHECK(rig.selections().size() == 3);
      toggle(rig, 0);
      TEST_CHECK((rig.selections() == std::vector{caret(11), caret(at(rig, 11, 4))}));
      TEST_CHECK(rig.text->rows().caretLine == 11 && rig.view->lineHidden(1));
      rig.key(key);
      rig.settle();
      TEST_CHECK(rig.content().starts_with(expected));
      TEST_CHECK(key == XKB_KEY_BackSpace ? rig.view->lineHidden(1) : !rig.view->lineHidden(1));
    }
    Rig rig(capture, kSource, "a.cpp");
    rig.settle();
    rig.focus();
    // One that only ends there, one inside, one over all of them, and the caret in view stays the last one.
    rig.select({{.anchor = at(rig, 6, 2), .head = at(rig, 6, 8)}, caret(at(rig, 11, 0))});
    toggle(rig, 0);
    TEST_CHECK((rig.selections() == std::vector{caret(11), caret(at(rig, 11, 0))}));
    rig.type("Z");
    TEST_CHECK(rig.content().starts_with("int one() {Z\n  int a = 1;"));
    rig.view->unfoldAll();
    rig.settle();
    rig.select({caret(at(rig, 11, 0)), {.anchor = at(rig, 0, 3), .head = at(rig, 4, 0)}});
    toggle(rig, 0);
    TEST_CHECK((rig.selections() == std::vector{caret(12), caret(at(rig, 11, 0))}));
    TEST_CHECK(rig.text->rows().caretLine == 0);
    rig.view->unfoldAll();
    rig.settle();
    const std::vector<Selection> over{{.anchor = 2, .head = at(rig, 9, 0)}};
    rig.select(over);
    toggle(rig, 0);
    TEST_CHECK(rig.selections() == over && rig.view->lineHidden(3));
  }

  // Undone at several carets, moved by a key or put there by the application: no caret stays in hidden lines.
  void opensForEveryCaret(::test::SceneCapture& capture) {
    Rig rig(capture, kSource, "a.cpp");
    rig.settle();
    rig.focus();
    clicks(rig, {{1, 6}, {11, 4}});
    rig.type("p");
    rig.settle();
    rig.key(XKB_KEY_Escape);
    rig.clickAt(8, 0);
    toggle(rig, 0);
    TEST_CHECK(rig.view->lineHidden(1));
    rig.key('z', KeyMod::Ctrl, 'z');
    rig.settle();
    TEST_CHECK(shown(rig).size() == 13 && rig.selections().size() == 2);
    toggle(rig, 0);
    rig.select({caret(at(rig, 0, 11)), caret(at(rig, 11, 0))});
    rig.key(XKB_KEY_Right);
    rig.settle();
    TEST_CHECK(shown(rig).size() == 13);
    toggle(rig, 0);
    toggle(rig, 8);
    const auto inside = static_cast<std::uint32_t>(kSource.find("a = 2"));
    rig.select({{.anchor = 0, .head = inside}, caret(at(rig, 11, 0))});
    rig.settle();
    TEST_CHECK((shown(rig) == Lines{0, 1, 2, 3, 4, 5, 6, 7, 8, 10, 11, 12}));
  }

  // Taking away a line break beside hidden lines shows them, for every caret at once.
  void opensForWhatIsJoined(::test::SceneCapture& capture) {
    constexpr std::string_view kText = "import a\nimport b\nimport c\nx = 1\n\ndef f():\n    a\n    b\ny = 2\n";
    const auto folded = [&](Rig& rig) {
      rig.settle();
      rig.focus();
      rig.view->foldAll();
      rig.settle();
      TEST_CHECK((shown(rig) == Lines{0, 3, 4, 5, 8, 9}));
    };
    Rig back(capture, kText, "a.py");
    folded(back);
    back.select({caret(at(back, 3, 0)), caret(at(back, 8, 0))});
    TEST_CHECK(back.view->lineHidden(1) && back.view->lineHidden(6));
    back.key(XKB_KEY_BackSpace);
    back.settle();
    TEST_CHECK(back.content().contains("import cx = 1\n") && back.content().contains("    by = 2\n"));
    TEST_CHECK(shown(back).size() == back.view->lineCount());
    Rig forward(capture, kText, "a.py");
    folded(forward);
    forward.select({caret(at(forward, 0, 8)), caret(at(forward, 5, 8))});
    forward.key(XKB_KEY_Delete);
    forward.settle();
    TEST_CHECK(forward.content().contains("import aimport b\n") && shown(forward).size() == forward.view->lineCount());
    // Text beside them that joins nothing leaves them hidden.
    Rig beside(capture, kText, "a.py");
    folded(beside);
    beside.select({caret(at(beside, 0, 8)), caret(at(beside, 3, 0)), caret(at(beside, 8, 0))});
    beside.type("q");
    beside.settle();
    TEST_CHECK((shown(beside) == Lines{0, 3, 4, 5, 8, 9}));
  }

  // Lines at the end of a text have no line break after them.
  void seesTextPutAtTheEnd(::test::SceneCapture& capture) {
    for (const std::string_view put : {"9", "9\nd: 1", "\nd: 1"}) {
      Rig rig(capture, "a:\n  b: 1\n  c: 2", "a.yaml");
      rig.settle();
      rig.focus();
      rig.view->foldAll();
      rig.settle();
      TEST_CHECK((shown(rig) == Lines{0}));
      // As an application does that edits the text itself: before the view knows of the caret.
      rig.text->move(request::select({caret(17), caret(0)}));
      rig.text->move(request::select({caret(0)}));
      rig.text->edit(request::insert("z"));
      rig.settle();
      TEST_CHECK(rig.view->lineHidden(1));
      rig.text->move(request::select({caret(18)}));
      rig.text->edit(request::insert(put));
      rig.text->move(request::select({caret(0)}));
      rig.settle();
      TEST_CHECK(rig.view->lineHidden(1) == put.starts_with('\n'));
    }
  }

  // A line too long to be given whole is hidden to its end.
  void hidesAllOfALongLine(::test::SceneCapture& capture) {
    Rig rig(capture, "a:\n  b: " + std::string(100'000, 'x'), "a.yaml");
    rig.settle();
    rig.focus();
    rig.view->goTo(90'000);
    rig.settle();
    rig.view->foldAll();
    rig.settle();
    TEST_CHECK(rig.selections() == std::vector{caret(2)} && rig.view->lineHidden(1));
    rig.view->goTo(90'000);
    rig.settle();
    TEST_CHECK(rig.selections() == std::vector{caret(90'000)} && !rig.view->lineHidden(1));
    rig.view->foldAll();
    rig.settle();
    rig.text->move(request::select({caret(100'008), caret(0)}));
    rig.text->edit(request::insert("y"));
    rig.settle();
    TEST_CHECK(!rig.view->lineHidden(1));
  }

  // Lines go to other numbers without a change of the text's length, and folds with them.
  void followsAnotherWrap(::test::SceneCapture& capture) {
    const auto source = [](std::string_view first, std::string_view second) {
      return std::format(
          "void a() {{\n  1;\n}}\n/* {} */\nvoid b() {{\n  2;\n  3;\n}}\n/* {} */\nvoid c() {{\n  4;\n}}\n", first,
          second
      );
    };
    Rig rig(capture, source("aa bb\ncc", "ee\nff\ngg"), "a.cpp");
    rig.height = 500;
    rig.settle();
    rig.focus();
    for (const std::uint32_t line : {0U, 5U, 12U}) {
      toggle(rig, line);
    }
    rig.text->reload(source("aa\nbb\ncc", "ee ff\ngg"));
    rig.settle();
    TEST_CHECK((shown(rig) == Lines{0, 2, 3, 4, 5, 6, 9, 10, 11, 12, 14, 15}));
  }

  // The signs of a line in several rows are for the line, wherever in it they stand and also when its first row is not
  // in view: the arrow beside its first row, and the dots after its last one.
  void signsOfALineInRows(::test::SceneCapture& capture) {
    std::string text;
    for (int i = 0; i < 10; ++i) {
      text += "x = 1\n";
    }
    const auto start = static_cast<std::uint32_t>(text.size());
    text += "def two(aaaa, bbbb, cccc, dddd, eeee):\n  a = 1\n  return a\n";
    for (int i = 0; i < 40; ++i) {
      text += "y = 1\n";
    }
    for (const bool above : {false, true}) {
      Rig rig(capture, text, "a.py");
      rig.width = 190;
      rig.view->setWrapped(true);
      rig.settle();
      rig.view->foldAll();
      rig.settle();
      const auto hidden = [&] { return rig.view->lineHidden(11) && rig.view->lineHidden(12); };
      TEST_CHECK(hidden());
      std::vector<incant::Row> header;
      std::ranges::copy_if(rig.text->rows().rows, std::back_inserter(header), [](const auto& row) {
        return row.line == 10;
      });
      TEST_CHECK(header.size() >= 3 && header.front().position == start && header.back().position > start);
      const auto last = header.back().position - start;
      const auto end = last + static_cast<std::uint32_t>(header.back().text.size());
      rig.select({caret(start + last)});
      // Beside a later row there is no arrow, and a press puts the caret into the row.
      const auto cell = *rig.view->cellRect(10, last);
      const auto [x, y] = signOf(rig, 10);
      rig.click(x, cell.y + (cell.height / 2));
      TEST_CHECK(hidden() && rig.selections() == std::vector{caret(start + last)});
      if (above) {
        // The last one is at the very top, and begins a little above the view.
        rig.view->scrollTo(0, rig.view->scrollY() + rig.view->cellRect(10, last)->y + 2);
        rig.settle();
        TEST_CHECK(rig.view->cellRect(10, last)->y > -3 && rig.view->cellRect(10, last)->y < 0);
      }
      // The first letter of that row goes, and the dots are pressed as they were drawn before.
      const auto dots = *rig.view->cellRect(10, end);
      rig.key(XKB_KEY_Delete);
      Rig::until([&] { return rig.text->settled(); });
      rig.click(dots.x + (dots.width / 2), dots.y + (dots.height / 2));
      rig.settle();
      TEST_CHECK(!hidden() && rig.selections() == std::vector{caret(start + last)});
    }
  }

  // A place that is asked for right after folding is shown, whether what can be folded was known or not.
  void goesWhereItIsSent(::test::SceneCapture& capture) {
    for (const bool known : {false, true}) {
      Rig rig(capture, kSource, "a.cpp");
      rig.settle();
      rig.focus();
      if (known) {
        rig.view->foldAll();
        rig.view->unfoldAll();
        rig.settle();
      }
      const auto to = at(rig, 3, 4);
      rig.view->foldAll();
      rig.view->goTo(to);
      rig.settle();
      TEST_CHECK(rig.selections() == std::vector{caret(to)});
      TEST_CHECK((shown(rig) == Lines{0, 1, 2, 3, 4, 5, 6, 7, 8, 10, 11, 12}));
      rig.view->unfoldAll();
      if (!known) {
        rig.text->edit(request::insert("x")); // what can be folded is to be asked for again
      }
      rig.settle();
      const auto inside = to + (known ? 0 : 1);
      rig.view->fold();
      rig.view->goTo(inside);
      rig.settle();
      TEST_CHECK(rig.selections() == std::vector{caret(inside)} && !rig.view->lineHidden(3));
      if (!known) {
        rig.key('z', KeyMod::Ctrl, 'z');
        rig.settle();
      }
      // One that is there before goes to the line that stays.
      rig.view->unfoldAll();
      rig.view->goTo(to);
      rig.view->foldAll();
      rig.settle();
      TEST_CHECK(rig.selections() == std::vector{caret(11)} && (shown(rig) == Lines{0, 7, 8, 10, 11, 12}));
    }
  }

  std::vector<std::string> linesOf(const std::string& text) {
    std::vector<std::string> out{""};
    for (const char c : text) {
      if (c == '\n') {
        out.emplace_back();
      } else {
        out.back() += c;
      }
    }
    return out;
  }

  // Edits of every kind at several carets among folds that come and go, some while others are on their way. What is
  // hidden afterwards was hidden before, to the letter, and no caret is in it.
  std::size_t neverHidesAChange(::test::SceneCapture& capture, unsigned seed, bool endsHidden) {
    std::mt19937 random(seed);
    const auto below = [&](std::size_t count) { return static_cast<std::uint32_t>(random() % count); };
    std::string source;
    for (int i = 0; i < 8; ++i) {
      source += std::format("f{0}:\n  a{0}:\n    b{0}: 1\n    c{0}: 2\n  d{0}: 3\nv{0}: 4\n", i);
    }
    source += endsHidden ? "end:\n  x: 1\n  y: 2" : "";
    Rig rig(capture, source, "a.yaml");
    rig.height = 120;
    rig.settle();
    rig.focus();
    std::size_t hiddenAfter = 0;
    for (int step = 0; step < 60; ++step) {
      if (step % 6 == 0) {
        rig.view->foldAll();
      } else if (step % 6 == 3) {
        rig.view->unfoldAll();
        rig.settle();
        for (int i = 0; i < 4; ++i) {
          rig.text->move(request::select({caret(below(rig.content().size() + 1))}));
          rig.view->fold();
          rig.settle();
        }
      }
      rig.settle();
      const auto before = linesOf(rig.content());
      std::vector<std::string> held;
      for (std::uint32_t line = 0; line < before.size(); ++line) {
        if (rig.view->lineHidden(line)) {
          held.push_back(before[line]);
        }
      }
      const auto size = rig.content().size();
      const auto edits = 1 + below(3);
      std::string did;
      for (std::uint32_t edit = 0; edit < edits; ++edit) {
        // Beside folds more often than elsewhere.
        std::vector<Selection> wanted;
        for (std::uint32_t i = 0; i <= below(4); ++i) {
          auto from = below(size + 1);
          if (below(2) == 0) {
            const auto line = below(before.size());
            from = 0;
            for (std::uint32_t l = 0; l < line; ++l) {
              from += static_cast<std::uint32_t>(before[l].size()) + 1;
            }
            from += below(2) * static_cast<std::uint32_t>(before[line].size());
          }
          wanted.push_back({.anchor = from, .head = below(4) == 0 ? from + below(15) : from});
        }
        if (below(5) != 0) {
          rig.text->move(request::select(wanted));
        }
        const auto kind = below(19);
        did += std::format("{} ", kind);
        switch (kind) {
        case 0:
          rig.key(XKB_KEY_Return);
          break;
        case 1:
        case 2:
          rig.key(XKB_KEY_BackSpace);
          break;
        case 3:
          rig.key(XKB_KEY_Delete);
          break;
        case 4:
          rig.key('q', 0, 'q');
          break;
        case 5:
          rig.key('z', KeyMod::Ctrl, 'z');
          break;
        case 6:
          rig.key('z', KeyMod::Ctrl | KeyMod::Shift, 'Z');
          break;
        case 7:
          rig.key('x', KeyMod::Ctrl, 'x');
          break;
        case 8:
          rig.key('v', KeyMod::Ctrl, 'v');
          break;
        case 9:
          rig.key('/', KeyMod::Ctrl, '/');
          break;
        case 10:
          rig.key(XKB_KEY_Tab);
          break;
        case 11:
          rig.key(XKB_KEY_BackSpace, KeyMod::Ctrl);
          break;
        case 12: // as an application does it
          rig.text->edit(request::replace(std::format("{}: ", below(4)), {}, "w ", false));
          break;
        case 13:
          rig.text->edit(request::insert("  p: 5\n  p: 6\n"));
          break;
        case 14: // as many bytes as before, with another line break
          rig.text->edit(request::replace("3\n", {}, "\n3", false));
          break;
        case 16: // a line goes past others
          for (auto times = 1 + below(5); times > 0; --times) {
            rig.text->edit(request::lines(incant::LineAction::MoveDown));
          }
          break;
        case 17: { // two blocks changed places in the file
          auto bytes = rig.content();
          const auto one = below(8);
          const auto [first, second] = std::pair{std::format("f{}:", one), std::format("f{}:", (one + 1) % 8)};
          const auto from = bytes.find(first);
          const auto to = bytes.find(second);
          if (from < to && to != std::string::npos) {
            const auto end = std::min(bytes.find("\nf", to), bytes.size() - 1) + 1;
            bytes =
                bytes.substr(0, from) + bytes.substr(to, end - to) + bytes.substr(from, to - from) + bytes.substr(end);
          }
          rig.text->saved(rig.text->revision());
          Rig::until([&] { return !rig.text->modified(); });
          rig.text->reload(bytes);
          break;
        }
        case 15: { // the file was written by another program
          auto bytes = rig.content();
          bytes.insert(below(bytes.size() + 1), below(2) == 0 ? "\n" : "r: 7\n");
          if (const auto at = bytes.find('\n', below(bytes.size())); at != std::string::npos) {
            bytes.erase(at, 1);
          }
          rig.text->saved(rig.text->revision());
          Rig::until([&] { return !rig.text->modified(); });
          rig.text->reload(bytes);
          break;
        }
        default:
          rig.text->edit(request::lines(incant::LineAction::MoveDown));
        }
        if (below(2) == 0) {
          rig.settle();
        }
      }
      rig.settle();
      const auto after = linesOf(rig.content());
      for (std::uint32_t line = 0; line < after.size(); ++line) {
        if (rig.view->lineHidden(line)) {
          ++hiddenAfter;
          if (!std::ranges::contains(held, after[line])) {
            std::println("seed {}, step {}, edits {}: line {} is hidden: {}", seed, step, did, line, after[line]);
            TEST_CHECK(false);
          }
        }
      }
      for (const auto& selection : rig.selections()) {
        for (const auto place : {selection.anchor, selection.head}) {
          const auto text = rig.content().substr(0, place);
          const auto line = static_cast<std::uint32_t>(std::ranges::count(text, '\n'));
          if (rig.view->lineHidden(line)) {
            std::println(
                "seed {}, step {}, edits {}: a caret is hidden at {} in line {}", seed, step, did, place, line
            );
            TEST_CHECK(false);
          }
        }
      }
    }
    std::println("seed {}: {} hidden lines looked at", seed, hiddenAfter);
    return hiddenAfter;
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
  leavesFoldsAboveAPress(*capture);
  foldsBesideTheNumbers(*capture);
  keepsTheTop(*capture);
  foldsByCommand(*capture);
  keysPassHiddenLines(*capture);
  endsHidden(*capture);
  opensForTheCaret(*capture);
  opensForEveryWay(*capture);
  staysOnItsTextThroughEdits(*capture);
  showsLinesFarBelow(*capture);
  hidesWhatIsUnderHiddenLines(*capture);
  movesCaretsOut(*capture);
  opensForEveryCaret(*capture);
  opensForWhatIsJoined(*capture);
  seesTextPutAtTheEnd(*capture);
  hidesAllOfALongLine(*capture);
  followsAnotherWrap(*capture);
  signsOfALineInRows(*capture);
  goesWhereItIsSent(*capture);
  std::size_t hidden = 0;
  const char* const more = std::getenv("LUCIOLE_TEST_SEEDS");
  const unsigned seeds = more != nullptr ? static_cast<unsigned>(std::stoul(more)) : 12;
  for (unsigned seed = 0; seed < seeds; ++seed) {
    hidden += neverHidesAChange(*capture, seed, seed % 2 == 0);
  }
  TEST_CHECK(hidden > 2000); // else the folds were open most of the time
  return 0;
}
