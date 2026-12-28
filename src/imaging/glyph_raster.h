#pragma once

#include "fs/gio_ptr.h"
#include "imaging/text_tile_lines.h"

#include <cstdint>
#include <pango/pangocairo.h>
#include <string>
#include <string_view>
#include <vector>

// Draws single characters of the code font as small pictures, for text put together from cells on the GPU.
namespace luciole {
  struct GlyphImage {
    int width = 0; // device pixels; 0 for a character that draws nothing
    int height = 0;
    int left = 0; // of the picture's top left from the cell's, may be negative
    int top = 0;
    bool colored = false;           // a color font drew it: its own colors stay whatever color the text has
    std::vector<std::uint8_t> rgba; // premultiplied, top row first; white where the text color goes
  };

  // How a character is set, as bits.
  struct GlyphFace {
    static constexpr std::uint8_t kBold = 1;
    static constexpr std::uint8_t kItalic = 2;
  };

  class GlyphRaster {
  public:
    // A font size in logical pixels and the device pixels of one; both are clamped as TextTileRenderer clamps them.
    GlyphRaster(double textSize, double scale, const std::string& family = "monospace");

    // Of one cell, in whole device pixels, at least 1.
    int cellWidth() const noexcept { return m_cellWidth; }
    int cellHeight() const noexcept { return m_cellHeight; }
    // From the cell's top.
    int baseline() const noexcept { return m_baseline; }

    // One character in `cells` cells: centered in them when the font sets it narrower, made smaller when it is wider.
    // What reaches out of a frame of one cell around is cut off.
    GlyphImage draw(std::string_view character, std::uint32_t cells, std::uint8_t face = 0) const;

  private:
    GioPtr<PangoContext> m_context;
    text_tiles::FontPtr m_font;
    int m_cellWidth = 1;
    int m_cellHeight = 1;
    int m_baseline = 1;
  };
} // namespace luciole
