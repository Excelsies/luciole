// The count of a folder's items the Workbench cache gives to the folder list, on real temporary trees and the real
// walk: a folder the cache records exactly is answered under the list's rules with the number countFolderItems()
// gives, with no walk of its own; a row that changed since the walk, a row without tags, a folder the limit cut, a
// folder folded away, a folder being walked and a closed source answer nothing.
#include "fs/folder_item_count.h"
#include "fs/shared_folder_totals.h"
#include "items_fixture.h"
#include "shared_totals_rig.h"
#include "temp_folder.h"
#include "test_check.h"

#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <limits>
#include <optional>
#include <print>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

namespace {
  using namespace luciole;
  using namespace luciole::test::shared;
  using namespace luciole::test::items;

  // Literal numbers for a folder counted by hand: 7 names; hidden: .dot, .old~, listed, .hidden; backups: note~ and
  // .old~.
  void answersFromTheRecordWithNoWalk(const fs::path& base) {
    const auto root = base / "recorded";
    childTree(root / "child");
    say(root / "other" / "f");
    Gate gate;
    Rig rig(gate);
    settle(rig.cache, root);
    TEST_CHECK(rig.cache.tables() == 1);
    const auto row = rowOf(root / "child");
    const auto answer = sharedFolderItems(row, {.hidden = true, .backups = true});
    TEST_CHECK(answer.has_value() && answer->items == 7);
    TEST_CHECK(sharedFolderItems(row, {.hidden = false, .backups = true})->items == 3);
    TEST_CHECK(sharedFolderItems(row, {.hidden = true, .backups = false})->items == 5);
    TEST_CHECK(sharedFolderItems(row, {.hidden = false, .backups = false})->items == 2);
    expectCounts(root / "child", row);
    expectCounts(root / "child" / "inner", rowOf(root / "child" / "inner"));
    // The root answers from its own record.
    expectCounts(root, rowOf(root));
    TEST_CHECK(rig.cache.tables() == 1 && rig.source->waiting() == 0); // nothing was walked or waited for
  }

  // A folder that has a table of its own and is no record in an ancestor's is answered from that table.
  void answersFromItsOwnTable(const fs::path& base) {
    const auto root = base / "own";
    childTree(root / "child");
    Gate gate;
    Rig rig(gate);
    settle(rig.cache, root / "child");
    expectCounts(root / "child", rowOf(root / "child"));
    TEST_CHECK(rig.cache.tables() == 1);
  }

  // A row whose etag is not the one the walk saw, even by a change within the second, is not answered; the row as it
  // was before the change still is, with the count the walk saw, and the answer for a row read after the cache
  // measured the folder again is the new count.
  void aTouchedChildIsDeclined(const fs::path& base) {
    const auto root = base / "touched";
    childTree(root / "child");
    Gate gate;
    Rig rig(gate);
    settle(rig.cache, root);
    const auto before = rowOf(root / "child");
    expectCounts(root / "child", before);
    luciole::test::touchUntilStamped(root / "child", "late");
    const auto touched = rowOf(root / "child");
    expectNone(touched);
    TEST_CHECK(sharedFolderItems(before, {.hidden = true, .backups = true})->items == 7); // the walk's count, by hand
    TEST_CHECK(counted(root / "child", {.hidden = true, .backups = true}) == 8);
    TEST_CHECK(rig.cache.tables() == 1);
    rig.cache.refresh(Location::fromPath(root.native()));
    settle(rig.cache, root);
    expectNone(before); // the walk now saw the change: the earlier row is the older folder
    expectCounts(root / "child", rowOf(root / "child"));
    TEST_CHECK(sharedFolderItems(rowOf(root / "child"), {.hidden = true, .backups = true})->items == 8);
  }

  void aRowWithoutTagsIsDeclined(const fs::path& base) {
    const auto root = base / "untagged";
    childTree(root / "child");
    Gate gate;
    Rig rig(gate);
    settle(rig.cache, root);
    auto row = rowOf(root / "child");
    auto noEtag = row;
    noEtag.tags.etag = false;
    expectNone(noEtag);
    auto noIdentity = row;
    noIdentity.tags.identity = false;
    expectNone(noIdentity);
    auto replaced = row;
    replaced.tags.inode += 1;
    expectNone(replaced);
    expectCounts(root / "child", row);
  }

