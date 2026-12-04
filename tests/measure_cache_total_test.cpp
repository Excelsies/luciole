// The record count the cache keeps against its budget equals the records of the tables it holds, after a measure, an
// amendment, an eviction and a clear.
#include "browser/measure_cache.h"
#include "fs/measure_amend.h"
#include "measure_table_text.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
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

  struct Rig {
    explicit Rig(std::size_t budget, std::size_t childCap = 0)
        : service(options(childCap)),
          cache(service, {.recordBudget = budget, .checkAge = std::chrono::hours(1), .maxAge = std::chrono::hours(1)}) {
    }

    static luciole::MeasureServiceOptions options(std::size_t childCap) {
      luciole::MeasureServiceOptions result;
      result.publishInterval = std::chrono::milliseconds(1);
      result.walk.progressPace = 0;
      if (childCap > 0) {
        result.walk.childCap = childCap;
      }
      return result;
    }

    SubtreeMeasureService service;
    MeasureCache cache;
  };

  // A walk whose last lease goes before it ends leaves no entry and no count.
  void aReleasedWalkLeavesNothing(const fs::path& base) {
    const auto root = base / "released";
    tree(root, 2);
    Rig rig(1000);
    const auto folder = Location::fromPath(root.native());
    {
      const auto lease = rig.cache.lease(folder);
      TEST_CHECK(rig.cache.measure(folder, MeasurePriority::Current).measuring);
      TEST_CHECK(rig.cache.tables() == 1 && rig.cache.records() == 1); // an entry without a table costs one
    }
    TEST_CHECK(rig.cache.tables() == 0 && rig.cache.records() == 0);
    settle(rig.cache, folder);
    TEST_CHECK(rig.cache.records() == held(rig.cache, {folder}));
  }

  // A table forgotten because an older one than the reference's is dropped.
  void aDiscardedTableLeavesTheCount(const fs::path& base) {
    const auto root = base / "discarded";
    tree(root, 2);
    Rig rig(1000);
    const auto first = Location::fromPath(root.native()).child("d0");
    const auto second = Location::fromPath(root.native()).child("d1");
    settle(rig.cache, first);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    settle(rig.cache, second);
    rig.cache.discardBefore(first, second);
    TEST_CHECK(rig.cache.tables() == 1 && rig.cache.find(first).entry() == nullptr);
    TEST_CHECK(rig.cache.records() == held(rig.cache, {second}));
  }

  // A folder that cannot be measured has an error table without records: it costs one.
  void anErrorTableCostsOne(const fs::path& base) {
    const auto root = base / "errors";
    tree(root, 1);
    Rig rig(1000);
    const auto missing = Location::fromPath(root.native()).child("absent");
    pumpUntil([&] { return !rig.cache.measure(missing, MeasurePriority::Current).measuring; });
    TEST_CHECK(rig.cache.tables() == 1 && rig.cache.records() == 1);
    const auto good = Location::fromPath(root.native()).child("d0");
    settle(rig.cache, good);
    TEST_CHECK(rig.cache.records() == 1 + held(rig.cache, {good}));
    rig.cache.clear();
    TEST_CHECK(rig.cache.records() == 0);
  }

  // The lists of folded children count at their size in records, on top of the table's own records.
  void foldedChildrenCostMore(const fs::path& base) {
    const auto root = base / "folded";
    tree(root, 60);
    Rig rig(100000, 2);
    const auto folder = Location::fromPath(root.native());
    settle(rig.cache, folder);
    const auto table = rig.cache.find(folder).table;
    TEST_CHECK(table && table->records[0].folded != nullptr && table->records.size() == 3);
    TEST_CHECK(rig.cache.records() > table->records.size());
    rig.cache.clear();
    TEST_CHECK(rig.cache.records() == 0);
  }

  // The set of hard links a table keeps counts too.
  void hardLinksCostMore(const fs::path& base) {
    const auto root = base / "links";
    fs::create_directories(root / "a");
    fs::create_directories(root / "b");
    std::ofstream(root / "a" / "f") << "0123456789";
    fs::create_hard_link(root / "a" / "f", root / "b" / "g");
    Rig rig(100000);
    const auto folder = Location::fromPath(root.native());
    settle(rig.cache, folder);
    const auto table = rig.cache.find(folder).table;
    TEST_CHECK(table && table->hardLinks != nullptr);
    TEST_CHECK(rig.cache.records() > table->records.size());
    rig.cache.clear();
    TEST_CHECK(rig.cache.records() == 0);
  }

  // Tables dropped over the budget while others are still walking, the dropped one's walk included.
  void anEvictedWalkLeavesTheCount(const fs::path& base) {
    const auto root = base / "walking";
    tree(root, 4);
    Rig rig(3);
    const auto folder = Location::fromPath(root.native());
    std::vector<Location> all;
    for (int d = 0; d < 4; ++d) {
      all.push_back(folder.child(std::format("d{}", d)));
      static_cast<void>(rig.cache.measure(all.back(), MeasurePriority::Current)); // four walks, none ended yet
    }
    TEST_CHECK(rig.cache.tables() == 4 && rig.cache.records() == 4);
    pumpUntil([&] { return rig.service.status() == luciole::MeasureServiceStatus{}; });
    for (int i = 0; i < 20; ++i) { // the last publication
      g_main_context_iteration(nullptr, false);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    std::size_t counted = 0;
    for (const auto& place : all) {
      const auto found = rig.cache.find(place);
      counted += found.table ? std::max<std::size_t>(1, found.table->records.size()) : 0;
    }
    TEST_CHECK(rig.cache.tables() < 4 && rig.cache.records() == counted);
    rig.cache.clear();
    TEST_CHECK(rig.cache.tables() == 0 && rig.cache.records() == 0);
  }
} // namespace

int main() {
  const Scratch scratch;
  theCountFollowsTheTables(scratch.path());
  aReleasedWalkLeavesNothing(scratch.path());
  aDiscardedTableLeavesTheCount(scratch.path());
  anErrorTableCostsOne(scratch.path());
  foldedChildrenCostMore(scratch.path());
  hardLinksCostMore(scratch.path());
  anEvictedWalkLeavesTheCount(scratch.path());
  return 0;
}
