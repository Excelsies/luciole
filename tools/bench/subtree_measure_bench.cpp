// Headless Workbench walk benchmark: one measureSubtree() call per measured run over a native folder.
// Prints one JSON object per measured run on stdout, with the peak memory so far and the memory in use after the
// result was released.
// Usage: luciole-subtree-measure-bench <folder> [runs] [--unbounded] [--no-progress]
// The entry budget is the product's default Folder Size Limit; --unbounded lifts it, --no-progress passes no progress
// callback. The product calls measureSubtreeStable; this times the single walk under it.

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
#include <unistd.h>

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

  // Memory in use now, in MiB, from the resident pages of /proc/self/statm.
  std::optional<double> residentMiB() {
    std::ifstream statm("/proc/self/statm");
    long total = 0;
    long pages = 0;
    if (!(statm >> total >> pages)) {
      return std::nullopt;
    }
    return static_cast<double>(pages) * static_cast<double>(sysconf(_SC_PAGESIZE)) / (1024.0 * 1024.0);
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
    auto table = progress ? luciole::measureSubtree(root, options, onProgress) : luciole::measureSubtree(root, options);
    const double wallMs = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    const double cpuMs = processCpuMs() - cpuStart;
    const auto totals = table.records.empty() ? luciole::MeasureTotals{} : table.records[0].totals;
    const auto entries = table.entries;
    const auto records = table.records.size();
    const auto hardLinked = table.hardLinks ? table.hardLinks->entries.size() : 0;
    const auto unreadable = table.unreadable;
    const auto otherFilesystems = table.otherFilesystems;
    const bool truncated = table.truncated;
    const bool cancelled = table.cancelled;
    const bool partial = table.partial;
    const std::string error = table.error ? table.error->message : std::string();
    // The result is released before the memory still in use is read.
    table = luciole::MeasureTable{};
    latest.reset();
    const auto peak = peakResidentMiB();
    const auto resident = residentMiB();
    if (!peak || !resident) {
      std::println(stderr, "cannot read the process's memory from /proc/self");
      return EXIT_FAILURE;
    }
    std::println(
        R"({{"run":{},"wall_ms":{:.1f},"cpu_ms":{:.1f},"peak_rss_mib":{},"resident_mib":{:.1f},"apparent_bytes":{},)"
        R"("allocated_bytes":{},"files":{},"root_items":{},"entries":{},"records":{},"hard_linked_files":{},)"
        R"("unreadable":{},"other_filesystems":{},"truncated":{},"cancelled":{},"partial":{},"error":{:?}}})",
        run, wallMs, cpuMs, *peak, *resident, totals.apparentBytes, totals.allocatedBytes, totals.files, totals.items,
        entries, records, hardLinked, unreadable, otherFilesystems, truncated, cancelled, partial, error
    );
    if (!error.empty()) {
      std::println(stderr, "{}: {}", folder, error);
      failed = true;
    }
  }
  return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
