// A folder the walk held and a pass measured alone gives its records to the table of the folder above, down to the
// detail depth, so the amended table holds what a walk without a limit holds, for a tree without hard links.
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
#include <memory>
#include <string>
#include <vector>

namespace {
  namespace fs = std::filesystem;
  using luciole::MeasureOptions;
  using luciole::MeasureTable;
  using luciole::test::checkInvariants;

  struct Scratch : luciole::test::TempFolder {
    Scratch() : TempFolder("luciole-splice") {}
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

  // Five top folders, each with two folders, each with two folders, each with a folder of its own: four levels below
  // the root, and a file or two at every level.
  fs::path tree(const fs::path& base, const std::string& name) {
    const auto root = base / name;
    writeFile(root / "top", 7);
    for (int t = 0; t < 5; ++t) {
      const auto top = root / std::format("t{}", t);
      writeFile(top / "own", 10 * static_cast<std::size_t>(t + 1));
      for (const auto* a : {"a", "b"}) {
        writeFile(top / a / "own", 100 + static_cast<std::size_t>(t));
        for (const auto* x : {"x", "y"}) {
          writeFile(top / a / x / "own", 1000 + static_cast<std::size_t>(t));
          writeFile(top / a / x / "more", 3);
          writeFile(top / a / x / "deep" / "own", 50);
        }
      }
    }
    return root;
  }

  // The names of the root's children that the walk held, kept or folded.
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
    result.reserve(names.size());
    for (const auto& name : names) {
      result.push_back(luciole::test::amendment(name, measure(root / name, options)));
    }
    return result;
  }

  // What the table says of each record by path, with the owned and linked sums as well.
  std::map<std::string, std::string> recordsByPath(const MeasureTable& table) {
    auto found = luciole::test::measureRecordsByPath(table);
    for (std::uint32_t i = 0; i < table.records.size(); ++i) {
      const auto& record = table.records[i];
      found[luciole::test::measurePathOf(table, i)] += std::format(
          " | owned {} {} | linked {} {} {}", record.owned.apparentBytes, record.owned.files,
          record.linked.apparentBytes, record.linked.allocatedBytes, record.linked.files
      );
    }
    return found;
  }

  // Every budget that holds some folders: amended with the folders walked alone, the table equals the whole walk's.
  void equalsTheWalkWithoutALimit(const fs::path& base) {
    const auto root = tree(base, "whole");
    for (const std::uint32_t detail : {1U, 2U, 3U, 4U}) {
      MeasureOptions options;
      options.detailDepth = detail;
      const auto full = measure(root, options);
      TEST_CHECK(full.detailDepth == detail);
      const auto expected = recordsByPath(full);
      int amendedAny = 0;
      for (std::uint64_t budget = 0; budget <= full.entries; budget += 5) {
        auto limited = options;
        limited.entryBudget = budget;
        const auto cut = measure(root, limited);
        const auto held = heldNames(cut);
        if (held.empty()) {
          continue;
        }
        const auto amended = luciole::amendedTable(cut, amendmentsFor(root, held, options));
        TEST_CHECK(amended != nullptr);
        checkInvariants(*amended, options);
        TEST_CHECK(recordsByPath(*amended) == expected);
        ++amendedAny;
      }
      TEST_CHECK(amendedAny > 3);
    }
  }

  // A file shared by two folders held in one batch goes to the one with the lower record; both get their records, and
  // the table is what a walk without a limit gives.
  void aSharedFileIsOwnedOnce(const fs::path& base) {
    const auto root = base / "shared";
    for (const auto* top : {"p", "q", "r"}) {
      writeFile(root / top / "a" / "x" / "own", 100);
      writeFile(root / top / "a" / "own", 10);
    }
    writeFile(root / "p" / "a" / "shared", 400);
    fs::create_directories(root / "q" / "a");
    fs::create_hard_link(root / "p" / "a" / "shared", root / "q" / "a" / "shared");
    const auto full = measure(root);
    MeasureOptions limited;
    limited.entryBudget = 0; // nothing below the root's three folders
    const auto cut = measure(root, limited);
    const auto held = heldNames(cut);
    TEST_CHECK(held.size() == 3);
    const auto amended = luciole::amendedTable(cut, amendmentsFor(root, held, {}));
    TEST_CHECK(amended != nullptr);
    checkInvariants(*amended, {});
    luciole::test::checkOwned(*amended);
    TEST_CHECK(recordsByPath(*amended) == recordsByPath(full));
    const auto q = std::ranges::find(amended->records, "q", &luciole::MeasureRecord::name);
    TEST_CHECK(q != amended->records.end() && q->childCount == 1);
    TEST_CHECK(q->owned.apparentBytes + 400 == q->totals.apparentBytes); // p owns the shared file
  }

