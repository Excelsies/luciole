// A folder the pass measured alone can itself be cut by the limit. Its records then hold folders that were never
// entered, and the table that takes them keeps every cut marked and every rule of a table.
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
#include <string>
#include <vector>

namespace {
  namespace fs = std::filesystem;
  using luciole::FoldedChildren;
  using luciole::MeasureOptions;
  using luciole::MeasureRecord;
  using luciole::MeasureTable;
  using luciole::test::checkInvariants;

  struct Scratch : luciole::test::TempFolder {
    Scratch() : TempFolder("luciole-splice-cut") {}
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

  // Three top folders, each with six folders, each with two folders; the first of those holds a folder of its own.
  fs::path tree(const fs::path& base, const std::string& name) {
    const auto root = base / name;
    for (int t = 0; t < 3; ++t) {
      for (int u = 0; u < 6; ++u) {
        const auto folder = root / std::format("t{}", t) / std::format("u{}", u);
        for (const auto* v : {"v0", "v1"}) {
          for (int f = 0; f < 3; ++f) {
            writeFile(folder / v / std::format("f{}", f), 10 + static_cast<std::size_t>(t));
          }
        }
        writeFile(folder / "v0" / "w" / "f", 5);
      }
    }
    return root;
  }

  std::uint32_t indexOf(const MeasureTable& table, const std::string& path) {
    for (std::uint32_t i = 0; i < table.records.size(); ++i) {
      if (luciole::test::measurePathOf(table, i) == path) {
        return i;
      }
    }
    return luciole::kNoMeasureRecord;
  }

  struct Seen {
    int amended = 0;
    int nested = 0;  // records inside a spliced folder that were never entered
    int folded = 0;  // folders in the lists of spliced folders that were never entered
    int omitted = 0; // records at the detail depth that say they held folders
  };

  // Amends the three top folders, each walked alone under `child`, into a table cut at once after the root's folders.
  void amendCut(const fs::path& root, const MeasureOptions& parent, const MeasureOptions& child, Seen& seen) {
    const auto cut = measure(root, parent);
    std::vector<luciole::MeasureAmendment> amendments;
    for (const auto* name : {"t0", "t1", "t2"}) {
      amendments.push_back(luciole::test::amendment(name, measure(root / name, child)));
    }
    const auto amended = luciole::amendedTable(cut, amendments);
    TEST_CHECK(amended != nullptr);
    checkInvariants(*amended, parent);
    TEST_CHECK(amended->records[0].flags.truncated); // a cut folder keeps the root a lower bound
    for (const auto* name : {"t0", "t1", "t2"}) {
      const auto at = indexOf(*amended, std::format("/{}", name));
      if (at == luciole::kNoMeasureRecord) {
        continue; // folded into the root's list: no records
      }
      const auto& top = amended->records[at];
      ++seen.amended;
      TEST_CHECK(top.flags.truncated && !top.flags.notEntered);
      for (auto c = top.firstChild; c < top.firstChild + top.childCount; ++c) {
        const auto& record = amended->records[c];
        if (record.flags.notEntered) {
          ++seen.nested;
          TEST_CHECK(record.flags.truncated && record.childCount == 0);
        }
        for (auto g = record.firstChild; g < record.firstChild + record.childCount; ++g) {
          // The detail depth: a folder holding folders says so, and one that holds none does not.
          const auto& deep = amended->records[g];
          TEST_CHECK(deep.depth == parent.detailDepth && deep.childCount == 0);
          TEST_CHECK(record.flags.truncated || deep.flags.foldersOmitted == (deep.name == "v0"));
          seen.omitted += deep.flags.foldersOmitted ? 1 : 0;
        }
      }
      if (top.folded) {
        for (const auto& entry : top.folded->entries) {
          seen.folded += (entry.flags & FoldedChildren::kNotEntered) != 0 ? 1 : 0;
        }
      }
    }
  }

  // The folder walked alone is cut between its own folders, and inside them: some of its folders are never entered.
  void aCutSourceKeepsTheCutMarked(const fs::path& base) {
    const auto root = tree(base, "nested");
    Seen seen;
    MeasureOptions parent;
    parent.entryBudget = 1;                                    // one entry below the root's three folders
    for (std::uint64_t budget = 0; budget < 60; budget += 3) { // a top folder holds 60 entries below its own six
      MeasureOptions child;
      child.entryBudget = budget;
      amendCut(root, parent, child, seen);
    }
    TEST_CHECK(seen.amended > 0 && seen.nested > 0 && seen.omitted > 0);
  }

  // With a small child cap the cut folders sit in the list of the folder's remainder, never entered.
  void aCutSourceWithFoldedFolders(const fs::path& base) {
    const auto root = tree(base, "folded");
    Seen seen;
    MeasureOptions parent;
    parent.childCap = 2;
    parent.entryBudget = 1;                                    // one entry below the root's three folders
    for (std::uint64_t budget = 0; budget < 60; budget += 3) { // a top folder holds 60 entries below its own six
      auto child = parent;
      child.entryBudget = budget;
      amendCut(root, parent, child, seen);
    }
    TEST_CHECK(seen.amended > 0 && seen.folded > 0);
  }

  // A record that claims children, which a walk never gives a folder it did not enter, is amended as one record.
  void aBadTargetStaysFlat(const fs::path& base) {
    const auto root = tree(base, "bad");
    MeasureOptions parent;
    parent.entryBudget = 1; // one entry below the root's three folders
    auto cut = measure(root, parent);
    TEST_CHECK(cut.records[1].flags.notEntered);
    cut.records[1].firstChild = 2;
    cut.records[1].childCount = 1;
    std::vector<luciole::MeasureAmendment> amendments{luciole::test::amendment("t0", measure(root / "t0"))};
    const auto amended = luciole::amendedTable(cut, amendments);
    TEST_CHECK(amended != nullptr && amended->records.size() == cut.records.size());
    TEST_CHECK(!amended->records[1].flags.notEntered && amended->records[1].flags.foldersOmitted);
  }
} // namespace

int main() {
  const Scratch scratch;
  aCutSourceKeepsTheCutMarked(scratch.path());
  aCutSourceWithFoldedFolders(scratch.path());
  aBadTargetStaysFlat(scratch.path());
  return 0;
}
