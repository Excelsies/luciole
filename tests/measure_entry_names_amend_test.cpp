// The names kept per record stay true through the amendment of never-entered children: an amended child, the records
// spliced in below it and a child folded into the root's remainder give under every rule the number
// countFolderItems() gives for their folder.
#include "fs/file_query.h"
#include "fs/folder_item_count.h"
#include "fs/measure_amend.h"
#include "fs/measure_entry_names.h"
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
#include <vector>

namespace {
  namespace fs = std::filesystem;
  using luciole::FolderItemRules;
  using luciole::MeasureOptions;
  using luciole::MeasureTable;

  constexpr FolderItemRules kRules[] = {
      {.hidden = true, .backups = true},
      {.hidden = false, .backups = true},
      {.hidden = true, .backups = false},
      {.hidden = false, .backups = false},
  };

  void writeFile(const fs::path& path, const std::string& text = "x") {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << text;
    TEST_CHECK(out.good());
  }

  luciole::DirectoryEntry entry(const fs::path& path) {
    luciole::DirectoryEntry result{
        .place = luciole::Location::fromPath(path.native()), .name = {}, .size = {}, .modifiedSeconds = {}
    };
    const auto facts = luciole::readFileDetails(result.location(), {});
    result.type = facts.type;
    result.setIdentity(facts.identity);
    return result;
  }

  MeasureTable measure(const fs::path& root, const MeasureOptions& options = {}) {
    return luciole::measureSubtree(luciole::Location::fromPath(root.native()), options);
  }

  // Folder `s{i}` holds visible and hidden names, backups, a .hidden file naming one of them and two folders below.
  fs::path tree(const fs::path& base, const std::string& name, int count) {
    const auto root = base / name;
    writeFile(root / "top");
    for (int i = 0; i < count; ++i) {
      const auto folder = root / std::format("s{:03}", i);
      writeFile(folder / "plain");
      writeFile(folder / ".dot");
      writeFile(folder / "note~");
      writeFile(folder / ".old~");
      writeFile(folder / "listed");
      writeFile(folder / ".hidden", std::format("listed\n{}\n", i % 2 == 0 ? "plain" : "none"));
      writeFile(folder / "inner" / "a");
      writeFile(folder / "inner" / ".b");
      writeFile(folder / "inner" / "c~");
      writeFile(folder / ".inner~" / "d");
    }
    return root;
  }

  std::size_t checkRecords(const fs::path& root, const MeasureTable& table) {
    std::size_t checked = 0;
    for (std::uint32_t i = 0; i < table.records.size(); ++i) {
      const auto& record = table.records[i];
      if (record.flags.partial || record.flags.notEntered || record.flags.unreadable) {
        continue;
      }
      const auto folder = root / fs::path(luciole::test::measurePathOf(table, i)).relative_path();
      for (const auto& rules : kRules) {
        const auto items = luciole::directItems(record.totals.items, record.names, rules);
        TEST_CHECK(items.has_value());
        const auto counted = luciole::countFolderItems(entry(folder), rules, {});
        TEST_CHECK(*items == counted.items);
      }
      ++checked;
    }
    return checked;
  }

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

  // The budget leaves the children never entered; amending them from their own walks gives each record its names, down
  // to the records spliced in below an amended child.
  void amendedChildrenKeepTheirNames(const fs::path& base) {
    const auto root = tree(base, "amended", 6);
    MeasureOptions options;
    options.entryBudget = 2;
    const auto table = measure(root, options);
    const auto amendments = amendmentsFor(root, table);
    TEST_CHECK(amendments.size() == 6);
    const auto amended = luciole::amendedTable(table, amendments);
    TEST_CHECK(amended != nullptr);
    TEST_CHECK(amended->records.size() > 7); // the folders below each child were spliced in
    TEST_CHECK(checkRecords(root, *amended) == amended->records.size());
  }

  // A child folded into the root's remainder has no record, so the names have nowhere to be kept: the root's own
  // record and the children kept still agree.
  void foldedChildrenDoNotDisturbTheRoot(const fs::path& base) {
    const auto root = tree(base, "folded", 9);
    MeasureOptions options;
    options.entryBudget = 2;
    options.childCap = 3;
    const auto table = measure(root, options);
    TEST_CHECK(table.records[0].folded != nullptr);
    const auto amended = luciole::amendedTable(table, amendmentsFor(root, table));
    TEST_CHECK(amended != nullptr);
    TEST_CHECK(checkRecords(root, *amended) == amended->records.size());
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("measure-entry-names-amend");
  amendedChildrenKeepTheirNames(folder.path());
  foldedChildrenDoNotDisturbTheRoot(folder.path());
  std::println("measure_entry_names_amend_test passed");
  return 0;
}
