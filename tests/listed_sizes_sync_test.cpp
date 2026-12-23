// What a page registers for the Size cells, by the frame: nothing on a frame where nothing changed, nothing while the
// setting is off, the folder when sizes are wanted, a new walk after the cache dropped its tables, one table for the
// rows of a folder sorted by Size at once. Real trees, the real browser controller and measure cache.
#include "app/page/listed_folder_sizes.h"
#include "browser/browser_controller.h"
#include "shared_totals_rig.h"
#include "temp_folder.h"
#include "test_check.h"
#include "workbench_session_rig.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <new>
#include <string>

// Counts the allocations of the thread that asks to be counted.
namespace {
  thread_local bool g_counting = false;
  thread_local std::size_t g_allocations = 0;
} // namespace

// NOLINTBEGIN(cppcoreguidelines-no-malloc, cppcoreguidelines-owning-memory)
void* operator new(std::size_t size) {
  if (g_counting) {
    ++g_allocations;
  }
  if (void* memory = std::malloc(size == 0 ? 1 : size)) {
    return memory;
  }
  throw std::bad_alloc();
}
[[gnu::noinline]] void operator delete(void* memory) noexcept { std::free(memory); }
[[gnu::noinline]] void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
// NOLINTEND(cppcoreguidelines-no-malloc, cppcoreguidelines-owning-memory)

namespace {
  using namespace luciole;
  namespace fs = std::filesystem;
  constexpr auto kMost = std::numeric_limits<std::size_t>::max();

  // A frame of a page that changed nothing allocates nothing: the folder is compared in place and the checks that
  // build a GFile run only when the folder or the wish changed.
  void anUnchangedFrameAllocatesNothing() {
    luciole::test::Fixture fixture;
    WorkbenchServices services(kMost);
    ListedFolderSizes listed(services.measureCache(), [] {});
    const auto folder = fixture.at("big");
    const auto same = fixture.at("big");
    listed.sync(&folder, true);
    g_allocations = 0;
    g_counting = true;
    for (int frame = 0; frame < 1000; ++frame) {
      listed.sync(&same, true);
    }
    g_counting = false;
    TEST_CHECK(g_allocations == 0);
    listed.sync(nullptr, false);
    g_allocations = 0;
    g_counting = true;
    for (int frame = 0; frame < 1000; ++frame) {
      listed.sync(nullptr, false);
    }
    g_counting = false;
    TEST_CHECK(g_allocations == 0);
  }

  // The setting off registers nothing; on, the folder is walked; off again, a walk that still runs is let go.
  void theSettingTogglesTheRegistration() {
    luciole::test::Fixture fixture;
    for (int i = 0; i < 40; ++i) {
      test::shared::put(fixture.root / "many" / std::format("d{:02}", i) / "f", 10);
    }
    test::shared::Gate gate;
    test::shared::Rig rig(gate);
    const auto place = Location::fromPath((fixture.root / "many").native());
    ListedFolderSizes listed(rig.cache, [] {});
    listed.sync(&place, false);
    test::shared::pumpFor(std::chrono::milliseconds(100));
    TEST_CHECK(!listed.folder() && rig.cache.tables() == 0);
    gate.armed = true;
    listed.sync(&place, true);
    TEST_CHECK(listed.folder() == place);
    test::shared::pumpUntil([&] { return gate.heldNow() > 0; });
    TEST_CHECK(rig.cache.own(place).measuring);
    listed.sync(&place, false);
    TEST_CHECK(!listed.folder() && rig.cache.tables() == 0); // the last lease went: the walk was cancelled
    gate.release();
  }

  // A folder that is no local folder is never registered, whatever is wanted.
  void aFolderThatIsNotLocalIsNeverRegistered() {
    WorkbenchServices services(kMost);
    ListedFolderSizes listed(services.measureCache(), [] {});
    const auto trash = Location::trash();
    listed.sync(&trash, true);
    TEST_CHECK(!listed.folder());
    const auto network = Location::fromUri("sftp://nowhere.invalid/home");
    listed.sync(&network, true);
    TEST_CHECK(!listed.folder() && services.measureCache().tables() == 0);
  }

  // A new limit empties the cache: the registered folder is measured again before its rows ask, and they ask again.
  void aLimitChangeMeasuresTheFolderAgain() {
    luciole::test::Rig rig;
    int changed = 0;
    ListedFolderSizes listed(rig.services.measureCache(), [&changed] { ++changed; });
    const auto place = rig.fixture.at("");
    listed.sync(&place, true);
    rig.until([&] {
      const auto found = rig.services.measureCache().own(place);
      return found.table && !found.measuring;
    });
    const auto before = rig.services.measureCache().own(place).measured;
    TEST_CHECK(rig.services.setFolderSizeLimit(5));
    rig.until([&] {
      const auto found = rig.services.measureCache().own(place);
      return found.table && !found.measuring && found.measured != before;
    });
    TEST_CHECK(changed == 1);
  }

