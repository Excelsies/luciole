// A folder of 600 subfolders, past the 512 children the Workbench scan keeps as records, listed by the folder list
// while the cache holds the folder: the scan answers the rows it has records of, the catalogue rows of the list have no
// tags when bound and take the list's own quick count, and every row shows the number countFolderItems() gives.
#include "browser/browser_controller.h"
#include "fs/folder_item_count.h"
#include "items_fixture.h"
#include "shared_totals_rig.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <optional>
#include <print>
#include <set>
#include <string>

namespace {
  using namespace luciole;
  using namespace luciole::test::shared;
  using namespace luciole::test::items;

  constexpr int kFolders = 600;

  // Folder i holds (i % 5) + 1 names and a backup; its files are i + 1 bytes, so the smallest folders fold first.
  std::string nameOf(int i) { return std::format("f{:03}", i); }

  void tree(const fs::path& root) {
    for (int i = 0; i < kFolders; ++i) {
      for (int j = 0; j <= i % 5; ++j) {
        say(root / nameOf(i) / std::format("n{}", j), std::string(static_cast<std::size_t>(i) + 1, 'x'));
      }
      say(root / nameOf(i) / "b~");
    }
  }

  EntryId idOf(const BrowserController& browser, const std::string& name) {
    for (const auto& item : browser.model().snapshot().entries) {
      if (item.name == name) {
        return item.id;
      }
    }
    TEST_CHECK(false);
    return 0;
  }

  void wide(const fs::path& base) {
    const auto root = base / "wide";
    tree(root);
    Gate gate;
    Rig rig(gate);
    settle(rig.cache, root);
    // Rows read with their tags, as a small folder's are: the scan answers the 512 largest folders, whose records the
    // walk kept, and none of the other 88, which it folded into a remainder.
    std::set<int> answered;
    for (int i = 0; i < kFolders; ++i) {
      if (sharedFolderItems(rowOf(root / nameOf(i)), {.hidden = false, .backups = true}).has_value()) {
        answered.insert(i);
      }
    }
    TEST_CHECK(answered.size() == 512);
    // Independent of the walk: a folder's bytes are its (i % 5 + 1) files of i + 1 bytes and the backup's one byte.
    const auto bytes = [](int i) { return ((i % 5) + 1) * (i + 1) + 1; };
    int smallestAnswered = bytes(*answered.begin());
    int largestDeclined = 0;
    for (int i = 0; i < kFolders; ++i) {
      if (answered.contains(i)) {
        smallestAnswered = std::min(smallestAnswered, bytes(i));
      } else {
        largestDeclined = std::max(largestDeclined, bytes(i));
      }
    }
    TEST_CHECK(largestDeclined <= smallestAnswered);

    // The list of 600 entries is a catalogue: its rows have no tags when bound, so the scan answers none of them in
    // the call that asks, and every row takes the quick count.
    BrowserController browser({}, false);
    browser.open(Location::fromPath(root.native()));
    pumpUntil([&] { return browser.model().snapshot().status != DirectoryStatus::Loading; });
    for (int i = 0; i < kFolders; ++i) {
      const auto id = idOf(browser, nameOf(i));
      const auto* row = browser.model().entry(id);
      TEST_CHECK(row != nullptr && !row->tags.etag && !row->tags.identity);
      browser.requestFolderItems(id);
      TEST_CHECK(browser.folderItems(id) == nullptr);
    }
    pumpUntil([&] {
      return std::ranges::all_of(browser.model().snapshot().entries, [&](const auto& e) {
        return browser.folderItems(e.id) != nullptr;
      });
    });
    for (int i = 0; i < kFolders; ++i) {
      const auto* count = browser.folderItems(idOf(browser, nameOf(i)));
      TEST_CHECK(count != nullptr && count->items == counted(root / nameOf(i), {.hidden = false, .backups = true}));
    }
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("folder-items-wide");
  wide(folder.path());
  std::println("folder_items_wide_test passed");
  return 0;
}
