#include "core/input/key_modifiers.h"
#include "core/input/key_symbols.h"
#include "engine_editor_rig.h"
#include "ui/palette.h"

#include <linux/input-event-codes.h>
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

  std::uint32_t at(const Rig& rig, std::uint32_t line, std::uint32_t byte) {
    const auto& known = rig.text->rows();
    return known.rows[line - known.firstLine].position + byte;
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

  void foldsBesideTheNumbers(::test::SceneCapture& capture) {
    Rig rig(capture, kSource, "a.cpp");
    const auto rest = rig.settle();
    const auto [x, y] = signOf(rig, 0);
    rig.dispatcher.pointerMotion(x, y, ++rig.serial);
    const auto over = rig.settle();
    const auto sign = [&](const ::test::GlPixels& pixels, std::uint32_t line) {
      const auto cell = *rig.view->cellRect(line, 0);
      const auto back = pixels.at(static_cast<int>(x), static_cast<int>(rig.height) - 2);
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
    TEST_CHECK(rig.content().find("}\nixnt two") != std::string::npos);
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
  foldsBesideTheNumbers(*capture);
  keepsTheTop(*capture);
  foldsByCommand(*capture);
  keysPassHiddenLines(*capture);
  endsHidden(*capture);
  opensForTheCaret(*capture);
  staysOnItsTextThroughEdits(*capture);
  showsLinesFarBelow(*capture);
  hidesWhatIsUnderHiddenLines(*capture);
  return 0;
}
