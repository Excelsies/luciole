#include "browser/live_reach.h"
#include "browser/lookahead_columns.h"
#include "browser/workbench_model.h"
#include "event_loop/glib_poll_source.h"
#include "shared_totals_rig.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <optional>
#include <poll.h>
#include <print>
#include <string>
#include <vector>

// The columns ahead are watched folders: a change inside one reaches the row of the folder in the list above it and
// the measure of that folder, and a change two levels below a column's folder reaches the column's own row. Without a
// model, the walk of the page's folder is asked for under its gap.
namespace {
  namespace fs = std::filesystem;
  using namespace luciole::test::shared;
  using namespace std::chrono_literals;
  using luciole::BrowserController;
  using luciole::DirectoryStatus;
  using luciole::LiveReach;
  using luciole::LiveReachOptions;
  using luciole::Location;
  using luciole::LookaheadColumns;
  using luciole::WorkbenchEntry;
  using luciole::WorkbenchModel;

  constexpr std::size_t kAdded = 4096;
  constexpr std::size_t kOld = 100;
  constexpr int kQuietIterations = 25;

  Location at(const fs::path& path) { return Location::fromPath(path.native()); }

  class Pump {
  public:
    void until(const std::function<bool()>& done) {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
      while (!done()) {
        TEST_CHECK(std::chrono::steady_clock::now() < deadline);
        once();
      }
    }
    void once() {
      std::vector<pollfd> fds;
      const auto start = m_source.addPollFds(fds);
      const int requested = m_source.pollTimeoutMs();
      TEST_CHECK(::poll(fds.data(), fds.size(), requested < 0 ? 10 : std::min(requested, 10)) >= 0);
      m_source.dispatch(fds, start);
    }
    void quiet() {
      for (int i = 0; i < kQuietIterations; ++i) {
        once();
      }
    }

  private:
    GlibPollSource m_source;
  };

  // root/C/{x/g, keep}, root/D/y; the folders C and x are given a time an hour old.
  struct Tree {
    Tree() {
      put(root / "C" / "x" / "g", kOld);
      put(root / "C" / "keep", kOld);
      put(root / "D" / "y", kOld);
      for (const auto& folder : {root / "C" / "x", root / "C"}) {
        fs::last_write_time(folder, fs::file_time_type::clock::now() - std::chrono::hours(1));
      }
    }
    luciole::test::TempFolder tempFolder{"luciole-live-reach-columns"};
    fs::path root = tempFolder.path();
  };

  using Clock = std::chrono::steady_clock;

  LiveReachOptions quick(std::function<Clock::time_point()> now = {}) {
    return {
        .delay = 0ms,
        .columnDelay = 20ms,
        .mostWait = 200ms,
        .listGap = {.base = 150ms, .longest = 100ms},
        .now = std::move(now)
    };
  }

  // The page's browser and measure, and the columns that follow its folder `follow` (none for an empty name).
  struct Page {
    explicit Page(Tree& tree, const std::string& follow = "C")
        : rig(gate), model(rig.cache, {.ancestorLevels = 0}), reach(browser, quick()) {
      browser.open(at(tree.root));
      pump.until([&] { return browser.model().snapshot().status == DirectoryStatus::Ready; });
      model.setLocation(at(tree.root));
      if (!follow.empty()) {
        showColumn(tree.root / follow);
      }
      reach.attach({.model = &model, .cache = &rig.cache, .columns = &columns});
      reach.setLive(true, false);
      pump.until([&] { return model.snapshot() && !model.measuring() && (follow.empty() || columnReady()); });
      pump.quiet(); // the content types that follow the listings
    }
    void showColumn(const fs::path& folder) {
      columns.follow({.target = WorkbenchEntry{.location = at(folder), .folder = true}});
    }
    // The count the list shows for the row, once it is known.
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
    // Pumps until the list holds the facts of the row, which a sweep compares.
    void knowRow(const std::string& name) {
      pump.until([&] { return modified(browser.model(), name).has_value(); });
    }
    ~Page() { reach.attach({}); }
    Page(const Page&) = delete;
    Page& operator=(const Page&) = delete;

