#include "browser/live_reach.h"
#include "browser/workbench_model.h"
#include "live_reach_pump.h"
#include "shared_totals_rig.h"
#include "temp_folder.h"
#include "test_check.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <print>
#include <string>
#include <utility>
#include <vector>

// What the check of the folder's rows reads and follows: the rows a sweep read are followed until their stamp
// differs, the check belongs to the folder it was made in, it uses the thirty seconds only when it read rows, and a
// view that shows the rows (the Workbench mounted, the List entered) makes the same check once, whatever the gap.
namespace {
  namespace fs = std::filesystem;
  using namespace luciole::test::shared;
  using namespace std::chrono_literals;
  using luciole::BrowserController;
  using luciole::DirectoryStatus;
  using luciole::LiveReach;
  using luciole::LiveReachOptions;
  using luciole::Location;
  using luciole::WorkbenchModel;
  using luciole::test::Pump;
  using Clock = std::chrono::steady_clock;

  constexpr std::size_t kAdded = 4096;
  constexpr std::size_t kOld = 100;

  Location at(const fs::path& path) { return Location::fromPath(path.native()); }

  void aged(const fs::path& folder, std::chrono::hours hours) {
    fs::last_write_time(folder, fs::file_time_type::clock::now() - hours);
  }

  // root/C/x/g, root/D/y: the folders C and D are an hour old, so that a new file changes them.
  struct Tree {
    Tree() {
      put(root / "C" / "x" / "g", kOld);
      put(root / "D" / "y", kOld);
      aged(root / "C", 1h);
      aged(root / "D", 1h);
    }
    luciole::test::TempFolder tempFolder{"luciole-live-reach-sweep"};
    fs::path root = tempFolder.path();
  };

  LiveReachOptions options(const Clock::time_point& clock) {
    return {
        .delay = 0ms,
        .listGap = {.base = 0ms},
        .now = [&clock] { return clock; },
    };
  }

  // What the listing knows of a row of the page's folder, which a check compares.
  std::optional<std::uint64_t> modified(const BrowserController& browser, const std::string& name) {
    for (const auto id : browser.model().rows()) {
      if (browser.model().entry(id)->name == name) {
        return browser.model().entry(id)->modifiedSeconds;
      }
    }
    return std::nullopt;
  }

  // The listing reads the row again, as its folder's monitor or a column does when it sees the row change.
  void reread(BrowserController& browser, const Location& folder, const std::string& name) {
    browser.notifyLocationsChanged(
        [&](const Location& location, const luciole::DirectorySession&, bool) {
          const bool here = location == folder;
          return luciole::LocationImpact{
              .affected = here,
              .fullRefresh = false,
              .directChildren = here ? std::vector{name} : std::vector<std::string>{}
          };
        },
        true, false, true
    );
  }

  // The page's folder with the Workbench's model and its measure.
  struct ModelPage {
    explicit ModelPage(Tree& tree) : root(at(tree.root)), rig(gate), model(rig.cache, {.ancestorLevels = 0}) {
      browser.open(root);
      pump.until([&] { return browser.model().snapshot().status == DirectoryStatus::Ready; });
      model.setLocation(root);
      attach();
      reach.setLive(true, false);
      pump.until([&] { return model.snapshot() && !model.measuring(); });
      pump.until([&] { return modified(browser, "C") && modified(browser, "D"); });
      settle();
    }
    ~ModelPage() { reach.attach({}); }
    ModelPage(const ModelPage&) = delete;
    ModelPage& operator=(const ModelPage&) = delete;

    // The listing publishes nothing more by itself: the facts and content types that follow it have come.
    void settle() {
      auto seen = browser.model().snapshot().generation;
      pump.until([&] {
        pump.quiet(20);
        const auto now = browser.model().snapshot().generation;
        return std::exchange(seen, now) == now;
      });
    }
    void attach() { reach.attach({.model = &model, .cache = &rig.cache, .columns = nullptr}); }
    double bytes(const std::string& name) const {
      const auto snapshot = model.snapshot();
      return snapshot->tree.nodes[snapshot->node(name)].bytes;
    }
    bool walkedAlone(const fs::path& folder) { return rig.cache.own(at(folder)).table != nullptr; }

