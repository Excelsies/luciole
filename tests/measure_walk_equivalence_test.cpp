// The parallel measure walk against the single-threaded walk it replaces, record by record on generated trees. Records
// are keyed by path, since the two number them differently. The differences that stay, each with its reason:
//  - Hard links: both give a linked file's bytes to one name, but not the same one (the old walk takes the first name
//    its listing order reaches, the new one the first path in byte order), so only the root's totals and the set of
//    counted files are compared on the link trees.
//  - `changed` and the record order exist only in the new table.
#include "fs/measure_walk.h"
#include "measure_table_text.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <print>
#include <set>
#include <string>
#include <sys/stat.h>
#include <tuple>
#include <unistd.h>

namespace {
  namespace fs = std::filesystem;
  using luciole::MeasureOptions;
  using luciole::MeasureTable;
  using luciole::test::measureRecordsByPath;
  using luciole::test::measureTableText;

  void writeFile(const fs::path& path, std::size_t bytes) {
    std::ofstream out(path, std::ios::binary);
    out << std::string(bytes, 'x');
    TEST_CHECK(out.good());
  }

  MeasureTable oldWalk(const fs::path& root, const MeasureOptions& options) {
    return luciole::measureSubtree(luciole::Location::fromPath(root.native()), options);
  }

  MeasureTable newWalk(const fs::path& root, const MeasureOptions& options) {
    return luciole::measureSubtreeParallel(luciole::Location::fromPath(root.native()), options);
  }

  void reportDifference(const std::string& label, const MeasureTable& was, const MeasureTable& now) {
    const auto before = measureRecordsByPath(was);
    const auto after = measureRecordsByPath(now);
    for (const auto& [path, text] : before) {
      const auto found = after.find(path);
      if (found == after.end()) {
        std::println(stderr, "{}: {} only in the old table", label, path);
      } else if (found->second != text) {
        std::println(stderr, "{}: {}\n  old {}\n  new {}", label, path, text, found->second);
      }
    }
    for (const auto& [path, text] : after) {
      if (!before.contains(path)) {
        std::println(stderr, "{}: {} only in the new table", label, path);
      }
    }
  }

  // Every record, flag and counter the same.
  void sameTables(const std::string& label, const fs::path& root, const MeasureOptions& options = {}) {
    const auto was = oldWalk(root, options);
    const auto now = newWalk(root, options);
    TEST_CHECK(!was.error && !now.error);
    if (measureRecordsByPath(was) != measureRecordsByPath(now) || measureTableText(was) != measureTableText(now)) {
      std::println(
          stderr, "{}: tables differ\n  old {}\n  new {}", label, measureTableText(was), measureTableText(now)
      );
      reportDifference(label, was, now);
    }
    TEST_CHECK(measureRecordsByPath(was) == measureRecordsByPath(now));
    TEST_CHECK(measureTableText(was) == measureTableText(now));
    TEST_CHECK(now.changed == 0 && now.records.capacity() == now.records.size());
    // The new walk gives the same table every time, whichever thread reached what first.
    for (int again = 0; again < 3; ++again) {
      const auto repeated = newWalk(root, options);
      TEST_CHECK(measureRecordsByPath(repeated) == measureRecordsByPath(now));
      TEST_CHECK(measureTableText(repeated) == measureTableText(now));
    }
  }

  fs::path knownTree(const fs::path& base) {
    const auto root = base / "known";
    fs::create_directories(root / "sub" / "deep" / "deeper" / "deepest");
    fs::create_directory(root / "empty");
    writeFile(root / "a.txt", 100);
    writeFile(root / ".hid", 10);
    writeFile(root / "sub" / "b.bin", 1000);
    writeFile(root / "sub" / "deep" / "c.dat", 50);
    writeFile(root / "sub" / "deep" / "deeper" / "deepest" / "d.dat", 7);
    fs::create_directory_symlink("sub", root / "link");
    fs::create_symlink("missing", root / "broken");
    TEST_CHECK(::mkfifo((root / "pipe").c_str(), 0600) == 0);
    return root;
  }

  // 20,000 files in one folder: far above the 4,096 items after which the engine shares folders.
  fs::path flatTree(const fs::path& base) {
    const auto root = base / "flat";
    fs::create_directory(root);
    for (int i = 0; i < 20000; ++i) {
      writeFile(root / std::format("f{:05}", i), i < 30 ? 1000 + static_cast<std::size_t>(i) : 1);
    }
    return root;
  }

