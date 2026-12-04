// The Size cells of a List and the Workbench answer from one folder measure: the folder is walked once whichever view
// asks first, a folder of a thousand subfolders leaves one table in the cache, a deeper change measured in the
// Workbench shows in the List's cell, and a page that leaves its folder while rows wait for the folder's walk does not
// strand them. Real trees, the real browser controller, folder totals service and measure cache.
#include "app/page/listed_folder_sizes.h"
#include "browser/browser_controller.h"
#include "shared_totals_rig.h"
#include "test_check.h"
#include "workbench_session_rig.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <vector>

namespace {
  using namespace luciole;
  using luciole::test::Rig;
  namespace fs = std::filesystem;
  constexpr auto kMost = std::numeric_limits<std::size_t>::max();

  // The page lists `folder` with sizes wanted.
  void watch(ListedFolderSizes& listed, const Location& folder) { listed.sync(&folder, true); }

  // The row of the folder `name`.
  EntryId rowNamed(BrowserController& browser, const std::string& name) {
    for (const auto id : browser.model().rows()) {
      if (browser.model().entry(id)->name == name) {
        return id;
      }
    }
    TEST_CHECK(false);
    return 0;
  }

  // Asks as a bound row asks until the cell of the folder shows `bytes`.
  void cellShows(Rig& rig, const std::string& name, std::uint64_t bytes) {
    const auto id = rowNamed(rig.browser, name);
    rig.until([&] {
      rig.browser.requestFolderSize(id);
      const auto* totals = rig.browser.folderSize(id);
      return totals != nullptr && totals->phase == FolderTotalsPhase::Complete && totals->bytes == bytes;
    });
  }

  // The cache's table of the folder and its walk time, and no table of the rows' folders.
  struct Mark {
    std::shared_ptr<const MeasureTable> table;
    std::chrono::steady_clock::time_point measured;
  };

  Mark markOf(Rig& rig) {
    const auto found = rig.services.measureCache().own(rig.fixture.at(""));
    TEST_CHECK(found.table != nullptr && found.measured != std::chrono::steady_clock::time_point{});
    return {found.table, found.measured};
  }

  void expectUntouched(Rig& rig, const Mark& before) {
    const auto after = markOf(rig);
    TEST_CHECK(after.table == before.table && after.measured == before.measured);
    for (const char* name : {"big", "small"}) {
      TEST_CHECK(rig.services.measureCache().own(rig.fixture.at(name)).table == nullptr);
    }
  }

  void prepare(Rig& rig) {
    rig.services.shareFolderTotals();
    rig.browser.setFolderSizeEnabled(true);
  }

  // A List first: its cells walk the folder, and the Workbench that opens on it finds the walk done.
  void listThenWorkbench() {
    Rig rig;
    prepare(rig);
    ListedFolderSizes listed(rig.services.measureCache(), [&rig] { rig.browser.forgetFolderSizes(); });
    watch(listed, rig.fixture.at(""));
    cellShows(rig, "big", 4000);
    cellShows(rig, "small", 100);
    const auto before = markOf(rig);
    TEST_CHECK(rig.services.measureCache().tables() == 1);
    const auto session = rig.mount();
    rig.settle(*session);
    expectUntouched(rig, before);
  }

  // A Workbench first: the List that follows asks the table the Workbench holds.
  void workbenchThenList() {
    Rig rig;
    prepare(rig);
    const auto session = rig.mount();
    rig.settle(*session);
    const auto before = markOf(rig);
    ListedFolderSizes listed(rig.services.measureCache(), [&rig] { rig.browser.forgetFolderSizes(); });
    watch(listed, rig.fixture.at(""));
    cellShows(rig, "big", 4000);
    cellShows(rig, "small", 100);
    expectUntouched(rig, before);
  }

