#include "desktop_palette_fixtures.h"
#include "render/core/color.h"
#include "temp_folder.h"
#include "test_check.h"
#include "ui/desktop_palette.h"
#include "ui/palette_file.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <print>
#include <string>
#include <string_view>
#include <vector>

namespace {
  using namespace desktop_palette_fixtures;

  struct Pair {
    const char* name;
    Color text;
    Color fill;
    double minimum;
  };

  std::vector<Pair> floors(const Palette& p) {
    return {
        {"on_primary/primary", p.onPrimary, p.primary, 4.5},
        {"on_secondary/secondary", p.onSecondary, p.secondary, 4.5},
        {"on_tertiary/tertiary", p.onTertiary, p.tertiary, 4.5},
        {"on_error/error", p.onError, p.error, 4.5},
        {"on_hover/hover", p.onHover, p.hover, 4.5},
        {"on_primary_container/primary_container", p.onPrimaryContainer, p.primaryContainer, 4.5},
        {"on_secondary_container/secondary_container", p.onSecondaryContainer, p.secondaryContainer, 4.5},
        {"on_tertiary_container/tertiary_container", p.onTertiaryContainer, p.tertiaryContainer, 4.5},
        {"on_error_container/error_container", p.onErrorContainer, p.errorContainer, 4.5},
        {"on_surface/surface", p.onSurface, p.surface, 4.5},
        {"on_surface/surface_container_low", p.onSurface, p.surfaceContainerLow, 4.5},
        {"on_surface/surface_container", p.onSurface, p.surfaceContainer, 4.5},
        {"on_surface/surface_container_high", p.onSurface, p.surfaceContainerHigh, 4.5},
        {"on_surface/surface_container_highest", p.onSurface, p.surfaceContainerHighest, 4.5},
        {"on_surface_variant/surface", p.onSurfaceVariant, p.surface, 3.0},
        {"on_surface_variant/surface_container", p.onSurfaceVariant, p.surfaceContainer, 3.0},
        {"on_surface_variant/surface_container_highest", p.onSurfaceVariant, p.surfaceContainerHighest, 3.0},
        {"on_surface_variant/primary_container", p.onSurfaceVariant, p.primaryContainer, 3.0},
        {"on_surface_variant/surface_container_high", p.onSurfaceVariant, p.surfaceContainerHigh, 3.0},
        {"secondary/surface", p.secondary, p.surface, 3.0},
        {"tertiary/surface", p.tertiary, p.surface, 3.0},
        {"outline_variant/surface", p.outlineVariant, p.surface, 1.25},
        {"outline_variant/surface_container", p.outlineVariant, p.surfaceContainer, 1.25},
    };
  }

  void testContrastFloors() {
    for (const auto& fixture : fixtures()) {
      std::println("{}", fixture.name);
      for (const auto& pair : floors(fixture.palette)) {
        const double got = ratio(pair.text, pair.fill);
        std::println("  {:<46} {:6.2f} (min {:.2f})", pair.name, got, pair.minimum);
        if (got < pair.minimum) {
          std::println("  FAILED {} for {}", pair.name, fixture.name);
        }
        TEST_CHECK(got >= pair.minimum);
      }
      const auto& p = fixture.palette;
      std::println(
          "  on_surface {:.2f}, on_surface_variant {:.2f} on the surface", ratio(p.onSurface, p.surface),
          ratio(p.onSurfaceVariant, p.surface)
      );
    }
  }

  double distanceFromSurface(const Palette& p, const Color& color) {
    // Lightness distance is enough to order tints of one surface: they differ mostly in lightness.
    return std::abs(luminance(color) - luminance(p.surface));
  }

  void testContainersAreOrdered() {
    for (const auto& fixture : fixtures()) {
      const auto& p = fixture.palette;
      const double low = distanceFromSurface(p, p.surfaceContainerLow);
      const double base = distanceFromSurface(p, p.surfaceContainer);
      const double high = distanceFromSurface(p, p.surfaceContainerHigh);
      const double highest = distanceFromSurface(p, p.surfaceContainerHighest);
      TEST_CHECK(0.0 < low && low < base && base < high && high < highest);
    }
  }

  void testVariantFollowsTheColors() {
    for (const auto& fixture : fixtures()) {
      const auto& p = fixture.palette;
      TEST_CHECK((luminance(p.surface) < luminance(p.onSurface)) == fixture.dark);
      // A role with nothing to derive from takes the built-in value of the variant found.
      const auto builtIn =
          luciole::defaultPalette(fixture.dark ? luciole::ColorScheme::Dark : luciole::ColorScheme::Light);
      if (fixture.name == "minimal dark" || fixture.name == "minimal light") {
        TEST_CHECK(p.error == builtIn.error);
      }
      TEST_CHECK(p.scrim == hex("#000000"));
    }
  }

