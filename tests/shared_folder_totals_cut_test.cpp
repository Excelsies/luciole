// Folders the source cannot count in full, on real temporary trees: a table the ancestor budget cut, a folder the walk
// could not open and a folder whose entries cannot be inspected are left to upstream's walk, which reports why.
#include "fs/folder_totals_walk.h"
#include "shared_totals_rig.h"
#include "temp_folder.h"
#include "test_check.h"

#include <filesystem>
#include <limits>
#include <print>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace {
  using namespace luciole;
  using namespace luciole::test::shared;
  constexpr auto kMost = std::numeric_limits<std::size_t>::max();

  // A table the ancestor budget cut is a lower bound whatever the setting allows: the row's own walk counts it in full.
  void ancestorCutTableIsNotServed(const fs::path& base) {
    const auto root = base / "ancestor";
    for (int i = 0; i < 3; ++i) {
      for (int j = 0; j < 10; ++j) {
        put(root / "top" / std::format("d{}", i) / std::format("f{}", j), 10);
      }
    }
    Gate gate;
    Rig rig(gate, kMost, 250'000, 10);
    const auto top = Location::fromPath((root / "top").native());
    pumpUntil([&] {
      const auto found = rig.cache.measure(top, MeasurePriority::Ancestor);
      return found.entry() != nullptr && !found.measuring && !found.stale;
    });
    TEST_CHECK(rig.cache.own(top).table->truncated);
    const auto answer = Call(rowOf(root / "top")).wait();
    TEST_CHECK(answer.has_value());
    TEST_CHECK(answer->files == 30 && answer->folders == 3 && answer->bytes == 300 && !answer->limited);
    TEST_CHECK(!rig.cache.own(top).table->truncated);
  }

  // A newer table of the folder that the ancestor budget cut does not replace the exact record its parent's table
  // holds: the row is answered from the record, and the cut table stays as it was.
  void aNewerAncestorCutDoesNotReplaceAnExactRecord(const fs::path& base) {
    const auto root = base / "recorded";
    for (int i = 0; i < 3; ++i) {
      for (int j = 0; j < 10; ++j) {
        put(root / "top" / std::format("d{}", i) / std::format("f{}", j), 10);
      }
    }
    Gate gate;
    Rig rig(gate, kMost, 250'000, 10);
    const auto top = Location::fromPath((root / "top").native());
    settle(rig.cache, root);
    TEST_CHECK(rig.cache.inAncestor(top).entry() != nullptr);
    rig.cache.invalidate(top);
    pumpUntil([&] {
      const auto found = rig.cache.measure(top, MeasurePriority::Ancestor);
      return found.entry() != nullptr && !found.measuring && !found.stale;
    });
    TEST_CHECK(rig.cache.own(top).ancestorBudget && rig.cache.own(top).table->truncated);
    const auto answer = Call(rowOf(root / "top")).wait();
    TEST_CHECK(answer.has_value());
    TEST_CHECK(answer->files == 30 && answer->folders == 3 && answer->bytes == 300 && !answer->limited);
    TEST_CHECK(rig.cache.own(top).table->truncated); // no walk of its own was needed
  }

  // Puts a folder's mode back when it goes out of scope.
  struct Unlocked {
    fs::path folder;
    ~Unlocked() {
      std::error_code ignored;
      fs::permissions(folder, fs::perms::owner_all, ignored);
    }
  };

  // A folder the walk could not open is left to upstream's walk, which reports why, through every way to answer.
  void unreadableFolderIsDeclined(const fs::path& base) {
    if (::geteuid() == 0) {
      std::println("unreadable folder: skipped, mode 000 does not stop the superuser");
      return;
    }
    const auto root = base / "unreadable";
    put(root / "big" / "f", 9000);
    put(root / "locked" / "secret", 40);
    const Unlocked guard{root / "locked"};
    fs::permissions(root / "locked", fs::perms::none);
    const auto place = Location::fromPath(root.native());
    {
      // Its record in the parent's table.
      Gate gate;
      Rig rig(gate);
      settle(rig.cache, root);
      TEST_CHECK(rig.cache.inAncestor(Location::fromPath((root / "locked").native())).entry() != nullptr);
      TEST_CHECK(!Call(rowOf(root / "locked")).wait().has_value());
    }
    {
      // Its entry in the folded list of the parent's table.
      Gate gate;
      auto options = serviceOptions(gate, kMost);
      options.walk.childCap = 1;
      SubtreeMeasureService service(options);
      MeasureCache cache(service);
      auto source = SharedFolderTotals::make(cache, kMost);
      installFolderTotalsSource(source);
      settle(cache, root);
      const auto* top = cache.find(place).entry();
      TEST_CHECK(top != nullptr && top->folded != nullptr && top->folded->find("locked") != nullptr);
      TEST_CHECK(!Call(rowOf(root / "locked")).wait().has_value());
      removeFolderTotalsSource(source.get());
      source->close();
    }
    {
      // Its own walk, which ends in a table without records and an error.
      Gate gate;
      Rig rig(gate);
      TEST_CHECK(!Call(rowOf(root / "locked")).wait().has_value());
    }
  }

  // A folder whose entries cannot be inspected (it can be listed and not searched) is a lower bound the limit did not
  // make: the answer says unreadable, not limited.
  void unsearchableFolderIsNotALimit(const fs::path& base) {
    if (::geteuid() == 0) {
      std::println("unsearchable folder: skipped, mode 400 does not stop the superuser");
      return;
    }
    const auto root = base / "unsearchable";
    put(root / "closed" / "f", 40);
    put(root / "other" / "f", 5);
    const Unlocked guard{root / "closed"};
    fs::permissions(root / "closed", fs::perms::owner_read);
    Gate gate;
    Rig rig(gate);
    settle(rig.cache, root);
    const auto answer = Call(rowOf(root / "closed")).wait();
    TEST_CHECK(answer.has_value());
    TEST_CHECK(!answer->limited && answer->unavailable >= 1 && answer->partial());
  }

} // namespace

int main() {
  const luciole::test::TempFolder folder("shared-folder-totals-cut");
  const auto& base = folder.path();
  ancestorCutTableIsNotServed(base);
  aNewerAncestorCutDoesNotReplaceAnExactRecord(base);
  unreadableFolderIsDeclined(base);
  unsearchableFolderIsNotALimit(base);
  return 0;
}
