#include "browser/browser_controller.h"
#include "live_reach_pump.h"
#include "temp_folder.h"
#include "test_check.h"

#include <chrono>
#include <filesystem>
#include <fstream>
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
      browser.setFolderSizeEnabled(true);
      browser.open(Location::fromPath(root.native()));
      pump.until([&] { return browser.model().snapshot().status == luciole::DirectoryStatus::Ready; });
      for (const auto& entry : browser.model().snapshot().entries) {
        if (entry.name == "X") {
          id = entry.id;
        }
      }
      TEST_CHECK(id != 0);
      browser.requestFolderSize(id);
      pump.until([&] { return browser.folderSize(id) != nullptr; });
      TEST_CHECK(bytes() == 100);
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
    luciole::BrowserController browser{{}, false};
    luciole::test::Pump pump;
    luciole::EntryId id = 0;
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
    // Every turn from the change on, the cell reads a number: the old one, then the new one.
    page.pump.until([&] {
      const auto bytes = page.bytes();
      TEST_CHECK(bytes == 100 || bytes == 500);
      return bytes == 500;
    });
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
  aForgottenTotalIsShownWhileItIsMeasuredAgain();
  std::println("folder-size-kept: all checks passed");
  return 0;
}
