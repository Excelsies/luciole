// Over the record budget the cache drops the table used longest ago, never the one used last, and a folder's table
// counts as used when it is looked up or measured.
#include "browser/measure_cache.h"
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
  using luciole::MeasurePriority;
  using luciole::SubtreeMeasureService;

  struct Scratch : luciole::test::TempFolder {
    Scratch() : TempFolder("luciole-cache-evict") {}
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

  void settle(MeasureCache& cache, const Location& folder) {
    luciole::MeasureFind found;
    pumpUntil([&] {
      found = cache.measure(folder, MeasurePriority::Current);
      return found.entry() != nullptr && !found.measuring && !found.stale;
    });
  }

  // `count` folders, each holding two folders: a table of 3 records.
  void tree(const fs::path& root, int count) {
    for (int d = 0; d < count; ++d) {
      for (int s = 0; s < 2; ++s) {
        const auto folder = root / std::format("d{}", d) / std::format("s{}", s);
        fs::create_directories(folder);
        std::ofstream(folder / "f") << "0123456789";
      }
    }
  }

  bool kept(const MeasureCache& cache, const Location& folder) { return cache.find(folder).entry() != nullptr; }

  luciole::MeasureServiceOptions serviceOptions() {
    luciole::MeasureServiceOptions options;
    options.publishInterval = std::chrono::milliseconds(1);
    options.walk.progressPace = 0;
    return options;
  }

  // Three tables fit; the fourth takes the one used longest ago, d1, because d0 was looked up after d1 was measured.
  void theTableUsedLongestAgoGoesFirst(const fs::path& base) {
    const auto root = base / "order";
    tree(root, 6);
    SubtreeMeasureService service(serviceOptions());
    MeasureCache cache(
        service, {.recordBudget = 10, .checkAge = std::chrono::hours(1), .maxAge = std::chrono::hours(1)}
    );
    const auto folder = Location::fromPath(root.native());
    settle(cache, folder.child("d0"));
    settle(cache, folder.child("d1"));
    settle(cache, folder.child("d2"));
    TEST_CHECK(cache.tables() == 3 && cache.records() == 9);
    TEST_CHECK(kept(cache, folder.child("d0"))); // used after d1 and d2 were measured
    settle(cache, folder.child("d3"));
    TEST_CHECK(cache.tables() == 3 && cache.records() == 9);
    TEST_CHECK(!kept(cache, folder.child("d1")));
    // Looked up in this order: d2, d3, d0. The next table takes d2.
    TEST_CHECK(kept(cache, folder.child("d2")) && kept(cache, folder.child("d3")) && kept(cache, folder.child("d0")));
    settle(cache, folder.child("d4"));
    TEST_CHECK(!kept(cache, folder.child("d2")));
    TEST_CHECK(kept(cache, folder.child("d3")) && kept(cache, folder.child("d0")) && kept(cache, folder.child("d4")));
  }

  // A lease does not keep a table: the one used longest ago goes whether or not a page holds a lease on it.
  void aLeasedTableGoesInItsTurn(const fs::path& base) {
    const auto root = base / "leased";
    tree(root, 6);
    SubtreeMeasureService service(serviceOptions());
    MeasureCache cache(
        service, {.recordBudget = 10, .checkAge = std::chrono::hours(1), .maxAge = std::chrono::hours(1)}
    );
    const auto folder = Location::fromPath(root.native());
    const auto lease = cache.lease(folder.child("d0"));
    settle(cache, folder.child("d0"));
    settle(cache, folder.child("d1"));
    settle(cache, folder.child("d2"));
    settle(cache, folder.child("d3"));
    TEST_CHECK(!kept(cache, folder.child("d0")) && kept(cache, folder.child("d1")));
  }
} // namespace

int main() {
  const Scratch scratch;
  theTableUsedLongestAgoGoesFirst(scratch.path());
  aLeasedTableGoesInItsTurn(scratch.path());
  return 0;
}
