// Each record and each folded entry says how much of its size is files with several names: the size minus that part
// is the files with one name below the folder, counted independently here by lstat.
#include "fs/measure_amend.h"
#include "fs/subtree_measure_walk.h"
#include "measure_table_text.h"
#include "measure_walk_held_support.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <format>
#include <set>
#include <string>
#include <sys/stat.h>
#include <vector>

namespace {
  namespace fs = std::filesystem;
  using luciole::MeasureTable;
  using luciole::test::held::child;
  using luciole::test::held::put;

  struct Scratch : luciole::test::TempFolder {
    Scratch() : TempFolder("luciole-measure-linked") {}
  };

  struct Parts {
    std::uint64_t singleBytes = 0;
    std::uint64_t singleFiles = 0;
    std::uint64_t linkedBytes = 0;
    std::uint64_t linkedAllocated = 0;
    std::uint64_t linkedFiles = 0;
  };

  // The files below `folder` with one name and the ones with several, each of those once.
  Parts partsOf(const fs::path& folder) {
    Parts parts;
    std::set<std::uint64_t> seen;
    for (const auto& entry : fs::recursive_directory_iterator(folder)) {
      struct stat info{};
      TEST_CHECK(::lstat(entry.path().c_str(), &info) == 0);
      if (S_ISDIR(info.st_mode)) {
        continue;
      }
      if (info.st_nlink == 1) {
        parts.singleBytes += static_cast<std::uint64_t>(info.st_size);
        ++parts.singleFiles;
      } else if (seen.insert(info.st_ino).second) {
        parts.linkedBytes += static_cast<std::uint64_t>(info.st_size);
        parts.linkedAllocated += static_cast<std::uint64_t>(info.st_blocks) * 512;
        ++parts.linkedFiles;
      }
    }
    return parts;
  }

  // Folders a, b and c: a and b share a file with the root and with each other and hold a pair of names each; c has
  // six folders, of which two small ones share a file.
  fs::path build(const fs::path& base) {
    const auto root = base / "tree";
    put(root / "rf", 10);
    put(root / "a" / "shared", 300);
    put(root / "a" / "a0", 11);
    put(root / "a" / "pair", 500);
    put(root / "a" / "deep" / "d", 5);
    fs::create_hard_link(root / "a" / "pair", root / "a" / "deep" / "pair2");
    put(root / "b" / "b0", 12);
    put(root / "b" / "b1", 13);
    put(root / "b" / "deep2" / "e", 7);
    fs::create_hard_link(root / "a" / "shared", root / "b" / "shared");
    fs::create_hard_link(root / "a" / "shared", root / "rl");
    for (int i = 0; i < 6; ++i) {
      put(root / "c" / std::format("c{}", i) / "x", static_cast<std::size_t>(20 + i));
    }
    put(root / "c" / "c1" / "big", 400);
    put(root / "c" / "c4" / "big", 400);
    put(root / "c" / "c0" / "lnk", 40);
    fs::create_hard_link(root / "c" / "c0" / "lnk", root / "c" / "c2" / "lnk");
    return root;
  }

  void recordsSayTheirLinkedPart(const fs::path& root) {
    luciole::MeasureOptions options;
    options.childCap = 3;
    const auto table = luciole::measureSubtree(luciole::Location::fromPath(root.native()), options);
    TEST_CHECK(!table.error && !table.truncated);
    bool sawLinked = false;
    for (std::uint32_t i = 0; i < table.records.size(); ++i) {
      const auto& record = table.records[i];
      const auto parts = partsOf(root / luciole::test::measurePathOf(table, i).substr(i == 0 ? 0 : 1));
      TEST_CHECK(record.totals.apparentBytes - record.linked.apparentBytes == parts.singleBytes);
      TEST_CHECK(record.totals.files - record.linked.files == parts.singleFiles);
      TEST_CHECK(record.linked.apparentBytes == parts.linkedBytes && record.linked.files == parts.linkedFiles);
      TEST_CHECK(record.linked.allocatedBytes == parts.linkedAllocated);
      sawLinked = sawLinked || parts.linkedFiles > 0;
    }
    TEST_CHECK(sawLinked);
    const auto* c = child(table, "c");
    TEST_CHECK(c != nullptr && c->folded != nullptr && c->folded->entries.size() == 3);
    bool foldedLinked = false;
    for (std::size_t i = 0; i < c->folded->entries.size(); ++i) {
      const auto& entry = c->folded->entries[i];
      const auto parts = partsOf(root / "c" / std::string(c->folded->nameOf(i)));
      TEST_CHECK(entry.apparentBytes - entry.singleBytes == parts.linkedBytes);
      TEST_CHECK(entry.singleBytes == parts.singleBytes && entry.singleFiles == parts.singleFiles);
      foldedLinked = foldedLinked || parts.linkedFiles > 0;
    }
    TEST_CHECK(foldedLinked);
  }

