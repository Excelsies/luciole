// The conditions under which the Workbench cache gives the folder list no count, on a real tree and the real walk: a
// table made stale by a change notification, a folder that cannot be read, a name that failed to be read while the
// table is still being built, a mount point, a root whose listing was cut, a table that saw a change during its walk,
// and a call from another thread. A sibling that is exact is answered in each except the third. The walk marks a mount
// point, a cut listing and a changed table also as cut, so for them the cut flag declines as well. The rule that hides
// a mount root's lost+found has no test here: it needs a folder owned by root at a mount root.
#include "fs/folder_item_count.h"
#include "fs/shared_folder_totals.h"
#include "items_fixture.h"
#include "shared_totals_rig.h"
#include "temp_folder.h"
#include "test_check.h"

#include <atomic>
#include <chrono>
#include <exception>
#include <filesystem>
#include <format>
#include <limits>
#include <optional>
#include <print>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

namespace {
  using namespace luciole;
  using namespace luciole::test::shared;
  using namespace luciole::test::items;

  Location at(const fs::path& path) { return Location::fromPath(path.native()); }

  // A change notification marks the table of the folder and of its ancestors stale; a row it holds is declined until
  // the folder is measured again.
  void aStaleTableIsDeclined(const fs::path& base) {
    const auto root = base / "stale";
    childTree(root / "child");
    childTree(root / "sibling");
    Gate gate;
    Rig rig(gate);
    settle(rig.cache, root);
    const auto row = rowOf(root / "child");
    expectCounts(root / "child", row);
    rig.cache.invalidate(at(root / "child"));
    const auto found = rig.cache.inAncestor(at(root / "child"));
    TEST_CHECK(found.entry() != nullptr && found.stale && !found.measuring);
    expectNone(row);
    expectNone(rowOf(root / "sibling"));
    settle(rig.cache, root);
    expectCounts(root / "child", row);
  }

  // A folder the walk could not open is declined; its sibling is answered.
  void anUnreadableChildIsDeclined(const fs::path& base) {
    if (::geteuid() == 0) {
      std::println("unreadable child: skipped, mode 000 does not stop the superuser");
      return;
    }
    const auto root = base / "unreadable";
    childTree(root / "open");
    childTree(root / "locked");
    fs::permissions(root / "locked", fs::perms::none);
    const struct Unlock {
      fs::path folder;
      ~Unlock() {
        std::error_code ignored;
        fs::permissions(folder, fs::perms::owner_all, ignored);
      }
    } guard{root / "locked"};
    Gate gate;
    Rig rig(gate);
    settle(rig.cache, root);
    const auto found = rig.cache.inAncestor(at(root / "locked"));
    TEST_CHECK(found.entry() != nullptr && found.entry()->flags.unreadable);
    expectNone(rowOf(root / "locked"));
    expectCounts(root / "open", rowOf(root / "open"));
  }

  // A folder that can be listed but not searched: the walk finishes its record while every name in it fails to be read.
  // The engine does not say in which folder, so a table still being built declines every answer once it has met such a
  // failure, and the cache does not keep a count that is short.
  void aFailedNameInAProgressTableIsDeclined(const fs::path& base) {
    if (::geteuid() == 0) {
      std::println("failed name: skipped, mode r-- does not stop the superuser");
      return;
    }
    const auto root = base / "failed-name";
    childTree(root / "open");
    childTree(root / "listed-only");
    fs::permissions(root / "listed-only", fs::perms::owner_read);
    const struct Unlock {
      fs::path folder;
      ~Unlock() {
        std::error_code ignored;
        fs::permissions(folder, fs::perms::owner_all, ignored);
      }
    } guard{root / "listed-only"};
    Gate gate;
    Rig rig(gate);
    gate.armed = true;
    const auto place = at(root);
    (void)rig.cache.measure(place, MeasurePriority::Current);
    const auto lease = rig.cache.lease(place);
    const auto finishedWithFailures = [&] {
      const auto* record = rig.cache.inAncestor(at(root / "listed-only")).entry();
      if (record == nullptr || record->flags.partial) {
        return false;
      }
      expectNone(rowOf(root / "listed-only")); // it would read 0 items
      return true;
    };
    TEST_CHECK(stepUntil(gate, rig.cache, place, 1, finishedWithFailures));
    gate.release();
    settle(rig.cache, root);
    expectNone(rowOf(root / "listed-only")); // the final table marks every record
  }

