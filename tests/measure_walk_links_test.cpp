// A hard-linked file counts once in every folder with a name of it below, as `du <folder>` counts it, and once in the
// owned sums that views dividing area use. Trees are small and the values are worked out by hand; every record's
// totals are also compared with an independent walk of the folder that counts like du.
#include "fs/subtree_measure_walk.h"
#include "measure_table_text.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <sys/stat.h>
#include <utility>

namespace {
  namespace fs = std::filesystem;
  using luciole::MeasureTable;

  void write(const fs::path& path, std::size_t bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << std::string(bytes, 'x');
    TEST_CHECK(out.good());
  }

  void link(const fs::path& target, const fs::path& name) {
    fs::create_directories(name.parent_path());
    fs::create_hard_link(target, name);
  }

  struct Du {
    std::uint64_t apparent = 0;
    std::uint64_t allocated = 0;
    std::uint64_t files = 0;
  };

  // What `du` counts for `folder`: every name of a file with several names is counted once.
  Du duOf(const fs::path& folder) {
    Du du;
    std::set<std::pair<dev_t, ino_t>> seen;
    const auto add = [&](const fs::path& path) {
      struct stat info{};
      TEST_CHECK(::lstat(path.c_str(), &info) == 0);
      du.allocated += static_cast<std::uint64_t>(info.st_blocks) * 512;
      if (S_ISDIR(info.st_mode)) {
        return;
      }
      if (info.st_nlink > 1 && !seen.insert({info.st_dev, info.st_ino}).second) {
        du.allocated -= static_cast<std::uint64_t>(info.st_blocks) * 512;
        return;
      }
      du.apparent += static_cast<std::uint64_t>(info.st_size);
      ++du.files;
    };
    add(folder);
    for (const auto& entry : fs::recursive_directory_iterator(folder)) {
      add(entry.path());
    }
    return du;
  }

  struct Want {
    std::string path; // as measurePathOf writes it; "" for the root
    std::uint64_t apparent = 0;
    std::uint64_t files = 0;
    std::uint64_t ownedApparent = 0;
    std::uint64_t ownedFiles = 0;
  };

  const luciole::MeasureFile* fileOf(const luciole::MeasureRecord& record, const std::string& name) {
    for (const auto& file : *record.files) {
      if (file.name == name) {
        return &file;
      }
    }
    return nullptr;
  }

  // What the record's own files and its children's owned sums add up to.
  void checkPartition(const MeasureTable& table) {
    for (const auto& record : table.records) {
      std::uint64_t apparent = record.otherFiles.totals.apparentBytes + record.otherDirectories.totals.apparentBytes;
      std::uint64_t files = record.otherFiles.totals.files + record.otherDirectories.totals.files;
      for (const auto& file : *record.files) {
        apparent += file.apparentBytes;
        files += file.repeatedLink ? 0 : 1;
      }
      for (std::uint32_t c = 0; c < record.childCount; ++c) {
        apparent += table.records[record.firstChild + c].owned.apparentBytes;
        files += table.records[record.firstChild + c].owned.files;
      }
      TEST_CHECK(record.owned.apparentBytes == apparent);
      TEST_CHECK(record.owned.files == files);
    }
  }

  MeasureTable measured(const fs::path& root, const luciole::MeasureOptions& options = {}) {
    auto table = luciole::measureSubtree(luciole::Location::fromPath(root.native()), options);
    TEST_CHECK(!table.error && !table.truncated && !table.partial);
    return table;
  }

  // Checks each wanted record and that no other exists, against du of the record's folder.
  void check(const fs::path& root, const MeasureTable& table, const std::vector<Want>& wants) {
    TEST_CHECK(table.records.size() == wants.size());
    for (std::uint32_t i = 0; i < table.records.size(); ++i) {
      const auto path = luciole::test::measurePathOf(table, i);
      const auto want = std::ranges::find(wants, path, &Want::path);
      TEST_CHECK(want != wants.end());
      if (want == wants.end()) {
        continue;
      }
      const auto& record = table.records[i];
      TEST_CHECK(record.totals.apparentBytes == want->apparent && record.totals.files == want->files);
      TEST_CHECK(record.owned.apparentBytes == want->ownedApparent && record.owned.files == want->ownedFiles);
      const auto du = duOf(root / fs::path(path).relative_path());
      TEST_CHECK(record.totals.apparentBytes == du.apparent);
      TEST_CHECK(record.totals.allocatedBytes == du.allocated);
      TEST_CHECK(record.totals.files == du.files);
    }
    checkPartition(table);
  }

  void withinOneRecord(const fs::path& base) {
    const auto root = base / "within";
    write(root / "a" / "x", 100);
    link(root / "a" / "x", root / "a" / "y");
    write(root / "a" / "z", 7);
    const auto table = measured(root);
    check(root, table, {{"", 107, 2, 107, 2}, {"/a", 107, 2, 107, 2}});
    const auto& a = table.records[1];
    TEST_CHECK(fileOf(a, "x")->apparentBytes == 100 && !fileOf(a, "x")->repeatedLink);
    TEST_CHECK(fileOf(a, "y")->apparentBytes == 0 && fileOf(a, "y")->repeatedLink);
    TEST_CHECK(table.hardLinks->entries.size() == 1);
  }

  void acrossSiblingRecords(const fs::path& base) {
    const auto root = base / "siblings";
    write(root / "a" / "f", 200);
    link(root / "a" / "f", root / "b" / "g");
    write(root / "b" / "own", 5);
    const auto table = measured(root);
    check(root, table, {{"", 205, 2, 205, 2}, {"/a", 200, 1, 200, 1}, {"/b", 205, 2, 5, 1}});
    TEST_CHECK(!fileOf(table.records[1], "f")->repeatedLink && fileOf(table.records[1], "f")->apparentBytes == 200);
    TEST_CHECK(fileOf(table.records[2], "g")->repeatedLink && fileOf(table.records[2], "g")->apparentBytes == 0);
  }

