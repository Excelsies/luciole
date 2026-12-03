// A merged "more" piece stands for two or more entries: when one entry is left over for it, the picture draws that
// entry as itself. Each case runs the layout of one picture over many shapes of input and fails on a merged piece of
// exactly one entry.
#include "test_check.h"
#include "workbench/circle_pack.h"
#include "workbench/flame_row.h"
#include "workbench/flow_topology.h"
#include "workbench/iris_scene.h"
#include "workbench/ladder_plan.h"
#include "workbench/nest_tiles.h"
#include "workbench/ring_geometry.h"
#include "workbench/treemap.h"
#include "workbench_fixture.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <print>
#include <string>
#include <vector>

namespace {
  using namespace luciole::workbench;
  using luciole::test::WorkbenchRow;
  using luciole::test::workbenchTree;

  // Every section runs and says its first failure, so one run shows which pictures still merge one entry.
  struct Tally {
    int failures = 0;
    bool said = false;
  } tally;

  void section() { tally.said = false; }

  void require(bool ok, const std::string& what) {
    if (ok) {
      return;
    }
    ++tally.failures;
    if (!tally.said) {
      tally.said = true;
      std::println(stderr, "merged piece of one entry: {}", what);
    }
  }

  // Weights, heaviest first, that sum to 1: each falls by `ratio`, and one shape has a heavy first entry.
  std::vector<double> shapeOf(std::size_t count, int shape) {
    static constexpr double kRatios[] = {0.5, 0.7, 0.85, 0.95, 1.0};
    std::vector<double> weights;
    double sum = 0;
    for (std::size_t i = 0; i < count; ++i) {
      const double w = shape < 5 ? std::pow(kRatios[shape], static_cast<double>(i)) : (i == 0 ? 20.0 : 1.0);
      weights.push_back(w);
      sum += w;
    }
    for (auto& w : weights) {
      w /= sum;
    }
    return weights;
  }

  void fullDialRing() {
    section();
    for (std::size_t count = 2; count <= 14; ++count) {
      for (int shape = 0; shape <= 5; ++shape) {
        for (std::size_t rows = 1; rows <= 6; ++rows) {
          const auto fit = ring::fitCount(shapeOf(count, shape), rows, 1.5);
          require(
              !fit.more || count - fit.shown != 1,
              std::format("fitCount {} entries, {} rows, shape {} shows {}", count, rows, shape, fit.shown)
          );
        }
      }
    }
  }

  void compactDialRing() {
    section();
    for (std::size_t count = 2; count <= 14; ++count) {
      for (int shape = 0; shape <= 5; ++shape) {
        for (std::size_t wanted = 1; wanted <= 9; ++wanted) {
          const auto fit = ring::fitCompact(shapeOf(count, shape), wanted, 1.5);
          require(
              !fit.more || count - fit.shown != 1,
              std::format("fitCompact {} entries, {} arcs, shape {}", count, wanted, shape)
          );
        }
      }
    }
  }

  // One entry under the merge angle stays an entry of the ring; two of them still merge.
  void contextRingSegments() {
    section();
    const std::vector<double> one{90000, 9000, 100};
    const auto kept = ring::ringSegments(one, 0, 2.0);
    require(
        kept.merged.empty() && kept.segments.size() == 3 && !kept.segments.back().merged, "context ring, one small"
    );
    const std::vector<double> two{90000, 9000, 100, 90};
    const auto joined = ring::ringSegments(two, 0, 2.0);
    require(joined.merged.size() == 2 && joined.segments.back().merged, "context ring, two small");
  }

  void innerBandPieces() {
    section();
    const std::vector<double> inner{9000, 900, 5};
    const auto pieces = ring::compose(inner, {.a0 = 0, .a1 = 40}, 1.5);
    require(pieces.size() == 3 && !pieces.back().merged, "inner band, one small");
    const std::vector<double> two{9000, 900, 5, 4};
    const auto joined = ring::compose(two, {.a0 = 0, .a1 = 40}, 1.5);
    require(joined.size() == 3 && joined.back().merged, "inner band, two small");
  }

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

  std::size_t moreSectors(const iris::SectorRing& ring) {
    return static_cast<std::size_t>(std::ranges::count_if(ring.sectors, [](const iris::Sector& sector) {
      return sector.kind != iris::SectorKind::Entry;
    }));
  }

  // The compact dial shows one more entry than its arc count instead of a piece for that one.
  void irisCompactMainRing() {
    section();
    iris::SceneInput input;
    input.width = 700;
    input.height = 400;
    input.compact = true;
    const auto probe = iris::buildScene(filesTree(40), input);
    require(probe.has_value(), "compact dial lays out");
    const auto arcs = iris::compactArcCount(probe->dial);
    const auto exact = iris::buildScene(filesTree(arcs + 1), input);
    require(exact && moreSectors(exact->main) == 0 && exact->main.sectors.size() == arcs + 1, "arcs + 1 entries");
    const auto two = iris::buildScene(filesTree(arcs + 2), input);
    require(two && moreSectors(two->main) == 1 && two->main.sectors.back().merged.size() == 2, "arcs + 2 entries");
  }

