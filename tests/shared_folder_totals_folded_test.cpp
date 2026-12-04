// A folder with more than 512 subfolders folds the smallest into a list inside its record. While the folder's walk
// still runs, the entries of that list that the walk finished are answered at once, and the ones it has not finished
// wait for the walk. Real trees, the real measure service and source.
#include "fs/folded_children.h"
#include "shared_totals_rig.h"
#include "temp_folder.h"
#include "test_check.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <memory>
#include <string>
#include <vector>

namespace {
  using namespace luciole;
  namespace fs = std::filesystem;
  constexpr int kFolders = 600; // over the 512 records a folder keeps
  constexpr int kBig = 30'000;  // files of the folder that keeps the walk running

  // The names in the folded list the walk finished: not partial, entered, not cut.
  std::vector<std::string> finishedFolded(const MeasureTable& table) {
    std::vector<std::string> names;
    if (table.records.empty() || table.records[0].folded == nullptr) {
      return names;
    }
    const auto& list = *table.records[0].folded;
    for (std::size_t i = 0; i < list.entries.size(); ++i) {
      const auto flags = list.entries[i].flags;
      constexpr std::uint8_t kNotFinished =
          FoldedChildren::kPartial | FoldedChildren::kNotEntered | FoldedChildren::kTruncated;
      if ((flags & kNotFinished) == 0 && list.entries[i].apparentBytes == 30) {
        names.emplace_back(list.nameOf(i));
      }
    }
    return names;
  }

  void finishedFoldedRowsAreAnsweredWhileTheParentWalks() {
    luciole::test::TempFolder temp("luciole-folded");
    const auto folder = temp.path() / "p";
    for (int i = 0; i < kFolders; ++i) {
      for (int file = 0; file < 3; ++file) {
        test::shared::put(folder / std::format("a{:03}", i) / std::format("f{}", file), 10);
      }
    }
    for (int file = 0; file < kBig; ++file) {
      test::shared::put(folder / "zz" / std::format("f{:05}", file), 10);
    }
    test::shared::Gate gate;
    test::shared::Rig rig(gate);
    const auto place = Location::fromPath(folder.native());
    const auto lease = rig.cache.lease(place);
    (void)rig.cache.measure(place, MeasurePriority::Current);
    std::vector<std::string> names;
    test::shared::pumpUntil([&] {
      const auto found = rig.cache.own(place);
      names = found.table ? finishedFolded(*found.table) : std::vector<std::string>{};
      return names.size() >= 4;
    });
    gate.armed = true; // the walk stops at its next partial table
    test::shared::pumpUntil([&] { return gate.heldNow() > 0; });
    TEST_CHECK(rig.cache.own(place).measuring);
    for (std::size_t i = 0; i < 4; ++i) {
      test::shared::Call call(test::shared::rowOf(folder / names[i]));
      const auto answer = call.wait();
      TEST_CHECK(answer && answer->phase == FolderTotalsPhase::Complete && answer->bytes == 30 && answer->files == 3);
      TEST_CHECK(rig.cache.own(place).measuring); // answered while the parent's walk was held
    }
    gate.release();
  }
} // namespace

int main() {
  finishedFoldedRowsAreAnsweredWhileTheParentWalks();
  return 0;
}
