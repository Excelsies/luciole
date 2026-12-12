// An ancestor level listed by name marks hidden and backup names as the folder list and the measure walk do: a dot
// name, a name its .hidden file lists, and an editor backup. Under every rule combination the names it leaves
// in are as many as countFolderItems() counts for the same folder.
#include "browser/ancestor_listing.h"
#include "fs/cancel_token.h"
#include "fs/file_query.h"
#include "fs/folder_item_count.h"
#include "temp_folder.h"
#include "test_check.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <print>
#include <string>
#include <vector>

namespace {
  namespace fs = std::filesystem;
  using luciole::FolderItemRules;

  constexpr FolderItemRules kRules[] = {
      {.hidden = true, .backups = true},
      {.hidden = false, .backups = true},
      {.hidden = true, .backups = false},
      {.hidden = false, .backups = false},
  };

  void say(const fs::path& path, const std::string& text = "x") {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << text;
    TEST_CHECK(out.good());
  }

  std::uint64_t counted(const fs::path& folder, FolderItemRules rules) {
    luciole::DirectoryEntry row{
        .place = luciole::Location::fromPath(folder.native()), .name = {}, .size = {}, .modifiedSeconds = {}
    };
    const auto facts = luciole::readFileDetails(row.location(), {});
    row.type = facts.type;
    row.setIdentity(facts.identity);
    return luciole::countFolderItems(row, rules, {}).items;
  }

  void levelsFollowTheListing(const fs::path& base) {
    const auto level = base / "level";
    say(level / "plain");
    say(level / ".dot");
    say(level / "note~");
    say(level / "listed");
    say(level / "listed~");
    say(level / ".hidden", "listed\nlisted~\nfolder~\n");
    fs::create_directories(level / "folder~");
    fs::create_directories(level / "visible~");
    fs::create_directory_symlink("visible~", level / "dirlink~"); // a link to a folder is no folder: a backup
    const auto levels =
        luciole::listAncestorLevels({luciole::Location::fromPath(level.native())}, luciole::CancelToken{});
    TEST_CHECK(levels.size() == 1 && levels[0].size() == 9);
    for (const auto& rules : kRules) {
      std::uint64_t shown = 0;
      for (const auto& entry : levels[0]) {
        shown += (entry.hidden && !rules.hidden) || (entry.backup && !rules.backups) ? 0 : 1;
      }
      TEST_CHECK(shown == counted(level, rules));
    }
    // Literal: hidden are .dot, listed, listed~, .hidden and folder~; backups are note~, listed~ and dirlink~.
    TEST_CHECK(counted(level, {.hidden = false, .backups = false}) == 2); // plain and visible~
    for (const auto& entry : levels[0]) {
      if (entry.name == "listed" || entry.name == "folder~") {
        TEST_CHECK(entry.hidden);
      }
      TEST_CHECK(entry.backup == (entry.name == "note~" || entry.name == "listed~" || entry.name == "dirlink~"));
    }
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("ancestor-listing-hidden");
  levelsFollowTheListing(folder.path());
  std::println("ancestor_listing_hidden_test passed");
  return 0;
}