  // Mid-gray text on a mid-gray surface with a black accent: no step toward the text color reads on all three fills,
  // and black, the better choice on the surface alone, would read 2.27:1 on the selected-row fill.
  void testVariantFallbackReadsOnEveryFill() {
    const auto p = fromCss(
        "@define-color window_bg_color #777777;\n@define-color window_fg_color #222222;\n"
        "@define-color accent_bg_color #000000;\n"
    );
    TEST_CHECK(p.onSurfaceVariant == hex("#ffffff"));
    TEST_CHECK(ratio(p.onSurfaceVariant, p.surface) >= 3.0);
    TEST_CHECK(ratio(p.onSurfaceVariant, p.surfaceContainerHighest) >= 3.0);
    TEST_CHECK(ratio(p.onSurfaceVariant, p.primaryContainer) >= 3.0);
  }

  void testRequiredNames() {
    const GtkColorTable full{
        {"window_bg_color", hex("#101010")}, {"window_fg_color", hex("#eeeeee")}, {"accent_bg_color", hex("#3584e4")}
    };
    TEST_CHECK(luciole::desktopPalette(full).has_value());
    for (const auto* missing : {"window_bg_color", "window_fg_color", "accent_bg_color"}) {
      auto partial = full;
      partial.erase(missing);
      TEST_CHECK(!luciole::desktopPalette(partial).has_value());
    }
    TEST_CHECK(!luciole::desktopPalette({}).has_value());
  }

  GtkColorTable base() {
    return {
        {"window_bg_color", hex("#101820")}, {"window_fg_color", hex("#e8eef4")}, {"accent_bg_color", hex("#5599dd")}
    };
  }

  void testExactMapping() {
    auto names = base();
    names.insert({
        {"accent_fg_color", hex("#010203")},
        {"card_bg_color", hex("#1a2230")},
        {"border_color", hex("#445566")},
        {"active_toggle_bg_color", hex("#2a3240")},
        {"active_toggle_fg_color", hex("#fafafa")},
        {"error_bg_color", hex("#d04040")},
        {"error_fg_color", hex("#fff8f8")},
        {"destructive_bg_color", hex("#aa0000")},
        {"destructive_fg_color", hex("#000000")},
    });
    const auto p = derive(names);
    TEST_CHECK(p.primary == hex("#5599dd") && p.onPrimary == hex("#010203"));
    TEST_CHECK(p.surface == hex("#101820") && p.onSurface == hex("#e8eef4"));
    TEST_CHECK(p.surfaceContainer == hex("#1a2230"));
    TEST_CHECK(p.outlineVariant == hex("#445566"));
    TEST_CHECK(p.hover == hex("#2a3240") && p.onHover == hex("#fafafa"));
    TEST_CHECK(p.error == hex("#d04040") && p.onError == hex("#fff8f8")); // error wins over destructive
  }

  void testPreferenceOrder() {
    auto names = base();
    names.insert(
        {{"destructive_bg_color", hex("#aa0000")},
         {"destructive_fg_color", hex("#000000")},
         {"popover_bg_color", hex("#222222")},
         {"sidebar_bg_color", hex("#333333")},
         {"headerbar_bg_color", hex("#444444")}}
    );
    auto p = derive(names);
    TEST_CHECK(p.error == hex("#aa0000") && p.onError == hex("#000000"));
    TEST_CHECK(p.surfaceContainer == hex("#222222"));
    names.erase("popover_bg_color");
    TEST_CHECK(derive(names).surfaceContainer == hex("#333333"));
    names.erase("sidebar_bg_color");
    TEST_CHECK(derive(names).surfaceContainer == hex("#444444"));
    names.erase("headerbar_bg_color");
    const auto derived = derive(names);
    TEST_CHECK(derived.surfaceContainer != derived.surface);
  }

  void testOutlineSources() {
    auto names = base();
    names.insert({{"sidebar_border_color", hex("#101820")}}); // the surface itself: no border
    const auto flat = derive(names);
    TEST_CHECK(flat.outlineVariant != hex("#101820") && ratio(flat.outlineVariant, flat.surface) >= 1.25);
    names["sidebar_border_color"] = hex("#334455");
    TEST_CHECK(derive(names).outlineVariant == hex("#334455"));
    names["border_color"] = hex("#667788");
    TEST_CHECK(derive(names).outlineVariant == hex("#667788"));
  }

  void testThemeColorsAreNeverAltered() {
    auto names = base();
    names.insert(
        {{"accent_fg_color", hex("#5a9ee0")}, // almost the accent: contrast about 1.1
         {"error_bg_color", hex("#202830")},  // near the surface
         {"error_fg_color", hex("#222a32")},
         {"border_color", hex("#111921")}, // nearly invisible
         {"card_bg_color", hex("#111a22")}}
    );
    const auto p = derive(names);
    TEST_CHECK(p.onPrimary == hex("#5a9ee0"));
    TEST_CHECK(p.error == hex("#202830") && p.onError == hex("#222a32"));
    TEST_CHECK(p.outlineVariant == hex("#111921"));
    TEST_CHECK(p.surfaceContainer == hex("#111a22"));
    // What is derived still holds its floors.
    TEST_CHECK(ratio(p.onPrimaryContainer, p.primaryContainer) >= 4.5);
    TEST_CHECK(ratio(p.onErrorContainer, p.errorContainer) >= 4.5);
    TEST_CHECK(ratio(p.onSurfaceVariant, p.surface) >= 3.0);
    TEST_CHECK(ratio(p.onSecondary, p.secondary) >= 4.5 && ratio(p.onTertiary, p.tertiary) >= 4.5);
  }

