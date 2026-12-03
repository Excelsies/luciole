#include "fs/measure_amend.h"
#include "fs/subtree_measure_walk.h"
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

  struct Scratch : luciole::test::TempFolder {
    Scratch() : TempFolder("luciole-walk-held") {}
  };

  void put(const fs::path& path, std::size_t bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << std::string(bytes, 'x');
    TEST_CHECK(out.good());
  }

  // Five folders with files of their own and one folder below, a file linked into all of them and the root, and a
  // file linked into the last two only.
  fs::path build(const fs::path& base) {
    const auto root = base / "tree";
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

  const MeasureRecord* child(const MeasureTable& table, const std::string& name) {
    const auto& root = table.records[0];
    for (auto c = root.firstChild; c < root.firstChild + root.childCount; ++c) {
      if (table.records[c].name == name) {
        return &table.records[c];
      }
    }
    return nullptr;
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
    const auto root = build(base);
    std::uint64_t kept = 0;
    for (const std::uint64_t budget : {7, 9, 12, 14, 18, 22, 26, 30, 40, 60, 80, 100}) {
      kept += invariants(root, budget, budget < 30);
    }
    TEST_CHECK(kept > 0); // some budget ended inside a folder, which kept what it had counted
    TEST_CHECK(invariants(root, 2'000'000, false) == 0);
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
  void rootNeverDrops(const fs::path& base) {
    const auto root = plain(base, "progress", 6, 2, 150);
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
            const std::lock_guard lock(mutex);
            last = partial.records[0].totals;
            ++tables;
          }
      );
      TEST_CHECK(tables > 0 && table.truncated);
      const std::lock_guard lock(mutex);
      TEST_CHECK(table.records[0].totals.apparentBytes >= last.apparentBytes);
      TEST_CHECK(table.records[0].totals.files >= last.files);
    }
  }

  // A top folder that finished before the limit but is a lower bound for another reason, an unreadable folder below
  // it, is not held: it keeps its records. Its completion reads exact, as the walk's cuts are not part of it.
  void unreadableBelowAFinishedFolder(const fs::path& base) {
    if (::geteuid() == 0) {
      std::println("skipped: running as root, a folder cannot be made unreadable");
      std::exit(77);
    }
    const auto root = base / "locked";
    for (int top = 0; top < 4; ++top) {
      put(root / std::format("a{}", top) / "x" / "f", 10);
      put(root / std::format("a{}", top) / "x" / "locked" / "g", 20);
      fs::permissions(root / std::format("a{}", top) / "x" / "locked", fs::perms::none);
      for (int file = 0; file < 30; ++file) {
        put(root / std::format("b{}", top) / std::format("f{}", file), 10);
      }
    }
    int seen = 0;
    for (std::uint64_t budget = 9; budget < 150; ++budget) {
      luciole::MeasureOptions options;
      options.entryBudget = budget;
      const auto table = luciole::measureSubtree(luciole::Location::fromPath(root.native()), options);
      std::size_t held = 0;
      for (auto c = table.records[0].firstChild; c < table.records[0].firstChild + table.records[0].childCount; ++c) {
        held += table.records[c].flags.notEntered ? 1 : 0;
      }
      for (int top = 0; top < 4; ++top) {
        const auto* a = child(table, std::format("a{}", top));
        if (a == nullptr || a->flags.notEntered || held == 0) {
          continue;
        }
        ++seen;
        TEST_CHECK(a->childCount > 0 && a->flags.truncated && a->totals.apparentBytes == 10);
        TEST_CHECK(a->totals.files == 1 && !a->flags.partial);
      }
    }
    for (int top = 0; top < 4; ++top) {
      fs::permissions(root / std::format("a{}", top) / "x" / "locked", fs::perms::owner_all);
    }
    TEST_CHECK(seen > 0);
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
    options.entryBudget = 9 + (3 * 3) + 1; // three folders whole, the next one read for a file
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
          luciole::amendmentOf(name, luciole::measureSubtree(luciole::Location::fromPath((root / name).native()), {}))
      );
    }
    for (auto c = top.firstChild; c < top.firstChild + top.childCount; ++c) {
      if (table.records[c].flags.notEntered) {
        const auto name = table.records[c].name;
        amendments.push_back(
            luciole::amendmentOf(name, luciole::measureSubtree(luciole::Location::fromPath((root / name).native()), {}))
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
  foldedHeldFolder(scratch.path());
  unreadableBelowAFinishedFolder(scratch.path());
  return 0;
}
