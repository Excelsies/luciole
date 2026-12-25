#include "core/input/key_modifiers.h"
#include "core/input/key_symbols.h"
#include "desktop_palette_fixtures.h"
#include "engine_editor_wrap_rig.h"
#include "render/scene/node.h"
#include "ui/controls/box.h"
#include "ui/controls/find_bar.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <print>
#include <xkbcommon/xkbcommon-keysyms.h>

// Where rows start and end, and what the view stands at when another layout comes while something else goes on.
using namespace luciole::test::engine;
namespace incant = luciole::incant;
using luciole::test::tiles::bytesOf;
using luciole::test::tiles::inkIn;

namespace {
  LayoutRect across(LayoutRect cell, float width) {
    cell.width = width;
    return cell;
  }

  // Rows are as long as fits beside the bar of a long text with a cell to spare, and no shorter.
  void fillsTheWidth(::test::SceneCapture& capture) {
    std::string text;
    for (int i = 0; i < 60; ++i) {
      text += std::string(200, 'x') + "\n";
    }
    WrapRig rig(capture, text);
    for (int width = 300; width < 316; ++width) {
      rig.width = width;
      const auto pixels = rig.settle();
      const auto last = *rig.cellAt(rig.rows().rows[1].position - 1);
      const float right = static_cast<float>(width) - Style::scrollbarWidth;
      const float end = last.x + (2 * last.width) + 8; // with the margin
      TEST_CHECK(end <= right && end + last.width > right);
      // The caret behind a full line is in view as well.
      rig.select({caret(200)});
      const auto at = rig.view->caretRect();
      TEST_CHECK(at && at->x + at->width <= right);
    }
  }

  // The rows of the text around the first one of a line that is broken inside it, with one character per cell.
  struct Edge {
    WrapRig rig;
    std::uint32_t at = 0; // where the second row starts
    Edge(::test::SceneCapture& capture, const std::function<std::string(std::uint32_t)>& textOf)
        : rig(capture, std::string(200, 'x') + "\n") {
      rig.settle();
      at = rig.rows().rows[1].position;
      rig.text->edit(request::replaceAll(textOf(at)));
      rig.view->hooks.focusWanted = [this](InputArea& area) { rig.dispatcher.setFocus(&area); };
      rig.focus();
      rig.settle();
      TEST_CHECK(rig.rows().rows[1].position == at && rig.rows().rows[1].goneOn);
    }
    // Pixels of a color in the last cell of the first row with a little beside it, and in the first of the second.
    std::pair<std::size_t, std::size_t> inkAtEnds(const ::test::GlPixels& pixels, const Color& color) const {
      auto last = *rig.cellAt(at - 1);
      last.width *= 1.5F;
      const auto first = *rig.cellAt(at);
      return {pixelsOf(pixels, last, 1, bytesOf(color), 20), pixelsOf(pixels, first, 1, bytesOf(color), 20)};
    }
  };

  void framesNoMatchOnTheOtherRow(::test::SceneCapture& capture) {
    for (const bool ends : {true, false}) {
      Edge edge(capture, [&](std::uint32_t at) {
        auto text = std::string(200, '.');
        text.replace(ends ? at - 3 : at, 3, "abc");
        return text + "\n";
      });
      auto& rig = edge.rig;
      const auto from = ends ? edge.at - 3 : edge.at;
      rig.select({{.anchor = from, .head = from + 3}});
      rig.key('f', KeyMod::Ctrl, 'f');
      auto pixels = rig.settle();
      Rig::until([&] {
        pixels = rig.frame();
        return rig.view->findBar()->outcome() == "1 of 1";
      });
      rig.select({caret(0)});
      pixels = rig.settle();
      keep(pixels, ends ? "engine-editor-match-ends" : "engine-editor-match-starts", 1);
      const auto [last, first] = edge.inkAtEnds(pixels, palette.primary);
      TEST_CHECK((last > 0) == ends && (first > 0) == !ends);
    }
  }

