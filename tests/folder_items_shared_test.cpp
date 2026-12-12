// The folder list's Items count on a real listing with the Workbench cache measuring the same folder: a row the cache
// records exactly has its count in the call that asks for it, with no job, under the list's rules; sorting by Items
// answers every measured folder at once; a row the cache cannot answer is counted as before, and both sources give one
// number.
#include "browser/browser_controller.h"
#include "fs/folder_item_count.h"
#include "shared_totals_rig.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <print>
#include <string>
#include <thread>

namespace {
  using namespace luciole;
  using namespace luciole::test::shared;

  // The kernel stamps a change with a clock that lags the real one by less than a jiffy, 10 ms at the slowest setting.
  constexpr auto kClockLag = std::chrono::milliseconds(50);

  void say(const fs::path& path) {
    fs::create_directories(path.parent_path());
    std::ofstream(path) << "x";
  }

  // many: 4 visible names, a dot name and a backup. few: 1 name. mid: 2 names.
  void tree(const fs::path& root) {
    for (int i = 0; i < 4; ++i) {
      say(root / "many" / std::format("item-{}", i));
    }
    say(root / "many" / ".secret");
    say(root / "many" / "draft~");
    say(root / "few" / "only");
    say(root / "mid" / "a");
    say(root / "mid" / "b");
    say(root / "file");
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

  void ready(const BrowserController& browser) {
    pumpUntil([&] { return browser.model().snapshot().status != DirectoryStatus::Loading; });
    TEST_CHECK(browser.model().snapshot().status == DirectoryStatus::Ready);
  }

  std::optional<std::uint64_t> items(const BrowserController& browser, EntryId id) {
    const auto* count = browser.folderItems(id);
    return count ? std::optional(count->items) : std::nullopt;
  }

  std::size_t position(const BrowserController& browser, EntryId id) {
    const auto& rows = browser.model().rows();
    return static_cast<std::size_t>(std::ranges::find(rows, id) - rows.begin());
  }

  // With the cache holding the folder, a row has its count when the call that asks returns, under the rules the listing
  // has; a change of rule asks again and is answered the same way.
  void measuredRowsAreAnsweredAtOnce(const fs::path& base) {
    const auto root = base / "measured";
    tree(root);
    Gate gate;
    Rig rig(gate);
    settle(rig.cache, root);
    BrowserController browser({}, false);
    browser.open(Location::fromPath(root.native()));
    ready(browser);
    const auto many = idOf(browser, "many");
    const auto few = idOf(browser, "few");
    browser.requestFolderItems(many);
    TEST_CHECK(items(browser, many) == 5); // 4 visible names and the backup; the dot name is hidden
    browser.requestFolderItems(few);
    TEST_CHECK(items(browser, few) == 1);
    TEST_CHECK(!items(browser, idOf(browser, "file")));
    browser.toggleHidden();
    TEST_CHECK(!items(browser, many)); // cleared; the rule changed
    browser.requestFolderItems(many);
    TEST_CHECK(items(browser, many) == 6);
    browser.setShowBackups(false);
    browser.requestFolderItems(many);
    TEST_CHECK(items(browser, many) == 5);
    TEST_CHECK(rig.cache.tables() == 1); // the folders were never walked for it
  }

  // Sorting by Items over a measured folder has every count at once and orders the folders by them.
  void sortingAnswersEveryMeasuredFolderAtOnce(const fs::path& base) {
    const auto root = base / "sorted";
    tree(root);
    Gate gate;
    Rig rig(gate);
    settle(rig.cache, root);
    BrowserController browser({}, false);
    browser.open(Location::fromPath(root.native()));
    ready(browser);
    browser.setDefaultSort({.field = SortField::Items, .descending = true, .directoriesFirst = false});
    const auto many = idOf(browser, "many");
    const auto mid = idOf(browser, "mid");
    const auto few = idOf(browser, "few");
    TEST_CHECK(items(browser, many) == 5 && items(browser, mid) == 2 && items(browser, few) == 1);
    pumpUntil([&] {
      return position(browser, many) < position(browser, mid) && position(browser, mid) < position(browser, few);
    });
    TEST_CHECK(position(browser, few) < position(browser, idOf(browser, "file")));
  }

  // A folder that changed after the cache measured it is counted by the list's own read, and gives the same number a
  // record would.
  void aChangedFolderIsCountedByTheListsRead(const fs::path& base) {
    const auto root = base / "changed";
    tree(root);
    Gate gate;
    Rig rig(gate);
    settle(rig.cache, root);
    std::this_thread::sleep_for(kClockLag);
    say(root / "mid" / "c"); // within the second of the walk, which the nanoseconds of the etag tell apart
    BrowserController browser({}, false);
    browser.open(Location::fromPath(root.native()));
    ready(browser);
    const auto mid = idOf(browser, "mid");
    const auto many = idOf(browser, "many");
    browser.requestFolderItems(many);
    TEST_CHECK(items(browser, many) == 5);
    browser.requestFolderItems(mid);
    TEST_CHECK(!items(browser, mid)); // the record is older than the folder: no answer in the call
    pumpUntil([&] { return items(browser, mid).has_value(); });
    TEST_CHECK(items(browser, mid) == 3);
  }

  // Without a cache the list counts as before; with the cache a second list shows the same numbers.
  void bothSourcesGiveOneNumber(const fs::path& base) {
    const auto root = base / "same";
    tree(root);
    BrowserController alone({}, false);
    alone.open(Location::fromPath(root.native()));
    ready(alone);
    for (const auto* name : {"many", "mid", "few"}) {
      alone.requestFolderItems(idOf(alone, name));
    }
    pumpUntil([&] {
      return items(alone, idOf(alone, "many")) && items(alone, idOf(alone, "mid")) && items(alone, idOf(alone, "few"));
    });
    Gate gate;
    Rig rig(gate);
    settle(rig.cache, root);
    BrowserController shared({}, false);
    shared.open(Location::fromPath(root.native()));
    ready(shared);
    for (const auto* name : {"many", "mid", "few"}) {
      shared.requestFolderItems(idOf(shared, name));
      TEST_CHECK(items(shared, idOf(shared, name)) == items(alone, idOf(alone, name)));
    }
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("folder-items-shared");
  const auto& base = folder.path();
  measuredRowsAreAnsweredAtOnce(base);
  sortingAnswersEveryMeasuredFolderAtOnce(base);
  aChangedFolderIsCountedByTheListsRead(base);
  bothSourcesGiveOneNumber(base);
  std::println("folder_items_shared_test passed");
  return 0;
}