  // 30 folders of 4 of 3 of 2 folders, each with 40 files: files below the record depth, and folders to share.
  fs::path nestedTree(const fs::path& base) {
    const auto root = base / "nested";
    for (int a = 0; a < 30; ++a) {
      for (int b = 0; b < 4; ++b) {
        for (int c = 0; c < 3; ++c) {
          for (int d = 0; d < 2; ++d) {
            const auto folder =
                root / std::format("a{:02}", a) / std::format("b{}", b) / std::format("c{}", c) / std::format("d{}", d);
            fs::create_directories(folder);
            for (int f = 0; f < 40; ++f) {
              writeFile(folder / std::format("f{:02}", f), static_cast<std::size_t>(1 + ((a + b + c + d + f) % 17)));
            }
          }
        }
      }
    }
    return root;
  }

  // d0..d5 each hold nested/data and own; d5 also holds e0..e5.
  fs::path cappedTree(const fs::path& base) {
    const auto root = base / "capped";
    for (int i = 0; i < 6; ++i) {
      const auto folder = root / std::format("d{}", i);
      fs::create_directories(folder / "nested");
      writeFile(folder / "nested" / "data", 10 * static_cast<std::size_t>(i + 1));
      writeFile(folder / "own", 1);
    }
    for (int j = 0; j < 6; ++j) {
      fs::create_directory(root / "d5" / std::format("e{}", j));
      writeFile(root / "d5" / std::format("e{}", j) / "x", 100 + static_cast<std::size_t>(j));
    }
    writeFile(root / "a", 3);
    writeFile(root / "b", 2);
    writeFile(root / "c", 1);
    return root;
  }

  // 3,000 files of three names each across 60 folders, below the old walk's bound of 100,000 linked files.
  fs::path linkedTree(const fs::path& base) {
    const auto root = base / "linked";
    for (int d = 0; d < 60; ++d) {
      fs::create_directories(root / std::format("d{:02}", d) / "inner");
    }
    for (int i = 0; i < 3000; ++i) {
      const auto home = root / std::format("d{:02}", i % 60) / std::format("file{:04}", i);
      writeFile(home, 10 + static_cast<std::size_t>(i % 90));
      fs::create_hard_link(
          home, root / std::format("d{:02}", (i * 7 + 1) % 60) / "inner" / std::format("again{:04}", i)
      );
      fs::create_hard_link(home, root / std::format("d{:02}", (i * 11 + 2) % 60) / std::format("third{:04}", i));
    }
    return root;
  }

  std::set<std::tuple<std::uint64_t, std::uint64_t, std::uint64_t>> countedLinks(const MeasureTable& table) {
    std::set<std::tuple<std::uint64_t, std::uint64_t, std::uint64_t>> found;
    for (const auto& entry : table.hardLinks->entries) {
      found.emplace(entry.inode, entry.apparentBytes, entry.allocatedBytes);
    }
    return found;
  }

  void linkTrees(const fs::path& base) {
    const auto root = linkedTree(base);
    const auto was = oldWalk(root, {});
    const auto now = newWalk(root, {});
    TEST_CHECK(!was.hardLinksOverflow && was.hardLinks->entries.size() == 3000);
    TEST_CHECK(now.records[0].totals == was.records[0].totals);
    TEST_CHECK(measureTableText(now) == measureTableText(was));
    TEST_CHECK(countedLinks(now) == countedLinks(was) && now.hardLinks->entries.size() == 3000);
    TEST_CHECK(now.records.size() == was.records.size());
    // The bytes of the linked files stay split among the folders: each record's share changes only by moving a name.
    std::uint64_t oldBelow = 0, newBelow = 0;
    for (const auto& record : was.records) {
      oldBelow += record.depth == 1 ? record.totals.apparentBytes : 0;
    }
    for (const auto& record : now.records) {
      newBelow += record.depth == 1 ? record.totals.apparentBytes : 0;
    }
    TEST_CHECK(oldBelow == newBelow);
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("measure-equivalence");
  const auto& base = folder.path();
  sameTables("known", knownTree(base));
  MeasureOptions options;
  options.detailDepth = 1;
  sameTables("known, one level", base / "known", options);
  options.detailDepth = 0;
  sameTables("known, no records below the root", base / "known", options);
  sameTables("flat", flatTree(base));
  options = {};
  options.fileCap = 0;
  sameTables("flat, no files kept", base / "flat", options);
  const auto nested = nestedTree(base);
  sameTables("nested", nested);
  options = {};
  options.detailDepth = 6;
  sameTables("nested, six levels", nested, options);
  options = {};
  options.maxDepth = 3;
  sameTables("nested, depth limit", nested, options);
  options = {};
  options.childCap = 4;
  options.fileCap = 2;
  sameTables("capped", cappedTree(base), options);
  options.childCap = 2;
  options.foldedCap = 3;
  sameTables("capped, folded list cap", base / "capped", options);
  linkTrees(base);
  return 0;
}
