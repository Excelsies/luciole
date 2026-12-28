#include "core/input/key_modifiers.h"
#include "core/input/key_symbols.h"
#include "engine_editor_rig.h"
#include "ui/change_colors.h"
#include "ui/color_mix.h"
#include "ui/controls/box.h"
#include "ui/controls/find_bar.h"
#include "ui/palette.h"

#include <linux/input-event-codes.h>
#include <string>
#include <vector>

// What an application adds to an engine editor: events, commands, marks and elements.
using luciole::test::engine::caret;
using luciole::test::engine::pixelsOf;
using luciole::test::engine::program;
using luciole::test::engine::Rig;
using luciole::test::tiles::Pixel;
namespace request = luciole::incant::request;
namespace incant = luciole::incant;

namespace {
  Pixel pixelOf(const Color& color) {
    const auto part = [](float value) { return static_cast<std::uint8_t>(std::lround(value * 255)); };
    return {part(color.r), part(color.g), part(color.b)};
  }

  std::string numbered(int count) {
    std::string out;
    for (int i = 0; i < count; ++i) {
      out += std::format("line{}\n", i);
    }
    return out;
  }

  void tellsEvents(::test::SceneCapture& capture) {
    Rig rig(capture, "one two\nthree\n");
    std::vector<std::string> told;
    std::uint32_t id = 0;
    id = rig.view->extend({
        .opened = [&] { told.push_back(std::format("opened {}", id)); },
        .changed = [&](std::uint64_t revision) { told.push_back(std::format("changed {}", revision)); },
        .selectionChanged = [&] { told.push_back(std::format("at {}", rig.text->rows().selections.front().head)); },
        .saved = [&] { told.emplace_back("saved"); },
        .closed = [&, view = rig.view.get()] { told.push_back(std::format("closed {}", view->lineCount())); },
    });
    TEST_CHECK(told.empty());
    rig.settle();
    TEST_CHECK(told == std::vector<std::string>{"opened 1"});
    rig.select({caret(3)});
    rig.select({caret(3)});
    rig.text->edit(request::insert("x"));
    rig.settle();
    TEST_CHECK((told == std::vector<std::string>{"opened 1", "at 3", "changed 1", "at 4"}));
    told.clear();
    TEST_CHECK(rig.content() == "onex two\nthree\n");
    rig.text->saved(rig.text->revision());
    TEST_CHECK(told == std::vector<std::string>{"saved"});
    // One added later hears that the text is there, and one may take itself away while it is told something.
    std::uint32_t other = 0;
    int changes = 0;
    other = rig.view->extend({
        .opened = [&] { told.push_back(std::format("also opened {}", other)); },
        .changed =
            [&](std::uint64_t) {
              ++changes;
              rig.view->retract(other);
            },
        .closed = [&] { told.emplace_back("never"); },
    });
    rig.settle();
    TEST_CHECK((told == std::vector<std::string>{"saved", "also opened 2"}));
    told.clear();
    rig.text->edit(request::insert("y"));
    rig.settle();
    rig.text->edit(request::insert("z"));
    rig.settle();
    TEST_CHECK(changes == 1 && told.size() == 4);
    // Nor is one told what came before another took it away.
    std::uint32_t last = 0;
    const auto first = rig.view->extend({.changed = [&](std::uint64_t) { rig.view->retract(last); }});
    last = rig.view->extend({.changed = [&](std::uint64_t) { told.emplace_back("late"); }});
    rig.text->edit(request::insert("w"));
    rig.settle();
    TEST_CHECK(!std::ranges::contains(told, "late"));
    rig.view->retract(first);
    told.clear();
    rig.dispatcher.setSceneRoot(nullptr);
    rig.view.reset();
    TEST_CHECK(told == std::vector<std::string>{"closed 3"});
    rig.text->edit(request::insert("z"));
    Rig::until([&] { return rig.text->settled(); });
    TEST_CHECK(told.size() == 1);
    rig.makeView();
  }

