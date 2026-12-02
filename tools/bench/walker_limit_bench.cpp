// Headless item-limit benchmark: what walkFolderTotals() and walkDiskUsage() return, and how long they take, when
// the tree is larger than the limit. The defaults are the product's settings (folder_size_limit 1000000,
// disk_usage_limit 2000000); the folder totals walk stays on its own device as the list view runs it.
// Prints one JSON object per walker on stdout.
// Usage: luciole-walker-limit-bench <absolute folder> [totals-items [usage-items]]
// Exits with failure when a walker reports an error.

#include "fs/disk_usage_walk.h"
#include "fs/file_query.h"
#include "fs/folder_totals_walk.h"

#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <print>
#include <string_view>

namespace {
  using Clock = std::chrono::steady_clock;

  bool parseCount(const char* text, std::size_t& value) {
    const std::string_view view(text);
    return std::from_chars(view.data(), view.data() + view.size(), value).ec == std::errc{} && value > 0;
  }

  double sinceMs(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
  }
} // namespace

int main(int argc, char** argv) {
  std::size_t totalsItems = 1'000'000;
  std::size_t usageItems = 2'000'000;
  if (argc < 2
      || argc > 4
      || argv[1][0] != '/'
      || (argc > 2 && !parseCount(argv[2], totalsItems))
      || (argc > 3 && !parseCount(argv[3], usageItems))) {
    std::println(stderr, "usage: {} <absolute folder> [totals-items [usage-items]]", argv[0]);
    return EXIT_FAILURE;
  }
  const auto location = luciole::Location::fromPath(argv[1]);
  luciole::DirectoryEntry entry{.place = location, .name = {}, .size = {}, .modifiedSeconds = {}};
  try {
    const auto facts = luciole::readFileDetails(entry.location(), {});
    entry.type = facts.type;
    entry.setIdentity(facts.identity);
  } catch (const std::exception& error) {
    std::println(stderr, "{}", error.what());
    return EXIT_FAILURE;
  }

  std::size_t updates = 0;
  auto start = Clock::now();
  const auto totals = luciole::walkFolderTotals(
      {entry}, {}, [&updates](const auto&) { ++updates; },
      luciole::FolderTotalsLimits{.items = totalsItems, .sameDevice = true}
  );
  std::println(
      R"({{"walker":"folder_totals","limit":{},"wall_ms":{:.1f},"phase":{},"bytes":{},"files":{},"folders":{},)"
      R"("links":{},"other":{},"unavailable":{},"unsupported":{},"changed":{},"limited":{},"overflow":{},)"
      R"("partial":{},"error":{:?},"progress_updates":{}}})",
      totalsItems, sinceMs(start), static_cast<int>(totals.phase), totals.bytes, totals.files, totals.folders,
      totals.links, totals.other, totals.unavailable, totals.unsupported, totals.changed, totals.limited,
      totals.overflow, totals.partial(), totals.error, updates
  );

  updates = 0;
  start = Clock::now();
  const auto usage = luciole::walkDiskUsage(
      location, {}, [&updates](const auto&) { ++updates; }, luciole::DiskUsageLimits{.items = usageItems}
  );
  std::println(
      R"({{"walker":"disk_usage","limit":{},"wall_ms":{:.1f},"phase":{},"bytes":{},"files":{},"folders":{},)"
      R"("nodes":{},"unavailable":{},"skipped_mounts":{},"changed":{},"limited":{},"overflow":{},"partial":{},)"
      R"("error":{:?},"progress_updates":{}}})",
      usageItems, sinceMs(start), static_cast<int>(usage.phase), usage.bytes, usage.files, usage.folders,
      usage.tree ? usage.tree->nodes.size() : 0, usage.unavailable, usage.skippedMounts, usage.changed, usage.limited,
      usage.overflow, usage.partial(), usage.error, updates
  );
  const bool failed = !totals.error.empty() || !usage.error.empty() || usage.phase == luciole::DiskUsagePhase::Error;
  if (!totals.error.empty()) {
    std::println(stderr, "folder totals: {}", totals.error);
  }
  if (!usage.error.empty()) {
    std::println(stderr, "disk usage: {}", usage.error);
  }
  return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
