#include "fs/measure_amend.h"
#include "fs/subtree_measure_walk.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <ranges>
#include <span>
#include <string>
#include <vector>

namespace {
  namespace fs = std::filesystem;
  using luciole::MeasureAmendment;
  using luciole::MeasureOptions;
  using luciole::MeasureRecord;
  using luciole::MeasureTable;

  struct Scratch : luciole::test::TempFolder {
    Scratch() : TempFolder("luciole-amend") {}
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

  // Folder `i` of `count` holds i + 3 files of 100 bytes, so its size is 100 * (i + 3); the root holds a 7 byte file.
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

  std::uint64_t expected(const std::string& name) {
    return 100 * (static_cast<std::uint64_t>(std::stoi(name.substr(1))) + 3);
  }

  // The amendment of every never-entered child of the root, by walking each alone.
  std::vector<MeasureAmendment> amendmentsFor(const fs::path& root, const MeasureTable& table) {
    std::vector<MeasureAmendment> result;
    const auto& top = table.records[0];
    for (auto c = top.firstChild; c < top.firstChild + top.childCount; ++c) {
      if (table.records[c].flags.notEntered) {
        const auto& name = table.records[c].name;
        result.push_back(luciole::amendmentOf(name, measure(root / name)));
      }
    }
    if (top.folded) {
      for (std::size_t i = 0; i < top.folded->entries.size(); ++i) {
        if ((top.folded->entries[i].flags & luciole::FoldedChildren::kNotEntered) != 0) {
          const std::string name(top.folded->nameOf(i));
          result.push_back(luciole::amendmentOf(name, measure(root / name)));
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

  // The budget ends the walk once the root is listed: one child is entered and cut, the others never entered.
  // Which one is entered depends on the order the filesystem lists them, so every check holds for any of them.
  void namedChildren(const fs::path& base) {
    const auto root = tree(base, "named", 6);
    MeasureOptions options;
    options.entryBudget = 7 + 2; // the root's seven entries and two of the entered child's files
    const auto table = measure(root, options);
    TEST_CHECK(table.records[0].flags.truncated);
    const auto amendments = amendmentsFor(root, table);
    TEST_CHECK(amendments.size() == 5);
    const auto amended = luciole::amendedTable(table, amendments);
    TEST_CHECK(amended != nullptr && amended != nullptr && amended->records.size() == table.records.size());
    std::uint64_t sum = 7;
    int cut = 0;
    for (const auto& record : amended->records | std::views::drop(1)) {
      if (record.flags.truncated) {
        ++cut;
        TEST_CHECK(!record.flags.notEntered);           // the entered child stays as the walk left it
        TEST_CHECK(record.totals.apparentBytes == 200); // the two files it counted
        sum += 200;
        continue;
      }
      TEST_CHECK(!record.flags.notEntered && !record.flags.partial);
      TEST_CHECK(record.totals.apparentBytes == expected(record.name));
      TEST_CHECK(record.totals.files == record.totals.apparentBytes / 100);
      sum += record.totals.apparentBytes;
    }
    TEST_CHECK(cut == 1);
    TEST_CHECK(amended->records[0].totals.apparentBytes == sum);
    TEST_CHECK(amended->records[0].flags.truncated);         // the entered child is still a lower bound
    TEST_CHECK(table.records[0].totals.apparentBytes < sum); // the table that was amended is unchanged
    // Amending again, or with a child that is not never-entered, changes nothing.
    TEST_CHECK(luciole::amendedTable(*amended, amendments) == nullptr);
  }

  // With every child but the entered one amended, a root that was cut only by never-entered children is exact.
  void rootBecomesExact(const fs::path& base) {
    const auto root = tree(base, "exact", 3);
    MeasureOptions options;
    options.entryBudget = 4 + 2; // the root's four entries and two files of the entered child
    auto table = measure(root, options);
    // Make the entered child whole by walking it too: nothing below it was cut when it holds one file.
    const auto amendments = amendmentsFor(root, table);
    const auto amended = luciole::amendedTable(table, amendments);
    TEST_CHECK(amended != nullptr);
    const auto& top = amended->records[0];
    const bool anyCut =
        std::ranges::any_of(std::views::iota(top.firstChild, top.firstChild + top.childCount), [&](std::uint32_t c) {
          return amended->records[c].flags.truncated;
        });
    TEST_CHECK(top.flags.truncated == anyCut);
  }

  // Children folded into the root's remainder are amended in their compact list and in the remainder.
  void foldedChildren(const fs::path& base) {
    const auto root = tree(base, "folded", 9);
    MeasureOptions options;
    options.entryBudget = 10 + 2; // the root's ten entries and two files of the entered child
    options.childCap = 3;
    const auto table = measure(root, options);
    const auto& before = table.records[0];
    TEST_CHECK(before.folded != nullptr && before.otherDirectories.count == 6);
    const auto amendments = amendmentsFor(root, table);
    TEST_CHECK(amendments.size() == 8);
    const auto amended = luciole::amendedTable(table, amendments);
    TEST_CHECK(amended != nullptr);
    const auto& top = amended->records[0];
    std::uint64_t foldedSum = 0;
    std::uint64_t sum = 7;
    for (std::size_t i = 0; i < top.folded->entries.size(); ++i) {
      const auto& entry = top.folded->entries[i];
      const std::string name(top.folded->nameOf(i));
      if ((entry.flags & luciole::FoldedChildren::kTruncated) == 0) {
        TEST_CHECK((entry.flags & luciole::FoldedChildren::kNotEntered) == 0);
        TEST_CHECK(entry.apparentBytes == expected(name));
      }
      foldedSum += entry.apparentBytes;
      sum += entry.apparentBytes;
    }
    TEST_CHECK(top.otherDirectories.totals.apparentBytes == foldedSum);
    for (auto c = top.firstChild; c < top.firstChild + top.childCount; ++c) {
      sum += amended->records[c].totals.apparentBytes;
    }
    TEST_CHECK(top.totals.apparentBytes == sum);
    TEST_CHECK(before.folded->entries.size() == top.folded->entries.size()); // the old list is not changed
    TEST_CHECK(before.otherDirectories.totals.apparentBytes < top.otherDirectories.totals.apparentBytes);
  }

  void nothingToAmend(const fs::path& base) {
    const auto root = tree(base, "whole", 3);
    const auto table = measure(root);
    TEST_CHECK(luciole::amendedTable(table, {}) == nullptr);
    const auto stray = luciole::amendmentOf("s000", measure(root / "s000"));
    TEST_CHECK(luciole::amendedTable(table, std::span(&stray, 1)) == nullptr); // entered and whole: not amended
    TEST_CHECK(luciole::amendedTable({}, std::span(&stray, 1)) == nullptr);
    const auto missing = luciole::amendmentOf("gone", measure(base / "nowhere"));
    TEST_CHECK(missing.flags.unreadable && missing.flags.truncated && missing.totals.apparentBytes == 0);
  }

  void link(const fs::path& from, const fs::path& to) {
    fs::create_directories(to.parent_path());
    fs::create_hard_link(from, to);
  }

  // Three folders, each with a 100 byte file of its own and a name of one 300 byte file, in the folder itself or one
  // level down. The walk of the root enters none: the budget ends it first.
  fs::path linked(const fs::path& base, const std::string& name, bool nested, int own = 1) {
    const auto root = base / name;
    writeFile(root / "s0" / (nested ? "in/lnk" : "lnk"), 300);
    for (int i = 0; i < 3; ++i) {
      for (int file = 0; file < own; ++file) {
        writeFile(root / std::format("s{}", i) / std::format("u{}", file), 100);
      }
      if (i > 0) {
        link(root / "s0" / (nested ? "in/lnk" : "lnk"), root / std::format("s{}", i) / (nested ? "in/lnk" : "lnk"));
      }
    }
    return root;
  }

  // A file linked into several folders the walk never entered counts once in the root, as one walk counts it, and
  // each folder shows it: the cells show more than the root, and the owned sums of the cells add up to the root's.
  void linksAcrossNeverEnteredFolders(const fs::path& base) {
    for (const bool nested : {false, true}) {
      const auto root = linked(base, nested ? "nested" : "direct", nested);
      MeasureOptions options;
      options.entryBudget = 3; // the root's three folders
      const auto table = measure(root, options);
      TEST_CHECK(neverEnteredCount(table) == 3);
      const auto amended = luciole::amendedTable(table, amendmentsFor(root, table));
      TEST_CHECK(amended != nullptr);
      const auto& top = amended->records[0];
      TEST_CHECK(top.totals.apparentBytes == 3 * 100 + 300 && top.totals.files == 3 + 1);
      TEST_CHECK(top.owned.apparentBytes == 3 * 100 + 300 && top.owned.files == 3 + 1);
      std::uint64_t cells = 0;
      std::uint64_t files = 0;
      std::uint64_t owned = 0;
      std::uint64_t ownedFiles = 0;
      for (auto c = top.firstChild; c < top.firstChild + top.childCount; ++c) {
        const auto& cell = amended->records[c];
        TEST_CHECK(cell.totals.apparentBytes == 100 + 300 && cell.totals.files == 2);
        cells += cell.totals.apparentBytes;
        files += cell.totals.files;
        owned += cell.owned.apparentBytes;
        ownedFiles += cell.owned.files;
        // The first folder amended owns the file and shows it at full size, the others as a later name.
        const bool first = cell.name == "s0";
        TEST_CHECK(cell.owned.apparentBytes == (first ? 400U : 100U) && cell.owned.files == (first ? 2U : 1U));
        if (!nested) {
          const auto found = std::ranges::find(*cell.files, "lnk", &luciole::MeasureFile::name);
          TEST_CHECK(found != cell.files->end());
          TEST_CHECK(found->repeatedLink == !first && found->apparentBytes == (first ? 300U : 0U));
        }
      }
      TEST_CHECK(cells == 1200 && files == 6);
      TEST_CHECK(owned == 600 && ownedFiles == 4);
      TEST_CHECK(top.flags.truncated == false);
      // The same tree measured in one unbounded walk gives the same root.
      TEST_CHECK(measure(root).records[0].totals.apparentBytes == 600);
    }
  }

  // Four folders, each with a file of its own and a name of one 300 byte file, and the root keeps one of them as a
  // record and folds the other three; none is entered. Amending counts the file once at the root and in the
  // remainder, and each folded folder's entry shows its full size.
  void linksAcrossFoldedFolders(const fs::path& base) {
    const auto root = base / "folded-links";
    writeFile(root / "s0" / "lnk", 300);
    for (int i = 0; i < 4; ++i) {
      writeFile(root / std::format("s{}", i) / "own", 100);
      if (i > 0) {
        link(root / "s0" / "lnk", root / std::format("s{}", i) / "lnk");
      }
    }
    MeasureOptions options;
    options.entryBudget = 4;
    options.childCap = 1;
    const auto table = measure(root, options);
    TEST_CHECK(table.records[0].otherDirectories.count == 3 && neverEnteredCount(table) == 1);
    const auto amended = luciole::amendedTable(table, amendmentsFor(root, table));
    TEST_CHECK(amended != nullptr);
    const auto& top = amended->records[0];
    TEST_CHECK(top.totals.apparentBytes == 700 && top.totals.files == 5);
    TEST_CHECK(top.owned.apparentBytes == 700 && top.owned.files == 5);
    const auto& kept = amended->records[top.firstChild];
    TEST_CHECK(kept.name == "s0" && kept.totals.apparentBytes == 400 && kept.owned.apparentBytes == 400);
    TEST_CHECK(top.otherDirectories.totals.apparentBytes == 300 && top.otherDirectories.totals.files == 3);
    TEST_CHECK(kept.owned.apparentBytes + top.otherDirectories.totals.apparentBytes == top.owned.apparentBytes);
    for (std::size_t i = 0; i < top.folded->entries.size(); ++i) {
      TEST_CHECK(top.folded->entries[i].apparentBytes == 400);
      TEST_CHECK(top.folded->entries[i].ownedBytes == 100 && top.folded->entries[i].ownedFiles == 1); // s0 owns lnk
    }
  }

  bool sameFiles(const MeasureRecord& a, const MeasureRecord& b) {
    if (!a.files || !b.files) {
      return !a.files && !b.files;
    }
    return std::ranges::equal(*a.files, *b.files, [](const auto& x, const auto& y) {
      return x.name == y.name
          && x.apparentBytes == y.apparentBytes
          && x.repeatedLink == y.repeatedLink
          && x.inode == y.inode;
    });
  }

  // Everything the table says that depends on which folder owns a shared file.
  bool sameOwners(const MeasureTable& a, const MeasureTable& b) {
    if (a.records.size() != b.records.size() || (a.hardLinks == nullptr) != (b.hardLinks == nullptr)) {
      return false;
    }
    for (std::size_t i = 0; i < a.records.size(); ++i) {
      const auto &x = a.records[i], &y = b.records[i];
      if (x.name != y.name
          || !(x.owned == y.owned)
          || !(x.totals == y.totals)
          || !sameFiles(x, y)
          || !(x.otherFiles.totals == y.otherFiles.totals)
          || !(x.otherDirectories.totals == y.otherDirectories.totals)
          || (x.folded == nullptr) != (y.folded == nullptr)
          || (x.folded && !(*x.folded == *y.folded))) {
        return false;
      }
    }
    return !a.hardLinks
        || std::ranges::equal(a.hardLinks->entries, b.hardLinks->entries, [](const auto& x, const auto& y) {
             return x.inode == y.inode && x.direct == y.direct && x.apparentBytes == y.apparentBytes;
           });
  }

  // The folders that share a file give the same table whichever amendment arrives first: the owner is the folder with
  // the lowest record, among folded folders the first by name.
  void ownerDoesNotDependOnArrivalOrder(const fs::path& base) {
    const auto direct = linked(base, "order-direct", false);
    MeasureOptions options;
    options.entryBudget = 3;
    const auto table = measure(direct, options);
    const auto inOrder = amendmentsFor(direct, table);
    TEST_CHECK(inOrder.size() == 3);
    const auto reference = luciole::amendedTable(table, inOrder);
    TEST_CHECK(reference != nullptr && reference->records[reference->records[0].firstChild].owned.apparentBytes == 400);
    std::vector<std::vector<std::size_t>> orders = {{2, 1, 0}, {1, 2, 0}, {2, 0, 1}, {1, 0, 2}, {0, 2, 1}};
    for (const auto& order : orders) {
      std::vector<MeasureAmendment> shuffled;
      for (const auto at : order) {
        shuffled.push_back(inOrder[at]);
      }
      const auto amended = luciole::amendedTable(table, shuffled);
      TEST_CHECK(amended != nullptr && sameOwners(*amended, *reference));
    }

    const auto folded = base / "order-folded";
    writeFile(folded / "s0" / "lnk", 300);
    for (int i = 0; i < 4; ++i) {
      writeFile(folded / std::format("s{}", i) / "own", 100);
      if (i > 0) {
        link(folded / "s0" / "lnk", folded / std::format("s{}", i) / "lnk");
      }
    }
    options.entryBudget = 4;
    options.childCap = 1;
    const auto foldedTable = measure(folded, options);
    auto all = amendmentsFor(folded, foldedTable);
    TEST_CHECK(all.size() == 4);
    const auto foldedReference = luciole::amendedTable(foldedTable, all);
    TEST_CHECK(foldedReference != nullptr);
    std::vector<MeasureAmendment> backwards(all.rbegin(), all.rend());
    const auto reversed = luciole::amendedTable(foldedTable, backwards);
    TEST_CHECK(reversed != nullptr && sameOwners(*reversed, *foldedReference));
    std::vector<MeasureAmendment> mixed{all[2], all[0], all[3], all[1]};
    const auto scrambled = luciole::amendedTable(foldedTable, mixed);
    TEST_CHECK(scrambled != nullptr && sameOwners(*scrambled, *foldedReference));
  }

  // One folder the walk entered, whole, and others it never entered all name the file.
  void linkToAnEnteredFolder(const fs::path& base) {
    const auto root = linked(base, "entered", false, 2);
    MeasureOptions options;
    options.entryBudget = 3 + 3; // the root's folders and the three files of the folder entered first
    const auto table = measure(root, options);
    TEST_CHECK(neverEnteredCount(table) == 2);
    const auto amended = luciole::amendedTable(table, amendmentsFor(root, table));
    TEST_CHECK(amended != nullptr);
    const auto& top = amended->records[0];
    TEST_CHECK(top.totals.apparentBytes == 3 * 200 + 300 && top.owned.apparentBytes == 3 * 200 + 300);
    // Every folder shows the file; the one the walk entered keeps it, and the folders amended after it do not own it.
    std::uint64_t owned = 0;
    for (auto c = top.firstChild; c < top.firstChild + top.childCount; ++c) {
      TEST_CHECK(amended->records[c].totals.apparentBytes == 200 + 300);
      owned += amended->records[c].owned.apparentBytes;
    }
    TEST_CHECK(owned == top.owned.apparentBytes);
    TEST_CHECK(!top.flags.truncated);
  }

  // A folder walked alone that has another filesystem below it passes that on to its record and to the root above it.
  void otherFilesystemBelowIsCarried(const fs::path& base) {
    const auto root = tree(base, "mount-below", 6);
    MeasureOptions options;
    options.entryBudget = 7 + 2;
    const auto table = measure(root, options);
    auto amendments = amendmentsFor(root, table);
    TEST_CHECK(amendments.size() == 5 && !table.records[0].flags.otherFilesystemBelow);
    // The amendment of a folder takes the flag from the root of the table that walk made.
    auto marked = measure(root / amendments[0].name);
    marked.records[0].flags.otherFilesystemBelow = true;
    TEST_CHECK(luciole::amendmentOf(amendments[0].name, marked).flags.otherFilesystemBelow);
    TEST_CHECK(!amendments[0].flags.otherFilesystemBelow);
    amendments[0].flags.otherFilesystemBelow = true;
    const auto amended = luciole::amendedTable(table, amendments);
    TEST_CHECK(amended != nullptr && amended->records[0].flags.otherFilesystemBelow);
    const auto& named = std::ranges::find(amended->records, amendments[0].name, &MeasureRecord::name);
    TEST_CHECK(named != amended->records.end() && named->flags.otherFilesystemBelow);
    for (const auto& record : amended->records | std::views::drop(1)) {
      TEST_CHECK(record.flags.otherFilesystemBelow == (record.name == amendments[0].name));
    }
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
    options.entryBudget = 4; // the root's four entries: no child is entered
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
    amendments[1].flags.truncated = true;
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
    options.entryBudget = 4;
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
    amendments.back().flags.truncated = true; // a folded folder cut for another reason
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
    options.entryBudget = 4;
    options.childCap = 1;
    const auto table = measure(root, options);
    auto amendments = amendmentsFor(root, table);
    TEST_CHECK(amendments.size() == 4);
    const std::string folded(table.records[0].folded->nameOf(1));
    for (auto& amendment : amendments) {
      amendment.flags.otherFilesystemBelow = amendment.name == folded;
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
  otherFilesystemBelowIsCarried(scratch.path());
  namedChildren(scratch.path());
  rootBecomesExact(scratch.path());
  foldedChildren(scratch.path());
  nothingToAmend(scratch.path());
  linksAcrossNeverEnteredFolders(scratch.path());
  linksAcrossFoldedFolders(scratch.path());
  linkToAnEnteredFolder(scratch.path());
  ownerDoesNotDependOnArrivalOrder(scratch.path());
  return 0;
}
