#include "browser/lookahead_columns.h"
#include "event_loop/glib_poll_source.h"
#include "fs/directory_session.h"
#include "fs/transfer_types.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <poll.h>
#include <print>
#include <string>
#include <utility>
#include <vector>

// The columns ahead follow the page's polling: a folder with no live monitor (a network or userspace-server folder)
// is probed while the page is live and not while it is hidden or deferred, and a listing that is kept, not shown,
// is never probed. A real local folder stands in for it through upstream's own probe policy.
namespace {
  namespace fs = std::filesystem;
  using luciole::DirectoryModel;
  using luciole::DirectorySession;
  using luciole::DirectoryStatus;
  using luciole::Location;
  using luciole::LookaheadColumns;
  using luciole::WorkbenchEntry;

  constexpr int kQuietIterations = 50;

  class Fixture {
  public:
    Fixture() {
      fs::create_directories(path / "a");
      fs::create_directories(path / "b");
      std::ofstream(path / "a" / "one.txt") << "one";
      std::ofstream(path / "b" / "two.txt") << "two";
      std::ofstream(path / "plain.txt") << "plain";
    }
    WorkbenchEntry folder(const fs::path& relative) const {
      return {.location = Location::fromPath((path / relative).native()), .folder = true};
    }
    WorkbenchEntry file(const fs::path& relative) const {
      return {.location = Location::fromPath((path / relative).native()), .folder = false};
    }

    luciole::test::TempFolder tempFolder{"luciole-lookahead-live"};
    fs::path path = tempFolder.path();
  };

  class Pump {
  public:
    void until(const std::function<bool()>& done) {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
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
    void settled(const LookaheadColumns& columns) {
      until([&] {
        for (std::size_t i = 0; i < columns.count(); ++i) {
          if (columns.model(i).snapshot().status != DirectoryStatus::Ready) {
            return false;
          }
        }
        return true;
      });
    }

  private:
    GlibPollSource m_source;
  };

  // A probe every 20 ms for a folder with no monitor; `probes` counts them.
  DirectorySession::ProbePolicy unmonitored(std::atomic<int>& probes) {
    constexpr auto kTick = std::chrono::milliseconds(20);
    return {
        .networkCheck = [](const std::string&) { return true; },
        .minInterval = kTick,
        .maxInterval = kTick,
        .fallbackMinInterval = kTick,
        .fallbackMaxInterval = kTick,
        .reconcileMinInterval = kTick,
        .reconcileMaxInterval = kTick,
        .skipLocalMonitor = true,
        .onProbe = [&probes] { ++probes; },
    };
  }

  bool lists(const LookaheadColumns& columns, std::size_t column, const std::string& name) {
    const auto& model = columns.model(column);
    return std::ranges::any_of(model.rows(), [&](auto id) { return model.entry(id)->name == name; });
  }

  void touch(const fs::path& path) { std::ofstream(path) << "new"; }

  void anUnmonitoredColumnListsANewFileWhileLive() {
    Fixture fixture;
    Pump pump;
    std::atomic<int> probes{0};
    LookaheadColumns columns({}, false, true);
    columns.setProbePolicy(unmonitored(probes));
    columns.setLive(true, false);
    columns.follow({.target = fixture.folder("a")});
    pump.settled(columns);
    touch(fixture.path / "a" / "new.txt");
    pump.until([&] { return lists(columns, 0, "new.txt"); });
    TEST_CHECK(probes > 0);
  }

  void aColumnThatIsNotLiveDoesNotProbe() {
    Fixture fixture;
    Pump pump;
    std::atomic<int> probes{0};
    LookaheadColumns columns({}, false, true);
    columns.setProbePolicy(unmonitored(probes));
    columns.follow({.target = fixture.folder("a")});
    pump.settled(columns);
    const int before = probes;
    touch(fixture.path / "a" / "new.txt");
    pump.quiet();
    TEST_CHECK(probes == before && !lists(columns, 0, "new.txt"));

    columns.setLive(true, false);
    pump.until([&] { return lists(columns, 0, "new.txt"); });
    columns.setLive(false, false);
    pump.quiet(); // a probe in flight ends
    const int stopped = probes;
    pump.quiet();
    TEST_CHECK(probes == stopped);
  }

  void aKeptListingIsNotProbed() {
    Fixture fixture;
    Pump pump;
    std::atomic<int> probes{0};
    LookaheadColumns columns({}, false, true);
    columns.setProbePolicy(unmonitored(probes));
    columns.setLive(true, false);
    columns.follow({.target = fixture.folder("a")});
    pump.settled(columns);
    columns.follow({.target = fixture.file("plain.txt")}); // no column: the listing of `a` is kept, stopped
    TEST_CHECK(columns.count() == 0);
    pump.quiet();
    const int stopped = probes;
    touch(fixture.path / "a" / "new.txt");
    pump.quiet();
    TEST_CHECK(probes == stopped);
  }

  void aDeferredColumnListsTheFileWhenTheDeferralEnds() {
    Fixture fixture;
    Pump pump;
    std::atomic<int> probes{0};
    LookaheadColumns columns({}, false, true);
    columns.setProbePolicy(unmonitored(probes));
    columns.setLive(true, true);
    columns.follow({.target = fixture.folder("a")});
    pump.settled(columns);
    touch(fixture.path / "a" / "new.txt");
    pump.quiet();
    TEST_CHECK(!lists(columns, 0, "new.txt"));
    columns.setLive(true, false);
    pump.until([&] { return lists(columns, 0, "new.txt"); });
  }

