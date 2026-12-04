// Headless benchmark of the second pass: a folder whose walk ends at the item limit with many unfinished subfolders,
// then the pass that measures them. Usage: luciole-pass-bench FOLDER LIMIT. Prints one line with the time of the
// first walk and of the pass, the folders held, left and measured, the CPU time and the peak memory of the process.

#include "browser/workbench_model.h"
#include "browser/workbench_services.h"
#include "event_loop/glib_poll_source.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <poll.h>
#include <print>
#include <string>
#include <sys/resource.h>
#include <vector>

namespace {
  using Clock = std::chrono::steady_clock;

  double milliseconds(Clock::duration duration) { return std::chrono::duration<double, std::milli>(duration).count(); }

  double processCpuMs() {
    timespec value{};
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &value);
    return (static_cast<double>(value.tv_sec) * 1e3) + (static_cast<double>(value.tv_nsec) / 1e6);
  }

  std::size_t neverEntered(const luciole::MeasureTable& table) {
    std::size_t count = 0;
    for (const auto& record : table.records) {
      count += record.flags.notEntered ? 1 : 0;
    }
    if (!table.records.empty() && table.records[0].folded) {
      for (const auto& entry : table.records[0].folded->entries) {
        count += (entry.flags & luciole::FoldedChildren::kNotEntered) != 0 ? 1 : 0;
      }
    }
    return count;
  }
} // namespace

int main(int argc, char** argv) {
  if (argc != 3) {
    std::println(stderr, "usage: luciole-pass-bench FOLDER LIMIT");
    return 2;
  }
  const auto place = luciole::Location::fromPath(argv[1]);
  luciole::WorkbenchServices services(std::strtoull(argv[2], nullptr, 10));
  luciole::WorkbenchModel model(services.measureCache(), {.ancestorLevels = 0});
  GlibPollSource source;
  const auto pumpOnce = [&] {
    std::vector<pollfd> fds;
    const auto start = source.addPollFds(fds);
    const int requested = source.pollTimeoutMs();
    ::poll(fds.data(), fds.size(), requested < 0 ? 5 : std::min(requested, 5));
    source.dispatch(fds, start);
  };
  const auto startedAt = Clock::now();
  const double cpuAtStart = processCpuMs();
  model.setLocation(place);
  Clock::time_point firstEnded{};
  std::shared_ptr<const luciole::MeasureTable> last;
  std::size_t held = 0;
  for (;;) {
    pumpOnce();
    const auto table = services.measureCache().find(place).table;
    if (table && table != last) {
      last = table;
      if (firstEnded == Clock::time_point{} && !table->partial) {
        firstEnded = Clock::now();
        held = neverEntered(*table);
      }
    }
    if (model.snapshot() && !model.measuring() && firstEnded != Clock::time_point{}) {
      break;
    }
  }
  const auto endedAt = Clock::now();
  rusage usage{};
  getrusage(RUSAGE_SELF, &usage);
  const auto left = neverEntered(*last);
  const auto measured = held - left;
  const double passMs = milliseconds(endedAt - firstEnded);
  std::println(
      "first walk {:.1f} ms, pass {:.1f} ms, held {} left {} measured {} per folder {:.2f} ms, cpu {:.1f} ms, peak {} "
      "MiB",
      milliseconds(firstEnded - startedAt), passMs, held, left, measured,
      measured == 0 ? 0.0 : passMs / static_cast<double>(measured), processCpuMs() - cpuAtStart, usage.ru_maxrss / 1024
  );
}
