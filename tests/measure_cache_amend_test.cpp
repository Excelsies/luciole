// The table an amendment makes is the cache's newest use of the folder: the record budget never takes it out at once,
// however large the amendment made it.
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

namespace {
  namespace fs = std::filesystem;
  using luciole::Location;
  using luciole::MeasureCache;
  using luciole::MeasurePriority;
  using luciole::SubtreeMeasureService;

  struct Scratch : luciole::test::TempFolder {
    Scratch() : TempFolder("luciole-cache-amend") {}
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

  // Four folders, each with two folders of one file.
  void tree(const fs::path& root) {
    for (int d = 0; d < 4; ++d) {
      for (int s = 0; s < 2; ++s) {
        const auto folder = root / std::format("d{}", d) / std::format("s{}", s);
        fs::create_directories(folder);
        std::ofstream(folder / "f") << "0123456789";
      }
    }
  }

  // The folder's table holds 5 records. With a budget of 20 the cache lets an amendment take it to 10: two of the four
  // folders give their records, 9 in all. The entries of the four folders measured alone hold 3 records each, so the
  // amendment takes the cache over its budget, and the entry used longest ago goes: not the folder's.
  void anAmendedTableStays(const fs::path& base) {
    const auto root = base / "amended";
    tree(root);
    luciole::MeasureServiceOptions options;
    options.publishInterval = std::chrono::milliseconds(1);
    options.walk.progressPace = 0;
    options.walk.entryBudget = 1; // one file of the folder entered first, below the root's four folders
    SubtreeMeasureService service(options);
    MeasureCache cache(
        service, {.recordBudget = 20, .checkAge = std::chrono::hours(1), .maxAge = std::chrono::hours(1)}
    );
    const auto folder = Location::fromPath(root.native());
    settle(cache, folder);
    const auto table = cache.find(folder).table;
    TEST_CHECK(table && table->records.size() == 5);
    std::vector<luciole::MeasureAmendment> amendments;
    for (int d = 0; d < 4; ++d) {
      const auto name = std::format("d{}", d);
      settle(cache, folder.child(name)); // the pass measures each folder alone
      amendments.push_back(luciole::test::amendment(name, cache.find(folder.child(name)).table));
    }
    TEST_CHECK(cache.records() == 5 + (4 * 3));
    cache.find(folder.child("d3")); // as the pass does before it applies a batch
    const auto amended = cache.amend(folder, table, amendments);
    TEST_CHECK(amended != nullptr && amended->records.size() == 9);
    TEST_CHECK(cache.find(folder).table == amended);
  }
} // namespace

int main() {
  const Scratch scratch;
  anAmendedTableStays(scratch.path());
  return 0;
}
