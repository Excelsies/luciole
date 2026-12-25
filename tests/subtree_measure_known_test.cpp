// A walk that takes in the tables of child folders it was given: what a taken-in table costs, what the walk's own
// table then counts, and what a partial table shows while it runs.
#include "fs/subtree_measure.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <glib.h>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {
  namespace fs = std::filesystem;
  using Clock = std::chrono::steady_clock;
  using luciole::Location;
  using luciole::MeasureAmendment;
  using luciole::MeasurePriority;
  using luciole::MeasureTable;
  using luciole::SubtreeMeasureService;

  struct Scratch : luciole::test::TempFolder {
    Scratch() : TempFolder("luciole-measure-known") {}
  };

  void pumpUntil(const std::function<bool()>& done) {
    const auto deadline = Clock::now() + std::chrono::seconds(20);
    while (!done()) {
      while (g_main_context_iteration(nullptr, false)) {
      }
      TEST_CHECK(Clock::now() < deadline);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

  // `folders` folders of `files` files of 10 bytes below `root`.
  Location tree(const fs::path& root, int folders, int files) {
    for (int d = 0; d < folders; ++d) {
      const auto folder = root / std::format("d{:02}", d);
      fs::create_directories(folder);
      for (int f = 0; f < files; ++f) {
        std::ofstream(folder / std::format("f{}", f)) << "0123456789";
      }
    }
    fs::create_directories(root);
    return Location::fromPath(root.native());
  }

  luciole::MeasureServiceOptions quick(std::uint64_t ancestorBudget = 200'000) {
    luciole::MeasureServiceOptions options;
    options.publishInterval = std::chrono::milliseconds(1);
    options.walk.progressPace = 0;
    options.workers = 1;
    options.ancestorBudget = ancestorBudget;
    return options;
  }

  std::shared_ptr<const MeasureTable>
  ancestorWalk(SubtreeMeasureService& service, const Location& folder, std::vector<MeasureAmendment> known) {
    const auto handle = service.request(folder, MeasurePriority::Ancestor, std::move(known));
    pumpUntil([&] { return handle.done(); });
    return handle.table();
  }

  // grand/{parent/{child, side}, other}
  struct Chain {
    Location grand, parent, child;
  };

  Chain chain(const fs::path& base) {
    const auto child = tree(base / "grand" / "parent" / "child", 12, 12);
    tree(base / "grand" / "parent" / "side", 2, 2);
    tree(base / "grand" / "other", 1, 1);
    const auto parent = *child.parent();
    return {.grand = *parent.parent(), .parent = parent, .child = child};
  }

  // A table that took a folder in counts the entries a walk of the whole tree examines, so the walk above it is
  // charged for all of them: a budget between what the parent examined itself and the whole decides the truncation as
  // a walk of the whole tree does.
  void absorbedEntriesAreCharged(const fs::path& base) {
    const auto [grand, parent, child] = chain(base / "charge");
    const auto childTable = std::make_shared<const MeasureTable>(luciole::measureSubtree(child, {}));
    SubtreeMeasureService service(quick());
    const auto parentTable = ancestorWalk(service, parent, {{.name = "child", .table = childTable}});
    const auto wholeParent = luciole::measureSubtree(parent, {});
    TEST_CHECK(parentTable != nullptr && parentTable->entries == wholeParent.entries);
    const auto wholeGrand = luciole::measureSubtree(grand, {});
    // The root's own listing is not budgeted: the exact fit is the whole count less that listing.
    const auto rootListing = static_cast<std::uint64_t>(
        std::distance(fs::directory_iterator(base / "charge" / "grand"), fs::directory_iterator())
    );
    TEST_CHECK(rootListing > 0 && wholeGrand.entries > rootListing);
    const auto exact = wholeGrand.entries - rootListing;
    for (const auto budget : {exact + 1, exact, exact - 1}) {
      luciole::MeasureOptions options;
      options.entryBudget = budget;
      const auto whole = luciole::measureSubtree(grand, options);
      SubtreeMeasureService limited(quick(budget));
      const auto taken = ancestorWalk(limited, grand, {{.name = "parent", .table = parentTable}});
      TEST_CHECK(taken != nullptr);
      TEST_CHECK(whole.truncated == (budget < exact));
      TEST_CHECK(taken->truncated == whole.truncated);
      if (!taken->truncated) {
        TEST_CHECK(taken->records[0].totals == whole.records[0].totals);
      }
    }
  }

  // The folders given are not read: a file removed from the child after its table was made still counts.
  void takenInIsNotReadAgain(const fs::path& base) {
    const auto [grand, parent, child] = chain(base / "once");
    const auto childTable = std::make_shared<const MeasureTable>(luciole::measureSubtree(child, {}));
    const auto before = luciole::measureSubtree(parent, {});
    fs::remove_all(base / "once" / "grand" / "parent" / "child" / "d00");
    SubtreeMeasureService service(quick());
    const auto table = ancestorWalk(service, parent, {{.name = "child", .table = childTable}});
    TEST_CHECK(table != nullptr && table->records[0].totals == before.records[0].totals);
    TEST_CHECK(table->records.size() == before.records.size());
  }

  // Known children never push the table past the amend record limit; the folder over it stays one record with its
  // totals.
  void recordLimitHolds(const fs::path& base) {
    const auto [grand, parent, child] = chain(base / "limit");
    const auto childTable = std::make_shared<const MeasureTable>(luciole::measureSubtree(child, {}));
    const auto whole = luciole::measureSubtree(parent, {});
    auto options = quick();
    options.amendRecordLimit = 8;
    SubtreeMeasureService service(options);
    const auto table = ancestorWalk(service, parent, {{.name = "child", .table = childTable}});
    TEST_CHECK(table != nullptr && table->records.size() <= 8 + 4);
    TEST_CHECK(table->records.size() < whole.records.size());
    TEST_CHECK(table->records[0].totals == whole.records[0].totals);
  }

  // A partial table of a running walk already shows the taken-in folder's totals, without copying its records.
  void partialTablesShowTotalsOnly(const fs::path& base) {
    const auto [grand, parent, child] = chain(base / "partial");
    tree(base / "partial" / "grand" / "parent" / "wide", 40, 40);
    const auto childTable = std::make_shared<const MeasureTable>(luciole::measureSubtree(child, {}));
    const auto whole = luciole::measureSubtree(parent, {});
    std::mutex mutex;
    std::condition_variable wake;
    bool partialSeen = false;
    bool release = false;
    auto options = quick();
    options.afterPartial = [&] {
      std::unique_lock lock(mutex);
      partialSeen = true;
      wake.notify_all();
      wake.wait(lock, [&] { return release; });
    };
    SubtreeMeasureService service(options);
    const auto handle = service.request(parent, MeasurePriority::Ancestor, {{.name = "child", .table = childTable}});
    {
      std::unique_lock lock(mutex);
      TEST_CHECK(wake.wait_for(lock, std::chrono::seconds(20), [&] { return partialSeen; }));
    }
    pumpUntil([&] { return handle.table() != nullptr; });
    const auto partial = handle.table();
    TEST_CHECK(partial != nullptr && partial->partial && !handle.done());
    const auto shown = std::ranges::find(partial->records, "child", &luciole::MeasureRecord::name);
    TEST_CHECK(shown != partial->records.end() && shown->childCount == 0);
    TEST_CHECK(shown->totals == childTable->records[0].totals);
    {
      const std::scoped_lock lock(mutex);
      release = true;
    }
    wake.notify_all();
    pumpUntil([&] { return handle.done(); });
    const auto final = handle.table();
    TEST_CHECK(!final->partial && final->records.size() == whole.records.size());
    // At least the child's files are in the partial total.
    TEST_CHECK(partial->records[0].totals.files >= childTable->records[0].totals.files);
  }
} // namespace

int main() {
  const Scratch scratch;
  absorbedEntriesAreCharged(scratch.path());
  takenInIsNotReadAgain(scratch.path());
  recordLimitHolds(scratch.path());
  partialTablesShowTotalsOnly(scratch.path());
  return 0;
}
