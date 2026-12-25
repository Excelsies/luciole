#include "workbench_view_rig.h"

#include <array>
#include <cstddef>
#include <print>
#include <set>
#include <string>
#include <typeinfo>
#include <vector>

// Moving the pointer over the panes repaints what it points at; it does not lay the Workbench out again.
namespace {
  using namespace luciole;
  using namespace luciole::test::view;

  void collectDirty(const Node& node, std::set<const Node*>& out) {
    if (node.layoutDirty()) {
      out.insert(&node);
    }
    for (const auto& child : node.children()) {
      collectDirty(*child, out);
    }
  }

  // The nodes that became dirty since `known`, with no newly dirty child: where a layout request began.
  void newSources(const Node& node, const std::set<const Node*>& known, std::vector<std::string>& out) {
    if (!node.layoutDirty() || known.contains(&node)) {
      return;
    }
    const auto before = out.size();
    for (const auto& child : node.children()) {
      newSources(*child, known, out);
    }
    if (out.size() == before) {
      out.emplace_back(typeid(node).name());
    }
  }

  // Moves to `at`, runs the view's update and reports whether the layout was left dirty for the next arrange.
  bool layoutDirtyAfterMove(Rig& rig, Point at) {
    rig.root.clearAllDirty();
    std::set<const Node*> known;
    collectDirty(*rig.view, known);
    rig.move(at);
    rig.view->update();
    const bool dirty = rig.view->layoutDirty();
    if (dirty) {
      std::vector<std::string> sources;
      newSources(*rig.view, known, sources);
      for (const auto& name : sources) {
        std::println("  layout requested by {}", name);
      }
    }
    rig.view->arrange(rig.renderer, {0, 0, rig.width, rig.height});
    rig.root.clearAllDirty();
    return dirty;
  }

  // Moves over every target three times and counts the moves that left the layout dirty.
  std::size_t dirtyMoves(Rig& rig, const std::vector<Point>& targets) {
    TEST_CHECK(targets.size() >= 2);
    layoutDirtyAfterMove(rig, targets.front()); // the first move settles what a hover starts
    std::size_t dirty = 0;
    for (std::size_t round = 0; round < 3; ++round) {
      for (const auto& at : targets) {
        dirty += layoutDirtyAfterMove(rig, at) ? 1 : 0;
      }
    }
    return dirty;
  }

  void hoverOverJumpRowsDoesNotLayOut() {
    Rig rig;
    rig.settle();
    rig.frame();
    std::vector<Point> targets;
    for (const char* path : {"mid/sub", "big/deep", "big/deep/inner"}) {
      const auto* row = rig.jumpRow(path);
      TEST_CHECK(row != nullptr);
      targets.push_back(middle(*row));
    }
    const auto dirty = dirtyMoves(rig, targets);
    std::println("jump rows: {} dirty moves", dirty);
    TEST_CHECK(dirty == 0);
  }

  void hoverOverColumnRowsDoesNotLayOut() {
    Rig rig;
    rig.settle();
    rig.frame();
    std::vector<Point> targets;
    for (const char* name : {"deep", "b.bin"}) {
      const auto* row = rig.columnRow(0, name);
      TEST_CHECK(row != nullptr);
      targets.push_back(middle(*row));
    }
    const auto dirty = dirtyMoves(rig, targets);
    std::println("column rows: {} dirty moves", dirty);
    TEST_CHECK(dirty == 0);
  }

  void hoverOverPartsDoesNotLayOut() {
    Rig rig;
    rig.settle();
    rig.frame();
    std::vector<Point> targets;
    for (const char* path : {"big", "mid", "small"}) {
      for (const PartView* part : std::array<const PartView*, 2>{&rig.view->instrument(), &rig.view->ribbon()}) {
        if (const auto at = rig.piece(*part, rig.node(path))) {
          targets.push_back(*at);
        }
      }
    }
    const auto dirty = dirtyMoves(rig, targets);
    std::println("part pieces: {} dirty moves of {}", dirty, 3 * targets.size());
    TEST_CHECK(dirty == 0);
  }

  // The entry of a folder that holds a location, named without a GFile for canonical file: locations.
  void entryWithinNamesTheChildOfTheFolder() {
    const auto at = [](const char* path) { return Location::fromPath(path); };
    TEST_CHECK(entryWithin(at("/a/b"), at("/a/b/c/d")) == at("/a/b/c"));
    TEST_CHECK(entryWithin(at("/a/b"), at("/a/b/c")) == at("/a/b/c"));
    TEST_CHECK(entryWithin(at("/"), at("/x/y")) == at("/x"));
    TEST_CHECK(entryWithin(at("/a/b"), at("/a/b")) == std::nullopt);
    TEST_CHECK(entryWithin(at("/a/b"), at("/a/bc/d")) == std::nullopt);
    TEST_CHECK(entryWithin(at("/a/b"), at("/a")) == std::nullopt);
    TEST_CHECK(entryWithin(at("/a/b"), at("/a/b/c d/e")) == at("/a/b/c d"));
  }

  // A node found once is found again, and a location the tree does not hold stays unknown.
  void nodeOfAnswersTheSameAgain() {
    Rig rig;
    rig.settle();
    const auto placed = rig.placed();
    const auto deep = rig.fixture.at("big/deep");
    const auto first = nodeOf(placed, deep);
    TEST_CHECK(first != workbench::kNoNode);
    TEST_CHECK(nodeOf(placed, deep) == first);
    TEST_CHECK(nodeOf(PlacedSnapshot(placed), deep) == first); // a copy shares what was found
    const auto missing = rig.fixture.at("nope/none");
    TEST_CHECK(nodeOf(placed, missing) == workbench::kNoNode && nodeOf(placed, missing) == workbench::kNoNode);
    TEST_CHECK(nodeOf(placed, rig.fixture.at("big")) != first);
  }
} // namespace

int main() {
  entryWithinNamesTheChildOfTheFolder();
  nodeOfAnswersTheSameAgain();
  hoverOverJumpRowsDoesNotLayOut();
  hoverOverColumnRowsDoesNotLayOut();
  hoverOverPartsDoesNotLayOut();
  std::println("workbench-view-hover: all checks passed");
  return 0;
}