  // With the caret where a row starts, the bracket before it is the last of the row above.
  void findsTheBracketBeforeARow(::test::SceneCapture& capture) {
    Edge edge(capture, [](std::uint32_t at) {
      return "(" + std::string(at - 2, 'x') + ")" + std::string(60, 'y') + "\n";
    });
    edge.rig.select({caret(edge.at)});
    edge.rig.settle();
    const auto& bracket = edge.rig.view->bracket();
    TEST_CHECK(bracket && bracket->position == edge.at - 1 && bracket->partner == 0);
    edge.rig.select({caret(edge.at + 1)});
    edge.rig.settle();
    TEST_CHECK(!edge.rig.view->bracket());
  }

  // A mark in lines that are hidden is not shown beside the line that hides them, also when it goes on below them.
  void hidesMarksWithTheirLines(::test::SceneCapture& capture) {
    const std::string source = "one = [\n  1,\n  2,\n]\nafter\n";
    for (const bool wrapped : {false, true}) {
      WrapRig rig(capture, source, "a.py");
      rig.view->setWrapped(wrapped);
      rig.focus();
      rig.settle();
      rig.select({caret(2)});
      rig.view->fold();
      rig.settle();
      std::uint32_t shown = 1; // the first line below that is
      while (rig.view->lineHidden(shown)) {
        ++shown;
      }
      TEST_CHECK(shown > 2);
      const auto id = rig.view->extend({});
      const auto in = static_cast<std::uint32_t>(source.find("1,"));
      const auto end = static_cast<std::uint32_t>(source.find("after") + 3);
      TEST_CHECK(rig.view->setMarks(
          id, rig.text->revision(),
          {{.start = in, .end = in, .kind = EditorMarkKind::Error, .message = "no"},
           {.start = in, .end = end, .kind = EditorMarkKind::Error, .message = "no"}}
      ));
      TEST_CHECK(rig.view->setLineMarks(
          id, rig.text->revision(), {{.first = 1, .count = 4, .kind = EditorMarkKind::Changed, .message = "changed"}}
      ));
      ::test::GlPixels pixels;
      const auto bar = [&](std::uint32_t line) {
        const auto top = static_cast<int>(rig.view->cellRect(line, 0)->y);
        return inkIn(pixels, 0, 2, top + 6, top + 7) > 0;
      };
      const auto underlined = [&](std::uint32_t line) {
        auto cell = across(*rig.view->cellRect(line, 0), 300);
        cell.y += cell.height - 1;
        cell.height = 1;
        return pixelsOf(pixels, cell, 1, bytesOf(palette.error)) > 0;
      };
      Rig::until([&] {
        pixels = rig.frame();
        return bar(shown) && underlined(4);
      });
      pixels = rig.settle();
      keep(pixels, wrapped ? "engine-editor-hidden-marks-wrapped" : "engine-editor-hidden-marks", 1);
      TEST_CHECK(!bar(0) && bar(shown) && !underlined(0) && underlined(4));
    }
  }