  // A folder the walk's limit cut has a partial number; the quick count of the list has no limit. The limit ends the
  // walk after the root's own listing and before any child is entered, so all four children are records never
  // entered and cut, and none is answered, nor is the root, whose record the limit cut.
  void aCutChildIsDeclined(const fs::path& base) {
    const auto root = base / "cut";
    for (int i = 0; i < 4; ++i) {
      childTree(root / std::format("c{}", i));
    }
    Gate gate;
    Rig rig(gate, 3);
    settle(rig.cache, root);
    const auto found = rig.cache.find(Location::fromPath(root.native()));
    TEST_CHECK(found.table != nullptr && found.table->truncated);
    for (int i = 0; i < 4; ++i) {
      const auto child = root / std::format("c{}", i);
      const auto record = rig.cache.inAncestor(Location::fromPath(child.native()));
      TEST_CHECK(record.entry() != nullptr && record.entry()->flags.notEntered && record.entry()->flags.truncated);
      expectNone(rowOf(child));
    }
    expectNone(rowOf(root)); // its own record is cut too
  }

  // A child folded into the remainder of the root's record has no record of its own, so it is declined.
  void aFoldedChildIsDeclined(const fs::path& base) {
    const auto root = base / "folded";
    childTree(root / "child");
    say(root / "big1" / "f", std::string(5000, 'x'));
    say(root / "big2" / "f", std::string(6000, 'x'));
    Gate gate;
    auto options = serviceOptions(gate, std::numeric_limits<std::size_t>::max());
    options.walk.childCap = 2; // the two larger folders stay records; child is folded
    SubtreeMeasureService service(options);
    MeasureCache cache(service);
    auto source = SharedFolderTotals::make(cache, std::numeric_limits<std::size_t>::max());
    installFolderTotalsSource(source);
    settle(cache, root);
    const auto found = cache.find(Location::fromPath(root.native()));
    TEST_CHECK(found.entry()->folded != nullptr && found.entry()->folded->find("child") != nullptr);
    expectNone(rowOf(root / "child"));
    expectCounts(root / "big1", rowOf(root / "big1"));
    removeFolderTotalsSource(source.get());
    source->close();
  }

  // While the walk is held at a partial table, the root is not finished and gives nothing, and a child answers exactly
  // when its record is finished: held at the first table all children are still being walked, and at a later one
  // some are finished and answer with their own count while the others and the root do not.
  void aFolderBeingWalkedIsDeclined(const fs::path& base) {
    const auto root = base / "walking";
    for (int i = 0; i < 3; ++i) {
      childTree(root / std::format("c{}", i));
    }
    Gate gate;
    Rig rig(gate);
    gate.armed = true;
    const auto place = Location::fromPath(root.native());
    (void)rig.cache.measure(place, MeasurePriority::Current);
    const auto lease = rig.cache.lease(place);
    int finished = 0;
    int walking = 0;
    const auto mixed = [&] {
      expectNone(rowOf(root));
      finished = 0;
      walking = 0;
      for (int i = 0; i < 3; ++i) {
        const auto folder = root / std::format("c{}", i);
        const auto* record = rig.cache.inAncestor(Location::fromPath(folder.native())).entry();
        TEST_CHECK(record != nullptr);
        if (record->flags.partial) {
          ++walking;
          expectNone(rowOf(folder));
        } else {
          ++finished;
          expectCounts(folder, rowOf(folder));
        }
      }
      return finished > 0 && walking > 0;
    };
    TEST_CHECK(stepUntil(gate, rig.cache, place, 1, mixed));
    gate.release();
    settle(rig.cache, root);
    expectCounts(root, rowOf(root));
  }

  void nothingWithoutASourceOrForOtherRows(const fs::path& base) {
    const auto root = base / "none";
    childTree(root / "child");
    TEST_CHECK(!sharedFolderItems(rowOf(root / "child"), {}).has_value()); // no source installed
    Gate gate;
    Rig rig(gate);
    settle(rig.cache, root);
    // Not a folder, a symlink, a folder not on this machine.
    say(root / "file");
    TEST_CHECK(!sharedFolderItems(rowOf(root / "file"), {}).has_value());
    fs::create_symlink("child", root / "link");
    TEST_CHECK(!sharedFolderItems(rowOf(root / "link"), {}).has_value());
    DirectoryEntry remote;
    remote.place = Location::fromUri("sftp://example.invalid/share");
    remote.type = FileType::Directory;
    TEST_CHECK(!sharedFolderItems(remote, {}).has_value());
    rig.source->close();
    TEST_CHECK(!sharedFolderItems(rowOf(root / "child"), {}).has_value());
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("shared-folder-items");
  const auto& base = folder.path();
  answersFromTheRecordWithNoWalk(base);
  answersFromItsOwnTable(base);
  aTouchedChildIsDeclined(base);
  aRowWithoutTagsIsDeclined(base);
  aCutChildIsDeclined(base);
  aFoldedChildIsDeclined(base);
  aFolderBeingWalkedIsDeclined(base);
  nothingWithoutASourceOrForOtherRows(base);
  std::println("shared_folder_items_test passed");
  return 0;
}
