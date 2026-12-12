#include "desktop_palette_fixtures.h"
#include "test_check.h"

#include <cmath>
#include <print>

// A share bar's track is SurfaceContainerHigh at rest and Surface on the row the pointer rests on, because a derived
// Hover sits within about 2% lightness of SurfaceContainerHigh. Chosen rows keep SurfaceContainerHigh, which the
// primary and secondary containers stand well apart from. Lightness is OKLab's L; 0.05 is a gap the eye keeps.
namespace {
  using namespace desktop_palette_fixtures;

  void trackStaysApartFromRowFills() {
    constexpr double kGap = 0.05;
    for (const auto& fixture : fixtures()) {
      const auto& p = fixture.palette;
      const auto apart = [](const Color& a, const Color& b) { return std::abs(oklabL(a) - oklabL(b)) >= kGap; };
      std::println(
          "{}: Surface/Hover {:.4f}, High/Hover {:.4f}, High/PrimaryContainer {:.4f}", fixture.name,
          std::abs(oklabL(p.surface) - oklabL(p.hover)), std::abs(oklabL(p.surfaceContainerHigh) - oklabL(p.hover)),
          std::abs(oklabL(p.surfaceContainerHigh) - oklabL(p.primaryContainer))
      );
      TEST_CHECK(apart(p.surface, p.hover));
      TEST_CHECK(apart(p.surfaceContainerHigh, p.primaryContainer));
      TEST_CHECK(apart(p.surfaceContainerHigh, p.secondaryContainer));
    }
  }
} // namespace

int main() {
  trackStaysApartFromRowFills();
  std::println("desktop palette track checks passed");
  return 0;
}
