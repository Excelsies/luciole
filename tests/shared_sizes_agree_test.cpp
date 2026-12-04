// One number for a folder in every view: the Size cell of a List, the Size cell of the Workbench's list and the
// totals of a bare FolderTotalsService (what Properties and the preview ask) agree on trees where the walks of the
// views used to differ, on real trees and with the application's shared source installed. A folder over the limit
// that the follow-up pass finishes ends at the same exact number in both cells; Properties counts a folder the limit
// cut in full, as upstream's walk does, where the cells show a lower bound.
#include "app/page/workbench_session.h"
#include "browser/browser_controller.h"
#include "browser/entry_details.h"
#include "fs/folder_totals.h"
#include "workbench_session_rig.h"

#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <limits>
#include <string>
#include <sys/stat.h>
#include <tuple>
#include <vector>

namespace {
  using namespace luciole;
  using luciole::test::Rig;
  namespace fs = std::filesystem;
  constexpr std::size_t kMiB = 1024 * 1024;

  void write(const fs::path& path, std::size_t bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << std::string(bytes, 'x');
  }

  // Frames and polls until `done`; at most 4000 rounds of at most 5 ms.
  void until(Rig& rig, WorkbenchSession& session, const std::function<bool()>& done) {
    for (std::size_t round = 0; round < 4000 && !done(); ++round) {
      rig.frame(session);
      rig.once();
    }
    TEST_CHECK(done());
  }

  void enter(Rig& rig, const fs::path& folder, std::size_t rows) {
    rig.browser.open(Location::fromPath(folder.native()));
    rig.until([&] {
      return rig.browser.model().snapshot().status == DirectoryStatus::Ready
          && rig.browser.model().rows().size() == rows;
    });
  }

  EntryId rowId(Rig& rig, const std::string& name) {
    for (const auto id : rig.browser.model().rows()) {
      if (rig.browser.model().entry(id)->name == name) {
        return id;
      }
    }
    TEST_CHECK(false);
    return 0;
  }

  const DirectoryEntry& entryOf(Rig& rig, const std::string& name) {
    return *rig.browser.model().entry(rowId(rig, name));
  }

  // The List's cell, asked as a bound row asks, once the row has its totals.
  std::string listCell(Rig& rig, const std::string& name) {
    const auto id = rowId(rig, name);
    rig.until([&] {
      rig.browser.requestFolderSize(id);
      const auto* totals = rig.browser.folderSize(id);
      return totals != nullptr && totals->phase == FolderTotalsPhase::Complete;
    });
    return entryFolderSizeText(*rig.browser.folderSize(id));
  }

  // What a bare service gives, as Properties and the preview ask it: no limit of its own.
  FolderTotalsSnapshot service(Rig& rig, const std::string& name) {
    FolderTotalsService totals;
    const std::vector<DirectoryEntry> roots{entryOf(rig, name)};
    TEST_CHECK(totals.start(roots));
    rig.until([&] { return !totals.busy(); });
    return totals.snapshot();
  }

  void prepare(Rig& rig, std::size_t limit = std::numeric_limits<std::size_t>::max()) {
    rig.services.shareFolderTotals();
    rig.browser.setFolderSizeEnabled(true);
    if (limit != std::numeric_limits<std::size_t>::max()) {
      TEST_CHECK(rig.services.setFolderSizeLimit(limit));
      rig.browser.setFolderSizeLimit(limit);
    }
  }

  // Two folders hold names of one 2 MiB file: each counts it whole, and their parent counts it once, in every view.
  void sharedHardLink() {
    Rig rig;
    prepare(rig);
    const auto pair = rig.fixture.base / "agree" / "hl" / "pair";
    write(pair / "a" / "big", 2 * kMiB);
    fs::create_directories(pair / "b");
    fs::create_hard_link(pair / "a" / "big", pair / "b" / "big");
    const std::string whole = folderSizeText(2 * kMiB, false);
    for (const auto& [folder, names, rows] :
         {std::tuple{pair, std::vector<std::string>{"a", "b"}, std::size_t{2}},
          std::tuple{pair.parent_path(), std::vector<std::string>{"pair"}, std::size_t{1}}}) {
      enter(rig, folder, rows);
      auto session = rig.mount();
      for (const auto& name : names) {
        const auto cell = listCell(rig, name);
        std::string measured;
        until(rig, *session, [&] {
          measured = session->folderSizeText(entryOf(rig, name));
          return !measured.empty();
        });
        const auto totals = service(rig, name);
        TEST_CHECK(totals.phase == FolderTotalsPhase::Complete && !totals.partial() && totals.bytes == 2 * kMiB);
        TEST_CHECK(cell == whole && measured == whole);
      }
    }
  }

