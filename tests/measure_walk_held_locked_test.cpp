// A walk the limit ended and an unreadable folder: a top folder that finished is not held, and the unreadable folders
// the walk met are counted whether or not their top folder was held. Folders are made unreadable with permission bits,
// which do not stop the superuser, so the program reports a skip then.
#include "fs/subtree_measure_walk.h"
#include "measure_walk_held_support.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <mutex>
#include <print>
#include <string>
#include <unistd.h>
#include <vector>

namespace {
  namespace fs = std::filesystem;
  using luciole::test::held::child;
  using luciole::test::held::put;

  constexpr int kSkipExitCode = 77;

  struct Scratch : luciole::test::TempFolder {
    Scratch() : TempFolder("luciole-walk-held-locked") {}
  };

  // Folders made unreadable, made readable again when the program ends by any path, so the cleanup of the temporary
  // folder can enter them.
  std::vector<fs::path>& locked() {
    static std::vector<fs::path> paths;
    return paths;
  }

  void restoreAll() {
    for (const auto& path : locked()) {
      std::error_code error;
      fs::permissions(path, fs::perms::owner_all, error);
    }
  }

  void makeUnreadable(const fs::path& folder) {
    static const bool registered = std::atexit(restoreAll) == 0;
    TEST_CHECK(registered);
    locked().push_back(folder);
    fs::permissions(folder, fs::perms::none);
  }

  // A top folder that finished before the limit but is a lower bound for another reason, an unreadable folder below
  // it, is not held: it keeps its records. Its completion reads exact, as the walk's cuts are not part of it.
  void unreadableBelowAFinishedFolder(const fs::path& base) {
    const auto root = base / "locked";
    for (int top = 0; top < 4; ++top) {
      put(root / std::format("a{}", top) / "x" / "f", 10);
      put(root / std::format("a{}", top) / "x" / "locked" / "g", 20);
      makeUnreadable(root / std::format("a{}", top) / "x" / "locked");
      for (int file = 0; file < 30; ++file) {
        put(root / std::format("b{}", top) / std::format("f{}", file), 10);
      }
    }
    int seen = 0;
    for (std::uint64_t budget = 9; budget < 150; ++budget) {
      luciole::MeasureOptions options;
      options.entryBudget = budget;
      const auto table = luciole::measureSubtree(luciole::Location::fromPath(root.native()), options);
      std::size_t held = 0;
      for (auto c = table.records[0].firstChild; c < table.records[0].firstChild + table.records[0].childCount; ++c) {
        held += table.records[c].flags.notEntered ? 1 : 0;
      }
      for (int top = 0; top < 4; ++top) {
        const auto* a = child(table, std::format("a{}", top));
        if (a == nullptr || a->flags.notEntered || held == 0) {
          continue;
        }
        ++seen;
        TEST_CHECK(a->childCount > 0 && a->flags.truncated && a->totals.apparentBytes == 10);
        TEST_CHECK(a->totals.files == 1 && !a->flags.partial);
      }
    }
    TEST_CHECK(seen > 0);
  }

  // The unreadable folders the walk met count in the final table whether or not the top folder below which they lie
  // was held: it never counts fewer than the last progress table did.
  void unreadableCountSurvivesHolding(const fs::path& base) {
    const auto root = base / "locked-count";
    constexpr int kLocked = 20;
    for (int top = 0; top < 4; ++top) {
      for (int sub = 0; sub < 5; ++sub) {
        const auto folder = root / std::format("a{}", top) / std::format("u{}", sub);
        put(folder / "locked" / "g", 20);
        makeUnreadable(folder / "locked");
        for (int file = 0; file < 5; ++file) {
          put(folder / std::format("f{}", file), 10);
        }
      }
    }
    std::uint64_t most = 0;
    for (std::uint64_t budget = 5; budget < 260; ++budget) {
      std::mutex mutex;
      std::uint64_t last = 0;
      luciole::MeasureOptions options;
      options.entryBudget = budget;
      options.progressInterval = std::chrono::milliseconds(0);
      options.progressPace = 0;
      const auto table = luciole::measureSubtree(
          luciole::Location::fromPath(root.native()), options, [&](luciole::MeasureTable partial) {
            const std::lock_guard lock(mutex);
            last = partial.unreadable;
          }
      );
      const std::lock_guard lock(mutex);
      TEST_CHECK(table.unreadable >= last);
      most = std::max(most, table.unreadable);
    }
    TEST_CHECK(most == kLocked);
  }

} // namespace

int main() {
  if (::geteuid() == 0) {
    std::println("skipped: running as the superuser, a folder cannot be made unreadable");
    return kSkipExitCode;
  }
  const Scratch scratch;
  unreadableBelowAFinishedFolder(scratch.path());
  unreadableCountSurvivesHolding(scratch.path());
  return 0;
}
