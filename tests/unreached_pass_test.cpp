#include "browser/measure_cache.h"
#include "browser/unreached_pass.h"
#include "fs/subtree_measure_walk.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <glib.h>
#include <ranges>
#include <string>
#include <thread>

namespace {
  namespace fs = std::filesystem;
  using luciole::Location;
  using luciole::MeasureCache;
  using luciole::MeasureTable;
  using luciole::SubtreeMeasureService;
  using luciole::UnreachedPass;

  struct Scratch : luciole::test::TempFolder {
    Scratch() : TempFolder("luciole-unreached") {}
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

  void writeFile(const fs::path& path, std::size_t bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << std::string(bytes, 'x');
    TEST_CHECK(out.good());
  }

  // `count` folders of `files + i` files of 100 bytes each, and a 7 byte file.
  Location tree(const fs::path& root, int count, int files) {
    writeFile(root / "top", 7);
    for (int i = 0; i < count; ++i) {
      for (int file = 0; file < files + i; ++file) {
        writeFile(root / std::format("s{:03}", i) / std::format("f{}", file), 100);
      }
    }
    return Location::fromPath(root.native());
  }

  // A service whose walk ends after `budget` entries below the root's own, which are all listed.
  struct Rig {
    Rig(std::uint64_t budget, std::size_t workers = 2,
        std::chrono::milliseconds interval = std::chrono::milliseconds(1))
        : service(options(budget, workers, interval)), cache(service) {}
    static luciole::MeasureServiceOptions
    options(std::uint64_t budget, std::size_t workers, std::chrono::milliseconds interval) {
      luciole::MeasureServiceOptions result;
      result.publishInterval = interval;
      result.walk.progressPace = 0;
      result.workers = workers;
      result.walk.entryBudget = budget;
      return result;
    }
    // The finished table of the root.
    std::shared_ptr<const MeasureTable> settle(const Location& folder) {
      luciole::MeasureFind found;
      pumpUntil([&] {
        found = cache.measure(folder, luciole::MeasurePriority::Current);
        return found.entry() != nullptr && !found.measuring;
      });
      return found.table;
    }
    // Runs the pass until it has nothing pending; the largest number of its walks at once is `peak`.
    void run(UnreachedPass& pass, const Location& folder, std::size_t slots) {
      pumpUntil([&] {
        const auto found = cache.find(folder);
        pass.update(folder, found.table, slots);
        peak = std::max(peak, pass.running());
        return !pass.pending();
      });
    }
    SubtreeMeasureService service;
    MeasureCache cache;
    std::size_t peak = 0;
  };

  std::uint64_t sizeOf(const MeasureTable& table, const std::string& name) {
    const auto& top = table.records[0];
    for (auto c = top.firstChild; c < top.firstChild + top.childCount; ++c) {
      if (table.records[c].name == name) {
        return table.records[c].totals.apparentBytes;
      }
    }
    return top.folded && top.folded->find(name) ? top.folded->find(name)->apparentBytes : UINT64_MAX;
  }

  int neverEntered(const MeasureTable& table) {
    int count = 0;
    const auto& top = table.records[0];
    for (auto c = top.firstChild; c < top.firstChild + top.childCount; ++c) {
      count += table.records[c].flags.notEntered ? 1 : 0;
    }
    if (top.folded) {
      for (const auto& entry : top.folded->entries) {
        count += (entry.flags & luciole::FoldedChildren::kNotEntered) != 0 ? 1 : 0;
      }
    }
    return count;
  }

  // A walk with every folder entered has nothing to do and starts nothing.
  void nothingNeverEntered(const fs::path& base) {
    Rig rig(2'000'000);
    const auto folder = tree(base / "whole", 4, 3);
    UnreachedPass pass(rig.cache);
    const auto table = rig.settle(folder);
    TEST_CHECK(neverEntered(*table) == 0);
    pass.update(folder, table, 2);
    TEST_CHECK(!pass.pending() && pass.running() == 0 && rig.cache.find(folder).table == table);
    pass.update(folder, nullptr, 2);
    TEST_CHECK(!pass.pending());
  }

