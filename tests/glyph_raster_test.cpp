#include "imaging/glyph_raster.h"
#include "imaging/text_tile_lines.h"
#include "test_check.h"

#include <array>
#include <pango/pangocairo.h>
#include <string>

namespace {
  // A letter with its mark is drawn from one font also where the first font found for the letter does not have the
  // mark, which would draw the two apart and all of it small.
  void takesOneFont() {
    const luciole::GlyphRaster raster(14, 2, "monospace");
    // Tamil: pa and ta, alone and with the mark that takes their vowel away.
    const auto high = [&](std::string_view character) { return raster.draw(character, 1).height; };
    TEST_CHECK(high("\u0BAA\u0BCD") * 10 >= high("\u0BAA") * 9);
    TEST_CHECK(high("\u0B9F\u0BCD") * 10 >= high("\u0B9F") * 9);
  }

  // One that is in one piece anyway keeps the font that the text's leads to. The name of its language may lead to
  // another one, as it does for the Coptic letters among those of Greek.
  void keepsTheFont() {
    namespace tiles = luciole::text_tiles;
    const luciole::GlyphRaster raster(14, 2, "monospace");
    const auto context = tiles::contextOf(pango_cairo_font_map_get_default());
    const auto font = tiles::fontOf("monospace", tiles::emOf(14, 12, 2), false);
    for (char32_t c = 0x03E2; c <= 0x03EF; ++c) {
      std::array<char, 6> bytes{};
      const std::string letter(bytes.data(), static_cast<std::size_t>(g_unichar_to_utf8(c, bytes.data())));
      const auto layout = tiles::plainLayout(context.get(), font.get(), letter);
      PangoRectangle ink{};
      pango_layout_get_pixel_extents(layout.get(), &ink, nullptr);
      const auto drawn = raster.draw(letter, 2); // with a pixel around it
      TEST_CHECK(std::abs(drawn.width - 2 - ink.width) <= 1 && std::abs(drawn.height - 2 - ink.height) <= 1);
    }
  }
} // namespace

int main() {
  takesOneFont();
  keepsTheFont();
  return 0;
}