  void testTranslucentWindowColorsAreNotUsable() {
    auto names = base();
    names["window_bg_color"] = hex("#10182080");
    TEST_CHECK(!luciole::desktopPalette(names).has_value());
    names = base();
    names["window_fg_color"] = hex("#e8eef4cc");
    TEST_CHECK(!luciole::desktopPalette(names).has_value());
    names = base();
    names["accent_bg_color"] = hex("#5599dd80");
    TEST_CHECK(luciole::desktopPalette(names).has_value()); // only the two window colors must be opaque
    names = base();
    names["window_bg_color"] = hex("#101820ff");
    TEST_CHECK(luciole::desktopPalette(names).has_value());
  }

  bool blackOrWhite(const Color& c) { return (c == hex("#000000")) || (c == hex("#ffffff")); }

  // The derived text pairs read at their floors, or are black or white. The theme's own text color is not derived,
  // so its pairs are left out.
  void checkDerivedTextPairs(const Palette& p) {
    const std::vector<Pair> derived{
        {"on_secondary/secondary", p.onSecondary, p.secondary, 4.5},
        {"on_tertiary/tertiary", p.onTertiary, p.tertiary, 4.5},
        {"on_error/error", p.onError, p.error, 4.5},
        {"on_hover/hover", p.onHover, p.hover, 4.5},
        {"on_primary_container", p.onPrimaryContainer, p.primaryContainer, 4.5},
        {"on_secondary_container", p.onSecondaryContainer, p.secondaryContainer, 4.5},
        {"on_tertiary_container", p.onTertiaryContainer, p.tertiaryContainer, 4.5},
        {"on_error_container", p.onErrorContainer, p.errorContainer, 4.5},
        {"on_surface_variant/surface", p.onSurfaceVariant, p.surface, 3.0},
        {"secondary/surface", p.secondary, p.surface, 3.0},
        {"tertiary/surface", p.tertiary, p.surface, 3.0},
        {"outline_variant/surface", p.outlineVariant, p.surface, 1.25},
    };
    for (const auto& pair : derived) {
      const bool holds = ratio(pair.text, pair.fill) >= pair.minimum || blackOrWhite(pair.text);
      if (!holds) {
        std::println("degenerate input: {} is {:.2f}", pair.name, ratio(pair.text, pair.fill));
      }
      TEST_CHECK(holds);
    }
  }

  void testDegenerateColors() {
    for (const auto& [surface, text] :
         {std::pair{"#808080", "#808080"},
          {"#808080", "#818181"},
          {"#000000", "#010101"},
          {"#ffffff", "#fefefe"},
          {"#000000", "#000000"},
          {"#ffffff", "#ffffff"}}) {
      auto names = base();
      names["window_bg_color"] = hex(surface);
      names["window_fg_color"] = hex(text);
      const auto p = derive(names);
      TEST_CHECK(p.surface == hex(surface) && p.onSurface == hex(text)); // the theme's colors stay
      checkDerivedTextPairs(p);
    }
  }

  void testDerivationIsDeterministicAndCoherent() {
    const auto a = derive(base());
    const auto b = derive(base());
    TEST_CHECK(a == b);
    // Derived accents are not the built-in palette's unrelated hues.
    const auto builtIn = luciole::defaultPalette(luciole::ColorScheme::Dark);
    TEST_CHECK(a.secondary != builtIn.secondary && a.tertiary != builtIn.tertiary);
    TEST_CHECK(a.primaryContainer != builtIn.primaryContainer && a.hover != builtIn.hover);
    // The accents are three different colors.
    TEST_CHECK(a.secondary != a.primary && a.tertiary != a.primary && a.tertiary != a.secondary);
    // The blue accent's derived accents stay bluish-green to violet: no red-dominant accent.
    TEST_CHECK(a.secondary.r < std::max(a.secondary.g, a.secondary.b));
  }
} // namespace

int main() {
  testContrastFloors();
  testContainersAreOrdered();
  testVariantFollowsTheColors();
  testVariantFallbackReadsOnEveryFill();
  testRequiredNames();
  testExactMapping();
  testPreferenceOrder();
  testOutlineSources();
  testThemeColorsAreNeverAltered();
  testTranslucentWindowColorsAreNotUsable();
  testDegenerateColors();
  testDerivationIsDeterministicAndCoherent();
  std::println("desktop palette checks passed");
  return 0;
}
