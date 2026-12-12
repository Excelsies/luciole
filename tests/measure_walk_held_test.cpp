#include "fs/measure_amend.h"
#include "fs/subtree_measure_walk.h"
#include "measure_table_text.h"
#include "measure_walk_held_support.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <mutex>
#include <print>
#include <set>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

// A walk the entry budget ended gives back each direct child of the root it did not finish as never entered and a
// lower bound: it keeps the bytes and files with one name the walk counted below it, and the root counts them too, but
// no record below it, no list of its files and no name of a hard-linked file in it.
namespace {
  namespace fs = std::filesystem;
  using luciole::MeasureRecord;
  using luciole::MeasureTable;
  using luciole::test::held::child;
  using luciole::test::held::put;

  struct Scratch : luciole::test::TempFolder {
    Scratch() : TempFolder("luciole-walk-held") {}
  };

  // Five folders with files of their own and one folder below, a file linked into all of them and the root, and a
  // file linked into the last two only.
  fs::path build(const fs::path& base, const std::string& name) {
    const auto root = base / name;
    put(root / "s0" / "shared", 300);
    put(root / "s3" / "pair", 500);
    for (int i = 0; i < 5; ++i) {
      const auto folder = root / std::format("s{}", i);
      for (int file = 0; file < 6; ++file) {
        put(folder / std::format("f{}", file), static_cast<std::size_t>((10 * (i + 1)) + file));
      }
      put(folder / "deep" / "d1", 3);
      put(folder / "deep" / "d2", 4);
      if (i > 0) {
        fs::create_hard_link(root / "s0" / "shared", folder / "shared");
      }
    }
    fs::create_hard_link(root / "s3" / "pair", root / "s4" / "pair");
    fs::create_hard_link(root / "s0" / "shared", root / "rootlink");
    put(root / "rootfile", 7);
    return root;
  }

  struct Count {
    std::uint64_t bytes = 0;
    std::uint64_t files = 0;
    std::set<std::uint64_t> linked; // inodes of counted files that have several names
  };

  // `du`-style count by lstat of the files below each of `folders` and of the root's own entries, a file once.
  Count countOf(const fs::path& root, const std::vector<std::string>& folders) {
    Count count;
    std::set<std::uint64_t> seen;
    const auto take = [&](const fs::path& path) {
      struct stat info{};
      TEST_CHECK(::lstat(path.c_str(), &info) == 0);
      if (S_ISDIR(info.st_mode) || !seen.insert(info.st_ino).second) {
        return;
      }
      count.bytes += static_cast<std::uint64_t>(info.st_size);
      ++count.files;
      if (info.st_nlink > 1) {
        count.linked.insert(info.st_ino);
      }
    };
    for (const auto& entry : fs::directory_iterator(root)) {
      if (!entry.is_directory()) {
        take(entry.path());
      }
    }
    for (const auto& name : folders) {
      for (const auto& entry : fs::recursive_directory_iterator(root / name)) {
        take(entry.path());
      }
    }
    return count;
  }

  // The most a held folder may have counted: the files below `folder` that have one name.
  Count singleNames(const fs::path& folder) {
    Count count;
    for (const auto& entry : fs::recursive_directory_iterator(folder)) {
      struct stat info{};
      TEST_CHECK(::lstat(entry.path().c_str(), &info) == 0);
      if (!S_ISDIR(info.st_mode) && info.st_nlink == 1) {
        count.bytes += static_cast<std::uint64_t>(info.st_size);
        ++count.files;
      }
    }
    return count;
  }