  // The folder the budget cut is given back like the ones it never entered, so every folder, each under the walk's
  // limit alone, ends with its exact size and the root is the whole.
  void sizesOfNeverEnteredFolders(const fs::path& base) {
    for (const int count : {1, 2, 9}) {
      Rig rig(4); // four files of the entered folder, below the root's entries
      const auto folder = tree(base / std::format("many{}", count), count, 5);
      UnreachedPass pass(rig.cache, {.ahead = 0});
      const auto table = rig.settle(folder);
      TEST_CHECK(neverEntered(*table) == count);
      rig.run(pass, folder, 2);
      const auto after = rig.cache.find(folder).table;
      TEST_CHECK(neverEntered(*after) == 0);
      std::uint64_t sum = 7;
      for (int i = 0; i < count; ++i) {
        const auto whole = 100 * static_cast<std::uint64_t>(5 + i);
        TEST_CHECK(sizeOf(*after, std::format("s{:03}", i)) == whole);
        sum += whole;
      }
      TEST_CHECK(after->records[0].totals.apparentBytes == sum && !after->records[0].flags.truncated);
      TEST_CHECK(rig.peak <= 2);
    }
  }

  // The pass plans `children` folders a round and rounds follow until none is left never entered: every folder ends
  // exact and the root equals the sum of the files, with no other update than the pass's own.
  void roundsFinishEveryFolder(const fs::path& base) {
    Rig rig(1, 1); // one file of the entered folder, below the root's entries
    const auto folder = tree(base / "rounds", 12, 4);
    const auto table = rig.settle(folder);
    TEST_CHECK(neverEntered(*table) == 12);
    UnreachedPass pass(rig.cache, {.children = 3, .applyEvery = std::chrono::milliseconds(0)});
    rig.run(pass, folder, 1);
    const auto after = rig.cache.find(folder).table;
    TEST_CHECK(neverEntered(*after) == 0 && !after->records[0].flags.truncated);
    std::uint64_t sum = 0;
    for (const auto& entry : fs::recursive_directory_iterator(base / "rounds")) {
      sum += entry.is_regular_file() ? entry.file_size() : 0;
    }
    TEST_CHECK(after->records[0].totals.apparentBytes == sum);
    for (int i = 0; i < 12; ++i) {
      TEST_CHECK(sizeOf(*after, std::format("s{:03}", i)) == 100 * static_cast<std::uint64_t>(4 + i));
    }
    TEST_CHECK(!pass.pending());
  }

  // Each round ends the pass or measures a folder, and a folder is planned once because its record is no longer never
  // entered once it is amended, so the rounds are at most the folders: a folder its own walk cannot finish stays a
  // lower bound and the pass ends with the table unchanged by later updates.
  void cutFoldersAreNotPlannedAgain(const fs::path& base) {
    const auto root = base / "cut";
    for (int i = 0; i < 6; ++i) {
      for (int d = 0; d < 3; ++d) {
        for (int file = 0; file < 3; ++file) {
          writeFile(root / std::format("s{:03}", i) / std::format("d{}", d) / std::format("f{}", file), 100);
        }
      }
    }
    Rig rig(4, 1); // each folder holds 9 entries below its own
    const auto folder = Location::fromPath(root.native());
    const auto table = rig.settle(folder);
    TEST_CHECK(neverEntered(*table) == 6);
    UnreachedPass pass(rig.cache, {.children = 2, .applyEvery = std::chrono::milliseconds(0)});
    rig.run(pass, folder, 1);
    const auto after = rig.cache.find(folder).table;
    TEST_CHECK(neverEntered(*after) == 0 && after->records[0].flags.truncated);
    for (int i = 0; i < 6; ++i) {
      const auto size = sizeOf(*after, std::format("s{:03}", i));
      TEST_CHECK(size > 0 && size < 900);
    }
    for (int again = 0; again < 5; ++again) {
      pass.update(folder, rig.cache.find(folder).table, 2);
      TEST_CHECK(!pass.pending() && pass.running() == 0);
    }
    TEST_CHECK(rig.cache.find(folder).table == after);
  }

