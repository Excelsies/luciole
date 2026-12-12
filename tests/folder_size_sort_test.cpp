#include "browser/browser_controller.h"
#include "event_loop/glib_poll_source.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <poll.h>
#include <print>
#include <string>
#include <vector>

// Sorting by Size orders folders by their recursive totals or, with the totals switched off as in Workbench, by the
// size of their own entry.
namespace {
  using namespace std::chrono_literals;
  namespace fs = std::filesystem;
  using luciole::BrowserController;
  using luciole::EntryId;

  // Two folders with the same entries but different contents: "a-big" holds 5000 bytes, "z-small" one byte. Their own
  // entries are alike, so by entry size they order by name; by totals the small one comes first.
  struct Fixture {
    luciole::test::TempFolder tempFolder{"luciole-folder-size-sort"};
    fs::path path = tempFolder.path();
    Fixture() {
      fs::create_directory(path / "a-big");
      fs::create_directory(path / "z-small");
      std::ofstream(path / "a-big" / "f") << std::string(5000, 'x');
      std::ofstream(path / "z-small" / "f") << "x";
      std::ofstream(path / "file") << "fixture";
    }
  };

  class Pump {
  public:
    void until(const std::function<bool()>& done) {
      const auto deadline = std::chrono::steady_clock::now() + 5s;
      while (!done()) {
        TEST_CHECK(std::chrono::steady_clock::now() < deadline);
        std::vector<pollfd> fds;
        const auto start = m_source.addPollFds(fds);
        const int requested = m_source.pollTimeoutMs();
        TEST_CHECK(::poll(fds.data(), fds.size(), requested < 0 ? 20 : std::min(requested, 20)) >= 0);
        m_source.dispatch(fds, start);
      }
    }
    void spin(std::chrono::milliseconds duration) {
      const auto deadline = std::chrono::steady_clock::now() + duration;
      until([&] { return std::chrono::steady_clock::now() >= deadline; });
    }

  private:
    GlibPollSource m_source;
  };

  EntryId id(const BrowserController& browser, const std::string& name) {
    for (const auto& item : browser.model().snapshot().entries) {
      if (item.name == name) {
        return item.id;
      }
    }
    TEST_CHECK(false);
    return 0;
  }

  std::size_t rowOf(const BrowserController& browser, const std::string& name) {
    const auto rows = browser.model().rows();
    return static_cast<std::size_t>(std::ranges::find(rows, id(browser, name)) - rows.begin());
  }

  // Whether "a-big" is listed before "z-small".
  bool bigFirst(const BrowserController& browser) { return rowOf(browser, "a-big") < rowOf(browser, "z-small"); }

  void ready(Pump& pump, const BrowserController& browser) {
    pump.until([&] { return browser.model().snapshot().status == luciole::DirectoryStatus::Ready; });
  }

  void totalsKnown(Pump& pump, const BrowserController& browser) {
    pump.until([&] {
      return browser.folderSize(id(browser, "a-big")) != nullptr
          && browser.folderSize(id(browser, "z-small")) != nullptr;
    });
    pump.spin(400ms); // the batched re-sort
  }

  void open(BrowserController& browser, Pump& pump, const Fixture& fixture, bool directoriesFirst) {
    browser.open(luciole::Location::fromPath(fixture.path.native()));
    ready(pump, browser);
    browser.model().setSort({.field = luciole::SortField::Size, .directoriesFirst = directoriesFirst});
    ready(pump, browser);
  }

  // Where no totals are asked (the setting off, or the columns ahead), no walk starts and folders without a total sort
  // by name, with Folders First off and on.
  void noTotalsOrdersByName() {
    for (const bool first : {false, true}) {
      Fixture fixture;
      Pump pump;
      BrowserController browser({}, false);
      browser.setFolderSizeEnabled(false);
      open(browser, pump, fixture, first);
      pump.spin(300ms);
      TEST_CHECK(bigFirst(browser));
      TEST_CHECK(browser.folderSize(id(browser, "a-big")) == nullptr);
      if (first) {
        TEST_CHECK(rowOf(browser, "z-small") < rowOf(browser, "file"));
      }
    }
  }

  // Totals order folders only while the setting is on: switched off they stop ordering, switched back on the cached
  // totals order again, and a new limit drops them: folders then fall back to name order.
  void totalsDriveTheOrderWhileCached() {
    Fixture fixture;
    Pump pump;
    BrowserController browser({}, false);
    browser.setFolderSizeEnabled(true);
    open(browser, pump, fixture, true);
    totalsKnown(pump, browser);
    TEST_CHECK(!bigFirst(browser));
    browser.setFolderSizeEnabled(false);
    TEST_CHECK(bigFirst(browser));
    browser.setFolderSizeEnabled(true);
    TEST_CHECK(!bigFirst(browser));
    browser.setFolderSizeLimit(browser.folderSizeLimit() - 1);
    TEST_CHECK(bigFirst(browser));
    TEST_CHECK(browser.folderSize(id(browser, "a-big")) == nullptr);
  }
} // namespace

int main() {
  noTotalsOrdersByName();
  totalsDriveTheOrderWhileCached();
  std::println("folder size sort checks passed");
}
