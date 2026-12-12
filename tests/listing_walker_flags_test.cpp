// The folder listing, countFolderItems() and the measure walk each decide which names are hidden and which are
// backups. On one tree with every kind of name, the listing's flags give the walker's counters, and the numbers of
// both under every rule combination.
#include "fs/file_query.h"
#include "fs/file_visibility.h"
#include "fs/folder_item_count.h"
#include "fs/measure_entry_names.h"
#include "fs/native_listing.h"
#include "fs/subtree_measure_walk.h"
#include "temp_folder.h"
#include "test_check.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <print>
#include <string>
#include <sys/stat.h>

namespace {
  namespace fs = std::filesystem;
  using luciole::FolderItemRules;
  using luciole::MeasureNames;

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

  // 13 names: dot names, names the .hidden file lists, backup files, a backup-named folder and a backup-named link.
  void tree(const fs::path& root) {
    say(root / "plain");
    say(root / ".dot");
    say(root / ".dot~");   // hidden and a backup
    say(root / "file~");   // a backup
    say(root / "listed");  // hidden by .hidden
    say(root / "listed~"); // hidden by .hidden and a backup
    say(root / ".hidden", "listed\nlisted~\nfolder~\nlink~\n");
    fs::create_directories(root / "folder~");    // no backup: a folder; hidden by .hidden
    fs::create_directories(root / "visible~");   // no backup: a folder
    fs::create_symlink("plain", root / "link~"); // a backup: a link is no folder; hidden by .hidden
    fs::create_symlink("plain", root / "link");
    fs::create_directories(root / "dir-link-target");
    fs::create_symlink("dir-link-target", root / "dirlink~"); // a backup, though it leads to a folder
  }

  void listingAndWalkerAgree(const fs::path& base) {
    const auto root = base / "tree";
    tree(root);
    const auto listing = luciole::listNativeFolder(root.native(), 0, nullptr);
    TEST_CHECK(!listing.unsupported);
    MeasureNames fromListing;
    std::uint64_t names = 0;
    std::uint64_t shown[std::size(kRules)] = {};
    for (const auto& entry : listing.entries) {
      const bool backup = luciole::isEditorBackup(entry.name, entry.type);
      ++names;
      fromListing.hidden += entry.hidden ? 1 : 0;
      fromListing.backups += backup ? 1 : 0;
      fromListing.hiddenBackups += entry.hidden && backup ? 1 : 0;
      for (std::size_t i = 0; i < std::size(kRules); ++i) {
        shown[i] += (entry.hidden && !kRules[i].hidden) || (backup && !kRules[i].backups) ? 0 : 1;
      }
    }
    // Every category is present, so a flag that is always clear fails.
    TEST_CHECK(names == 13);
    TEST_CHECK((fromListing == MeasureNames{.hidden = 7, .backups = 5, .hiddenBackups = 3}));

    const auto table = luciole::measureSubtree(luciole::Location::fromPath(root.native()), {});
    TEST_CHECK(!table.error && !table.records.empty());
    const auto& top = table.records[0];
    TEST_CHECK(top.totals.items == names);
    TEST_CHECK(top.names == fromListing);

    luciole::DirectoryEntry row{
        .place = luciole::Location::fromPath(root.native()), .name = {}, .size = {}, .modifiedSeconds = {}
    };
    const auto facts = luciole::readFileDetails(row.location(), {});
    row.type = facts.type;
    row.setIdentity(facts.identity);
    for (std::size_t i = 0; i < std::size(kRules); ++i) {
      TEST_CHECK(luciole::directItems(top.totals.items, top.names, kRules[i]) == shown[i]);
      TEST_CHECK(luciole::countFolderItems(row, kRules[i], {}).items == shown[i]);
    }
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("listing-walker-flags");
  listingAndWalkerAgree(folder.path());
  std::println("listing_walker_flags_test passed");
  return 0;
}