  // Sort by Size switched on inside an open folder: the page registers the folder before the controller queues the
  // rows, so the folder is walked once and no row has a walk of its own.
  void sortBySizeInAnOpenFolderLeavesOneTable() {
    luciole::test::Rig rig;
    rig.services.shareFolderTotals();
    rig.browser.setFolderSizeEnabled(true);
    const auto many = rig.fixture.root / "many";
    for (int i = 0; i < 1000; ++i) {
      test::shared::put(many / std::format("d{:04}", i) / "f", 10);
    }
    const auto place = Location::fromPath(many.native());
    ListedFolderSizes listed(rig.services.measureCache(), [&rig] { rig.browser.forgetFolderSizes(); });
    int wanted = 0;
    rig.browser.setSizesWantedCallback([&] {
      ++wanted;
      listed.sync(&place, true);
    });
    rig.browser.open(place);
    rig.until([&] {
      return rig.browser.model().snapshot().status == DirectoryStatus::Ready
          && rig.browser.model().rows().size() == 1000;
    });
    TEST_CHECK(!listed.folder());
    rig.browser.model().setSort({.field = SortField::Size});
    rig.until([&] { return wanted > 0; }); // the rows bind and ask after the sorted list is published
    rig.until([&] {
      std::size_t done = 0;
      for (const auto id : rig.browser.model().rows()) {
        rig.browser.requestFolderSize(id);
        const auto* totals = rig.browser.folderSize(id);
        done += totals != nullptr && totals->phase == FolderTotalsPhase::Complete && totals->bytes == 10 ? 1U : 0U;
      }
      return done == 1000;
    });
    TEST_CHECK(rig.services.measureCache().tables() == 1);
  }

  // A call whose token was cancelled before the main context took it leaves no waiter, no lease and no walk.
  void aCallCancelledBeforeItIsTakenLeavesNothing() {
    luciole::test::Fixture fixture;
    test::shared::Gate gate;
    test::shared::Rig rig(gate);
    const auto row = test::shared::rowOf(fixture.root / "big");
    CancelToken token;
    token.cancel();
    std::optional<FolderTotalsSnapshot> answer;
    std::atomic<bool> done = false;
    std::thread worker([&] {
      answer = rig.source->totals(row, kMost, token);
      done.store(true);
    });
    test::shared::pumpUntil([&] { return done.load(); });
    worker.join();
    test::shared::pumpFor(std::chrono::milliseconds(100));
    TEST_CHECK(answer && answer->phase == FolderTotalsPhase::Cancelled);
    TEST_CHECK(rig.source->waiting() == 0 && rig.cache.tables() == 0);
  }

  // Entering a folder under sort by Size: the page registers it before its listing is published, so the first rows
  // that ask find it being walked.
  void enteringUnderSortBySizeLeavesOneTable() {
    luciole::test::Rig rig;
    rig.services.shareFolderTotals();
    rig.browser.setFolderSizeEnabled(true);
    const auto many = rig.fixture.root / "many";
    for (int i = 0; i < 1000; ++i) {
      test::shared::put(many / std::format("d{:04}", i) / "f", 10);
    }
    const auto place = Location::fromPath(many.native());
    ListedFolderSizes listed(rig.services.measureCache(), [&rig] { rig.browser.forgetFolderSizes(); });
    rig.browser.model().setSort({.field = SortField::Size});
    rig.browser.setEnteredCallback([&listed](const Location& folder) { listed.sync(&folder, true); });
    rig.browser.setSizesWantedCallback([&] {
      const auto& shown = rig.browser.model().snapshot().location;
      listed.sync(shown ? &*shown : nullptr, true);
    });
    rig.browser.open(place);
    rig.until([&] {
      return rig.browser.model().snapshot().status == DirectoryStatus::Ready
          && rig.browser.model().rows().size() == 1000;
    });
    rig.until([&] {
      std::size_t done = 0;
      for (const auto id : rig.browser.model().rows()) {
        rig.browser.requestFolderSize(id);
        const auto* totals = rig.browser.folderSize(id);
        done += totals != nullptr && totals->phase == FolderTotalsPhase::Complete && totals->bytes == 10 ? 1U : 0U;
      }
      return done == 1000;
    });
    // The folder the rig opened first was registered when the sort changed and keeps its table; no row has one.
    for (int i = 0; i < 1000; ++i) {
      TEST_CHECK(
          rig.services.measureCache().own(Location::fromPath((many / std::format("d{:04}", i)).native())).table
          == nullptr
      );
    }
    TEST_CHECK(rig.services.measureCache().own(place).table != nullptr);
  }

  // Another page's walk of the registered folder under the ancestor budget replaces its table with one cut short: the
  // page asks for the walk the rows need, without that budget.
  void aTableTheAncestorBudgetCutIsWalkedInFull() {
    luciole::test::TempFolder temp("luciole-cut");
    const auto folder = temp.path() / "p";
    for (int i = 0; i < 40; ++i) {
      for (int file = 0; file < 3; ++file) {
        test::shared::put(folder / std::format("d{:02}", i) / std::format("f{}", file), 10);
      }
    }
    test::shared::Gate gate;
    test::shared::Rig rig(gate, std::numeric_limits<std::size_t>::max(), 250'000, 5);
    const auto place = Location::fromPath(folder.native());
    ListedFolderSizes listed(rig.cache, [] {});
    listed.sync(&place, true);
    const auto whole = [&] {
      const auto found = rig.cache.own(place);
      return found.table
          && !found.measuring
          && !found.stale
          && !found.ancestorBudget
          && !found.table->truncated
          && found.table->records[0].totals.apparentBytes == 1200;
    };
    test::shared::pumpUntil(whole);
    rig.cache.invalidate(place);
    (void)rig.cache.measure(place, MeasurePriority::Ancestor);
    test::shared::pumpUntil([&] { return rig.cache.own(place).ancestorBudget; });
    test::shared::pumpUntil(whole);
  }
} // namespace

int main() {
  anUnchangedFrameAllocatesNothing();
  theSettingTogglesTheRegistration();
  aFolderThatIsNotLocalIsNeverRegistered();
  aLimitChangeMeasuresTheFolderAgain();
  aCallCancelledBeforeItIsTakenLeavesNothing();
  sortBySizeInAnOpenFolderLeavesOneTable();
  enteringUnderSortBySizeLeavesOneTable();
  aTableTheAncestorBudgetCutIsWalkedInFull();
  return 0;
}
