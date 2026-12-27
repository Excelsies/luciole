#include "desktop_palette_fixtures.h"
#include "text_tile_view_rig.h"
#include "ui/controls/glyph_batch_node.h"
#include "ui/controls/row_painter.h"
#include "ui/controls/text_tile_view_style.h"
#include "ui/palette_file.h"

#include <array>
#include <chrono>
#include <cmath>
#include <print>
#include <string>
#include <utility>
#include <vector>

// The colors of selected rows, which follow the rule of the preview's own text, with no text engine.
namespace {
  using luciole::RowPainter;
  using luciole::incant::Token;
  using luciole::incant::TokenKind;
  using luciole::test::tiles::bytesOf;
  using luciole::test::tiles::distance;
  using luciole::test::tiles::testPalette;
  namespace fixtures = desktop_palette_fixtures;
  using Columns = RowPainter::Columns;

  bool same(const Color& a, const Color& b) { return distance(bytesOf(a), bytesOf(b)) == 0; }

  std::vector<std::pair<std::string, Palette>> palettes() {
    std::vector<std::pair<std::string, Palette>> all{
        {"built in, dark", luciole::defaultPalette(luciole::ColorScheme::Dark)},
        {"built in, light", luciole::defaultPalette(luciole::ColorScheme::Light)},
    };
    for (const auto& theme : fixtures::fixtures()) {
      all.emplace_back(theme.name, theme.palette);
    }
    return all;
  }

  // On the preview's own selection fill, a color keeps itself where it has the contrast it needs there, 4.5 for plain
  // text and 3.0 for all other, and is the palette's color for text on that fill where it has not.
  void readsOnTheSelectionInEveryPalette() {
    const auto before = palette;
    const auto all = palettes();
    TEST_CHECK(all.size() > 2);
    std::size_t kept = 0;
    std::size_t replaced = 0;
    for (const auto& [name, colors] : all) {
      setPalette(colors);
      const auto theme = luciole::text_tile_view::paletteTheme();
      RowPainter painter;
      painter.readPalette(std::array{colors.surfaceContainerLow, colors.surfaceContainer});
      const auto& fill = painter.selectionColor();
      TEST_CHECK(fill.a == 1.0F && same(fill, theme.selection));
      double least = 100;
      const auto follows = [&](const Color& own, const Color& selected, double floor) {
        const bool keeps = fixtures::ratio(own, fill) >= floor;
        TEST_CHECK(same(selected, keeps ? own : *theme.selectedText));
        const auto ratio = fixtures::ratio(selected, fill);
        TEST_CHECK(ratio >= floor);
        least = std::min(least, ratio);
        ++(keeps ? kept : replaced);
      };
      const auto& own = painter.colors();
      const auto& selected = painter.selectedColors();
      follows(own.plain, selected.plain, 4.5);
      follows(own.quiet, selected.quiet, 3.0);
      for (std::size_t kind = 0; kind < own.kinds.size(); ++kind) {
        // A name is in the color of plain text.
        follows(own.kinds[kind], selected.kinds[kind], kind == static_cast<std::size_t>(TokenKind::Name) ? 4.5 : 3.0);
      }
      std::println("{}: selected text has {:.2f} or more", name, least);
    }
    TEST_CHECK(kept > 0 && replaced > 0); // both happen in the palettes there are
    setPalette(before);
  }

  // One row, drawn as a view draws it.
  class OneRow final : public Node {
  public:
    OneRow() { m_batch = static_cast<GlyphBatchNode*>(addChild(std::make_unique<GlyphBatchNode>())); }
    RowPainter painter;
    std::string text;
    std::vector<Token> tokens;
    std::vector<Columns> selected;
    bool cut = false;

