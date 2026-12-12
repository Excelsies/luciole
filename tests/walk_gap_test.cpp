#include "browser/walk_gap.h"
#include "browser/workbench_services.h"
#include "temp_folder.h"
#include "test_check.h"
#include "workbench_walks_rig.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <print>
#include <span>
#include <string>

// How soon a walk that a reach asks for may start: no sooner than the gap after the last walk of the folder, a gap that
// doubles while walks keep ending stale, and never for a folder whose last walk took too long. A reload ignores it.
namespace {
  namespace fs = std::filesystem;
  using luciole::Location;
  using luciole::WalkGap;
  using luciole::WalkGapLimits;
  using luciole::WorkbenchWalks;
  using luciole::test::walks::Gate;
  using luciole::test::walks::Pump;
  using Want = WorkbenchWalks::Want;
  using namespace std::chrono_literals;
  using Clock = std::chrono::steady_clock;

  const Clock::time_point kStart = Clock::now();

  void aFolderNeverWalkedMayBeWalkedAtOnce() {
    const WalkGap gap;
    TEST_CHECK(gap.earliest({}) == Clock::time_point::min());
  }

  void theGapIsEightTimesTheWalkAndNeverUnderTwoSeconds() {
    const WalkGapLimits limits;
    WalkGap quick;
    quick.ended(kStart, 100ms, false);
    TEST_CHECK(quick.earliest(limits) == kStart + 2s);
    WalkGap slow;
    slow.ended(kStart, 1s, false);
    TEST_CHECK(slow.earliest(limits) == kStart + 8s);
    WalkGap longest;
    longest.ended(kStart, 10s, false);
    TEST_CHECK(longest.earliest(limits) == kStart + 60s); // 80 s is past the cap
  }

  void aWalkThatEndsStaleDoublesTheGapUpToTheCap() {
    const WalkGapLimits limits;
    WalkGap gap;
    const auto expected = {4s, 8s, 16s, 32s, 60s, 60s};
    for (const auto wait : expected) {
      gap.ended(kStart, 0s, true);
      TEST_CHECK(gap.earliest(limits) == kStart + wait);
    }
  }

  void aWalkThatEndsCurrentStartsOver() {
    const WalkGapLimits limits;
    WalkGap gap;
    for (int i = 0; i < 3; ++i) {
      gap.ended(kStart, 0s, true);
    }
    TEST_CHECK(gap.earliest(limits) == kStart + 16s);
    gap.ended(kStart, 0s, false);
    TEST_CHECK(gap.earliest(limits) == kStart + 2s);
  }

  void aWalkOverTheLimitIsNotAskedForAgain() {
    const WalkGapLimits limits;
    WalkGap gap;
    gap.ended(kStart, 10s, false);
    TEST_CHECK(gap.earliest(limits).has_value());
    gap.ended(kStart, 10s + 1ms, false);
    TEST_CHECK(!gap.earliest(limits).has_value());
    const WalkGapLimits small{.longest = 1s};
    gap.ended(kStart, 2s, false);
    TEST_CHECK(!gap.earliest(small).has_value());
  }

