#include "desktop_palette_fixtures.h"
#include "test_check.h"

#include <cmath>
#include <print>

// A share bar's track is SurfaceContainerHigh at rest and Surface on the row the pointer rests on, because a derived
// Hover sits within about 2% lightness of SurfaceContainerHigh. Chosen rows keep SurfaceContainerHigh, which the
// primary and secondary containers stand well apart from. Lightness is OKLab's L; 0.05 is a gap the eye keeps.
namespace {
  using namespace desktop_palette_fixtures;

  double oklabL(const Color& c) {
    const double r = linear(c.r);
    const double g = linear(c.g);
    const double b = linear(c.b);
    const double l = std::cbrt((0.4122214708 * r) + (0.5363325363 * g) + (0.0514459929 * b));
    const double m = std::cbrt((0.2119034982 * r) + (0.6806995451 * g) + (0.1073969566 * b));
    const double s = std::cbrt((0.0883024619 * r) + (0.2817188376 * g) + (0.6299787005 * b));
    return (0.2104542553 * l) + (0.7936177850 * m) - (0.0040720468 * s);
  }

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
