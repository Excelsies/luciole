#include "browser/measured_tree.h"
#include "temp_folder.h"
#include "test_check.h"
#include "workbench/entry_text.h"
#include "workbench/not_counted.h"
#include "workbench_fixture.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <glib.h>
#include <print>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

// The sentence of a folder whose own entries were not all counted: an entry that could not be read, or a folder that
// changed while it was counted. It has its own words, the general sentence is added only for a folder nothing places,
// and it reaches the tooltip of a folder from a real walk.
namespace {
  constexpr int kSkipExitCode = 77;
  namespace fs = std::filesystem;
  using namespace luciole::workbench;
  using luciole::test::WorkbenchRow;
  using luciole::test::workbenchTree;

  constexpr const char* kCut = "Not counted: some entries could not be read, or changed while they were counted.";

  Tree cutRoot(const std::vector<WorkbenchRow>& rows) {
    auto tree = workbenchTree(rows, 0);
    tree.nodes[0].lowerBound = true;
    tree.nodes[0].entriesCut = true;
    return tree;
  }

  void aCutFolderSaysWhy() {
    auto tree = cutRoot({{.parent = -1, .name = "r", .folder = true, .bytes = 1e9, .items = 1}});
    TEST_CHECK(notCountedText(tree, 0) == kCut);
    const std::vector<NodeId> ids{0};
    TEST_CHECK(notCountedText(tree, ids) == kCut);
    // The flag alone is not a lower bound: an exact folder says nothing.
    tree.nodes[0].lowerBound = false;
    TEST_CHECK(notCountedText(tree, 0).empty());
  }

  // It is told beside what the snapshot can place, and the general sentence still covers a folder it cannot.
  void itJoinsTheOtherSentences() {
    auto tree = cutRoot(
        {{.parent = -1, .name = "r", .folder = true, .bytes = 3e9, .items = 3},
         {.parent = 0, .name = "proc", .folder = true, .bytes = 1e9, .items = 1, .otherFilesystem = true},
         {.parent = 0, .name = "a", .folder = true, .bytes = 1e9, .items = 1}}
    );
    tree.nodes[1].lowerBound = true;
    tree.nodes[1].truncated = true;
    TEST_CHECK(
        notCountedText(tree, 0)
        == "Not counted: proc is on another filesystem; some entries could not be read, or changed while they were "
           "counted."
    );
    tree.nodes[2].lowerBound = true; // a folder that nothing places
    TEST_CHECK(
        notCountedText(tree, 0)
        == "Not counted: proc is on another filesystem; some entries could not be read, or changed while they were "
           "counted; some folders below were not counted in full."
    );
  }

  void pumpUntil(const std::function<bool()>& done) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (!done()) {
      while (g_main_context_iteration(nullptr, false)) {
      }
      TEST_CHECK(std::chrono::steady_clock::now() < deadline);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

  // root/{a 10, sub/{f 20}} with sub readable and not searchable: its entry cannot be examined, so the walk counts an
  // entry it could not read and the root carries the flag.
  void aWalkThatCouldNotReadAnEntry(const fs::path& base) {
    const auto root = base / "unreadable-entry";
    fs::create_directories(root / "sub");
    std::ofstream(root / "a") << std::string(10, 'x');
    std::ofstream(root / "sub" / "f") << std::string(20, 'x');
    fs::permissions(root / "sub", fs::perms::owner_read);
    luciole::SubtreeMeasureService service{{}};
    luciole::MeasureCache cache(service);
    const auto place = luciole::Location::fromPath(root.native());
    pumpUntil([&] {
      const auto found = cache.measure(place, luciole::MeasurePriority::Current);
      return found.entry() != nullptr && !found.measuring && !found.stale;
    });
    fs::permissions(root / "sub", fs::perms::owner_all);
    const luciole::MeasuredTreeInput request{.current = place, .entries = {}, .ancestors = {}, .visits = {}, .now = 0};
    const auto tree = luciole::buildMeasuredTree(request, *cache.view()).tree;
    TEST_CHECK(tree.nodes[tree.root].entriesCut && tree.nodes[tree.root].lowerBound);
    const auto text = entryFacts(tree, tree.root).notCounted;
    // Every folder below reads as a lower bound for the same reason and no flag places it, so the general sentence
    // follows.
    TEST_CHECK(
        text
        == "Not counted: some entries could not be read, or changed while they were counted; some folders below were "
           "not counted in full."
    );
  }
} // namespace

int main() {
  aCutFolderSaysWhy();
  itJoinsTheOtherSentences();
  if (::geteuid() == 0) {
    std::println("skipped: a folder whose entry cannot be read (permission bits do not stop the superuser)");
    return kSkipExitCode;
  }
  const luciole::test::TempFolder folder("workbench-not-counted-cut");
  aWalkThatCouldNotReadAnEntry(folder.path());
  return 0;
}
