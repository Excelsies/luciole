// What the shared totals cost under load, on real trees: the time to answer many rows from a measured parent's table,
// and what a crowd of calls waiting for one walk does to GLib's worker pool, which the listings, thumbnails and every
// other folder totals job share. Prints the figures; the checks are bounds a healthy build keeps.
#include "fs/background_job.h"
#include "fs/folder_totals.h"
#include "shared_totals_rig.h"
#include "temp_folder.h"
#include "test_check.h"

#include <charconv>
#include <chrono>
#include <cstdlib>
#include <format>
#include <memory>
#include <print>
#include <string_view>
#include <system_error>
#include <vector>

namespace {
  using namespace luciole;
  using namespace luciole::test::shared;
  using Clock = std::chrono::steady_clock;

  double millis(Clock::duration span) { return std::chrono::duration<double, std::milli>(span).count(); }

  // `count` folders of one file each.
  void wideTree(const fs::path& root, int count) {
    for (int i = 0; i < count; ++i) {
      put(root / std::format("d{:04}", i) / "f", 10);
    }
  }

  // Answers from a measured parent, one call at a time from one worker thread, as a list of rows asks.
  void handOverCost(const fs::path& base) {
    const auto root = base / "wide";
    constexpr int kRows = 1000;
    wideTree(root, kRows);
    Gate gate;
    Rig rig(gate);
    settle(rig.cache, root);
    std::vector<DirectoryEntry> rows;
    rows.reserve(kRows);
    for (int i = 0; i < kRows; ++i) {
      rows.push_back(rowOf(root / std::format("d{:04}", i)));
    }
    std::atomic<bool> done{false};
    std::atomic<int> answered{0};
    Clock::duration took{};
    std::thread worker([&] {
      const auto start = Clock::now();
      const CancelToken token;
      for (const auto& row : rows) {
        const std::span<const DirectoryEntry> roots(&row, 1);
        const auto answer = detail::sharedFolderTotals(roots, token, ~std::size_t{}, [](const auto&) {});
        if (answer && answer->files == 1) {
          ++answered;
        }
      }
      took = Clock::now() - start;
      done = true;
      g_main_context_wakeup(nullptr); // the main context is blocked in its iteration
    });
    // A blocking iteration: the worker's hand-over wakes the context, so no sleep is part of the figure.
    const auto limit = Clock::now() + std::chrono::seconds(60);
    while (!done.load() && Clock::now() < limit) {
      g_main_context_iteration(nullptr, true);
    }
    TEST_CHECK(done.load());
    worker.join();
    std::println(
        "hand-over: {} rows answered from one table in {:.1f} ms, {:.1f} us each (debug build)", answered.load(),
        millis(took), millis(took) * 1000.0 / kRows
    );
    TEST_CHECK(answered == kRows);
    TEST_CHECK(rig.cache.tables() == 1);
    TEST_CHECK(millis(took) / kRows < 20.0);
  }

  // A trivial job on GLib's pool, and how long it takes to run.
  double trivialJob() {
    std::atomic<bool> ran{false};
    const auto start = Clock::now();
    runJob<int>([] { return 1; }, [&ran](auto) { ran = true; });
    pumpUntil([&] { return ran.load(); }, std::chrono::seconds(300));
    return millis(Clock::now() - start);
  }

  // `parked` services each hold a pool thread while the walk they wait for is held; a job of someone else still runs.
  void parkedCalls(const fs::path& base, int parked) {
    const auto root = base / std::format("parked{}", parked);
    wideTree(root, parked);
    Gate gate;
    Rig rig(gate);
    gate.armed = true;
    const auto parent = Location::fromPath(root.native());
    (void)rig.cache.measure(parent, MeasurePriority::Current);
    const auto lease = rig.cache.lease(parent);
    pumpUntil([&] { return gate.heldNow() > 0; });
    std::vector<std::unique_ptr<FolderTotalsService>> services;
    for (int i = 0; i < parked; ++i) {
      services.push_back(std::make_unique<FolderTotalsService>());
      const std::vector rows{rowOf(root / std::format("d{:04}", i))};
      TEST_CHECK(services.back()->start(rows));
    }
    pumpFor(std::chrono::seconds(2));
    const auto waiting = rig.source->waiting();
    const double latency = trivialJob();
    std::println(
        "parked {}: {} calls waiting after 2 s; an unrelated pool job took {:.1f} ms", parked, waiting, latency
    );
    // Within the pool's ten threads the others keep running; beyond them a queued job waits for the pool to grow.
    TEST_CHECK(parked > 8 || latency < 1000.0);
    for (auto& service : services) {
      service->cancel();
    }
    const auto before = Clock::now();
    pumpUntil([&] {
      return rig.source->waiting() == 0 && std::ranges::none_of(services, [](const auto& s) { return s->busy(); });
    });
    std::println("parked {}: all cancelled and gone after {:.0f} ms", parked, millis(Clock::now() - before));
    gate.release();
  }
} // namespace

// With counts as arguments only those are parked (24 shows the pool growing, and takes seconds); without, the cases
// the suite keeps.
int main(int argc, char** argv) {
  const luciole::test::TempFolder folder("shared-folder-totals-load");
  const auto& base = folder.path();
  if (argc > 1) {
    for (int i = 1; i < argc; ++i) {
      int calls = 0;
      const std::string_view count = argv[i];
      if (std::from_chars(count.data(), count.data() + count.size(), calls).ec != std::errc{}) {
        std::println(stderr, "not a number of calls: {}", count);
        return 1;
      }
      parkedCalls(base, calls);
    }
    return 0;
  }
  handOverCost(base);
  parkedCalls(base, 8);
  return 0;
}
