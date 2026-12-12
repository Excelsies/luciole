#pragma once

#include "fs/folder_item_count.h"
#include "shared_totals_rig.h"
#include "stamp_change.h"
#include "test_check.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

// What the tests of the Items count share: the four rule combinations, a folder with every kind of name, and the
// number countFolderItems() gives for a folder.
namespace luciole::test::items {
  namespace fs = std::filesystem;
  using namespace luciole::test::shared;

  inline constexpr FolderItemRules kRules[] = {
      {.hidden = true, .backups = true},
      {.hidden = false, .backups = true},
      {.hidden = true, .backups = false},
      {.hidden = false, .backups = false},
  };

  inline void say(const fs::path& path, const std::string& text = "x") {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << text;
    TEST_CHECK(out.good());
  }

  // child: visible, hidden, backup and listed-hidden names, and a folder below. 7 names; hidden: .dot, .old~, listed,
  // .hidden; backups: note~ and .old~.
  inline void childTree(const fs::path& child) {
    say(child / "plain");
    say(child / ".dot");
    say(child / "note~");
    say(child / ".old~");
    say(child / "listed");
    say(child / ".hidden", "listed\n");
    say(child / "inner" / "deep");
  }

  inline std::uint64_t counted(const fs::path& folder, FolderItemRules rules) {
    const auto result = countFolderItems(rowOf(folder), rules, {});
    TEST_CHECK(!result.changed);
    return result.items;
  }

  // The answer for every rule is the count of the folder itself.
  inline void expectCounts(const fs::path& folder, const DirectoryEntry& row) {
    for (const auto& rules : kRules) {
      const auto answer = sharedFolderItems(row, rules);
      TEST_CHECK(answer.has_value());
      TEST_CHECK(!answer->changed);
      TEST_CHECK(answer->items == counted(folder, rules));
    }
  }

  inline void expectNone(const DirectoryEntry& row) {
    for (const auto& rules : kRules) {
      TEST_CHECK(!sharedFolderItems(row, rules).has_value());
    }
  }
} // namespace luciole::test::items
