#include "test_check.h"
#include "ui/controls/shape_labels.h"
#include "workbench/format.h"
#include "workbench/iris_scene.h"
#include "workbench/nest_labels.h"
#include "workbench/scene_shapes.h"
#include "workbench_fixture.h"
#include "workbench_iris_fixture.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <print>
#include <string>
#include <vector>

// The names inside the arcs of a compact dial: every arc whose name the layout placed gets a box in which the part's
// label fit shows that name.
namespace {
  using namespace luciole::workbench;
  using namespace luciole::workbench::iris;
  using luciole::test::WorkbenchRow;
  using namespace luciole::test::iris;

  constexpr double kMiB = 1048576.0;
  constexpr double kAdvance = 5.7; // one code point of an 11 px label

  // "/" and nine folders above, then "open" holding the folders named by `names`, of `sizes` MiB, each with four
  // folders of its own.
  Tree openFolder(const std::vector<std::string>& names, const std::vector<double>& sizes) {
    std::vector<WorkbenchRow> rows{{.parent = -1, .name = "/", .folder = true, .bytes = 900 * kMiB, .items = 1}};
    for (int i = 0; i < 9; ++i) {
      rows.push_back(
          {.parent = static_cast<int>(rows.size()) - 1, .name = "up", .folder = true, .bytes = 900 * kMiB, .items = 1}
      );
    }
    const int open = static_cast<int>(rows.size());
    rows.push_back(
        {.parent = open - 1,
         .name = "open",
         .folder = true,
         .bytes = 800 * kMiB,
         .items = static_cast<double>(sizes.size())}
    );
    for (std::size_t i = 0; i < sizes.size(); ++i) {
      rows.push_back({.parent = open, .name = names[i], .folder = true, .bytes = sizes[i] * kMiB, .items = 4});
    }
    auto tree = luciole::test::workbenchTree(rows, 0);
    tree.root = static_cast<NodeId>(open);
    tree.ancestors = parentChain(tree, tree.root);
    return tree;
  }

  // What the part's label fit makes of an arc label: its text in the box the scene gave it.
  std::string shown(const ArcLabel& label) {
    return fitNestText(label.text, label.width, [](std::string_view text) {
      return kAdvance * static_cast<double>(codePointCount(text));
    });
  }

  std::size_t entryArcs(const Scene& scene) {
    std::size_t count = 0;
    for (const auto& sector : scene.main.sectors) {
      count += sector.kind == SectorKind::Entry ? 1U : 0U;
    }
    return count;
  }

  // Nine folders of very different sizes: seven arcs and the merged one, as the dial of a 340 px pane lays them.
  void shortNamesOfUnevenArcsAreShown() {
    const std::vector<std::string> names{"d0", "d1", "d2", "d3", "d4", "d5", "d6", "d7", "d8"};
    const auto tree = openFolder(names, {2.8, 8.5, 12.8, 22.1, 38.0, 47.4, 62.0, 79.3, 104.2});
    auto input = hostInput(340, 470, true);
    input.labelAdvance = kAdvance;
    const auto scene = buildScene(tree, input).value();
    TEST_CHECK(entryArcs(scene) == 7);
    TEST_CHECK(scene.arcLabels.size() == 7);
    for (std::size_t i = 0; i < scene.arcLabels.size(); ++i) {
      TEST_CHECK(shown(scene.arcLabels[i]) == names[8 - i]);
    }
  }

