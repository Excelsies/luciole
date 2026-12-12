// A merged "more" piece of the Nest, Flame, Ladder, Flow and Atlas stands for two or more entries: when one entry is
// left over, the picture draws it as itself. Each section runs one layout over many shapes of input, fails on a merged
// piece of exactly one entry, checks that every entry is in exactly one piece, and fails when no input reached the
// lone case.
#include "test_check.h"
#include "workbench/circle_pack.h"
#include "workbench/flame_row.h"
#include "workbench/flow_topology.h"
#include "workbench/ladder_plan.h"
#include "workbench/nest_tiles.h"
#include "workbench/treemap.h"
#include "workbench_fixture.h"
#include "workbench_merged_piece_support.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <optional>
#include <string>
#include <vector>

namespace {
  using namespace luciole::workbench;
  using luciole::test::WorkbenchRow;
  using luciole::test::workbenchTree;
  using namespace luciole::test::merged;

  Tree filesTree(std::size_t count) {
    std::vector<std::string> names;
    names.reserve(count);
    std::vector<WorkbenchRow> rows{{.parent = -1, .name = "r", .folder = true, .bytes = 1e6, .items = 1.0 * count}};
    for (std::size_t i = 0; i < count; ++i) {
      names.push_back(std::format("f{:02}.txt", i));
    }
    for (std::size_t i = 0; i < count; ++i) {
      rows.push_back({.parent = 0, .name = names[i], .bytes = 100000.0 - 1000.0 * static_cast<double>(i)});
    }
    return workbenchTree(rows, 0);
  }

  // Nest tiles: every entry has a tile or is in the "+N more" tile of two or more.
  void checkNest(const NestTileLayout& layout, std::size_t count, std::size_t cap, const std::string& what) {
    require(
        layout.more.has_value() || layout.tiles.size() == count || layout.tiles.empty(),
        what + ": an entry has no piece"
    );
    require(!layout.more || layout.tiles.size() + 2 <= count, what + ": merged piece of one entry");
    reachedLone(layout.tiles.size() == cap + 1 && !layout.more);
  }

  void nestTiles() {
    section();
    const NestSize min{.w = 70, .h = 44};
    for (const double w : {120.0, 200.0, 300.0, 450.0, 700.0, 900.0}) {
      for (const double h : {80.0, 140.0, 220.0, 360.0}) {
        for (std::size_t count = 2; count <= 16; ++count) {
          for (int shape = 0; shape < kShapes; ++shape) {
            for (const std::size_t cap : {std::size_t{700}, std::size_t{5}}) {
              const auto weights = shapeOf(count, shape);
              const auto layout = layoutNestTiles(weights, {.x = 0, .y = 0, .w = w, .h = h}, min, cap);
              checkNest(
                  layout, count, cap, std::format("nest {}x{}, {} entries, shape {}, cap {}", w, h, count, shape, cap)
              );
            }
          }
        }
      }
    }
    endSection("nest tiles");
  }

  // The same with the room each name needs, so the last entry's tile is asked for its size only.
  void nestTilesWithNames() {
    section();
    const NestSize min{.w = 70, .h = 44};
    for (const double w : {200.0, 300.0, 450.0, 700.0}) {
      for (const double h : {80.0, 140.0, 220.0}) {
        for (std::size_t count = 2; count <= 16; ++count) {
          for (int shape = 0; shape < kShapes; ++shape) {
            const std::vector<double> names(count, 90.0);
            const auto weights = shapeOf(count, shape);
            const auto layout = layoutNestTiles(weights, {.x = 0, .y = 0, .w = w, .h = h}, min, 5, names);
            checkNest(layout, count, 5, std::format("nest names {}x{}, {} entries, shape {}", w, h, count, shape));
          }
        }
      }
    }
    endSection("nest tiles with names");
  }

  void flameRow() {
    section();
    for (const double width : {60.0, 150.0, 400.0, 900.0}) {
      for (const double min : {10.0, 24.0, 40.0}) {
        for (std::size_t count = 2; count <= 20; ++count) {
          for (int shape = 0; shape < kShapes; ++shape) {
            const auto shares = shapeOf(count, shape);
            for (const bool pinned : {false, true}) {
              FlameRowOptions options;
              options.min = min;
              options.pin = pinned ? count - 1 : kNoFlameItem;
              options.pinMin = min;
              const auto split = flameRowLayout(shares, 0, width, options);
              const std::string what =
                  std::format("flame {} px, min {}, {} entries, shape {}, pin {}", width, min, count, shape, pinned);
              require(!split.more || split.more->indices.size() != 1, what + ": merged piece of one entry");
              if (!pinned) {
                const std::size_t drawn = split.segs.size() + (split.more ? split.more->indices.size() : 0);
                require(drawn == count, what + ": an entry has no piece");
                reachedLone(!split.more && split.segs.size() == count && shares.back() * width < min);
              }
            }
          }
        }
      }
    }
    endSection("flame row");
  }

