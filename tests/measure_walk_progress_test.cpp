// The measure walk of a folder with thousands of subfolders while a progress callback exists. A table costs time
// proportional to the records, so tables must be spaced by what they cost: the walk ends, its final table equals the
// one a walk without progress gives, partial tables arrive, none of them says exact what the final table contradicts,
// and the tables are spaced at least as far apart as a multiple of what each took.
#include "fs/subtree_measure_walk.h"
#include "measure_table_text.h"
#include "temp_folder.h"
#include "test_check.h"

#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <string>
#include <thread>
#include <vector>

namespace {
  namespace fs = std::filesystem;
  using Clock = std::chrono::steady_clock;
  using luciole::MeasureTable;
  // Past the 4,096 items after which helper threads share folders.
  constexpr int kFolders = 5000;
  constexpr std::chrono::milliseconds kCallbackCost{20};
  // A table costs at least its callback, and the next one starts at least this many costs after it ends.
  constexpr int kLeastGapInCosts = 2;

  fs::path makeWideTree(const fs::path& base) {
    const auto root = base / "wide";
    for (int d = 0; d < kFolders; ++d) {
      const auto folder = root / std::format("d{:05}", d);
      fs::create_directories(folder);
      if (d % 10 == 0) {
        std::ofstream out(folder / "f", std::ios::binary);
        out << std::string(static_cast<std::size_t>(1 + d % 7), 'x');
        TEST_CHECK(out.good());
        fs::create_directories(folder / "inner");
      }
    }
    return root;
  }

  luciole::MeasureOptions optionsWithEveryChild() {
    luciole::MeasureOptions options;
    options.childCap = kFolders + 10;
    options.entryBudget = 1'000'000;
    options.progressInterval = std::chrono::milliseconds(0);
    return options;
  }

  // An exact record of a partial table is what the final table says of the same folder.
  void checkNoContradiction(
      const MeasureTable& partial, const std::map<std::string, const luciole::MeasureRecord*>& finalRecords
  ) {
    TEST_CHECK(partial.partial && !partial.records.empty() && partial.records[0].flags.partial);
    for (std::uint32_t i = 0; i < partial.records.size(); ++i) {
      const auto& record = partial.records[i];
      if (record.flags.partial || record.flags.truncated) {
        continue;
      }
      const auto path = luciole::test::measurePathOf(partial, i);
      const auto found = finalRecords.find(path);
      TEST_CHECK(found != finalRecords.end());
      TEST_CHECK(record.totals == found->second->totals);
      TEST_CHECK(record.stamp == found->second->stamp);
    }
  }

  void wideFolderWithProgress(const fs::path& base) {
    const auto location = luciole::Location::fromPath(makeWideTree(base).native());
    const auto plain = luciole::measureSubtree(location, optionsWithEveryChild());
    TEST_CHECK(
        !plain.error && !plain.partial && !plain.truncated && plain.records.size() == 1 + kFolders + kFolders / 10
    );

    std::vector<MeasureTable> partials;
    const auto start = Clock::now();
    const auto final = luciole::measureSubtree(location, optionsWithEveryChild(), [&](MeasureTable table) {
      partials.push_back(std::move(table));
      std::this_thread::sleep_for(kCallbackCost);
    });
    const auto elapsed = Clock::now() - start;

    TEST_CHECK(!final.error && !final.partial && !final.truncated && !final.cancelled);
    TEST_CHECK(luciole::test::measureTableText(final) == luciole::test::measureTableText(plain));
    TEST_CHECK(luciole::test::measureRecordsByPath(final) == luciole::test::measureRecordsByPath(plain));
    TEST_CHECK(!partials.empty());
    std::map<std::string, const luciole::MeasureRecord*> finalRecords;
    for (std::uint32_t i = 0; i < final.records.size(); ++i) {
      finalRecords.emplace(luciole::test::measurePathOf(final, i), &final.records[i]);
    }
    for (const auto& partial : partials) {
      checkNoContradiction(partial, finalRecords);
    }
    // Each table took at least the callback's sleep and was followed by a gap of at least twice that, so n tables
    // need n - 1 periods of three costs each.
    const auto leastPeriod = kCallbackCost * (1 + kLeastGapInCosts);
    TEST_CHECK(static_cast<long long>(partials.size()) - 1 <= elapsed / leastPeriod);
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("measure-walk-progress");
  wideFolderWithProgress(folder.path());
  return 0;
}