  // A deeper change and a new measure in the Workbench reach the List's cell, whose row did not change itself.
  void deepChangeReachesTheCell() {
    Rig rig;
    prepare(rig);
    ListedFolderSizes listed(rig.services.measureCache(), [&rig] { rig.browser.forgetFolderSizes(); });
    watch(listed, rig.fixture.at(""));
    cellShows(rig, "big", 4000);
    const auto before = markOf(rig);
    const auto session = rig.mount();
    rig.settle(*session);
    std::ofstream(rig.fixture.root / "big" / "deep" / "more.bin") << std::string(500, 'x');
    session->model().remeasure();
    rig.until([&] { return rig.services.measureCache().own(rig.fixture.at("")).measured != before.measured; });
    cellShows(rig, "big", 4500);
  }

  // In the Workbench with the setting on, a list sorted by Size orders its folders by their recursive totals, answered
  // from the open folder's table, with none of their own.
  void workbenchSortsFoldersBySize() {
    Rig rig;
    prepare(rig);
    ListedFolderSizes listed(rig.services.measureCache(), [&rig] { rig.browser.forgetFolderSizes(); });
    watch(listed, rig.fixture.at(""));
    rig.browser.model().setSort({.field = SortField::Size});
    const auto session = rig.mount();
    rig.settle(*session);
    const auto position = [&rig](const std::string& name) {
      const auto& rows = rig.browser.model().rows();
      return std::ranges::find(rows, rowNamed(rig.browser, name)) - rows.begin();
    };
    rig.until([&] { return position("small") < position("big"); }); // 100 bytes before 4000
    for (const char* name : {"big", "small"}) {
      TEST_CHECK(rig.services.measureCache().own(rig.fixture.at(name)).table == nullptr);
    }
    // The cache holds the folder's table and one more: the Jump ahead walk of the largest deep folder, which the
    // Workbench model asks for itself once its picture is complete. No row of the list asked for it.
    TEST_CHECK(rig.services.measureCache().tables() == 2);
    TEST_CHECK(rig.services.measureCache().own(rig.fixture.at("big/deep")).table != nullptr);
  }

