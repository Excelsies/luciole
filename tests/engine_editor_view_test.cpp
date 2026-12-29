#include "cpu_budget.h"
#include "desktop_palette_fixtures.h"
#include "engine_editor_rig.h"
#include "ui/color_mix.h"
#include "ui/controls/glyph_batch_node.h"
#include "ui/palette_file.h"

#include <format>
#include <fstream>

using namespace luciole::test::engine;
namespace incant = luciole::incant;
using luciole::test::tiles::bytesOf;
using luciole::test::tiles::distance;
using luciole::test::tiles::inkIn;

namespace {
  std::string lines(std::size_t count) {
    std::string out;
    for (std::size_t i = 0; i < count; ++i) {
      out += std::format("line {}\n", i);
    }
    return out;
  }

  LayoutRect cell(Rig& rig, std::uint32_t line, std::uint32_t byte) {
    const auto at = rig.view->cellRect(line, byte);
    TEST_CHECK(at.has_value());
    return *at;
  }

  // Characters stand in their cells in the color of their token, text without a token in the color of plain text, and
  // nothing is drawn where there is no text.
  void drawsRowsInTheirColors(::test::SceneCapture& capture, float scale) {
    Rig rig(capture, "fn main() {\n    let a = \"text\"; // note\n}\n", "a.rs");
    rig.scale = scale;
    const auto pixels = rig.settle();
    keep(pixels, "engine-editor-colors", scale);
    const auto word = [&](std::uint32_t line, std::uint32_t from, std::uint32_t to) {
      auto at = cell(rig, line, from);
      at.width *= static_cast<float>(to - from);
      return at;
    };
    TEST_CHECK(pixelsOf(pixels, word(0, 0, 2), scale, bytesOf(palette.primary)) > 4);            // fn
    TEST_CHECK(pixelsOf(pixels, word(1, 12, 18), scale, bytesOf(palette.tertiary)) > 4);         // "text"
    TEST_CHECK(pixelsOf(pixels, word(1, 20, 27), scale, bytesOf(palette.onSurfaceVariant)) > 4); // // note
    TEST_CHECK(
        pixelsOf(pixels, word(1, 0, 4), scale, bytesOf(palette.surfaceContainerLow), 6)
        == static_cast<std::size_t>(
            std::lround(word(1, 0, 4).width * scale) * std::lround(cell(rig, 1, 0).height * scale)
        )
    );
    Rig plain(capture, "running text\n", "a.md");
    const auto prose = plain.settle();
    auto at = cell(plain, 0, 0);
    at.width *= 7;
    TEST_CHECK(pixelsOf(prose, at, 1, bytesOf(palette.onSurface)) > 4);
  }

  // Tabs, wide and joined characters take their cells, and the character after them stands where they end.
  void placesEveryCharacter(::test::SceneCapture& capture) {
    Rig rig(capture, "a\tb\n\xE4\xB8\xAD|\ne\xCC\x81|\n\xF0\x9F\x98\x80|\n\x1B|\n", "a.txt");
    const auto pixels = rig.settle();
    keep(pixels, "engine-editor-characters", 1);
    const auto width = cell(rig, 0, 0).width;
    const auto left = cell(rig, 0, 0).x;
    TEST_NEAR(cell(rig, 0, 2).x, left + (4 * width), 0.01F);
    TEST_NEAR(cell(rig, 1, 3).x, left + (2 * width), 0.01F);
    TEST_NEAR(cell(rig, 2, 3).x, left + width, 0.01F);
    TEST_NEAR(cell(rig, 3, 4).x, left + (2 * width), 0.01F);
    TEST_NEAR(cell(rig, 4, 1).x, left + width, 0.01F);
    for (const auto& [line, byte] :
         {std::pair{0U, 2U}, {1U, 3U}, {2U, 3U}, {3U, 4U}, {4U, 1U}, {1U, 0U}, {2U, 0U}, {3U, 0U}, {4U, 0U}}) {
      const auto at = cell(rig, line, byte);
      const auto ink = inkIn(
          pixels, static_cast<int>(at.x), static_cast<int>(at.x + at.width), static_cast<int>(at.y),
          static_cast<int>(at.y + at.height) - 1
      );
      if (ink == 0) {
        std::println("nothing at line {} byte {}", line, byte);
      }
      TEST_CHECK(ink > 0);
    }
  }