  void aListingTakenIntoViewFollowsTheLiveState() {
    Fixture fixture;
    Pump pump;
    std::atomic<int> probes{0};
    LookaheadColumns columns({}, false, true);
    columns.setProbePolicy(unmonitored(probes));
    columns.setLive(true, false);
    columns.follow({.target = fixture.folder("a")});
    pump.settled(columns);
    columns.follow({.target = fixture.folder("b")});
    pump.settled(columns);
    touch(fixture.path / "b" / "new.txt");
    pump.until([&] { return lists(columns, 0, "new.txt"); });
    columns.follow({.target = fixture.folder("a")}); // the kept listing of `a` is taken again
    pump.settled(columns);
    touch(fixture.path / "a" / "later.txt");
    pump.until([&] { return lists(columns, 0, "later.txt"); });
  }

  // The upstream notice for a file changed at `path`.
  luciole::LocationImpact noticeFor(const Location& folder, const fs::path& path) {
    const std::vector<Location> changed{Location::fromPath(path.native())};
    return luciole::locationsImpactOnLocation(changed, folder);
  }

  void aNoticeReachesAnUnmonitoredColumnThatIsNotPolled() {
    Fixture fixture;
    Pump pump;
    std::atomic<int> probes{0};
    LookaheadColumns columns({}, false, true);
    columns.setProbePolicy(unmonitored(probes));
    columns.follow({.target = fixture.folder("a")});
    pump.settled(columns);
    touch(fixture.path / "a" / "new.txt");
    const auto impact = [&](const Location& folder, const DirectorySession&, bool) {
      return noticeFor(folder, fixture.path / "a" / "new.txt");
    };
    columns.notifyLocationsChanged(impact, true, false, false);
    pump.until([&] { return lists(columns, 0, "new.txt"); });
    TEST_CHECK(probes == 0);
  }

  void aNoticeWaitsForAHiddenColumnUntilThePageShowsAgain() {
    Fixture fixture;
    Pump pump;
    std::atomic<int> probes{0};
    LookaheadColumns columns({}, false, true);
    columns.setProbePolicy(unmonitored(probes));
    columns.follow({.target = fixture.folder("a")});
    pump.settled(columns);
    touch(fixture.path / "a" / "new.txt");
    const auto impact = [&](const Location& folder, const DirectorySession&, bool) {
      return noticeFor(folder, fixture.path / "a" / "new.txt");
    };
    columns.notifyLocationsChanged(impact, false, false, false);
    pump.quiet();
    TEST_CHECK(!lists(columns, 0, "new.txt"));
    columns.refreshIfStale();
    pump.until([&] { return lists(columns, 0, "new.txt"); });
  }

  // The folders a shown listing reported as changed.
  struct Changes {
    explicit Changes(LookaheadColumns& columns) {
      columns.setEntriesChangedCallback([this](const Location& folder) { folders.push_back(folder); });
    }
    std::vector<Location> folders;
  };

  void aListingReportsAChangeOfItsEntriesAfterTheFirstListing() {
    Fixture fixture;
    Pump pump;
    LookaheadColumns columns({}, false, true);
    Changes changes(columns);
    columns.follow({.target = fixture.folder("a")});
    pump.settled(columns);
    pump.quiet(); // the content types that follow the listing
    TEST_CHECK(changes.folders.empty());
    touch(fixture.path / "a" / "new.txt");
    pump.until([&] { return !changes.folders.empty(); });
    TEST_CHECK(changes.folders.front() == columns.location(0));
    changes.folders.clear();
    fs::remove(fixture.path / "a" / "one.txt");
    pump.until([&] { return !changes.folders.empty(); });
  }

  void aChangeOfSortOrReopeningReportsNothing() {
    Fixture fixture;
    Pump pump;
    LookaheadColumns columns({}, false, true);
    Changes changes(columns);
    columns.follow({.target = fixture.folder("a")});
    pump.settled(columns);
    columns.setListing({.field = luciole::SortField::Name, .descending = true}, false, true);
    columns.follow({.target = fixture.folder("b")});
    pump.settled(columns);
    columns.follow({.target = fixture.folder("a")});
    pump.settled(columns);
    pump.quiet();
    TEST_CHECK(changes.folders.empty());
  }

  // The names are the same in another order: the listing sorted by size lists them differently than by name.
  void aSortThatReordersSeveralEntriesReportsNothing() {
    Fixture fixture;
    Pump pump;
    fs::create_directories(fixture.path / "many");
    for (const auto& [name, size] : {std::pair{"a.txt", 1}, {"b.txt", 300}, {"c.txt", 20}, {"d.txt", 4000}}) {
      std::ofstream(fixture.path / "many" / name) << std::string(static_cast<std::size_t>(size), 'x');
    }
    LookaheadColumns columns({.field = luciole::SortField::Name}, false, true);
    Changes changes(columns);
    columns.follow({.target = fixture.folder("many")});
    pump.settled(columns);
    pump.quiet();
    columns.setListing({.field = luciole::SortField::Size, .descending = true}, false, true);
    pump.settled(columns);
    pump.quiet();
    TEST_CHECK(changes.folders.empty());
  }
} // namespace

int main() {
  anUnmonitoredColumnListsANewFileWhileLive();
  aColumnThatIsNotLiveDoesNotProbe();
  aKeptListingIsNotProbed();
  aDeferredColumnListsTheFileWhenTheDeferralEnds();
  aListingTakenIntoViewFollowsTheLiveState();
  aNoticeReachesAnUnmonitoredColumnThatIsNotPolled();
  aNoticeWaitsForAHiddenColumnUntilThePageShowsAgain();
  aListingReportsAChangeOfItsEntriesAfterTheFirstListing();
  aChangeOfSortOrReopeningReportsNothing();
  aSortThatReordersSeveralEntriesReportsNothing();
  std::println("lookahead-live: all checks passed");
  return 0;
}