  // For any budget: the folders given back count nothing, the others are exact, and the root counts the root's own
  // entries and the finished folders, each file once, whichever folders linked files have names in.
  std::uint64_t invariants(const fs::path& root, std::uint64_t budget, bool expectHeld) {
    luciole::MeasureOptions options;
    options.entryBudget = budget;
    const auto table = luciole::measureSubtree(luciole::Location::fromPath(root.native()), options);
    TEST_CHECK(!table.error && table.records.size() >= 6);
    std::vector<std::string> finished;
    std::size_t held = 0;
    std::uint64_t heldBytes = 0;
    std::uint64_t heldFiles = 0;
    for (int i = 0; i < 5; ++i) {
      const auto name = std::format("s{}", i);
      const auto* record = child(table, name);
      TEST_CHECK(record != nullptr);
      if (record->flags.notEntered) {
        ++held;
        TEST_CHECK(record->flags.truncated && record->childCount == 0 && record->otherDirectories.count == 0);
        TEST_CHECK(record->totals.items == 0);
        TEST_CHECK(record->files == nullptr && record->otherFiles.count == 0 && record->stamp.inode == 0);
        // What it kept is what the walk counted of its files with one name, owned by it.
        const auto most = singleNames(root / name);
        TEST_CHECK(record->totals.apparentBytes <= most.bytes && record->totals.files <= most.files);
        TEST_CHECK(record->owned.apparentBytes == record->totals.apparentBytes);
        TEST_CHECK(record->owned.files == record->totals.files);
        heldBytes += record->totals.apparentBytes;
        heldFiles += record->totals.files;
        continue;
      }
      finished.push_back(name);
      const auto alone = countOf(root / name, {""});
      TEST_CHECK(!record->flags.truncated && !record->flags.partial);
      TEST_CHECK(record->totals.apparentBytes == alone.bytes && record->totals.files == alone.files);
    }
    TEST_CHECK(held > 0 || !expectHeld);
    const auto whole = countOf(root, finished);
    const auto& top = table.records[0];
    TEST_CHECK(top.totals.apparentBytes == whole.bytes + heldBytes && top.totals.files == whole.files + heldFiles);
    TEST_CHECK(top.owned.apparentBytes == whole.bytes + heldBytes && top.owned.files == whole.files + heldFiles);
    TEST_CHECK(held == 0 || top.flags.truncated);
    TEST_CHECK(!top.flags.entriesCut); // the root's own entries were all counted: only folders below were cut
    std::set<std::uint64_t> kept;
    for (const auto& entry : table.hardLinks->entries) {
      kept.insert(entry.inode);
    }
    TEST_CHECK(kept == whole.linked);
    // The root's own name of the shared file owns it, with the 7 bytes of its other file; the finished folders own the
    // rest.
    std::uint64_t ownedBytes = 0;
    for (int i = 0; i < 5; ++i) {
      ownedBytes += child(table, std::format("s{}", i))->owned.apparentBytes;
    }
    TEST_CHECK(ownedBytes + 300 + 7 == top.owned.apparentBytes);
    return heldFiles;
  }

  void anyBudget(const fs::path& base) {
    const auto root = build(base, "tree");
    std::uint64_t kept = 0;
    // The budgets count the entries below the root's seven: 52 in all.
    for (const std::uint64_t budget : {0, 2, 5, 7, 11, 15, 19, 23, 33, 53, 73, 93}) {
      kept += invariants(root, budget, budget < 23);
    }
    TEST_CHECK(kept > 0); // some budget ended inside a folder, which kept what it had counted
    TEST_CHECK(invariants(root, 2'000'000, false) == 0);
    luciole::MeasureOptions late;
    late.deadline = std::chrono::steady_clock::now(); // the listing of the root itself is stopped
    TEST_CHECK(luciole::measureSubtree(luciole::Location::fromPath(root.native()), late).records[0].flags.entriesCut);
    luciole::MeasureOptions small;
    small.entryBudget = 3; // a budget below the root's own entries does not stop its listing
    TEST_CHECK(!luciole::measureSubtree(luciole::Location::fromPath(root.native()), small).records[0].flags.entriesCut);
  }

  // The amendments of the held top folders of `table`, each walked alone, and the table they make with it: the root
  // and every top folder equal an independent count, a file with several names once at the root.
  void amendedEqualsTheTree(const fs::path& root, const MeasureTable& table) {
    std::vector<luciole::MeasureAmendment> amendments;
    for (int i = 0; i < 5; ++i) {
      const auto name = std::format("s{}", i);
      if (child(table, name)->flags.notEntered) {
        amendments.push_back(
            luciole::test::amendment(
                name, luciole::measureSubtree(luciole::Location::fromPath((root / name).native()), {})
            )
        );
      }
    }
    const auto amended = luciole::amendedTable(table, amendments);
    TEST_CHECK(amended != nullptr);
    const auto whole = countOf(root, {"s0", "s1", "s2", "s3", "s4"});
    const auto& top = amended->records[0];
    TEST_CHECK(top.totals.apparentBytes == whole.bytes && top.totals.files == whole.files);
    TEST_CHECK(top.owned.apparentBytes == whole.bytes && top.owned.files == whole.files);
    TEST_CHECK(!top.flags.truncated);
    for (int i = 0; i < 5; ++i) {
      const auto name = std::format("s{}", i);
      const auto alone = countOf(root / name, {""});
      const auto& record = *child(*amended, name);
      TEST_CHECK(!record.flags.truncated && !record.flags.notEntered);
      TEST_CHECK(record.totals.apparentBytes == alone.bytes && record.totals.files == alone.files);
    }
  }

  // The two names of the file `pair` lie in s3 and s4. Both held, and one finished with the other held, each at a
  // budget found by looking, so the case cannot pass without being what it says.
  void linkedPairAcrossHeldAndFinished(const fs::path& base) {
    const auto root = build(base, "pair");
    bool bothHeld = false;
    bool oneHeld = false;
    for (std::uint64_t budget = 0; budget < 113 && !(bothHeld && oneHeld); ++budget) {
      luciole::MeasureOptions options;
      options.entryBudget = budget;
      const auto table = luciole::measureSubtree(luciole::Location::fromPath(root.native()), options);
      const bool three = child(table, "s3")->flags.notEntered;
      const bool four = child(table, "s4")->flags.notEntered;
      if (three && four && !bothHeld) {
        bothHeld = true;
        amendedEqualsTheTree(root, table);
      } else if (three != four && !oneHeld) {
        oneHeld = true;
        amendedEqualsTheTree(root, table);
      }
    }
    TEST_CHECK(bothHeld && oneHeld);
  }

