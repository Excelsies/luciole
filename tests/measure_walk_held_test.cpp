#include "fs/subtree_measure_walk.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <set>
#include <string>
#include <sys/stat.h>
#include <utility>
#include <vector>

// A walk the entry budget ended gives back each direct child of the root it did not finish as never entered, with
// nothing of it counted at the root: not its bytes, not its files, not the names of its hard-linked files.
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
  void invariants(const fs::path& root, std::uint64_t budget, bool expectHeld) {
    luciole::MeasureOptions options;
    options.entryBudget = budget;
    const auto table = luciole::measureSubtree(luciole::Location::fromPath(root.native()), options);
    TEST_CHECK(!table.error && table.records.size() >= 6);
    std::vector<std::string> finished;
    std::size_t held = 0;
    for (int i = 0; i < 5; ++i) {
      const auto name = std::format("s{}", i);
      const auto* record = child(table, name);
      TEST_CHECK(record != nullptr);
      if (record->flags.notEntered) {
        ++held;
        TEST_CHECK(record->flags.truncated && record->childCount == 0 && record->otherDirectories.count == 0);
        TEST_CHECK(record->totals.apparentBytes == 0 && record->totals.files == 0 && record->totals.items == 0);
        TEST_CHECK(record->owned.apparentBytes == 0 && record->owned.files == 0);
        TEST_CHECK(record->files == nullptr && record->otherFiles.count == 0 && record->stamp.inode == 0);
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
    TEST_CHECK(top.totals.apparentBytes == whole.bytes && top.totals.files == whole.files);
    TEST_CHECK(top.owned.apparentBytes == whole.bytes && top.owned.files == whole.files);
    TEST_CHECK(held == 0 || top.flags.truncated);
    std::set<std::uint64_t> kept;
    for (const auto& entry : table.hardLinks->entries) {
      kept.insert(entry.inode);
    }
    TEST_CHECK(kept == whole.linked);
    // The root's own name of the shared file owns it, with the 7 bytes of its other file; the finished folders own the
    // rest.
    std::uint64_t ownedBytes = 0;
    for (const auto& name : finished) {
      ownedBytes += child(table, name)->owned.apparentBytes;
    }
    TEST_CHECK(ownedBytes + 300 + 7 == top.owned.apparentBytes);
  }

  void anyBudget(const fs::path& base) {
    const auto root = build(base);
    for (const std::uint64_t budget : {7, 9, 12, 14, 18, 22, 26, 30, 40, 60, 80, 100}) {
      invariants(root, budget, budget < 30);
    }
    invariants(root, 2'000'000, false);
  }
} // namespace

int main() {
  const Scratch scratch;
  anyBudget(scratch.path());
  return 0;
}