  void ladderRow() {
    section();
    for (const double width : {60.0, 150.0, 400.0, 900.0}) {
      for (std::size_t count = 2; count <= 70; ++count) {
        for (int shape = 0; shape < kShapes; ++shape) {
          const auto shares = shapeOf(count, shape);
          LadderSegmentOptions options;
          for (const bool forced : {false, true}) {
            options.force =
                forced ? std::optional(LadderForce{.index = count - 1, .share = shares.back()}) : std::nullopt;
            const auto plan = ladderSegments(shares, count, width, options);
            const std::string what =
                std::format("ladder {} px, {} entries, shape {}, forced {}", width, count, shape, forced);
            require(!plan.rest || plan.rest->count != 1, what + ": remainder of one entry");
            require(plan.segs.size() + (plan.rest ? plan.rest->count : 0) == count, what + ": an entry has no piece");
            reachedLone(!plan.rest && plan.segs.size() == count && count > options.maxCount);
          }
        }
      }
    }
    endSection("ladder");
  }

  void flowColumns() {
    section();
    std::vector<WorkbenchRow> rows{{.parent = -1, .name = "r", .folder = true, .bytes = 1e6, .items = 9}};
    std::vector<std::string> names;
    names.reserve(9);
    for (int i = 0; i < 9; ++i) {
      names.push_back(std::format("d{}", i));
    }
    for (int i = 0; i < 9; ++i) {
      rows.push_back(
          {.parent = 0, .name = names[static_cast<std::size_t>(i)], .folder = true, .bytes = 1e5 - i * 1e3, .items = 4}
      );
    }
    const std::vector<std::string> subs{"s0", "s1", "s2", "s3"};
    for (const auto& sub : subs) {
      rows.push_back({.parent = 1, .name = sub, .folder = true, .bytes = 1e3, .items = 0});
    }
    const auto tree = workbenchTree(rows, 0);
    const auto topology = buildFlowTopology(tree, 0, {});
    for (const auto& record : topology.records) {
      require(record.kind != FlowRecordKind::More || record.count != 1, "flow, a More record of one folder");
    }
    // Each folder of a column is in one record: itself or a More record.
    std::size_t first = 0;
    std::size_t second = 0;
    for (const auto& record : topology.records) {
      const std::size_t stands = record.kind == FlowRecordKind::Folder ? 1
          : record.kind == FlowRecordKind::More                        ? record.count
                                                                       : 0;
      first += record.column == 1 ? stands : 0;
      second += record.column == 2 ? stands : 0;
    }
    require(first == 9 && second == 4, "flow, a folder is in no record");
    const auto drawn = std::ranges::count_if(topology.records, [](const FlowRecord& record) {
      return record.kind == FlowRecordKind::Folder;
    });
    require(drawn == 9 + 4, "flow draws the ninth folder and the fourth subfolder");
    reachedLone(drawn == 9 + 4);
    endSection("flow");
  }

  void nestRingSegments() {
    section();
    std::vector<BandItem> items{{.key = 0, .share = 90}, {.key = 1, .share = 9}, {.key = 2, .share = 0.01}};
    items.push_back({.key = 3, .share = 0}); // the on-path folder, not listed among the entries
    for (const double minLength : {6.0, 20.0}) {
      const auto segments = partition(items, 400, {.minLength = minLength, .pinKey = 3, .pinMinimum = 10});
      std::size_t covered = 0;
      double length = 0;
      for (const auto& segment : segments) {
        require(!segment.merged || segment.keys.size() != 1, "nest ring, pinned and one small entry");
        covered += segment.merged ? segment.keys.size() : 1;
        length += segment.s1 - segment.s0;
      }
      require(covered == items.size() && std::abs(length - 400) < 1e-6, "nest ring, an entry has no piece");
      reachedLone(std::ranges::none_of(segments, [](const BandSegment& segment) { return segment.merged; }));
    }
    endSection("nest ring");
  }

  void atlasPacking() {
    section();
    for (const std::size_t count : {std::size_t{61}, std::size_t{62}, std::size_t{70}}) {
      const auto packing = packFolder(filesTree(count), 0, {}, {});
      require(packing.rest.size() != 1, std::format("atlas packing of {} entries", count));
      const auto shown = static_cast<std::size_t>(std::ranges::count_if(packing.items, [](const PackedItem& item) {
        return !item.more;
      }));
      require(shown + packing.rest.size() == count, std::format("atlas packing of {} entries loses one", count));
      reachedLone(count == 61 && packing.rest.empty());
    }
    // A forced entry that leaves one behind.
    const auto tree = filesTree(62);
    const std::vector<NodeId> extra{62};
    const auto packing = packFolder(tree, 0, {}, extra);
    require(packing.rest.size() != 1, "atlas packing with a forced entry");
    const auto shown = std::ranges::count_if(packing.items, [](const PackedItem& item) { return !item.more; });
    require(shown == 62, "atlas shows every entry when one would be left");
    reachedLone(shown == 62);
    endSection("atlas");
  }
} // namespace

int main() {
  nestTiles();
  nestTilesWithNames();
  flameRow();
  ladderRow();
  flowColumns();
  nestRingSegments();
  atlasPacking();
  TEST_CHECK(tally.failures == 0);
  return 0;
}
