#include "imaging/glyph_raster.h"
#include "test_check.h"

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
} // namespace

int main() {
  takesOneFont();
  return 0;
}