  // A round ends with its folders applied at once, the first three by name, and the next round takes the next three.
  void roundsTakeFoldersByName(const fs::path& base) {
    Rig rig(1, 1); // one file of the entered folder, below the root's entries
    const auto folder = tree(base / "byname", 12, 4);
    const auto table = rig.settle(folder);
    UnreachedPass pass(rig.cache, {.children = 3, .applyEvery = std::chrono::hours(1)});
    for (const int left : {9, 6, 3}) {
      pumpUntil([&] {
        pass.update(folder, rig.cache.find(folder).table, 1);
        return neverEntered(*rig.cache.find(folder).table) <= left;
      });
      const auto after = rig.cache.find(folder).table;
      TEST_CHECK(neverEntered(*after) == left);
      for (int i = 0; i < 12; ++i) {
        const auto exact = sizeOf(*after, std::format("s{:03}", i)) == 100 * static_cast<std::uint64_t>(4 + i);
        TEST_CHECK(exact == (i < 12 - left));
      }
    }
  }

  // Each folder is walked alone under the walk's own limit, however many entries the folders count together.
  void limits(const fs::path& base) {
    // Twelve folders of at least four files each count far more than the limit of one walk.
    Rig again(12 + 1 + 1, 1);
    const auto second = tree(base / "limits2", 12, 4);
    const auto start = again.settle(second);
    UnreachedPass budgeted(again.cache, {.children = 100, .applyEvery = std::chrono::milliseconds(0)});
    again.run(budgeted, second, 1);
    const auto after2 = again.cache.find(second).table;
    TEST_CHECK(neverEntered(*start) == 12 && neverEntered(*after2) == 0);
    for (const auto& record : after2->records | std::views::drop(1)) {
      TEST_CHECK(record.totals.apparentBytes != 0);
    }
    TEST_CHECK(!budgeted.pending());
  }

  // When the last walk ends, the sizes already taken are applied by that same update, with no later one.
  void lastUpdateAppliesAtOnce(const fs::path& base) {
    Rig rig(1, 1);
    const auto folder = tree(base / "last", 12, 4);
    const auto table = rig.settle(folder);
    UnreachedPass pass(rig.cache, {.children = 1, .applyEvery = std::chrono::hours(1)});
    pass.update(folder, table, 1);
    TEST_CHECK(pass.pending() && pass.running() == 1);
    pumpUntil([&] { return rig.service.status().running == 0 && rig.service.status().queued == 0; });
    const auto settled = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
    pumpUntil([&] { return std::chrono::steady_clock::now() > settled; }); // the cache takes the finished table
    pass.update(folder, rig.cache.find(folder).table, 1);
    TEST_CHECK(neverEntered(*rig.cache.find(folder).table) == neverEntered(*table) - 1);
    TEST_CHECK(pass.pending() && pass.running() == 1); // the next round is planned in the same update
  }

  // A file with a name in several folders counts once, though the folders come in different batches.
  void linksAcrossBatches(const fs::path& base) {
    const auto root = base / "links";
    writeFile(root / "s000" / "lnk", 300);
    for (int i = 0; i < 6; ++i) {
      writeFile(root / std::format("s{:03}", i) / "own", 100);
      if (i > 0) {
        fs::create_hard_link(root / "s000" / "lnk", root / std::format("s{:03}", i) / "lnk");
      }
    }
    Rig rig(1, 1); // one of the two files of the folder entered first, below the root's folders
    const auto folder = Location::fromPath(root.native());
    const auto table = rig.settle(folder);
    TEST_CHECK(neverEntered(*table) == 6);
    UnreachedPass pass(rig.cache, {.children = 100, .applyEvery = std::chrono::milliseconds(0)});
    rig.run(pass, folder, 1);
    const auto after = rig.cache.find(folder).table;
    TEST_CHECK(neverEntered(*after) == 0);
    TEST_CHECK(after->records[0].totals.apparentBytes == 6 * 100 + 300 && after->records[0].totals.files == 7);
    TEST_CHECK(after->hardLinks != nullptr); // kept after the last batch
  }