  // A direct name of a record and a name below the records, in the folders of one chain.
  void acrossDepths(const fs::path& base) {
    const auto root = base / "depths";
    write(root / "dm" / "f", 300);
    link(root / "dm" / "f", root / "dm" / "s1" / "s2" / "s3" / "h");
    const auto table = measured(root);
    check(
        root, table,
        {{"", 300, 1, 300, 1}, {"/dm", 300, 1, 300, 1}, {"/dm/s1", 300, 1, 0, 0}, {"/dm/s1/s2", 300, 1, 0, 0}}
    );
  }

  // Inside one record a direct name owns the file though a name below it sorts first.
  void directBeforeDeeper(const fs::path& base) {
    const auto root = base / "direct";
    write(root / "sr" / "a" / "b" / "f", 40);
    link(root / "sr" / "a" / "b" / "f", root / "sr" / "a" / "b" / "c" / "d" / "e1");
    link(root / "sr" / "a" / "b" / "f", root / "sr" / "a" / "b" / "c" / "d" / "e2");
    const auto table = measured(root);
    check(root, table, {{"", 40, 1, 40, 1}, {"/sr", 40, 1, 40, 1}, {"/sr/a", 40, 1, 40, 1}, {"/sr/a/b", 40, 1, 40, 1}});
    const auto& b = table.records[3];
    TEST_CHECK(fileOf(b, "f")->apparentBytes == 40 && !fileOf(b, "f")->repeatedLink);
    TEST_CHECK(table.hardLinks->entries.size() == 1);
    TEST_CHECK(table.hardLinks->entries[0].direct && table.hardLinks->entries[0].record == 3); // the name in /sr/a/b
  }

  // The record with the lowest number owns the file: a shallow one before a deep one whose path sorts first.
  void acrossRecordsOfDifferentDepths(const fs::path& base) {
    const auto root = base / "mixed";
    write(root / "aa" / "bb" / "cc" / "h1", 60);
    link(root / "aa" / "bb" / "cc" / "h1", root / "zz" / "h2");
    const auto table = measured(root);
    check(
        root, table,
        {{"", 60, 1, 60, 1},
         {"/aa", 60, 1, 0, 0},
         {"/zz", 60, 1, 60, 1},
         {"/aa/bb", 60, 1, 0, 0},
         {"/aa/bb/cc", 60, 1, 0, 0}}
    );
    TEST_CHECK(!fileOf(table.records[2], "h2")->repeatedLink);
  }

  void threeNames(const fs::path& base) {
    const auto root = base / "three";
    write(root / "t" / "p" / "n1", 90);
    link(root / "t" / "p" / "n1", root / "t" / "q" / "n2");
    link(root / "t" / "p" / "n1", root / "t" / "q" / "r" / "n3");
    write(root / "t" / "q" / "own", 1);
    const auto table = measured(root);
    check(
        root, table,
        {{"", 91, 2, 91, 2},
         {"/t", 91, 2, 91, 2},
         {"/t/p", 90, 1, 90, 1},
         {"/t/q", 91, 2, 1, 1},
         {"/t/q/r", 90, 1, 0, 0}}
    );
    TEST_CHECK(table.hardLinks->entries.size() == 1);
  }

  // A symlink to a file is a name of its own and not a name of the file.
  void symlinkIsNotAName(const fs::path& base) {
    const auto root = base / "symlink";
    write(root / "a" / "f", 10);
    fs::create_directories(root / "b");
    fs::create_symlink(root / "a" / "f", root / "b" / "s");
    const auto table = measured(root);
    TEST_CHECK(table.records[1].totals.files == 1 && table.records[2].totals.files == 1);
    TEST_CHECK(table.records[0].totals.files == 2);
    checkPartition(table);
  }

  // The name that owns a linked file is too small to be one of the kept largest files: its record folds the file into
  // its remainder, the other name still shows no bytes, and the pieces of each record still add up to it.
  void ownerFallsOutOfTheKeptFiles(const fs::path& base) {
    const auto root = base / "kept";
    write(root / "a" / "big", 300);
    write(root / "a" / "mid", 200);
    write(root / "a" / "f", 50);
    link(root / "a" / "f", root / "b" / "g");
    write(root / "b" / "own", 5);
    luciole::MeasureOptions options;
    options.fileCap = 2;
    const auto table = measured(root, options);
    check(root, table, {{"", 555, 4, 555, 4}, {"/a", 550, 3, 550, 3}, {"/b", 55, 2, 5, 1}});
    const auto& a = table.records[1];
    TEST_CHECK(fileOf(a, "f") == nullptr && a.files->size() == 2);
    TEST_CHECK(a.otherFiles.count == 1 && a.otherFiles.totals.apparentBytes == 50 && a.otherFiles.totals.files == 1);
    const auto& b = table.records[2];
    TEST_CHECK(fileOf(b, "g")->repeatedLink && fileOf(b, "g")->apparentBytes == 0);
    TEST_CHECK(b.otherFiles.count == 0);
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("measure-walk-links");
  const auto& base = folder.path();
  withinOneRecord(base);
  acrossSiblingRecords(base);
  acrossDepths(base);
  directBeforeDeeper(base);
  acrossRecordsOfDifferentDepths(base);
  threeNames(base);
  symlinkIsNotAName(base);
  ownerFallsOutOfTheKeptFiles(base);
  return 0;
}
