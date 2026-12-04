// What the cache says of a folder a cached ancestor records, apart from its own table: the folder's own table and its
// record in an ancestor's table are asked for separately, the walk time of a table survives an amendment and moves
// with a new walk, and refresh() marks one folder's table for a new walk without marking the folders above it.
#include "browser/measure_cache.h"
#include "fs/measure_amend.h"
#include "measure_table_text.h"
#include "temp_folder.h"
#include "test_check.h"

#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <glib.h>
#include <thread>
#include <vector>

namespace {
  namespace fs = std::filesystem;
  using luciole::Location;
  using luciole::MeasureCache;
  using luciole::MeasureFind;
  using luciole::MeasurePriority;
  using luciole::SubtreeMeasureService;

  void pumpUntil(const std::function<bool()>& done) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (!done()) {
      while (g_main_context_iteration(nullptr, false)) {
      }
      TEST_CHECK(std::chrono::steady_clock::now() < deadline);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

  luciole::MeasureServiceOptions serviceOptions() {
    luciole::MeasureServiceOptions options;
    options.publishInterval = std::chrono::milliseconds(1);
    options.walk.progressPace = 0;
    return options;
  }

  luciole::MeasureCacheOptions cacheOptions() {
    return {.recordBudget = 1000, .checkAge = std::chrono::hours(1), .maxAge = std::chrono::hours(1)};
  }

  MeasureFind settle(MeasureCache& cache, const Location& folder) {
    MeasureFind found;
    pumpUntil([&] {
      found = cache.measure(folder, MeasurePriority::Current);
      return found.entry() != nullptr && !found.measuring && !found.stale;
    });
    return found;
  }

  // Three folders of two files of ten bytes.
  Location tree(const fs::path& root) {
    for (int d = 0; d < 3; ++d) {
      for (int f = 0; f < 2; ++f) {
        const auto path = root / std::format("d{}", d) / std::format("f{}", f);
        fs::create_directories(path.parent_path());
        std::ofstream(path) << "0123456789";
      }
    }
    return Location::fromPath(root.native());
  }

  void ownAndAncestor(const fs::path& base) {
    SubtreeMeasureService service(serviceOptions());
    MeasureCache cache(service, cacheOptions());
    const auto parent = tree(base / "own");
    const auto child = parent.child("d1");
    TEST_CHECK(cache.own(parent).entry() == nullptr && cache.inAncestor(child).entry() == nullptr);
    const auto measured = settle(cache, parent);
    // The parent's table records the child; the child has no table of its own.
    const auto own = cache.own(child);
    TEST_CHECK(own.entry() == nullptr && own.table == nullptr);
    const auto recorded = cache.inAncestor(child);
    TEST_CHECK(recorded.table == measured.table && recorded.entry() != nullptr && recorded.entry()->name == "d1");
    TEST_CHECK(recorded.entry()->totals.files == 2 && recorded.measured == measured.measured);
    TEST_CHECK(cache.find(child).entry() == recorded.entry());
    // The parent is its own table, and nothing above it is cached.
    TEST_CHECK(cache.own(parent).table == measured.table && cache.own(parent).record == 0);
    TEST_CHECK(cache.inAncestor(parent).entry() == nullptr);
    TEST_CHECK(cache.tables() == 1);
    // Once the child has its table, find() prefers it and the two accessors tell them apart.
    const auto alone = settle(cache, child);
    TEST_CHECK(alone.table != measured.table && alone.record == 0);
    TEST_CHECK(cache.own(child).table == alone.table);
    TEST_CHECK(cache.inAncestor(child).table == measured.table);
    TEST_CHECK(cache.find(child).table == alone.table);
    // A folder that no table records is in neither.
    TEST_CHECK(cache.inAncestor(parent.child("nothing")).entry() == nullptr);
    TEST_CHECK(cache.own(parent.child("nothing")).entry() == nullptr);
  }

  void refreshMarksOneFolder(const fs::path& base) {
    SubtreeMeasureService service(serviceOptions());
    MeasureCache cache(service, cacheOptions());
    const auto parent = tree(base / "refresh");
    const auto child = parent.child("d2");
    const auto top = settle(cache, parent);
    const auto first = settle(cache, child);
    int heard = 0;
    const auto id = cache.addListener([&] { ++heard; });
    cache.refresh(parent.child("nothing")); // no table: nothing to mark, nobody told
    TEST_CHECK(heard == 0);
    std::ofstream(base / "refresh" / "d2" / "extra") << "01234";
    cache.refresh(child);
    TEST_CHECK(heard == 1);
    TEST_CHECK(cache.own(child).stale && !cache.own(parent).stale && !cache.find(parent).stale);
    const auto again = settle(cache, child);
    TEST_CHECK(again.table != first.table && again.entry()->totals.files == 3);
    TEST_CHECK(again.measured > first.measured);
    TEST_CHECK(cache.own(parent).table == top.table && cache.own(parent).measured == top.measured);
    // invalidate() marks the folders above as well, which is what refresh() does not do.
    cache.invalidate(child);
    TEST_CHECK(cache.own(parent).stale);
    cache.removeListener(id);
  }

  void walkTimeFollowsWalks(const fs::path& base) {
    const auto root = base / "time";
    const auto parent = tree(root);
    luciole::MeasureServiceOptions options = serviceOptions();
    options.walk.entryBudget = 1; // d0 is entered and cut; d1 and d2 are never entered
    SubtreeMeasureService service(options);
    MeasureCache cache(service, cacheOptions());
    const auto first = settle(cache, parent);
    TEST_CHECK(first.measured != std::chrono::steady_clock::time_point{});
    // An amendment replaces the table the cache serves and leaves the time of the walk.
    std::vector<luciole::MeasureAmendment> amendments;
    for (const char* name : {"d1", "d2"}) {
      amendments.push_back(
          luciole::test::amendment(
              name, luciole::measureSubtree(Location::fromPath((root / name).native()), luciole::MeasureOptions{})
          )
      );
    }
    const auto amended = cache.amend(parent, first.table, amendments);
    TEST_CHECK(amended != nullptr && amended != first.table);
    const auto after = cache.find(parent);
    TEST_CHECK(after.table == amended && after.measured == first.measured);
    // A new walk moves it.
    cache.invalidate(parent);
    const auto second = settle(cache, parent);
    TEST_CHECK(second.table != amended && second.measured > first.measured);
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("measure-cache-recorded");
  ownAndAncestor(folder.path());
  refreshMarksOneFolder(folder.path());
  walkTimeFollowsWalks(folder.path());
  return 0;
}