  // The parent's ring keeps the one small entry as itself.
  void irisContextRing() {
    section();
    auto tree = workbenchTree(
        {{.parent = -1, .name = "p", .folder = true, .bytes = 100000, .items = 4},
         {.parent = 0, .name = "c", .folder = true, .bytes = 90000, .items = 1},
         {.parent = 0, .name = "big", .bytes = 9000},
         {.parent = 0, .name = "tiny", .bytes = 1}},
        0
    );
    tree.root = 1;
    tree.ancestors = {0};
    iris::SceneInput input;
    input.width = 1400;
    input.height = 737;
    const auto scene = iris::buildScene(tree, input);
    require(scene && !scene->rings.empty(), "context ring exists");
    require(moreSectors(scene->rings[0]) == 0 && scene->rings[0].sectors.size() == 3, "context ring, one small");
  }

  void nestTiles() {
    section();
    const NestSize min{.w = 70, .h = 44};
    for (const double w : {120.0, 200.0, 300.0, 450.0, 700.0, 900.0}) {
      for (const double h : {80.0, 140.0, 220.0, 360.0}) {
        for (std::size_t count = 2; count <= 16; ++count) {
          for (int shape = 0; shape <= 5; ++shape) {
            for (const std::size_t cap : {std::size_t{700}, std::size_t{5}}) {
              const auto weights = shapeOf(count, shape);
              const auto layout = layoutNestTiles(weights, {.x = 0, .y = 0, .w = w, .h = h}, min, cap);
              require(
                  !layout.more || layout.tiles.size() + 1 != count,
                  std::format("nest {}x{}, {} entries, shape {}, cap {}", w, h, count, shape, cap)
              );
            }
          }
        }
      }
    }
  }

  void flameRow() {
    section();
    for (const double width : {60.0, 150.0, 400.0, 900.0}) {
      for (const double min : {10.0, 24.0, 40.0}) {
        for (std::size_t count = 2; count <= 20; ++count) {
          for (int shape = 0; shape <= 5; ++shape) {
            const auto shares = shapeOf(count, shape);
            for (const bool pinned : {false, true}) {
              FlameRowOptions options;
              options.min = min;
              options.pin = pinned ? count - 1 : kNoFlameItem;
              options.pinMin = min;
              const auto split = flameRowLayout(shares, 0, width, options);
              require(
                  !split.more || split.more->indices.size() != 1,
                  std::format("flame {} px, min {}, {} entries, shape {}, pin {}", width, min, count, shape, pinned)
              );
            }
          }
        }
      }
    }
  }

  void ladderRow() {
    section();
    for (const double width : {60.0, 150.0, 400.0, 900.0}) {
      for (std::size_t count = 2; count <= 70; ++count) {
        for (int shape = 0; shape <= 5; ++shape) {
          const auto shares = shapeOf(count, shape);
          LadderSegmentOptions options;
          const auto plain = ladderSegments(shares, count, width, options);
          require(
              !plain.rest || plain.rest->count != 1,
              std::format("ladder {} px, {} entries, shape {}", width, count, shape)
          );
          options.force = LadderForce{.index = count - 1, .share = shares.back()};
          const auto forced = ladderSegments(shares, count, width, options);
          require(
              !forced.rest || forced.rest->count != 1,
              std::format("ladder forced {} px, {} entries, shape {}", width, count, shape)
          );
        }
      }
    }
  }

  void flowColumns() {
    section();
    std::vector<WorkbenchRow> rows{{.parent = -1, .name = "r", .folder = true, .bytes = 1e6, .items = 9}};
    std::vector<std::string> names;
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
    const auto named = std::ranges::count_if(topology.records, [](const FlowRecord& record) {
      return record.kind == FlowRecordKind::Folder;
    });
    require(named == 9 + 4, "flow draws the ninth folder and the fourth subfolder");
  }

  // The ring around the core: a pinned small entry beside one other small one leaves no merged segment of one.
  void nestRingSegments() {
    section();
    std::vector<BandItem> items{{.key = 0, .share = 90}, {.key = 1, .share = 9}, {.key = 2, .share = 0.01}};
    items.push_back({.key = 3, .share = 0}); // the on-path folder, not listed among the entries
    const auto segments = partition(items, 400, {.minLength = 6, .pinKey = 3, .pinMinimum = 10});
    for (const auto& segment : segments) {
      require(!segment.merged || segment.keys.size() != 1, "nest ring, pinned and one small entry");
    }
    const auto second = partition(items, 400, {.minLength = 20, .pinKey = 3, .pinMinimum = 10});
    for (const auto& segment : second) {
      require(!segment.merged || segment.keys.size() != 1, "nest ring, wide minimum");
    }
  }

  void atlasPacking() {
    section();
    const auto counts = {std::size_t{61}, std::size_t{62}, std::size_t{70}};
    for (const auto count : counts) {
      const auto tree = filesTree(count);
      const auto packing = packFolder(tree, 0, {}, {});
      require(packing.rest.size() != 1, std::format("atlas packing of {} entries", count));
    }
    // A forced entry that leaves one behind.
    const auto tree = filesTree(62);
    const std::vector<NodeId> extra{62};
    const auto packing = packFolder(tree, 0, {}, extra);
    require(packing.rest.size() != 1, "atlas packing with a forced entry");
    const auto shown = std::ranges::count_if(packing.items, [](const PackedItem& item) { return !item.more; });
    require(shown == 62, "atlas shows every entry when one would be left");
  }
} // namespace

int main() {
  fullDialRing();
  compactDialRing();
  contextRingSegments();
  innerBandPieces();
  irisCompactMainRing();
  irisContextRing();
  nestTiles();
  flameRow();
  ladderRow();
  flowColumns();
  nestRingSegments();
  atlasPacking();
  TEST_CHECK(tally.failures == 0);
  return 0;
}
