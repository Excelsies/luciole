#include "ui/controls/row_painter.h"

#include "editing/unseen.h"
#include "imaging/text_tile_renderer.h"
#include "ui/color_mix.h"
#include "ui/controls/glyph_atlas.h"
#include "ui/controls/glyph_batch_node.h"
#include "ui/palette.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace luciole {
  namespace {
    constexpr std::string_view kMore = "…"; // after a line that was cut
  } // namespace

  bool RowPainter::setFont(TextureManager& textures, double textSize, double scale) {
    if (m_atlas && textSize == m_textSize && scale == m_scale) {
      return false;
    }
    m_atlas = GlyphAtlas::shared(textures, textSize, scale);
    m_textSize = textSize;
    m_scale = scale;
    m_cellWidth = m_atlas->raster().cellWidth();
    m_cellHeight = m_atlas->raster().cellHeight();
    return true;
  }

  void RowPainter::release() { m_atlas.reset(); }

  void RowPainter::forget() {
    if (m_atlas) {
      m_atlas->forget();
    }
  }

  std::size_t RowPainter::textureBytes() const { return m_atlas ? m_atlas->bytes() : 0; }

  void RowPainter::readPalette(std::span<const Color> behind) {
    using incant::TokenKind;
    const auto plain = colorForRole(ColorRole::OnSurface);
    const auto from = [&](const Color& color) { return readableColor(color, plain, behind); };
    m_colors.plain = plain;
    m_colors.quiet = from(colorForRole(ColorRole::OnSurfaceVariant));
    const auto primary = colorForRole(ColorRole::Primary);
    const auto secondary = colorForRole(ColorRole::Secondary);
    const auto tertiary = colorForRole(ColorRole::Tertiary);
    // The palette has three hues. A kind close to another one takes its hue, nearer to the color of plain text.
    const auto softer = [&](const Color& color) { return mixOklab(color, plain, 0.45F); };
    const auto set = [&](TokenKind kind, const Color& color) {
      m_colors.kinds.at(static_cast<std::size_t>(kind)) = from(color);
    };
    set(TokenKind::Comment, m_colors.quiet);
    set(TokenKind::String, tertiary);
    set(TokenKind::Escape, secondary);
    set(TokenKind::Number, secondary);
    set(TokenKind::Keyword, primary);
    set(TokenKind::Type, softer(secondary));
    set(TokenKind::Function, softer(primary));
    set(TokenKind::Constant, secondary);
    set(TokenKind::Name, plain);
    set(TokenKind::Property, softer(tertiary));
    set(TokenKind::Annotation, softer(primary));
    set(TokenKind::Directive, primary);
    set(TokenKind::Operator, m_colors.quiet);
    set(TokenKind::Punctuation, m_colors.quiet);

    m_selection = colorForRole(ColorRole::PrimaryContainer);
    m_selection.a = 1.0F;
    const auto on = [&](const Color& own, bool isPlain) {
      return selectedTextColor(own, isPlain, m_selection, colorForRole(ColorRole::OnPrimaryContainer));
    };
    m_selectedColors.plain = on(m_colors.plain, true);
    m_selectedColors.quiet = on(m_colors.quiet, false);
    for (std::size_t kind = 0; kind < m_colors.kinds.size(); ++kind) {
      const bool name = kind == static_cast<std::size_t>(TokenKind::Name); // drawn as plain text
      m_selectedColors.kinds.at(kind) = on(m_colors.kinds.at(kind), name);
    }
  }

  bool RowPainter::start(std::chrono::microseconds budget, bool changed) {
    m_budget = budget;
    m_until.reset();
    m_full = false;
    m_mayStartOver = m_mayStartOver || changed;
    return m_atlas && m_atlas->ready();
  }

  void RowPainter::mark() { m_generation = m_atlas->generation(); }

  bool RowPainter::whole() const { return m_atlas && m_generation == m_atlas->generation(); }

  void RowPainter::begin(GlyphBatchNode& batch) const { batch.begin(m_atlas->texture().id, m_atlas->white(), m_scale); }

  const GlyphSlot* RowPainter::glyph(std::string_view character, std::uint32_t cells, std::uint8_t face) {
    if (const auto* slot = m_atlas->find(character, cells, face)) {
      return slot;
    }
    if (m_full) {
      return nullptr;
    }
    // The time starts with the first one, so that every draw adds at least that.
    const auto now = std::chrono::steady_clock::now();
    if (!m_until) {
      m_until = now + m_budget;
    } else if (now >= *m_until) {
      m_missing = true;
      return nullptr;
    }
    const auto generation = m_atlas->generation();
    const auto bytes = m_atlas->bytes();
    const auto* slot = m_atlas->add(character, cells, m_mayStartOver, face);
    if (m_atlas->generation() != generation && m_atlas->bytes() == bytes) {
      m_mayStartOver = false;
    }
    m_full = slot == nullptr;
    return slot;
  }

  void RowPainter::addRow(GlyphBatchNode& batch, const Row& row, double x, double y, double width) {
    const double cellWide = m_cellWidth;
    const auto columnOf = [&](double at) {
      return static_cast<std::uint32_t>(std::clamp(at / cellWide, 0.0, static_cast<double>(row.cells.columns())));
    };
    // One cell more on each side: a character may reach out of its cell.
    const auto first = columnOf(std::floor(-x) - cellWide);
    const auto last = columnOf(-x + width + (2 * cellWide));
    const auto colorsAt = [&](std::uint32_t column) -> const Colors& {
      const auto stretch = std::ranges::upper_bound(row.selected, column, {}, &Columns::to);
      return stretch != row.selected.end() && stretch->from <= column ? m_selectedColors : m_colors;
    };
    auto token = row.tokens.begin();
    auto styled = row.styled.begin();
    for (const auto& cell : row.cells.between(first, last)) {
      const auto character = row.text.substr(cell.byte, cell.end - cell.byte);
      if (character == " " || character == "\t") {
        continue;
      }
      while (token != row.tokens.end() && token->end <= cell.byte) {
        ++token;
      }
      const bool covered = token != row.tokens.end() && token->start <= cell.byte;
      while (styled != row.styled.end() && styled->to <= cell.byte) {
        ++styled;
      }
      const bool restyled = styled != row.styled.end() && styled->from <= cell.byte;
      const auto other = editing::drawnOtherwise(row.text, cell.byte, cell.end, row.next);
      if (cell.cells == 0 || (other && other->hides)) {
        // A line where the next character starts tells of what has no room of its own.
        const auto end = cell.column + cell.cells;
        batch.addRect(x + (end * cellWide), y, std::max(1.0, std::round(m_scale)), m_cellHeight, colorsAt(end).quiet);
      }
      if (cell.cells == 0) {
        continue;
      }
      const auto shown = other ? std::string_view(other->text) : character;
      const bool stands = other && other->stands;
      if (shown == " " || shown == "\t") {
        continue;
      }
      if (const auto* slot = glyph(shown, cell.cells, restyled ? styled->face : 0)) {
        const auto& colors = colorsAt(cell.column);
        const auto& color = stands ? colors.quiet
            : covered && !restyled ? colors.kinds.at(static_cast<std::size_t>(token->kind))
                                   : colors.plain;
        batch.addGlyph(*slot, x + (cell.column * cellWide), y, color);
      }
    }
    if (row.cut) {
      if (const auto* slot = glyph(kMore, 1)) {
        batch.addGlyph(*slot, x + (row.cells.columns() * cellWide), y, colorsAt(row.cells.columns()).quiet);
      }
    }
  }

  void RowPainter::addPlain(GlyphBatchNode& batch, std::string_view text, double x, double y, const Color& color) {
    for (std::size_t i = 0; i < text.size(); ++i) {
      if (const auto* slot = glyph(text.substr(i, 1), 1)) {
        batch.addGlyph(*slot, x + (static_cast<double>(i) * m_cellWidth), y, color);
      }
    }
  }
} // namespace luciole