  void runsCommands(::test::SceneCapture& capture) {
    Rig rig(capture, "one two\nthree\n");
    rig.settle();
    rig.focus();
    int runs = 0;
    bool may = true;
    std::uint32_t asked = 0;
    const KeyChord key{.sym = XKB_KEY_d, .modifiers = KeyMod::Ctrl | KeyMod::Shift};
    const auto id = rig.view->extend({
        .commands =
            {{.command = {.label = "Mine", .shortcut = {}, .run = [&] { ++runs; }},
              .key = key,
              .mayRun = [&] { return may; }},
             {.command = {.label = "Copy my way", .shortcut = "Mine", .run = [&] { runs += 10; }},
              .key = {.sym = XKB_KEY_c, .modifiers = KeyMod::Ctrl},
              .mayRun = {}},
             {.command = {.label = "Letters are text", .shortcut = {}, .run = [&] { runs += 100; }},
              .key = {.sym = XKB_KEY_q, .modifiers = 0},
              .mayRun = {}}},
        .actions = [&](std::uint32_t position) {
          asked = position;
          std::vector<EditorCommand> here;
          if (position < 8) {
            here.push_back({.label = "Here", .shortcut = {}, .run = [&] { ++runs; }});
          }
          return here;
        },
    });
    rig.key(XKB_KEY_D, KeyMod::Ctrl | KeyMod::Shift, 'D');
    TEST_CHECK(runs == 1);
    rig.key(XKB_KEY_d, KeyMod::Ctrl, 'd'); // the editor's own
    TEST_CHECK(runs == 1);
    rig.select({caret(0)});
    may = false;
    rig.key(XKB_KEY_D, KeyMod::Ctrl | KeyMod::Shift, 'D');
    TEST_CHECK(runs == 1);
    rig.key(XKB_KEY_c, KeyMod::Ctrl, 'c');
    TEST_CHECK(runs == 11 && !rig.clipboard.text);
    rig.key(XKB_KEY_q, 0, 'q');
    TEST_CHECK(runs == 11 && rig.content() == "qone two\nthree\n");
    // The field of the find bar has its keys to itself.
    rig.view->hooks.focusWanted = [&](InputArea& area) { rig.dispatcher.setFocus(&area); };
    TEST_CHECK(rig.offer(XKB_KEY_f, KeyMod::Ctrl));
    Rig::until([&] { return rig.view->findBar() != nullptr && rig.view->findBar()->focused() != nullptr; });
    (void)rig.settle();
    const auto other = rig.view->extend(
        {.commands = {
             {.command = {.label = "With Alt", .shortcut = {}, .run = [&] { runs += 100; }},
              .key = {.sym = XKB_KEY_m, .modifiers = KeyMod::Alt},
              .mayRun = {}}
         }}
    );
    (void)rig.offer(XKB_KEY_c, KeyMod::Ctrl);
    (void)rig.offer(XKB_KEY_m, KeyMod::Alt);
    TEST_CHECK(rig.offer(XKB_KEY_Escape));
    Rig::until([&] { return rig.view->findBar() == nullptr; });
    TEST_CHECK(runs == 11);
    TEST_CHECK(rig.offer(XKB_KEY_m, KeyMod::Alt) && runs == 111);
    runs = 11;
    rig.view->retract(other);
    rig.view->hooks.focusWanted = {};

    std::vector<std::vector<EditorCommand>> menu;
    rig.view->hooks.menuWanted = [&](auto groups, LayoutRect) { menu = std::move(groups); };
    const auto open = [&](std::uint32_t line, std::uint32_t byte) {
      menu.clear();
      const auto [x, y] = rig.placeOf(line, byte);
      rig.dispatcher.pointerMotion(x, y, ++rig.serial);
      (void)rig.dispatcher.pointerButton(x, y, BTN_RIGHT, true, ++rig.serial, 0, false);
      (void)rig.dispatcher.pointerButton(x, y, BTN_RIGHT, false, ++rig.serial, 0, false);
      Rig::until([&] { return !menu.empty(); });
    };
    open(0, 4);
    TEST_CHECK(asked == 4 && menu.size() == 5 && menu[3][0].label == "Here");
    TEST_CHECK(menu[4][0].shortcut == "Ctrl+Shift+D" && !menu[4][0].enabled && menu[4][1].shortcut == "Mine");
    menu[3][0].run();
    TEST_CHECK(runs == 12);
    open(1, 1);
    TEST_CHECK(asked == 10 && menu.size() == 4);
    rig.view->retract(id);
    open(1, 1);
    TEST_CHECK(menu.size() == 3);
  }

