#include "browser/browser_controller.h"
#include "held_check.h"
#include "live_reach_pump.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <memory>
#include <print>
#include <string>

// A folder row keeps the total it showed until the new one lands: a changed folder, and a forgotten total, are
// measured again while the cell reads the old number, never an empty one.
namespace {
  namespace fs = std::filesystem;
  using namespace std::chrono_literals;
  using luciole::Location;

  void write(const fs::path& path, std::size_t bytes) { std::ofstream(path) << std::string(bytes, 'x'); }

  struct Page {
    Page() {
      fs::create_directory(root / "X");
      write(root / "X" / "f", 100);
      fs::last_write_time(root / "X", fs::file_time_type::clock::now() - 1h);
      fs::create_directory(root / "Y");
      write(root / "Y" / "f", 300);
      fs::last_write_time(root / "Y", fs::file_time_type::clock::now() - 1h);
      browser.setFolderSizeEnabled(true);
      browser.open(Location::fromPath(root.native()));
      pump.until([&] { return browser.model().snapshot().status == luciole::DirectoryStatus::Ready; });
      for (const auto& entry : browser.model().snapshot().entries) {
        if (entry.name == "X") {
          id = entry.id;
        } else if (entry.name == "Y") {
          other = entry.id;
        }
      }
      TEST_CHECK(id != 0 && other != 0);
      // Sorting by Size walks every listed folder; the larger one comes first.
      browser.setDefaultSort({.field = luciole::SortField::Size, .descending = true});
      pump.until([&] { return browser.folderSize(id) != nullptr && browser.folderSize(other) != nullptr; });
      pump.until([&] { return position(other) < position(id); });
      TEST_CHECK(bytes() == 100);
    }
    std::ptrdiff_t position(luciole::EntryId entry) {
      const auto& rows = browser.model().rows();
      return std::ranges::find(rows, entry) - rows.begin();
    }
    // What the cell shows now; a row that binds asks first.
    std::uint64_t bytes() {
      browser.requestFolderSize(id);
      const auto* totals = browser.folderSize(id);
      TEST_CHECK(totals != nullptr);
      return totals != nullptr ? totals->bytes : 0;
    }
    luciole::test::TempFolder tempFolder{"luciole-folder-size-kept"};
    fs::path root = tempFolder.path();
    std::shared_ptr<luciole::test::HeldCheck> hold = std::make_shared<luciole::test::HeldCheck>();
    luciole::BrowserController browser{{}, false, true, {}, [hold = hold](const std::string& path) {
                                         return hold->check(path);
                                       }};
    luciole::test::Pump pump;
    luciole::EntryId id = 0;
    luciole::EntryId other = 0;
  };

  // The listing reads the row of X again, as a sweep does.
  void changeX(Page& page) {
    const auto before = page.browser.model().entry(page.id)->etag();
    write(page.root / "X" / "g", 400);
    page.browser.notifyLocationsChanged(
        [&](const Location& location, const luciole::DirectorySession&, bool) {
          const bool here = location == Location::fromPath(page.root.native());
          return luciole::LocationImpact{
              .affected = here,
              .fullRefresh = false,
              .directChildren = here ? std::vector<std::string>{"X"} : std::vector<std::string>{}
          };
        },
        true, false, true
    );
    page.pump.until([&] { return page.browser.model().entry(page.id)->etag() != before; });
  }

  void aChangedFolderShowsItsOldTotalUntilTheNewOneLands() {
    Page page;
    changeX(page);
    // Every turn from the change on, the cell reads a number, and the row keeps its place until the new one lands.
    page.pump.until([&] {
      const auto bytes = page.bytes();
      TEST_CHECK(bytes == 100 || bytes == 500);
      TEST_CHECK(bytes == 500 || page.position(page.other) < page.position(page.id));
      return bytes == 500;
    });
    page.pump.until([&] { return page.position(page.id) < page.position(page.other); });
  }

  // A walk that was started under the older listing lands as not current: the cell keeps a number (the walk of a
  // folder that changed under it counts nothing, as it always did), and the next ask walks again.
  void aFolderChangedDuringItsWalkIsMeasuredAgain() {
    Page page;
    page.hold->on("X");
    page.browser.forgetFolderSizes();
    page.pump.until([&] { return page.hold->entered() && page.bytes() == 100; });
    changeX(page);
    page.hold->letPass();
    // Every turn from the change on, the cell shows the old total or the new one, never the interrupted walk's 0.
    const auto shown = [&] {
      const auto bytes = page.bytes(); // asks, as a bound row does
      TEST_CHECK(bytes == 100 || bytes == 500);
      return bytes;
    };
    page.pump.until([&] {
      shown();
      return page.hold->entries() == 2;
    });
    page.hold->release();
    page.pump.until([&] { return shown() == 500; });
  }

