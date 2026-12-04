// The kinds of entry below a folder (folders, symlinks, special files, unreadable folders) survive amendment: a table
// the budget cut at the root, with every folder below it never entered and then amended with the walk of that folder
// alone, counts what an unlimited walk of the root counts, whether the folders stayed records or were folded into the
// remainder, and also when a symlink, a fifo and a regular file have names in several of them. Every kept record and
// every folded entry has the kinds of the folder's own walk.
#include "fs/measure_amend.h"
#include "fs/subtree_measure_walk.h"
#include "measure_table_text.h"
#include "temp_folder.h"
#include "test_check.h"

#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <sys/stat.h>
#include <vector>

namespace {
  namespace fs = std::filesystem;
  using luciole::MeasureKinds;
  using luciole::MeasureOptions;
  using luciole::MeasureTable;

  void write(const fs::path& path, std::size_t bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << std::string(bytes, 'x');
    TEST_CHECK(out.good());
  }

  MeasureTable measure(const fs::path& folder, const MeasureOptions& options = {}) {
    return luciole::measureSubtree(luciole::Location::fromPath(folder.native()), options);
  }

  // Five folders of different size, with names of a symlink, a fifo and a regular file spread over them, a folder
  // inside each and a fifo in the root's own folder.
  fs::path tree(const fs::path& base, const std::string& name) {
    const auto root = base / name;
    fs::create_directories(root);
    TEST_CHECK(::mkfifo((root / "rootpipe").c_str(), 0600) == 0);
    for (int i = 0; i < 5; ++i) {
      const auto folder = root / std::format("s{}", i);
      for (int file = 0; file < i + 2; ++file) {
        write(folder / std::format("f{}", file), 100);
      }
      write(folder / "inner" / "deep" / "x", 3);
      fs::create_symlink("f0", folder / "own-link");
    }
    fs::create_symlink("f0", root / "s0" / "shared-link");
    fs::create_hard_link(root / "s0" / "shared-link", root / "s1" / "shared-link");
    fs::create_hard_link(root / "s0" / "shared-link", root / "s4" / "inner" / "shared-link");
    TEST_CHECK(::mkfifo((root / "s2" / "shared-pipe").c_str(), 0600) == 0);
    fs::create_hard_link(root / "s2" / "shared-pipe", root / "s3" / "shared-pipe");
    fs::create_hard_link(root / "s2" / "shared-pipe", root / "s0" / "inner" / "shared-pipe");
    write(root / "s1" / "shared-file", 50);
    fs::create_hard_link(root / "s1" / "shared-file", root / "s3" / "inner" / "deep" / "shared-file");
    return root;
  }

  // The amendment of every never-entered child of the root, kept as a record or named in the folded list.
  std::vector<luciole::MeasureAmendment> amendmentsFor(const fs::path& root, const MeasureTable& table) {
    std::vector<luciole::MeasureAmendment> result;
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

  // Every record has the kinds of its own folder's walk.
  void checkRecords(const fs::path& root, const MeasureTable& table) {
    for (std::uint32_t i = 0; i < table.records.size(); ++i) {
      const auto path = luciole::test::measurePathOf(table, i);
      const auto own = measure(root / fs::path(path).relative_path());
      TEST_CHECK(table.records[i].kinds == own.records[0].kinds);
    }
  }

  // Every folded entry has the kinds and the file count of its folder's own walk.
  void checkFolded(const fs::path& root, const MeasureTable& table, std::size_t expectedEntries) {
    const auto& folded = table.records[0].folded;
    TEST_CHECK(folded != nullptr && folded->entries.size() == expectedEntries);
    for (std::size_t i = 0; i < folded->entries.size(); ++i) {
      const auto own = measure(root / std::string(folded->nameOf(i))).records[0];
      TEST_CHECK(folded->entries[i].kinds == own.kinds);
      TEST_CHECK(folded->entries[i].files == own.totals.files);
    }
  }

  void amendAll(const fs::path& root, std::uint32_t childCap, std::size_t folded) {
    const auto whole = measure(root);
    MeasureOptions options;
    options.entryBudget = 0; // the root's own entries are listed, everything below them is never entered
    options.childCap = childCap;
    const auto cut = measure(root, options);
    TEST_CHECK(cut.records[0].flags.truncated);
    const auto amendments = amendmentsFor(root, cut);
    TEST_CHECK(amendments.size() == 5);
    const auto amended = luciole::amendedTable(cut, amendments);
    TEST_CHECK(amended != nullptr);
    TEST_CHECK(!amended->records[0].flags.truncated);
    TEST_CHECK(amended->records[0].kinds == whole.records[0].kinds);
    TEST_CHECK(amended->records[0].totals == whole.records[0].totals);
    // the root's `files` less its links and special files are its regular files
    const auto& kinds = amended->records[0].kinds;
    TEST_CHECK(kinds.links == 5 + 1 && kinds.special == 2); // an own link in each folder, one shared; the pipes
    checkRecords(root, *amended);
    if (folded > 0) {
      checkFolded(root, *amended, folded);
    }
  }

  void foldedWhole(const fs::path& root) {
    MeasureOptions options;
    options.childCap = 2;
    const auto table = measure(root, options);
    checkFolded(root, table, 3);
    checkRecords(root, table);
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("measure-kinds-amend");
  const auto root = tree(folder.path(), "mixed");
  amendAll(root, 512, 0); // every folder stays a record
  amendAll(root, 2, 3);   // two stay records, three are folded
  amendAll(root, 0, 5);   // every folder is folded
  foldedWhole(root);
  return 0;
}