  void numbersLines(::test::SceneCapture& capture) {
    Rig rig(capture, lines(12));
    const auto pixels = rig.settle();
    const auto number = [&](std::uint32_t line) {
      auto at = cell(rig, line, 0);
      at.width = at.x - 8;
      at.x = 0;
      return at;
    };
    // The caret's line in the color of text, the others quieter; no number after the last line.
    // A thin "1" has no more than a pixel or two of its full color.
    TEST_CHECK(pixelsOf(pixels, number(0), 1, bytesOf(palette.onSurface), 60) > 0);
    TEST_CHECK(pixelsOf(pixels, number(5), 1, bytesOf(palette.onSurface), 60) == 0);
    TEST_CHECK(pixelsOf(pixels, number(5), 1, bytesOf(palette.onSurfaceVariant), 60) > 2);
    auto below = number(12);
    below.y += below.height;
    TEST_CHECK(
        pixelsOf(pixels, below, 1, bytesOf(palette.surfaceContainerLow), 6)
        == static_cast<std::size_t>(below.height) * static_cast<std::size_t>(below.width)
    );
  }

  void marksLinesSelectionsAndCarets(::test::SceneCapture& capture) {
    auto distinct = luciole::test::tiles::testPalette();
    distinct.primaryContainer = rgbHex(0x204080);
    setPalette(distinct);
    Rig rig(capture, "alpha\nbeta\ngamma\n");
    rig.focus();
    auto pixels = rig.settle();
    const auto lineColor = bytesOf(palette.surfaceContainer);
    luciole::RowPainter painter;
    painter.readPalette(std::array{palette.surfaceContainerLow, palette.surfaceContainer});
    const auto selected = bytesOf(painter.selectionColor());
    const auto caretColor = bytesOf(palette.primary);
    const auto row = [&](std::uint32_t line) {
      auto at = cell(rig, line, 0);
      at.width = 200;
      return at;
    };
    const auto pastText = [&](std::uint32_t line) { // where no letter's edge can have the line's color
      auto at = row(line);
      at.x += 6 * cell(rig, line, 0).width;
      at.width -= 6 * cell(rig, line, 0).width;
      return at;
    };
    TEST_CHECK(
        pixelsOf(pixels, pastText(0), 1, lineColor, 6) > 1000 && pixelsOf(pixels, pastText(1), 1, lineColor, 6) == 0
    );
    TEST_CHECK(pixelsOf(pixels, row(0), 1, caretColor) >= static_cast<std::size_t>(row(0).height));

    // Two selections: "pha" and on over the line's end to "be", and "mm".
    rig.select({{.anchor = 2, .head = 8}, {.anchor = 13, .head = 15}});
    pixels = rig.settle();
    keep(pixels, "engine-editor-selections", 1);
    TEST_CHECK(pixelsOf(pixels, row(0), 1, lineColor, 6) == 0); // no current line beside a selection
    TEST_CHECK(
        pixelsOf(pixels, cell(rig, 0, 0), 1, selected, 6) == 0 && pixelsOf(pixels, cell(rig, 0, 2), 1, selected, 6) > 20
    );
    auto after = cell(rig, 0, 5);
    after.x += 50;
    TEST_CHECK(pixelsOf(pixels, after, 1, selected, 6) > 50); // the line's end is selected
    TEST_CHECK(
        pixelsOf(pixels, cell(rig, 1, 1), 1, selected, 6) > 20 && pixelsOf(pixels, cell(rig, 1, 2), 1, selected, 6) == 0
    );
    TEST_CHECK(
        pixelsOf(pixels, cell(rig, 2, 1), 1, selected, 6) == 0 && pixelsOf(pixels, cell(rig, 2, 2), 1, selected, 6) > 20
    );
    // A caret at each head.
    TEST_CHECK(
        pixelsOf(pixels, cell(rig, 1, 2), 1, caretColor) > 5 && pixelsOf(pixels, cell(rig, 2, 4), 1, caretColor) > 5
    );
    setPalette(luciole::test::tiles::testPalette());
  }