  // The folder changes under the walk without its listing noticing: the root's etag never moves, as for a change deep
  // below. The walk finds the folder different from its listing and is cut short.
  void changeUnnoticed(Page& page, const char* name) { write(page.root / "X" / name, 400); }

  // A second walk cut short under the same listing does not pin the old total for good, and nothing walks back to back.
  void aFolderThatKeepsChangingIsMeasuredAgainAfterAWait() {
    Page page;
    page.hold->on("X");
    page.browser.forgetFolderSizes();
    page.pump.until([&] { return page.hold->entered() && page.bytes() == 100; });
    changeUnnoticed(page, "g");
    page.hold->letPass(); // the first cut asks once more, and the cell keeps the old total
    page.pump.until([&] { return page.bytes() == 100 && page.hold->entries() == 2; });
    // The second walk takes about 0.6 s, so the wait after its cut is about 8 times that, not the 2 s minimum. The
    // upper bound follows the walk as measured here, so a slow host that stretches the walk stretches the bound too.
    const auto walkStart = std::chrono::steady_clock::now();
    page.pump.until([&] { return std::chrono::steady_clock::now() - walkStart >= 600ms; });
    changeUnnoticed(page, "h");
    page.hold->letPass(); // the second cut counts the old total as measured for a while
    const auto cutAt = std::chrono::steady_clock::now();
    const auto walked = cutAt - walkStart;
    // The controller times the walk from before the test sees it start to after the cut lands, so allow 4 s on top.
    const auto longest = std::min<std::chrono::steady_clock::duration>(8 * walked + 4s, 64s);
    page.pump.until([&] {
      TEST_CHECK(page.bytes() == 100);
      const bool walking = page.hold->entries() == 3;
      TEST_CHECK(walking || std::chrono::steady_clock::now() - cutAt < longest);
      return walking;
    });
    TEST_CHECK(std::chrono::steady_clock::now() - cutAt >= 4s);
    page.hold->release();
  }

  // A first walk cut short has no total to keep: the cell reads as a folder still being measured, never 0 B, and the
  // folder sorts as unmeasured. Nothing asks again at once.
  void aFirstWalkCutShortShowsNoNumber() {
    Page page;
    page.hold->on("X");
    page.browser.setFolderSizeLimit(page.browser.folderSizeLimit() + 1); // forgets every total
    page.pump.until([&] { return page.hold->entered() && page.browser.folderSize(page.other) != nullptr; });
    changeUnnoticed(page, "g");
    page.hold->letPass();
    // Nothing walks again before the shortest wait of a cut walk, in time, and the cell stays without a number; once
    // the wait is over the folder is walked again.
    const auto cutAt = std::chrono::steady_clock::now();
    page.pump.until([&] {
      page.browser.requestFolderSize(page.id);
      const auto waited = std::chrono::steady_clock::now() - cutAt;
      TEST_CHECK(page.browser.folderSize(page.id) == nullptr);
      TEST_CHECK(waited < 1800ms ? page.hold->entries() == 1 : waited < 8s);
      return page.hold->entries() == 2;
    });
    TEST_CHECK(std::chrono::steady_clock::now() - cutAt >= 1800ms);
    TEST_CHECK(page.position(page.other) < page.position(page.id));
    page.hold->release();
  }

  void aForgottenTotalIsShownWhileItIsMeasuredAgain() {
    Page page;
    page.browser.forgetFolderSizes();
    // Every turn while the walk runs and lands, the cell reads the number.
    int turns = 0;
    page.pump.until([&] {
      TEST_CHECK(page.bytes() == 100);
      return ++turns > 40;
    });
  }
} // namespace

int main() {
  aChangedFolderShowsItsOldTotalUntilTheNewOneLands();
  aFolderChangedDuringItsWalkIsMeasuredAgain();
  aFolderThatKeepsChangingIsMeasuredAgainAfterAWait();
  aFirstWalkCutShortShowsNoNumber();
  aForgottenTotalIsShownWhileItIsMeasuredAgain();
  std::println("folder-size-kept: all checks passed");
  return 0;
}