    Location root;
    Clock::time_point clock = Clock::now();
    Gate gate;
    Rig rig;
    WorkbenchModel model;
    BrowserController browser{{}, false, true};
    LiveReach reach{browser, options(clock)};
    Pump pump{[this] { reach.frame(); }}; // the page does this once per frame
  };

  // The page's folder with no model: the page's own walk is asked for through `asked`.
  struct ListPage {
    explicit ListPage(const std::optional<fs::path>& open = std::nullopt, luciole::SortOptions sort = {})
        : browser(sort, false, true) {
      reach.setListMeasure([this] { ++asked; });
      reach.setLive(true, false);
      if (open) {
        enter(*open);
      }
    }
    void enter(const fs::path& folder) {
      browser.open(at(folder));
      pump.until([&] {
        return browser.model().snapshot().location == at(folder)
            && browser.model().snapshot().status == DirectoryStatus::Ready;
      });
    }
    void know(const std::string& name) {
      pump.until([&] { return modified(browser, name).has_value(); });
    }

    // What the row's Items cell shows now, asking for it as a bound row does.
    std::optional<std::uint64_t> items(const std::string& name) {
      for (const auto id : browser.model().rows()) {
        if (browser.model().entry(id)->name == name) {
          browser.requestFolderItems(id);
          const auto* count = browser.folderItems(id);
          return count ? std::optional(count->items) : std::nullopt;
        }
      }
      return std::nullopt;
    }

    Clock::time_point clock = Clock::now();
    BrowserController browser;
    LiveReach reach{browser, options(clock)};
    bool framing = true; // false while the page draws no frame
    Pump pump{[this] {
      if (framing) {
        reach.frame();
      }
    }};
    int asked = 0;
  };

  // A row the check read stays followed while its stamp is the same, whatever else the listing publishes.
  void aRowStaysFollowedUntilItsStampDiffers() {
    Tree tree;
    ModelPage page(tree);
    const double c = page.bytes("C");
    const double d = page.bytes("D");
    put(tree.root / "D" / "new", kAdded);
    page.reach.focusChanged(true); // C and D are read again; only D differs
    page.pump.until([&] { return page.bytes("D") == d + static_cast<double>(kAdded); });
    TEST_CHECK(page.bytes("C") == c);
    put(tree.root / "C" / "new", kAdded);
    reread(page.browser, page.root, "C");
    page.pump.until([&] { return page.bytes("C") == c + static_cast<double>(kAdded); });
  }

  void aRowIsFollowedNoLongerThanTheWindowOfTheCheck() {
    Tree tree;
    ModelPage page(tree);
    const double c = page.bytes("C");
    page.reach.focusChanged(true);
    page.clock += 11s; // the window is ten seconds
    page.pump.quiet(5);
    put(tree.root / "C" / "new", kAdded);
    reread(page.browser, page.root, "C");
    page.pump.quiet(40);
    TEST_CHECK(page.bytes("C") == c && !page.walkedAlone(tree.root / "C"));
  }

  // root/P and root/Q hold the same names, a different time apart.
  struct Twin {
    Twin() {
      for (const auto* folder : {"P", "Q"}) {
        for (const auto* name : {"src", "build"}) {
          put(root / folder / name / "a", kOld);
        }
      }
      for (const auto* name : {"src", "build"}) {
        aged(root / "P" / name, 1h);
        aged(root / "Q" / name, 2h);
      }
    }
    luciole::test::TempFolder tempFolder{"luciole-live-reach-twin"};
    fs::path root = tempFolder.path();
  };

  // Rows read in one folder are not compared with the rows of another that have the same names.
  void anotherFolderIsNotComparedWithTheLastSweep() {
    Twin twin;
    ListPage page(twin.root / "P");
    page.know("src");
    page.know("build");
    page.pump.quiet(); // the facts of both rows are loaded
    page.reach.focusChanged(true);
    page.framing = false; // the other folder is listed with its facts before the page draws a frame
    page.enter(twin.root / "Q");
    page.know("src");
    page.know("build");
    page.pump.quiet();
    page.framing = true;
    page.pump.quiet(40);
    TEST_CHECK(page.asked == 0);
  }

  // A return that finds no rows reads nothing, so it does not use up the thirty seconds.
  void aCheckThatReadNoRowsLeavesTheGapAlone() {
    Tree tree;
    ListPage page;
    page.reach.focusChanged(true); // the page lists nothing yet
    page.enter(tree.root);
    page.know("C");
    put(tree.root / "C" / "new", kAdded);
    page.reach.focusChanged(true);
    page.pump.until([&] { return page.asked == 1; });
  }