  void scrolls(::test::SceneCapture& capture) {
    Rig rig(capture, lines(5000) + std::string(300, 'x') + "\n");
    rig.settle();
    TEST_CHECK(rig.view->scrollY() == 0 && rig.view->maxScrollY() > 50000);
    const auto held = rig.text->rows().rows.size();
    TEST_CHECK(
        held <= (300 / static_cast<std::size_t>(cell(rig, 0, 0).height)) + 2 + (2 * EngineEditorView::kLinesBeside)
    );
    TEST_CHECK(rig.wheel(100, 100, true, 3));
    rig.settle();
    TEST_CHECK(rig.view->scrollY() > 0 && rig.view->scrollY() < 300);
    TEST_CHECK(rig.view->maxScrollX() == 0);
    rig.view->scrollTo(0, 1e9);
    const auto pixels = rig.settle();
    keep(pixels, "engine-editor-end", 1);
    TEST_CHECK(rig.view->cellRect(5000, 0).has_value() && !rig.view->cellRect(0, 0));
    TEST_CHECK(rig.view->maxScrollX() > 1000);
    TEST_CHECK(rig.wheel(100, 100, false, 20));
    rig.settle();
    TEST_CHECK(rig.view->scrollX() > 100);
    // The text goes under the line numbers, not over them.
    const auto at = cell(rig, 5000, 0);
    TEST_CHECK(at.x < 0);
    TEST_CHECK(inkIn(rig.settle(), 0, 6, static_cast<int>(at.y), static_cast<int>(at.y + at.height) - 1) == 0);
    // A caret moved out of view comes back into it.
    rig.focus();
    rig.key(XKB_KEY_Home, KeyMod::Ctrl);
    rig.settle();
    TEST_CHECK(rig.view->scrollY() == 0 && rig.view->scrollX() == 0);
    rig.key(XKB_KEY_End, KeyMod::Ctrl);
    rig.settle();
    TEST_NEAR(rig.view->scrollY(), rig.view->maxScrollY(), 20.0);
    // Two pages down and one up.
    rig.key(XKB_KEY_Home, KeyMod::Ctrl);
    rig.key(XKB_KEY_Page_Down);
    rig.key(XKB_KEY_Page_Down);
    rig.key(XKB_KEY_Page_Up);
    rig.settle();
    TEST_CHECK(rig.text->rows().caretLine >= 10 && rig.text->rows().caretLine <= 20 && rig.view->caretRect()->y >= 0);
  }

  // A line longer than the engine sends ends with a mark, and only what is in view is drawn.
  void drawsOnlyWhatIsInView(::test::SceneCapture& capture) {
    Rig rig(capture, std::string(50000, 'y') + "\n" + lines(3));
    rig.settle();
    TEST_CHECK(rig.text->rows().rows[0].cut && rig.view->quads() < 200);
    rig.view->scrollTo(1e9, 0);
    keep(rig.settle(), "engine-editor-cut", 1);
    TEST_CHECK(rig.view->quads() < 200 && rig.view->scrollX() > 100000);
  }

