// The measure walk of a folder with thousands of subfolders while a progress callback exists. A table costs time
// proportional to the records, so tables must be spaced by what they cost: the walk ends, its final table equals the
// one a walk without progress gives, partial tables arrive, none of them says exact what the final table contradicts,
// and each table starts no sooner after the previous one ended than four times what the previous one took.
#include "fs/subtree_measure_walk.h"
#include "measure_table_text.h"
#include "temp_folder.h"
#include "test_check.h"

#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <print>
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
  // The next table starts at least this many costs after the previous one ended; a literal, not the option's value.
  constexpr int kPace = 4;

  constexpr int kFlatFolders = 20000;
  constexpr std::chrono::milliseconds kFlatCallbackCost{2};
  constexpr int kSkipExitCode = 77;

  struct Call {
    Clock::time_point start;
    Clock::time_point end;
  };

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
    std::vector<Call> calls;
    const auto final = luciole::measureSubtree(location, optionsWithEveryChild(), [&](MeasureTable table) {
      Call call{.start = Clock::now(), .end = {}};
      partials.push_back(std::move(table));
      std::this_thread::sleep_for(kCallbackCost);
      call.end = Clock::now();
      calls.push_back(call);
    });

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
    // A table costs at least its callback, which the test sees; the walk's cost also holds building the table.
    TEST_CHECK(calls.size() == partials.size());
    for (std::size_t i = 1; i < calls.size(); ++i) {
      const auto cost = calls[i - 1].end - calls[i - 1].start;
      TEST_CHECK(calls[i].start - calls[i - 1].end >= cost * kPace);
    }
  }

  // With one record a table costs next to nothing, so the callback is almost all of a table's cost and a walker that
  // waits only twice as long as a table took gives a gap well short of four callbacks.
  // False, a skip, when the walk ended before a second table was due: a machine that walks 20,000 empty folders in
  // less than the pace of one callback has nothing to space. Every table that did arrive is checked.
  bool paceOfCheapTables(const fs::path& base) {
    const auto root = base / "flat";
    for (int d = 0; d < kFlatFolders; ++d) {
      fs::create_directories(root / std::format("d{:05}", d));
    }
    luciole::MeasureOptions options;
    options.detailDepth = 0;
    options.progressInterval = std::chrono::milliseconds(0);
    std::vector<Call> calls;
    const auto final =
        luciole::measureSubtree(luciole::Location::fromPath(root.native()), options, [&](const MeasureTable&) {
          Call call{.start = Clock::now(), .end = {}};
          std::this_thread::sleep_for(kFlatCallbackCost);
          call.end = Clock::now();
          calls.push_back(call);
        });
    TEST_CHECK(!final.error && !final.truncated && final.records.size() == 1);
    for (std::size_t i = 1; i < calls.size(); ++i) {
      TEST_CHECK(calls[i].start - calls[i - 1].end >= (calls[i - 1].end - calls[i - 1].start) * kPace);
    }
    if (calls.size() < 2) {
      std::println(
          "skipped: pace of cheap tables (the walk ended after {} table before a second was due)", calls.size()
      );
      return false;
    }
    return true;
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("measure-walk-progress");
  wideFolderWithProgress(folder.path());
  return paceOfCheapTables(folder.path()) ? 0 : kSkipExitCode;
}
