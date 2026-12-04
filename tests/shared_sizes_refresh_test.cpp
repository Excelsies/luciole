// F5 with the Size cells on: the folder is measured again once, and the table that arrives is fresh, so the second pass
// of a folder over the limit runs and a walk that was reading the folder when F5 came is followed by another. Real
// trees, the real measure cache, the Workbench model and the List's folder hold.
#include "app/page/listed_folder_sizes.h"
#include "browser/entry_details.h"
#include "shared_totals_rig.h"
#include "test_check.h"
#include "workbench_session_rig.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <limits>
#include <string>

namespace {
  using namespace luciole;
  namespace fs = std::filesystem;
  constexpr int kCount = 8;

  // Folder `i` of `kCount` holds `10 + (2 * i)` files of 100 bytes: more entries than the walk's limit of 31.
  fs::path tree(const fs::path& root) {
    for (int i = 0; i < kCount; ++i) {
      for (int file = 0; file < 10 + (2 * i); ++file) {
        test::shared::put(root / "siblings" / std::format("s{:04}", i) / std::format("f{}", file), 100);
      }
    }
    return root / "siblings";
  }

  std::string whole(int i, int extra) {
    return folderSizeText(100ULL * static_cast<std::uint64_t>(10 + (2 * i)) + static_cast<std::uint64_t>(extra), false);
  }

  bool exactCells(WorkbenchSession& session, int extraInFirst) {
    const auto snapshot = session.model().snapshot();
    if (!snapshot) {
      return false;
    }
    for (int i = 0; i < kCount; ++i) {
      if (snapshot->folderSizeText(std::format("s{:04}", i)) != whole(i, i == 0 ? extraInFirst : 0)) {
        return false;
      }
    }
    return true;
  }

  // F5 in a Workbench over a folder the limit cut: the new table is not stale, the second pass ran and the cells equal
  // the ones before plus the change.
  void workbenchRefreshKeepsThePass() {
    luciole::test::Rig rig(31);
    const auto folder = tree(rig.fixture.root);
    rig.browser.open(Location::fromPath(folder.native()));
    rig.until([&] { return rig.browser.model().snapshot().location == Location::fromPath(folder.native()); });
    rig.services.shareFolderTotals();
    rig.browser.setFolderSizeEnabled(true);
    ListedFolderSizes listed(rig.services.measureCache(), [&rig] { rig.browser.forgetFolderSizes(); });
    const auto shown = Location::fromPath(folder.native());
    listed.sync(&shown, true);
    const auto session = rig.mount();
    rig.until([&] {
      rig.frame(*session);
      return exactCells(*session, 0);
    });
    const auto before = rig.services.measureCache().own(Location::fromPath(folder.native())).measured;
    test::shared::put(folder / "s0000" / "added", 77);
    listed.remeasure(&session->model());
    rig.until([&] {
      rig.frame(*session);
      return exactCells(*session, 77);
    });
    const auto after = rig.services.measureCache().own(Location::fromPath(folder.native()));
    TEST_CHECK(after.measured != before);
    TEST_CHECK(!after.stale && !after.measuring);
  }

  // F5 in a List while the folder's walk still runs: the walk read the folder before the change, so another follows.
  void listRefreshDuringTheWalkWalksAgain() {
    luciole::test::Fixture fixture;
    const auto many = fixture.root / "many";
    constexpr int kFolders = 300;
    for (int i = 0; i < kFolders; ++i) {
      for (int file = 0; file < 3; ++file) {
        test::shared::put(many / std::format("d{:03}", i) / std::format("f{}", file), 10);
      }
    }
    // The walk is held after its third partial table, when the folder's listing has been read.
    test::shared::Gate gate;
    std::atomic<int> partials = 0;
    auto options = test::shared::serviceOptions(gate, std::numeric_limits<std::size_t>::max());
    options.afterPartial = [&] {
      if (++partials == 3) {
        gate.armed = true;
        gate.hold();
      }
    };
    SubtreeMeasureService service(options);
    MeasureCache cache(service);
    const auto place = Location::fromPath(many.native());
    ListedFolderSizes listed(cache, [] {});
    listed.sync(&place, true);
    test::shared::pumpUntil([&] { return gate.heldNow() > 0 && cache.own(place).table != nullptr; });
    listed.remeasure(nullptr);
    test::shared::put(many / "extra", 700);
    for (int i = 0; i < kFolders; ++i) {
      test::shared::put(many / std::format("d{:03}", i) / "g", 5);
    }
    gate.release();
    constexpr std::uint64_t kAll = (kFolders * 35ULL) + 700;
    test::shared::pumpUntil([&] {
      const auto found = cache.own(place);
      return found.table && !found.measuring && !found.stale && found.table->records[0].totals.apparentBytes == kAll;
    });
  }
} // namespace

int main() {
  listRefreshDuringTheWalkWalksAgain();
  workbenchRefreshKeepsThePass();
  return 0;
}
