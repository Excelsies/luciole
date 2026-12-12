#pragma once

#include "render/core/color.h"
#include "temp_folder.h"
#include "test_check.h"
#include "ui/desktop_palette.h"
#include "ui/palette.h"
#include "ui/palette_file.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

// The palettes the desktop derivation produces from the fixture themes, and the contrast measures its tests share.
namespace desktop_palette_fixtures {
  namespace fs = std::filesystem;
  using luciole::GtkColors;
  using luciole::GtkColorTable;

  inline void write(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary);
    file << text;
    TEST_CHECK(file.good());
  }

  // WCAG 2 relative luminance and contrast, written out here rather than taken from the code under test. The
  // library linearizes with a 0.03928 threshold, the standard's current text says 0.04045.
  inline double linear(float channel) {
    const double c = channel;
    return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
  }

  inline double luminance(const Color& color) {
    return (0.2126 * linear(color.r)) + (0.7152 * linear(color.g)) + (0.0722 * linear(color.b));
  }

  inline double ratio(const Color& a, const Color& b) {
    const double la = luminance(a);
    const double lb = luminance(b);
    return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
  }

  struct Lab {
    double l;
    double a;
    double b;
  };

  // OKLab (Ottosson's published matrices), written out here rather than taken from the code under test.
  inline Lab oklab(const Color& c) {
    const double r = linear(c.r);
    const double g = linear(c.g);
    const double bl = linear(c.b);
    const double l = std::cbrt((0.4122214708 * r) + (0.5363325363 * g) + (0.0514459929 * bl));
    const double m = std::cbrt((0.2119034982 * r) + (0.6806995451 * g) + (0.1073969566 * bl));
    const double s = std::cbrt((0.0883024619 * r) + (0.2817188376 * g) + (0.6299787005 * bl));
    return {
        (0.2104542553 * l) + (0.7936177850 * m) - (0.0040720468 * s),
        (1.9779984951 * l) - (2.4285922050 * m) + (0.4505937099 * s),
        (0.0259040371 * l) + (0.7827717662 * m) - (0.8086757660 * s),
    };
  }

  inline double oklabL(const Color& c) { return oklab(c).l; }

  // Two fills stand apart when their WCAG contrast is at least 1.2 (a fill is a large area, so it shows at a lower
  // ratio than a thin line), or, for fills of equal lightness, when they are 0.08 apart in the OKLab hue plane.
  inline constexpr double kVisibleRatio = 1.2;
  inline constexpr double kVisibleHueGap = 0.08;

  inline double hueGap(const Color& x, const Color& y) {
    const Lab p = oklab(x);
    const Lab q = oklab(y);
    return std::hypot(p.a - q.a, p.b - q.b);
  }

  inline bool standsApart(const Color& x, const Color& y) {
    return ratio(x, y) >= kVisibleRatio || hueGap(x, y) >= kVisibleHueGap;
  }

  inline std::string hex(const Color& c) {
    return std::format(
        "{:02x}{:02x}{:02x}", static_cast<int>((c.r * 255) + 0.5F), static_cast<int>((c.g * 255) + 0.5F),
        static_cast<int>((c.b * 255) + 0.5F)
    );
  }

  struct Fixture {
    std::string name;
    Palette palette;
    bool dark;
    bool hoverGiven = false; // the theme names its own hover color
  };

  // The structure of Noctalia's GTK 4 template: names, then the same colors in :root, some as references.
  inline std::string noctaliaCss(
      std::string_view surface, std::string_view onSurface, std::string_view primary, std::string_view onPrimary,
      std::string_view container, std::string_view error, std::string_view onError
  ) {
    return std::format(
        R"(/* GTK Colors (GTK4) */
@define-color accent_color {1};
@define-color accent_bg_color {1};
@define-color accent_fg_color {2};
@define-color destructive_bg_color {5};
@define-color destructive_fg_color {6};
@define-color error_bg_color {5};
@define-color error_fg_color {6};
@define-color window_bg_color {3};
@define-color window_fg_color {4};
@define-color view_bg_color {3};
@define-color view_fg_color {4};
@define-color headerbar_bg_color {3};
@define-color headerbar_fg_color {4};
@define-color headerbar_backdrop_color @window_bg_color;
@define-color popover_bg_color {7};
@define-color popover_fg_color {4};
@define-color card_bg_color {7};
@define-color card_fg_color {4};
@define-color dialog_bg_color {3};
@define-color overview_bg_color {7};
@define-color sidebar_bg_color {7};
@define-color sidebar_fg_color {4};
@define-color sidebar_backdrop_color @window_bg_color;
@define-color sidebar_border_color @window_bg_color;
@define-color secondary_sidebar_bg_color {3};
@define-color theme_selected_bg_color @accent_bg_color;
:root {{
    --accent-color: {1};
    --accent-bg-color: {1};
    --accent-fg-color: {2};
    --destructive-bg-color: {5};
    --window-bg-color: {3};
    --window-fg-color: {4};
    --card-bg-color: {7};
    --headerbar-backdrop-color: @window_bg_color;
    --sidebar-border-color: @window_bg_color;
}}
)",
        "", primary, onPrimary, surface, onSurface, error, onError, container
    );
  }

  // The structure of Chromancy Theming: a gtk.css that imports a stylesheet by an encoded absolute file URL.
  inline void writeChromancy(const fs::path& config) {
    const auto sheet = config / "my theme" / "chromancy-theming.css";
    write(
        sheet,
        R"(/* Chromancy Theming: palette "Jeweltone Dark". Rewritten on every Apply. */

@define-color accent_bg_color #e3c078;
@define-color accent_fg_color #17120a;
@define-color accent_color #e3c078;
@define-color window_bg_color #0b0910;
@define-color window_fg_color #ede4d9;
@define-color view_bg_color #0b0910;
@define-color view_fg_color #ede4d9;
@define-color headerbar_bg_color #191420;
@define-color headerbar_fg_color #ede4d9;
@define-color sidebar_bg_color #191420;
@define-color secondary_sidebar_bg_color #0b0910;
@define-color card_bg_color #191420;
@define-color dialog_bg_color #191420;
@define-color popover_bg_color #191420;
@define-color thumbnail_bg_color #191420;
@define-color overview_bg_color #191420;
@define-color active_toggle_bg_color #241c2e;
@define-color active_toggle_fg_color #f3eae0;
@define-color destructive_bg_color #e8736b;
@define-color destructive_fg_color #17120a;
@define-color success_bg_color #43e597;
@define-color warning_bg_color #e3c078;
@define-color error_bg_color #e8736b;
@define-color error_fg_color #17120a;

:root {
  --accent-bg-color: #e3c078;
  --accent-fg-color: #17120a;
  --accent-color: oklab(from var(--accent-bg-color) var(--standalone-color-oklab));
  --yaru-accent-bg-color: #e3c078;
  --window-bg-color: #0b0910;
  --window-fg-color: #ede4d9;
  --headerbar-bg-color: #191420;
  --active-toggle-bg-color: #241c2e;
  --active-toggle-fg-color: #f3eae0;
  --headerbar-backdrop-color: #0b0910;
  --sidebar-border-color: #6b5c77;
  --secondary-sidebar-border-color: #6b5c77;
  --border-color: #6b5c77;
  --card-shade-color: #6b5c7799;
  --error-bg-color: #e8736b;
}
)"
    );
    write(
        config / "gtk.css",
        std::format(
            "/* user rules */\n@import url(\"file://{}/my%20theme/chromancy-theming.css\"); /* chromancy */\n",
            config.string()
        )
    );
  }

  inline GtkColorTable table(const fs::path& config) { return luciole::readGtkColors(config / "gtk.css").colors; }

  inline Palette derive(const GtkColorTable& names) {
    const auto result = luciole::desktopPalette(names);
    TEST_CHECK(result.has_value());
    return *result;
  }

  inline Palette fromCss(const std::string& css) {
    const luciole::test::TempFolder folder("desktop-palette-css");
    write(folder.path() / "gtk.css", css);
    return derive(table(folder.path()));
  }

  inline std::vector<Fixture> fixtures() {
    std::vector<Fixture> all;
    all.push_back(
        {"noctalia dark",
         fromCss(noctaliaCss("#15162e", "#ece9f4", "#f7e9a8", "#302c1e", "#20213d", "#ed8296", "#3b2029")), true}
    );
    all.push_back(
        {"noctalia light",
         fromCss(noctaliaCss("#dcddea", "#292b45", "#5058b1", "#f0eff7", "#cfd2e4", "#a53c59", "#f0eff7")), false}
    );
    {
      const luciole::test::TempFolder folder("desktop-palette-chromancy");
      writeChromancy(folder.path());
      all.push_back({"chromancy dark", derive(table(folder.path())), true, true});
    }
    all.push_back(
        {"minimal dark",
         fromCss(
             "@define-color window_bg_color #1e1e2e;\n@define-color window_fg_color #cdd6f4;\n"
             "@define-color accent_bg_color #89b4fa;\n"
         ),
         true}
    );
    all.push_back(
        {"minimal light",
         fromCss(
             ":root { --window-bg-color: #eff1f5; --window-fg-color: #4c4f69; "
             "--accent-bg-color: #1e66f5; }\n"
         ),
         false}
    );
    // Measured in a real window: the accent is far from the surface, so its container pulls secondary text down.
    all.push_back(
        {"measured dark",
         fromCss(
             "@define-color window_bg_color #0f0c14;\n@define-color window_fg_color #e8e2d6;\n"
             "@define-color accent_bg_color #e3c078;\n@define-color accent_fg_color #1a1420;\n"
             "@define-color card_bg_color #1b1624;\n@define-color border_color #6b5c77;\n"
             "@define-color active_toggle_bg_color #7fd6c2;\n@define-color active_toggle_fg_color #0f0c14;\n"
             "@define-color error_bg_color #ff6b7d;\n"
         ),
         true, true}
    );
    all.push_back(
        {"measured light",
         fromCss(
             "@define-color window_bg_color #f6f1e7;\n@define-color window_fg_color #2a2230;\n"
             "@define-color accent_bg_color #7a3fb0;\n@define-color card_bg_color #e8e0d2;\n"
             "@define-color border_color #9c8fa8;\n@define-color active_toggle_bg_color #2f9e8b;\n"
             "@define-color error_bg_color #c0263f;\n"
         ),
         false, true}
    );
    // The theme names only the text of the hover: too dark for the Hover derived on this dark window.
    all.push_back(
        {"hover text only",
         fromCss(
             "@define-color window_bg_color #14181c;\n@define-color window_fg_color #dde2e6;\n"
             "@define-color accent_bg_color #e0c070;\n@define-color active_toggle_fg_color #2b3036;\n"
         ),
         true}
    );
    // The theme names only the fill of the hover.
    all.push_back(
        {"hover fill only",
         fromCss(
             "@define-color window_bg_color #14181c;\n@define-color window_fg_color #dde2e6;\n"
             "@define-color accent_bg_color #e0c070;\n@define-color active_toggle_bg_color #3d5a73;\n"
         ),
         true, true}
    );
    // A pure black window: every derived step from the surface starts at zero.
    all.push_back(
        {"black window",
         fromCss(
             "@define-color window_bg_color #000000;\n@define-color window_fg_color #eeeeee;\n"
             "@define-color accent_bg_color #e0c070;\n"
         ),
         true}
    );
    return all;
  }
} // namespace desktop_palette_fixtures
