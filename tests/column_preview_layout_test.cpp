#include "test_check.h"
#include "ui/workbench/column_preview_layout.h"

#include <cmath>
#include <print>

// The picture's box in a Workbench preview slot and the pixels asked for it agree: the texture holds at least as
// many pixels as the box shows at the output scale and the zoom. Worked examples are computed by hand from the slot's
// width less 24 px of padding, an 11 px scrollbar and its gap. The box takes the slot's width whatever the slot's
// height is, and the page scrolls.
namespace {
  using luciole::columnImageLayout;

  bool near(float a, float b) { return std::fabs(a - b) < 0.01F; }

  // 460 - 24 - 11 = 425 wide; a portrait page is 425 * 842 / 595 = 601.4 high.
  void aPortraitPageTakesTheWidthAndItsOwnHeight() {
    const auto page = columnImageLayout(595, 842, 460, 1);
    TEST_CHECK(page.width == 425 && near(page.height, 601.43F));
    TEST_CHECK(page.pixels == 602);
    // A strip: 1000 by 3000 at 320 wide is 285 across and 855 high.
    const auto strip = columnImageLayout(1000, 3000, 320, 1);
    TEST_CHECK(strip.width == 285 && near(strip.height, 855));
    TEST_CHECK(strip.pixels == 855);
  }

  // The output scale and the zoom ask for as many times the pixels, the box staying as it is.
  void theScaleAndTheZoomAskForMorePixels() {
    const auto sharp = columnImageLayout(595, 842, 460, 2);
    TEST_CHECK(sharp.pixels == 1203 && near(sharp.height, 601.43F));
    const auto zoomed = columnImageLayout(595, 842, 460, 1, 2);
    TEST_CHECK(zoomed.pixels == 1203 && near(zoomed.height, 601.43F));
    const auto both = columnImageLayout(595, 842, 460, 1.5F, 0.5F);
    TEST_CHECK(both.pixels == 452); // 601.43 * 1.5 * 0.5 = 451.07, rounded up
    const auto odd = columnImageLayout(595, 842, 460, 1, 0);
    TEST_CHECK(odd.pixels == 602); // a zoom that is not positive counts as 1
  }

  void aLandscapePictureKeepsItsWidth() {
    const auto wide = columnImageLayout(1600, 900, 460, 1);
    TEST_CHECK(wide.width == 425 && near(wide.height, 239.06F) && wide.pixels == 425);
    const auto unknown = columnImageLayout(0, 0, 460, 1);
    TEST_CHECK(unknown.height == 96 && unknown.pixels == 425);
    const auto flat = columnImageLayout(4000, 10, 460, 1);
    TEST_CHECK(flat.height == 48); // never thinner than a strip a pointer can find
  }

  void theRequestNeverExceedsTheSideLimit() {
    const auto huge = columnImageLayout(100000, 100000, 4000, 4);
    TEST_CHECK(huge.pixels == luciole::kMaxPreviewImageSide);
    TEST_CHECK(columnImageLayout(595, 842, 460, 1, 100).pixels == luciole::kMaxPreviewImageSide);
  }
} // namespace

int main() {
  aPortraitPageTakesTheWidthAndItsOwnHeight();
  theScaleAndTheZoomAskForMorePixels();
  aLandscapePictureKeepsItsWidth();
  theRequestNeverExceedsTheSideLimit();
  std::println("column-preview-layout: all checks passed");
  return 0;
}
