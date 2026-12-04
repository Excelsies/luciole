// The Folder Size Limit applies to each top folder alone. When the walk of a folder ends on the limit, a top folder
// that did not finish is walked alone by the second pass, so every top folder under the limit ends exact whichever
// folders the parallel walk reached, and the root is the whole.
#include "browser/workbench_model.h"
#include "browser/workbench_services.h"
#include "temp_folder.h"
#include "test_check.h"
#include "workbench_walks_rig.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <print>
#include <set>
#include <string>
#include <sys/stat.h>
#include <utility>

namespace {
  namespace fs = std::filesystem;
  using luciole::Location;
  using luciole::WorkbenchModel;
  using luciole::WorkbenchServices;
  using luciole::test::walks::Pump;

  struct Count {
    std::uint64_t bytes = 0;
    std::uint64_t files = 0;
  };

  // `du`-style count of the files below `folder`, by lstat: a file with several names counts once.
  Count countBelow(const fs::path& folder) {
    Count count;
    std::set<std::pair<dev_t, ino_t>> seen;
    for (const auto& entry : fs::recursive_directory_iterator(folder)) {
      struct stat info{};
      TEST_CHECK(::lstat(entry.path().c_str(), &info) == 0);
      if (S_ISDIR(info.st_mode) || !seen.emplace(info.st_dev, info.st_ino).second) {
        continue;
      }
      count.bytes += static_cast<std::uint64_t>(info.st_size);
      ++count.files;
    }
    return count;
  }

  void put(const fs::path& path, std::size_t bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << std::string(bytes, 'x');
  }

  // `count` top folders, each with three folders of `files` files of varying sizes.
  fs::path wide(const fs::path& root, int count, int files) {
    for (int top = 0; top < count; ++top) {
      for (const auto* below : {"a", "b", "c"}) {
        for (int file = 0; file < files; ++file) {
          put(root / std::format("s{:04}", top) / below / std::format("f{}", file),
              10 + static_cast<std::size_t>(file % 7));
        }
      }
    }
    return root;
  }

  luciole::MeasureFind measure(WorkbenchServices& services, const fs::path& folder) {
    WorkbenchModel model(services.measureCache(), {.ancestorLevels = 0});
    Pump pump;
    const auto place = Location::fromPath(folder.native());
    model.setLocation(place);
    pump.until([&] { return model.snapshot() && !model.measuring(); });
    auto found = services.measureCache().find(place);
    TEST_CHECK(found.entry() != nullptr && found.record == 0);
    return found;
  }

  const luciole::MeasureRecord* child(const luciole::MeasureFind& found, const std::string& name) {
    const auto& root = *found.entry();
    for (auto c = root.firstChild; c < root.firstChild + root.childCount; ++c) {
      if (found.table->records[c].name == name) {
        return &found.table->records[c];
      }
    }
    return nullptr;
  }

  // Each top folder is under the limit and together they are over it.
  void everyTopFolderEndsExact(const fs::path& base) {
    constexpr int kCount = 8;
    const auto folder = wide(base / "wide", kCount, 1670); // 5,013 entries each, 40,104 together
    WorkbenchServices services(10000);
    const auto found = measure(services, folder);
    const auto whole = countBelow(folder);
    int exact = 0;
    for (int top = 0; top < kCount; ++top) {
      const auto name = std::format("s{:04}", top);
      const auto* record = child(found, name);
      TEST_CHECK(record != nullptr);
      const auto alone = countBelow(folder / name);
      const bool same = !record->flags.truncated
          && !record->flags.notEntered
          && !record->flags.partial
          && record->totals.apparentBytes == alone.bytes
          && record->totals.files == alone.files;
      exact += same ? 1 : 0;
    }
    std::println("top folders exact: {} of {}", exact, kCount);
    TEST_CHECK(exact == kCount);
    const auto& root = *found.entry();
    TEST_CHECK(!root.flags.truncated);
    TEST_CHECK(root.totals.apparentBytes == whole.bytes && root.totals.files == whole.files);
    TEST_CHECK(root.owned.apparentBytes == whole.bytes && root.owned.files == whole.files);
  }

