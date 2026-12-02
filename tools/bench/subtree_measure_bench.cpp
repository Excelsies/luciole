// Headless Workbench walk benchmark: one measureSubtree() call per measured run over a native folder.
// Prints one JSON object per measured run on stdout.
// Usage: luciole-subtree-measure-bench <folder> [runs] [--unbounded] [--no-progress]
// Defaults are the product's (MeasureOptions{} with its 100 ms partial tables); --unbounded lifts the entry budget
// to the walker's own ceiling, --no-progress passes no progress callback.

#include "fs/subtree_measure_walk.h"

#include <charconv>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <memory>
#include <print>
#include <string_view>
#include <sys/resource.h>

namespace {
  using Clock = std::chrono::steady_clock;

  double processCpuMs() {
    timespec value{};
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &value);
    return (static_cast<double>(value.tv_sec) * 1e3) + (static_cast<double>(value.tv_nsec) / 1e6);
  }

  // Highest resident memory of the process so far, which includes the table the last run kept alive.
  long peakResidentMiB() {
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    return usage.ru_maxrss / 1024;
  }
} // namespace

int main(int argc, char** argv) {
  const char* folder = nullptr;
  int runs = 3;
  bool unbounded = false;
  bool progress = true;
  bool haveRuns = false;
  for (int i = 1; i < argc; ++i) {
    const std::string_view text(argv[i]);
    if (text == "--unbounded") {
      unbounded = true;
    } else if (text == "--no-progress") {
      progress = false;
    } else if (folder == nullptr) {
      folder = argv[i];
    } else if (
        !haveRuns && std::from_chars(text.data(), text.data() + text.size(), runs).ec == std::errc{} && runs >= 1
    ) {
      haveRuns = true;
    } else {
      std::println(stderr, "usage: {} <folder> [runs] [--unbounded] [--no-progress]", argv[0]);
      return EXIT_FAILURE;
    }
  }
  if (folder == nullptr || folder[0] != '/') {
    std::println(stderr, "usage: {} <absolute folder> [runs] [--unbounded] [--no-progress]", argv[0]);
    return EXIT_FAILURE;
  }
  const auto root = luciole::Location::fromPath(folder);
  luciole::MeasureOptions options;
  if (unbounded) {
    options.entryBudget = ~std::uint64_t{0};
  }
  // The product stores each partial table behind a shared pointer; the bench does the same and drops it.
  std::shared_ptr<const luciole::MeasureTable> latest;
  const luciole::MeasureProgress onProgress = [&latest](luciole::MeasureTable table) {
    latest = std::make_shared<const luciole::MeasureTable>(std::move(table));
  };
  for (int run = 0; run < runs; ++run) {
    const double cpuStart = processCpuMs();
    const auto start = Clock::now();
    const auto table =
        progress ? luciole::measureSubtree(root, options, onProgress) : luciole::measureSubtree(root, options);
    const double wallMs = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    const double cpuMs = processCpuMs() - cpuStart;
    latest.reset();
    const auto totals = table.records.empty() ? luciole::MeasureTotals{} : table.records[0].totals;
    std::println(
        R"({{"run":{},"wall_ms":{:.1f},"cpu_ms":{:.1f},"peak_rss_mib":{},"apparent_bytes":{},"allocated_bytes":{},)"
        R"("files":{},"root_items":{},"entries":{},"records":{},"hard_linked_files":{},"hard_links_overflow":{},)"
        R"("unreadable":{},"other_filesystems":{},"truncated":{},"cancelled":{},"partial":{},"error":{:?}}})",
        run, wallMs, cpuMs, peakResidentMiB(), totals.apparentBytes, totals.allocatedBytes, totals.files, totals.items,
        table.entries, table.records.size(), table.hardLinks ? table.hardLinks->entries.size() : 0,
        table.hardLinksOverflow, table.unreadable, table.otherFilesystems, table.truncated, table.cancelled,
        table.partial, table.error ? table.error->message : std::string()
    );
  }
}
