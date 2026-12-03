// Folders of a measure that share files with several names show their own pieces when the second pass has measured
// them, and the pieces of every folder add up, whichever folder owns a shared file, through a refresh as well.
#include "browser/workbench_model.h"
#include "browser/workbench_services.h"
#include "temp_folder.h"
#include "test_check.h"
#include "workbench_pieces.h"
#include "workbench_walks_rig.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <string>
#include <sys/stat.h>
#include <vector>

namespace {
  namespace fs = std::filesystem;
  using luciole::Location;
  using luciole::test::piecesAddUp;
  using luciole::test::walks::Gate;
  using luciole::test::walks::Pump;
  using luciole::workbench::kNoNode;

  constexpr int kTops = 5;
  constexpr int kInner = 3;
  constexpr int kFiles = 300;
  // Cuts the walk of the whole folder, and not the walk of one top folder alone, which has about 900 entries.
  constexpr std::uint64_t kBudget = 1500;

  struct Scratch : luciole::test::TempFolder {
    Scratch() : TempFolder("luciole-splice-links-model") {}
  };

  // Top folders with no file of their own, each with `kInner` folders of `kFiles` files of 100 bytes, and a file of
  // 700 bytes shared between every pair of top folders, in the first folder of one and the second of the other.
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
    for (int a = 0; a < kTops; ++a) {
      for (int b = a + 1; b < kTops; ++b) {
        const auto file = root / std::format("t{}", a) / "u0" / std::format("pair{}{}", a, b);
        std::ofstream(file, std::ios::binary) << std::string(700, 'x');
        fs::create_hard_link(file, root / std::format("t{}", b) / "u1" / std::format("pair{}{}", a, b));
      }
    }
    return root;
  }

  // The bytes of every file below `root`, a file with several names once.
  double truthOf(const fs::path& root) {
    double total = 0;
    std::vector<std::uint64_t> seen;
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
      struct stat info{};
      TEST_CHECK(::lstat(entry.path().c_str(), &info) == 0);
      if (S_ISDIR(info.st_mode) || std::ranges::find(seen, info.st_ino) != seen.end()) {
        continue;
      }
      seen.push_back(info.st_ino);
      total += static_cast<double>(info.st_size);
    }
    return total;
  }

  struct Rig {
    explicit Rig(Gate& gate) : service(options(gate)), cache(service) {}
    static luciole::MeasureServiceOptions options(Gate& gate) {
      luciole::MeasureServiceOptions result;
      result.publishInterval = std::chrono::milliseconds(1);
      result.walk.progressPace = 0;
      result.walk.entryBudget = kBudget;
      result.afterPartial = [&gate] { gate.hold(); };
      return result;
    }
    luciole::SubtreeMeasureService service;
    luciole::MeasureCache cache;
  };

  void settle(Pump& pump, luciole::WorkbenchModel& model) {
    pump.until([&] { return model.snapshot() && !model.measuring(); });
  }

  void everyTopHasItsPieces(const luciole::WorkbenchSnapshot& snapshot) {
    for (int t = 0; t < kTops; ++t) {
      const auto id = snapshot.node(std::format("t{}", t));
      TEST_CHECK(id != kNoNode && snapshot.tree.nodes[id].childCount == kInner && !snapshot.tree.nodes[id].truncated);
    }
  }

  // Every top folder shares files with the others and was measured alone: each shows its folders, and the root, which
  // counts each shared file once, is exact.
  void foldersThatShareFilesHavePieces(const fs::path& base) {
    Gate gate;
    Rig rig(gate);
    luciole::WorkbenchModel model(rig.cache, {.ancestorLevels = 0});
    Pump pump;
    const auto root = tree(base, "pieces");
    model.setLocation(Location::fromPath(root.native()));
    settle(pump, model);
    const auto& snapshot = *model.snapshot();
    const auto& top = snapshot.tree.nodes[snapshot.tree.root];
    TEST_CHECK(!top.lowerBound && top.bytes == truthOf(root));
    everyTopHasItsPieces(snapshot);
    TEST_CHECK(piecesAddUp(snapshot));
  }

  // A refresh carries the earlier sizes of folders held again, which shared files: in every snapshot the pieces add up.
  void refreshOverFoldersThatShareFiles(const fs::path& base) {
    Gate gate;
    Rig rig(gate);
    luciole::WorkbenchModel model(rig.cache, {.ancestorLevels = 0});
    Pump pump;
    const auto root = tree(base, "refresh");
    model.setLocation(Location::fromPath(root.native()));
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
    const auto truth = truthOf(root);
    for (const auto& snapshot : seen) {
      const auto& top = snapshot->tree.nodes[snapshot->tree.root];
      TEST_CHECK(piecesAddUp(*snapshot) && top.bytes <= truth && (top.lowerBound || top.bytes == truth));
    }
    const auto& end = *model.snapshot();
    TEST_CHECK(!end.tree.nodes[end.tree.root].lowerBound && end.tree.nodes[end.tree.root].bytes == truth);
    everyTopHasItsPieces(end);
    TEST_CHECK(piecesAddUp(end));
  }
} // namespace

int main() {
  const Scratch scratch;
  foldersThatShareFilesHavePieces(scratch.path());
  refreshOverFoldersThatShareFiles(scratch.path());
  return 0;
}
