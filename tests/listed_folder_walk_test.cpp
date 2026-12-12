#include "app/page/listed_folder_sizes.h"
#include "browser/browser_controller.h"
#include "browser/live_reach.h"
#include "shared_totals_rig.h"
#include "temp_folder.h"
#include "test_check.h"

#include <chrono>
#include <filesystem>
#include <print>
#include <vector>

// The first walk of the folder a List shows is recorded for the gap of the walks a reach asks for, as every later walk
// is: a folder whose first walk took longer than the limit is not walked again by a change below it. So is the walk
// a table already cached for the folder came from, when the page starts listing it.
namespace {
  namespace fs = std::filesystem;
  using namespace luciole::test::shared;
  using namespace std::chrono_literals;
  using luciole::Location;

  // A change below the folder after its first walk: how many walks the reach asked for, under a limit of `longest`.
  // With `cached`, another page walked the folder before this one lists it.
  int walksAskedAfterTheFirstWalk(std::chrono::milliseconds longest, bool cached = false) {
    luciole::test::TempFolder temp("luciole-listed-walk");
    put(temp.path() / "C" / "x" / "g", 100);
    const auto place = Location::fromPath(temp.path().native());
    Gate gate;
    Rig rig(gate);
    if (cached) {
      luciole::ListedFolderSizes earlier(rig.cache, [] {});
      earlier.sync(&place, true);
      pumpUntil([&] { return rig.cache.own(place).table != nullptr && !rig.cache.own(place).measuring; });
    }
    luciole::BrowserController browser({}, false, true);
    browser.open(place);
    pumpUntil([&] { return browser.model().snapshot().status == luciole::DirectoryStatus::Ready; });
    luciole::LiveReach reach(browser, {.delay = 0ms, .listGap = {.base = 0ms, .longest = longest}});
    int asked = 0;
    reach.setListMeasure([&asked] { ++asked; });
    reach.setLive(true, false);
    int walks = 0;
    luciole::ListedFolderSizes listed(
        rig.cache, [] {},
        [&](const Location& folder, std::chrono::steady_clock::duration took, bool stale) {
          ++walks;
          reach.listWalkEnded(folder, took, stale);
        }
    );
    listed.sync(&place, true);
    pumpUntil([&] { return walks == 1; });
    put(temp.path() / "C" / "x" / "new", 100);
    reach.mutated(std::vector<Location>{Location::fromPath((temp.path() / "C" / "x" / "new").native())});
    pumpFor(300ms);
    return asked;
  }

  void aFirstWalkThatTookTooLongStartsNoAutomaticWalk() { TEST_CHECK(walksAskedAfterTheFirstWalk(0ms) == 0); }

  void aFirstWalkWithinTheLimitIsFollowedByTheWalkOfAChange() {
    TEST_CHECK(walksAskedAfterTheFirstWalk(std::chrono::seconds(10)) == 1);
  }

  void aCachedTableThatTookTooLongStartsNoAutomaticWalk() { TEST_CHECK(walksAskedAfterTheFirstWalk(0ms, true) == 0); }

  void aCachedTableWithinTheLimitIsFollowedByTheWalkOfAChange() {
    TEST_CHECK(walksAskedAfterTheFirstWalk(std::chrono::seconds(10), true) == 1);
  }
} // namespace

int main() {
  aCachedTableThatTookTooLongStartsNoAutomaticWalk();
  aCachedTableWithinTheLimitIsFollowedByTheWalkOfAChange();
  aFirstWalkThatTookTooLongStartsNoAutomaticWalk();
  aFirstWalkWithinTheLimitIsFollowedByTheWalkOfAChange();
  std::println("listed-folder-walk: all checks passed");
  return 0;
}