  // A mount point is a record on another filesystem that the walk marks cut, so two conditions decline it and neither
  // can be tested alone: declined. /dev/shm is one on
  // a machine that has it as a mount of its own.
  void aMountPointIsDeclined() {
    struct stat inner{};
    struct stat outer{};
    if (::stat("/dev/shm", &inner) != 0 || ::stat("/dev", &outer) != 0 || inner.st_dev == outer.st_dev) {
      std::println("no mount point below /dev on this machine: the mount point case is not run");
      return;
    }
    Gate gate;
    Rig rig(gate);
    settle(rig.cache, "/dev");
    const auto found = rig.cache.inAncestor(at("/dev/shm"));
    TEST_CHECK(found.entry() != nullptr);
    TEST_CHECK(found.entry()->flags.otherFilesystem && found.entry()->flags.truncated); // the walk marks both
    expectNone(rowOf("/dev/shm"));
  }

  // A root whose own listing the deadline stopped is cut: no row of it is answered.
  void aCutListingIsDeclined(const fs::path& base) {
    const auto root = base / "listing-cut";
    childTree(root / "child");
    Gate gate;
    auto options = serviceOptions(gate, std::numeric_limits<std::size_t>::max());
    options.walk.deadline = std::chrono::steady_clock::now(); // already past when the walk lists the root
    SubtreeMeasureService service(options);
    MeasureCache cache(service);
    auto source = SharedFolderTotals::make(cache, std::numeric_limits<std::size_t>::max());
    installFolderTotalsSource(source);
    const auto found = settle(cache, root);
    TEST_CHECK(found.entry()->flags.entriesCut);
    TEST_CHECK(found.entry()->flags.truncated); // the walk sets both for a cut listing: neither can be tested alone
    expectNone(rowOf(root));
    removeFolderTotalsSource(source.get());
    source->close();
  }

  // Folders that change while the walk reads them make the table one that saw a change, however often the service
  // walks again. Every record of it is marked cut, so two conditions decline the unchanged sibling, complete and
  // equal to its row, and neither can be tested alone; it is answered again once a walk sees no change.
  void aTableThatSawAChangeIsDeclined(const fs::path& base) {
    constexpr int kChurning = 200;
    constexpr int kMostRounds = 100'000;
    constexpr int kMostWalks = 20;
    const auto root = base / "changed";
    childTree(root / "stable");
    for (int i = 0; i < kChurning; ++i) {
      say(root / std::format("churn{:03}", i) / "file");
    }
    Gate gate;
    Rig rig(gate);
    std::atomic<bool> walked{false};
    std::atomic<int> rounds{0};
    std::thread churn([&] {
      for (int round = 0; round < kMostRounds && !walked.load(); ++round) {
        for (int i = 0; i < kChurning; ++i) {
          const auto probe = root / std::format("churn{:03}", i) / "probe";
          say(probe);
          fs::remove(probe);
        }
        rounds.fetch_add(1);
      }
    });
    // Measure only once the churn is under way, and walk again a bounded number of times until one walk saw it.
    pumpUntil([&] { return rounds.load() >= 1; });
    auto found = settle(rig.cache, root);
    for (int walk = 1; walk < kMostWalks && found.table->changed == 0; ++walk) {
      rig.cache.refresh(at(root));
      found = settle(rig.cache, root);
    }
    walked.store(true);
    churn.join();
    TEST_CHECK(found.table->changed != 0);
    const auto row = rowOf(root / "stable");
    const auto record = rig.cache.inAncestor(at(root / "stable"));
    TEST_CHECK(record.entry() != nullptr);
    TEST_CHECK(!record.entry()->flags.partial && record.entry()->flags.truncated); // a changed table cuts every record
    expectNone(row);
    // A walk that saw no change gives a table that answers.
    rig.cache.refresh(at(root));
    const auto again = settle(rig.cache, root);
    TEST_CHECK(again.table->changed == 0);
    expectCounts(root / "stable", row);
  }

  // The bridge belongs to the main context: a call from another thread fails at once.
  void anotherThreadIsRefused(const fs::path& base) {
    const auto root = base / "thread";
    childTree(root / "child");
    Gate gate;
    Rig rig(gate);
    settle(rig.cache, root);
    const auto row = rowOf(root / "child");
    bool refused = false;
    std::thread([&] {
      try {
        (void)rig.source->items(row, {});
      } catch (const std::logic_error&) {
        refused = true;
      }
    }).join();
    TEST_CHECK(refused);
    TEST_CHECK(rig.source->items(row, {}).has_value()); // the main context still gets its answer
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("shared-folder-items-declines");
  const auto& base = folder.path();
  aStaleTableIsDeclined(base);
  anUnreadableChildIsDeclined(base);
  aFailedNameInAProgressTableIsDeclined(base);
  aMountPointIsDeclined();
  aCutListingIsDeclined(base);
  aTableThatSawAChangeIsDeclined(base);
  anotherThreadIsRefused(base);
  std::println("shared_folder_items_declines_test passed");
  return 0;
}