  // A walk the budget ended: a folder it held has no linked part, and the record's size is all single names.
  void heldRecordsHaveNone(const fs::path& root) {
    bool held = false;
    for (std::uint64_t budget = 0; budget < 60; ++budget) {
      luciole::MeasureOptions options;
      options.entryBudget = budget;
      const auto table = luciole::measureSubtree(luciole::Location::fromPath(root.native()), options);
      for (const auto& record : table.records) {
        if (record.flags.notEntered) {
          held = true;
          TEST_CHECK(record.linked.apparentBytes == 0 && record.linked.files == 0);
          TEST_CHECK(record.linked.allocatedBytes == 0);
        }
      }
    }
    TEST_CHECK(held);
  }

  // The folders amended into a walk the budget cut say their own linked part, and the root's follows from them.
  void amendedRecordsCarryTheirs(const fs::path& root) {
    bool amendedWithLinks = false;
    for (std::uint64_t budget = 0; budget < 60; ++budget) {
      luciole::MeasureOptions options;
      options.entryBudget = budget;
      const auto table = luciole::measureSubtree(luciole::Location::fromPath(root.native()), options);
      std::vector<luciole::MeasureAmendment> amendments;
      const auto& top = table.records[0];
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
      const auto amended = luciole::amendedTable(table, amendments);
      if (!amended) {
        continue;
      }
      const auto& after = amended->records[0];
      const auto whole = partsOf(root);
      TEST_CHECK(after.totals.apparentBytes - after.linked.apparentBytes == whole.singleBytes);
      TEST_CHECK(after.totals.files - after.linked.files == whole.singleFiles);
      TEST_CHECK(after.linked.apparentBytes == whole.linkedBytes && after.linked.files == whole.linkedFiles);
      TEST_CHECK(after.linked.allocatedBytes == whole.linkedAllocated);
      for (const auto& amendment : amendments) {
        const auto* record = child(*amended, amendment.name);
        TEST_CHECK(record != nullptr);
        const auto parts = partsOf(root / amendment.name);
        TEST_CHECK(record->linked.apparentBytes == parts.linkedBytes && record->linked.files == parts.linkedFiles);
        TEST_CHECK(record->totals.apparentBytes - record->linked.apparentBytes == parts.singleBytes);
        amendedWithLinks = amendedWithLinks || parts.linkedFiles > 0;
      }
    }
    TEST_CHECK(amendedWithLinks);
  }

  // A held folder folded into the remainder, amended, gives a folded entry that says its single part.
  void foldedEntriesCarryTheirs(const fs::path& base) {
    const auto root = base / "folded";
    for (int i = 0; i < 6; ++i) {
      put(root / std::format("s{}", i) / "own", static_cast<std::size_t>(100 + i));
      put(root / std::format("s{}", i) / "own2", 50);
    }
    fs::create_hard_link(root / "s0" / "own", root / "s1" / "twin");
    bool amendedLinked = false;
    for (std::uint64_t budget = 0; budget < 60; ++budget) {
      luciole::MeasureOptions options;
      options.childCap = 2;
      options.entryBudget = budget;
      const auto table = luciole::measureSubtree(luciole::Location::fromPath(root.native()), options);
      const auto& top = table.records[0];
      if (top.folded == nullptr) {
        continue;
      }
      std::vector<luciole::MeasureAmendment> amendments;
      std::vector<std::string> names;
      for (std::size_t i = 0; i < top.folded->entries.size(); ++i) {
        if ((top.folded->entries[i].flags & luciole::FoldedChildren::kNotEntered) != 0) {
          names.emplace_back(top.folded->nameOf(i));
        }
      }
      for (auto c = top.firstChild; c < top.firstChild + top.childCount; ++c) {
        if (table.records[c].flags.notEntered) {
          names.push_back(table.records[c].name);
        }
      }
      amendments.reserve(names.size());
      for (const auto& name : names) {
        amendments.push_back(
            luciole::test::amendment(
                name, luciole::measureSubtree(luciole::Location::fromPath((root / name).native()), {})
            )
        );
      }
      const auto amended = luciole::amendedTable(table, amendments);
      if (!amended || amended->records[0].folded == nullptr) {
        continue;
      }
      const auto& list = *amended->records[0].folded;
      for (std::size_t i = 0; i < list.entries.size(); ++i) {
        const std::string name(list.nameOf(i));
        if (std::ranges::find(names, name) == names.end()) {
          continue;
        }
        const auto parts = partsOf(root / name);
        TEST_CHECK(
            list.entries[i].singleBytes == parts.singleBytes && list.entries[i].singleFiles == parts.singleFiles
        );
        amendedLinked = amendedLinked || parts.linkedFiles > 0;
      }
      const auto& after = amended->records[0];
      if (!after.flags.truncated) {
        const auto whole = partsOf(root);
        TEST_CHECK(after.totals.apparentBytes - after.linked.apparentBytes == whole.singleBytes);
        TEST_CHECK(after.linked.apparentBytes == whole.linkedBytes && after.linked.files == whole.linkedFiles);
      }
    }
    TEST_CHECK(amendedLinked); // a folded folder with files of several names was amended
  }
} // namespace

int main() {
  const Scratch scratch;
  const auto root = build(scratch.path());
  recordsSayTheirLinkedPart(root);
  heldRecordsHaveNone(root);
  amendedRecordsCarryTheirs(root);
  foldedEntriesCarryTheirs(scratch.path());
  return 0;
}
