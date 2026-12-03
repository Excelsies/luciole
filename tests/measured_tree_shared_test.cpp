// A file shared by two folders of one walk: each folder's number counts it as du does, the parent counts it once, and
// the area the layout divides gives it to one folder, so the pieces of the parent add up to the parent.
#include "browser/measured_tree.h"
#include "temp_folder.h"
#include "test_check.h"
#include "workbench/measure.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <glib.h>
#include <string>
#include <thread>

namespace {
  namespace fs = std::filesystem;
  using luciole::Location;
  using luciole::MeasureCache;
  using luciole::MeasurePriority;
  using luciole::SubtreeMeasureService;
  using luciole::WorkbenchMeasure;
  using luciole::workbench::kNoNode;
  using luciole::workbench::NodeId;
  using luciole::workbench::Tree;

  struct Scratch : luciole::test::TempFolder {
    Scratch() : TempFolder("luciole-tree-shared") {}
  };

  void writeFile(const fs::path& path, std::size_t bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << std::string(bytes, 'x');
    TEST_CHECK(out.good());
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

  // p/{left/{x 7000, only 100}, right/{x2 (a name of x) 7000, y 200}, top 5}
  fs::path sharedFixture(const fs::path& base) {
    const auto folder = base / "p";
    writeFile(folder / "left" / "x", 7000);
    writeFile(folder / "left" / "only", 100);
    fs::create_directories(folder / "right");
    fs::create_hard_link(folder / "left" / "x", folder / "right" / "x2");
    writeFile(folder / "right" / "y", 200);
    writeFile(folder / "top", 5);
    return folder;
  }

  luciole::MeasuredTree measure(const fs::path& folder, const luciole::MeasureServiceOptions& options) {
    SubtreeMeasureService service(options);
    MeasureCache cache(service);
    pumpUntil([&] {
      const auto found = cache.measure(Location::fromPath(folder.native()), MeasurePriority::Current);
      return found.entry() != nullptr && !found.measuring && !found.stale;
    });
    const luciole::MeasuredTreeInput request{
        .current = Location::fromPath(folder.native()), .entries = {}, .ancestors = {}, .visits = {}, .now = 0
    };
    return luciole::buildMeasuredTree(request, *cache.view());
  }

  NodeId named(const Tree& tree, NodeId parent, const std::string& name) {
    for (const auto id : luciole::workbench::children(tree, parent)) {
      if (tree.nodes[id].name == name) {
        return id;
      }
    }
    return kNoNode;
  }

  double areaOfChildren(const Tree& tree, NodeId folder, WorkbenchMeasure measure) {
    double sum = 0;
    for (const auto id : luciole::workbench::children(tree, folder)) {
      // A file counts as one file below its folder.
      const bool file = measure == WorkbenchMeasure::Files && !tree.nodes[id].folder;
      sum += file ? 1.0 : luciole::workbench::areaValue(tree, id, measure);
    }
    return sum;
  }

  void bothFoldersShowItAndTheAreaGivesItToOne(const fs::path& base) {
    const auto measured = measure(sharedFixture(base), {});
    const auto& tree = measured.tree;
    const auto left = named(tree, tree.root, "left");
    const auto right = named(tree, tree.root, "right");
    TEST_CHECK(left != kNoNode && right != kNoNode);
    using luciole::workbench::areaValue;
    // Shown numbers: each folder counts the shared file, the parent once.
    TEST_CHECK(tree.nodes[left].bytes == 7100 && tree.nodes[left].files == 2);
    TEST_CHECK(tree.nodes[right].bytes == 7200 && tree.nodes[right].files == 2);
    TEST_CHECK(tree.nodes[tree.root].bytes == 7305 && tree.nodes[tree.root].files == 4);
    TEST_CHECK(luciole::workbench::measureValue(tree, right, WorkbenchMeasure::Bytes) == 7200);
    // The area: the first folder owns the file.
    TEST_CHECK(
        areaValue(tree, left, WorkbenchMeasure::Bytes) == 7100 && areaValue(tree, left, WorkbenchMeasure::Files) == 2
    );
    TEST_CHECK(
        areaValue(tree, right, WorkbenchMeasure::Bytes) == 200 && areaValue(tree, right, WorkbenchMeasure::Files) == 1
    );
    TEST_CHECK(
        areaOfChildren(tree, tree.root, WorkbenchMeasure::Bytes) == areaValue(tree, tree.root, WorkbenchMeasure::Bytes)
    );
    TEST_CHECK(
        areaOfChildren(tree, tree.root, WorkbenchMeasure::Files) == areaValue(tree, tree.root, WorkbenchMeasure::Files)
    );
    TEST_CHECK(areaValue(tree, tree.root, WorkbenchMeasure::Bytes) == 7305);
    // The weight a layout divides follows the area, and the shares of the children add up.
    const luciole::workbench::LayoutSettings settings{.emphasis = 1.0};
    TEST_CHECK(luciole::workbench::weight(tree, left, settings) == 7101);
    TEST_CHECK(luciole::workbench::weight(tree, right, settings) == 201);
    double shares = 0;
    for (const auto share : luciole::workbench::shares(tree, tree.root, settings)) {
      shares += share;
    }
    TEST_CHECK(shares > 0.999999 && shares < 1.000001);
    TEST_CHECK(luciole::workbench::share(tree, left, settings) == 7101.0 / (7101 + 201 + 6));
  }

  // The folder remainder is a piece of the picture: it holds what its folders own, in its area and in its number.
  void remaindersAreOwned(const fs::path& base) {
    luciole::MeasureServiceOptions options;
    options.walk.childCap = 1;
    const auto measured = measure(sharedFixture(base / "folded"), options);
    const auto& tree = measured.tree;
    TEST_CHECK(measured.remainders.size() == 1);
    const auto& rest = tree.nodes[measured.remainders[0]];
    // "right" is kept, as the larger of the two by the number it shows; "left" is folded and owns the file.
    TEST_CHECK(rest.folder && rest.items == 1 && rest.bytes == 7100 && rest.files == 2 && rest.sharedBytes == 0);
    const auto right = named(tree, tree.root, "right");
    TEST_CHECK(right != kNoNode && tree.nodes[right].bytes == 7200);
    TEST_CHECK(
        areaOfChildren(tree, tree.root, WorkbenchMeasure::Bytes)
        == luciole::workbench::areaValue(tree, tree.root, WorkbenchMeasure::Bytes)
    );
  }

  // p/{a/{x 7000, only 100}, b/{x2 (a name of x), y 200}, c/{big 9000}}: the table of p keeps c and folds a and b, and
  // a owns x. With b the open folder, the remainder in the level of p has to give up what b owns there, 200 bytes
  // and one file, not the 7200 bytes b shows from its own table.
  void ancestorRemainderGivesUpWhatTheFolderOwnedThere(const fs::path& base) {
    const auto folder = base / "ancestor" / "p";
    writeFile(folder / "a" / "x", 7000);
    writeFile(folder / "a" / "only", 100);
    fs::create_directories(folder / "b");
    fs::create_hard_link(folder / "a" / "x", folder / "b" / "x2");
    writeFile(folder / "b" / "y", 200);
    writeFile(folder / "c" / "big", 9000);
    luciole::MeasureServiceOptions options;
    options.walk.childCap = 1;
    SubtreeMeasureService service(options);
    MeasureCache cache(service);
    const auto parent = Location::fromPath(folder.native());
    const auto current = Location::fromPath((folder / "b").native());
    pumpUntil([&] {
      const auto above = cache.measure(parent, MeasurePriority::Current);
      const auto below = cache.measure(current, MeasurePriority::Current);
      return above.entry() != nullptr && !above.measuring && below.entry() != nullptr && !below.measuring;
    });
    const luciole::MeasuredTreeInput request{
        .current = current, .entries = {}, .ancestors = {{.location = parent, .entries = {}}}, .visits = {}, .now = 0
    };
    const auto built = luciole::buildMeasuredTree(request, *cache.view());
    const auto& tree = built.tree;
    TEST_CHECK(tree.nodes[tree.root].bytes == 7200 && tree.ancestors.size() == 1);
    const auto rest = named(tree, tree.ancestors[0], "");
    TEST_CHECK(rest != kNoNode && tree.nodes[rest].folder);
    TEST_CHECK(tree.nodes[rest].items == 1 && tree.nodes[rest].bytes == 7100 && tree.nodes[rest].files == 2);
  }
} // namespace

int main() {
  const Scratch scratch;
  bothFoldersShowItAndTheAreaGivesItToOne(scratch.path());
  remaindersAreOwned(scratch.path());
  ancestorRemainderGivesUpWhatTheFolderOwnedThere(scratch.path());
  return 0;
}
