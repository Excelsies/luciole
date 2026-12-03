// A folder the walk held and a pass measured alone gives its records to the table of the folder above, down to the
// detail depth, so the amended table holds what a walk without a limit holds, for a tree without hard links.
#include "fs/measure_amend.h"
#include "fs/subtree_measure_walk.h"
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

  // The rules of a table: parents first, a folder's children together and sorted by name, breadth-first numbers, no
  // group over the cap, and nothing below the detail depth.
  void checkInvariants(const MeasureTable& table, const MeasureOptions& options) {
    TEST_CHECK(!table.records.empty() && table.records[0].parent == luciole::kNoMeasureRecord);
    std::uint32_t next = 1; // the children of the records, in record order, tile the numbers after the root
    for (std::uint32_t i = 0; i < table.records.size(); ++i) {
      const auto& record = table.records[i];
      TEST_CHECK(i == 0 || (record.parent < i && record.depth == table.records[record.parent].depth + 1));
      TEST_CHECK(record.childCount <= options.childCap && record.depth <= options.detailDepth);
      if (record.childCount > 0) {
        TEST_CHECK(record.firstChild == next);
        next += record.childCount;
      }
      for (auto c = record.firstChild; c < record.firstChild + record.childCount; ++c) {
        TEST_CHECK(c < table.records.size() && table.records[c].parent == i);
        TEST_CHECK(c == record.firstChild || table.records[c - 1].name < table.records[c].name);
      }
      if (record.depth == options.detailDepth) {
        TEST_CHECK(record.childCount == 0 && record.otherDirectories.count == 0 && record.folded == nullptr);
      }
    }
    TEST_CHECK(next == table.records.size());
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
      for (std::uint64_t budget = 6; budget <= full.entries; budget += 5) {
        auto limited = options;
        limited.entryBudget = budget;
        const auto cut = measure(root, limited);
        const auto held = heldNames(cut);
        if (held.empty() || cut.records[0].flags.entriesCut) {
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

  // A file shared by two folders held in one batch goes to the first, whose records are given; the second counts it
  // in its own size and stays one record, and the root counts it once.
  void aSharedFileKeepsTheLaterFolderFlat(const fs::path& base) {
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
    limited.entryBudget = 3; // the root's three folders and nothing else
    const auto cut = measure(root, limited);
    const auto held = heldNames(cut);
    TEST_CHECK(held.size() == 3);
    const auto amended = luciole::amendedTable(cut, amendmentsFor(root, held, {}));
    TEST_CHECK(amended != nullptr);
    checkInvariants(*amended, {});
    const auto expected = recordsByPath(full);
    const auto got = recordsByPath(*amended);
    TEST_CHECK(got.at("") == expected.at("")); // the root counts the shared file once
    TEST_CHECK(got.at("/p") == expected.at("/p") && got.at("/r") == expected.at("/r"));
    TEST_CHECK(got.contains("/p/a/x") && got.contains("/r/a/x") && !got.contains("/q/a"));
    // q holds the file in its size, owns none of it, and has no records below it.
    const auto q = std::ranges::find(amended->records, "q", &luciole::MeasureRecord::name);
    TEST_CHECK(q != amended->records.end() && q->childCount == 0 && q->flags.foldersOmitted);
    TEST_CHECK(q->totals.apparentBytes == full.records[2].totals.apparentBytes);
    TEST_CHECK(q->owned.apparentBytes + 400 == q->totals.apparentBytes);
    TEST_CHECK(amended->records[0].owned == full.records[0].owned);
  }

  // The folders amended in two calls: the second call renumbers a table that already has records from the first, and
  // the result is what one call or a walk without a limit gives.
  void twoCallsGiveTheSameTable(const fs::path& base) {
    const auto root = tree(base, "twice");
    const auto expected = recordsByPath(measure(root));
    MeasureOptions limited;
    limited.entryBudget = 6;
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

  // With a small child cap the folders folded into a remainder are amended in their list and the rest are spliced; no
  // group passes the cap whichever folders the walk held.
  void aSmallChildCapHolds(const fs::path& base) {
    const auto root = tree(base, "capped");
    MeasureOptions options;
    options.childCap = 3;
    const auto full = measure(root, options);
    for (std::uint64_t budget = 6; budget <= full.entries; budget += 7) {
      auto limited = options;
      limited.entryBudget = budget;
      const auto cut = measure(root, limited);
      const auto held = heldNames(cut);
      if (held.empty() || cut.records[0].flags.entriesCut) {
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
    limited.entryBudget = 6;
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
  aSharedFileKeepsTheLaterFolderFlat(scratch.path());
  twoCallsGiveTheSameTable(scratch.path());
  aSmallChildCapHolds(scratch.path());
  anUnreadableFolderStaysFlat(scratch.path());
  return 0;
}
