// FolderTotalsService with the shared source installed: the totals it publishes are the source's, folders already
// measured are not walked again, a service that refuses on the network check never reaches the source, and what the
// source declines (several roots, no source) is walked as before.
#include "fs/folder_totals.h"
#include "fs/folder_totals_walk.h"
#include "shared_totals_rig.h"
#include "temp_folder.h"
#include "test_check.h"

#include <filesystem>
#include <vector>

namespace {
  using namespace luciole;
  using namespace luciole::test::shared;

  void childTree(const fs::path& child) {
    put(child / "x", 100);
    fs::create_hard_link(child / "x", child / "y");
    fs::create_symlink("x", child / "ln");
    put(child / "sub" / "z", 7);
  }

  void startAndWait(FolderTotalsService& service, std::vector<DirectoryEntry> rows) {
    TEST_CHECK(service.start(rows));
    pumpUntil([&] { return !service.busy(); });
  }

  // The service publishes what the source answers, by the rule of `du`; a second service finds the walk done.
  void sourceAnswers(const fs::path& base) {
    const auto root = base / "answers";
    childTree(root / "child");
    Gate gate;
    Rig rig(gate);
    const auto place = Location::fromPath((root / "child").native());
    FolderTotalsService first;
    startAndWait(first, {rowOf(root / "child")});
    const auto& shared = first.snapshot();
    TEST_CHECK(shared.phase == FolderTotalsPhase::Complete && !shared.partial());
    TEST_CHECK(shared.bytes == 100 + 1 + 7 && shared.files == 2 && shared.folders == 1 && shared.links == 1);
    const auto walked = rig.cache.own(place);
    TEST_CHECK(walked.entry() != nullptr && rig.cache.tables() == 1);
    FolderTotalsService second;
    startAndWait(second, {rowOf(root / "child")});
    TEST_CHECK(second.snapshot() == shared);
    const auto after = rig.cache.own(place);
    TEST_CHECK(after.table == walked.table && after.measured == walked.measured && rig.cache.tables() == 1);
    // Without the source the same service counts every name of the file.
    removeFolderTotalsSource(rig.source.get());
    FolderTotalsService plain;
    startAndWait(plain, {rowOf(root / "child")});
    const auto direct = walkFolderTotals({rowOf(root / "child")}, {}, [](const auto&) {}, {});
    TEST_CHECK(plain.snapshot() == direct && plain.snapshot().bytes != shared.bytes);
  }

  // The network check refuses before the source is asked.
  void networkRefusalComesFirst(const fs::path& base) {
    const auto root = base / "network";
    childTree(root / "child");
    Gate gate;
    Rig rig(gate);
    FolderTotalsService service;
    service.setNetworkFilesystemCheck([](const std::string&) { return true; });
    startAndWait(service, {rowOf(root / "child")});
    TEST_CHECK(service.snapshot().phase == FolderTotalsPhase::Unsupported);
    TEST_CHECK(rig.cache.tables() == 0 && rig.source->waiting() == 0);
  }

  // Several roots are walked as before, with the source installed or not.
  void severalRootsAreWalked(const fs::path& base) {
    const auto root = base / "several";
    childTree(root / "one");
    childTree(root / "two");
    const std::vector rows{rowOf(root / "one"), rowOf(root / "two")};
    const auto direct = walkFolderTotals(rows, {}, [](const auto&) {}, {});
    {
      FolderTotalsService plain;
      startAndWait(plain, rows);
      TEST_CHECK(plain.snapshot() == direct);
    }
    Gate gate;
    Rig rig(gate);
    FolderTotalsService service;
    startAndWait(service, rows);
    TEST_CHECK(service.snapshot() == direct);
    TEST_CHECK(rig.cache.tables() == 0);
  }

  // A service cancelled while its call waits for a walk ends cancelled and leaves nothing waiting.
  void cancelledWhileWaiting(const fs::path& base) {
    const auto root = base / "cancelled";
    childTree(root / "child");
    Gate gate;
    Rig rig(gate);
    gate.armed = true;
    FolderTotalsService service;
    const std::vector rows{rowOf(root / "child")};
    TEST_CHECK(service.start(rows));
    pumpUntil([&] { return gate.heldNow() > 0; });
    service.cancel();
    pumpUntil([&] { return !service.busy(); });
    TEST_CHECK(service.snapshot().phase == FolderTotalsPhase::Cancelled);
    pumpUntil([&] { return rig.source->waiting() == 0; });
    gate.release();
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("folder-totals-shared");
  const auto& base = folder.path();
  sourceAnswers(base);
  networkRefusalComesFirst(base);
  severalRootsAreWalked(base);
  cancelledWhileWaiting(base);
  return 0;
}