  // Walks on a clock the test moves; the tree is open/C with a few files in it. The time a walk took is the test's own
  // (see walked), unless `measured`: then it is the time the walker measured, and the walker is one thread.
  struct Rig {
    explicit Rig(const fs::path& base, int folders = 2, int files = 3, bool measured = false)
        : folder(luciole::test::walks::tree(base / "open" / "C", folders, files)), service(options(measured)),
          cache(service, {.recordBudget = 250'000, .checkAge = 1h, .maxAge = 1h}),
          walks(cache, [] {}, {}, walkOptions(measured)), open(Location::fromPath((base / "open").native())) {
      walks.enter(open, {});
    }
    luciole::MeasureServiceOptions options(bool measured) {
      auto result = luciole::test::walks::quickPublication(measured ? 1 : 2);
      result.afterPartial = [this] { gate.hold(); };
      return result;
    }
    luciole::WorkbenchWalkOptions walkOptions(bool measured) {
      luciole::WorkbenchWalkOptions result{.now = [this] { return now; }, .reach = {}};
      if (!measured) {
        result.took = [this](const luciole::MeasureTable&) { return took; };
      }
      return result;
    }
    // Updates until the walk of the folder or of C ended.
    void settle() {
      pump.until([&] {
        walks.update();
        const auto done = [](const WorkbenchWalks::Walk& walk) { return walk.started && walk.finished; };
        const auto child = walkOfC();
        return walks.folderFinished() && (child == nullptr || done(*child));
      });
    }
    // Waits for the service to end every walk without telling the walks, so a test chooses what time it was then.
    void serviceIdle() {
      pump.until([&] {
        const auto status = service.status();
        return status.queued + status.running == 0
            && cache.own(open).measuring == false
            && cache.own(open.child("C")).measuring == false;
      });
    }
    const WorkbenchWalks::Walk* walkOfC() const {
      const auto found = std::ranges::find(walks.walks(), Want::Child, &WorkbenchWalks::Walk::want);
      return found != walks.walks().end() ? &*found : nullptr;
    }

    Location folder;
    Gate gate;
    luciole::SubtreeMeasureService service;
    luciole::MeasureCache cache;
    // The walk that ended took `time`: the clock moves on by it, and the walks measure it.
    void walked(Clock::duration time) {
      took = time;
      now += time;
    }
    Clock::time_point now = kStart;
    Clock::duration took{};
    WorkbenchWalks walks;
    Location open;
    Pump pump;
  };

  void aSecondNoticeInsideTheGapStartsNoWalk() {
    luciole::test::TempFolder temp{"luciole-walk-gap"};
    Rig rig(temp.path());
    rig.settle();
    rig.walks.reachChild("C");
    rig.walks.update();
    TEST_CHECK(rig.walkOfC() != nullptr && rig.walkOfC()->started);
    rig.serviceIdle();
    rig.walked(500ms); // the walk took half a second: the gap is four
    rig.walks.update();
    const auto ended = rig.now;
    TEST_CHECK(rig.walkOfC()->finished);

    rig.walks.reachChild("C");
    rig.walks.update();
    TEST_CHECK(!rig.walkOfC()->started);
    TEST_CHECK(rig.walkOfC()->due == ended + 4s);
    rig.now = ended + 3900ms;
    rig.walks.update();
    TEST_CHECK(!rig.walkOfC()->started);
    rig.now = ended + 4100ms;
    rig.walks.update();
    TEST_CHECK(rig.walkOfC()->started);
  }

  void aWalkThatEndsStaleDoublesTheGap() {
    luciole::test::TempFolder temp{"luciole-walk-gap"};
    Rig rig(temp.path(), 6, 1500);
    rig.settle();
    rig.gate.armed = true;
    rig.walks.reachChild("C");
    rig.walks.update();
    rig.pump.until([&] { return rig.gate.heldNow() > 0; });
    rig.cache.invalidate(rig.open.child("C")); // the folder changed while it was walked
    rig.gate.release();
    rig.serviceIdle();
    rig.walks.update();
    TEST_CHECK(rig.walkOfC()->finished);
    TEST_CHECK(rig.walkOfC()->gap.earliest({}) == rig.now + 4s);
  }

  void aWalkOverTheLimitIsNotStartedByAReach() {
    luciole::test::TempFolder temp{"luciole-walk-gap"};
    Rig rig(temp.path());
    rig.settle();
    rig.walks.reachChild("C");
    rig.walks.update();
    rig.serviceIdle();
    rig.walked(11s);
    rig.walks.update();
    TEST_CHECK(rig.walkOfC()->finished);
    rig.walks.reachChild("C");
    rig.now += 1h;
    rig.walks.update();
    TEST_CHECK(rig.walkOfC()->finished && rig.walkOfC()->started);
    TEST_CHECK(!rig.cache.own(rig.open.child("C")).stale); // it keeps its numbers as they were
  }

  // The time a walk waited behind another is not the time it took: a small folder behind a busy walker is still walked
  // again by a reach.
  void aWalkThatWaitedBehindAnotherIsTimedFromWhenItRan() {
    luciole::test::TempFolder temp{"luciole-walk-gap"};
    Rig rig(temp.path(), 2, 3, true);
    rig.settle();
    const auto elsewhere = luciole::test::walks::tree(temp.path() / "elsewhere", 6, 1500);
    rig.gate.armed = true;
    const auto busy = rig.service.request(elsewhere, luciole::MeasurePriority::Current);
    rig.pump.until([&] { return rig.gate.heldNow() > 0; });
    rig.walks.reachChild("C");
    rig.walks.update();
    TEST_CHECK(rig.walkOfC() != nullptr && rig.walkOfC()->started && !rig.walkOfC()->finished);
    rig.now += 11s; // it waits for the only worker longer than a walk may take
    rig.gate.release();
    rig.settle();
    rig.walks.reachChild("C");
    rig.now += 1h;
    rig.walks.update();
    TEST_CHECK(rig.walkOfC()->started && !rig.walkOfC()->finished); // asked for again, not left with its numbers
  }

  void aReachOfTheWholeFolderWaitsForItsGapAndIsRefusedWhenTooLong() {
    luciole::test::TempFolder temp{"luciole-walk-gap"};
    Rig rig(temp.path());
    rig.walked(500ms); // the folder's first walk took half a second
    rig.settle();
    const auto ended = rig.now;
    rig.walks.reachFolder();
    rig.walks.update();
    TEST_CHECK(!rig.walks.folder()->started);
    rig.now = ended + 4100ms;
    rig.walks.update();
    TEST_CHECK(rig.walks.folder()->started);
    rig.serviceIdle();
    rig.walked(11s); // this walk took too long
    rig.walks.update();
    TEST_CHECK(rig.walks.folderFinished());
    rig.walks.reachFolder();
    rig.now += 1h;
    rig.walks.update();
    TEST_CHECK(rig.walks.folderFinished());
  }

  void aReloadIgnoresTheGapAndTheLimit() {
    luciole::test::TempFolder temp{"luciole-walk-gap"};
    Rig rig(temp.path());
    rig.settle();
    rig.serviceIdle();
    rig.walked(11s);
    rig.walks.update();
    TEST_CHECK(rig.walks.folderFinished());
    rig.walks.remeasure(); // inside the gap, over the limit
    rig.walks.update();
    TEST_CHECK(!rig.walks.folderFinished() && rig.walks.folder()->started);
  }

  // The ancestor the folder lies in: its walk starts once the folder's has ended and the Jump folders are planned.
  struct Ancestors {
    explicit Ancestors(const fs::path& base) : rig(base), parent(Location::fromPath(base.native())) {
      rig.walks.enter(rig.open, std::span(&parent, 1));
      rig.walks.planJumps({}, 0);
    }
    const WorkbenchWalks::Walk& walk() const {
      return *std::ranges::find(rig.walks.walks(), Want::Ancestor, &WorkbenchWalks::Walk::want);
    }
    // Runs the walk of the ancestor, which took `took` on the test's clock.
    void walkFor(Clock::duration took) {
      rig.pump.until([&] {
        rig.walks.update();
        return rig.walks.folderFinished() && walk().started;
      });
      rig.serviceIdle();
      rig.pump.until([&] { return !rig.cache.own(parent).measuring; });
      rig.walked(took);
      rig.walks.update();
      TEST_CHECK(walk().finished);
    }
    Rig rig;
    Location parent;
  };

  void anAncestorWalkedAndFinishedIsWalkedAgainAfterItsGap() {
    luciole::test::TempFolder temp{"luciole-walk-gap"};
    Ancestors page(temp.path());
    page.walkFor(500ms);
    const auto ended = page.rig.now;
    page.rig.walks.reachWalk(page.parent);
    page.rig.walks.update();
    TEST_CHECK(!page.walk().started && page.walk().due == ended + 4s);
    page.rig.now = ended + 4100ms;
    page.rig.walks.update();
    TEST_CHECK(page.walk().started);
  }

  void anAncestorWhoseLastWalkTookOverTwoSecondsKeepsItsNumbers() {
    luciole::test::TempFolder temp{"luciole-walk-gap"};
    Ancestors page(temp.path());
    page.walkFor(3s);
    page.rig.walks.reachWalk(page.parent);
    page.rig.now += 1h;
    page.rig.walks.update();
    TEST_CHECK(page.walk().started && page.walk().finished);
    TEST_CHECK(!page.rig.cache.own(page.parent).stale);
  }

  void anAncestorNotWalkedYetIsLeftAlone() {
    luciole::test::TempFolder temp{"luciole-walk-gap"};
    Ancestors page(temp.path());
    page.rig.walks.reachWalk(page.parent);
    TEST_CHECK(!page.walk().started);
    TEST_CHECK(page.rig.cache.own(page.parent).table == nullptr);
  }
} // namespace

int main() {
  aFolderNeverWalkedMayBeWalkedAtOnce();
  theGapIsEightTimesTheWalkAndNeverUnderTwoSeconds();
  aWalkThatEndsStaleDoublesTheGapUpToTheCap();
  aWalkThatEndsCurrentStartsOver();
  aWalkOverTheLimitIsNotAskedForAgain();
  aSecondNoticeInsideTheGapStartsNoWalk();
  aWalkThatEndsStaleDoublesTheGap();
  aWalkOverTheLimitIsNotStartedByAReach();
  aWalkThatWaitedBehindAnotherIsTimedFromWhenItRan();
  aReachOfTheWholeFolderWaitsForItsGapAndIsRefusedWhenTooLong();
  aReloadIgnoresTheGapAndTheLimit();
  anAncestorWalkedAndFinishedIsWalkedAgainAfterItsGap();
  anAncestorWhoseLastWalkTookOverTwoSecondsKeepsItsNumbers();
  anAncestorNotWalkedYetIsLeftAlone();
  std::println("walk-gap: all checks passed");
  return 0;
}
