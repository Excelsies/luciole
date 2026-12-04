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
#include <print>
#include <string>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>
#include <vector>

namespace {
  constexpr int kSkipExitCode = 77;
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
      // A folder that cannot be opened has no table of its own: it counts itself as unreadable and nothing else.
      const MeasureKinds want = own.records.empty() ? MeasureKinds{.unreadable = 1} : own.records[0].kinds;
      TEST_CHECK(table.records[i].kinds == want);
    }
  }

  // Every folded entry has the kinds, the file count and the modification time of its folder's own walk.
  void checkFolded(const fs::path& root, const MeasureTable& table, std::size_t expectedEntries) {
    const auto& folded = table.records[0].folded;
    TEST_CHECK(folded != nullptr && folded->entries.size() == expectedEntries);
    for (std::size_t i = 0; i < folded->entries.size(); ++i) {
      const auto own = measure(root / std::string(folded->nameOf(i))).records[0];
      TEST_CHECK(folded->entries[i].kinds == own.kinds);
      TEST_CHECK(folded->entries[i].files == own.totals.files);
      TEST_CHECK(folded->entries[i].modifiedSeconds == own.stamp.modifiedSeconds);
      TEST_CHECK(folded->entries[i].modifiedNanoseconds == own.stamp.modifiedNanoseconds);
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

  // Held records that kept some of one kind: the walk entered and cut them.
  bool keepsPartial(const MeasureTable& cut, std::uint64_t MeasureKinds::* kind) {
    const auto& top = cut.records[0];
    for (auto c = top.firstChild; c < top.firstChild + top.childCount; ++c) {
      if (cut.records[c].flags.notEntered && cut.records[c].kinds.*kind > 0) {
        return true;
      }
    }
    return false;
  }

  // Amends every held folder of `cut`, checks the root against an unlimited walk and that a second call with the same
  // amendments changes nothing.
  void amendAndCheck(const fs::path& root, const MeasureTable& cut, const MeasureKinds& whole) {
    const auto amendments = amendmentsFor(root, cut);
    const auto amended = luciole::amendedTable(cut, amendments);
    TEST_CHECK(amended != nullptr);
    TEST_CHECK(amended->records[0].kinds == whole);
    TEST_CHECK(luciole::amendedTable(*amended, amendments) == nullptr);
    checkRecords(root, *amended);
  }

  // Four folders, each with a folder, a symlink and a fifo of its own before files that a small budget cuts.
  fs::path partialTree(const fs::path& base) {
    const auto root = base / "partial";
    for (int i = 0; i < 4; ++i) {
      const auto folder = root / std::format("p{}", i);
      write(folder / "in" / "x", 3);
      fs::create_symlink("x", folder / "ln");
      TEST_CHECK(::mkfifo((folder / "pipe").c_str(), 0600) == 0);
      for (int f = 0; f < 4; ++f) {
        write(folder / std::format("f{}", f), 2);
      }
    }
    return root;
  }

  // A budget that enters and cuts a folder leaves its held record with the kinds counted so far; the amendment takes
  // those out and puts the folder's own back. Each kind is kept in part by some budget.
  void partialHeldKinds(const fs::path& base) {
    const auto root = partialTree(base);
    const auto whole = measure(root).records[0].kinds;
    for (const auto kind : {&MeasureKinds::folders, &MeasureKinds::links, &MeasureKinds::special}) {
      int reached = 0;
      for (std::uint64_t budget = 1; budget <= 14; ++budget) {
        MeasureOptions options;
        options.entryBudget = budget;
        const auto cut = measure(root, options);
        if (keepsPartial(cut, kind)) {
          ++reached;
          amendAndCheck(root, cut, whole);
        }
      }
      TEST_CHECK(reached > 0);
    }
  }

  // A symlink with a name in the root's own folder and another in a held folder counts once in the root.
  void linkSharedWithRootEntry(const fs::path& base) {
    const auto root = base / "root-link";
    write(root / "t", 4);
    fs::create_symlink("t", root / "rootlink");
    write(root / "h0" / "f", 3);
    fs::create_hard_link(root / "rootlink", root / "h0" / "again");
    write(root / "h1" / "f", 3);
    const auto whole = measure(root).records[0].kinds;
    TEST_CHECK(whole.links == 1 && whole.folders == 2);
    MeasureOptions options;
    options.entryBudget = 0;
    const auto cut = measure(root, options);
    TEST_CHECK(cut.records[0].kinds.links == 1);
    amendAndCheck(root, cut, whole);
  }

  // A symlink and a fifo with names in a finished folder and in a held one count once each.
  void linksBetweenFinishedAndHeld(const fs::path& base) {
    const auto root = base / "finished-held";
    for (const char* folder : {"a", "b"}) {
      write(root / folder / "f", 2);
    }
    fs::create_symlink("f", root / "a" / "ln");
    fs::create_hard_link(root / "a" / "ln", root / "b" / "ln");
    TEST_CHECK(::mkfifo((root / "a" / "pipe").c_str(), 0600) == 0);
    fs::create_hard_link(root / "a" / "pipe", root / "b" / "pipe");
    write(root / "c" / "f", 2);
    const auto whole = measure(root).records[0].kinds;
    TEST_CHECK(whole.links == 1 && whole.special == 1);
    int reached = 0;
    for (std::uint64_t budget = 1; budget <= 10; ++budget) {
      MeasureOptions options;
      options.entryBudget = budget;
      const auto cut = measure(root, options);
      const auto& top = cut.records[0];
      int finished = 0;
      int held = 0;
      for (auto c = top.firstChild; c < top.firstChild + top.childCount; ++c) {
        const auto& record = cut.records[c];
        const bool shares = record.name != "c";
        finished += shares && !record.flags.notEntered && !record.flags.truncated ? 1 : 0;
        held += shares && record.flags.notEntered ? 1 : 0;
      }
      if (finished == 1 && held == 1) {
        ++reached;
        amendAndCheck(root, cut, whole);
      }
    }
    TEST_CHECK(reached > 0);
  }

  // Puts a folder's mode back when it goes out of scope, so a failed check leaves nothing a cleanup cannot remove.
  struct Unlocked {
    fs::path folder;
    ~Unlocked() {
      std::error_code ignored;
      fs::permissions(folder, fs::perms::owner_all, ignored);
    }
  };

  // A held folder that cannot be read is unreadable, and the root counts it once. False where mode 000 does not stop
  // the reader.
  bool unreadableHeldFolder(const fs::path& base) {
    if (::geteuid() == 0) {
      std::println("unreadable held folder: skipped, mode 000 does not stop the superuser");
      return false;
    }
    const auto root = base / "locked-held";
    write(root / "open" / "f", 3);
    write(root / "locked" / "inside" / "g", 3);
    const Unlocked guard{root / "locked"};
    fs::permissions(root / "locked", fs::perms::none);
    const auto whole = measure(root).records[0].kinds;
    TEST_CHECK(whole.unreadable == 1 && whole.folders == 2);
    MeasureOptions options;
    options.entryBudget = 0;
    const auto cut = measure(root, options);
    const auto amendments = amendmentsFor(root, cut);
    const auto amended = luciole::amendedTable(cut, amendments);
    TEST_CHECK(amended != nullptr && amended->records[0].kinds == whole);
    TEST_CHECK(luciole::amendedTable(*amended, amendments) == nullptr);
    // A held folder cut after an unreadable folder in it keeps that count, which the amendment replaces.
    const auto cutRoot = base / "locked-cut";
    for (int f = 0; f < 4; ++f) {
      write(cutRoot / "h" / "b" / std::format("f{}", f), 2);
    }
    write(cutRoot / "h" / "a-locked" / "x", 3);
    write(cutRoot / "open" / "f", 2);
    const Unlocked inner{cutRoot / "h" / "a-locked"};
    fs::permissions(cutRoot / "h" / "a-locked", fs::perms::none);
    const auto wholeCut = measure(cutRoot).records[0].kinds;
    TEST_CHECK(wholeCut.unreadable == 1);
    int reached = 0;
    for (std::uint64_t budget = 1; budget <= 8; ++budget) {
      MeasureOptions options;
      options.entryBudget = budget;
      const auto cut = measure(cutRoot, options);
      if (keepsPartial(cut, &MeasureKinds::unreadable)) {
        ++reached;
        amendAndCheck(cutRoot, cut, wholeCut);
      }
    }
    TEST_CHECK(reached > 0);
    return true;
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("measure-kinds-amend");
  const auto root = tree(folder.path(), "mixed");
  amendAll(root, 512, 0); // every folder stays a record
  amendAll(root, 2, 3);   // two stay records, three are folded
  amendAll(root, 0, 5);   // every folder is folded
  foldedWhole(root);
  partialHeldKinds(folder.path());
  linkSharedWithRootEntry(folder.path());
  linksBetweenFinishedAndHeld(folder.path());
  return unreadableHeldFolder(folder.path()) ? 0 : kSkipExitCode;
}
