#include "state_palette.h"
#include "ui/controls/box.h"
#include "ui/workbench/jump_pane.h"
#include "ui/workbench/workbench_center_view.h"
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

  struct Moved {
    bool layout = false; // the layout was left dirty for the next arrange
    bool paint = false;  // the view will draw again
  };

  // Moves to `at` and runs the view's update.
  Moved moveTo(Rig& rig, Point at) {
    rig.root.clearAllDirty();
    std::set<const Node*> known;
    collectDirty(*rig.view, known);
    rig.move(at);
    rig.view->update();
    const Moved moved{.layout = rig.view->layoutDirty(), .paint = rig.view->paintDirty()};
    if (moved.layout) {
      std::vector<std::string> sources;
      newSources(*rig.view, known, sources);
      for (const auto& name : sources) {
        std::println("  layout requested by {}", name);
      }
    }
    rig.view->arrange(rig.renderer, {0, 0, rig.width, rig.height});
    rig.root.clearAllDirty();
    return moved;
  }

  struct Counts {
    std::size_t layout = 0; // moves that left the layout dirty
    std::size_t still = 0;  // moves after which nothing was marked to draw
  };

  // Moves over every target three times; the targets must differ from their neighbors, so each move changes a look.
  Counts countMoves(Rig& rig, const std::vector<Point>& targets) {
    TEST_CHECK(targets.size() >= 2);
    moveTo(rig, targets.back()); // the first move settles what a hover starts
    Counts counts;
    for (std::size_t round = 0; round < 3; ++round) {
      for (const auto& at : targets) {
        const auto moved = moveTo(rig, at);
        counts.layout += moved.layout ? 1 : 0;
        counts.still += moved.paint ? 0 : 1;
      }
    }
    return counts;
  }

  // Hovering target i changes the look of row i from its look at rest and leaves the other rows as they were.
  template <typename Look>
  void checkHoverLooks(Rig& rig, const std::vector<Point>& targets, std::size_t rows, Look look) {
    moveTo(rig, {.x = 1, .y = 1}); // the pointer enters the scene over no row
    moveTo(rig, {.x = 2, .y = 2});
    std::vector<Color> rest;
    rest.reserve(rows);
    for (std::size_t i = 0; i < rows; ++i) {
      rest.push_back(look(i));
    }
    for (std::size_t i = 0; i < rows; ++i) {
      TEST_CHECK(moveTo(rig, targets[i]).paint);
      for (std::size_t j = 0; j < rows; ++j) {
        if ((look(j) != rest[j]) != (i == j)) {
          std::println("hover {} look of {} changed={}", i, j, look(j) != rest[j]);
        }
        TEST_CHECK((look(j) != rest[j]) == (i == j));
        TEST_CHECK(i != j || look(j) == palette.hover);
      }
    }
  }

  void hoverOverJumpRowsDoesNotLayOut() {
    const luciole::test::StatePalette colors; // hover and rest get fills of their own
    Rig rig;
    rig.settle();
    rig.frame();
    const std::vector<std::string> paths{"mid/sub", "big/deep", "big/deep/inner"};
    std::vector<Point> targets;
    for (const auto& path : paths) {
      const auto* row = rig.jumpRow(path);
      TEST_CHECK(row != nullptr);
      targets.push_back(middle(*row));
    }
    checkHoverLooks(rig, targets, paths.size(), [&](std::size_t i) {
      return rig.jumpRow(paths[i])->background().style().fill;
    });
    const auto counts = countMoves(rig, targets);
    std::println("jump rows: {} dirty moves, {} moves without a repaint", counts.layout, counts.still);
    TEST_CHECK(counts.layout == 0 && counts.still == 0);
  }

  void hoverOverColumnRowsDoesNotLayOut() {
    const luciole::test::StatePalette colors; // hover and rest get fills of their own
    Rig rig;
    rig.settle();
    rig.frame();
    const std::vector<std::string> names{"deep", "b.bin"};
    std::vector<Point> targets;
    for (const auto& name : names) {
      const auto* row = rig.columnRow(0, name);
      TEST_CHECK(row != nullptr);
      targets.push_back(middle(*row));
    }
    checkHoverLooks(rig, targets, names.size(), [&](std::size_t i) {
      return rig.columnRow(0, names[i])->background().style().fill;
    });
    const auto counts = countMoves(rig, targets);
    std::println("column rows: {} dirty moves, {} moves without a repaint", counts.layout, counts.still);
    TEST_CHECK(counts.layout == 0 && counts.still == 0);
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
    const auto counts = countMoves(rig, targets);
    std::println(
        "part pieces: {} dirty moves, {} moves without a repaint of {}", counts.layout, counts.still, 3 * targets.size()
    );
    TEST_CHECK(counts.layout == 0 && counts.still == 0);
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

  // A move that changes nothing the Workbench shows or waits for asks for no frame; one that does, asks for it.
  void quietColumnMoveAsksForAFrameOnlyOnChange() {
    Rig rig;
    rig.settle();
    rig.frame();
    const auto* row = rig.columnRow(0, "deep");
    TEST_CHECK(row != nullptr);
    const auto at = middle(*row);
    rig.move({.x = 1, .y = 1});
    rig.move(at);
    TEST_CHECK(rig.frames > 0); // the hover changed, and a rest began
    TEST_CHECK(rig.state.deadline().has_value());
    rig.frames = 0;
    rig.move({.x = at.x + 1, .y = at.y}); // same row, inside the rest radius: the same wait
    TEST_CHECK(rig.frames == 0);
    rig.now += std::chrono::milliseconds(20);
    rig.move({.x = at.x + 30, .y = at.y}); // beyond the radius: the wait starts again
    TEST_CHECK(rig.frames > 0);
  }

  void pieceMoveAsksForAFrameOnlyOnChange() {
    Rig rig;
    rig.settle();
    rig.frame();
    const auto at = rig.piece(rig.view->instrument(), rig.node("big"));
    TEST_CHECK(at.has_value());
    rig.move({.x = 1, .y = 1});
    rig.move(*at);
    TEST_CHECK(rig.frames > 0);
    rig.frames = 0;
    rig.move({.x = at->x + 1, .y = at->y}); // the same piece
    TEST_CHECK(rig.frames == 0);
  }

  // Resting on a column row past kDwell pins it.
  void dwellOnAColumnRowStillRevealsTheNextColumn() {
    Rig rig;
    rig.settle();
    rig.frame();
    const auto* row = rig.columnRow(0, "deep");
    TEST_CHECK(row != nullptr);
    rig.move({.x = 1, .y = 1});
    rig.move(middle(*row));
    TEST_CHECK(rig.frames > 0 && rig.state.deadline().has_value());
    TEST_CHECK(!rig.state.pinned(0).has_value());
    rig.now += WorkbenchState::kDwell + std::chrono::milliseconds(10);
    rig.view->update();
    const auto framesBefore = rig.frames;
    TEST_CHECK(rig.state.pinned(0).has_value());
    TEST_CHECK(rig.state.pinned(0)->location == rig.fixture.at("big/deep"));
    rig.root.clearAllDirty();
    rig.view->update(); // a second pass over the same state: the page may run the pass twice in one frame
    TEST_CHECK(!rig.view->layoutDirty() && !rig.view->paintDirty());
    TEST_CHECK(rig.frames == framesBefore);
  }

  // The columns ahead listing the pinned folder change what the view holds: an update brings it with the layout
  // marked, so a frame that asked for no layout still lays out.
  void columnsFollowingAPinMarkTheLayout() {
    Rig rig;
    rig.settle();
    rig.frame();
    const auto* row = rig.columnRow(0, "deep");
    TEST_CHECK(row != nullptr);
    rig.move({.x = 1, .y = 1});
    rig.move(middle(*row));
    rig.now += WorkbenchState::kDwell + std::chrono::milliseconds(10);
    const auto deadline = Clock::now() + std::chrono::seconds(20);
    const auto listed = [&] {
      return rig.lookahead.count() > 1 && rig.lookahead.model(1).snapshot().status == DirectoryStatus::Ready;
    };
    while (!listed()) {
      TEST_CHECK(Clock::now() < deadline);
      rig.root.clearAllDirty();
      rig.view->update();
      rig.view->arrange(rig.renderer, {0, 0, rig.width, rig.height});
      rig.pump.once();
    }
    rig.root.clearAllDirty();
    rig.view->update(); // the first update after the listing is ready
    TEST_CHECK(rig.view->layoutDirty());
  }

  // The place of a preview with no drawn column and the Jump ahead state decide where the preview is laid out: a
  // change of either marks the layout, the same values again do not.
  void previewPlaceMarksTheLayoutOnlyOnChange() {
    FileIconCache icons;
    JumpPane jump;
    WorkbenchCenterView center;
    WorkbenchColumns columns(center, jump, icons, [] { return 0U; }, [] { return WorkbenchColumns::Clock::now(); }, {});
    const auto marked = [&](WorkbenchPreviewPlace place, bool open) {
      center.clearDirty();
      columns.setPreviewPlace(place, open);
      return center.layoutDirty();
    };
    TEST_CHECK(marked(WorkbenchPreviewPlace::JumpAheadAlways, true));
    TEST_CHECK(!marked(WorkbenchPreviewPlace::JumpAheadAlways, true));
    TEST_CHECK(marked(WorkbenchPreviewPlace::JumpAheadAlways, false));
    TEST_CHECK(marked(WorkbenchPreviewPlace::HiddenWhenNarrow, false));
    TEST_CHECK(!marked(WorkbenchPreviewPlace::HiddenWhenNarrow, false));
  }
} // namespace

int main() {
  entryWithinNamesTheChildOfTheFolder();
  previewPlaceMarksTheLayoutOnlyOnChange();
  hoverOverJumpRowsDoesNotLayOut();
  hoverOverColumnRowsDoesNotLayOut();
  hoverOverPartsDoesNotLayOut();
  quietColumnMoveAsksForAFrameOnlyOnChange();
  pieceMoveAsksForAFrameOnlyOnChange();
  dwellOnAColumnRowStillRevealsTheNextColumn();
  columnsFollowingAPinMarkTheLayout();
  std::println("workbench-view-hover: all checks passed");
  return 0;
}
