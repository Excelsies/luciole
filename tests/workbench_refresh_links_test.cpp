// A refresh under a lower limit shows the sizes the earlier measure had for the folders the new walk did not enter.
// With a file linked between every pair of top folders, the root in every snapshot is at most the true total, and equal
// to it whenever it is not marked a lower bound.
#include "browser/workbench_model.h"
#include "browser/workbench_services.h"
#include "event_loop/glib_poll_source.h"
#include "temp_folder.h"
#include "test_check.h"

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

  constexpr int kTops = 4;
  constexpr int kFiles = 1500;
  constexpr std::uint64_t kUnlimited = std::numeric_limits<std::uint64_t>::max();

  struct Scratch : luciole::test::TempFolder {
    Scratch() : TempFolder("luciole-refresh-links") {}
  };

  class Pump {
  public:
    void until(const std::function<bool()>& done) {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
      while (!done()) {
        TEST_CHECK(std::chrono::steady_clock::now() < deadline);
        std::vector<pollfd> fds;
        const auto start = m_source.addPollFds(fds);
        const int requested = m_source.pollTimeoutMs();
        TEST_CHECK(::poll(fds.data(), fds.size(), requested < 0 ? 5 : std::min(requested, 5)) >= 0);
        m_source.dispatch(fds, start);
      }
    }

  private:
    GlibPollSource m_source;
  };

  void write(const fs::path& path, std::size_t bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << std::string(bytes, 'x');
    TEST_CHECK(out.good());
  }

  // Slows each walk after a partial table, so snapshots are built while the second pass runs.
  struct Pace {
    std::atomic<bool> armed = false;
    void hold() const {
      if (armed) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
    }
  };

  struct Rig {
    explicit Rig(Pace& pace) : service(options(pace)), cache(service) {}
    static luciole::MeasureServiceOptions options(Pace& pace) {
      luciole::MeasureServiceOptions result;
      result.publishInterval = std::chrono::milliseconds(1);
      result.walk.progressPace = 0;
      result.walk.entryBudget = kUnlimited;
      result.afterPartial = [&pace] { pace.hold(); };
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

  // The held folders of the cache's table of `place`, and whether another top folder is already measured again.
  bool carriedBesideFinished(
      const luciole::MeasureCache& cache, const Location& place, const luciole::WorkbenchSnapshot& snapshot
  ) {
    const auto found = cache.find(place);
    const auto* top = found.entry();
    if (top == nullptr || found.table == nullptr) {
      return false;
    }
    bool held = false;
    bool finished = false;
    for (auto c = top->firstChild; c < top->firstChild + top->childCount; ++c) {
      const auto& record = found.table->records[c];
      const auto id = snapshot.node(record.name);
      if (record.flags.notEntered
          && id != luciole::workbench::kNoNode
          && !snapshot.tree.nodes[id].notEntered
          && snapshot.tree.nodes[id].bytes > 0) {
        held = true;
      }
      finished = finished || (!record.flags.notEntered && !record.flags.partial && record.totals.files > 0);
    }
    return held && finished;
  }

  void refreshUnder(const fs::path& root, std::uint64_t limit, Observed& observed) {
    Pace pace;
    Rig rig(pace);
    luciole::WorkbenchModel model(rig.cache, {.ancestorLevels = 0});
    Pump pump;
    const auto place = Location::fromPath(root.native());
    const auto truth = truthOf(root);
    model.setLocation(place);
    pump.until([&] { return model.snapshot() && !model.measuring(); });
    {
      const auto& top = model.snapshot()->tree.nodes[model.snapshot()->tree.root];
      TEST_CHECK(!top.lowerBound && top.bytes == truth);
    }
    rig.service.setEntryBudget(limit);
    pace.armed = true;
    std::vector<std::shared_ptr<const luciole::WorkbenchSnapshot>> seen;
    model.setChangedCallback([&] {
      if (const auto latest = model.snapshot(); latest && (seen.empty() || seen.back() != latest)) {
        seen.push_back(latest);
        observed.carriedBesideFinished += carriedBesideFinished(rig.cache, place, *latest) ? 1 : 0;
      }
    });
    model.remeasure();
    pump.until([&] { return model.snapshot() && !model.measuring(); });
    model.setChangedCallback({});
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