    bool columnReady() const {
      return columns.count() == 1 && columns.model(0).snapshot().status == DirectoryStatus::Ready;
    }
    static std::optional<std::uint64_t> modified(const luciole::DirectoryModel& model, const std::string& name) {
      for (const auto id : model.rows()) {
        if (model.entry(id)->name == name) {
          return model.entry(id)->modifiedSeconds;
        }
      }
      return std::nullopt;
    }
    double bytes(const std::string& name) const {
      const auto snapshot = model.snapshot();
      return snapshot->tree.nodes[snapshot->node(name)].bytes;
    }

    Gate gate;
    Rig rig;
    WorkbenchModel model;
    BrowserController browser{{}, false, true};
    LookaheadColumns columns{{}, false, true};
    LiveReach reach;
    Pump pump;
  };

  void aFileMadeInAShownColumnReachesTheListsRowAndTheMeasure() {
    Tree tree;
    Page page(tree);
    const auto before = page.modified(page.browser.model(), "C");
    TEST_CHECK(before.has_value());
    const double size = page.bytes("C");
    put(tree.root / "C" / "new", kAdded);
    page.pump.until([&] {
      return page.modified(page.browser.model(), "C") > before && page.bytes("C") == size + static_cast<double>(kAdded);
    });
  }

  void aFileMadeTwoLevelsBelowAColumnFolderReachesTheColumnsRow() {
    Tree tree;
    Page page(tree);
    const auto before = Page::modified(page.columns.model(0), "x");
    TEST_CHECK(before.has_value());
    put(tree.root / "C" / "x" / "new", kAdded);
    page.reach.mutated(std::vector<Location>{at(tree.root / "C" / "x" / "new")});
    page.pump.until([&] { return Page::modified(page.columns.model(0), "x") > before; });
  }

  void aHiddenPageHoldsTheChangeOfAColumn() {
    Tree tree;
    Page page(tree);
    const auto before = page.modified(page.browser.model(), "C");
    page.reach.setLive(false, false);
    put(tree.root / "C" / "new", kAdded);
    page.pump.until([&] { return page.reach.pending(); });
    page.pump.quiet();
    TEST_CHECK(page.modified(page.browser.model(), "C") == before && !page.reach.armed());
    page.reach.setLive(true, false);
    page.pump.until([&] { return page.modified(page.browser.model(), "C") > before; });
    page.pump.until([&] { return !page.reach.pending(); });
  }

  // Without a model: the page's walk is asked for, no sooner than its gap after the last.
  struct ListOnly {
    explicit ListOnly(Tree& tree) : root(at(tree.root)), reach(browser, quick([this] { return clock; })) {
      browser.open(at(tree.root));
      pump.until([&] { return browser.model().snapshot().status == DirectoryStatus::Ready; });
      reach.setListMeasure([this] { ++asked; });
      reach.setLive(true, false);
    }
    void notice(Tree& tree) { reach.mutated(std::vector<Location>{at(tree.root / "C" / "x" / "g")}); }
    // `locations` changes below the page's folder, each in a folder of its own.
    void many(Tree& tree, int locations) {
      std::vector<Location> changed;
      changed.reserve(static_cast<std::size_t>(locations));
      for (int i = 0; i < locations; ++i) {
        changed.push_back(at(tree.root / "C" / std::format("q{}", i) / "f"));
      }
      reach.mutated(changed);
    }
    Location root;
    Clock::time_point clock = Clock::now();
    BrowserController browser{{}, false, true};
    LiveReach reach;
    Pump pump;
    int asked = 0;
  };

  void theListsOwnWalkWaitsForItsGap() {
    Tree tree;
    ListOnly page(tree);
    page.notice(tree);
    page.pump.until([&] { return page.asked == 1; });
    page.reach.listWalkEnded(page.root, 0ms, false); // the walk took no time: the gap is the base
    page.notice(tree);
    page.pump.once();
    TEST_CHECK(page.asked == 1 && page.reach.pending());
    page.clock += 160ms;
    page.pump.until([&] { return page.asked == 2; });
    page.pump.until([&] { return !page.reach.pending(); });
    TEST_CHECK(!page.reach.armed());
  }