  // A file with names in several top folders, whichever of them the first walk finished, counts once at the root and
  // once in each folder, and the owned sums add up.
  void linksAcrossTopFolders(const fs::path& base) {
    constexpr int kCount = 6;
    const auto folder = wide(base / "links", kCount, 150);
    constexpr int kShared = 20;
    for (int file = 0; file < kShared; ++file) {
      put(folder / "s0000" / "shared" / std::format("h{}", file), 1000 + static_cast<std::size_t>(file));
      for (int top = 1; top < kCount; ++top) {
        fs::create_directories(folder / std::format("s{:04}", top) / "shared");
        fs::create_hard_link(
            folder / "s0000" / "shared" / std::format("h{}", file),
            folder / std::format("s{:04}", top) / "shared" / std::format("h{}", file)
        );
      }
    }
    // A name in the root's own folder, and a file shared by two top folders only.
    fs::create_hard_link(folder / "s0000" / "shared" / "h0", folder / "rootlink");
    put(folder / "s0002" / "pair", 777);
    fs::create_hard_link(folder / "s0002" / "pair", folder / "s0004" / "pair");
    // The walk under the limit holds at least one top folder, so the pass has linked folders to amend.
    luciole::MeasureOptions walk;
    walk.entryBudget = 1500;
    const auto first = luciole::measureSubtree(Location::fromPath(folder.native()), walk);
    int held = 0;
    for (auto c = first.records[0].firstChild; c < first.records[0].firstChild + first.records[0].childCount; ++c) {
      held += first.records[c].flags.notEntered ? 1 : 0;
    }
    TEST_CHECK(held > 0);
    WorkbenchServices services(1500);
    const auto found = measure(services, folder);
    const auto whole = countBelow(folder);
    std::uint64_t ownedBytes = 0;
    std::uint64_t ownedFiles = 0;
    for (int top = 0; top < kCount; ++top) {
      const auto name = std::format("s{:04}", top);
      const auto* record = child(found, name);
      TEST_CHECK(record != nullptr);
      const auto alone = countBelow(folder / name);
      TEST_CHECK(!record->flags.truncated && !record->flags.notEntered);
      TEST_CHECK(record->totals.apparentBytes == alone.bytes && record->totals.files == alone.files);
      ownedBytes += record->owned.apparentBytes;
      ownedFiles += record->owned.files;
    }
    const auto& root = *found.entry();
    TEST_CHECK(!root.flags.truncated);
    TEST_CHECK(root.totals.apparentBytes == whole.bytes && root.totals.files == whole.files);
    TEST_CHECK(root.owned.apparentBytes == whole.bytes && root.owned.files == whole.files);
    // The root's own name of a shared file owns it; every other name is owned below, once.
    TEST_CHECK(ownedFiles + 1 == root.owned.files);
    TEST_CHECK(ownedBytes + 1000 == root.owned.apparentBytes);
  }

  // A top folder with more entries than the limit is cut by its own walk and stays a lower bound that keeps everything
  // that walk counted, in its folders too; the others are exact, and the root adds up to the rows.
  void aTopFolderOverTheLimitStaysALowerBound(const fs::path& base) {
    const auto folder = wide(base / "over", 5, 150);
    for (int below = 0; below < 20; ++below) {
      for (int file = 0; file < 130; ++file) {
        put(folder / "big" / std::format("u{}", below) / std::format("f{}", file), 10);
      }
    }
    WorkbenchServices services(2000);
    const auto found = measure(services, folder);
    const auto* big = child(found, "big");
    TEST_CHECK(big != nullptr && big->flags.truncated && !big->flags.notEntered);
    // Its walk lists its 20 folders, which the limit does not count, and examines 2,000 files below them.
    TEST_CHECK(big->totals.files == 2000 && big->totals.apparentBytes == 20000);
    std::uint64_t rows = big->totals.apparentBytes;
    for (int top = 0; top < 5; ++top) {
      const auto name = std::format("s{:04}", top);
      const auto* record = child(found, name);
      TEST_CHECK(record != nullptr && !record->flags.truncated && !record->flags.notEntered);
      TEST_CHECK(record->totals.apparentBytes == countBelow(folder / name).bytes);
      rows += record->totals.apparentBytes;
    }
    TEST_CHECK(found.entry()->flags.truncated);
    TEST_CHECK(found.entry()->totals.apparentBytes == rows && found.entry()->owned.apparentBytes == rows);
  }
  // A root with more direct entries than the limit: its own entries are not counted against the limit, so every folder
  // in it has a record, the pass measures each one the first walk did not finish, and the root ends exact.
  void aRootOverTheLimitInItsOwnEntriesEndsExact(const fs::path& base) {
    const auto folder = base / "own";
    for (int file = 0; file < 100; ++file) {
      put(folder / std::format("r{:03}", file), 10);
    }
    for (int sub = 0; sub < 60; ++sub) {
      for (int file = 0; file < 3; ++file) {
        put(folder / std::format("d{:03}", sub) / std::format("f{}", file), 10);
      }
    }
    WorkbenchServices services(100);
    const auto found = measure(services, folder);
    const auto& root = *found.entry();
    TEST_CHECK(root.childCount == 60);
    for (int sub = 0; sub < 60; ++sub) {
      const auto name = std::format("d{:03}", sub);
      const auto* record = child(found, name);
      TEST_CHECK(record != nullptr);
      const auto alone = countBelow(folder / name);
      TEST_CHECK(!record->flags.truncated && !record->flags.notEntered && !record->flags.partial);
      TEST_CHECK(record->totals.apparentBytes == alone.bytes && record->totals.files == alone.files);
    }
    const auto whole = countBelow(folder);
    TEST_CHECK(!root.flags.entriesCut && !root.flags.truncated);
    TEST_CHECK(root.totals.apparentBytes == whole.bytes && root.totals.files == whole.files);
  }