  // The view shows the rows again after a change another program made while it showed none.
  void aMountedViewReadsRowsThatChangedMeanwhile() {
    Tree tree;
    ModelPage page(tree);
    const double c = page.bytes("C");
    page.reach.setSuspended(true); // Columns view
    page.reach.attach({});
    put(tree.root / "C" / "new", kAdded);
    page.reach.setSuspended(false);
    page.attach();
    page.pump.quiet(40);
    TEST_CHECK(page.bytes("C") == c); // nothing reads the row by itself
    page.reach.viewShown();
    page.pump.until([&] { return page.bytes("C") == c + static_cast<double>(kAdded); });
  }

  void aShownViewWithNothingChangedWalksNothing() {
    Tree tree;
    ModelPage page(tree);
    const double c = page.bytes("C");
    page.reach.viewShown();
    page.pump.quiet(60);
    TEST_CHECK(!page.walkedAlone(tree.root / "C") && !page.walkedAlone(tree.root / "D"));
    TEST_CHECK(page.bytes("C") == c && !page.model.measuring());
    TEST_CHECK(!page.reach.pending() && !page.reach.armed());
  }

  // The check of a shown view is not held back by the thirty seconds of the focus return, and it starts them over.
  void aShownViewIgnoresTheGapAndRestartsIt() {
    Tree tree;
    ModelPage page(tree);
    const double c = page.bytes("C");
    const double d = page.bytes("D");
    page.reach.focusChanged(true); // reads the rows: nothing changed
    page.pump.quiet(10);
    page.clock += 29s;
    put(tree.root / "C" / "new", kAdded);
    page.reach.viewShown();
    page.pump.until([&] { return page.bytes("C") == c + static_cast<double>(kAdded); });
    page.clock += 2s;
    put(tree.root / "D" / "new", kAdded);
    page.reach.focusChanged(true); // two seconds after the last check: nothing is read
    page.pump.quiet(40);
    TEST_CHECK(page.bytes("D") == d);
    page.clock += 30s;
    page.reach.focusChanged(true);
    page.pump.until([&] { return page.bytes("D") == d + static_cast<double>(kAdded); });
  }

  // Entering views in quick succession reads the rows once; a second or two later it reads them again.
  void viewsEnteredInQuickSuccessionReadTheRowsOnce() {
    Tree tree;
    ModelPage page(tree);
    const double c = page.bytes("C");
    page.reach.viewShown();
    page.pump.quiet(10);
    page.clock += 1s;
    put(tree.root / "C" / "new", kAdded);
    page.reach.viewShown(); // less than the floor after the last check: nothing is read
    page.pump.quiet(40);
    TEST_CHECK(page.bytes("C") == c);
    page.clock += 2s;
    page.reach.viewShown();
    page.pump.until([&] { return page.bytes("C") == c + static_cast<double>(kAdded); });
  }

  void aShownViewInColumnsReadsNothing() {
    Tree tree;
    ModelPage page(tree);
    const double c = page.bytes("C");
    page.reach.setSuspended(true);
    put(tree.root / "C" / "new", kAdded);
    page.reach.viewShown();
    page.pump.quiet(40);
    page.reach.setSuspended(false); // what was asked while the Columns view showed is gone
    page.pump.quiet(40);
    TEST_CHECK(page.bytes("C") == c);
  }

  void aShownViewWhileHiddenReadsWhenThePageShows() {
    Tree tree;
    ModelPage page(tree);
    const double c = page.bytes("C");
    page.reach.setLive(false, false);
    put(tree.root / "C" / "new", kAdded);
    page.reach.viewShown();
    page.pump.quiet(40);
    TEST_CHECK(page.bytes("C") == c && !page.reach.armed());
    page.reach.setLive(true, false);
    page.pump.until([&] { return page.bytes("C") == c + static_cast<double>(kAdded); });
  }