  void marksText(::test::SceneCapture& capture) {
    Rig rig(capture, "alpha beta\ngamma\n");
    rig.settle();
    const auto error = pixelOf(colorForRole(ColorRole::Error));
    const auto count = [&](std::uint32_t line, std::uint32_t byte) {
      const auto pixels = rig.settle();
      auto at = *rig.view->cellRect(line, byte);
      at.y += at.height - 3;
      at.height = 3;
      return pixelsOf(pixels, at, rig.scale, error, 24);
    };
    const auto id = rig.view->extend({});
    TEST_CHECK(count(0, 6) == 0);
    TEST_CHECK(rig.view->setMarks(
        id, rig.text->revision(), {{.start = 6, .end = 13, .kind = EditorMarkKind::Error, .message = "wrong"}}
    ));
    Rig::until([&] { return !rig.text->rows().marks.empty(); });
    TEST_CHECK(count(0, 5) == 0 && count(0, 6) > 0 && count(0, 9) > 0 && count(1, 1) > 0 && count(1, 2) == 0);
    // It stays on its text.
    rig.select({caret(0)});
    rig.text->edit(request::insert("12"));
    TEST_CHECK(count(0, 6) == 0 && count(0, 8) > 0);
    // Its message shows while the pointer is on it.
    const auto over = [&](std::uint32_t line, std::uint32_t byte) {
      const auto [x, y] = rig.placeOf(line, byte);
      rig.dispatcher.pointerMotion(x, y, ++rig.serial);
      const auto content = rig.view->inputArea().tooltipContent();
      const auto* text = std::get_if<std::string>(&content);
      return text != nullptr ? *text : "";
    };
    TEST_CHECK(over(0, 2).empty() && over(0, 9) == "wrong");
    TEST_CHECK(rig.view->inputArea().tooltipAnchorInsets().left == rig.view->cellRect(0, 9)->x);
    TEST_CHECK(over(1, 3).empty() && !rig.view->inputArea().hasTooltip());
    // Marks for an older text are not taken.
    TEST_CHECK(!rig.view->setMarks(id, 0, {}));
    TEST_CHECK(rig.view->setMarks(id, rig.text->revision(), {}));
    Rig::until([&] { return rig.text->rows().marks.empty(); });
    TEST_CHECK(count(0, 8) == 0);
    TEST_CHECK(!rig.view->setMarks(id + 1, rig.text->revision(), {}));
  }

  void marksLines(::test::SceneCapture& capture) {
    Rig rig(capture, numbered(30));
    rig.settle();
    const auto id = rig.view->extend({});
    const auto added = pixelOf(colorForRole(luciole::addedRole()));
    const auto removed = pixelOf(colorForRole(ColorRole::Error));
    const auto beside = [&](std::uint32_t line, const Pixel& color) {
      const auto pixels = rig.settle();
      auto at = *rig.view->cellRect(line, 0);
      at.x = 0;
      at.width = 3;
      return pixelsOf(pixels, at, rig.scale, color, 24);
    };
    const std::vector<EditorLineMark> marks{
        {.first = 2, .count = 2, .kind = EditorMarkKind::Added, .message = "new"},
        {.first = 6, .count = 0, .kind = EditorMarkKind::Removed, .message = "gone"},
    };
    TEST_CHECK(rig.view->setLineMarks(id, rig.text->revision(), marks));
    Rig::until([&] { return rig.text->rows().marks.size() == 2; });
    TEST_CHECK(beside(1, added) == 0 && beside(2, added) > 20 && beside(3, added) > 20 && beside(4, added) == 0);
    TEST_CHECK(beside(4, removed) == 0 && beside(6, removed) > 0 && beside(6, removed) < 20 && beside(7, removed) == 0);
    // Over the line's number the message shows, and it goes with the line.
    const auto message = [&](std::uint32_t line) {
      const auto at = *rig.view->cellRect(line, 0);
      rig.dispatcher.pointerMotion(8, at.y + (at.height / 2), ++rig.serial);
      const auto content = rig.view->inputArea().tooltipContent();
      const auto* text = std::get_if<std::string>(&content);
      return text != nullptr ? *text : "";
    };
    TEST_CHECK(message(1).empty() && message(3) == "new" && message(6) == "gone" && message(7).empty());
    rig.select({caret(0)});
    rig.text->edit(request::insert("\n"));
    TEST_CHECK(beside(2, added) == 0 && beside(4, added) > 20 && message(4) == "new");
    // Lines that are not there leave the marks as they are, and so does an edit that comes before the lines are found.
    rig.text->edit(request::insert("\n"));
    rig.settle();
    TEST_CHECK(rig.view->setLineMarks(id, rig.text->revision(), {{.first = 33, .count = 1}}));
    TEST_CHECK(rig.view->setLineMarks(id, rig.text->revision(), marks));
    rig.text->edit(request::insert("x"));
    rig.settle();
    TEST_CHECK(message(5) == "new"); // still where the first ones were
    rig.view->retract(id);
    Rig::until([&] { return rig.text->rows().marks.empty(); });
    TEST_CHECK(beside(5, added) == 0);
    // The end of the view takes them out of the text.
    TEST_CHECK(rig.view->setLineMarks(rig.view->extend({}), rig.text->revision(), marks));
    Rig::until([&] { return rig.text->rows().marks.size() == 2; });
    rig.dispatcher.setSceneRoot(nullptr);
    rig.makeView();
    rig.select({caret(1)});
    TEST_CHECK(rig.text->rows().marks.empty());
  }

