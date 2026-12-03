// The item limit of every Workbench walk is the Folder Size Limit setting: the folder's walk, the walks of its
// ancestors (under their smaller budget, capped by it) and the second pass over folders the first walk never entered.
// A changed setting drops every cached table and the page measures again.
#include "browser/workbench_model.h"
#include "browser/workbench_services.h"
#include "model/directory_options.h"
#include "temp_folder.h"
#include "test_check.h"
#include "workbench_walks_rig.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <string>

namespace {
  namespace fs = std::filesystem;
  using luciole::folderSizeItemLimit;
  using luciole::Location;
  using luciole::MeasurePriority;
  using luciole::MeasureTable;
  using luciole::WorkbenchModel;
  using luciole::WorkbenchServices;
  using luciole::test::walks::Pump;

  constexpr int kFolders = 10;
  constexpr int kFiles = 40;
  constexpr std::uint64_t kEntries = kFolders + (kFolders * 2) + (kFolders * kFiles); // what a whole walk examines

  // `count` folders of `files` + `step` * i files of 100 bytes each, in two folders inside each: the limit does not
  // count a folder's own entries, so the files lie below them.
  fs::path makeTree(const fs::path& root, int count, int files, int step) {
    for (int i = 0; i < count; ++i) {
      const auto folder = root / std::format("s{:04}", i);
      for (const auto* below : {"u0", "u1"}) {
        fs::create_directories(folder / below);
      }
      for (int file = 0; file < files + (step * i); ++file) {
        std::ofstream(folder / std::format("u{}", file % 2) / std::format("f{}", file)) << std::string(100, 'x');
      }
    }
    return root;
  }

  std::shared_ptr<const MeasureTable>
  measured(WorkbenchServices& services, const Location& folder, MeasurePriority how) {
    Pump pump;
    auto found = services.measureCache().measure(folder, how);
    pump.until([&] {
      found = services.measureCache().measure(folder, how);
      return !found.measuring;
    });
    return found.table;
  }

  void theSettingCutsTheFoldersWalk(const fs::path& base) {
    const auto location = Location::fromPath(makeTree(base / "cut", kFolders, kFiles, 0).native());
    {
      WorkbenchServices services(folderSizeItemLimit(150));
      const auto table = measured(services, location, MeasurePriority::Current);
      TEST_CHECK(table && table->truncated && table->entries <= kFolders + 150 && table->records[0].flags.truncated);
    }
    for (const int setting : {0, 10000}) {
      WorkbenchServices services(folderSizeItemLimit(setting));
      const auto table = measured(services, location, MeasurePriority::Current);
      TEST_CHECK(table && !table->truncated && table->entries == kEntries && !table->records[0].flags.truncated);
      TEST_CHECK(table->records[0].totals.files == kFolders * kFiles);
    }
  }

  // An Ancestor walk runs under its own smaller budget, which the setting caps.
  void theSettingCapsAnAncestorWalk(const fs::path& base) {
    const auto location = Location::fromPath((base / "cut").native());
    WorkbenchServices services(folderSizeItemLimit(100));
    const auto table = measured(services, location, MeasurePriority::Ancestor);
    TEST_CHECK(table && table->truncated && table->entries <= kFolders + 100);
  }

  const luciole::workbench::Node& rootOf(const WorkbenchModel& model) {
    return model.snapshot()->tree.nodes[model.snapshot()->tree.root];
  }