  // The caret stays in view when the view gets lower, whether it gets narrower with that or not. It goes out of view
  // when a width puts more rows above it, and what is at the top stays there.
  void leavesTheCaretBelow(::test::SceneCapture& capture) {
    WrapRig rig(capture, prose(20'000));
    rig.focus();
    rig.settle();
    rig.view->scrollTo(0, 2000);
    const auto top = rig.top();
    const auto& rows = rig.rows().rows;
    const auto last = std::ranges::find_if(rows, [&](const auto& row) {
      const auto cell = rig.cellAt(row.position);
      return cell && cell->y > 300 - (2.5F * cell->height);
    });
    TEST_CHECK(last != rows.end());
    rig.clickOn(last->position);
    TEST_CHECK(rig.top() == top);
    for (const int width : {400, 401, 380}) {
      rig.width = 400;
      rig.height = 300;
      rig.settle();
      rig.view->scrollTo(0, 2000);
      rig.settle();
      rig.width = width;
      rig.height = 200;
      rig.settle();
      const auto low = rig.view->caretRect();
      TEST_CHECK(low && low->y >= 0 && low->y + low->height <= 200);
    }
    rig.width = 400;
    rig.height = 300;
    rig.settle();
    rig.view->scrollTo(0, 2000);
    rig.settle();
    // Right at the bottom, where less room is left under it than a caret gets that is brought into view.
    const auto low = *rig.view->caretRect();
    rig.view->scrollTo(0, 2000 - (299 - low.y - low.height));
    const auto topThen = rig.top();
    const auto stood = rig.view->scrollY();
    for (const int width : {402, 400}) {
      rig.width = width;
      rig.settle();
    }
    TEST_CHECK(rig.view->scrollY() == stood);
    rig.width = 220;
    rig.settle();
    const auto at = rig.view->caretRect();
    TEST_CHECK((!at || at->y > 300) && rig.rowOf(rig.top()).position <= topThen);
    const auto& row = rig.rowOf(rig.top());
    TEST_CHECK(topThen >= row.position && topThen < row.position + row.text.size());
  }

  // At the end of a text a wider view shows more above; the width from before has the end at its bottom again.
  void comesBackToTheEnd(::test::SceneCapture& capture) {
    WrapRig rig(capture, prose(20'000));
    rig.settle();
    rig.view->scrollTo(0, rig.view->maxScrollY());
    rig.settle();
    const auto stood = rig.view->scrollY();
    rig.width = 760;
    rig.settle();
    TEST_CHECK(rig.view->scrollY() == rig.view->maxScrollY() && rig.view->scrollY() < stood);
    rig.width = 400;
    rig.settle();
    TEST_CHECK(rig.view->scrollY() == stood);
  }

  // A scroll to rows that nobody knows yet, while another width is on its way, goes as far into the text as it would.
  void scrollsWhileALayoutComes(::test::SceneCapture& capture, Listener& listener) {
    const auto half = [](Rig& rig) { rig.view->scrollTo(0, rig.view->maxScrollY() / 2); };
    const auto isHalf = [](WrapRig& rig, std::size_t size) {
      const auto share = static_cast<double>(rig.top()) / static_cast<double>(size);
      return share > 0.45 && share < 0.55;
    };
    {
      WrapRig rig(capture, prose(200'000));
      rig.settle();
      (void)listener.asked();
      rig.width = 220;
      (void)rig.frame(); // asks for the layout
      TEST_CHECK(rig.text->laysOut());
      half(rig);
      rig.view->update();
      rig.settle();
      TEST_CHECK(isHalf(rig, 200'000));
      // No rows are asked for by their old numbers meanwhile.
      auto asked = listener.asked();
      TEST_CHECK(asked[request::kLayOut] == 1 && asked[request::kLook] == 1);
    }
    // One that the engine counts for a while. The rows scrolled to are heard of in the same moment as the layout, which
    // does not have the row that was at the top.
    WrapRig rig(capture, prose(12'000'000));
    rig.settle();
    rig.view->scrollTo(0, 5000);
    rig.settle();
    rig.width = 220;
    (void)rig.frame();
    Rig::until([&] { return !rig.text->layoutUnanswered(); });
    TEST_CHECK(rig.text->laysOut());
    half(rig);
    rig.view->update();
    TEST_CHECK(rig.text->looking());
    std::this_thread::sleep_for(std::chrono::seconds(2));
    rig.settle();
    TEST_CHECK(isHalf(rig, 12'000'000));
  }

  // A layout of this view is another one than what a view before it left the text in.
  void isNotTheLayoutOfAnother(::test::SceneCapture& capture) {
    WrapRig rig(capture, prose(5000));
    rig.settle();
    rig.dispatcher.setSceneRoot(nullptr);
    rig.view.reset();
    rig.width = 300;
    rig.makeView();
    rig.view->setWrapped(true);
    const auto id = rig.view->extend({});
    (void)rig.view->addElement(
        id, {.line = 0, .place = EditorElement::Place::Below, .width = 0, .height = 40, .node = std::make_unique<Box>()}
    );
    rig.settle();
    const auto& rows = rig.rows().rows;
    const auto next = std::ranges::find(rows, 1U, &incant::Row::line);
    const auto high = rig.cellAt(0)->height;
    TEST_NEAR(rig.cellAt(next->position)->y, rig.cellAt(std::prev(next)->position)->y + high + 40, 0.01F);
  }

  // A width that comes together with lines above a fold hides what was hidden, in every picture.
  void hidesTheSameLinesAtAnyMoment(::test::SceneCapture& capture) {
    std::string source = "one = [\n";
    for (int i = 0; i < 30; ++i) {
      source += "  1,\n";
    }
    source += "]\n" + std::string("two = 2\nthree = 3\nfour = 4\n");
    WrapRig rig(capture, source, "a.py");
    rig.focus();
    rig.settle();
    rig.view->fold();
    rig.settle();
    TEST_CHECK(rig.view->lineHidden(1) && rig.view->lineHidden(30));
    for (int round = 0; round < 6; ++round) {
      rig.text->edit(request::replaceAll("new\n" + rig.content()));
      rig.width -= 20;
      do {
        (void)rig.frame();
        for (const auto& row : rig.rows().rows) {
          TEST_CHECK(row.text != "  1,");
        }
      } while (!rig.view->settled() || !rig.text->settled());
      TEST_CHECK(rig.rows().rows.front().text == "new" && rig.rows().rowCount == 6U + static_cast<unsigned>(round) + 1);
    }
  }

  // A press on a name to follow it, before a drag by lines has heard where its line ends, ends that drag.
  void followsANameInsteadOfDragging(::test::SceneCapture& capture) {
    WrapRig rig(capture, "first\n" + std::string(20'000, 'y') + "\nz\n");
    rig.focus();
    rig.settle();
    const auto top = *rig.cellAt(0);
    for (int i = 0; i < 2; ++i) {
      rig.click(top.x + 1, top.y + 2);
    }
    rig.press(top.x + 1, top.y + 2);
    rig.settle();
    rig.dispatcher.pointerMotion(top.x + 1, top.y + 60, ++rig.serial);
    rig.release(top.x + 1, top.y + 60);
    rig.held = KeyMod::Ctrl;
    rig.press(top.x + 200, top.y + 2);
    rig.settle();
    TEST_CHECK(rig.selections().front().head <= 6);
  }

  // A drag by lines that asks where a line ends counts also when the button is up by then, and what is typed meanwhile
  // comes after it.
  void endsLineDrags(::test::SceneCapture& capture) {
    const std::string source = "first\n" + std::string(20'000, 'y') + "\nz\n";
    for (const bool types : {false, true}) {
      WrapRig rig(capture, source);
      rig.focus();
      rig.settle();
      const auto top = *rig.cellAt(0);
      for (int i = 0; i < 2; ++i) {
        rig.click(top.x + 1, top.y + 2);
      }
      rig.press(top.x + 1, top.y + 2);
      rig.settle();
      rig.dispatcher.pointerMotion(top.x + 1, top.y + 60, ++rig.serial); // asks where the line ends
      if (types) {
        rig.type("a");
      }
      rig.release(top.x + 1, top.y + 60);
      rig.settle();
      if (types) {
        TEST_CHECK(rig.content() == "az\n" && rig.selections().front() == caret(1));
      } else {
        TEST_CHECK((rig.selections().front() == Selection{.anchor = 0, .head = 6 + 20'001}));
      }
    }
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
  fillsTheWidth(*capture);
  framesNoMatchOnTheOtherRow(*capture);
  findsTheBracketBeforeARow(*capture);
  hidesMarksWithTheirLines(*capture);
  leavesTheCaretBelow(*capture);
  comesBackToTheEnd(*capture);
  isNotTheLayoutOfAnother(*capture);
  endsLineDrags(*capture);
  followsANameInsteadOfDragging(*capture);
  Listener listener;
  scrollsWhileALayoutComes(*capture, listener);
  hidesTheSameLinesAtAnyMoment(*capture);
  return 0;
}
