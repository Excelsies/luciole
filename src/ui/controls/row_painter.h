#pragma once

#include "editing/row_cells.h"
#include "incant/protocol.h"
#include "render/core/color.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>

class GlyphBatchNode;
class TextureManager;

namespace luciole {
  class GlyphAtlas;
  struct GlyphSlot;

  // Puts rows of colored text into glyph batches, one character to a cell. It knows nothing of the text the rows come
  // from, so rows of several texts can stand in one view, at any height. Coordinates are device pixels.
  //
  // A frame spends at most the budget given on characters that no view has drawn before, and always draws one of them;
  // missing() then tells that others were left out, and the same call in the next frame draws more of them.
  class RowPainter {
  public:
    struct Row {
      std::string_view text;
      const editing::RowCells& cells;
      std::span<const incant::Token> tokens; // text none covers is plain
      bool cut = false;                      // the text goes on, which a mark at its end shows
    };

    // Takes hold of the glyphs of a font; false when it has them already. release() lets them go, and the cells keep
    // their size.
    bool setFont(TextureManager& textures, double textSize, double scale);
    void release();
    bool ready() const noexcept { return m_atlas != nullptr; }
    // The texture went with its context.
    void forget();
    // Takes every color from the application's palette, again after each change of it. A color that is hard to read on
    // one of the colors `behind` the text moves toward the color of plain text until it is not.
    void readPalette(std::span<const Color> behind);

    // 0 before the first font.
    int cellWidth() const noexcept { return m_cellWidth; }
    int cellHeight() const noexcept { return m_cellHeight; }
    std::size_t textureBytes() const;
    const Color& color(incant::TokenKind kind) const { return m_colors.at(static_cast<std::size_t>(kind)); }
    const Color& plainColor() const noexcept { return m_plain; }
    const Color& quietColor() const noexcept { return m_quiet; }
    // Under selected text: the palette's color for it, weaker where text could not be read on it.
    const Color& selectionColor() const noexcept { return m_selection; }

    // Runs `build`, which fills every batch of the view from begin() to end(). A texture that grows voids what was put
    // in before, so `build` then runs again. False when there is no texture to draw from.
    template <typename Build> bool draw(std::chrono::microseconds budget, Build build) {
      if (!start(budget)) {
        return false;
      }
      for (int growth = 0; growth <= kMostGrowths; ++growth) {
        m_missing = false;
        mark();
        build();
        if (whole()) {
          break;
        }
      }
      mark(); // one that is still not whole shows more characters than the largest texture holds
      return true;
    }
    // Characters were left out of the last draw().
    bool missing() const noexcept { return m_missing; }
    // The batches filled last can still be drawn.
    bool whole() const;

    void begin(GlyphBatchNode& batch) const;
    // The row's text from `x` on, as far as it is seen between 0 and `width`.
    void addRow(GlyphBatchNode& batch, const Row& row, double x, double y, double width);
    // Text of one-cell characters, such as a line number.
    void addPlain(GlyphBatchNode& batch, std::string_view text, double x, double y, const Color& color);

  private:
    static constexpr int kMostGrowths = 3; // of the texture, from the smallest to the largest

    void readColors(std::span<const Color> behind);
    bool start(std::chrono::microseconds budget);
    void mark();
    const GlyphSlot* glyph(std::string_view character, std::uint32_t cells);

    std::shared_ptr<GlyphAtlas> m_atlas;
    double m_textSize = 0;
    double m_scale = 1;
    int m_cellWidth = 0;
    int m_cellHeight = 0;
    bool m_missing = false;
    std::uint64_t m_generation = 0; // of the texture the batches were filled from
    std::chrono::microseconds m_budget{0};
    std::optional<std::chrono::steady_clock::time_point> m_until; // set by the first new character of a draw
    std::array<Color, 14> m_colors{};                             // by TokenKind
    Color m_plain;
    Color m_quiet;
    Color m_selection;
  };
} // namespace luciole
