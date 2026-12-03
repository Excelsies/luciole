// A folder the second pass measured shows its own pieces: its node has the folders inside it, down to the detail
// depth, and the pieces of every folder add up to the folder, through a refresh that carries the earlier sizes too.
#include "browser/workbench_model.h"
#include "browser/workbench_services.h"
#include "temp_folder.h"
#include "test_check.h"
#include "workbench/measure.h"
#include "workbench_walks_rig.h"

#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace {
  namespace fs = std::filesystem;
  using luciole::Location;
  using luciole::test::walks::Gate;
  using luciole::test::walks::Pump;
  using luciole::workbench::kNoNode;

  constexpr int kTops = 6;
  constexpr int kInner = 3;
  constexpr int kFiles = 300;
  // Cuts the walk of the whole folder, and not the walk of one top folder alone, which has 903.
  constexpr std::uint64_t kBudget = 1500;

  struct Scratch : luciole::test::TempFolder {
    Scratch() : TempFolder("luciole-splice-model") {}
  };

  // Top folders with no file of their own, each with `kInner` folders of `kFiles` files of 100 bytes.
  fs::path tree(const fs::path& base, const std::string& name) {
    const auto root = base / name;
    for (int t = 0; t < kTops; ++t) {
      for (int u = 0; u < kInner; ++u) {
        for (int f = 0; f < kFiles; ++f) {
          const auto file = root / std::format("t{}", t) / std::format("u{}", u) / std::format("f{}", f);
          fs::create_directories(file.parent_path());
          std::ofstream(file, std::ios::binary) << std::string(100, 'x');
        }
      }
    }
    return root;
  }

  struct Rig {
    explicit Rig(std::uint64_t budget, Gate& gate) : service(options(budget, gate)), cache(service) {}
    static luciole::MeasureServiceOptions options(std::uint64_t budget, Gate& gate) {
      luciole::MeasureServiceOptions result;
      result.publishInterval = std::chrono::milliseconds(1);
      result.walk.progressPace = 0;
      result.walk.entryBudget = budget;
      result.afterPartial = [&gate] { gate.hold(); };
      return result;
    }
    luciole::SubtreeMeasureService service;
    luciole::MeasureCache cache;
  };

  // Whether the pieces of every expanded folder add up to the folder: its entries' areas to its own.
  bool piecesAddUp(const luciole::WorkbenchSnapshot& snapshot) {
    const auto& tree = snapshot.tree;
    for (luciole::workbench::NodeId id = 0; id < tree.nodes.size(); ++id) {
      const auto kids = luciole::workbench::children(tree, id);
      if (kids.empty() || tree.nodes[id].truncated || tree.nodes[id].partial) {
        continue;
      }
      double sum = 0;
      for (const auto kid : kids) {
        sum += luciole::workbench::areaValue(tree, kid, luciole::WorkbenchMeasure::Bytes);
      }
      if (std::abs(sum - luciole::workbench::areaValue(tree, id, luciole::WorkbenchMeasure::Bytes)) > 0.5) {
        return false;
      }
    }
    return true;
  }

  void settle(Pump& pump, luciole::WorkbenchModel& model) {
    pump.until([&] { return model.snapshot() && !model.measuring(); });
  }

  // Every top folder was held and measured alone by the pass, and each shows the folders inside it.
  void passMeasuredFoldersHavePieces(const fs::path& base) {
    Gate gate;
    Rig rig(kBudget, gate);
    luciole::WorkbenchModel model(rig.cache, {.ancestorLevels = 0});
    Pump pump;
    model.setLocation(Location::fromPath(tree(base, "pieces").native()));
    settle(pump, model);
    const auto& snapshot = *model.snapshot();
    const auto& root = snapshot.tree.nodes[snapshot.tree.root];
    TEST_CHECK(!root.lowerBound && root.bytes == kTops * kInner * kFiles * 100);
    for (int t = 0; t < kTops; ++t) {
      const auto id = snapshot.node(std::format("t{}", t));
      TEST_CHECK(id != kNoNode);
      const auto& node = snapshot.tree.nodes[id];
      TEST_CHECK(node.bytes == kInner * kFiles * 100 && !node.notEntered && !node.lowerBound);
      TEST_CHECK(node.childCount == kInner && !node.truncated);
      for (const auto kid : luciole::workbench::children(snapshot.tree, id)) {
        TEST_CHECK(snapshot.tree.nodes[kid].folder && snapshot.tree.nodes[kid].bytes == kFiles * 100);
      }
    }
    TEST_CHECK(piecesAddUp(snapshot));
  }

  // A refresh under a lower limit carries the sizes the earlier measure had, which held pieces of their own: in every
  // snapshot the pieces add up, and in the end every folder has its pieces again.
  void refreshOverSplicedFolders(const fs::path& base) {
    Gate gate;
    Rig rig(kBudget, gate);
    luciole::WorkbenchModel model(rig.cache, {.ancestorLevels = 0});
    Pump pump;
    const auto place = Location::fromPath(tree(base, "refresh").native());
    model.setLocation(place);
    settle(pump, model);
    std::vector<std::shared_ptr<const luciole::WorkbenchSnapshot>> seen;
    model.setChangedCallback([&] {
      if (const auto latest = model.snapshot(); latest && (seen.empty() || seen.back() != latest)) {
        seen.push_back(latest);
      }
    });
    gate.paceMs = 5; // snapshots are built while the pass runs
    gate.armed = true;
    model.remeasure();
    settle(pump, model);
    model.setChangedCallback({});
    TEST_CHECK(seen.size() >= 2);
    for (const auto& snapshot : seen) {
      TEST_CHECK(piecesAddUp(*snapshot));
      for (int t = 0; t < kTops; ++t) {
        const auto id = snapshot->node(std::format("t{}", t));
        TEST_CHECK(id != kNoNode && snapshot->tree.nodes[id].bytes > 0);
      }
    }
    const auto& end = *model.snapshot();
    TEST_CHECK(!end.tree.nodes[end.tree.root].lowerBound && piecesAddUp(end));
    for (int t = 0; t < kTops; ++t) {
      TEST_CHECK(end.tree.nodes[end.node(std::format("t{}", t))].childCount == kInner);
    }
  }
} // namespace

int main() {
  const Scratch scratch;
  passMeasuredFoldersHavePieces(scratch.path());
  refreshOverSplicedFolders(scratch.path());
  return 0;
}
