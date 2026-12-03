// A refresh under a lower limit shows the sizes the earlier measure had for the folders the new walk did not enter.
// With a file linked between every pair of top folders, the root in every snapshot is at most the true total, and equal
// to it whenever it is not marked a lower bound.
#include "browser/workbench_model.h"
#include "browser/workbench_services.h"
#include "temp_folder.h"
#include "test_check.h"
#include "workbench_walks_rig.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <limits>
#include <memory>
#include <poll.h>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <vector>

namespace {
  namespace fs = std::filesystem;
  using luciole::Location;
  using luciole::test::walks::Gate;
  using luciole::test::walks::Pump;

  constexpr int kTops = 4;
  constexpr int kFiles = 1500;
  constexpr std::uint64_t kUnlimited = std::numeric_limits<std::uint64_t>::max();

  struct Scratch : luciole::test::TempFolder {
    Scratch() : TempFolder("luciole-refresh-links") {}
  };

  void write(const fs::path& path, std::size_t bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << std::string(bytes, 'x');
    TEST_CHECK(out.good());
  }

  struct Rig {
    explicit Rig(Gate& gate) : service(options(gate)), cache(service) {}
    static luciole::MeasureServiceOptions options(Gate& gate) {
      luciole::MeasureServiceOptions result;
      result.publishInterval = std::chrono::milliseconds(1);
      result.walk.progressPace = 0;
      result.walk.entryBudget = kUnlimited;
      result.afterPartial = [&gate] { gate.hold(); };
      return result;
    }
    luciole::SubtreeMeasureService service;
    luciole::MeasureCache cache;
  };

  // Top folders with files of their own, and one file linked between every pair; the folders are made in `order`.
  fs::path tree(const fs::path& base, const std::string& name, const std::vector<int>& order) {
    const auto root = base / name;
    for (const int top : order) {
      for (int file = 0; file < kFiles; ++file) {
        write(root / std::format("t{}", top) / std::format("f{}", file), static_cast<std::size_t>(100 + top));
      }
    }
    for (int a = 0; a < kTops; ++a) {
      for (int b = a + 1; b < kTops; ++b) {
        const auto file = root / std::format("t{}", a) / std::format("pair{}{}", a, b);
        write(file, static_cast<std::size_t>(700 + (10 * a) + b));
        fs::create_hard_link(file, root / std::format("t{}", b) / std::format("pair{}{}", a, b));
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

  struct Observed {
    int snapshots = 0;
    int carriedBesideFinished = 0; // a held folder carried while a folder sharing with it was already measured again
  };

  // Whether the table of `place` holds a folder the walk did not finish beside one it did, and the number of held ones.
  struct Held {
    int held = 0;
    bool finished = false;
  };

  Held heldIn(const luciole::MeasureCache& cache, const Location& place) {
    Held result;
    const auto found = cache.find(place);
    const auto* top = found.entry();
    if (top == nullptr || found.table == nullptr || found.record != 0 || found.measuring || found.stale) {
      return result;
    }
    for (auto c = top->firstChild; c < top->firstChild + top->childCount; ++c) {
      const auto& record = found.table->records[c];
      result.held += record.flags.notEntered ? 1 : 0;
      result.finished =
          result.finished || (!record.flags.notEntered && !record.flags.partial && record.totals.files > 0);
    }
    return result;
  }

  // Whether a held folder of the table shows a size in the snapshot, though the walk of it has not been applied.
  bool heldFolderCarried(
      const luciole::MeasureCache& cache, const Location& place, const luciole::WorkbenchSnapshot& snapshot
  ) {
    const auto found = cache.find(place);
    const auto* top = found.entry();
    if (top == nullptr || found.table == nullptr) {
      return false;
    }
    for (auto c = top->firstChild; c < top->firstChild + top->childCount; ++c) {
      const auto& record = found.table->records[c];
      const auto id = snapshot.node(record.name);
      if (record.flags.notEntered
          && id != luciole::workbench::kNoNode
          && !snapshot.tree.nodes[id].notEntered
          && snapshot.tree.nodes[id].bytes > 0) {
        return true;
      }
    }
    return false;
  }

  // Measures `root` whole, then again under `limit`. The second pass is held at its first partial table once the new
  // walk's table has held folders, so the snapshot made from that table is the one looked at, whatever the timing.
  void refreshUnder(const fs::path& root, std::uint64_t limit, Observed& observed) {
    Gate gate;
    Rig rig(gate);
    const auto place = Location::fromPath(root.native());
    // First among the cache's listeners, so the gate is armed before the model starts the pass's walks.
    bool armedOnce = false;
    const auto arming = rig.cache.addListener([&] {
      if (!armedOnce && heldIn(rig.cache, place).held > 0) {
        armedOnce = true;
        gate.armed = true;
      }
    });
    luciole::WorkbenchModel model(rig.cache, {.ancestorLevels = 0});
    Pump pump;
    const auto truth = truthOf(root);
    model.setLocation(place);
    pump.until([&] { return model.snapshot() && !model.measuring(); });
    {
      const auto& top = model.snapshot()->tree.nodes[model.snapshot()->tree.root];
      TEST_CHECK(!top.lowerBound && top.bytes == truth);
    }
    rig.service.setEntryBudget(limit);
    std::vector<std::shared_ptr<const luciole::WorkbenchSnapshot>> seen;
    model.setChangedCallback([&] {
      if (const auto latest = model.snapshot(); latest && (seen.empty() || seen.back() != latest)) {
        seen.push_back(latest);
      }
    });
    model.remeasure();
    pump.until([&] { return gate.heldNow() > 0 || (model.snapshot() && !model.measuring()); });
    if (gate.heldNow() > 0) {
      const auto table = heldIn(rig.cache, place);
      TEST_CHECK(table.held > 0);
      if (table.finished) {
        pump.until([&] { return heldFolderCarried(rig.cache, place, *model.snapshot()); });
        ++observed.carriedBesideFinished;
      }
      gate.release();
    }
    pump.until([&] { return model.snapshot() && !model.measuring(); });
    model.setChangedCallback({});
    rig.cache.removeListener(arming);
    for (const auto& snapshot : seen) {
      const auto& top = snapshot->tree.nodes[snapshot->tree.root];
      TEST_CHECK(top.bytes <= truth);
      TEST_CHECK(top.lowerBound || top.bytes == truth);
      ++observed.snapshots;
    }
  }
} // namespace

int main() {
  const Scratch scratch;
  Observed observed;
  const std::vector<std::vector<int>> orders{{0, 1, 2, 3}, {3, 2, 1, 0}};
  for (std::size_t i = 0; i < orders.size(); ++i) {
    const auto root = tree(scratch.path(), std::format("order{}", i), orders[i]);
    for (std::uint64_t limit = 1700; limit <= 5900; limit += 600) {
      refreshUnder(root, limit, observed);
    }
  }
  TEST_CHECK(observed.snapshots > 0);
  TEST_CHECK(observed.carriedBesideFinished > 0); // the case the test is about occurred
  return 0;
}
