// Headless Workbench walk benchmark: one measureSubtree() call per measured run over a native folder.
// Prints one JSON object per measured run on stdout.
// Usage: luciole-subtree-measure-bench <folder> [runs] [--unbounded] [--no-progress]
// The entry budget is the product's default Folder Size Limit; --unbounded lifts it, --no-progress passes no progress
// callback.

#include "fs/subtree_measure_walk.h"
#include "model/directory_options.h"

#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <limits>
#include <memory>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <system_error>

namespace {
  using Clock = std::chrono::steady_clock;

  double processCpuMs() {
    timespec value{};
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &value);
    return (static_cast<double>(value.tv_sec) * 1e3) + (static_cast<double>(value.tv_nsec) / 1e6);
  }

  // Highest resident memory of this process so far (VmHWM).
  std::optional<long> peakResidentMiB() {
    std::ifstream status("/proc/self/status");
    std::string line;
    while (std::getline(status, line)) {
      if (line.starts_with("VmHWM:")) {
        const std::string_view text = std::string_view(line).substr(6);
        const auto first = text.find_first_of("0123456789");
        long kib = 0;
        if (first != std::string_view::npos
            && std::from_chars(text.data() + first, text.data() + text.size(), kib).ec == std::errc{}) {
          return kib / 1024;
        }
        return std::nullopt;
      }
    }
    return std::nullopt;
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
  // The bounded default is the Folder Size Limit's default, as the product runs with it.
  luciole::MeasureOptions options;
  options.entryBudget = unbounded ? std::numeric_limits<std::uint64_t>::max()
                                  : luciole::folderSizeItemLimit(luciole::kDefaultFolderSizeLimit);
  // The product stores each partial table behind a shared pointer; the bench does the same and drops it.
  std::shared_ptr<const luciole::MeasureTable> latest;
  const luciole::MeasureProgress onProgress = [&latest](luciole::MeasureTable table) {
    latest = std::make_shared<const luciole::MeasureTable>(std::move(table));
  };
  bool failed = false;
  for (int run = 0; run < runs; ++run) {
    const double cpuStart = processCpuMs();
    const auto start = Clock::now();
    const auto table =
        progress ? luciole::measureSubtree(root, options, onProgress) : luciole::measureSubtree(root, options);
    const double wallMs = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    const double cpuMs = processCpuMs() - cpuStart;
    latest.reset();
    const auto peak = peakResidentMiB();
    if (!peak) {
      std::println(stderr, "cannot read VmHWM from /proc/self/status");
      return EXIT_FAILURE;
    }
    const auto totals = table.records.empty() ? luciole::MeasureTotals{} : table.records[0].totals;
    std::println(
        R"({{"run":{},"wall_ms":{:.1f},"cpu_ms":{:.1f},"peak_rss_mib":{},"apparent_bytes":{},"allocated_bytes":{},)"
        R"("files":{},"root_items":{},"entries":{},"records":{},"hard_linked_files":{},)"
        R"("unreadable":{},"other_filesystems":{},"truncated":{},"cancelled":{},"partial":{},"error":{:?}}})",
        run, wallMs, cpuMs, *peak, totals.apparentBytes, totals.allocatedBytes, totals.files, totals.items,
        table.entries, table.records.size(), table.hardLinks ? table.hardLinks->entries.size() : 0, table.unreadable,
        table.otherFilesystems, table.truncated, table.cancelled, table.partial,
        table.error ? table.error->message : std::string()
    );
    if (table.error) {
      std::println(stderr, "{}: {}", folder, table.error->message);
      failed = true;
    }
  }
  return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