  void marksTheEnd(::test::SceneCapture& capture) {
    Rig rig(capture, "one\ntwo");
    rig.settle();
    const auto id = rig.view->extend({});
    TEST_CHECK(rig.view->setLineMarks(id, 0, {{.first = 2, .count = 0, .kind = EditorMarkKind::Removed}}));
    Rig::until([&] { return rig.text->rows().marks.size() == 1; });
    const auto pixels = rig.settle();
    auto at = *rig.view->cellRect(1, 0);
    at.x = 0;
    at.width = 3;
    at.y += at.height / 2;
    at.height /= 2;
    TEST_CHECK(pixelsOf(pixels, at, 1, pixelOf(colorForRole(ColorRole::Error)), 24) > 0);
  }

  // Marks set before the view has heard any rows wait for them, a removed line's still above the line after it.
  void marksBeforeTheRows(::test::SceneCapture& capture) {
    Rig rig(capture, "one\ntwo\nthree\nfour\nfive");
    const auto id = rig.view->extend({});
    TEST_CHECK(rig.text->heard() == 0);
    TEST_CHECK(rig.view->setLineMarks(
        id, rig.text->revision(),
        {{.first = 1, .count = 1, .kind = EditorMarkKind::Added},
         {.first = 3, .count = 0, .kind = EditorMarkKind::Removed}}
    ));
    rig.settle();
    Rig::until([&] { return rig.text->rows().marks.size() == 2; });
    const auto pixels = rig.settle();
    const auto beside = [&](std::uint32_t line, float from, const Pixel& color) {
      auto at = *rig.view->cellRect(line, 0);
      at.x = 0;
      at.width = 3;
      at.y += at.height * from;
      at.height /= 2;
      return pixelsOf(pixels, at, 1, color, 24);
    };
    TEST_CHECK(beside(1, 0.25F, pixelOf(colorForRole(luciole::addedRole()))) > 0);
    const auto removed = pixelOf(colorForRole(ColorRole::Error));
    TEST_CHECK(beside(3, 0, removed) > 0 && beside(3, 0.5F, removed) == 0);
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

  void holdsElements(::test::SceneCapture& capture) {
    Rig rig(capture, numbered(200));
    rig.settle();
    const float high = rig.view->cellRect(0, 0)->height;
    const float first = rig.view->cellRect(0, 0)->y;
    const double most = rig.view->maxScrollY();
    const auto id = rig.view->extend({});
    const auto below = add(rig, id, 3, EditorElement::Place::Below, 0, 50);
    const auto beside = add(rig, id, 1, EditorElement::Place::Beside, 40, 0);
    const auto far = add(rig, id, 190, EditorElement::Place::Below, 0, 70);
    TEST_CHECK(below.id != 0 && beside.id != 0 && add(rig, id, 201, EditorElement::Place::Below, 0, 9).id == 0);
    auto pixels = rig.settle();
    const auto top = [&](std::uint32_t line) { return rig.view->cellRect(line, 0)->y; };
    TEST_CHECK(top(3) == first + (3 * high) && top(4) == first + (4 * high) + 50);
    TEST_CHECK(rig.view->maxScrollY() == most + 120);
    float x = 0;
    float y = 0;
    Node::absolutePosition(below.box, x, y);
    TEST_CHECK(y == first + (4 * high) && below.box->height() == 50 && below.box->width() == rig.view->width() - x);
    TEST_CHECK(pixelsOf(pixels, {x, y, 100, 50}, 1, pixelOf(colorForRole(ColorRole::Tertiary)), 24) > 4000);
    Node::absolutePosition(beside.box, x, y);
    TEST_CHECK(y == top(1) && x == rig.view->cellRect(1, 5)->x + (2 * rig.view->cellRect(1, 5)->width));
    TEST_CHECK(!far.box->parent()->visible() && far.box->width() == 0);
    // Places under it are found, and a press on it does not reach the text.
    rig.clickAt(6, 2);
    TEST_CHECK(rig.selections().front().head == rig.text->rows().rows[6].position + 2);
    const auto [clickX, clickY] = std::pair{200.0F, first + (4 * high) + 25};
    rig.click(clickX, clickY);
    TEST_CHECK(rig.selections().front().head == rig.text->rows().rows[6].position + 2);
    const double before = rig.view->scrollY();
    TEST_CHECK(rig.wheel(clickX, clickY, true, 1));
    TEST_CHECK(rig.view->scrollY() > before);
    rig.view->scrollTo(0, 0);
    // They go with their lines, and the picture waits until it is known where these are.
    rig.select({caret(0)});
    pixels = rig.settle();
    rig.text->edit(request::insert("\n\n"));
    keepsPicture(rig, pixels);
    rig.settle();
    TEST_CHECK(top(5) == first + (5 * high) && top(6) == first + (6 * high) + 50);
    // What is at the top of the view stays there when room above it comes or goes.
    rig.view->scrollTo(0, 60 * high);
    rig.settle();
    const auto shown = rig.text->rows().firstRow + 20;
    const auto at = top(shown);
    rig.view->removeElement(below.id);
    rig.settle();
    TEST_CHECK(top(shown) == at && rig.view->maxScrollY() == most + 70 + (2 * high));
    // The last line can be reached.
    rig.view->scrollTo(0, 1e9);
    rig.settle();
    TEST_CHECK(top(192) == first + (192 * high) - static_cast<float>(rig.view->scrollY()));
    TEST_CHECK(far.box->parent()->visible() && top(202) + high <= static_cast<float>(rig.height));
    rig.view->retract(id);
    rig.settle();
    TEST_CHECK(rig.view->maxScrollY() == most + (2 * high));
  }

  // Room is logical pixels, so it grows with the scale of the screen.
  void keepsRoomAtAnyScale(::test::SceneCapture& capture) {
    Rig rig(capture, numbered(40));
    rig.settle();
    (void)add(rig, rig.view->extend({}), 3, EditorElement::Place::Below, 0, 50);
    rig.settle();
    rig.scale = 2;
    rig.settle();
    const auto high = rig.view->cellRect(3, 0)->height;
    TEST_CHECK(std::abs(rig.view->cellRect(4, 0)->y - rig.view->cellRect(3, 0)->y - high - 50) < 0.1F);
  }

  // A caret under elements is brought into view, and another text size keeps the line at the top.
  void revealsPastElements(::test::SceneCapture& capture) {
    Rig rig(capture, numbered(200));
    rig.settle();
    const auto id = rig.view->extend({});
    for (std::uint32_t line = 0; line < 50; ++line) {
      (void)add(rig, id, line, EditorElement::Place::Below, 0, 30);
    }
    rig.settle();
    rig.select({caret(static_cast<std::uint32_t>(numbered(60).size()))});
    const auto at = rig.view->caretRect();
    TEST_CHECK(at && at->y >= 0 && at->y + at->height <= static_cast<float>(rig.height));
    rig.view->scrollTo(0, 40 * (rig.view->cellRect(60, 0)->height + 30));
    rig.settle();
    const auto line = [&] {
      std::uint32_t found = 0;
      while (!rig.view->cellRect(found, 0) || rig.view->cellRect(found, 0)->y < 0) {
        ++found;
      }
      return found;
    };
    const auto before = line();
    rig.view->setTextSize(18);
    rig.settle();
    TEST_CHECK(before >= 38 && line() >= before - 1 && line() <= before + 1);
  }

  void outlivesTheEngine(::test::SceneCapture& capture) {
    Rig rig(capture, numbered(20));
    rig.settle();
    bool closed = false;
    const auto id = rig.view->extend({.closed = [&] { closed = true; }});
    (void)add(rig, id, 3, EditorElement::Place::Below, 0, 50);
    rig.settle();
    ::kill(incant::Engine::shared(program().value()).value()->pid(), SIGKILL);
    Rig::until([&] { return rig.text->stopped(); });
    TEST_CHECK(!rig.view->setMarks(id, rig.text->revision(), {}));
    TEST_CHECK(add(rig, id, 3, EditorElement::Place::Below, 0, 50).id == 0);
    rig.frame();
    rig.dispatcher.setSceneRoot(nullptr);
    rig.view.reset();
    TEST_CHECK(closed);
    rig.makeView();
  }

  // The kinds of a mark can be told apart.
  void colorsDiffer() {
    const std::vector colors{
        colorForRole(luciole::addedRole()), colorForRole(luciole::changedRole()), colorForRole(ColorRole::Error),
        luciole::warningColor()
    };
    for (std::size_t i = 0; i < colors.size(); ++i) {
      for (std::size_t j = 0; j < i; ++j) {
        TEST_CHECK(luciole::oklabDistance(colors[i], colors[j]) > 0.05F);
      }
    }
  }

  void openMenu(Rig& rig, float x, float y) {
    rig.dispatcher.pointerMotion(x, y, ++rig.serial);
    (void)rig.dispatcher.pointerButton(x, y, BTN_RIGHT, true, ++rig.serial, rig.time += 10, false);
    (void)rig.dispatcher.pointerButton(x, y, BTN_RIGHT, false, ++rig.serial, rig.time += 10, false);
  }

  // One that is asked for the menu may take itself or others away, add another one or end the view.
  void changesWhileAsked(::test::SceneCapture& capture) {
    enum class Does : std::uint8_t { Retracts, RetractsOther, Extends, Closes };
    using enum Does;
    for (const bool fromCommand : {false, true}) {
      for (const auto does : {Retracts, RetractsOther, Extends, Closes}) {
        Rig rig(capture, "one two\nthree\n");
        rig.settle();
        rig.focus();
        std::vector<std::vector<EditorCommand>> groups;
        bool wanted = false;
        rig.view->hooks.menuWanted = [&](auto found, LayoutRect) {
          groups = std::move(found);
          wanted = true;
        };
        std::uint32_t own = 0;
        std::uint32_t other = 0;
        std::size_t asked = 0;
        const auto act = [&, kept = std::string(100, 'k')] {
          if (++asked > 1) {
            return;
          }
          switch (does) {
          case Retracts:
            rig.view->retract(own);
            break;
          case RetractsOther:
            rig.view->retract(other);
            break;
          case Extends:
            for (int i = 0; i < 20; ++i) {
              (void)rig.view->extend({});
            }
            break;
          case Closes:
            rig.dispatcher.setSceneRoot(nullptr);
            rig.view.reset();
          }
          TEST_CHECK(kept == std::string(100, 'k')); // it still has what it holds
        };
        const auto ask = [&, act] {
          if (fromCommand) {
            act();
          }
          return true;
        };
        const std::string label(60, 'm');
        own = rig.view->extend({
            .commands =
                {{.command = {.label = label, .shortcut = {}, .run = [] {}}, .key = {}, .mayRun = ask},
                 {.command = {.label = label, .shortcut = {}, .run = [] {}}, .key = {}, .mayRun = ask}},
            .actions = [&, act](std::uint32_t) {
              if (!fromCommand) {
                act();
              }
              return std::vector<EditorCommand>();
            },
        });
        other = rig.view->extend({.commands = {{.command = {.label = "Other", .shortcut = {}, .run = [] {}}}}});
        openMenu(rig, 100, 20);
        Rig::until([&] { return asked > 0; });
        for (int i = 0; i < 20; ++i) {
          Rig::pump();
        }
        TEST_CHECK(wanted == (does != Closes));
        if (wanted) {
          const auto offers = [&](std::string_view name) {
            return std::ranges::any_of(groups, [&](const auto& group) {
              return std::ranges::contains(group, name, &EditorCommand::label);
            });
          };
          TEST_CHECK(offers(label) == (does != Retracts) && offers("Other") == (does != RetractsOther));
          TEST_CHECK(asked == (does == Retracts || !fromCommand ? 1 : 2));
        }
      }
    }
  }

  // What one offers for a place is not in the menu when it took itself away while it was asked, commands or none.
  void offersNothingOnceGone(::test::SceneCapture& capture) {
    Rig rig(capture, "one two\nthree\n");
    rig.settle();
    rig.focus();
    std::optional<std::vector<std::vector<EditorCommand>>> groups;
    rig.view->hooks.menuWanted = [&](auto found, LayoutRect) { groups = std::move(found); };
    std::uint32_t id = 0;
    bool leaves = false;
    id = rig.view->extend({.actions = [&](std::uint32_t) {
      if (leaves) {
        rig.view->retract(id);
      }
      return std::vector<EditorCommand>{{.label = "Here", .shortcut = {}, .run = [] {}}};
    }});
    const auto offered = [&] {
      groups.reset();
      openMenu(rig, 100, 20);
      Rig::until([&] { return groups.has_value(); });
      return std::ranges::any_of(*groups, [](const auto& group) {
        return std::ranges::contains(group, "Here", &EditorCommand::label);
      });
    };
    TEST_CHECK(offered());
    leaves = true;
    TEST_CHECK(!offered());
  }

  // One that takes itself away when its key asks whether it may run does not run, and the key is spent.
  void leavesWithItsKey(::test::SceneCapture& capture) {
    for (const bool closes : {false, true}) {
      Rig rig(capture, "one\n");
      rig.settle();
      rig.focus();
      std::uint32_t id = 0;
      std::size_t asked = 0;
      std::size_t runs = 0;
      id = rig.view->extend({
          .commands = {{
              .command = {.label = std::string(60, 'm'), .shortcut = {}, .run = [&] { ++runs; }},
              .key = {.sym = XKB_KEY_F5, .modifiers = 0},
              .mayRun = [&] {
                ++asked;
                if (closes) {
                  rig.dispatcher.setSceneRoot(nullptr);
                  rig.view.reset();
                } else {
                  rig.view->retract(id);
                }
                return true;
              },
          }},
      });
      rig.dispatcher.keyEvent(XKB_KEY_F5, 0, 0, true);
      TEST_CHECK(asked == 1 && runs == 0);
    }
  }

  // Lays out by calling the application.
  struct Asking : Node {
    std::function<void()> laidOut;
    void doLayout(Renderer& /*renderer*/) override {
      if (laidOut) {
        laidOut();
      }
    }
  };

  // What is in an element may take the element away, also while it is pressed or laid out.
  void removesItself(::test::SceneCapture& capture) {
    Rig rig(capture, numbered(20));
    rig.settle();
    rig.focus();
    const auto id = rig.view->extend({});
    auto area = std::make_unique<InputArea>();
    auto* const pressed = area.get();
    std::uint32_t element = 0;
    std::string seen;
    pressed->setOnPress([&, held = std::string(100, 'h')](const InputArea::PointerData& data) {
      if (data.pressed) {
        rig.view->removeElement(element);
        seen = held;
      }
    });
    element = rig.view->addElement(id, {.line = 1, .height = 40, .node = std::move(area)});
    rig.settle();
    float x = 0;
    float y = 0;
    Node::absolutePosition(pressed, x, y);
    const auto next = rig.view->cellRect(2, 0)->y;
    rig.click(x + 20, y + 15);
    TEST_CHECK(seen == std::string(100, 'h'));
    rig.settle();
    TEST_CHECK(rig.view->cellRect(2, 0)->y == next - 40);

    std::vector<std::uint32_t> ids(4);
    std::vector<int> laidOut(4);
    for (std::uint32_t i = 0; i < 4; ++i) {
      auto node = std::make_unique<Asking>();
      node->laidOut = [&, i, held = std::string(100, 'h')] {
        ++laidOut[i];
        if (i == 1) {
          rig.view->removeElement(ids[0]);
          rig.view->removeElement(ids[1]);
          rig.view->removeElement(ids[2]);
          for (int more = 0; more < 20; ++more) {
            (void)rig.view->addElement(id, {.line = 4, .height = 0, .node = std::make_unique<Node>()});
          }
        }
        TEST_CHECK(held == std::string(100, 'h'));
      };
      ids[i] = rig.view->addElement(id, {.line = i, .height = 10, .node = std::move(node)});
    }
    rig.settle();
    rig.settle();
    TEST_CHECK(laidOut[0] > 0 && laidOut[1] > 0 && laidOut[2] == 0 && laidOut[3] > 0);
    const auto before = laidOut;
    rig.type("x");
    rig.settle();
    TEST_CHECK(laidOut[0] == before[0] && laidOut[1] == before[1] && laidOut[3] > before[3]);
    const auto line = [&](std::uint32_t at) { return rig.view->cellRect(at, 0)->y; };
    TEST_CHECK(line(3) == line(0) + (3 * rig.view->cellRect(0, 0)->height));
  }

  // One added while another is laid out comes with the next frame, also when the first takes the last one away and runs
  // the main loop, which gets the new one its line.
  void addsWhileLaidOut(::test::SceneCapture& capture) {
    Rig rig(capture, numbered(20));
    rig.settle();
    const auto id = rig.view->extend({});
    std::uint32_t last = 0;
    int added = 0;
    int during = -1;
    bool laying = false;
    auto first = std::make_unique<Asking>();
    first->laidOut = [&] {
      if (during >= 0) {
        return;
      }
      during = 0;
      laying = true;
      rig.view->removeElement(last);
      const auto next = rig.view->cellRect(5, 0);
      auto second = std::make_unique<Asking>();
      second->laidOut = [&] {
        ++added;
        during += laying ? 1 : 0;
      };
      TEST_CHECK(rig.view->addElement(id, {.line = 4, .height = 10, .node = std::move(second)}) != 0);
      if (luciole::test::engine::wrapsAll()) {
        Rig::pump(); // the room comes with the next layout, which a frame asks for
      } else {
        Rig::until([&] { return rig.view->cellRect(5, 0)->y == next->y + 10; });
      }
    };
    (void)rig.view->addElement(id, {.line = 2, .height = 10, .node = std::move(first)});
    last = rig.view->addElement(id, {.line = 8, .height = 10, .node = std::make_unique<Node>()});
    Rig::until([&] {
      rig.frame();
      laying = false;
      return during >= 0;
    });
    TEST_CHECK(during == 0);
    rig.settle();
    TEST_CHECK(added > 0);
  }

  // A turn of the wheel that takes the element away does not scroll the text on its way up from there.
  void leavesWithTheWheel(::test::SceneCapture& capture) {
    Rig rig(capture, numbered(200));
    rig.settle();
    const auto id = rig.view->extend({});
    std::uint32_t element = 0;
    bool leaves = false;
    auto area = std::make_unique<InputArea>();
    auto* const inside = area.get();
    inside->setOnAxisHandler([&](const InputArea::PointerData&) {
      if (leaves) {
        rig.view->removeElement(element);
      }
      return false;
    });
    element = rig.view->addElement(id, {.line = 1, .height = 40, .node = std::move(area)});
    rig.settle();
    float x = 0;
    float y = 0;
    Node::absolutePosition(inside, x, y);
    TEST_CHECK(rig.wheel(x + 20, y + 15, true, 1) && rig.view->scrollY() > 0);
    rig.view->scrollTo(0, 0);
    rig.settle();
    leaves = true;
    TEST_CHECK(!rig.wheel(x + 20, y + 15, true, 1) && rig.view->scrollY() == 0);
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
  colorsDiffer();
  tellsEvents(*capture);
  runsCommands(*capture);
  marksText(*capture);
  marksLines(*capture);
  marksTheEnd(*capture);
  marksBeforeTheRows(*capture);
  holdsElements(*capture);
  keepsRoomAtAnyScale(*capture);
  revealsPastElements(*capture);
  outlivesTheEngine(*capture);
  changesWhileAsked(*capture);
  offersNothingOnceGone(*capture);
  leavesWithItsKey(*capture);
  removesItself(*capture);
  addsWhileLaidOut(*capture);
  leavesWithTheWheel(*capture);
  return 0;
}
