#include "browser/browser_controller.h"
#include "held_check.h"
#include "live_reach_pump.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <print>
#include <string>
#include <unistd.h>
#include <vector>

// A row keeps its Items count while the recount of its changed folder is queued, and a recount that was dropped
// (the sort left Items, the running count was cancelled, a location was released) comes back by itself or when the
// row asks again: the number never stays wrong at rest. The count a row keeps is read through folderItems() only, as
// a row that is not asking would read it. Past the bound the rows on screen are kept first.
namespace {
  namespace fs = std::filesystem;
  using namespace std::chrono_literals;
  using luciole::BrowserController;
  using luciole::DirectoryStatus;
  using luciole::EntryId;
  using luciole::Location;
  using luciole::test::HeldCheck;
  using luciole::test::Pump;

  Location at(const fs::path& path) { return Location::fromPath(path.native()); }

  void write(const fs::path& path) {
    fs::create_directories(path.parent_path());
    std::ofstream(path) << "x";
  }

  // root/X/{a,b,c}, root/Y/{a,b,c}, with folder times an hour old so that a new file changes them.
  class Page {
  public:
    explicit Page(luciole::SortOptions sort = {}, int folders = 0)
        : browser(sort, false, true, {}, [hold = m_hold](const std::string& path) { return hold->check(path); }) {
      for (const auto& name : names(folders)) {
        for (const auto* file : {"a", "b", "c"}) {
          write(root / name / file);
        }
        fs::last_write_time(root / name, fs::file_time_type::clock::now() - 1h);
      }
      browser.open(at(root));
      pump.until([&] { return browser.model().snapshot().status == DirectoryStatus::Ready; });
      if (sort.field == luciole::SortField::Items) {
        pump.until([&] { return allCounted(folders); });
      }
    }
    static std::vector<std::string> names(int folders) {
      std::vector<std::string> found;
      if (folders == 0) {
        return {"X", "Y"};
      }
      found.reserve(static_cast<std::size_t>(folders));
      for (int i = 0; i < folders; ++i) {
        found.push_back(std::format("g{:02}", i));
      }
      return found;
    }
    bool allCounted(int folders) {
      return std::ranges::all_of(names(folders), [&](const auto& name) { return items(name).has_value(); });
    }
    EntryId id(const std::string& name) {
      for (const auto& entry : browser.model().snapshot().entries) {
        if (entry.name == name) {
          return entry.id;
        }
      }
      TEST_CHECK(false);
      return 0;
    }
    bool listed(const std::string& name) {
      return std::ranges::any_of(browser.model().snapshot().entries, [&](const auto& e) { return e.name == name; });
    }
    // What the row shows now; nothing is asked for.
    std::optional<std::uint64_t> items(const std::string& name) {
      const auto* count = browser.folderItems(id(name));
      return count ? std::optional(count->items) : std::nullopt;
    }
    void ask(const std::string& name) { browser.requestFolderItems(id(name)); }
    void count(const std::vector<std::string>& which) {
      for (const auto& name : which) {
        ask(name);
      }
      pump.until([&] { return std::ranges::all_of(which, [&](const auto& name) { return items(name).has_value(); }); });
    }
    // A file is made in the folder and the listing reads that row again, as a sweep does.
    void change(const std::vector<std::string>& which, const std::string& file = "new") {
      std::vector<std::optional<std::string>> before;
      for (const auto& name : which) {
        before.push_back(browser.model().entry(id(name))->etag());
        write(root / name / file);
      }
      browser.notifyLocationsChanged(
          [&](const Location& location, const luciole::DirectorySession&, bool) {
            const bool here = location == at(root);
            return luciole::LocationImpact{
                .affected = here, .fullRefresh = false, .directChildren = here ? which : std::vector<std::string>{}
            };
          },
          true, false, true
      );
      pump.until([&] {
        for (std::size_t i = 0; i < which.size(); ++i) {
          if (browser.model().entry(id(which[i]))->etag() == before[i]) {
            return false;
          }
        }
        return true;
      });
    }

