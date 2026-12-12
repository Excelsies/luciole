// A merged "more" piece of the Iris rings stands for two or more entries: when one entry is left over, the dial draws
// it as itself. Each section runs one ring layout over many shapes of input, fails on a merged piece of exactly one
// entry, checks that every entry is in exactly one piece, and fails when no input reached the lone case.
#include "test_check.h"
#include "workbench/iris_scene.h"
#include "workbench/ring_geometry.h"
#include "workbench_fixture.h"
#include "workbench_merged_piece_support.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <random>
#include <string>
#include <vector>

namespace {
  using namespace luciole::workbench;
  using luciole::test::WorkbenchRow;
  using luciole::test::workbenchTree;
  using namespace luciole::test::merged;

  // Arcs that fill the circle, one for each shown entry and one for a merged piece.
  void checkArcs(const ring::ArcFit& fit, std::size_t count, const std::string& what) {
    const std::size_t merged = fit.more ? count - fit.shown : 0;
    require(std::abs(sumOf(fit.angles) - 360.0) < 1e-6, what + ": angles do not fill the circle");
    require(fit.angles.size() == fit.shown + (fit.more ? 1 : 0), what + ": arcs and pieces differ");
    require(fit.shown + merged == count, what + ": an entry is in no piece");
    require(!fit.more || merged >= 2, what + ": merged piece of one entry");
  }

  void fullDialRing() {
    section();
    for (std::size_t count = 2; count <= 14; ++count) {
      for (int shape = 0; shape < kShapes; ++shape) {
        for (std::size_t rows = 1; rows <= 6; ++rows) {
          const auto fit = ring::fitCount(shapeOf(count, shape), rows, 1.5);
          checkArcs(fit, count, std::format("fitCount {} entries, {} rows, shape {}", count, rows, shape));
          // The lone arc keeps the width of the "+N more" arc.
          reachedLone(!fit.more && fit.shown == count && std::abs(fit.angles.back() - ring::kMoreDegrees) < 1e-9);
        }
      }
    }
    endSection("fitCount");
  }

  // Four entries of which the last is tiny, two rows a column: the whole ring does not split, and the one entry
  // beyond the best fit is drawn with the "+1 more" arc's width.
  void fullDialLoneArc() {
    section();
    const std::vector<double> weights{0.4061, 0.3707, 0.2200, 0.0033};
    const auto fit = ring::fitCount(weights, 2, 1.5);
    require(fit.shown == 4 && !fit.more && fit.angles.size() == 4, "fitCount, lone entry shown");
    require(std::abs(fit.angles.back() - ring::kMoreDegrees) < 1e-9, "fitCount, lone arc width");
    require(fit.split >= 1 && fit.split <= 3, "fitCount, lone entry has a column");
  }

  void compactDialRing() {
    section();
    for (std::size_t count = 2; count <= 14; ++count) {
      for (int shape = 0; shape < kShapes; ++shape) {
        for (std::size_t wanted = 1; wanted <= 9; ++wanted) {
          const auto fit = ring::fitCompact(shapeOf(count, shape), wanted, 1.5);
          checkArcs(fit, count, std::format("fitCompact {} entries, {} arcs, shape {}", count, wanted, shape));
          reachedLone(!fit.more && count == wanted + 1);
          require(
              !(count == wanted + 1) || std::abs(fit.angles.back() - ring::kCompactMoreDegrees) < 1e-9,
              "fitCompact, lone arc width"
          );
        }
      }
    }
    endSection("fitCompact");
  }

  // One entry under the merge angle stays an entry of the ring; two of them still merge.
  void contextRingSegments() {
    section();
    const std::vector<double> one{90000, 9000, 100};
    const auto kept = ring::ringSegments(one, 0, 2.0);
    require(
        kept.merged.empty() && kept.segments.size() == 3 && !kept.segments.back().merged, "context ring, one small"
    );
    const auto covers = [](const ring::RingSplit& split, std::size_t count) {
      std::vector<int> seen(count, 0);
      double turn = 0;
      for (const auto& segment : split.segments) {
        turn += segment.arc.a1 - segment.arc.a0;
        if (!segment.merged) {
          ++seen[segment.entry];
        }
      }
      for (const auto index : split.merged) {
        ++seen[index];
      }
      return std::ranges::all_of(seen, [](int times) { return times == 1; }) && std::abs(turn - 360.0) < 1e-6;
    };
    reachedLone(covers(kept, 3));
    const std::vector<double> two{90000, 9000, 100, 90};
    const auto joined = ring::ringSegments(two, 0, 2.0);
    require(joined.merged.size() == 2 && joined.segments.back().merged && covers(joined, 4), "context ring, two small");
    endSection("context ring");
  }