  // Hidden or without the keyboard nothing runs and nothing is asked for; hidden, no texture or mesh is held.
  void restsAndLetsGo(::test::SceneCapture& capture) {
    Rig rig(capture, lines(100));
    rig.focus();
    rig.settle();
    TEST_CHECK(rig.view->blinking() && rig.view->textureBytes() == 256U * 256U * 4U);
    {
      Rig other(capture, "more\n");
      other.settle();
      TEST_CHECK(other.view->textureBytes() == rig.view->textureBytes());
    }
    TEST_CHECK(rig.settle().at(0, 0) == bytesOf(palette.surfaceContainerLow));
    rig.dispatcher.setFocus(nullptr);
    rig.settle();
    TEST_CHECK(!rig.view->blinking() && TimerManager::instance().pollTimeoutMs() == -1);
    const auto asked = rig.framesAsked;
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(1200);
    while (std::chrono::steady_clock::now() < until) {
      Rig::pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    TEST_CHECK(rig.framesAsked == asked);
    rig.focus();
    TEST_CHECK(rig.view->blinking());
    rig.view->setShown(false);
    TEST_CHECK(rig.view->textureBytes() == 0 && rig.view->quads() == 0 && !rig.view->blinking());
    TEST_CHECK(TimerManager::instance().pollTimeoutMs() == -1);
    TEST_CHECK(!rig.offer('a', 0, 'a'));
    rig.view->setShown(true);
    TEST_CHECK(rig.settle().at(0, 0) == bytesOf(palette.surfaceContainerLow) && rig.view->quads() > 100);
  }

  // Every kind of token reads on the background and on the current line: in the application's own palettes, in those
  // it derives from desktop themes, and in each of them with accents that are lost on its background.
  void readsInEveryPalette() {
    const Palette before = palette;
    std::vector<std::pair<std::string, Palette>> all{
        {"built in, dark", luciole::defaultPalette(luciole::ColorScheme::Dark)},
        {"built in, light", luciole::defaultPalette(luciole::ColorScheme::Light)},
    };
    for (const auto& theme : desktop_palette_fixtures::fixtures()) {
      all.emplace_back(theme.name, theme.palette);
    }
    for (const auto& [name, colors] : all) {
      const std::array behind{colors.surfaceContainerLow, colors.surfaceContainer};
      const auto least = [&](const Color& color) {
        return std::min(luciole::contrastRatio(color, behind[0]), luciole::contrastRatio(color, behind[1]));
      };
      Palette faint = colors;
      faint.primary = faint.secondary = faint.tertiary = faint.onSurfaceVariant = faint.surfaceContainer;
      for (const auto& used : {colors, faint}) {
        setPalette(used);
        luciole::RowPainter painter;
        painter.readPalette(behind);
        std::string shown;
        for (int kind = 0; kind < 14; ++kind) {
          const auto ratio = least(painter.color(static_cast<incant::TokenKind>(kind)));
          shown += std::format(" {:.1f}", ratio);
          TEST_CHECK(ratio >= 4.5F);
        }
        std::println("contrast by kind, {}:{}", name, shown);
        TEST_CHECK(least(painter.quietColor()) >= 4.5F);
        // The marked row of a list, also on a container as bright as an accent, or as faint as the background.
        for (const auto& container : {used.primaryContainer, colors.primary, colors.onSurface, colors.surface}) {
          Palette marked = used;
          marked.primaryContainer = container;
          setPalette(marked);
          const auto on = luciole::markedColors();
          for (const auto& color : {on.text, on.quiet, on.accent}) {
            TEST_CHECK(luciole::contrastRatio(color, container) >= 4.5F);
          }
        }
      }
    }
    setPalette(before);
  }

  // Selected text takes the color for text on the selection where its own is lost there: across a line break, in what
  // stands for hidden lines, and not beside the selection.
  void selectsInReadableColors(::test::SceneCapture& capture) {
    const Palette before = palette;
    auto distinct = luciole::test::tiles::testPalette();
    distinct.primaryContainer = rgbHex(0x606070);   // comments are hard to read on it, keywords and plain text are not
    distinct.onPrimaryContainer = rgbHex(0xC0FFC0); // no other role has it
    setPalette(distinct);
    const std::string text = "// first note\nfn a() {\n    1;\n}\n// last note\n";
    Rig rig(capture, text, "a.rs");
    rig.scale = 2; // at which the dots of the sign for hidden lines have whole pixels in every font
    rig.focus();
    rig.settle();
    const auto word = [&](std::uint32_t line, std::uint32_t from, std::uint32_t to) {
      auto at = cell(rig, line, from);
      at.width *= static_cast<float>(to - from);
      return at;
    };
    ::test::GlPixels pixels;
    const auto has = [&](const LayoutRect& at, const Color& color) {
      return pixelsOf(pixels, at, rig.scale, bytesOf(color));
    };
    const auto enough = 4 * rig.scale * rig.scale; // four logical pixels
    const auto& own = distinct.onSurfaceVariant;
    const auto& on = distinct.onPrimaryContainer;
    // From "note" to the middle of the last comment.
    const auto last = static_cast<std::uint32_t>(text.find("// last"));
    rig.select({{.anchor = 9, .head = last + 7}});
    pixels = rig.settle();
    keep(pixels, "engine-editor-selected-colors", rig.scale);
    TEST_CHECK(has(word(0, 0, 8), own) > enough && has(word(0, 0, 8), on) == 0);
    TEST_CHECK(has(word(0, 9, 13), on) > enough && has(word(0, 9, 13), own) == 0);
    TEST_CHECK(has(word(1, 0, 2), distinct.primary) > enough);
    TEST_CHECK(has(word(4, 0, 7), on) > enough && has(word(4, 0, 7), own) == 0);
    TEST_CHECK(has(word(4, 8, 12), own) > enough && has(word(4, 8, 12), on) == 0);
    // Whole lines are selected, so the sign after a folded one stands on the selection.
    rig.view->foldAll();
    rig.settle();
    const auto sign = [&] {
      const auto end = cell(rig, 1, 7);
      return LayoutRect{.x = end.x + end.width, .y = end.y, .width = end.width * 3, .height = end.height};
    };
    rig.select({{.anchor = 0, .head = 0}});
    pixels = rig.settle();
    TEST_CHECK(rig.view->lineHidden(2) && has(sign(), own) > 0 && has(sign(), on) == 0);
    rig.select({{.anchor = 0, .head = last + 7}});
    pixels = rig.settle();
    TEST_CHECK(rig.view->lineHidden(2) && has(sign(), own) == 0 && has(sign(), on) > 0);
    setPalette(before);
  }

  // A pointer that moves asks for nothing until what is under it changes, and that is drawn without a new layout.
  void followsThePointerWithoutALayout(::test::SceneCapture& capture) {
    Rig rig(capture, "fn a() {\n    a();\n}\n", "a.rs");
    std::size_t redraws = 0;
    rig.view->hooks.redrawNeeded = [&] { ++redraws; };
    const auto move = [&](float x, float y) { rig.dispatcher.pointerMotion(x, y, ++rig.serial); };
    const auto [x, y] = rig.placeOf(1, 4);
    move(2, y); // which asks once for the parts that fold
    rig.settle();
    move(x, y);
    rig.settle();
    rig.view->clearDirty(); // as the page does with what it has drawn
    const auto asked = rig.framesAsked;
    const auto quads = rig.view->quads();
    redraws = 0;
    for (int step = 0; step < 20; ++step) {
      move(x + static_cast<float>(step), y);
    }
    TEST_CHECK(redraws == 0 && rig.framesAsked == asked && !rig.view->paintDirty());
    const auto drawn = [&] {
      TEST_CHECK(std::exchange(redraws, 0) == 1 && !rig.view->settled());
      rig.view->update();
      TEST_CHECK(rig.view->settled() && !rig.view->layoutDirty() && rig.framesAsked == asked);
      TEST_CHECK(rig.view->paintDirty());
      rig.view->clearDirty();
      return rig.view->quads();
    };
    move(2, y);
    TEST_CHECK(drawn() > quads); // the sign beside the first line
    move(x, y);
    TEST_CHECK(drawn() == quads);
    rig.held = KeyMod::Ctrl;
    move(x + 1, y);
    TEST_CHECK(drawn() == quads + 1); // the line under the name
    rig.held = 0;
    move(x, y);
    TEST_CHECK(drawn() == quads);
    // Without the hook it is a frame as any other.
    rig.view->hooks.redrawNeeded = nullptr;
    move(2, y);
    TEST_CHECK(redraws == 0 && rig.framesAsked > asked);
  }

  // Another palette recolors an open editor with the next frame, and nothing is asked of the engine.
  void followsThePalette(::test::SceneCapture& capture) {
    const Palette before = palette;
    Rig rig(capture, "fn a() {}\n", "a.rs");
    (void)rig.settle();
    std::size_t answers = 0;
    auto heard = std::exchange(rig.text->onRows, [&](auto) { ++answers; });
    for (const auto scheme : {luciole::ColorScheme::Light, luciole::ColorScheme::Dark}) {
      const auto asked = rig.framesAsked;
      setPalette(luciole::defaultPalette(scheme));
      TEST_CHECK(rig.framesAsked > asked);
      const auto pixels = rig.frame();
      const auto at = *rig.view->cellRect(0, 0);
      const LayoutRect word{.x = at.x, .y = at.y, .width = 2 * at.width, .height = at.height};
      luciole::RowPainter painter;
      painter.readPalette(std::array{palette.surfaceContainerLow, palette.surfaceContainer});
      TEST_CHECK(pixelsOf(pixels, word, 1, bytesOf(painter.color(incant::TokenKind::Keyword)), 60) > 6);
      TEST_CHECK(distance(pixels.at(390, 290), bytesOf(palette.surfaceContainerLow)) < 6);
    }
    TEST_CHECK(answers == 0);
    rig.text->onRows = std::move(heard);
    setPalette(before);
  }

  std::string utf8(std::uint32_t character) {
    std::string out(6, '\0');
    out.resize(static_cast<std::size_t>(g_unichar_to_utf8(character, out.data())));
    return out;
  }

  // Lines of two texts side by side, as a comparison of them shows.
  class TwoTexts final : public Node {
  public:
    TwoTexts() { m_batch = static_cast<GlyphBatchNode*>(addChild(std::make_unique<GlyphBatchNode>())); }
    luciole::RowPainter painter;
    std::vector<std::string> lines; // below the two
    std::chrono::microseconds budget = EngineEditorView::kDrawBudget;
    double textSize = 12;
    bool changed = true;
    std::size_t quads() const { return m_batch->quads(); }

  protected:
    void doLayout(Renderer& renderer) override {
      m_batch->setSize(width(), height());
      painter.readPalette(std::array{colorForRole(ColorRole::SurfaceContainerLow)});
      (void)painter.setFont(renderer.textureManager(), textSize, 1);
      (void)painter.draw(budget, std::exchange(changed, false), [this] {
        painter.begin(*m_batch);
        painter.addRow(*m_batch, {.text = m_old, .cells = m_oldCells, .tokens = {}}, 0, 0, 400);
        painter.addRow(*m_batch, {.text = m_new, .cells = m_newCells, .tokens = {}, .cut = true}, 200, 30, 400);
        for (std::size_t i = 0; i < lines.size(); ++i) {
          const luciole::editing::RowCells cells(lines[i]);
          painter.addRow(*m_batch, {.text = lines[i], .cells = cells, .tokens = {}}, 0, 60 + (20.0 * i), width());
        }
        m_batch->end();
      });
    }

  private:
    std::string m_old = "old line";
    std::string m_new = "new";
    luciole::editing::RowCells m_oldCells{m_old};
    luciole::editing::RowCells m_newCells{m_new};
    GlyphBatchNode* m_batch = nullptr;
  };

  // Rows need no view and no engine.
  void paintsRowsOfTwoTexts(::test::SceneCapture& capture) {
    TwoTexts both;
    TEST_CHECK(!both.painter.ready());
    TEST_CHECK(!both.painter.draw(EngineEditorView::kDrawBudget, true, [] { TEST_CHECK(false); })); // no font yet
    ::test::GlPixels pixels;
    Rig::until([&] {
      both.markLayoutDirty();
      pixels = capture.capture(both, 400, 100, 1);
      return both.quads() == 7 + 3 + 1 && !both.painter.missing(); // a blank has no ink; the cut row has its mark
    });
    TEST_CHECK(both.painter.whole());
    const auto ink = [&](float x, float y) {
      const LayoutRect at{.x = x, .y = y, .width = 100, .height = 25};
      return pixelsOf(pixels, at, 1, bytesOf(palette.onSurface), 60);
    };
    TEST_CHECK(ink(0, 0) > 4 && ink(200, 30) > 4 && ink(200, 0) == 0 && ink(0, 30) == 0);
    both.painter.release();
    TEST_CHECK(!both.painter.ready() && !both.painter.whole() && both.painter.textureBytes() == 0);
    TEST_CHECK(both.painter.cellWidth() > 0);
  }

  // A draw always adds a character that is still missing, however long those it has already take. A view that is slow
  // to fill would ask for frames without end otherwise.
  void drawsMoreWithEachFrame(::test::SceneCapture& capture) {
    TwoTexts slow;
    slow.budget = std::chrono::microseconds(0);
    std::size_t quads = 0;
    std::size_t draws = 0;
    do {
      slow.markLayoutDirty();
      (void)capture.capture(slow, 400, 100, 1);
      TEST_CHECK(slow.quads() > quads);
      quads = slow.quads();
      ++draws;
    } while (slow.painter.missing());
    // "old line", "new" and the mark hold eight different characters with ink; the l, the e and the n come twice.
    TEST_CHECK(quads == 7 + 3 + 1 && draws == 8);
  }

  // Many characters in one draw make the texture grow, for some counts once more when they are put in again. What is on
  // the screen is right all the same.
  void growsWithinOneDraw(::test::SceneCapture& capture, std::uint32_t count) {
    TwoTexts many;
    many.budget = std::chrono::seconds(100);
    for (std::uint32_t c = 0x4E00; c < 0x4E00 + count; ++c) {
      many.lines.resize(((c - 0x4E00) / 50) + 1);
      many.lines.back() += utf8(c);
    }
    const auto once = capture.capture(many, 1000, 700, 1);
    TEST_CHECK(many.painter.textureBytes() > 256U * 256U * 4U && many.painter.whole());
    many.markLayoutDirty();
    const auto again = capture.capture(many, 1000, 700, 1);
    std::size_t different = 0;
    for (int y = 0; y < once.height; ++y) {
      for (int x = 0; x < once.width; ++x) {
        different += once.at(x, y) == again.at(x, y) ? 0 : 1;
      }
    }
    TEST_CHECK(different == 0);
  }

  // More characters than the largest texture holds: those without a place stay blank, and nothing is asked for until
  // something else is shown. Then all of it is there again.
  void restsWithAFullTexture(::test::SceneCapture& capture, std::chrono::microseconds budget) {
    TwoTexts many;
    many.budget = budget;
    many.textSize = 96;
    const auto show = [&](std::uint32_t first, std::uint32_t count) {
      many.lines.clear();
      for (std::uint32_t i = 0; i < count; ++i) {
        if (i % 20 == 0) {
          many.lines.emplace_back();
        }
        many.lines.back() += utf8(first + i);
      }
      many.changed = true;
      std::size_t draws = 0;
      do {
        many.markLayoutDirty();
        (void)capture.capture(many, 6000, 100, 1);
        TEST_CHECK(++draws <= 4000);
      } while (many.painter.missing());
      TEST_CHECK(many.painter.whole());
      return many.quads();
    };
    const auto full = show(0x4E00, 1500);
    TEST_CHECK(many.painter.textureBytes() == 2048U * 2048U * 4U && full > 200 && full < 1400);
    many.markLayoutDirty();
    (void)capture.capture(many, 6000, 100, 1);
    TEST_CHECK(many.quads() == full && !many.painter.missing() && many.painter.whole());
    TEST_CHECK(show(0x6000, 100) == 100 + 7 + 3 + 1);
  }

  // The view asks for no more frames then, and draws the lines it is scrolled to whole.
  void restsWithMoreThanATextureHolds(::test::SceneCapture& capture) {
    std::string text;
    for (std::uint32_t i = 0; i < 6000; ++i) {
      text += utf8(0x4E00 + i) + ((i + 1) % 40 == 0 ? "\n" : "");
    }
    for (std::uint32_t i = 0; i < 50; ++i) {
      text += utf8(0xAC00 + i) + "\n";
    }
    Rig rig(capture, text);
    rig.width = 3000;
    rig.height = 2000;
    rig.scale = 2;
    rig.view->setTextSize(EngineEditorView::kMaxTextSize);
    const auto settle = [&] {
      (void)rig.frame();
      Rig::until([&] {
        rig.view->update();
        return rig.view->settled();
      });
      return rig.view->quads();
    };
    settle();
    TEST_CHECK(rig.view->textureBytes() == 2048U * 2048U * 4U);
    const auto asked = rig.framesAsked;
    for (int i = 0; i < 20; ++i) {
      rig.view->update();
    }
    TEST_CHECK(rig.framesAsked == asked && rig.view->settled());
    rig.view->scrollTo(0, rig.view->maxScrollY());
    const auto shown = settle();
    rig.view->setShown(false); // which lets the texture go
    rig.view->setShown(true);
    TEST_CHECK(rig.view->textureBytes() < 2048U * 2048U * 4U && shown > 20 && settle() == shown);
  }

  // More characters than one texture of the smallest size holds: it grows and everything is still drawn.
  void outgrowsTheTexture(::test::SceneCapture& capture) {
    std::string text;
    for (std::uint32_t c = 0x4E00; c < 0x4E00 + 450; ++c) {
      text += utf8(c) + ((c + 1) % 30 == 0 ? "\n" : "");
    }
    Rig rig(capture, text);
    rig.width = 900;
    rig.height = 700;
    const auto pixels = rig.settle();
    keep(pixels, "engine-editor-many", 1);
    TEST_CHECK(rig.view->textureBytes() > 256U * 256U * 4U && rig.view->textureBytes() <= 2048U * 2048U * 4U);
    const auto first = cell(rig, 0, 0);
    TEST_CHECK(
        inkIn(
            pixels, static_cast<int>(first.x), static_cast<int>(first.x + first.width), static_cast<int>(first.y),
            static_cast<int>(first.y + first.height)
        )
        > 5
    );
  }

  double milliseconds(std::chrono::steady_clock::duration span) {
    return std::chrono::duration<double, std::milli>(span).count();
  }

  // A large source file in a large pane: the time this side takes for a frame that builds its meshes, and from a key to
  // the frame that shows it.
  void isQuick(::test::SceneCapture& capture) {
    std::string text;
    for (int i = 0; i < 20000; ++i) {
      text += std::format("    let value_{} = compute(\"{}\", {}); // a remark about it\n", i, i, i * 7);
    }
    Rig rig(capture, text, "large.rs");
    rig.width = 1200;
    rig.height = 1000;
    rig.focus();
    rig.settle();
    std::vector<double> scrolls;
    for (int i = 0; i < 200; ++i) {
      rig.view->scrollTo(0, (i + 1) * 40.0);
      const auto start = std::chrono::steady_clock::now();
      rig.view->update();
      scrolls.push_back(milliseconds(std::chrono::steady_clock::now() - start));
      (void)rig.frame();
    }
    std::vector<double> frames;
    for (int i = 0; i < 40; ++i) {
      rig.view->scrollTo(0, (i + 1) * 43.0);
      const auto start = std::chrono::steady_clock::now();
      rig.view->update();
      (void)capture.capture(*rig.view, rig.width, rig.height, 1);
      frames.push_back(milliseconds(std::chrono::steady_clock::now() - start));
      Rig::pump();
    }
    rig.settle();
    std::vector<double> keys;
    for (int i = 0; i < 200; ++i) {
      const auto heard = rig.text->heard();
      const auto start = std::chrono::steady_clock::now();
      rig.key('a', 0, 'a');
      while (rig.text->heard() == heard) {
        g_main_context_iteration(nullptr, FALSE);
      }
      rig.view->update();
      keys.push_back(milliseconds(std::chrono::steady_clock::now() - start));
      (void)rig.frame();
    }
    const auto at = [](std::vector<double>& all, double share) {
      std::ranges::sort(all);
      return all[static_cast<std::size_t>(static_cast<double>(all.size() - 1) * share)];
    };
    std::println("{} rectangles in the meshes", rig.view->quads());
    std::println(
        "with software drawing and read-back: median {:.2f} ms, 95% {:.2f} ms", at(frames, 0.5), at(frames, 0.95)
    );
    std::println("frame median {:.3f} ms, key median {:.3f} ms", at(scrolls, 0.5), at(keys, 0.5));
    TEST_CHECK(TEST_WITHIN_BUDGET(at(scrolls, 0.95), 3.0));
    TEST_CHECK(TEST_WITHIN_BUDGET(at(keys, 0.95), 8.0));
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
  drawsRowsInTheirColors(*capture, 1);
  drawsRowsInTheirColors(*capture, 1.5F);
  placesEveryCharacter(*capture);
  numbersLines(*capture);
  marksLinesSelectionsAndCarets(*capture);
  scrolls(*capture);
  drawsOnlyWhatIsInView(*capture);
  restsAndLetsGo(*capture);
  readsInEveryPalette();
  selectsInReadableColors(*capture);
  followsThePointerWithoutALayout(*capture);
  followsThePalette(*capture);
  drawsMoreWithEachFrame(*capture);
  restsWithAFullTexture(*capture, EngineEditorView::kDrawBudget);
  restsWithAFullTexture(*capture, std::chrono::seconds(100));
  restsWithMoreThanATextureHolds(*capture);
  paintsRowsOfTwoTexts(*capture);
  for (const std::uint32_t count : {500U, 700U, 800U, 900U, 1000U, 1100U}) {
    growsWithinOneDraw(*capture, count);
  }
  outgrowsTheTexture(*capture);
  isQuick(*capture);
  return 0;
}
