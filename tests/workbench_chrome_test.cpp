#include "model/directory_options.h"
#include "render/scene/glyph_node.h"
#include "render/text/glyph_registry.h"
#include "state_palette.h"
#include "test_check.h"
#include "ui/controls/button.h"
#include "ui/controls/glyph.h"
#include "ui/palette.h"
#include "ui/workbench/pane_shell.h"
#include "ui/workbench/workbench_chrome.h"
#include "workbench/color.h"

#include <memory>
#include <print>

namespace {
  using namespace luciole;

  // The code point a glyph control draws.
  char32_t glyphOf(const Glyph& glyph) {
    for (const auto& child : glyph.children()) {
      if (const auto* node = dynamic_cast<const GlyphNode*>(child.get())) {
        return node->codepoint();
      }
    }
    return 0;
  }

  char32_t railGlyph(const PaneShell& shell) {
    const auto* button = shell.railButton(workbench::Pane::Instrument);
    TEST_CHECK(button != nullptr && button->glyph() != nullptr);
    return glyphOf(*button->glyph());
  }

  void railShowsTheChosenInstrument() {
    Node root;
    auto* shell = static_cast<PaneShell*>(root.addChild(std::make_unique<PaneShell>()));
    WorkbenchHeaders headers(*shell, [] {});
    TEST_CHECK(railGlyph(*shell) == GlyphRegistry::lookup("chart-treemap"));
    headers.show(WorkbenchInstrument::Iris, WorkbenchRibbon::Flame);
    TEST_CHECK(railGlyph(*shell) == GlyphRegistry::lookup("chart-donut"));
    headers.show(WorkbenchInstrument::Atlas, WorkbenchRibbon::Ladder);
    TEST_CHECK(railGlyph(*shell) == GlyphRegistry::lookup("chart-bubble"));
    headers.show(WorkbenchInstrument::Nest, WorkbenchRibbon::Flow);
    TEST_CHECK(railGlyph(*shell) == GlyphRegistry::lookup("chart-treemap"));
  }

  void shadowRoleBecomesTheSceneShadow() {
    Palette roles{};
    roles.shadow = rgba(0.2F, 0.4F, 0.6F, 1);
    roles.surface = rgba(1, 1, 1, 1);
    const auto palette = workbenchPalette(roles);
    TEST_CHECK((palette.shadow == workbench::Rgb{.r = 51, .g = 102, .b = 153}));
    TEST_CHECK((palette.surface == workbench::Rgb{.r = 255, .g = 255, .b = 255}));
  }

  void itemStateRolesReachTheScenes() {
    Palette roles{};
    roles.hover = rgba(0.2F, 0.0F, 0.0F, 1);
    roles.onHover = rgba(0.4F, 0.0F, 0.0F, 1);
    roles.primaryContainer = rgba(0.0F, 0.2F, 0.0F, 1);
    roles.onPrimaryContainer = rgba(0.0F, 0.4F, 0.0F, 1);
    roles.secondary = rgba(0.0F, 0.0F, 0.6F, 1);
    const luciole::test::StatePalette restore; // puts the application palette back on return
    ::palette = roles;
    const auto palette = workbenchPalette(::palette);
    TEST_CHECK((palette.hover == workbench::Rgb{.r = 51, .g = 0, .b = 0}));
    TEST_CHECK((palette.onHover == workbench::Rgb{.r = 102, .g = 0, .b = 0}));
    TEST_CHECK((palette.primaryContainer == workbench::Rgb{.r = 0, .g = 51, .b = 0}));
    TEST_CHECK((palette.onPrimaryContainer == workbench::Rgb{.r = 0, .g = 102, .b = 0}));
    // The focus ring is the color the rest of the app draws its focus ring in.
    TEST_CHECK((palette.focusRing == workbench::Rgb{.r = 0, .g = 0, .b = 153}));
  }
} // namespace

int main() {
  railShowsTheChosenInstrument();
  shadowRoleBecomesTheSceneShadow();
  itemStateRolesReachTheScenes();
  std::println("workbench chrome checks passed");
  return 0;
}
