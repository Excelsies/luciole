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
  // missing() then tells that others were left out, and the same call in the next frame draws more of them. Where the
  // largest texture does not hold all that is shown, those without a place stay blank until what is shown changes.
  class RowPainter {
  public:
    // Columns [from, to) of a row that are selected. One that goes on past the row's end has kRowEnd there.
    struct Columns {
      std::uint32_t from = 0;
      std::uint32_t to = 0;
      bool operator==(const Columns&) const = default;
    };
    static constexpr std::uint32_t kRowEnd = UINT32_MAX;

    // Bytes [from, to) of a row drawn as styled plain text.
    struct Styled {
      std::uint32_t from = 0;
      std::uint32_t to = 0;
      std::uint8_t face = 0; // GlyphFace bits
      bool code = false;     // the caller shades it
    };

    struct Row {
      std::string_view text;
      const editing::RowCells& cells;
      std::span<const incant::Token> tokens; // text none covers is plain
      bool cut = false;                      // the text goes on, which a mark at its end shows
      // The text of the row it goes on in.
      std::string_view next = {}; // NOLINT(readability-redundant-member-init)
      // What stands on the selection, from the left; the caller draws the fill.
      std::span<const Columns> selected = {}; // NOLINT(readability-redundant-member-init)
      // From the left; they stand over the tokens' colors.
      std::span<const Styled> styled = {}; // NOLINT(readability-redundant-member-init)
    };

    struct Colors {
      std::array<Color, 14> kinds{}; // by TokenKind
      Color plain;
      Color quiet;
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
    const Color& color(incant::TokenKind kind) const { return m_colors.kinds.at(static_cast<std::size_t>(kind)); }
    const Color& plainColor() const noexcept { return m_colors.plain; }
    const Color& quietColor() const noexcept { return m_colors.quiet; }
    const Colors& colors() const noexcept { return m_colors; }
    // Under selected text, and the colors on it: those above that can be read there, and the palette's color for text
    // on this fill in place of the others, as in the preview's own text.
    const Color& selectionColor() const noexcept { return m_selection; }
    const Colors& selectedColors() const noexcept { return m_selectedColors; }

    // Runs `build`, which fills every batch of the view from begin() to end(). A texture that starts over voids what
    // was put in before, so `build` then runs again. `changed` tells that the view shows something else than in the
    // last draw: a full texture starts over once for that. False when there is no texture to draw from.
    template <typename Build> bool draw(std::chrono::microseconds budget, bool changed, Build build) {
      if (!start(budget, changed)) {
        return false;
      }
      for (int again = 0; again <= kMostStarts; ++again) {
        m_missing = false;
        mark();
        build();
        if (whole()) {
          break;
        }
      }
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
    static constexpr int kMostStarts = 4; // of the texture in one draw: three to grow, and one at its largest

    bool start(std::chrono::microseconds budget, bool changed);
    void mark();
    const GlyphSlot* glyph(std::string_view character, std::uint32_t cells, std::uint8_t face = 0);

    std::shared_ptr<GlyphAtlas> m_atlas;
    double m_textSize = 0;
    double m_scale = 1;
    int m_cellWidth = 0;
    int m_cellHeight = 0;
    bool m_missing = false;
    bool m_full = false;            // no character has found room since the draw began
    bool m_mayStartOver = false;    // the texture, for what is shown now
    std::uint64_t m_generation = 0; // of the texture the batches were filled from
    std::chrono::microseconds m_budget{0};
    std::optional<std::chrono::steady_clock::time_point> m_until; // set by the first new character of a draw
    Colors m_colors;
    Colors m_selectedColors;
    Color m_selection;
  };
} // namespace luciole