    std::shared_ptr<HeldCheck> hold() const { return m_hold; }
    luciole::test::TempFolder tempFolder{"luciole-folder-items-keep"};
    fs::path root = tempFolder.path();
    Pump pump;

  private:
    std::shared_ptr<HeldCheck> m_hold = std::make_shared<HeldCheck>();

  public:
    BrowserController browser;
  };

  // X is recounted (held running) and Y's recount waits behind it; `clear` drops the queue. Y's new count must come
  // back with no further publish: by itself, or, when `bind`, when the row asks again.
  void aDroppedRecountIsQueuedAgain(
      luciole::SortOptions sort, const std::function<void(Page&)>& clear, bool xSurvives, bool bind
  ) {
    Page page(sort);
    page.count({"X", "Y"});
    page.hold()->on("X");
    page.change({"X"});
    page.pump.until([&] { return page.hold()->entered(); });
    page.change({"Y"});
    TEST_CHECK(page.items("Y") == 3); // the old number stays on screen while the recount waits
    clear(page);
    page.hold()->release();
    page.pump.quiet();
    if (bind) {
      page.ask("Y");
    }
    page.pump.until([&] { return page.items("Y") == 4; });
    if (xSurvives) {
      page.ask("X");
      page.pump.until([&] { return page.items("X") == 4; });
    }
  }

  // A folder that changes while its first count runs: the count that lands was started under the older listing, so
  // it is not current for the new one, the row keeps its number, and the next ask counts again.
  void aFolderChangedDuringItsCountIsCountedAgain() {
    Page page;
    page.hold()->on("X");
    page.ask("X");
    page.pump.until([&] { return page.hold()->entered(); });
    page.change({"X"}, "new"); // the listing moves on while the count is held
    page.hold()->letPass();
    page.pump.until([&] { return page.items("X").has_value(); });
    page.pump.until([&] {
      page.ask("X");
      TEST_CHECK(page.items("X").has_value()); // the cell is never blank
      return page.hold()->entries() == 2;
    });
    page.hold()->release();
    page.pump.until([&] { return page.items("X") == 4; });
  }

  // A recount that fails (the folder became unreadable) leaves the old number on the cell, not blank; the row asks
  // again by itself later, and a count that keeps failing is not repeated back to back.
  void aRecountThatFailsKeepsTheOldNumberAndIsAskedAgainLater() {
    if (::geteuid() == 0) {
      std::println("recount that fails: skipped, mode 000 does not stop the superuser");
      return;
    }
    Page page;
    page.count({"X", "Y"});
    page.hold()->on("X");
    page.change({"X"});
    page.pump.until([&] { return page.hold()->entered(); });
    fs::permissions(page.root / "X", fs::perms::none);
    page.hold()->letPass();
    const auto failedAt = std::chrono::steady_clock::now();
    page.pump.until([&] {
      page.ask("X");
      TEST_CHECK(page.items("X") == 3); // the old number stays, never blank
      return std::chrono::steady_clock::now() - failedAt >= 1500ms;
    });
    TEST_CHECK(page.hold()->entries() == 1); // the failed count was not repeated back to back
    fs::permissions(page.root / "X", fs::perms::owner_all);
    page.hold()->release();
    page.pump.until([&] {
      page.ask("X");
      TEST_CHECK(page.items("X").has_value());
      return page.items("X") == 4;
    });
  }

  void aRecountDroppedByTheRunningCountsFolderLeavingIsQueuedAgain() {
    aDroppedRecountIsQueuedAgain(
        {},
        [](Page& page) {
          fs::remove_all(page.root / "X");
          page.pump.until([&] { return !page.listed("X"); });
        },
        false, false
    );
  }

  void aRecountDroppedByTheSortLeavingItemsIsQueuedAgain() {
    aDroppedRecountIsQueuedAgain(
        {.field = luciole::SortField::Items},
        [](Page& page) {
          page.browser.setDefaultSort({.field = luciole::SortField::Name});
          page.pump.quiet();
        },
        true, true
    );
  }

