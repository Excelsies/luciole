#include "desktop_palette_fixtures.h"
#include "test_check.h"

#include <cstdlib>
#include <format>
#include <print>
#include <string>
#include <string_view>

// A derived Hover is the fill under the pointer in every list and instrument, so it must stand apart from the
// surface and from the four surface containers a row can rest on. Two fills stand apart when their WCAG contrast is
// at least 1.2: a fill is a large area, so it shows at a lower ratio than the 1.25 the palette asks of a thin line,
// and the case that was invisible in a window measured 1.03. Fills of equal lightness also stand apart at 0.08 in
// the OKLab hue plane. OKLab lightness is not used: it overstates steps near black, where a 5-level step reads as
// 0.11. The accent containers are printed, not asserted: on a dark surface the derived tertiary container is the
// Hover itself and lies within 0.03 of the primary and secondary containers.
namespace {
  using namespace desktop_palette_fixtures;

  constexpr double kTextFloor = 4.5;

  // The Surface and the four surface containers are the fills a row rests on. A hover color the theme names is the
  // theme's own choice and is only printed.
  void hoverStandsApart() {
    bool all = true;
    for (const auto& fixture : fixtures()) {
      const auto& p = fixture.palette;
      const std::pair<const char*, Color> rest[] = {
          {"Surface", p.surface},           {"Low", p.surfaceContainerLow},         {"Container", p.surfaceContainer},
          {"High", p.surfaceContainerHigh}, {"Highest", p.surfaceContainerHighest},
      };
      const std::pair<const char*, Color> chosen[] = {
          {"Primary", p.primaryContainer},
          {"Secondary", p.secondaryContainer},
          {"Tertiary", p.tertiaryContainer},
          {"Error", p.errorContainer},
      };
      std::print("{}{}: hover {}", fixture.name, fixture.hoverGiven ? " (theme hover)" : "", hex(p.hover));
      bool apart = true;
      for (const auto& [name, color] : rest) {
        std::print(" | {} {:.2f}/{:.3f}", name, ratio(p.hover, color), hueGap(p.hover, color));
        apart = apart && standsApart(p.hover, color);
      }
      for (const auto& [name, color] : chosen) {
        std::print(" | {}C {:.2f}/{:.3f}", name, ratio(p.hover, color), hueGap(p.hover, color));
      }
      std::println("");
      all = all && (apart || fixture.hoverGiven) && ratio(p.onHover, p.hover) >= kTextFloor;
    }
    TEST_CHECK(all);
  }

  const Fixture& fixtureNamed(std::string_view name) {
    static const auto all = fixtures();
    for (const auto& fixture : all) {
      if (fixture.name == name) {
        return fixture;
      }
    }
    TEST_CHECK(false);
    std::abort();
  }

  // A theme's hover text is used only with the theme's own hover fill, or when it reads on the Hover actually used.
  void hoverTextFollowsTheFill() {
    const auto& textOnly = fixtureNamed("hover text only").palette;
    TEST_CHECK(hex(textOnly.onHover) != "2b3036"); // the theme's text does not read on the derived Hover
    TEST_CHECK(ratio(textOnly.onHover, textOnly.hover) >= kTextFloor);
    const auto& fillOnly = fixtureNamed("hover fill only").palette;
    TEST_CHECK(hex(fillOnly.hover) == "3d5a73");
    TEST_CHECK(ratio(fillOnly.onHover, fillOnly.hover) >= kTextFloor);
    const auto& both = fixtureNamed("measured dark").palette; // the fill and the text the theme names
    TEST_CHECK(hex(both.hover) == "7fd6c2" && hex(both.onHover) == "0f0c14");
  }
} // namespace

int main() {
  hoverStandsApart();
  hoverTextFollowsTheFill();
  std::println("desktop palette hover checks passed");
  return 0;
}