  protected:
    void doLayout(Renderer& renderer) override {
      m_batch->setSize(width(), height());
      painter.readPalette(std::array{colorForRole(ColorRole::SurfaceContainerLow)});
      (void)painter.setFont(renderer.textureManager(), 24, 1);
      (void)painter.draw(std::chrono::seconds(100), true, [this] {
        const luciole::editing::RowCells cells(text);
        painter.begin(*m_batch);
        painter.addRow(
            *m_batch, {.text = text, .cells = cells, .tokens = tokens, .cut = cut, .selected = selected}, 0, 0, width()
        );
        m_batch->end();
      });
    }

  private:
    GlyphBatchNode* m_batch = nullptr;
  };

  // Each character is in the color of what it stands on, the mark after a cut row and the sign of a character that is
  // not seen included.
  void colorsWhatIsSelected(::test::SceneCapture& capture) {
    const auto before = palette;
    auto distinct = testPalette();
    distinct.primaryContainer = rgbHex(0x606070);   // a comment is hard to read on it, plain text is not
    distinct.onPrimaryContainer = rgbHex(0xC0FFC0); // no other role has it
    setPalette(distinct);
    OneRow row;
    row.text = "MMMMMMMM\xE2\x80\x8BM"; // with a blank of no width, which a thin line shows
    row.tokens = {
        {.start = 0, .end = 6, .kind = TokenKind::Comment}, {.start = 11, .end = 12, .kind = TokenKind::Comment}
    };
    row.cut = true;
    ::test::GlPixels pixels;
    const auto ink = [&](std::uint32_t from, std::uint32_t to, const Color& color) {
      const auto wide = static_cast<std::uint32_t>(row.painter.cellWidth());
      std::size_t count = 0;
      for (int y = 0; y < row.painter.cellHeight(); ++y) {
        for (auto x = from * wide; x < to * wide; ++x) {
          count += distance(pixels.at(static_cast<int>(x), y), bytesOf(color)) <= 40 ? 1 : 0;
        }
      }
      return count;
    };
    const auto draw = [&](std::vector<Columns> selected) {
      row.selected = std::move(selected);
      row.markLayoutDirty();
      pixels = capture.capture(row, 400, 60, 1);
    };
    const auto& own = distinct.onSurfaceVariant;
    const auto& on = distinct.onPrimaryContainer;
    const auto& plain = distinct.onSurface;
    draw({});
    const auto columns = luciole::editing::RowCells(row.text).columns();
    TEST_CHECK(ink(0, 6, own) > 50 && ink(6, 8, plain) > 20 && ink(columns, columns + 1, own) > 0);
    TEST_CHECK(ink(0, columns + 1, on) == 0);

    // Two stretches of the comment: what is between them, and beside them, is as it was.
    draw({{.from = 1, .to = 2}, {.from = 3, .to = 5}});
    for (const auto& [from, to, selected] :
         {std::tuple{0U, 1U, false},
          {1U, 2U, true},
          {2U, 3U, false},
          {3U, 5U, true},
          {5U, 6U, false},
          {columns, columns + 1, false}}) {
      TEST_CHECK((ink(from, to, on) > 0) == selected && (ink(from, to, own) > 0) == !selected);
    }
    // Plain text is read on the selection, so it stays as it is.
    TEST_CHECK(ink(6, 8, plain) > 20);

    // To the end of the text the mark is beside the selection, and past the end it is in it.
    draw({{.from = 0, .to = columns}});
    TEST_CHECK(ink(0, 6, own) == 0 && ink(columns, columns + 1, own) > 0 && ink(columns, columns + 1, on) == 0);
    draw({{.from = 0, .to = RowPainter::kRowEnd}});
    TEST_CHECK(ink(0, 6, own) == 0 && ink(columns, columns + 1, own) == 0 && ink(columns, columns + 1, on) > 0);
    TEST_CHECK(ink(8, columns, own) == 0 && ink(8, columns, on) > 0);
    setPalette(before);
  }
} // namespace

int main() {
  readsOnTheSelectionInEveryPalette();
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return 77;
  }
  colorsWhatIsSelected(*capture);
  return 0;
}