  // A thousand subfolders ask for their totals, two at a time, and the cache keeps the one table of their folder.
  void manySubfoldersLeaveOneTable() {
    Rig rig;
    prepare(rig);
    const auto many = rig.fixture.root / "many";
    for (int i = 0; i < 1000; ++i) {
      fs::create_directories(many / std::format("d{:04}", i));
      std::ofstream(many / std::format("d{:04}", i) / "f") << "0123456789";
    }
    rig.browser.open(Location::fromPath(many.native()));
    rig.until([&] {
      return rig.browser.model().snapshot().status == DirectoryStatus::Ready
          && rig.browser.model().rows().size() == 1000;
    });
    ListedFolderSizes listed(rig.services.measureCache(), [&rig] { rig.browser.forgetFolderSizes(); });
    watch(listed, Location::fromPath(many.native()));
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

  // The page leaves its folder while rows wait for the folder's walk: the walk goes on for them and they are answered.
  void leavingTheFolderDoesNotStrandRows() {
    luciole::test::Fixture fixture;
    const auto many = fixture.root / "many";
    for (int i = 0; i < 30; ++i) {
      fs::create_directories(many / std::format("d{:02}", i));
      std::ofstream(many / std::format("d{:02}", i) / "f") << "0123456789";
    }
    test::shared::Gate gate;
    SubtreeMeasureService service(test::shared::serviceOptions(gate, kMost));
    MeasureCache cache(service);
    const auto source = SharedFolderTotals::make(cache, kMost);
    installFolderTotalsSource(source);
    BrowserController browser{{}, false};
    browser.setFolderSizeEnabled(true);
    browser.open(Location::fromPath(many.native()));
    test::shared::pumpUntil([&] {
      return browser.model().snapshot().status == DirectoryStatus::Ready && browser.model().rows().size() == 30;
    });
    gate.armed = true;
    {
      ListedFolderSizes listed(cache, [&browser] { browser.forgetFolderSizes(); });
      watch(listed, Location::fromPath(many.native()));
      test::shared::pumpUntil([&] { return gate.heldNow() > 0; });
      for (const auto id : browser.model().rows()) {
        browser.requestFolderSize(id);
      }
      test::shared::pumpUntil([&] { return source->waiting() == 2; });
      listed.sync(nullptr, false); // another tab, another folder: the page's own hold goes
    }
    TEST_CHECK(source->waiting() == 2 && cache.own(Location::fromPath(many.native())).measuring);
    gate.release();
    test::shared::pumpUntil([&] {
      std::size_t done = 0;
      for (const auto id : browser.model().rows()) {
        browser.requestFolderSize(id);
        const auto* totals = browser.folderSize(id);
        done += totals != nullptr && totals->phase == FolderTotalsPhase::Complete && totals->bytes == 10 ? 1U : 0U;
      }
      return done == 30;
    });
    // The two calls that waited were answered from tables of the running walk; once they went, nobody wanted that walk
    // any more, and the rows that asked after them were answered by walks of their own.
    TEST_CHECK(source->waiting() == 0);
    removeFolderTotalsSource(source.get());
    source->close();
  }

  // `bench <tree> shared|upstream`: the time until the first and until every Size cell of a List of the tree has its
  // number (and until half of them have), with the rows asking as bound rows do, and the tables the cache holds then.
  int bench(const fs::path& tree, bool shared) {
    namespace clock = std::chrono;
    WorkbenchServices services(kMost);
    if (shared) {
      services.shareFolderTotals();
    }
    BrowserController browser{{}, false};
    browser.setFolderSizeEnabled(true);
    browser.open(Location::fromPath(tree.native()));
    test::shared::pumpUntil([&] { return browser.model().snapshot().status == DirectoryStatus::Ready; });
    const auto rows = browser.model().rows().size();
    const auto start = clock::steady_clock::now();
    ListedFolderSizes listed(services.measureCache(), [&browser] { browser.forgetFolderSizes(); });
    if (shared) {
      watch(listed, Location::fromPath(tree.native()));
    }
    clock::steady_clock::duration first{};
    clock::steady_clock::duration half{};
    clock::steady_clock::duration ended{}; // the folder's own walk ended (shared only)
    std::size_t doneThen = 0;
    std::size_t done = 0;
    test::shared::pumpUntil(
        [&] {
          done = 0;
          for (const auto id : browser.model().rows()) {
            browser.requestFolderSize(id);
            const auto* totals = browser.folderSize(id);
            done += totals != nullptr && totals->phase == FolderTotalsPhase::Complete ? 1U : 0U;
          }
          if (done > 0 && first == clock::steady_clock::duration{}) {
            first = clock::steady_clock::now() - start;
          }
          if (2 * done >= rows && half == clock::steady_clock::duration{}) {
            half = clock::steady_clock::now() - start;
          }
          if (shared && ended == clock::steady_clock::duration{}) {
            const auto found = services.measureCache().own(Location::fromPath(tree.native()));
            if (found.table && !found.measuring) {
              ended = clock::steady_clock::now() - start;
              doneThen = done;
            }
          }
          return done == rows;
        },
        std::chrono::seconds(600)
    );
    const auto all = clock::steady_clock::now() - start;
    std::println(
        "{}: {} rows, first cell {:.0f} ms, half the cells {:.0f} ms, all cells {:.0f} ms, the folder's walk ended at "
        "{:.0f} ms with {} cells, {} tables in the cache",
        shared ? "shared" : "upstream", rows, clock::duration<double, std::milli>(first).count(),
        clock::duration<double, std::milli>(half).count(), clock::duration<double, std::milli>(all).count(),
        clock::duration<double, std::milli>(ended).count(), doneThen, services.measureCache().tables()
    );
    return 0;
  }
} // namespace

int main(int argc, char** argv) {
  if (argc == 4 && std::string_view(argv[1]) == "bench") {
    return bench(argv[2], std::string_view(argv[3]) == "shared");
  }
  listThenWorkbench();
  workbenchThenList();
  deepChangeReachesTheCell();
  workbenchSortsFoldersBySize();
  manySubfoldersLeaveOneTable();
  leavingTheFolderDoesNotStrandRows();
  return 0;
}
