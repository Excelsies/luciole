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

  // The folder's table holds 5 records, and 13 once its four folders give their own; the entry of one folder of its own
  // holds 3. With a budget of 10 the amendment takes the cache over it, and the entry that is not the newest goes.
  void anAmendedTableStays(const fs::path& base) {
    const auto root = base / "amended";
    tree(root);
    luciole::MeasureServiceOptions options;
    options.publishInterval = std::chrono::milliseconds(1);
    options.walk.progressPace = 0;
    options.walk.entryBudget = 4 + 1; // the root's four folders, none entered
    SubtreeMeasureService service(options);
    MeasureCache cache(
        service, {.recordBudget = 10, .checkAge = std::chrono::hours(1), .maxAge = std::chrono::hours(1)}
    );
    const auto folder = Location::fromPath(root.native());
    settle(cache, folder);
    const auto table = cache.find(folder).table;
    TEST_CHECK(table && table->records.size() == 5);
    settle(cache, folder.child("d0")); // the pass measures a folder alone, which makes its entry the newest
    TEST_CHECK(cache.find(folder).table == table && cache.find(folder.child("d0")).record == 0);
    std::vector<luciole::MeasureAmendment> amendments;
    for (int d = 0; d < 4; ++d) {
      const auto name = std::format("d{}", d);
      amendments.push_back(luciole::test::amendment(name, luciole::measureSubtree(folder.child(name), {})));
    }
    cache.find(folder.child("d0")); // as the pass does before it applies a batch
    const auto amended = cache.amend(folder, table, amendments);
    TEST_CHECK(amended != nullptr && amended->records.size() == 13);
    TEST_CHECK(cache.find(folder).table == amended);
  }
} // namespace

int main() {
  const Scratch scratch;
  anAmendedTableStays(scratch.path());
  return 0;
}
