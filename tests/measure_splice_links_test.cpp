// A folder the pass measured alone gets its records even when it holds a file with several names that the table counted
// elsewhere, and the file is owned once: at every record the pieces add up to what the record owns, and the table
// equals a walk without a limit.
#include "fs/measure_amend.h"
#include "fs/subtree_measure_walk.h"
#include "measure_table_check.h"
#include "measure_table_text.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace {
  namespace fs = std::filesystem;
  using luciole::MeasureOptions;
  using luciole::MeasureTable;
  using luciole::test::checkInvariants;
  using luciole::test::checkOwned;

  struct Scratch : luciole::test::TempFolder {
    Scratch() : TempFolder("luciole-splice-links") {}
  };

  void writeFile(const fs::path& path, std::size_t bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << std::string(bytes, 'x');
    TEST_CHECK(out.good());
  }

  void link(const fs::path& from, const fs::path& to) {
    fs::create_directories(to.parent_path());
    fs::create_hard_link(from, to);
  }

  MeasureTable measure(const fs::path& folder, const MeasureOptions& options = {}) {
    return luciole::measureSubtree(luciole::Location::fromPath(folder.native()), options);
  }

  // Four top folders with two folders of two folders each, a folder past the detail depth in each of those, and files
  // everywhere; files with several names between them, inside one folder as well.
  fs::path tree(const fs::path& base, const std::string& name) {
    const auto root = base / name;
    writeFile(root / "R", 900);
    for (int t = 0; t < 4; ++t) {
      const auto top = root / std::format("t{}", t);
      writeFile(top / "own", 10 * static_cast<std::size_t>(t + 1));
      for (const auto* a : {"a", "b"}) {
        writeFile(top / a / "own", 100 + static_cast<std::size_t>(t));
        for (const auto* x : {"x", "y"}) {
          writeFile(top / a / x / "own", 1000 + static_cast<std::size_t>(t));
          writeFile(top / a / x / "d" / "own", 50);
        }
      }
    }
    writeFile(root / "t0" / "a" / "x" / "F", 7000);
    link(root / "t0" / "a" / "x" / "F", root / "t1" / "b" / "y" / "F"); // held folders at different places
    writeFile(root / "t0" / "a" / "G", 6000);
    link(root / "t0" / "a" / "G", root / "t2" / "a" / "G");
    writeFile(root / "t1" / "P", 5000);
    link(root / "t1" / "P", root / "t3" / "P"); // the folders' own entries
    link(root / "R", root / "t2" / "R");        // a file of the root
    writeFile(root / "t0" / "b" / "x" / "H", 4000);
    link(root / "t0" / "b" / "x" / "H", root / "t0" / "a" / "y" / "H"); // inside one folder
    writeFile(root / "t1" / "b" / "y" / "d" / "Z", 3000);
    link(root / "t1" / "b" / "y" / "d" / "Z", root / "t3" / "a" / "x" / "Z"); // one name past the detail depth
    writeFile(root / "t0" / "T", 2000);
    link(root / "t0" / "T", root / "t2" / "b" / "T");
    link(root / "t0" / "T", root / "t3" / "a" / "T"); // three names
    return root;
  }

  std::vector<std::string> heldNames(const MeasureTable& table) {
    std::vector<std::string> names;
    const auto& top = table.records[0];
    for (auto c = top.firstChild; c < top.firstChild + top.childCount; ++c) {
      if (table.records[c].flags.notEntered) {
        names.push_back(table.records[c].name);
      }
    }
    if (top.folded) {
      for (std::size_t i = 0; i < top.folded->entries.size(); ++i) {
        if ((top.folded->entries[i].flags & luciole::FoldedChildren::kNotEntered) != 0) {
          names.emplace_back(top.folded->nameOf(i));
        }
      }
    }
    return names;
  }

  std::vector<luciole::MeasureAmendment>
  amendmentsFor(const fs::path& root, const std::vector<std::string>& names, const MeasureOptions& options) {
    std::vector<luciole::MeasureAmendment> result;
    for (const auto& name : names) {
      result.push_back(luciole::test::amendment(name, measure(root / name, options)));
    }
    return result;
  }

  // What the table says of each record by path, leaving out what depends on which name owns a file with several names.
  std::map<std::string, std::string> recordsByPath(const MeasureTable& table, bool withOwners) {
    std::map<std::string, std::string> found;
    for (std::uint32_t i = 0; i < table.records.size(); ++i) {
      const auto& record = table.records[i];
      std::string files;
      for (const auto& file : record.files ? *record.files : std::vector<luciole::MeasureFile>{}) {
        files += std::format(" [{} {} {} {}", file.name, file.modified, file.symlink, file.inode != 0);
        files +=
            withOwners ? std::format(" {} {} {}]", file.apparentBytes, file.allocatedBytes, file.repeatedLink) : "]";
      }
      std::ranges::sort(files);
      found[luciole::test::measurePathOf(table, i)] = std::format(
          "depth {} children {} | {} | {} | linked {} {} {} | stamp {} {} | files{} | other files {} | other dirs {}"
          " | {}{}",
          record.depth, record.childCount, luciole::test::measureTotalsText(record.totals),
          luciole::test::measureFlagsText(record.flags), record.linked.apparentBytes, record.linked.allocatedBytes,
          record.linked.files, record.stamp.inode, record.stamp.modifiedSeconds, files, record.otherFiles.count,
          record.otherDirectories.count, luciole::test::measureFoldedText(record),
          withOwners ? std::format(" | owned {} {}", record.owned.apparentBytes, record.owned.files) : ""
      );
    }
    return found;
  }

  struct Seen {
    int amended = 0;
    int ownerDiffers = 0; // tables where some record owns another file than in the walk without a limit
  };

  // The held folders amended in `calls` calls, in `order`, give the walk's table: the root exactly, every record but
  // for its owners, and the pieces of every record adding up.
  void amendedLikeTheWalk(
      const fs::path& root, const MeasureOptions& options, const MeasureTable& full, std::uint64_t budget,
      std::size_t calls, bool backwards, Seen& seen
  ) {
    auto limited = options;
    limited.entryBudget = budget;
    const auto cut = measure(root, limited);
    auto held = heldNames(cut);
    if (held.empty() || cut.records[0].flags.entriesCut) {
      return;
    }
    if (backwards) {
      std::ranges::reverse(held);
    }
    std::shared_ptr<const MeasureTable> table = std::make_shared<MeasureTable>(cut);
    const auto per = (held.size() + calls - 1) / calls;
    for (std::size_t from = 0; from < held.size(); from += per) {
      const std::vector<std::string> names(held.begin() + from, held.begin() + std::min(held.size(), from + per));
      table = luciole::amendedTable(*table, amendmentsFor(root, names, options));
      TEST_CHECK(table != nullptr);
      checkInvariants(*table, options);
      checkOwned(*table);
    }
    const auto& top = table->records[0];
    TEST_CHECK(top.totals == full.records[0].totals && top.owned == full.records[0].owned);
    TEST_CHECK(top.linked == full.records[0].linked && !top.flags.truncated);
    TEST_CHECK(recordsByPath(*table, false) == recordsByPath(full, false));
    seen.ownerDiffers += recordsByPath(*table, true) == recordsByPath(full, true) ? 0 : 1;
    ++seen.amended;
  }

  void foldersGetRecordsAndOwnFilesOnce(const fs::path& base) {
    const auto root = tree(base, "links");
    for (const std::uint32_t detail : {1U, 2U, 3U, 4U}) {
      MeasureOptions options;
      options.detailDepth = detail;
      const auto full = measure(root, options);
      checkInvariants(full, options);
      checkOwned(full);
      Seen seen;
      for (std::uint64_t budget = 5; budget <= full.entries; budget += 3) {
        for (const std::size_t calls : {std::size_t{1}, std::size_t{2}, std::size_t{4}}) {
          amendedLikeTheWalk(root, options, full, budget, calls, false, seen);
          amendedLikeTheWalk(root, options, full, budget, calls, true, seen);
        }
      }
      TEST_CHECK(seen.amended > 10);
      TEST_CHECK(seen.ownerDiffers == 0);
    }
  }

  // With a small child cap the owners of some files lie in folders folded away. Whatever the walk held, the root is the
  // walk's, the records keep the rules and every record owns what its pieces own.
  void foldedOwnersKeepTheRulesAndTheRoot(const fs::path& base) {
    const auto root = tree(base, "capped");
    MeasureOptions options;
    options.childCap = 2;
    const auto full = measure(root, options);
    int amended = 0;
    for (std::uint64_t budget = 5; budget <= full.entries; budget += 4) {
      auto limited = options;
      limited.entryBudget = budget;
      const auto cut = measure(root, limited);
      const auto held = heldNames(cut);
      if (held.empty() || cut.records[0].flags.entriesCut) {
        continue;
      }
      const auto table = luciole::amendedTable(cut, amendmentsFor(root, held, options));
      TEST_CHECK(table != nullptr);
      checkInvariants(*table, options);
      checkOwned(*table);
      TEST_CHECK(
          table->records[0].totals == full.records[0].totals && table->records[0].owned == full.records[0].owned
      );
      ++amended;
    }
    TEST_CHECK(amended > 5);
  }

  // The owner of a file the table counted already lies in a folder that was folded away: the records above it and the
  // remainder give the file up, so the pieces add up. The folded entry of that folder keeps what it owned, which no
  // name tells the table.
  void aFoldedOwnerGivesTheFileUp(const fs::path& base) {
    const auto root = base / "folded-owner";
    writeFile(root / "fin" / "x", 5000);
    for (const auto* big : {"big1", "big2"}) {
      for (int f = 0; f < 20; ++f) {
        writeFile(root / "top" / big / std::format("f{}", f), 500);
      }
    }
    link(root / "fin" / "x", root / "top" / "small1" / "x");
    writeFile(root / "top" / "small2" / "f", 5);
    MeasureOptions options;
    options.childCap = 2;
    const auto full = measure(root, options);
    auto limited = options;
    limited.entryBudget = 2; // the root's two folders, both held
    const auto cut = measure(root, limited);
    TEST_CHECK(heldNames(cut).size() == 2);
    // The folder with the owner of the file comes second: the first call gives the table its owner.
    const auto first = luciole::amendedTable(cut, amendmentsFor(root, {"fin"}, options));
    TEST_CHECK(first != nullptr);
    const auto table = luciole::amendedTable(*first, amendmentsFor(root, {"top"}, options));
    TEST_CHECK(table != nullptr);
    checkInvariants(*table, options);
    checkOwned(*table);
    TEST_CHECK(table->records[0].totals == full.records[0].totals && table->records[0].owned == full.records[0].owned);
    const auto top = std::ranges::find(table->records, "top", &luciole::MeasureRecord::name);
    TEST_CHECK(top != table->records.end() && top->folded && top->folded->entries.size() == 2);
    std::uint64_t entries = 0;
    for (const auto& entry : top->folded->entries) {
      entries += entry.ownedBytes;
    }
    TEST_CHECK(entries == top->otherDirectories.totals.apparentBytes + 5000);
    // In the other order the folded owner stays, though fin has a record with a lower number: the table cannot tell.
    const auto other = luciole::amendedTable(
        *luciole::amendedTable(cut, amendmentsFor(root, {"top"}, options)), amendmentsFor(root, {"fin"}, options)
    );
    TEST_CHECK(other != nullptr);
    checkInvariants(*other, options);
    checkOwned(*other);
    TEST_CHECK(other->records[0].totals == full.records[0].totals && other->records[0].owned == full.records[0].owned);
  }
} // namespace

int main() {
  const Scratch scratch;
  foldersGetRecordsAndOwnFilesOnce(scratch.path());
  foldedOwnersKeepTheRulesAndTheRoot(scratch.path());
  aFoldedOwnerGivesTheFileUp(scratch.path());
  return 0;
}
