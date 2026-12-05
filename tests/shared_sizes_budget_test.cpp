// Pages whose folders cannot all stay in the cache, and a folder the walker refuses, do not keep the cache walking:
// the pages settle, and the rows still get their numbers. Real trees, the real measure cache and source.
#include "app/page/listed_folder_sizes.h"
#include "shared_totals_rig.h"
#include "temp_folder.h"
#include "test_check.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <set>
#include <string>

namespace {
  using namespace luciole;
  namespace fs = std::filesystem;
  constexpr int kChildren = 40;

  // `name` holds kChildren subfolders of one file of 10 bytes: 41 records.
  fs::path folderOf(const fs::path& root, const std::string& name) {
    for (int i = 0; i < kChildren; ++i) {
      test::shared::put(root / name / std::format("d{:02}", i) / "f", 10);
    }
    return root / name;
  }

  // Two pages on folders whose tables together exceed the record budget: each walk is taken once, the cache is then
  // quiet, and the rows of both folders are answered, from the table that stayed or from walks of their own.
  void twoPagesThatCannotBothFitSettle() {
    luciole::test::TempFolder temp("luciole-budget");
    const auto a = folderOf(temp.path(), "a");
    const auto b = folderOf(temp.path(), "b");
    test::shared::Gate gate;
    test::shared::Rig rig(gate, std::numeric_limits<std::size_t>::max(), 60);
    const auto placeA = Location::fromPath(a.native());
    const auto placeB = Location::fromPath(b.native());
    std::set<std::int64_t> walks; // the walk times seen for the two folders
    std::size_t notifications = 0;
    const auto listener = rig.cache.addListener([&] {
      ++notifications;
      for (const auto* place : {&placeA, &placeB}) {
        if (const auto found = rig.cache.own(*place); found.table) {
          walks.insert(found.measured.time_since_epoch().count());
        }
      }
    });
    ListedFolderSizes first(rig.cache, [] {});
    ListedFolderSizes second(rig.cache, [] {});
    first.sync(&placeA, true);
    second.sync(&placeB, true);
    // Both folders have been walked, and then the cache goes quiet: no notification for kQuiet; at most 20 s in all.
    constexpr auto kQuiet = std::chrono::milliseconds(500);
    auto last = std::chrono::steady_clock::now();
    std::size_t seen = notifications;
    test::shared::pumpUntil([&] {
      const auto now = std::chrono::steady_clock::now();
      if (notifications != seen) {
        seen = notifications;
        last = now;
      }
      return walks.size() >= 2 && now - last >= kQuiet;
    });
    const auto settled = notifications;
    test::shared::pumpFor(std::chrono::milliseconds(1500)); // the cache stays quiet
    TEST_CHECK(notifications == settled);
    TEST_CHECK(walks.size() <= 3);
    for (const auto* folder : {&a, &b}) {
      test::shared::Call call(test::shared::rowOf(*folder / "d05"));
      const auto answer = call.wait();
      TEST_CHECK(answer && answer->phase == FolderTotalsPhase::Complete && answer->bytes == 10);
    }
    rig.cache.removeListener(listener);
  }

  // F5 while the folder's walk runs asks for one more walk when that walk ends. A walk that never ends, because its
  // table was dropped for room, takes the request with it: the table of the walk that comes later is not followed by
  // another.
  void aRequestDiesWithTheWalkItWasMadeDuring() {
    luciole::test::TempFolder temp("luciole-request");
    const auto a = folderOf(temp.path(), "a");
    const auto b = folderOf(temp.path(), "b");
    test::shared::Gate gate;
    test::shared::Rig rig(gate, std::numeric_limits<std::size_t>::max(), 60);
    const auto placeA = Location::fromPath(a.native());
    const auto placeB = Location::fromPath(b.native());
    (void)test::shared::settle(rig.cache, b);
    std::set<std::int64_t> walksOfA;
    std::size_t notifications = 0;
    const auto listener = rig.cache.addListener([&] {
      ++notifications;
      if (const auto found = rig.cache.own(placeA); found.table && !found.measuring) {
        walksOfA.insert(found.measured.time_since_epoch().count());
      }
    });
    gate.armed = true;
    ListedFolderSizes listed(rig.cache, [] {});
    listed.sync(&placeA, true);
    test::shared::pumpUntil([&] { return gate.heldNow() > 0; });
    listed.remeasure(nullptr); // the walk of A is running: one more is asked for when it ends
    rig.cache.invalidate(placeB);
    const auto other = rig.cache.lease(placeB);
    (void)rig.cache.measure(placeB, MeasurePriority::Current); // B's table is newer than A's: A's goes for room
    test::shared::pumpUntil([&] { return rig.cache.own(placeA).table == nullptr; });
    gate.release();
    const auto again = rig.cache.lease(placeA);
    (void)test::shared::settle(rig.cache, a);
    constexpr auto kQuiet = std::chrono::milliseconds(500);
    auto last = std::chrono::steady_clock::now();
    std::size_t seen = notifications;
    test::shared::pumpUntil([&] {
      const auto now = std::chrono::steady_clock::now();
      if (notifications != seen) {
        seen = notifications;
        last = now;
      }
      return now - last >= kQuiet;
    });
    TEST_CHECK(walksOfA.size() == 1);
    rig.cache.removeListener(listener);
  }

  // A page whose folder the walker refuses (here: a folder that is gone) asks once. Other pages keep the cache busy,
  // and the refused folder is not walked again with each of their stamp checks: the page's rows are not asked again,
  // and the folder's own rows are left to upstream's walk.
  void aFolderTheWalkerRefusesIsNotWalkedAgain() {
    luciole::test::TempFolder temp("luciole-refused");
    const auto gone = temp.path() / "gone";
    const auto busy = folderOf(temp.path(), "busy");
    test::shared::Gate gate;
    SubtreeMeasureService service(test::shared::serviceOptions(gate, std::numeric_limits<std::size_t>::max()));
    MeasureCache cache(
        service,
        {.recordBudget = 250'000, .checkAge = std::chrono::milliseconds(20), .maxAge = std::chrono::milliseconds(40)}
    );
    const auto place = Location::fromPath(gone.native());
    const auto other = Location::fromPath(busy.native());
    int changed = 0;
    ListedFolderSizes listed(cache, [&changed] { ++changed; });
    listed.sync(&place, true);
    const auto lease = cache.lease(other);
    for (int round = 0; round < 40; ++round) { // 40 walks of the busy folder, each one a notification
      cache.invalidate(other);
      (void)cache.measure(other, MeasurePriority::Current);
      test::shared::pumpFor(std::chrono::milliseconds(30));
    }
    TEST_CHECK(cache.own(place).table == nullptr);
    TEST_CHECK(changed == 0);
  }
} // namespace

int main() {
  twoPagesThatCannotBothFitSettle();
  aRequestDiesWithTheWalkItWasMadeDuring();
  aFolderTheWalkerRefusesIsNotWalkedAgain();
  return 0;
}