  // The folders amended in two calls: the second call renumbers a table that already has records from the first, and
  // the result is what one call or a walk without a limit gives.
  void twoCallsGiveTheSameTable(const fs::path& base) {
    const auto root = tree(base, "twice");
    const auto expected = recordsByPath(measure(root));
    MeasureOptions limited;
    limited.entryBudget = 0; // nothing below the root's entries
    const auto cut = measure(root, limited);
    const auto held = heldNames(cut);
    TEST_CHECK(held.size() == 5);
    for (const auto& order : {std::vector<std::size_t>{0, 1, 2, 3, 4}, std::vector<std::size_t>{4, 2, 0, 3, 1}}) {
      std::shared_ptr<const MeasureTable> table = std::make_shared<MeasureTable>(cut);
      for (std::size_t i = 0; i < order.size(); i += 2) {
        std::vector<std::string> names{held[order[i]]};
        if (i + 1 < order.size()) {
          names.push_back(held[order[i + 1]]);
        }
        table = luciole::amendedTable(*table, amendmentsFor(root, names, {}));
        TEST_CHECK(table != nullptr);
        checkInvariants(*table, {});
      }
      TEST_CHECK(recordsByPath(*table) == expected);
    }
  }

  // The records a table may take are bounded: a folder whose records would pass the limit stays one record, and the
  // table keeps the totals and the rules.
  void theRecordLimitKeepsLaterFoldersFlat(const fs::path& base) {
    const auto root = tree(base, "limited");
    MeasureOptions limited;
    limited.entryBudget = 0; // nothing below the root's entries
    const auto cut = measure(root, limited);
    const auto held = heldNames(cut);
    TEST_CHECK(held.size() == 5);
    const auto amendments = amendmentsFor(root, held, {});
    const auto whole = luciole::amendedTable(cut, amendments);
    TEST_CHECK(whole != nullptr);
    const std::size_t room = cut.records.size() + ((whole->records.size() - cut.records.size()) / 2);
    const auto capped = luciole::amendedTable(cut, amendments, room);
    TEST_CHECK(capped != nullptr && capped->records.size() <= room && capped->records.size() > cut.records.size());
    TEST_CHECK(capped->records.size() < whole->records.size());
    checkInvariants(*capped, {});
    luciole::test::checkOwned(*capped);
    TEST_CHECK(capped->records[0].totals == whole->records[0].totals && !capped->records[0].flags.truncated);
    // No room: every folder is one record.
    const auto none = luciole::amendedTable(cut, amendments, cut.records.size());
    TEST_CHECK(none != nullptr && none->records.size() == cut.records.size());
    TEST_CHECK(none->records[0].totals == whole->records[0].totals);
  }

  // With a small child cap the folders folded into a remainder are amended in their list and the rest are spliced; no
  // group passes the cap whichever folders the walk held.
  void aSmallChildCapHolds(const fs::path& base) {
    const auto root = tree(base, "capped");
    MeasureOptions options;
    options.childCap = 3;
    const auto full = measure(root, options);
    for (std::uint64_t budget = 0; budget <= full.entries; budget += 7) {
      auto limited = options;
      limited.entryBudget = budget;
      const auto cut = measure(root, limited);
      const auto held = heldNames(cut);
      if (held.empty()) {
        continue;
      }
      const auto amended = luciole::amendedTable(cut, amendmentsFor(root, held, options));
      TEST_CHECK(amended != nullptr);
      checkInvariants(*amended, options);
      TEST_CHECK(amended->records[0].totals == full.records[0].totals && !amended->records[0].flags.truncated);
    }
  }

  // A folder that could not be measured leaves its record flat and unreadable.
  void anUnreadableFolderStaysFlat(const fs::path& base) {
    const auto root = tree(base, "unreadable");
    MeasureOptions limited;
    limited.entryBudget = 0; // nothing below the root's entries
    const auto cut = measure(root, limited);
    const auto held = heldNames(cut);
    auto amendments = amendmentsFor(root, held, {});
    amendments[0].table = nullptr;
    const auto amended = luciole::amendedTable(cut, amendments);
    TEST_CHECK(amended != nullptr);
    checkInvariants(*amended, {});
    const auto& record = *std::ranges::find(amended->records, held[0], &luciole::MeasureRecord::name);
    TEST_CHECK(record.flags.unreadable && record.childCount == 0 && record.totals.apparentBytes == 0);
    TEST_CHECK(amended->records.size() > cut.records.size());
  }
} // namespace

int main() {
  const Scratch scratch;
  equalsTheWalkWithoutALimit(scratch.path());
  aSharedFileIsOwnedOnce(scratch.path());
  twoCallsGiveTheSameTable(scratch.path());
  aSmallChildCapHolds(scratch.path());
  theRecordLimitKeepsLaterFoldersFlat(scratch.path());
  anUnreadableFolderStaysFlat(scratch.path());
  return 0;
}
