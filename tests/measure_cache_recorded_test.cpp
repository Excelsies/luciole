// What the cache says of a folder a cached ancestor records, apart from its own table: the folder's own table and its
// record in an ancestor's table are asked for separately, the walk time of a table survives an amendment and moves
// with a new walk, and refresh() marks one folder's table for a new walk without marking the folders above it.
#include "browser/measure_cache.h"
#include "fs/measure_amend.h"
#include "measure_table_text.h"
#include "shared_totals_rig.h"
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
  using luciole::test::shared::Gate;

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

  // A walk that has not published a table yet is still told: the folder is measuring, with nothing known of it.
  void ownTellsAWalkWithoutATable(const fs::path& base) {
    SubtreeMeasureService service(serviceOptions());
    MeasureCache cache(service, cacheOptions());
    const auto parent = tree(base / "unpublished");
    TEST_CHECK(!cache.own(parent).measuring);
    (void)cache.measure(parent, MeasurePriority::Current);
    const auto walking = cache.own(parent);
    TEST_CHECK(walking.measuring && walking.table == nullptr && walking.entry() == nullptr);
    TEST_CHECK(!cache.own(parent.child("d0")).measuring);
    settle(cache, parent);
    TEST_CHECK(!cache.own(parent).measuring);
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

  // A refresh while the folder is walked again: the table of that walk arrives stale and the next measure() walks once
  // more. A refresh of a table already marked tells nobody.
  void refreshDuringAWalk(const fs::path& base) {
    const auto parent = tree(base / "during");
    const auto child = parent.child("d0");
    Gate gate;
    auto options = serviceOptions();
    options.afterPartial = [&gate] { gate.hold(); };
    SubtreeMeasureService service(options);
    MeasureCache cache(service, cacheOptions());
    fs::create_directories(base / "during" / "d0" / "inner");
    std::ofstream(base / "during" / "d0" / "inner" / "x") << "01234";
    const auto first = settle(cache, child);
    int heard = 0;
    const auto id = cache.addListener([&] { ++heard; });
    cache.refresh(child);
    TEST_CHECK(heard == 1);
    cache.refresh(child); // already marked: nothing changed
    TEST_CHECK(heard == 1);
    gate.armed = true;
    TEST_CHECK(cache.measure(child, MeasurePriority::Current).measuring);
    pumpUntil([&] { return gate.heldNow() > 0; });
    cache.refresh(child); // the walk running now is already out of date
    gate.release();
    MeasureFind arrived;
    pumpUntil([&] {
      arrived = cache.own(child);
      return arrived.table != first.table && !arrived.measuring;
    });
    TEST_CHECK(arrived.stale);
    TEST_CHECK(cache.measure(child, MeasurePriority::Current).measuring);
    settle(cache, child);
    cache.removeListener(id);
  }

  // The nearest ancestor whose table lacks the folder is passed over, and the search stops eight levels up.
  void ancestorSearch(const fs::path& base) {
    {
      SubtreeMeasureService service(serviceOptions());
      MeasureCache cache(service, cacheOptions());
      const auto top = base / "skip";
      fs::create_directories(top / "mid");
      std::ofstream(top / "mid" / "a") << "0123";
      const auto mid = Location::fromPath((top / "mid").native());
      settle(cache, mid);
      fs::create_directories(top / "mid" / "leaf");
      std::ofstream(top / "mid" / "leaf" / "b") << "01234567";
      settle(cache, Location::fromPath(top.native()));
      const auto leaf = mid.child("leaf");
      TEST_CHECK(cache.own(mid).table != cache.own(Location::fromPath(top.native())).table);
      const auto found = cache.inAncestor(leaf);
      TEST_CHECK(found.table == cache.own(Location::fromPath(top.native())).table);
      TEST_CHECK(found.entry() != nullptr && found.entry()->name == "leaf" && found.entry()->totals.apparentBytes == 8);
    }
    auto options = serviceOptions();
    options.walk.detailDepth = 12;
    SubtreeMeasureService service(options);
    MeasureCache cache(service, cacheOptions());
    const auto top = base / "deep";
    auto folder = top;
    for (int level = 1; level <= 9; ++level) {
      folder /= std::format("l{}", level);
    }
    fs::create_directories(folder);
    std::ofstream(folder / "f") << "0";
    settle(cache, Location::fromPath(top.native()));
    auto place = Location::fromPath(top.native());
    for (int level = 1; level <= 9; ++level) {
      place = place.child(std::format("l{}", level));
      const auto found = cache.inAncestor(place);
      TEST_CHECK((found.entry() != nullptr) == (level <= 8));
    }
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("measure-cache-recorded");
  ownAndAncestor(folder.path());
  ownTellsAWalkWithoutATable(folder.path());
  refreshMarksOneFolder(folder.path());
  walkTimeFollowsWalks(folder.path());
  refreshDuringAWalk(folder.path());
  ancestorSearch(folder.path());
  return 0;
}