  void aListWalkThatTookTooLongIsNotAskedForAgain() {
    Tree tree;
    ListOnly page(tree);
    page.notice(tree);
    page.pump.until([&] { return page.asked == 1; });
    page.reach.listWalkEnded(page.root, 150ms, false); // longer than the limit of 100 ms
    page.notice(tree);
    page.pump.quiet();
    TEST_CHECK(page.asked == 1 && !page.reach.pending());
  }

  // A walk of the listed folder counts whoever asked for it: here the user's reload.
  void aReloadThatTookTooLongIsRecordedToo() {
    Tree tree;
    ListOnly page(tree);
    page.reach.listWalkEnded(page.root, 150ms, false);
    page.notice(tree);
    page.pump.quiet();
    TEST_CHECK(page.asked == 0 && !page.reach.pending());
  }

  // The list-only gap doubles while walks end stale.
  void aListWalkThatEndsStaleDoublesItsGap() {
    Tree tree;
    ListOnly page(tree);
    page.reach.listWalkEnded(page.root, 0ms, true); // gap 150 ms, doubled
    page.notice(tree);
    page.clock += 200ms;
    page.pump.quiet();
    TEST_CHECK(page.asked == 0 && page.reach.pending());
    page.clock += 110ms;
    page.pump.until([&] { return page.asked == 1; });
  }

  // The gap belongs to the folder: a walk that took too long in one does not stop the walks of the next.
  void aSlowWalkInOneFolderDoesNotStopTheNextFolder() {
    Tree tree;
    ListOnly page(tree);
    page.reach.listWalkEnded(page.root, 150ms, false);
    page.browser.open(at(tree.root / "C"));
    page.pump.until([&] { return page.browser.model().snapshot().location == at(tree.root / "C"); });
    page.pump.until([&] { return page.browser.model().snapshot().status == DirectoryStatus::Ready; });
    page.reach.mutated(std::vector<Location>{at(tree.root / "C" / "x" / "g")});
    page.pump.until([&] { return page.asked == 1; });
  }

  // What was held for one folder does not start the walk of the next.
  void changesHeldForOneFolderAreNotAppliedToTheNext() {
    Tree tree;
    ListOnly page(tree);
    page.reach.setLive(false, false);
    page.many(tree, 300); // more than are kept: the folder would be read as a whole
    page.browser.open(at(tree.root / "D"));
    page.pump.until([&] { return page.browser.model().snapshot().location == at(tree.root / "D"); });
    page.pump.until([&] { return page.browser.model().snapshot().status == DirectoryStatus::Ready; });
    page.reach.setLive(true, false);
    page.pump.quiet();
    TEST_CHECK(page.asked == 0 && !page.reach.pending());
  }

  // A notice that follows another starts the wait again.
  void aNoticeThatFollowsAnotherStartsTheWaitAgain() {
    Tree tree;
    ListOnly page(tree);
    LiveReach slow(page.browser, {.delay = 60ms, .listGap = {.base = 0ms}, .now = [&page] { return page.clock; }});
    slow.setListMeasure([&page] { ++page.asked; });
    slow.setLive(true, false);
    const std::vector<Location> change{at(tree.root / "C" / "x" / "g")};
    slow.mutated(change);
    page.clock += 40ms;
    slow.mutated(change); // 40 ms after the first: the wait starts again
    page.clock += 30ms;   // 70 ms after the first, 30 after the last
    page.pump.quiet();
    TEST_CHECK(page.asked == 0);
    page.clock += 40ms; // 70 ms after the last
    page.pump.until([&] { return page.asked == 1; });
  }

