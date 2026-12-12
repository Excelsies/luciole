// A walk that sees the tree change under it is walked again once, and the second result stands. The first result goes
// out as a table still in progress; the second walk hands out none. Changes are made inside the progress callback,
// while the root is held open, so they always show in the root's times.
#include "fs/subtree_measure.h"
#include "measure_table_text.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <glib.h>
#include <optional>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <utility>
#include <vector>

namespace {
  namespace fs = std::filesystem;
  using Clock = std::chrono::steady_clock;
  using luciole::Location;
  using luciole::MeasureOptions;
  using luciole::MeasureTable;
  // The kernel stamps a change with a clock that lags the real one by less than a jiffy, 10 ms at the slowest setting.
  constexpr std::int64_t kClockLagNs = 10'000'000;
  constexpr int kMostSettleSteps = 200;
  constexpr int kFolders = 100; // two files each
  constexpr int kManyFolders = 20000;

  std::int64_t nanoseconds(const timespec& time) { return (time.tv_sec * 1'000'000'000LL) + time.tv_nsec; }

  // Waits until the real clock is two lags past the folder's newest time, so a change made now shows in its times.
  void settle(const fs::path& folder) {
    for (int step = 0; step < kMostSettleSteps; ++step) {
      struct stat info{};
      TEST_CHECK(::stat(folder.c_str(), &info) == 0);
      timespec now{};
      TEST_CHECK(::clock_gettime(CLOCK_REALTIME, &now) == 0);
      if (nanoseconds(now) >= std::max(nanoseconds(info.st_mtim), nanoseconds(info.st_ctim)) + (2 * kClockLagNs)) {
        return;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    TEST_CHECK(false);
  }

  void writeFile(const fs::path& path, std::size_t bytes) {
    std::ofstream out(path, std::ios::binary);
    out << std::string(bytes, 'x');
    TEST_CHECK(out.good());
  }

  fs::path makeTree(const fs::path& base, const std::string& name, int folders) {
    const auto root = base / name;
    for (int i = 0; i < folders; ++i) {
      const auto folder = root / std::format("v{:05}", i);
      fs::create_directories(folder);
      if (folders <= kFolders) {
        writeFile(folder / "a", 10);
        writeFile(folder / "b", 20);
      }
    }
    return root;
  }

  // `wide` trees keep the default pace, which spaces the large progress tables.
  MeasureOptions quickOptions(bool wide = false) {
    MeasureOptions options;
    options.progressInterval = std::chrono::milliseconds(0);
    options.progressPace = wide ? MeasureOptions{}.progressPace : 0;
    return options;
  }

  // What a caller of the walk is handed, in order. Only the tables that say the walk changed are kept: a progress table
  // of a wide tree is large.
  struct Seen {
    std::vector<MeasureTable> handed;
    std::size_t calls = 0;
    std::size_t lastHandedAt = 0; // the call that was the last of those
    void add(MeasureTable table) {
      ++calls;
      if (table.changed > 0) {
        handed.push_back(std::move(table));
        lastHandedAt = calls;
      }
    }
    // One table said the tree changed, and nothing was handed out after it.
    bool oneHandOverLast() const { return handed.size() == 1 && lastHandedAt == calls; }
  };

  // Adds a file to the root at the first progress table, once.
  struct AddAtFirst {
    fs::path root;
    bool done = false;
    void operator()() {
      if (!std::exchange(done, true)) {
        writeFile(root / "late", 7);
      }
    }
  };

  void changedOnce(const fs::path& base) {
    const auto root = makeTree(base, "once", kFolders);
    settle(root);
    Seen seen;
    AddAtFirst add{.root = root};
    const auto final =
        luciole::measureSubtreeStable(Location::fromPath(root.native()), quickOptions(), [&](MeasureTable table) {
          add();
          seen.add(std::move(table));
        });
    // The second walk met the new file and saw nothing change.
    TEST_CHECK(!final.error && !final.partial && !final.truncated && !final.cancelled && final.changed == 0);
    TEST_CHECK(!final.records[0].flags.truncated && !final.records[0].flags.partial);
    TEST_CHECK(final.records[0].totals.files == (2 * kFolders) + 1 && final.records[0].totals.items == kFolders + 1);
    TEST_CHECK(final.records[0].totals.apparentBytes == (kFolders * 30) + 7);
    const auto plain = luciole::measureSubtree(Location::fromPath(root.native()), quickOptions());
    TEST_CHECK(luciole::test::measureTableText(final) == luciole::test::measureTableText(plain));
    // Exactly one table says the walk changed: the first result, handed out as one still in progress, and nothing
    // comes after it, so the second walk handed out none.
    TEST_CHECK(seen.oneHandOverLast());
    const auto& first = seen.handed[0];
    TEST_CHECK(first.partial && first.records[0].flags.partial && first.records[0].flags.truncated);
    TEST_CHECK(first.changed == 1 && first.hardLinks == nullptr && !first.cancelled && !first.error);
  }

  void unchangedOnce(const fs::path& base) {
    const auto root = makeTree(base, "quiet", kFolders);
    settle(root);
    Seen seen;
    const auto final =
        luciole::measureSubtreeStable(Location::fromPath(root.native()), quickOptions(), [&](MeasureTable table) {
          seen.add(std::move(table));
        });
    TEST_CHECK(!final.partial && final.changed == 0 && !final.records[0].flags.truncated);
    TEST_CHECK(final.records[0].totals.files == 2 * kFolders);
    TEST_CHECK(seen.handed.empty());
    // Without a progress callback the walk still ends the same way.
    const auto quiet = luciole::measureSubtreeStable(Location::fromPath(root.native()), quickOptions());
    TEST_CHECK(luciole::test::measureTableText(quiet) == luciole::test::measureTableText(final));
  }

  // Flips a file in the root without a pause until stopped.
  class Flipper {
  public:
    explicit Flipper(fs::path root)
        : m_thread([this, root = std::move(root)] {
            bool present = false;
            while (!m_stop.load()) {
              if (present) {
                fs::remove(root / "flip");
              } else {
                writeFile(root / "flip", 1);
              }
              present = !present;
              std::this_thread::yield();
            }
          }) {}
    ~Flipper() {
      m_stop.store(true);
      m_thread.join();
    }
    Flipper(const Flipper&) = delete;
    Flipper& operator=(const Flipper&) = delete;

  private:
    std::atomic<bool> m_stop{false};
    std::thread m_thread;
  };

  // The tree changes during both walks: the second result is published as it is, a lower bound, and there is no third.
  // The first change is made by the first table, with the root held open. The flipper starts there too and never
  // pauses; the assumption is that the second walk lists the root for longer than the clock of the files takes to move.
  void changedTwice(const fs::path& base) {
    const auto root = makeTree(base, "twice", kManyFolders);
    settle(root);
    Seen seen;
    MeasureTable final;
    {
      AddAtFirst add{.root = root};
      std::optional<Flipper> flipper;
      final =
          luciole::measureSubtreeStable(Location::fromPath(root.native()), quickOptions(true), [&](MeasureTable table) {
            add();
            if (!flipper) {
              flipper.emplace(root);
            }
            seen.add(std::move(table));
          });
    }
    TEST_CHECK(!final.error && !final.partial && !final.cancelled && final.changed > 0);
    TEST_CHECK(final.records[0].flags.truncated && !final.records[0].flags.partial);
    TEST_CHECK(seen.oneHandOverLast());
  }

  // The token is cancelled when the first result is handed over, so the second walk is cancelled from its start.
  void cancelledInSecondWalk(const fs::path& base) {
    const auto root = makeTree(base, "cancel", kManyFolders);
    settle(root);
    auto options = quickOptions(true);
    AddAtFirst add{.root = root};
    int tables = 0;
    const auto final =
        luciole::measureSubtreeStable(Location::fromPath(root.native()), options, [&](const MeasureTable& table) {
          add();
          ++tables;
          if (table.changed > 0) {
            options.cancel.cancel();
          }
        });
    TEST_CHECK(tables > 0 && final.cancelled && !final.partial);
    TEST_CHECK(final.entries < kFolders);
  }

  // A walk cancelled during its first walk is not walked again.
  void cancelledInFirstWalk(const fs::path& base) {
    const auto root = makeTree(base, "cancel-first", kFolders);
    settle(root);
    auto options = quickOptions();
    AddAtFirst add{.root = root};
    int changed = 0;
    const auto final =
        luciole::measureSubtreeStable(Location::fromPath(root.native()), options, [&](const MeasureTable& table) {
          add();
          options.cancel.cancel();
          changed += table.changed > 0 ? 1 : 0;
        });
    TEST_CHECK(final.cancelled && changed == 0);
  }

  // A first walk the limit stopped is walked again too: the second ends at the same limit and nothing changed in it.
  void stoppedByTheLimit(const fs::path& base) {
    const auto root = makeTree(base, "limit", kFolders);
    settle(root);
    auto options = quickOptions();
    options.entryBudget = 49; // below the root's 101 entries
    Seen seen;
    AddAtFirst add{.root = root};
    const auto final =
        luciole::measureSubtreeStable(Location::fromPath(root.native()), options, [&](MeasureTable table) {
          add();
          seen.add(std::move(table));
        });
    TEST_CHECK(final.truncated && final.changed == 0 && !final.partial && final.entries <= 150);
    TEST_CHECK(seen.oneHandOverLast() && seen.handed[0].truncated);
  }

  // The time budget starts again for the second walk: the first ran out of its own while the callback held a thread.
  // The one assumption is that 100 folders are walked within one budget, which is long on any machine.
  void deadlineRestarts(const fs::path& base) {
    const auto root = makeTree(base, "deadline", kFolders);
    settle(root);
    auto options = quickOptions();
    constexpr std::chrono::milliseconds budget{1500};
    options.deadline = Clock::now() + budget;
    AddAtFirst add{.root = root};
    Seen seen;
    const auto final =
        luciole::measureSubtreeStable(Location::fromPath(root.native()), options, [&](MeasureTable table) {
          if (!add.done) {
            add();
            std::this_thread::sleep_until(options.deadline + std::chrono::milliseconds(100)); // past the first budget
          }
          seen.add(std::move(table));
        });
    TEST_CHECK(seen.handed.size() == 1);
    TEST_CHECK(!final.truncated && final.changed == 0 && final.records[0].totals.files == (2 * kFolders) + 1);
  }

  void pumpUntil(const std::function<bool()>& done) {
    const auto deadline = Clock::now() + std::chrono::seconds(20);
    while (!done()) {
      while (g_main_context_iteration(nullptr, false)) {
      }
      TEST_CHECK(Clock::now() < deadline);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

  // The service walks a folder that changes under its first walk again, and publishes the second result.
  void serviceWalksAgain(const fs::path& base) {
    const auto root = makeTree(base, "service", kFolders);
    settle(root);
    luciole::MeasureServiceOptions options;
    options.publishInterval = std::chrono::milliseconds(1);
    options.walk.progressPace = 0;
    AddAtFirst add{.root = root};
    options.afterPartial = [&add] { add(); };
    luciole::SubtreeMeasureService service(std::move(options));
    const auto handle = service.request(Location::fromPath(root.native()), luciole::MeasurePriority::Current);
    pumpUntil([&] { return handle.done(); });
    const auto table = handle.table();
    TEST_CHECK(table && !table->partial && table->changed == 0 && !table->records[0].flags.truncated);
    TEST_CHECK(table->records[0].totals.files == (2 * kFolders) + 1);
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("measure-rewalk");
  changedOnce(folder.path());
  unchangedOnce(folder.path());
  changedTwice(folder.path());
  cancelledInSecondWalk(folder.path());
  cancelledInFirstWalk(folder.path());
  stoppedByTheLimit(folder.path());
  deadlineRestarts(folder.path());
  serviceWalksAgain(folder.path());
  return 0;
}
