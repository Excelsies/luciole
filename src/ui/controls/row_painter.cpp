#include "ui/controls/row_painter.h"

#include "ui/color_mix.h"
#include "ui/controls/glyph_atlas.h"
#include "ui/controls/glyph_batch_node.h"
#include "ui/palette.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace luciole {
  namespace {
    constexpr std::string_view kMore = "…";   // after a line that was cut
    constexpr std::uint32_t kMostOfOne = 255; // bytes of a character and its marks

    // Whether `mark` is one without a cell that is drawn with the character before it.
    bool joins(std::string_view text, const editing::RowCell& character, const editing::RowCell& mark) {
      return mark.cells == 0
          && mark.end - character.byte <= kMostOfOne
          && editing::standInFor(text.substr(mark.byte, mark.end - mark.byte)).empty();
    }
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
    readColors(behind);
    // Selected text is read as well: the selection is as strong as the colors allow, and where it would hardly be seen
    // then, the colors give way.
    constexpr int kSteps = 16;
    constexpr float kSeen = 0.045F;
    const auto surface = colorForRole(ColorRole::SurfaceContainerLow);
    const auto container = colorForRole(ColorRole::PrimaryContainer);
    m_selection = container;
    for (int step = kSteps - 1; step > 0; --step) {
      const auto weaker = mixOklab(surface, container, static_cast<float>(step) / kSteps);
      if (std::ranges::all_of(m_colors, [&](const Color& color) { return contrastRatio(color, m_selection) >= 4.5F; })
          || oklabDistance(weaker, surface) < kSeen) {
        break;
      }
      m_selection = weaker;
    }
    std::vector<Color> all(behind.begin(), behind.end());
    all.push_back(m_selection);
    readColors(all);
  }

  void RowPainter::readColors(std::span<const Color> behind) {
    using incant::TokenKind;
    m_plain = colorForRole(ColorRole::OnSurface);
    const auto from = [&](const Color& color) { return readableColor(color, m_plain, behind); };
    m_quiet = from(colorForRole(ColorRole::OnSurfaceVariant));
    const auto primary = colorForRole(ColorRole::Primary);
    const auto secondary = colorForRole(ColorRole::Secondary);
    const auto tertiary = colorForRole(ColorRole::Tertiary);
    // The palette has three hues. A kind close to another one takes its hue, nearer to the color of plain text.
    const auto softer = [&](const Color& color) { return mixOklab(color, m_plain, 0.45F); };
    const auto set = [&](TokenKind kind, const Color& color) {
      m_colors.at(static_cast<std::size_t>(kind)) = from(color);
    };
    set(TokenKind::Comment, m_quiet);
    set(TokenKind::String, tertiary);
    set(TokenKind::Escape, secondary);
    set(TokenKind::Number, secondary);
    set(TokenKind::Keyword, primary);
    set(TokenKind::Type, softer(secondary));
    set(TokenKind::Function, softer(primary));
    set(TokenKind::Constant, secondary);
    set(TokenKind::Name, m_plain);
    set(TokenKind::Property, softer(tertiary));
    set(TokenKind::Annotation, softer(primary));
    set(TokenKind::Directive, primary);
    set(TokenKind::Operator, m_quiet);
    set(TokenKind::Punctuation, m_quiet);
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

  const GlyphSlot* RowPainter::glyph(std::string_view character, std::uint32_t cells) {
    if (const auto* slot = m_atlas->find(character, cells)) {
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
    const auto* slot = m_atlas->add(character, cells, m_mayStartOver);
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
    auto token = row.tokens.begin();
    const auto cells = row.cells.between(first, last);
    for (std::size_t i = 0; i < cells.size(); ++i) {
      auto cell = cells[i];
      auto character = row.text.substr(cell.byte, cell.end - cell.byte);
      if (character == " " || character == "\t") {
        continue;
      }
      while (token != row.tokens.end() && token->end <= cell.byte) {
        ++token;
      }
      const bool covered = token != row.tokens.end() && token->start <= cell.byte;
      const auto standIn = editing::standInFor(character);
      if (cell.cells == 0 && !standIn.empty()) {
        // It has no room of its own, so a line between its neighbors tells of it.
        batch.addRect(x + (cell.column * cellWide), y, std::max(1.0, std::round(m_scale)), m_cellHeight, m_quiet);
        continue;
      }
      // Marks without a cell are drawn as one with the character they belong to, so that the font sets them.
      while (standIn.empty() && i + 1 < cells.size() && joins(row.text, cell, cells[i + 1])) {
        cell.end = cells[++i].end;
        character = row.text.substr(cell.byte, cell.end - cell.byte);
      }
      const auto* slot = glyph(standIn.empty() ? character : std::string_view(standIn), std::max(1U, cell.cells));
      if (slot != nullptr) {
        const auto& color = !standIn.empty() ? m_quiet
            : covered                        ? m_colors.at(static_cast<std::size_t>(token->kind))
                                             : m_plain;
        const auto column = cell.cells == 0 && cell.column > 0 ? cell.column - 1 : cell.column;
        batch.addGlyph(*slot, x + (column * cellWide), y, color);
      }
    }
    if (row.cut) {
      if (const auto* slot = glyph(kMore, 1)) {
        batch.addGlyph(*slot, x + (row.cells.columns() * cellWide), y, m_quiet);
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