  // A burst of changes is applied about once per longest wait, not once per delay. On the test's clock a notice comes
  // every 20 ms from 0 to 1000 ms: the first is applied at 200 ms (the longest wait), the next notice starts a new wait
  // 20 ms later, so the applies come at 200, 420, 640 and 860 ms, and the last 60 ms after the final notice.
  void aBurstIsAppliedOncePerLongestWait() {
    Tree tree;
    ListOnly page(tree);
    auto clock = Clock::now();
    LiveReach burst(page.browser, {.delay = 60ms, .mostWait = 200ms, .listGap = {.base = 0ms}, .now = [&clock] {
                                     return clock;
                                   }});
    burst.setListMeasure([&page] { ++page.asked; });
    burst.setLive(true, false);
    const std::vector<Location> change{at(tree.root / "C" / "x" / "g")};
    for (int step = 0; step <= 50; ++step) {
      burst.mutated(change);
      page.pump.once();
      page.pump.once(); // a timer that is due now runs
      clock += 20ms;
    }
    TEST_CHECK(page.asked == 4);
    clock += 40ms; // 60 ms after the last notice
    page.pump.until([&] { return page.asked == 5; });
    page.pump.quiet();
    TEST_CHECK(page.asked == 5 && !burst.pending());
  }

  // 257 changes in the folder D do not make the column of C read its folder again.
  void aSetTooLargeForOneFolderLeavesTheOthersAlone() {
    Tree tree;
    Page page(tree);
    const auto before = Page::modified(page.columns.model(0), "x");
    TEST_CHECK(before.has_value());
    put(tree.root / "C" / "x" / "new", kAdded); // x changes, and no notice names it
    std::vector<Location> changed;
    changed.reserve(257);
    for (int i = 0; i < 257; ++i) {
      changed.push_back(at(tree.root / "D" / "z" / std::format("f{}", i)));
    }
    page.reach.mutated(changed);
    page.pump.until([&] { return !page.reach.pending(); });
    page.pump.quiet();
    TEST_CHECK(Page::modified(page.columns.model(0), "x") == before);
  }

  // A row that a sweep finds changed is measured again, as one a notice names.
  void aRowTheSweepFindsChangedIsMeasuredAgain() {
    Tree tree;
    Page page(tree, "D");
    page.knowRow("C");
    const double size = page.bytes("C");
    put(tree.root / "C" / "new", kAdded); // another program: no notice, and no column shows C
    page.pump.quiet();
    TEST_CHECK(page.bytes("C") == size);
    page.reach.focusChanged(true);
    page.pump.until([&] {
      page.reach.frame(); // the page does this once per frame
      return page.bytes("C") == size + static_cast<double>(kAdded);
    });
  }

  // A column listed after its folder changed tells the row above it, which still shows the old count.
  void aColumnThatIsListedAfterAChangeTellsTheRowAbove() {
    Tree tree;
    Page page(tree, "");
    page.pump.until([&] { return page.items("C") == 2; });
    const double size = page.bytes("C");
    put(tree.root / "C" / "new", kAdded); // no notice: the row shows 2 entries and the old size
    page.showColumn(tree.root / "C");
    page.pump.until([&] { return page.items("C") == 3 && page.bytes("C") == size + static_cast<double>(kAdded); });
  }

} // namespace

int main() {
  aFileMadeInAShownColumnReachesTheListsRowAndTheMeasure();
  aFileMadeTwoLevelsBelowAColumnFolderReachesTheColumnsRow();
  aHiddenPageHoldsTheChangeOfAColumn();
  theListsOwnWalkWaitsForItsGap();
  aListWalkThatTookTooLongIsNotAskedForAgain();
  aReloadThatTookTooLongIsRecordedToo();
  aListWalkThatEndsStaleDoublesItsGap();
  aSlowWalkInOneFolderDoesNotStopTheNextFolder();
  changesHeldForOneFolderAreNotAppliedToTheNext();
  aNoticeThatFollowsAnotherStartsTheWaitAgain();
  aBurstIsAppliedOncePerLongestWait();
  aSetTooLargeForOneFolderLeavesTheOthersAlone();
  aRowTheSweepFindsChangedIsMeasuredAgain();
  aColumnThatIsListedAfterAChangeTellsTheRowAbove();
  std::println("live-reach-columns: all checks passed");
  return 0;
}