  // A second pass over a table a first one left folders in, as when the folder is entered again, counts a linked file
  // once: the first keeps what it counted while folders are left.
  void linksAcrossTwoPasses(const fs::path& base) {
    const auto root = base / "twopasses";
    writeFile(root / "s000" / "lnk", 300);
    for (int i = 0; i < 6; ++i) {
      writeFile(root / std::format("s{:03}", i) / "own", 100);
      if (i > 0) {
        fs::create_hard_link(root / "s000" / "lnk", root / std::format("s{:03}", i) / "lnk");
      }
    }
    Rig rig(1, 1);
    const auto folder = Location::fromPath(root.native());
    rig.settle(folder);
    UnreachedPass first(rig.cache, {.children = 3, .applyEvery = std::chrono::hours(1)});
    pumpUntil([&] {
      first.update(folder, rig.cache.find(folder).table, 1);
      return neverEntered(*rig.cache.find(folder).table) <= 3;
    });
    first.reset(); // the folder is left with the second round not applied
    const auto left = rig.cache.find(folder).table;
    TEST_CHECK(neverEntered(*left) == 3 && left->hardLinks != nullptr);
    UnreachedPass second(rig.cache, {.children = 100, .applyEvery = std::chrono::milliseconds(0)});
    rig.run(second, folder, 1);
    const auto after = rig.cache.find(folder).table;
    TEST_CHECK(neverEntered(*after) == 0);
    TEST_CHECK(after->records[0].totals.apparentBytes == 6 * 100 + 300 && after->hardLinks != nullptr);
  }

  // A folder measured again walks its never-entered folders again: the tables cached for them by the earlier pass
  // are not served.
  void sizesAfterAChange(const fs::path& base) {
    Rig rig(1, 1);
    const auto folder = tree(base / "changed", 12, 4);
    const auto table = rig.settle(folder);
    UnreachedPass pass(rig.cache);
    rig.run(pass, folder, 1);
    std::string name; // a folder the walk never entered
    for (const auto& record : table->records) {
      name = name.empty() && record.flags.notEntered ? record.name : name;
    }
    const auto before = sizeOf(*rig.cache.find(folder).table, name);
    writeFile(base / "changed" / name / "f0", 100 + 5000); // one file grows: no entry is added
    rig.cache.invalidate(folder);
    const auto fresh = rig.settle(folder);
    TEST_CHECK(fresh != table && neverEntered(*fresh) > 0);
    pass.update(folder, fresh, 1);
    rig.run(pass, folder, 1);
    TEST_CHECK(sizeOf(*rig.cache.find(folder).table, name) == before + 5000);
  }

  // Leaving the folder, or a table that is not the planned one, drops the pass: nothing runs or is applied after.
  void reset(const fs::path& base) {
    Rig rig(1, 1); // one file of the entered folder, below the root's entries
    const auto folder = tree(base / "reset", 12, 4);
    const auto table = rig.settle(folder);
    UnreachedPass pass(rig.cache, {.ahead = 0});
    pass.update(folder, table, 1);
    TEST_CHECK(pass.pending() && pass.running() == 1);
    pass.reset();
    TEST_CHECK(!pass.pending() && pass.running() == 0);
    pumpUntil([&] { return rig.service.status().running == 0 && rig.service.status().queued == 0; });
    TEST_CHECK(rig.cache.find(folder).table == table && neverEntered(*table) == 12);
    // A table made by a later walk is a new plan: the folders of the old one are not applied to it.
    pass.update(folder, table, 1);
    rig.cache.invalidate(folder);
    luciole::MeasureFind found;
    pumpUntil([&] {
      found = rig.cache.measure(folder, luciole::MeasurePriority::Current);
      return !found.measuring && !found.stale;
    });
    TEST_CHECK(found.table != table);
    pass.update(folder, found.table, 1);
    TEST_CHECK(pass.pending() && pass.running() == 1);
    rig.run(pass, folder, 1);
    TEST_CHECK(neverEntered(*rig.cache.find(folder).table) == 0);
  }