  // A new limit empties the cache, once, in the services: every page on the cache, the one a user looks at and the
  // ones that are not, measures its folder again under it, with no call of its own. A page made afterwards measures
  // under it too.
  void aChangedSettingDropsTheTables(const fs::path& base) {
    const auto location = Location::fromPath((base / "cut").native());
    WorkbenchServices services(folderSizeItemLimit(30));
    WorkbenchModel model(services.measureCache(), {.ancestorLevels = 0});
    WorkbenchModel other(services.measureCache(), {.ancestorLevels = 0}); // a tab that is not shown
    Pump pump;
    model.setLocation(location);
    other.setLocation(location);
    // Each folder alone is over the limit of 30 entries, so every walk ends as a lower bound.
    pump.until([&] { return model.snapshot() && other.snapshot() && !model.measuring() && !other.measuring(); });
    TEST_CHECK(rootOf(model).lowerBound && rootOf(other).lowerBound);
    const auto before = services.measureCache().tables();
    TEST_CHECK(before > 0);

    // The same limit changes nothing.
    TEST_CHECK(!services.setFolderSizeLimit(folderSizeItemLimit(30)));
    TEST_CHECK(services.measureCache().tables() == before);

    constexpr double kWhole = kFolders * kFiles * 100.0;
    const auto whole = [&](const WorkbenchModel& page) { return !page.measuring() && !rootOf(page).lowerBound; };
    TEST_CHECK(services.setFolderSizeLimit(folderSizeItemLimit(0)));
    pump.until([&] { return whole(model) && whole(other); });
    TEST_CHECK(rootOf(model).bytes == kWhole && rootOf(model).files == kFolders * kFiles);
    TEST_CHECK(rootOf(other).bytes == kWhole && rootOf(other).files == kFolders * kFiles);

    // A page made after the change measures under it.
    WorkbenchModel later(services.measureCache(), {.ancestorLevels = 0});
    later.setLocation(location);
    pump.until([&] { return later.snapshot() && whole(later); });
    TEST_CHECK(rootOf(later).bytes == kWhole);

    // And back: the whole table is dropped too, and every page is cut again.
    const auto cut = [&](const WorkbenchModel& page) { return !page.measuring() && rootOf(page).lowerBound; };
    TEST_CHECK(services.setFolderSizeLimit(folderSizeItemLimit(30)));
    pump.until([&] { return cut(model) && cut(other) && cut(later); });
    TEST_CHECK(rootOf(model).bytes < kWhole && rootOf(other).bytes < kWhole && rootOf(later).bytes < kWhole);
  }

  // The second pass walks each folder the first walk did not finish under the same limit: a folder that fits is exact,
  // one that does not stays a lower bound, whether the first walk was inside it or never reached it.
  void theSecondPassUsesTheSetting(const fs::path& base) {
    constexpr int kCount = 8;
    // 10, 12 ... 24 files of 100 bytes, and the last one with 60.
    const auto root = makeTree(base / "pass", kCount, 10, 2);
    for (int file = 0; file < 60; ++file) {
      fs::create_directories(root / "s0007" / "deep");
      std::ofstream(root / "s0007" / "deep" / std::format("g{}", file)) << std::string(100, 'x');
    }
    const auto location = Location::fromPath(root.native());
    constexpr std::size_t kLimit = 31 + 10; // below the root's folders: the walk ends inside the third or fourth folder
    WorkbenchServices services(kLimit);
    WorkbenchModel model(services.measureCache(), {.ancestorLevels = 0});
    Pump pump;
    model.setLocation(location);
    pump.until([&] { return model.snapshot() && !model.measuring(); });
    int exact = 0;
    int cut = 0;
    for (int i = 0; i < kCount; ++i) {
      const auto text = model.snapshot()->folderSizeText(std::format("s{:04}", i));
      TEST_CHECK(!text.empty());
      (text.starts_with("≥ ") ? cut : exact) += 1;
    }
    // Only the folder with more entries below its own than the limit stays a lower bound.
    TEST_CHECK(model.snapshot()->folderSizeText("s0007").starts_with("≥ "));
    TEST_CHECK(cut == 1 && exact == kCount - 1);
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("workbench-folder-limit");
  theSettingCutsTheFoldersWalk(folder.path());
  theSettingCapsAnAncestorWalk(folder.path());
  aChangedSettingDropsTheTables(folder.path());
  theSecondPassUsesTheSetting(folder.path());
  return 0;
}
