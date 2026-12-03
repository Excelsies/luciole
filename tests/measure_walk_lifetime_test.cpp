// What the measure walk keeps alive while helper threads run: a helper thread that cannot start leaves no trace in
// the progress tables, and an exception from the progress callback ends the walk without a helper reading what the
// unwinding freed. Both cases need a tree past 4,096 entries, so folders are shared among threads. Run under
// ThreadSanitizer, a read of freed memory is a report and fails the test; without a sanitizer a use after free of the
// walk still passes, so the test proves anything only under one.
#include "fs/subtree_measure_walk.h"
#include "temp_folder.h"
#include "test_check.h"

#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <print>
#include <stdexcept>
#include <string>
#include <sys/resource.h>
#include <thread>
#include <unistd.h>

namespace {
  namespace fs = std::filesystem;
  using luciole::MeasureOptions;
  using luciole::MeasureTable;
  constexpr int kSkipExitCode = 77;
  constexpr int kFolders = 150;
  constexpr int kFilesPerFolder = 100;
  // The folders and their files, plus the root's own entries.
  constexpr std::uint64_t kEntries = kFolders + static_cast<std::uint64_t>(kFolders) * kFilesPerFolder;

  fs::path makeTree(const fs::path& base, const std::string& name) {
    const auto root = base / name;
    for (int d = 0; d < kFolders; ++d) {
      const auto folder = root / std::format("d{:03}", d);
      fs::create_directories(folder);
      for (int f = 0; f < kFilesPerFolder; ++f) {
        std::ofstream out(folder / std::format("f{:03}", f), std::ios::binary);
        out << std::string(static_cast<std::size_t>(1 + f % 9), 'x');
        TEST_CHECK(out.good());
      }
    }
    return root;
  }

  std::uint64_t bytesPerFolder() {
    std::uint64_t sum = 0;
    for (int f = 0; f < kFilesPerFolder; ++f) {
      sum += static_cast<std::uint64_t>(1 + f % 9);
    }
    return sum;
  }

  void checkWhole(const MeasureTable& table) {
    TEST_CHECK(!table.error && !table.partial && !table.truncated && !table.cancelled && table.changed == 0);
    TEST_CHECK(table.entries == kEntries && table.records.size() == 1 + kFolders);
    const auto& top = table.records[0];
    TEST_CHECK(top.totals.files == static_cast<std::uint64_t>(kFolders) * kFilesPerFolder);
    TEST_CHECK(top.totals.apparentBytes == bytesPerFolder() * kFolders && top.totals.items == kFolders);
    TEST_CHECK(!top.flags.partial && !top.flags.truncated);
  }

  // The callback throws on the thread that called measureSubtree, once helpers have shared folders. The exception
  // reaches the caller as it was thrown, and the walk can be run again.
  void callbackThrows(const fs::path& root) {
    const auto caller = std::this_thread::get_id();
    int throwing = 0;
    for (int run = 0; run < 4; ++run) {
      MeasureOptions options;
      options.progressInterval = std::chrono::milliseconds(0);
      options.progressPace = 0;
      int calls = 0;
      bool thrown = false;
      bool caught = false;
      try {
        static_cast<void>(luciole::measureSubtree(
            luciole::Location::fromPath(root.native()), options, [&](const MeasureTable& partial) {
              ++calls;
              if (std::this_thread::get_id() == caller && partial.entries > 6000 && !thrown) {
                thrown = true;
                throw std::runtime_error("progress failed");
              }
            }
        ));
      } catch (const std::runtime_error& error) {
        caught = std::string(error.what()) == "progress failed";
      }
      TEST_CHECK(thrown ? caught : !caught);
      TEST_CHECK(calls > 0);
      throwing += thrown ? 1 : 0;
    }
    TEST_CHECK(throwing > 0);
    checkWhole(luciole::measureSubtree(luciole::Location::fromPath(root.native()), {}));
  }

  // False when this user can still start threads with the limit lowered.
  bool lowerThreadLimit(rlimit& saved) {
    TEST_CHECK(::getrlimit(RLIMIT_NPROC, &saved) == 0);
    rlimit lowered = saved;
    lowered.rlim_cur = 1;
    TEST_CHECK(::setrlimit(RLIMIT_NPROC, &lowered) == 0);
    try {
      std::thread([] {}).join();
    } catch (const std::system_error&) {
      return true;
    }
    std::println("helper thread cannot start: skipped, the limit on processes does not stop this user");
    TEST_CHECK(::setrlimit(RLIMIT_NPROC, &saved) == 0);
    return false;
  }

  // No helper can start, so the walk finishes on its own thread and every progress table is built without them.
  bool helperCannotStart(const fs::path& root) {
    rlimit saved{};
    if (!lowerThreadLimit(saved)) {
      return false;
    }
    MeasureOptions options;
    options.progressInterval = std::chrono::milliseconds(0);
    options.progressPace = 0;
    int calls = 0;
    std::uint64_t seen = 0;
    const auto table =
        luciole::measureSubtree(luciole::Location::fromPath(root.native()), options, [&](const MeasureTable& partial) {
          ++calls;
          seen = partial.records.empty() ? seen : partial.records[0].totals.files;
        });
    TEST_CHECK(::setrlimit(RLIMIT_NPROC, &saved) == 0);
    checkWhole(table);
    // Tables built after the engine gave up on helpers still ran: the walk went on past 4,096 entries.
    TEST_CHECK(calls > 4096 / 64 && seen > 0);
    return true;
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("measure-walk-lifetime");
  const auto root = makeTree(folder.path(), "tree");
  callbackThrows(root);
  return helperCannotStart(root) ? 0 : kSkipExitCode;
}
