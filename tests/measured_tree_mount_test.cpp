// The folder remainder of a table says another filesystem lies inside when a folder folded into it does.
#include "browser/measured_tree.h"
#include "temp_folder.h"
#include "test_check.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <glib.h>
#include <string>
#include <thread>
#include <vector>

namespace {
  namespace fs = std::filesystem;
  using luciole::Location;
  using luciole::MeasureCache;
  using luciole::MeasuredTreeInput;
  using luciole::MeasurePriority;
  using luciole::SubtreeMeasureService;

  struct Scratch : luciole::test::TempFolder {
    Scratch() : TempFolder("luciole-tree-mount") {}
  };

  void pumpUntil(const std::function<bool()>& done) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (!done()) {
      while (g_main_context_iteration(nullptr, false)) {
      }
      TEST_CHECK(std::chrono::steady_clock::now() < deadline);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

  void writeFile(const fs::path& path, std::size_t bytes) { std::ofstream(path) << std::string(bytes, 'x'); }

  Location at(const fs::path& path) { return Location::fromPath(path.native()); }

  void settle(MeasureCache& cache, const fs::path& folder) {
    pumpUntil([&] {
      const auto found = cache.measure(at(folder), MeasurePriority::Current);
      return found.entry() != nullptr && !found.measuring && !found.stale;
    });
  }

  MeasuredTreeInput input(const fs::path& current) {
    return {.current = at(current), .entries = {}, .ancestors = {}, .visits = {}, .now = 0};
  }

  // The folder remainder says another filesystem lies inside when a folder folded into it does, and not otherwise.
  void foldedMarkReachesTheRemainder(const fs::path& base) {
    const auto root = base / "mk";
    for (const auto* name : {"s0", "s1", "s2"}) {
      fs::create_directories(root / name);
      writeFile(root / name / "own", 10);
    }
    luciole::MeasureServiceOptions options;
    options.walk.childCap = 0;
    options.walk.entryBudget = 3; // the root's three folders: none is entered
    SubtreeMeasureService service(options);
    MeasureCache cache(service);
    settle(cache, root);
    const auto found = cache.find(at(root));
    TEST_CHECK(found.entry() != nullptr && found.entry()->folded != nullptr);
    const auto remainderOf = [&](const MeasureCache& from) {
      const auto measured = luciole::buildMeasuredTree(input(root), *from.view());
      TEST_CHECK(measured.remainders.size() == 1);
      return measured.tree.nodes[measured.remainders[0]];
    };
    TEST_CHECK(!remainderOf(cache).otherFilesystemBelow);
    std::vector<luciole::MeasureAmendment> amendments;
    for (const auto* name : {"s0", "s1", "s2"}) {
      amendments.push_back(luciole::amendmentOf(name, luciole::measureSubtree(at(root / name), {})));
    }
    amendments[1].flags.otherFilesystemBelow = true;
    TEST_CHECK(cache.amend(at(root), found.table, amendments) != nullptr);
    const auto rest = remainderOf(cache);
    TEST_CHECK(rest.folder && rest.otherFilesystemBelow && !rest.lowerBound);
  }
} // namespace

int main() {
  const Scratch scratch;
  foldedMarkReachesTheRemainder(scratch.path());
  return 0;
}
