#include "core/input/key_modifiers.h"
#include "core/input/key_symbols.h"
#include "desktop_palette_fixtures.h"
#include "engine_editor_wrap_rig.h"
#include "late_engine.h"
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
    // Several widths: how many rows come above the caret at one of them hangs on the font.
    for (const int width : {400, 401, 380, 340, 300, 260}) {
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
    // The bar to find with takes room from under it.
    rig.view->hooks.focusWanted = [&rig](InputArea& area) { rig.dispatcher.setFocus(&area); };
    rig.key(XKB_KEY_f, KeyMod::Ctrl);
    rig.settle();
    const auto over = rig.view->caretRect();
    TEST_CHECK(over && over->y >= 0 && over->y + over->height <= rig.view->findBar()->y());
    rig.key(XKB_KEY_Escape);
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

  // A drag that leaves the view goes by the rows that are drawn, also when others are known already.
  void dragsOutOfWhatIsDrawn(::test::SceneCapture& capture) {
    WrapRig rig(capture, prose(50));
    rig.settle();
    const auto drawn = rig.rows().layout;
    TEST_CHECK(rig.rows().rows.front().text.size() > 32);
    const auto cell = *rig.cellAt(0);
    rig.press(cell.x + 1, cell.y + 2);
    rig.settle();
    rig.width = 250;
    (void)rig.frame();
    Rig::until([&] { return rig.rows().layout != drawn; });
    TEST_CHECK(rig.rows().rows.front().text.size() < 30);
    rig.text->move(request::select({caret(0)}));
    Rig::until([&] { return rig.text->settled(); });
    rig.dispatcher.pointerMotion(cell.x + (cell.width * 30.2F), -5, ++rig.serial);
    // Without a frame: with the rows of the new width drawn, the drag goes on in those.
    const auto& selected = rig.rows().selections;
    Rig::until([&] { return selected != std::vector{caret(0)}; });
    TEST_CHECK((selected == std::vector<Selection>{{.anchor = 0, .head = 30}}));
    rig.release(cell.x + (cell.width * 30.2F), -5);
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

  // The place finding began at comes back when nothing is found, though its rows are others by then and far away.
  void goesBackToWhereFindingBegan(::test::SceneCapture& capture, const luciole::test::LateEngine& engine) {
    const auto text = prose(300000) + "zebra\n";
    WrapRig rig(capture, text);
    rig.view->hooks.focusWanted = [&rig](InputArea& area) { rig.dispatcher.setFocus(&area); };
    rig.focus();
    rig.settle();
    rig.view->scrollToLine(700);
    rig.settle();
    rig.view->scrollTo(0, rig.view->scrollY() + 25);
    const auto begun = rig.top();
    const auto& shown = rig.rows().rows;
    const auto at = std::ranges::find(shown, begun, &incant::Row::position);
    rig.select({caret((at + 4)->position)});
    TEST_CHECK(rig.top() == begun);
    rig.key(XKB_KEY_f, KeyMod::Ctrl);
    rig.settle();
    for (const int width : {400, 300}) {
      rig.type("zebra");
      rig.settle();
      TEST_CHECK(rig.rows().rows.back().position + 100 > text.size());
      rig.width = width;
      rig.settle();
      rig.type("q"); // which is not there
      const auto top = rig.top();
      TEST_CHECK(top <= begun && begun < top + rig.rowOf(top).text.size());
      for (int i = 0; i < 6; ++i) {
        rig.key(XKB_KEY_BackSpace);
      }
      rig.settle();
    }
    // Lines that are whole by now start there as well.
    rig.type("zebra");
    rig.settle();
    rig.view->setWrapped(false);
    rig.type("q");
    rig.settle();
    TEST_CHECK(rig.view->topLine() == rig.rowOf(begun).line);
    // A scroll while the answer is on its way stays, and the next motion goes on from it.
    rig.view->setWrapped(true);
    rig.key(XKB_KEY_BackSpace);
    rig.settle();
    TEST_CHECK(rig.rows().rows.back().position + 100 > text.size());
    engine.delay(500, 500, 0);
    rig.type("q");
    Rig::until([&] { return !rig.text->settled(); });
    rig.view->scrollTo(0, rig.view->scrollY() - 200);
    engine.delay(0, 0, 0);
    rig.settle();
    rig.focus();
    rig.key(XKB_KEY_Right);
    rig.settle();
    const auto caret = rig.view->caretRect();
    TEST_CHECK(caret && caret->y >= 0 && caret->y < 2 * caret->height); // it was above, and four rows down at first
    // One begun at rows still to come shows the caret.
    rig.key(XKB_KEY_f, KeyMod::Ctrl);
    rig.key(XKB_KEY_Escape);
    rig.settle();
    rig.view->scrollTo(0, rig.view->scrollY() / 2);
    rig.key(XKB_KEY_f, KeyMod::Ctrl);
    rig.type("q");
    rig.settle();
    TEST_CHECK(rig.view->caretRect().has_value());
    // What is found counts, and not a line that was to be shown before that.
    rig.key(XKB_KEY_BackSpace);
    rig.settle();
    rig.view->scrollToLine(5);
    rig.key(XKB_KEY_a, KeyMod::Ctrl);
    rig.type("zebra");
    Rig::until([&] { return rig.text->rows().selections.front().head + 1 == text.size(); });
    TEST_CHECK(rig.top() > text.size() / 2);
  }

  // The same when the next key comes at any moment, before or after an answer to the one before it: also when that
  // leads from a match far away to one that was in view when finding began.
  void goesBackAtAnyMoment(::test::SceneCapture& capture, const luciole::test::LateEngine& engine) {
    std::string text;
    for (int i = 0; i < 3000; ++i) {
      text += std::format("line {} of a text that is long enough to be broken in a narrow view\n", i);
      text += i == 2500 ? "jz\n" : i == 900 ? "j\n" : "";
    }
    for (const bool wrapped : {true, false}) {
      Rig rig(capture, text);
      rig.width = 360;
      rig.height = 300;
      rig.view->setWrapped(wrapped);
      rig.view->hooks.focusWanted = [&rig](InputArea& area) { rig.dispatcher.setFocus(&area); };
      rig.focus();
      rig.settle();
      rig.select({caret(static_cast<std::uint32_t>(text.find("line 900 ")))});
      rig.settle();
      // In rows, so that the match after the caret is clear of the find bar with every font.
      rig.view->scrollTo(0, rig.view->scrollY() + (7 * rig.view->caretRect()->height));
      rig.settle();
      const auto begun = rig.view->scrollY();
      rig.key('f', KeyMod::Ctrl);
      rig.settle();
      const auto stands = [&] {
        rig.settle();
        TEST_CHECK(std::abs(rig.view->scrollY() - begun) < 1);
      };
      const auto says = [&](std::string_view outcome, bool settled = true) {
        Rig::until([&] { return rig.view->findBar()->outcome() == outcome && (!settled || rig.text->settled()); });
      };
      for (int wait = 0; wait <= 210; wait += 15) {
        for (const bool nothing : {true, false}) {
          if (!nothing) {
            rig.key('j', 0, 'j');
            stands();
          }
          engine.delay(40, 40, 0);
          rig.key('z', 0, 'z'); // far away
          const auto next = std::chrono::steady_clock::now() + std::chrono::milliseconds(wait);
          while (std::chrono::steady_clock::now() < next) {
            rig.frame();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
          }
          if (nothing) {
            rig.key('q', 0, 'q');
            says("No matches");
          } else {
            rig.key(XKB_KEY_BackSpace);
            says("1 of 2");
          }
          stands();
          engine.delay(0, 0, 0);
          rig.key(XKB_KEY_a, KeyMod::Ctrl);
          rig.key(XKB_KEY_BackSpace);
          stands();
        }
      }
      // What is found for the next key is known before the view has gone to the match far away. It goes there then, and
      // back with what is selected after that.
      rig.key('j', 0, 'j');
      stands();
      engine.delay(40, 40, 0);
      rig.key('z', 0, 'z');
      says("1 of 1", false);
      rig.key(XKB_KEY_BackSpace);
      says("Found: 2", false);
      rig.frame();
      stands();
      engine.delay(0, 0, 0);
    }
  }

  // A return that never came to be drawn is over with a scroll, and does not come with a later motion.
  void forgetsAReturnWithAScroll(::test::SceneCapture& capture) {
    std::string text;
    for (int i = 0; i < 600; ++i) {
      text += std::format("line {}\n", i);
    }
    for (const bool wrapped : {true, false}) {
      Rig rig(capture, text);
      rig.view->setWrapped(wrapped);
      rig.view->hooks.focusWanted = [&rig](InputArea& area) { rig.dispatcher.setFocus(&area); };
      rig.focus();
      rig.settle();
      rig.select({caret(static_cast<std::uint32_t>(text.find("line 300")))});
      rig.settle();
      rig.key('f', KeyMod::Ctrl);
      rig.type("line 500");
      rig.settle();
      rig.type("q");
      rig.view->setShown(false);
      Rig::until([&] {
        return rig.text->settled()
            && rig.text->rows().selections.front() == caret(static_cast<std::uint32_t>(text.find("line 300")));
      });
      rig.view->setShown(true);
      rig.view->scrollToLine(400);
      rig.settle();
      rig.focus();
      rig.key(XKB_KEY_Right);
      rig.settle();
      const auto caret = rig.view->caretRect();
      TEST_CHECK(caret && caret->y >= 0 && caret->y < caret->height); // as it was above what was in view
    }
  }

  // When most of a text goes, its end is shown until the rows around the caret are there, and never what is past it.
  void showsNothingPastTheEnd(::test::SceneCapture& capture, const luciole::test::LateEngine& engine) {
    std::string text;
    for (int i = 0; i < 3000; ++i) {
      text += std::format("line {}\n", i);
    }
    for (const bool wrapped : {true, false}) {
      Rig rig(capture, text);
      rig.view->setWrapped(wrapped);
      rig.focus();
      rig.settle();
      rig.key(XKB_KEY_End, KeyMod::Ctrl);
      rig.settle();
      rig.text->edit(request::select({{.anchor = 0, .head = static_cast<std::uint32_t>(text.find("line 2900"))}}));
      rig.settle();
      engine.delay(60, 60, 0);
      rig.key(XKB_KEY_Delete);
      Rig::until([&] { return rig.text->settled(); });
      std::size_t frames = 0;
      for (bool rests = false; !rests; ++frames) {
        rests = rig.view->settled();
        rig.frame();
        const auto last = rig.view->cellRect(rig.text->rows().lineCount - 1, 0);
        TEST_CHECK(!last || last->y >= 0);
      }
      TEST_CHECK(frames > 1);
      engine.delay(0, 0, 0);
    }
  }

  // Keys that go by rows need no frame for the engine to know which those are.
  void goesByRowsWithoutAFrame(::test::SceneCapture& capture) {
    const std::string text = "fn one() {\n    let a = 1;\n    let b = 2;\n}\nx" + std::string(100, 'y') + "\nend\n";
    std::vector<std::string> typed;
    for (const bool frames : {true, false}) {
      WrapRig rig(capture, text, "a.rs");
      rig.focus();
      rig.settle();
      const auto key = [&](std::uint32_t sym, std::uint32_t modifiers = 0) {
        rig.key(sym, modifiers);
        if (frames) {
          rig.settle();
        }
      };
      key(XKB_KEY_braceleft, KeyMod::Ctrl | KeyMod::Shift);
      key(XKB_KEY_Down);
      key(XKB_KEY_Down);
      key(XKB_KEY_Down);
      rig.type("1");
      typed.push_back(rig.content());
      TEST_CHECK(typed.back().contains("y1y")); // in a row of the long line, below the hidden ones
      // Whole again: a key leaves the line and not a row.
      rig.view->setWrapped(false);
      key(XKB_KEY_Down);
      rig.type("2");
      typed.push_back(rig.content());
      TEST_CHECK(typed.back().ends_with("\nend2\n"));
      // The same before the engine has answered with the rows it was asked for.
      rig.select({caret(static_cast<std::uint32_t>(typed.back().find("xy")))});
      rig.view->setWrapped(true);
      key(XKB_KEY_Down);
      Rig::until([&] { return rig.text->layoutNumber() != 0; });
      TEST_CHECK(frames || rig.text->laysOut());
      rig.view->setWrapped(false);
      key(XKB_KEY_Down);
      rig.type("3");
      typed.push_back(rig.content());
      TEST_CHECK(typed.back().ends_with("\nend23\n"));
    }
    TEST_CHECK(typed[0] == typed[3] && typed[1] == typed[4] && typed[2] == typed[5]);
    // With nothing hidden no key waits for that, but one still does until whole lines are asked for.
    WrapRig rig(capture, "x" + std::string(100, 'y') + "\nend\n");
    rig.view->setWrapped(false);
    rig.focus();
    rig.settle();
    rig.view->setWrapped(true);
    rig.key(XKB_KEY_Down);
    Rig::until([&] { return rig.text->layoutNumber() != 0; });
    TEST_CHECK(rig.text->laysOut());
    rig.view->setWrapped(false);
    rig.key(XKB_KEY_Down);
    rig.type("1");
    TEST_CHECK(rig.content().ends_with("\nend1\n"));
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
  const luciole::test::LateEngine engine;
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
  dragsOutOfWhatIsDrawn(*capture);
  endsLineDrags(*capture);
  followsANameInsteadOfDragging(*capture);
  goesBackToWhereFindingBegan(*capture, engine);
  goesBackAtAnyMoment(*capture, engine);
  forgetsAReturnWithAScroll(*capture);
  showsNothingPastTheEnd(*capture, engine);
  goesByRowsWithoutAFrame(*capture);
  Listener listener;
  scrollsWhileALayoutComes(*capture, listener);
  hidesTheSameLinesAtAnyMoment(*capture);
  return 0;
}