  void innerBandPieces() {
    section();
    const auto covers = [](const std::vector<ring::RingSegment>& pieces, std::size_t count, std::size_t merged) {
      std::size_t entries = 0;
      double span = 0;
      for (const auto& piece : pieces) {
        entries += piece.merged ? 0 : 1;
        span += piece.arc.a1 - piece.arc.a0;
      }
      return entries + merged == count && std::abs(span - 40.0) < 1e-6;
    };
    const std::vector<double> inner{9000, 900, 5};
    const auto pieces = ring::compose(inner, {.a0 = 0, .a1 = 40}, 1.5);
    require(pieces.size() == 3 && !pieces.back().merged && covers(pieces, 3, 0), "inner band, one small");
    reachedLone(pieces.size() == 3 && !pieces.back().merged);
    const std::vector<double> two{9000, 900, 5, 4};
    const auto joined = ring::compose(two, {.a0 = 0, .a1 = 40}, 1.5);
    require(joined.size() == 3 && joined.back().merged && covers(joined, 4, 2), "inner band, two small");
    endSection("inner band");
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
    reachedLone(exact && moreSectors(exact->main) == 0);
    const auto two = iris::buildScene(filesTree(arcs + 2), input);
    require(two && moreSectors(two->main) == 1 && two->main.sectors.back().merged.size() == 2, "arcs + 2 entries");
    endSection("compact dial");
  }

  // The full dial's label rows: every drawn entry has a row of its own, a column holds at most `rowsFit` rows, and
  // rows of one column are a row height apart, so no two labels overlap. Folders of 10 to 18 entries on the smallest
  // host the dial lays out, where a column holds the fewest rows.
  void irisFullDialRows() {
    section();
    iris::SceneInput input;
    input.width = 1400;
    input.height = 300;
    const auto dial = ring::fullDial(input.width, input.height);
    require(dial.has_value(), "full dial lays out");
    std::mt19937 generator(7);
    std::uniform_real_distribution<double> unit(0.01, 1.0);
    for (int trial = 0; trial < 600 && dial; ++trial) {
      const std::size_t count = 10 + static_cast<std::size_t>(trial % 9);
      std::vector<double> sizes;
      sizes.reserve(count);
      for (std::size_t i = 0; i < count; ++i) {
        sizes.push_back(1e6 * std::pow(unit(generator), 6));
      }
      std::ranges::sort(sizes, std::greater{});
      std::vector<std::string> names;
      std::vector<WorkbenchRow> rows{{.parent = -1, .name = "r", .folder = true, .bytes = 1e7, .items = 1.0 * count}};
      names.reserve(count);
      for (std::size_t i = 0; i < count; ++i) {
        names.push_back(std::format("d{}", i));
      }
      for (std::size_t i = 0; i < count; ++i) {
        rows.push_back({.parent = 0, .name = names[i], .folder = true, .bytes = sizes[i]});
      }
      const auto scene = iris::buildScene(workbenchTree(rows, 0), input);
      require(scene.has_value(), "full dial lays out the folder");
      if (!scene) {
        continue;
      }
      const auto& ringOf = scene->main;
      const bool all = ringOf.sectors.size() == count && moreSectors(ringOf) == 0;
      const auto& last = ringOf.sectors.back().arc;
      reachedLone(all && std::abs((last.a1 - last.a0) - ring::kMoreDegrees) < 1e-9);
      require(all || (moreSectors(ringOf) == 1 && ringOf.sectors.back().merged.size() >= 2), "full dial, merged piece");
      const auto shownRows = scene->rows.right.size() + scene->rows.left.size();
      require(shownRows == ringOf.sectors.size(), "full dial, an arc without a row");
      for (const auto* column : {&scene->rows.right, &scene->rows.left}) {
        require(column->size() <= dial->rowsFit, "full dial, a column over its rows");
        for (std::size_t i = 0; i < column->size(); ++i) {
          require(!(*column)[i].name.empty(), "full dial, an unnamed row");
          require(i == 0 || (*column)[i].y - (*column)[i - 1].y >= ring::kRowHeight - 1e-9, "full dial, rows overlap");
        }
      }
    }
    endSection("full dial rows");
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
    reachedLone(scene && moreSectors(scene->rings[0]) == 0);
    endSection("iris context ring");
  }

} // namespace

int main() {
  fullDialRing();
  fullDialLoneArc();
  compactDialRing();
  contextRingSegments();
  innerBandPieces();
  irisCompactMainRing();
  irisFullDialRows();
  irisContextRing();
  TEST_CHECK(tally.failures == 0);
  return 0;
}
