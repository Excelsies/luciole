// The root's own entries are not counted against the walk's entry budget: the budget bounds what lies below them. A
// root with more entries than the budget lists all of them and gives every folder in it a record; a deadline already
// past still cuts the root's listing. Trees are generated in a private folder.
#include "fs/subtree_measure_walk.h"
#include "temp_folder.h"
#include "test_check.h"

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>

namespace {
  namespace fs = std::filesystem;
  using luciole::Location;
  using luciole::MeasureOptions;

  void put(const fs::path& path, std::size_t bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << std::string(bytes, 'x');
  }

  // Seven files and three folders of two files each: ten direct entries.
  fs::path tenEntries(const fs::path& base) {
    const auto root = base / "ten";
    for (int file = 0; file < 7; ++file) {
      put(root / std::format("r{}", file), 10);
    }
    for (int folder = 0; folder < 3; ++folder) {
      for (int file = 0; file < 2; ++file) {
        put(root / std::format("d{}", folder) / std::format("f{}", file), 10);
      }
    }
    return root;
  }

  void aBudgetBelowTheRootsEntriesListsAllOfThem(const fs::path& base) {
    const auto root = tenEntries(base);
    MeasureOptions options;
    options.entryBudget = 3;
    const auto table = luciole::measureSubtree(Location::fromPath(root.native()), options);
    const auto& top = table.records[0];
    TEST_CHECK(top.totals.items == 10);
    TEST_CHECK(top.childCount == 3);
    TEST_CHECK(!top.flags.entriesCut);
    TEST_CHECK(top.flags.truncated); // the three entries below did not cover the folders
    TEST_CHECK(top.totals.files >= 7);
    TEST_CHECK(table.entries == 13); // the root's ten and the budget's three
    TEST_CHECK(table.truncated);
  }

  void aBudgetOfNothingStillListsTheRoot(const fs::path& base) {
    MeasureOptions options;
    options.entryBudget = 0;
    const auto table = luciole::measureSubtree(Location::fromPath((base / "ten").native()), options);
    const auto& top = table.records[0];
    TEST_CHECK(top.totals.items == 10 && top.childCount == 3 && !top.flags.entriesCut);
    TEST_CHECK(table.entries == 10 && table.truncated);
    for (std::uint32_t i = 0; i < top.childCount; ++i) {
      const auto& folder = table.records[top.firstChild + i];
      TEST_CHECK(folder.flags.notEntered && folder.totals.files == 0);
    }
    TEST_CHECK(top.totals.files == 7); // the root's own files
  }

  void aBudgetOfTheFoldersEntriesFinishesTheWalk(const fs::path& base) {
    MeasureOptions options;
    options.entryBudget = 6;
    const auto table = luciole::measureSubtree(Location::fromPath((base / "ten").native()), options);
    const auto& top = table.records[0];
    TEST_CHECK(!top.flags.entriesCut && !top.flags.truncated && !table.truncated);
    TEST_CHECK(top.totals.files == 13 && top.totals.apparentBytes == 130);
    TEST_CHECK(table.entries == 16);
  }

  void aDeadlineAlreadyPastCutsTheRoot(const fs::path& base) {
    MeasureOptions options;
    options.entryBudget = 3;
    options.deadline = std::chrono::steady_clock::now() - std::chrono::seconds(1);
    const auto table = luciole::measureSubtree(Location::fromPath((base / "ten").native()), options);
    TEST_CHECK(table.records[0].flags.entriesCut);
    TEST_CHECK(table.truncated);
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("measure-walk-root-entries");
  tenEntries(folder.path());
  aBudgetBelowTheRootsEntriesListsAllOfThem(folder.path());
  aBudgetOfNothingStillListsTheRoot(folder.path());
  aBudgetOfTheFoldersEntriesFinishesTheWalk(folder.path());
  aDeadlineAlreadyPastCutsTheRoot(folder.path());
  return 0;
}
