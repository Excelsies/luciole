// A folder over the limit changes on disk while its walk runs, with a Workbench model and a List's hold on it: the walk
// is followed by one more, the second pass fills the subfolders the first never entered, the numbers are exact, and
// then nothing runs: no walk starts and the cache does not notify. Real tree, real watch, the real cache and pass; the
// first walk is held by a gate.
#include "app/page/listed_folder_sizes.h"
#include "browser/entry_details.h"
#include "browser/workbench_model.h"
#include "shared_totals_rig.h"
#include "temp_folder.h"
#include "test_check.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <string>

namespace {
  using namespace luciole;
  namespace fs = std::filesystem;
  constexpr int kCount = 8;
  constexpr std::uint64_t kBudget = 31; // entries below the folder's own that one walk counts

  // Folder `i` holds 10 + 2i files of 100 bytes, more entries than the walk's budget in all.
  std::uint64_t cellBytes(int i) { return 100ULL * static_cast<std::uint64_t>(10 + (2 * i)); }

  void aChangeDuringTheWalkEndsInOneQuietExactState() {
    luciole::test::TempFolder temp("luciole-changed");
    const auto folder = temp.path() / "siblings";
    for (int i = 0; i < kCount; ++i) {
      for (int file = 0; file < 10 + (2 * i); ++file) {
        test::shared::put(folder / std::format("s{:04}", i) / std::format("f{}", file), 100);
      }
    }
    test::shared::Gate gate;
    SubtreeMeasureService service(test::shared::serviceOptions(gate, kBudget));
    MeasureCache cache(service);
    const auto place = Location::fromPath(folder.native());
    std::size_t notifications = 0;
    const auto listener = cache.addListener([&notifications] { ++notifications; });
    gate.armed = true; // the walk stops at its first partial table
    ListedFolderSizes listed(cache, [] {});
    listed.sync(&place, true);
    WorkbenchModel model(cache, {.ancestorLevels = 0});
    model.setLocation(place);
    test::shared::pumpUntil([&] { return gate.heldNow() > 0; });
    TEST_CHECK(cache.own(place).measuring);
    // The change: a new file in the folder itself, which its watch reports to the model.
    test::shared::put(folder / "added", 700);
    test::shared::pumpUntil([&] { return cache.own(place).stale; });
    gate.release();
    test::shared::pumpUntil([&] {
      const auto snapshot = model.snapshot();
      const auto found = cache.own(place);
      if (!snapshot || model.measuring() || found.measuring || found.stale) {
        return false;
      }
      for (int i = 0; i < kCount; ++i) {
        if (snapshot->folderSizeText(std::format("s{:04}", i)) != folderSizeText(cellBytes(i), false)) {
          return false;
        }
      }
      return true;
    });
    std::uint64_t all = 700;
    for (int i = 0; i < kCount; ++i) {
      all += cellBytes(i);
    }
    TEST_CHECK(cache.own(place).table->records[0].totals.apparentBytes == all);
    // Settled: the cache and the watch are quiet for a second, then two seconds of nothing.
    test::shared::pumpUntilQuiet(
        [&] { return notifications + static_cast<std::size_t>(model.serial()); }, std::chrono::seconds(1)
    );
    const auto notified = notifications;
    const auto measured = cache.own(place).measured;
    const auto serial = model.serial();
    test::shared::pumpFor(std::chrono::seconds(2));
    TEST_CHECK(notifications == notified);
    TEST_CHECK(cache.own(place).measured == measured);
    TEST_CHECK(model.serial() == serial);
    TEST_CHECK(service.status().queued == 0 && service.status().running == 0);
    cache.removeListener(listener);
  }
} // namespace

int main() {
  aChangeDuringTheWalkEndsInOneQuietExactState();
  return 0;
}
