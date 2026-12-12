#include "browser/live_reach.h"
#include "browser/lookahead_columns.h"
#include "browser/workbench_model.h"
#include "event_loop/glib_poll_source.h"
#include "shared_totals_rig.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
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

  LiveReachOptions quick() {
    return {.delay = 0ms, .columnDelay = 20ms, .mostWait = 200ms, .listGap = {.base = 150ms, .longest = 100ms}};
  }

  // The page's browser and measure, and the columns that follow its folder C.
  struct Page {
    explicit Page(Tree& tree) : rig(gate), model(rig.cache, {.ancestorLevels = 0}), reach(browser, quick()) {
      browser.open(at(tree.root));
      pump.until([&] { return browser.model().snapshot().status == DirectoryStatus::Ready; });
      model.setLocation(at(tree.root));
      columns.follow({.target = WorkbenchEntry{.location = at(tree.root / "C"), .folder = true}});
      reach.attach({.model = &model, .cache = &rig.cache, .columns = &columns});
      reach.setLive(true, false);
      pump.until([&] { return model.snapshot() && !model.measuring() && columnReady(); });
      pump.quiet(); // the content types that follow the listings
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
    explicit ListOnly(Tree& tree) : reach(browser, quick()) {
      browser.open(at(tree.root));
      pump.until([&] { return browser.model().snapshot().status == DirectoryStatus::Ready; });
      reach.setListMeasure([this] { ++asked; });
      reach.setLive(true, false);
    }
    void notice(Tree& tree) { reach.mutated(std::vector<Location>{at(tree.root / "C" / "x" / "g")}); }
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
    page.reach.listWalkEnded(); // the walk took no time: the gap is the base
    const auto ended = std::chrono::steady_clock::now();
    page.notice(tree);
    page.pump.once();
    TEST_CHECK(page.asked == 1 && page.reach.pending());
    page.pump.until([&] { return page.asked == 2; });
    TEST_CHECK(std::chrono::steady_clock::now() - ended >= 150ms);
    page.pump.until([&] { return !page.reach.pending(); });
    TEST_CHECK(!page.reach.armed());
  }

  void aListWalkThatTookTooLongIsNotAskedForAgain() {
    Tree tree;
    ListOnly page(tree);
    page.notice(tree);
    page.pump.until([&] { return page.asked == 1; });
    const auto until = std::chrono::steady_clock::now() + 150ms; // longer than the limit of 100 ms
    page.pump.until([&] { return std::chrono::steady_clock::now() >= until; });
    page.reach.listWalkEnded();
    page.notice(tree);
    page.pump.quiet();
    TEST_CHECK(page.asked == 1 && !page.reach.pending());
  }
} // namespace

int main() {
  aFileMadeInAShownColumnReachesTheListsRowAndTheMeasure();
  aFileMadeTwoLevelsBelowAColumnFolderReachesTheColumnsRow();
  aHiddenPageHoldsTheChangeOfAColumn();
  theListsOwnWalkWaitsForItsGap();
  aListWalkThatTookTooLongIsNotAskedForAgain();
  std::println("live-reach-columns: all checks passed");
  return 0;
}