  // More unfinished folders than a round takes (its size is set to 10 here): the pass plans round after round on its
  // own, so a fresh open ends with every folder exact and the root the whole, with no other step.
  void foldersBeyondARoundAreMeasuredByTheNextRounds(const fs::path& base) {
    const auto folder = base / "many";
    for (int file = 0; file < 5; ++file) {
      put(folder / std::format("r{}", file), 10);
    }
    constexpr int kFolders = 60;
    for (int sub = 0; sub < kFolders; ++sub) {
      for (int file = 0; file < 3; ++file) {
        put(folder / std::format("d{:04}", sub) / std::format("f{}", file), 10);
      }
    }
    WorkbenchServices services(100);
    WorkbenchModel model(services.measureCache(), {.ancestorLevels = 0, .unreachedLimits = {.children = 10}});
    Pump pump;
    const auto place = Location::fromPath(folder.native());
    model.setLocation(place);
    pump.until([&] { return model.snapshot() && !model.measuring(); });
    const auto found = services.measureCache().find(place);
    const auto& root = *found.entry();
    const auto whole = countBelow(folder);
    TEST_CHECK(!root.flags.entriesCut && !root.flags.truncated);
    TEST_CHECK(root.childCount == kFolders);
    // The first walk finishes 33 folders; the pass measures the other 27 in three rounds.
    TEST_CHECK(root.totals.files == whole.files && root.totals.apparentBytes == whole.bytes);
    for (int sub = 0; sub < kFolders; ++sub) {
      const auto* record = child(found, std::format("d{:04}", sub));
      TEST_CHECK(
          record != nullptr && !record->flags.truncated && !record->flags.notEntered && record->totals.files == 3
      );
    }
  }

  // Until the pass runs, a row of a held top folder from a real table reads as a lower bound of what the walk counted,
  // or is blank when it counted nothing, and never as a plain number; the folders that finished read plain.
  void heldRowsReadAsLowerBounds(const fs::path& base) {
    const auto folder = wide(base / "rows", 8, 1670);
    WorkbenchServices services(10000);
    WorkbenchModel model(services.measureCache(), {.ancestorLevels = 0, .unreachedLimits = {.children = 0}});
    Pump pump;
    const auto place = Location::fromPath(folder.native());
    model.setLocation(place);
    pump.until([&] { return model.snapshot() && !model.measuring(); });
    const auto found = services.measureCache().find(place);
    int held = 0;
    int counted = 0;
    for (int top = 0; top < 8; ++top) {
      const auto name = std::format("s{:04}", top);
      const auto* record = child(found, name);
      TEST_CHECK(record != nullptr);
      const auto text = model.snapshot()->folderSizeText(name);
      if (!record->flags.notEntered) {
        TEST_CHECK(!text.empty() && !text.starts_with("≥ "));
        continue;
      }
      ++held;
      if (record->totals.apparentBytes == 0) {
        TEST_CHECK(text.empty());
      } else {
        ++counted;
        TEST_CHECK(text.starts_with("≥ "));
      }
    }
    TEST_CHECK(held > 0 && counted > 0);
  }

} // namespace

int main() {
  const luciole::test::TempFolder folder("workbench-unreached-wide");
  everyTopFolderEndsExact(folder.path());
  linksAcrossTopFolders(folder.path());
  aTopFolderOverTheLimitStaysALowerBound(folder.path());
  aRootOverTheLimitInItsOwnEntriesEndsExact(folder.path());
  foldersBeyondARoundAreMeasuredByTheNextRounds(folder.path());
  heldRowsReadAsLowerBounds(folder.path());
  return 0;
}