  // A table the cache no longer serves takes no amendment: the pass gives up on it and stays idle, however often the
  // caller hands it the same table, instead of planning and walking its folders again.
  void anOldTableIsGivenUpOn(const fs::path& base) {
    Rig rig(1, 1);
    const auto folder = tree(base / "old", 6, 4);
    const auto old = rig.settle(folder);
    UnreachedPass pass(rig.cache, {.applyEvery = std::chrono::milliseconds(0)});
    pass.update(folder, old, 1);
    TEST_CHECK(pass.pending());
    rig.cache.invalidate(folder);
    luciole::MeasureFind found;
    pumpUntil([&] {
      found = rig.cache.measure(folder, luciole::MeasurePriority::Current);
      return !found.measuring && !found.stale;
    });
    TEST_CHECK(found.table != old);
    // The old table's walks end and their amendments find another table in the cache.
    pumpUntil([&] {
      pass.update(folder, old, 1);
      return !pass.pending();
    });
    for (int again = 0; again < 20; ++again) {
      pass.update(folder, old, 1);
      TEST_CHECK(!pass.pending() && pass.running() == 0);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    TEST_CHECK(rig.service.status().running == 0 && rig.service.status().queued == 0);
    // The table the cache serves is planned as usual.
    rig.run(pass, folder, 1);
    TEST_CHECK(neverEntered(*rig.cache.find(folder).table) == 0);
  }

  // The pass takes walks as they end, however long the service waits between partial tables: `count` small folders,
  // each walked in well under a millisecond, are done in a tenth of the time two walks per interval would take.
  void finishedWalksNeedNoTick(const fs::path& base) {
    constexpr int kCount = 300;
    constexpr auto kInterval = std::chrono::milliseconds(200);
    Rig rig(1, 2, kInterval);
    for (int i = 0; i < kCount; ++i) {
      for (int file = 0; file < 2; ++file) {
        writeFile(base / "slow" / std::format("s{:03}", i) / std::format("f{}", file), 100);
      }
    }
    const auto folder = Location::fromPath((base / "slow").native());
    const auto table = rig.settle(folder);
    TEST_CHECK(neverEntered(*table) == kCount);
    UnreachedPass pass(rig.cache);
    const auto started = std::chrono::steady_clock::now();
    rig.run(pass, folder, 2);
    TEST_CHECK(std::chrono::steady_clock::now() - started < kInterval * (kCount / 2) / 10);
    const auto after = rig.cache.find(folder).table;
    TEST_CHECK(neverEntered(*after) == 0 && after->records[0].totals.apparentBytes == 200 * kCount);
  }

  // Walks wait behind the free slots, up to the limit, and none start without a slot.
  void walksQueuedAhead(const fs::path& base) {
    Rig rig(1, 1);
    const auto folder = tree(base / "ahead", 40, 2);
    const auto table = rig.settle(folder);
    UnreachedPass pass(rig.cache, {.ahead = 5});
    pass.update(folder, table, 0);
    TEST_CHECK(pass.pending() && pass.running() == 0);
    pass.update(folder, table, 2);
    TEST_CHECK(pass.running() == 7);
    rig.run(pass, folder, 2);
    TEST_CHECK(neverEntered(*rig.cache.find(folder).table) == 0 && rig.peak <= 7);
  }
} // namespace

int main() {
  const Scratch scratch;
  nothingNeverEntered(scratch.path());
  sizesOfNeverEnteredFolders(scratch.path());
  roundsFinishEveryFolder(scratch.path());
  cutFoldersAreNotPlannedAgain(scratch.path());
  roundsTakeFoldersByName(scratch.path());
  limits(scratch.path());
  linksAcrossBatches(scratch.path());
  sizesAfterAChange(scratch.path());
  linksAcrossTwoPasses(scratch.path());
  lastUpdateAppliesAtOnce(scratch.path());
  reset(scratch.path());
  finishedWalksNeedNoTick(scratch.path());
  walksQueuedAhead(scratch.path());
  anOldTableIsGivenUpOn(scratch.path());
  return 0;
}