  // A folder over the limit that the walk of its parent held, and the follow-up pass then finished alone: the List's
  // cell ends at the exact number the Workbench shows.
  void finishedByThePass() {
    Rig rig;
    prepare(rig, 10);
    const auto parent = rig.fixture.base / "agree" / "pass";
    for (int folder = 0; folder < 4; ++folder) {
      for (int file = 0; file < 8; ++file) {
        write(parent / std::format("f{}", folder) / std::format("x{}", file), 10);
      }
    }
    enter(rig, parent, 4);
    auto session = rig.mount();
    const std::string exact = folderSizeText(80, false);
    for (int folder = 0; folder < 4; ++folder) {
      const auto name = std::format("f{}", folder);
      std::string measured;
      until(rig, *session, [&] {
        measured = session->folderSizeText(entryOf(rig, name));
        return !measured.empty() && measured.find("≥") == std::string::npos;
      });
      std::string cell;
      rig.until([&] {
        rig.browser.forgetFolderSizes(); // the cell asks again, as a bound row does when the walk replaced its table
        cell = listCell(rig, name);
        return cell.find("≥") == std::string::npos;
      });
      TEST_CHECK(measured == exact && cell == exact);
      const auto totals = service(rig, name);
      TEST_CHECK(totals.bytes == 80 && totals.files == 8 && !totals.limited);
    }
  }

  // A symlink, a fifo and a hidden file: the cells show the du number, and the snapshot Properties reads counts each
  // kind.
  void mixedKinds() {
    Rig rig;
    prepare(rig);
    const auto parent = rig.fixture.base / "agree" / "kinds";
    write(parent / "mixed" / "x", 100);
    write(parent / "mixed" / ".hidden", 7);
    fs::create_symlink("x", parent / "mixed" / "ln");
    TEST_CHECK(::mkfifo((parent / "mixed" / "pipe").c_str(), 0600) == 0);
    enter(rig, parent, 1);
    auto session = rig.mount();
    const std::string expected = folderSizeText(108, false); // 100 + 7 + the link's own length 1
    std::string measured;
    until(rig, *session, [&] {
      measured = session->folderSizeText(entryOf(rig, "mixed"));
      return !measured.empty();
    });
    TEST_CHECK(listCell(rig, "mixed") == expected && measured == expected);
    const auto totals = service(rig, "mixed");
    TEST_CHECK(totals.bytes == 108 && totals.files == 2 && totals.links == 1 && totals.other == 1);
    TEST_CHECK(totals.folders == 0 && totals.unavailable == 0 && !totals.partial());
  }

  // The cells follow the limit and show a lower bound for a folder it cut; Properties asks without a limit, so the
  // shared answer is declined and upstream's walk counts the folder in full: its number is larger than the cells'
  // and exact.
  void propertiesCountsInFull() {
    Rig rig;
    prepare(rig, 10);
    const auto parent = rig.fixture.base / "agree" / "cut";
    for (int sub = 0; sub < 6; ++sub) {
      for (int file = 0; file < 8; ++file) {
        write(parent / "deep" / std::format("s{}", sub) / std::format("x{}", file), 10);
      }
    }
    enter(rig, parent, 1);
    auto session = rig.mount();
    rig.settle(*session); // the walk and the follow-up pass are done
    const auto measured = session->folderSizeText(entryOf(rig, "deep"));
    const auto cell = listCell(rig, "deep");
    TEST_CHECK(cell.starts_with("≥") && cell == measured);
    const auto totals = service(rig, "deep");
    TEST_CHECK(totals.phase == FolderTotalsPhase::Complete && !totals.partial() && !totals.limited);
    TEST_CHECK(totals.bytes == 480 && totals.files == 48 && totals.folders == 6);
    TEST_CHECK(cell != folderSizeText(480, false));
  }
} // namespace

int main() {
  sharedHardLink();
  finishedByThePass();
  mixedKinds();
  propertiesCountsInFull();
  return 0;
}