  // The wedge of the entries the measure folded has no name of its own and is drawn under the name the other pictures
  // give it, shortened to the arc as any name is.
  void aFoldedPieceIsNamedInItsArc() {
    for (const bool folder : {false, true}) {
      std::vector<WorkbenchRow> rows{{.parent = -1, .name = "/", .folder = true, .bytes = 900 * kMiB, .items = 1}};
      for (int i = 0; i < 9; ++i) {
        rows.push_back(
            {.parent = static_cast<int>(rows.size()) - 1, .name = "up", .folder = true, .bytes = 900 * kMiB, .items = 1}
        );
      }
      const int open = static_cast<int>(rows.size());
      rows.push_back({.parent = open - 1, .name = "open", .folder = true, .bytes = 800 * kMiB, .items = 40});
      rows.push_back(
          {.parent = open, .name = "", .folder = folder, .bytes = 500 * kMiB, .items = 37, .files = folder ? 100.0 : 37}
      );
      rows.push_back({.parent = open, .name = "d0", .folder = true, .bytes = 200 * kMiB, .items = 4});
      rows.push_back({.parent = open, .name = "d1", .folder = true, .bytes = 100 * kMiB, .items = 4});
      auto tree = luciole::test::workbenchTree(rows, 0);
      tree.root = static_cast<NodeId>(open);
      tree.ancestors = parentChain(tree, tree.root);
      auto input = hostInput(340, 470, true);
      input.labelAdvance = kAdvance;
      const auto scene = buildScene(tree, input).value();
      const auto remainder = static_cast<NodeId>(open + 1);
      bool named = false;
      for (const auto& label : scene.arcLabels) {
        const auto& sector = scene.main.sectors[label.sector];
        if (sector.kind == SectorKind::Entry && sector.node == remainder) {
          named = true;
          TEST_CHECK(shown(label) == label.text && label.text.starts_with("37 m"));
        }
      }
      TEST_CHECK(named);
    }
  }

  void aSingleCharacterNameIsShown() {
    const auto tree = openFolder({"a", "b", "c"}, {30, 20, 10});
    auto input = hostInput(340, 470, true);
    input.labelAdvance = kAdvance;
    const auto scene = buildScene(tree, input).value();
    TEST_CHECK(scene.arcLabels.size() == 3);
    for (const auto& label : scene.arcLabels) {
      TEST_CHECK(shown(label) == label.text);
    }
  }

  // Longer names keep the width they had.
  void longerNamesKeepTheirWidth() {
    const auto tree = openFolder({"dir04", "dir05", "dir06"}, {30, 20, 10});
    auto input = hostInput(340, 470, true);
    input.labelAdvance = kAdvance;
    const auto scene = buildScene(tree, input).value();
    TEST_CHECK(scene.arcLabels.size() == 3);
    for (const auto& label : scene.arcLabels) {
      TEST_CHECK(shown(label) == label.text && label.width == 31);
    }
  }

  // As far down as a test reaches without a window: the scene's text shapes put through the part's label fit, with a
  // measure that gives every code point 6.3 px, wider than the digits and letters of the label font.
  void everyNameSurvivesTheLabelFit() {
    const std::vector<std::string> names{"d0", "d1", "d2", "d3", "d4", "d5", "d6", "d7", "d8"};
    const auto tree = openFolder(names, {2.8, 8.5, 12.8, 22.1, 38.0, 47.4, 62.0, 79.3, 104.2});
    auto input = hostInput(340, 470, true);
    input.labelAdvance = kAdvance;
    const auto scene = buildScene(tree, input).value();
    auto labels = irisShapes(tree, scene, {}, ColorPalette{}).labels;
    fitShapeLabels(labels, [](std::string_view text, double, LabelWeight) {
      return 6.3 * static_cast<double>(codePointCount(text));
    });
    for (std::size_t i = 2; i < names.size(); ++i) {
      TEST_CHECK(std::ranges::any_of(labels, [&](const ShapeLabel& label) { return label.text == names[i]; }));
    }
  }
} // namespace

int main() {
  shortNamesOfUnevenArcsAreShown();
  aFoldedPieceIsNamedInItsArc();
  aSingleCharacterNameIsShown();
  longerNamesKeepTheirWidth();
  everyNameSurvivesTheLabelFit();
  std::println("workbench iris names checks passed");
  return 0;
}
