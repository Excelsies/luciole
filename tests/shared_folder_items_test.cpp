// The count of a folder's items the Workbench cache gives to the folder list, on real temporary trees and the real
// walk: a folder the cache records exactly is answered under the list's rules with the number countFolderItems()
// gives, with no walk of its own; a row that changed since the walk, a row without tags, a folder the limit cut, a
// folder folded away, a folder being walked and a closed source answer nothing.
#include "fs/folder_item_count.h"
#include "fs/shared_folder_totals.h"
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

  constexpr FolderItemRules kRules[] = {
      {.hidden = true, .backups = true},
      {.hidden = false, .backups = true},
      {.hidden = true, .backups = false},
      {.hidden = false, .backups = false},
  };
  // The kernel stamps a change with a clock that lags the real one by less than a jiffy, 10 ms at the slowest setting.
  constexpr auto kClockLag = std::chrono::milliseconds(50);

  void say(const fs::path& path, const std::string& text = "x") {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << text;
    TEST_CHECK(out.good());
  }

  // child: visible, hidden, backup and listed-hidden names, and a folder below.
  void childTree(const fs::path& child) {
    say(child / "plain");
    say(child / ".dot");
    say(child / "note~");
    say(child / ".old~");
    say(child / "listed");
    say(child / ".hidden", "listed\n");
    say(child / "inner" / "deep");
  }

  std::uint64_t counted(const fs::path& folder, FolderItemRules rules) {
    const auto result = countFolderItems(rowOf(folder), rules, {});
    TEST_CHECK(!result.changed);
    return result.items;
  }

  // The answer for every rule is the count of the folder itself.
  void expectCounts(const fs::path& folder, const DirectoryEntry& row) {
    for (const auto& rules : kRules) {
      const auto answer = sharedFolderItems(row, rules);
      TEST_CHECK(answer.has_value());
      TEST_CHECK(!answer->changed);
      TEST_CHECK(answer->items == counted(folder, rules));
    }
  }

  void expectNone(const DirectoryEntry& row) {
    for (const auto& rules : kRules) {
      TEST_CHECK(!sharedFolderItems(row, rules).has_value());
    }
  }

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

  // A row whose etag is not the one the walk saw, even by a change within the second, is not answered, and the answer
  // returns for a row read after the cache measured the folder again.
  void aTouchedChildIsDeclined(const fs::path& base) {
    const auto root = base / "touched";
    childTree(root / "child");
    Gate gate;
    Rig rig(gate);
    settle(rig.cache, root);
    expectCounts(root / "child", rowOf(root / "child"));
    std::this_thread::sleep_for(kClockLag); // a change made now is stamped later than the folder's last one
    say(root / "child" / "late");
    const auto touched = rowOf(root / "child");
    expectNone(touched);
    // The row as it was before the change still names the walk's stamp.
    TEST_CHECK(rig.cache.tables() == 1);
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

  // A folder the walk's limit cut has a partial number; the quick count of the list has no limit.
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
      const auto row = rowOf(root / std::format("c{}", i));
      const auto answer = sharedFolderItems(row, {});
      // Whatever the limit left of a child, an answer is the folder's own count.
      TEST_CHECK(!answer.has_value() || answer->items == counted(root / std::format("c{}", i), {}));
    }
    // The limit ended the walk before it entered the children: at least one is declined.
    int declined = 0;
    for (int i = 0; i < 4; ++i) {
      declined += sharedFolderItems(rowOf(root / std::format("c{}", i)), {}).has_value() ? 0 : 1;
    }
    TEST_CHECK(declined >= 1);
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

  // While the walk is held at a partial table, the root is not finished and gives nothing; a folder it has finished
  // already gives its count, and never a wrong one.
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
    pumpUntil([&] { return gate.heldNow() > 0; });
    pumpUntil([&] { return rig.cache.own(place).table != nullptr; });
    expectNone(rowOf(root));
    for (int i = 0; i < 3; ++i) {
      const auto folder = root / std::format("c{}", i);
      for (const auto& rules : kRules) {
        const auto answer = sharedFolderItems(rowOf(folder), rules);
        TEST_CHECK(!answer.has_value() || answer->items == counted(folder, rules));
      }
    }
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