  // Files with one name only, so no link blurs the totals: top folders of folders of files.
  fs::path plain(const fs::path& base, const std::string& name, int tops, int below, int files) {
    const auto root = base / name;
    for (int top = 0; top < tops; ++top) {
      for (int sub = 0; sub < below; ++sub) {
        for (int file = 0; file < files; ++file) {
          put(root / std::format("t{}", top) / std::format("u{}", sub) / std::format("f{}", file),
              static_cast<std::size_t>(5 + (file % 11)));
        }
      }
    }
    return root;
  }

  // The root of the walk's last progress table is never above the root of its final table, though the walk ended
  // inside folders.
  void rootNeverDropsOn(const fs::path& root) {
    for (const std::uint64_t budget : {400, 700, 1000, 1500}) {
      std::mutex mutex;
      luciole::MeasureTotals last;
      int tables = 0;
      luciole::MeasureOptions options;
      options.entryBudget = budget;
      options.progressInterval = std::chrono::milliseconds(0);
      options.progressPace = 0;
      const auto table = luciole::measureSubtree(
          luciole::Location::fromPath(root.native()), options, [&](luciole::MeasureTable partial) {
            const std::scoped_lock lock(mutex);
            last = partial.records[0].totals;
            ++tables;
          }
      );
      TEST_CHECK(tables > 0 && table.truncated);
      const std::scoped_lock lock(mutex);
      TEST_CHECK(table.records[0].totals.apparentBytes >= last.apparentBytes);
      TEST_CHECK(table.records[0].totals.files >= last.files);
    }
  }

  void rootNeverDrops(const fs::path& base) {
    const auto plainRoot = plain(base, "progress", 6, 2, 150);
    const auto linkedRoot = plain(base, "progress-links", 6, 2, 150);
    for (int top = 1; top < 6; ++top) {
      fs::create_hard_link(linkedRoot / "t0" / "u0" / "f0", linkedRoot / std::format("t{}", top) / "u1" / "link");
      fs::create_hard_link(linkedRoot / "t1" / "u1" / "f1", linkedRoot / std::format("t{}", top) / "u0" / "link1");
    }
    rootNeverDropsOn(plainRoot);
    rootNeverDropsOn(linkedRoot);
  }

  // A held folder folded into the remainder keeps what it counted; amending it takes that out of the root, so the root
  // ends at the independent count.
  void foldedHeldFolder(const fs::path& base) {
    const auto root = base / "folded";
    for (int top = 0; top < 9; ++top) {
      for (int file = 0; file < 3; ++file) {
        put(root / std::format("s{}", top) / std::format("f{}", file), 100);
      }
    }
    luciole::MeasureOptions options;
    options.childCap = 3;
    options.entryBudget = (3 * 3) + 1; // three folders whole, the next one read for a file
    const auto table = luciole::measureSubtree(luciole::Location::fromPath(root.native()), options);
    const auto& top = table.records[0];
    TEST_CHECK(top.folded != nullptr && top.otherDirectories.count == 6);
    bool keptCount = false;
    std::vector<luciole::MeasureAmendment> amendments;
    for (std::size_t i = 0; i < top.folded->entries.size(); ++i) {
      const auto& entry = top.folded->entries[i];
      TEST_CHECK((entry.flags & luciole::FoldedChildren::kNotEntered) != 0);
      keptCount = keptCount || entry.apparentBytes > 0;
      const std::string name(top.folded->nameOf(i));
      amendments.push_back(
          luciole::test::amendment(
              name, luciole::measureSubtree(luciole::Location::fromPath((root / name).native()), {})
          )
      );
    }
    for (auto c = top.firstChild; c < top.firstChild + top.childCount; ++c) {
      if (table.records[c].flags.notEntered) {
        const auto name = table.records[c].name;
        amendments.push_back(
            luciole::test::amendment(
                name, luciole::measureSubtree(luciole::Location::fromPath((root / name).native()), {})
            )
        );
      }
    }
    TEST_CHECK(keptCount); // a folded folder carries the file the walk counted in it
    const auto amended = luciole::amendedTable(table, amendments);
    TEST_CHECK(amended != nullptr);
    TEST_CHECK(amended->records[0].totals.apparentBytes == 9 * 300 && amended->records[0].totals.files == 27);
    TEST_CHECK(amended->records[0].owned.apparentBytes == 9 * 300 && amended->records[0].owned.files == 27);
    TEST_CHECK(amended->records[0].otherDirectories.totals.apparentBytes == 6 * 300);
    TEST_CHECK(amended->records[0].otherDirectories.totals.files == 6 * 3);
    TEST_CHECK(!amended->records[0].flags.truncated);
  }
} // namespace

int main() {
  const Scratch scratch;
  anyBudget(scratch.path());
  rootNeverDrops(scratch.path());
  linkedPairAcrossHeldAndFinished(scratch.path());
  foldedHeldFolder(scratch.path());
  return 0;
}
