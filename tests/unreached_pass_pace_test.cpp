// The second pass puts what its walks found into the folder's table in batches, and a batch waits at least a multiple
// of what the one before it cost, the last one excepted.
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
#include <string>
#include <thread>

namespace {
  namespace fs = std::filesystem;
  using luciole::Location;
  using luciole::MeasureCache;
  using luciole::MeasureTable;
  using luciole::SubtreeMeasureService;
  using luciole::UnreachedPass;

  struct Scratch : luciole::test::TempFolder {
    Scratch() : TempFolder("luciole-pass-pace") {}
  };

  void pumpUntil(const std::function<bool()>& done) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (!done()) {
      while (g_main_context_iteration(nullptr, false)) {
      }
      TEST_CHECK(std::chrono::steady_clock::now() < deadline);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

  // `count` folders of `files` files each.
  Location tree(const fs::path& root, int count, int files) {
    for (int i = 0; i < count; ++i) {
      for (int file = 0; file < files; ++file) {
        fs::create_directories(root / std::format("s{:03}", i));
        std::ofstream(root / std::format("s{:03}", i) / std::format("f{}", file)) << "0123456789";
      }
    }
    return Location::fromPath(root.native());
  }

  // The tables the cache holds for the folder while the pass runs with one walk at a time, each counted once.
  int tablesWhilePassRuns(const fs::path& base, const std::string& name, std::uint32_t pace) {
    constexpr int kCount = 6;
    luciole::MeasureServiceOptions options;
    options.publishInterval = std::chrono::milliseconds(1);
    options.walk.progressPace = 0;
    options.walk.entryBudget = 3; // a few files below the root's folders: every folder is held
    SubtreeMeasureService service(options);
    MeasureCache cache(service);
    const auto folder = tree(base / name, kCount, 5);
    luciole::MeasureFind found;
    pumpUntil([&] {
      found = cache.measure(folder, luciole::MeasurePriority::Current);
      return found.entry() != nullptr && !found.measuring;
    });
    UnreachedPass pass(cache, {.children = 1000, .applyEvery = std::chrono::milliseconds(0), .pace = pace, .ahead = 0});
    std::shared_ptr<const MeasureTable> last = found.table;
    int tables = 0;
    pumpUntil([&] {
      pass.update(folder, cache.find(folder).table, 1);
      if (const auto now = cache.find(folder).table; now != last) {
        last = now;
        ++tables;
      }
      return !pass.pending();
    });
    return tables;
  }

  // Without a pace each folder's walk is its own batch; with a pace far above what a batch costs, the first batch
  // goes at once, the folders that finish meanwhile wait, and the last one takes them all.
  void batchesWaitForTheLastOnesCost(const fs::path& base) {
    TEST_CHECK(tablesWhilePassRuns(base, "free", 0) == 6);
    TEST_CHECK(tablesWhilePassRuns(base, "paced", 1'000'000) == 2);
  }
} // namespace

int main() {
  const Scratch scratch;
  batchesWaitForTheLastOnesCost(scratch.path());
  return 0;
}
