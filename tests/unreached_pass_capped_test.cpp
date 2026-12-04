#include "browser/measure_cache.h"
#include "browser/measured_tree.h"
#include "browser/unreached_pass.h"
#include "temp_folder.h"
#include "test_check.h"
#include "workbench/not_counted.h"

#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <glib.h>
#include <string>
#include <thread>

// More unfinished folders than the walk names (its folded cap): the pass measures the named ones, the others have no
// name to plan, and the folder still reads as a lower bound everywhere.
namespace {
  namespace fs = std::filesystem;
  using luciole::Location;
  using luciole::MeasureCache;
  using luciole::MeasureTable;
  using luciole::SubtreeMeasureService;
  using luciole::UnreachedPass;

  void pumpUntil(const std::function<bool()>& done) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (!done()) {
      while (g_main_context_iteration(nullptr, false)) {
      }
      TEST_CHECK(std::chrono::steady_clock::now() < deadline);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

  void writeFile(const fs::path& path, std::size_t bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << std::string(bytes, 'x');
    TEST_CHECK(out.good());
  }

  luciole::MeasureServiceOptions options() {
    luciole::MeasureServiceOptions result;
    result.publishInterval = std::chrono::milliseconds(1);
    result.walk.progressPace = 0;
    result.workers = 1;
    result.walk.entryBudget = 3; // a folder of two files ends exact alone; the twelve folders together do not
    result.walk.childCap = 2;
    result.walk.foldedCap = 3;
    return result;
  }

  int neverEntered(const MeasureTable& table) {
    int count = 0;
    const auto& top = table.records[0];
    for (auto c = top.firstChild; c < top.firstChild + top.childCount; ++c) {
      count += table.records[c].flags.notEntered ? 1 : 0;
    }
    if (top.folded) {
      for (const auto& entry : top.folded->entries) {
        count += (entry.flags & luciole::FoldedChildren::kNotEntered) != 0 ? 1 : 0;
      }
    }
    return count;
  }

  void foldersWithoutANameKeepTheRootALowerBound(const fs::path& base) {
    const auto root = base / "capped";
    for (int i = 0; i < 12; ++i) {
      for (int file = 0; file < 2; ++file) {
        writeFile(root / std::format("s{:03}", i) / std::format("f{}", file), 100);
      }
    }
    SubtreeMeasureService service(options());
    MeasureCache cache(service);
    const auto folder = Location::fromPath(root.native());
    luciole::MeasureFind found;
    pumpUntil([&] {
      found = cache.measure(folder, luciole::MeasurePriority::Current);
      return found.entry() != nullptr && !found.measuring;
    });
    TEST_CHECK(found.table->records[0].folded && found.table->records[0].folded->capped);
    UnreachedPass pass(cache, {.children = 2, .applyEvery = std::chrono::milliseconds(0)});
    pumpUntil([&] {
      pass.update(folder, cache.find(folder).table, 1);
      return !pass.pending();
    });
    const auto after = cache.find(folder).table;
    TEST_CHECK(neverEntered(*after) == 0);
    const auto& top = after->records[0];
    // Every folder with a name is measured exact, so only the folders without a name keep the root a lower bound.
    TEST_CHECK(top.flags.truncated && top.folded && top.folded->capped);
    for (auto c = top.firstChild; c < top.firstChild + top.childCount; ++c) {
      TEST_CHECK(!after->records[c].flags.truncated && !after->records[c].flags.notEntered);
    }
    for (const auto& entry : top.folded->entries) {
      TEST_CHECK(!luciole::FoldedChildren::cut(entry.flags));
    }
    // The readers of the root say it is a lower bound and why.
    luciole::MeasuredTreeInput input{.current = folder, .entries = {}, .ancestors = {}, .visits = {}, .now = 1000};
    const auto measured = luciole::buildMeasuredTree(input, *cache.view());
    const auto& tree = measured.tree;
    TEST_CHECK(tree.nodes[tree.root].lowerBound);
    TEST_CHECK(luciole::workbench::notCountedText(tree, tree.root).contains("not counted in full"));
  }
} // namespace

int main() {
  const luciole::test::TempFolder scratch("luciole-unreached-capped");
  foldersWithoutANameKeepTheRootALowerBound(scratch.path());
  return 0;
}
