#include "browser/measure_cache.h"
#include "browser/unreached_pass.h"
#include "temp_folder.h"
#include "test_check.h"

#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <glib.h>
#include <thread>

// The cache holds far fewer records than the folders the pass measures: the tables of finished walks are dropped as
// the budget requires, and the pass still ends with every named folder measured and the root's table amended.
namespace {
  namespace fs = std::filesystem;
  using luciole::Location;
  using luciole::MeasureCache;
  using luciole::SubtreeMeasureService;
  using luciole::UnreachedPass;

  constexpr int kFolders = 60;

  void pumpUntil(const std::function<bool()>& done) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (!done()) {
      while (g_main_context_iteration(nullptr, false)) {
      }
      TEST_CHECK(std::chrono::steady_clock::now() < deadline);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

  luciole::MeasureServiceOptions options() {
    luciole::MeasureServiceOptions result;
    result.publishInterval = std::chrono::milliseconds(1);
    result.walk.progressPace = 0;
    result.workers = 1;
    result.walk.entryBudget = 3; // a folder of two files ends exact alone; the sixty together do not
    result.walk.childCap = 2;
    return result;
  }

  int neverEntered(const luciole::MeasureTable& table) {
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

  void thePassEndsMeasuredOverTheBudget(const fs::path& base) {
    const auto root = base / "over";
    for (int i = 0; i < kFolders; ++i) {
      for (int file = 0; file < 2; ++file) {
        const auto path = root / std::format("s{:03}", i) / std::format("f{}", file);
        fs::create_directories(path.parent_path());
        std::ofstream(path) << "0123456789";
      }
    }
    SubtreeMeasureService service(options());
    // The root's table with its folded list costs about 20 records and the pass keeps up to twelve walks beside it, so
    // the budget has room for both and is still below the sixty folders.
    MeasureCache cache(service, {.recordBudget = 40});
    const auto folder = Location::fromPath(root.native());
    luciole::MeasureFind found;
    pumpUntil([&] {
      found = cache.measure(folder, luciole::MeasurePriority::Current);
      return found.entry() != nullptr && !found.measuring;
    });
    TEST_CHECK(neverEntered(*found.table) > 40);
    UnreachedPass pass(cache, {.children = 8, .applyEvery = std::chrono::milliseconds(0), .pace = 0, .ahead = 4});
    pumpUntil([&] {
      pass.update(folder, cache.find(folder).table, 1);
      return !pass.pending();
    });
    const auto after = cache.find(folder).table;
    TEST_CHECK(after != nullptr && neverEntered(*after) == 0);
    // Every folder holds two files of ten bytes, and each is counted once.
    TEST_CHECK(!after->records[0].flags.truncated);
    TEST_CHECK(after->records[0].totals.files == 2 * kFolders);
    TEST_CHECK(after->records[0].totals.apparentBytes == 20 * kFolders);
  }
} // namespace

int main() {
  const luciole::test::TempFolder scratch("luciole-unreached-budget");
  thePassEndsMeasuredOverTheBudget(scratch.path());
  return 0;
}
