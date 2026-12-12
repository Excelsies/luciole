#include "browser/live_reach.h"
#include "browser/workbench_services.h"
#include "event_loop/glib_poll_source.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <optional>
#include <poll.h>
#include <print>
#include <string>
#include <vector>

// A change two levels down reaches the row of the folder that holds it: a file made in a child folder changes the
// child's Items cell, while the page's folder monitor sees nothing.
namespace {
  namespace fs = std::filesystem;
  using luciole::BrowserController;
  using luciole::DirectoryStatus;
  using luciole::EntryId;
  using luciole::LiveReach;
  using luciole::Location;

  constexpr int kQuietIterations = 50;
  constexpr int kManyChildren = 17;

  class Pump {
  public:
    void until(const std::function<bool()>& done) {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
      while (!done()) {
        TEST_CHECK(std::chrono::steady_clock::now() < deadline);
        once();
      }
    }
    void once() {
      std::vector<pollfd> fds;
      const auto start = m_source.addPollFds(fds);
      const int requested = m_source.pollTimeoutMs();
      TEST_CHECK(::poll(fds.data(), fds.size(), requested < 0 ? 20 : std::min(requested, 20)) >= 0);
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

  Location at(const fs::path& path) { return Location::fromPath(path.native()); }

  void write(const fs::path& path) {
    fs::create_directories(path.parent_path());
    std::ofstream(path) << "x";
  }

  // root/C/{a,b,c}, root/D/x and root/g00..g16/{a,b,c}.
  class Fixture {
  public:
    Fixture() {
      for (const auto* name : {"a", "b", "c"}) {
        write(path / "C" / name);
      }
      write(path / "D" / "x");
      for (int i = 0; i < kManyChildren; ++i) {
        for (const auto* name : {"a", "b", "c"}) {
          write(path / std::format("g{:02}", i) / name);
        }
      }
    }
    luciole::test::TempFolder tempFolder{"luciole-live-reach"};
    fs::path path = tempFolder.path();
    luciole::WorkbenchServices services{100'000};
    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;
  };

  // A page's browser on the fixture, with the shared folder totals installed as the application does.
  class Page {
  public:
    explicit Page(Fixture& fixture) : m_fixture(fixture) {
      fixture.services.shareFolderTotals();
      browser.open(at(fixture.path));
      pump.until([&] { return browser.model().snapshot().status == DirectoryStatus::Ready; });
    }
    EntryId row(const std::string& name) {
      const auto& model = browser.model();
      const auto found = std::ranges::find_if(model.rows(), [&](EntryId id) { return model.entry(id)->name == name; });
      TEST_CHECK(found != model.rows().end());
      return *found;
    }
    // The Items cell of the row, as the page asks for it; none until counted.
    std::optional<std::uint64_t> items(const std::string& name) {
      const auto id = row(name);
      browser.requestFolderItems(id);
      const auto* count = browser.folderItems(id);
      return count ? std::optional(count->items) : std::nullopt;
    }
    void expectItems(const std::string& name, std::uint64_t expected) {
      pump.until([&] { return items(name) == expected; });
    }

    BrowserController browser{{}, false, true};
    Pump pump;

  private:
    Fixture& m_fixture;
  };

  void aFileMadeInAChildUpdatesTheChildsItemsCell() {
    Fixture fixture;
    Page page(fixture);
    LiveReach reach(page.browser);
    reach.setLive(true, false);
    page.expectItems("C", 3);
    write(fixture.path / "C" / "new");
    page.pump.quiet();
    TEST_CHECK(page.items("C") == 3); // the monitor of the page's folder does not see it
    const std::vector<Location> changed{at(fixture.path / "C" / "new")};
    reach.mutated(changed);
    page.expectItems("C", 4);
    page.expectItems("D", 1);
    page.pump.until([&] { return !reach.pending(); });
    TEST_CHECK(!reach.armed());
  }

  void aChangeInTheFolderItselfOrItsDirectChildNamesNothing() {
    Fixture fixture;
    Page page(fixture);
    LiveReach reach(page.browser);
    reach.setLive(true, false);
    const std::vector<Location> changed{at(fixture.path / "C"), at(fixture.path / "top"), at(fixture.path)};
    reach.mutated(changed);
    TEST_CHECK(!reach.pending() && !reach.armed());
  }

  void aChangeWaitsWhileThePageIsHiddenOrDeferred() {
    for (const bool hidden : {true, false}) {
      Fixture fixture;
      Page page(fixture);
      LiveReach reach(page.browser);
      reach.setLive(!hidden, hidden ? false : true);
      page.expectItems("C", 3);
      write(fixture.path / "C" / "new");
      const std::vector<Location> changed{at(fixture.path / "C" / "new")};
      reach.mutated(changed);
      page.pump.quiet();
      TEST_CHECK(reach.pending() && page.items("C") == 3);
      TEST_CHECK(!reach.armed()); // waiting costs no timer
      reach.setLive(true, false);
      page.expectItems("C", 4);
      page.pump.until([&] { return !reach.pending(); });
    }
  }

  void aPageThatShowsAgainAppliesWhatWaited() {
    Fixture fixture;
    Page page(fixture);
    LiveReach reach(page.browser);
    reach.setLive(false, false);
    page.expectItems("C", 3);
    write(fixture.path / "C" / "new");
    reach.mutated(std::vector<Location>{at(fixture.path / "C" / "new")});
    page.pump.quiet();
    TEST_CHECK(page.items("C") == 3);
    reach.refreshIfStale(); // still hidden: nothing is applied
    page.pump.quiet();
    TEST_CHECK(page.items("C") == 3);
    reach.setLive(true, false);
    reach.refreshIfStale();
    page.expectItems("C", 4);
  }

  void moreThanSixteenChildrenReadTheFolderAgain() {
    Fixture fixture;
    Page page(fixture);
    LiveReach reach(page.browser);
    reach.setLive(true, false);
    std::vector<Location> changed;
    for (int i = 0; i < kManyChildren; ++i) {
      const auto name = std::format("g{:02}", i);
      page.expectItems(name, 3);
      write(fixture.path / name / "new");
      changed.push_back(at(fixture.path / name / "new"));
    }
    reach.mutated(changed);
    for (int i = 0; i < kManyChildren; ++i) {
      page.expectItems(std::format("g{:02}", i), 4);
    }
  }

  void aTransferNoticeReachesTheSameRows() {
    Fixture fixture;
    Page page(fixture);
    LiveReach reach(page.browser);
    reach.setLive(true, false);
    page.expectItems("C", 3);
    write(fixture.path / "C" / "new");
    std::vector<luciole::TransferResult> results;
    results.emplace_back(at(fixture.path / "elsewhere" / "src"), luciole::TransferOutcome::Copied);
    results.back().destination = at(fixture.path / "C" / "new");
    reach.mutated(results);
    page.expectItems("C", 4);
  }
} // namespace

int main() {
  aFileMadeInAChildUpdatesTheChildsItemsCell();
  aChangeInTheFolderItselfOrItsDirectChildNamesNothing();
  aChangeWaitsWhileThePageIsHiddenOrDeferred();
  aPageThatShowsAgainAppliesWhatWaited();
  moreThanSixteenChildrenReadTheFolderAgain();
  aTransferNoticeReachesTheSameRows();
  std::println("live-reach: all checks passed");
  return 0;
}
