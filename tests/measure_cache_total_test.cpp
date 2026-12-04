// The record count the cache keeps against its budget equals the records of the tables it holds, after a measure, an
// amendment, an eviction and a clear.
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
  using luciole::MeasurePriority;
  using luciole::SubtreeMeasureService;

  struct Scratch : luciole::test::TempFolder {
    Scratch() : TempFolder("luciole-cache-total") {}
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

  // `folders` folders of two files each.
  void tree(const fs::path& root, int folders) {
    for (int d = 0; d < folders; ++d) {
      const auto folder = root / std::format("d{}", d);
      fs::create_directories(folder);
      std::ofstream(folder / "a") << "0123456789";
      std::ofstream(folder / "b") << "0123456789";
    }
  }

  // The records of the tables served for `folders`, counted from the tables themselves; a folder without a table
  // counts nothing.
  std::size_t held(const MeasureCache& cache, const std::vector<Location>& folders) {
    std::size_t total = 0;
    for (const auto& folder : folders) {
      const auto found = cache.find(folder);
      total += found.table && found.record == 0 ? found.table->records.size() : 0;
    }
    return total;
  }

  void theCountFollowsTheTables(const fs::path& base) {
    const auto root = base / "total";
    tree(root, 6);
    luciole::MeasureServiceOptions options;
    options.publishInterval = std::chrono::milliseconds(1);
    options.walk.progressPace = 0;
    options.walk.entryBudget = 1;
    SubtreeMeasureService service(options);
    MeasureCache cache(
        service, {.recordBudget = 40, .checkAge = std::chrono::hours(1), .maxAge = std::chrono::hours(1)}
    );
    const auto folder = Location::fromPath(root.native());
    std::vector<Location> all{folder};
    TEST_CHECK(cache.records() == 0);
    settle(cache, folder);
    TEST_CHECK(cache.records() == held(cache, all) && cache.records() > 0);

    std::vector<luciole::MeasureAmendment> amendments;
    for (int d = 0; d < 6; ++d) {
      const auto name = std::format("d{}", d);
      all.push_back(folder.child(name));
      settle(cache, folder.child(name));
      amendments.push_back(luciole::test::amendment(name, cache.find(folder.child(name)).table));
    }
    TEST_CHECK(cache.records() == held(cache, all));
    const auto before = cache.tables();
    const auto table = cache.find(folder).table;
    const auto amended = cache.amend(folder, table, amendments);
    TEST_CHECK(amended != nullptr);
    TEST_CHECK(cache.tables() <= before && cache.records() <= 40);
    TEST_CHECK(cache.records() == held(cache, all)); // what the budget evicted is out of both counts
    TEST_CHECK(cache.find(folder).table == amended);

    cache.clear();
    TEST_CHECK(cache.tables() == 0 && cache.records() == 0);
    settle(cache, folder);
    TEST_CHECK(cache.records() == held(cache, {folder}));
  }
} // namespace

int main() {
  const Scratch scratch;
  theCountFollowsTheTables(scratch.path());
  return 0;
}