  // The Workbench mounts with a model of its own over the cache the page's last one filled: a table of the folder
  // older than the change is what its first picture shows.
  struct Mounted {
    Mounted(ModelPage& page, const Tree& tree) : model(page.rig.cache, {.ancestorLevels = 0}) {
      page.reach.setSuspended(true); // Columns view: nothing follows the change made now
      page.reach.attach({});
      put(tree.root / "C" / "new", kAdded);
      page.reach.setSuspended(false);
      page.reach.attach({.model = &model, .cache = &page.rig.cache, .columns = nullptr});
    }
    double bytes(const std::string& name) const {
      const auto snapshot = model.snapshot();
      return snapshot->tree.nodes[snapshot->node(name)].bytes;
    }
    WorkbenchModel model;
  };

  // The check finds the changed row before the model has a picture: the child is measured once it has one.
  void aChangeFoundBeforeTheModelHasAPictureIsMeasuredWhenItHas() {
    Tree tree;
    ModelPage page(tree);
    const double c = page.bytes("C");
    Mounted mounted(page, tree);
    page.reach.viewShown();
    page.pump.quiet(60); // the listing publishes the new row, the model has no picture
    TEST_CHECK(!mounted.model.snapshot());
    TEST_CHECK(page.reach.pending()); // the change was found and is kept for the model's first picture
    mounted.model.setLocation(page.root);
    page.pump.until([&] { return mounted.model.snapshot() != nullptr; });
    page.pump.until([&] { return mounted.bytes("C") == c + static_cast<double>(kAdded); });
    page.pump.until([&] { return !page.reach.pending(); });
  }

  // The first picture comes from the cached table, older than the change: the changed child is measured again.
  void aChangeFoundAfterAPictureFromAnOlderTableIsMeasured() {
    Tree tree;
    ModelPage page(tree);
    const double c = page.bytes("C");
    Mounted mounted(page, tree);
    mounted.model.setLocation(page.root);
    page.pump.until([&] { return mounted.model.snapshot() != nullptr; });
    TEST_CHECK(mounted.bytes("C") == c); // the older table
    page.reach.viewShown();
    page.pump.until([&] { return mounted.bytes("C") == c + static_cast<double>(kAdded); });
  }

  // The List has no model: a row that changed meanwhile asks for the page's own walk, and an unchanged one does not.
  void theListEnteredAfterAnOutsideChangeAsksForItsWalk() {
    Tree tree;
    ListPage page(tree.root);
    page.know("C");
    page.know("D");
    page.reach.viewShown();
    page.pump.quiet(40);
    TEST_CHECK(page.asked == 0);
    page.clock += 3s; // past the floor between two checks
    put(tree.root / "C" / "new", kAdded);
    page.reach.viewShown();
    page.pump.until([&] { return page.asked == 1; });
  }

  // The check finds a change below a row, and its Items and Size cells follow, whatever the list is sorted by.
  void aChangeBelowARowIsFoundWhateverTheSort(luciole::SortOptions sort) {
    Tree tree;
    ListPage page(tree.root, sort);
    page.know("C");
    page.know("D");
    page.pump.until([&] { return page.items("C") == 1 && page.items("D") == 1; });
    put(tree.root / "C" / "new", kAdded);
    page.reach.focusChanged(true);
    page.pump.until([&] { return page.asked == 1 && page.items("C") == 2; });
    TEST_CHECK(page.items("D") == 1);
  }
} // namespace

int main() {
  aRowStaysFollowedUntilItsStampDiffers();
  aRowIsFollowedNoLongerThanTheWindowOfTheCheck();
  anotherFolderIsNotComparedWithTheLastSweep();
  aCheckThatReadNoRowsLeavesTheGapAlone();
  aMountedViewReadsRowsThatChangedMeanwhile();
  aShownViewWithNothingChangedWalksNothing();
  aShownViewIgnoresTheGapAndRestartsIt();
  viewsEnteredInQuickSuccessionReadTheRowsOnce();
  aShownViewInColumnsReadsNothing();
  aShownViewWhileHiddenReadsWhenThePageShows();
  theListEnteredAfterAnOutsideChangeAsksForItsWalk();
  aChangeBelowARowIsFoundWhateverTheSort({});
  aChangeBelowARowIsFoundWhateverTheSort({.field = luciole::SortField::Items});
  aChangeFoundBeforeTheModelHasAPictureIsMeasuredWhenItHas();
  aChangeFoundAfterAPictureFromAnOlderTableIsMeasured();
  std::println("live-reach-sweep: all checks passed");
  return 0;
}