  void aRecountDroppedByReleasingALocationIsQueuedAgain() {
    aDroppedRecountIsQueuedAgain(
        {}, [](Page& page) { page.browser.releaseLocation(at(page.root / "X")); }, false, true
    );
  }

  // Past the bound of kept recounts per publish the rows are dropped as before: no stale number waits for a count
  // that nothing asked for, and the folders that are not asked for again are not counted.
  void keptRecountsPerPublishAreBounded() {
    constexpr int kFolders = 40;
    constexpr int kBound = 32;
    Page page({}, kFolders);
    const auto names = Page::names(kFolders);
    for (const auto& name : names) {
      page.ask(name);
    }
    page.pump.until([&] { return page.allCounted(kFolders); });
    page.hold()->on("*");
    page.change(names);
    const auto shown = [&] {
      return std::ranges::count_if(names, [&](const auto& name) { return page.items(name).has_value(); });
    };
    TEST_CHECK(shown() == kBound);
    page.hold()->release();
    page.pump.until([&] {
      return std::ranges::count_if(names, [&](const auto& name) { return page.items(name) == 4; }) == kBound;
    });
    page.pump.quiet();
    TEST_CHECK(shown() == kBound);
  }

  // More changed counts than the bound: the rows on screen are the ones kept, and their recounts run first, ahead
  // of the kept rows off screen and of an on-screen row that was queued earlier but never counted (`late`). Another
  // folder (`blocker`) holds the count while the listing changes, so `late` waits in the queue.
  void keptRecountsAreTheRowsOnScreen() {
    constexpr int kFolders = 100;
    constexpr int kOnScreen = 10;
    Page page({}, kFolders);
    const auto names = Page::names(kFolders);
    const std::vector<std::string> onScreen(names.end() - kOnScreen, names.end());
    const auto& blocker = names.front();
    const auto& late = onScreen.front();
    std::vector<std::string> changed;
    for (const auto& name : names) {
      if (name != blocker && name != late) {
        page.ask(name);
        changed.push_back(name);
      }
    }
    page.pump.until([&] {
      return std::ranges::all_of(changed, [&](const auto& name) { return page.items(name).has_value(); });
    });
    std::vector<luciole::EntryId> ids;
    ids.reserve(onScreen.size());
    for (const auto& name : onScreen) {
      ids.push_back(page.id(name));
    }
    page.browser.setVisibleEntries(ids);
    page.hold()->on("*");
    page.ask(blocker);
    page.pump.until([&] { return page.hold()->entered(); });
    page.ask(late);
    page.change(changed);
    for (const auto& name : onScreen) {
      TEST_CHECK(name == late ? !page.items(name) : page.items(name) == 3);
    }
    page.hold()->release();
    const auto recounted = [&](const std::string& name) {
      return page.items(name) == 4 || (name == late && page.items(name) == 3);
    };
    const auto shownDone = [&] { return std::ranges::all_of(onScreen, recounted); };
    page.pump.until([&] {
      // Checked after every main-loop turn: no row off screen is recounted before the rows on screen.
      const bool offScreenDone = std::ranges::any_of(changed, [&](const auto& name) {
        return !std::ranges::contains(onScreen, name) && page.items(name) == 4;
      });
      TEST_CHECK(!offScreenDone || shownDone());
      return shownDone();
    });
  }
} // namespace

int main() {
  aFolderChangedDuringItsCountIsCountedAgain();
  aRecountThatFailsKeepsTheOldNumberAndIsAskedAgainLater();
  aRecountDroppedByTheRunningCountsFolderLeavingIsQueuedAgain();
  aRecountDroppedByTheSortLeavingItemsIsQueuedAgain();
  aRecountDroppedByReleasingALocationIsQueuedAgain();
  keptRecountsPerPublishAreBounded();
  keptRecountsAreTheRowsOnScreen();
  std::println("folder-items-keep: all checks passed");
  return 0;
}
