// A folder on another filesystem, among the folders of a walk that the limit stopped, is not a cut of the folder above
// it once every folder never entered is filled in; a folder cut for another reason still is. The folders folded into
// the remainder keep the mark for another filesystem inside them.
#include "fs/measure_amend.h"
#include "fs/subtree_measure_walk.h"
#include "measure_table_text.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace {
  namespace fs = std::filesystem;
  using luciole::MeasureAmendment;
  using luciole::MeasureOptions;
  using luciole::MeasureTable;

  struct Scratch : luciole::test::TempFolder {
    Scratch() : TempFolder("luciole-amend-mount") {}
  };

  void writeFile(const fs::path& path, std::size_t bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << std::string(bytes, 'x');
    TEST_CHECK(out.good());
  }

  MeasureTable measure(const fs::path& folder, const MeasureOptions& options = {}) {
    return luciole::measureSubtree(luciole::Location::fromPath(folder.native()), options);
  }

  // Folder `i` of `count` holds i + 3 files of 100 bytes; the root holds a 7 byte file.
  fs::path tree(const fs::path& base, const std::string& name, int count) {
    const auto root = base / name;
    writeFile(root / "top", 7);
    for (int i = 0; i < count; ++i) {
      for (int file = 0; file < i + 3; ++file) {
        writeFile(root / std::format("s{:03}", i) / std::format("f{}", file), 100);
      }
    }
    return root;
  }

  // The amendment of every never-entered child of the root, by walking each alone.
  std::vector<MeasureAmendment> amendmentsFor(const fs::path& root, const MeasureTable& table) {
    std::vector<MeasureAmendment> result;
    const auto& top = table.records[0];
    for (auto c = top.firstChild; c < top.firstChild + top.childCount; ++c) {
      if (table.records[c].flags.notEntered) {
        const auto& name = table.records[c].name;
        result.push_back(luciole::test::amendment(name, measure(root / name)));
      }
    }
    if (top.folded) {
      for (std::size_t i = 0; i < top.folded->entries.size(); ++i) {
        if ((top.folded->entries[i].flags & luciole::FoldedChildren::kNotEntered) != 0) {
          const std::string name(top.folded->nameOf(i));
          result.push_back(luciole::test::amendment(name, measure(root / name)));
        }
      }
    }
    return result;
  }

  int neverEnteredCount(const MeasureTable& table) {
    int count = 0;
    const auto& top = table.records[0];
    for (auto c = top.firstChild; c < top.firstChild + top.childCount; ++c) {
      count += table.records[c].flags.notEntered ? 1 : 0;
    }
    return count;
  }

  // Turns the never-entered child `name` of the root into what a walk makes of a mount point: listed, not entered,
  // marked, a lower bound by construction.
  void makeMount(MeasureTable& table, const std::string& name) {
    auto& top = table.records[0];
    for (auto c = top.firstChild; c < top.firstChild + top.childCount; ++c) {
      auto& record = table.records[c];
      if (record.name == name) {
        record.flags.notEntered = false;
        record.flags.otherFilesystem = true;
        record.flags.truncated = true;
      }
    }
    top.flags.otherFilesystemBelow = true;
  }

  // A mount point among the root's children does not make the root a lower bound once every folder the walk never
  // entered is filled in; a folder cut for another reason still does.
  void mountChildKeepsTheRootExact(const fs::path& base) {
    const auto root = tree(base, "mount-kept", 3);
    MeasureOptions options;
    options.entryBudget = 0; // nothing below the root's four entries
    auto table = measure(root, options);
    TEST_CHECK(neverEnteredCount(table) == 3 && table.records[0].flags.truncated);
    makeMount(table, "s001");
    auto amendments = amendmentsFor(root, table);
    TEST_CHECK(amendments.size() == 2);
    const auto amended = luciole::amendedTable(table, amendments);
    TEST_CHECK(amended != nullptr);
    TEST_CHECK(!amended->records[0].flags.truncated && amended->records[0].flags.otherFilesystemBelow);
    TEST_CHECK(std::ranges::count_if(amended->records, [](const auto& r) { return r.flags.truncated; }) == 1);
    // One of the amended folders was cut itself: that still counts.
    luciole::test::changeRootFlags(amendments[1], [](auto& flags) { flags.truncated = true; });
    const auto cut = luciole::amendedTable(table, amendments);
    TEST_CHECK(cut != nullptr && cut->records[0].flags.truncated);
  }

  // The same for a mount point folded into the remainder.
  void mountChildFoldedKeepsTheRootExact(const fs::path& base) {
    const auto root = base / "mount-folded";
    for (int i = 0; i < 4; ++i) {
      writeFile(root / std::format("s{}", i) / "own", 100);
    }
    MeasureOptions options;
    options.entryBudget = 0; // nothing below the root's four folders
    options.childCap = 1;
    auto table = measure(root, options);
    TEST_CHECK(table.records[0].folded != nullptr && table.records[0].folded->entries.size() == 3);
    auto list = std::make_shared<luciole::FoldedChildren>(*table.records[0].folded);
    using F = luciole::FoldedChildren;
    list->entries[1].flags = F::kTruncated | F::kOtherFilesystem; // listed, never entered, on another filesystem
    table.records[0].folded = list;
    table.records[0].flags.otherFilesystemBelow = true;
    auto amendments = amendmentsFor(root, table);
    TEST_CHECK(amendments.size() == 3);
    const auto amended = luciole::amendedTable(table, amendments);
    TEST_CHECK(amended != nullptr);
    TEST_CHECK(!amended->records[0].flags.truncated && amended->records[0].flags.otherFilesystemBelow);
    luciole::test::changeRootFlags(amendments.back(), [](auto& flags) {
      flags.truncated = true;
    }); // a folded folder cut for another reason
    const auto cut = luciole::amendedTable(table, amendments);
    TEST_CHECK(cut != nullptr && cut->records[0].flags.truncated);
  }

  // A folded folder with another filesystem below it keeps the mark in its entry, from the walk and from an amendment.
  void foldedMarkFollowsTheFolder(const fs::path& base) {
    using F = luciole::FoldedChildren;
    luciole::MeasureFlags flags;
    TEST_CHECK((luciole::foldedFlagsOf(flags) & F::kOtherFilesystemBelow) == 0);
    flags.otherFilesystemBelow = true;
    TEST_CHECK((luciole::foldedFlagsOf(flags) & F::kOtherFilesystemBelow) != 0);
    TEST_CHECK(!F::cut(F::kOtherFilesystemBelow)); // the mark cuts nothing
    const auto root = base / "mark-folded";
    for (int i = 0; i < 4; ++i) {
      writeFile(root / std::format("s{}", i) / "own", 100);
    }
    MeasureOptions options;
    options.entryBudget = 0; // nothing below the root's four folders
    options.childCap = 1;
    const auto table = measure(root, options);
    auto amendments = amendmentsFor(root, table);
    TEST_CHECK(amendments.size() == 4);
    const std::string folded(table.records[0].folded->nameOf(1));
    for (auto& amendment : amendments) {
      luciole::test::changeRootFlags(amendment, [&](auto& flags) {
        flags.otherFilesystemBelow = amendment.name == folded;
      });
    }
    const auto amended = luciole::amendedTable(table, amendments);
    TEST_CHECK(amended != nullptr && amended->records[0].flags.otherFilesystemBelow);
    const auto& list = *amended->records[0].folded;
    for (std::size_t i = 0; i < list.entries.size(); ++i) {
      TEST_CHECK(((list.entries[i].flags & F::kOtherFilesystemBelow) != 0) == (list.nameOf(i) == folded));
    }
  }
} // namespace

int main() {
  const Scratch scratch;
  foldedMarkFollowsTheFolder(scratch.path());
  mountChildKeepsTheRootExact(scratch.path());
  mountChildFoldedKeepsTheRootExact(scratch.path());
  return 0;
}
