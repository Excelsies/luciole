#include "desktop_palette_fixtures.h"
#include "test_check.h"

#include <print>

// A share bar's track is SurfaceContainerHigh on a plain row and Surface on a row with a fill (the pointer's Hover, a
// linked PrimaryContainer, a followed SecondaryContainer). The track and the bar's own Primary fill must both stand
// apart from each of those fills in every fixture, including the one a theme gives its own hover color.
namespace {
  using namespace desktop_palette_fixtures;

  void trackAndBarStandApartFromRowFills() {
    bool all = true;
    for (const auto& fixture : fixtures()) {
      const auto& p = fixture.palette;
      const std::pair<const char*, Color> fills[] = {
          {"Hover", p.hover},
          {"PrimaryContainer", p.primaryContainer},
          {"SecondaryContainer", p.secondaryContainer},
      };
      std::print("{}: Surface, Primary, High (contrast/hue gap)", fixture.name);
      for (const auto& [name, fill] : fills) {
        std::print(
            " | {} {:.2f}/{:.3f} {:.2f}/{:.3f} {:.2f}/{:.3f}", name, ratio(p.surface, fill), hueGap(p.surface, fill),
            ratio(p.primary, fill), hueGap(p.primary, fill), ratio(p.surfaceContainerHigh, fill),
            hueGap(p.surfaceContainerHigh, fill)
        );
        all = all && standsApart(p.surface, fill) && standsApart(p.primary, fill);
      }
      std::println("");
    }
    TEST_CHECK(all);
  }
} // namespace

int main() {
  trackAndBarStandApartFromRowFills();
  std::println("desktop palette track checks passed");
  return 0;
}
