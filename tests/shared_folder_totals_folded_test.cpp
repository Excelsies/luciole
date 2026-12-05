// A folder with more than 512 subfolders folds the smallest into a list inside its record. While the folder's walk
// still runs, the entries of that list that the walk finished are answered at once, and the ones it has not finished
// wait for the walk. Real trees, the real measure service and source.
#include "fs/folded_children.h"
#include "shared_totals_rig.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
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
  constexpr int kFolders = 600;     // over the 512 records a folder keeps
  constexpr int kBig = 30'000;      // files of the folder that keeps the walk running; first by name, so walked first
  constexpr int kAttempts = 8;      // runs on the tree before the case gives up
  constexpr int kClosedFirst = 500; // records the walk has closed when it begins on the folded entries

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

  // The name of an entry in the folded list that the walk has not finished.
  std::string unfinishedFolded(const MeasureTable& table) {
    if (table.records.empty() || table.records[0].folded == nullptr) {
      return {};
    }
    const auto& list = *table.records[0].folded;
    for (std::size_t i = 0; i < list.entries.size(); ++i) {
      if ((list.entries[i].flags & FoldedChildren::kPartial) != 0) {
        return std::string(list.nameOf(i));
      }
    }
    return {};
  }

  // One run on the tree: false only when the stepping could not reach the state, because the walk's other threads
  // finished the folded entries and the walk before it could hold it at a table that shows them; the load of the
  // machine decides that. The assertions after the hold run once and fail at once. A repeat can hide an intermittent
  // defect in what finishedFolded and kClosedFirst observe, since such a run also ends without reaching the state.
  bool heldWithFinishedFoldedEntries(const fs::path& folder) {
    test::shared::Gate gate;
    gate.armed = true; // the walk is held at each partial table, so it cannot end before the rows are asked
    test::shared::Rig rig(gate);
    const auto place = Location::fromPath(folder.native());
    const auto lease = rig.cache.lease(place);
    (void)rig.cache.measure(place, MeasurePriority::Current);
    std::vector<std::string> names;
    // The folders the table keeps as records close first and the folded ones last: the tables up to there are skipped
    // in strides, then the walk is looked at after each table until the first folded entries are finished.
    const bool held = test::shared::stepUntil(
                          gate, rig.cache, place, 32,
                          [&] {
                            const auto found = rig.cache.own(place);
                            const std::ptrdiff_t closed = found.table
                                ? std::ranges::count_if(
                                      found.table->records, [](const auto& record) { return !record.flags.partial; }
                                  )
                                : 0;
                            return closed >= kClosedFirst;
                          }
                      )
        && test::shared::stepUntil(gate, rig.cache, place, 1, [&] {
                        const auto found = rig.cache.own(place);
                        names = found.table ? finishedFolded(*found.table) : std::vector<std::string>{};
                        return names.size() >= 4;
                      });
    if (!held) {
      gate.release();
      return false;
    }
    TEST_CHECK(rig.cache.own(place).measuring);
    for (std::size_t i = 0; i < 4; ++i) {
      test::shared::Call call(test::shared::rowOf(folder / names[i]));
      const auto answer = call.wait();
      TEST_CHECK(answer && answer->phase == FolderTotalsPhase::Complete && answer->bytes == 30 && answer->files == 3);
      TEST_CHECK(rig.cache.own(place).measuring); // answered while the parent's walk was held
    }
    // An entry the walk has not finished waits for the walk, and is answered when it ends.
    const auto waiting = unfinishedFolded(*rig.cache.own(place).table);
    TEST_CHECK(!waiting.empty());
    test::shared::Call late(test::shared::rowOf(folder / waiting));
    test::shared::pumpUntil([&] { return rig.source->waiting() == 1; });
    TEST_CHECK(!late.done() && rig.cache.own(place).measuring);
    gate.release();
    const auto answer = late.wait();
    TEST_CHECK(answer && answer->phase == FolderTotalsPhase::Complete && answer->bytes == 30 && answer->files == 3);
    return true;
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
      test::shared::put(folder / "0big" / std::format("f{:05}", file), 10);
    }
    for (int attempt = 0; attempt < kAttempts; ++attempt) {
      if (heldWithFinishedFoldedEntries(folder)) {
        return;
      }
    }
    TEST_CHECK(false); // no run held the walk where the entries were finished
  }
} // namespace

int main() {
  finishedFoldedRowsAreAnsweredWhileTheParentWalks();
  return 0;
}
