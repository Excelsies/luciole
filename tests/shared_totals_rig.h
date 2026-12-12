#pragma once

#include "browser/measure_cache.h"
#include "browser/shared_folder_totals.h"
#include "fs/file_query.h"
#include "fs/shared_folder_totals.h"
#include "fs/subtree_measure.h"
#include "test_check.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <functional>
#include <glib.h>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

// What the tests of the shared folder totals share: a measure cache with the source installed, rows made from real
// folders, calls from worker threads while the main context is pumped, and a gate that holds the walks.
namespace luciole::test::shared {
  namespace fs = std::filesystem;
  using Answer = std::optional<FolderTotalsSnapshot>;

  // Pumps the main context until `done` or the limit; whether `done` held.
  inline bool pumpWithin(const std::function<bool()>& done, std::chrono::milliseconds limit) {
    const auto deadline = std::chrono::steady_clock::now() + limit;
    while (!done()) {
      while (g_main_context_iteration(nullptr, false)) {
      }
      if (std::chrono::steady_clock::now() >= deadline) {
        return false;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
  }

  inline void pumpUntil(const std::function<bool()>& done, std::chrono::seconds limit = std::chrono::seconds(20)) {
    TEST_CHECK(pumpWithin(done, limit));
  }

  inline void pumpFor(std::chrono::milliseconds duration) {
    const auto end = std::chrono::steady_clock::now() + duration;
    pumpUntil([&] { return std::chrono::steady_clock::now() >= end; });
  }

  // Pumps until `count` has not changed for `quiet`, and `ready` holds; at most `limit`.
  inline void pumpUntilQuiet(
      const std::function<std::size_t()>& count, std::chrono::milliseconds quiet,
      const std::function<bool()>& ready = [] { return true; }, std::chrono::seconds limit = std::chrono::seconds(20)
  ) {
    auto last = std::chrono::steady_clock::now();
    auto seen = count();
    pumpUntil(
        [&] {
          const auto now = std::chrono::steady_clock::now();
          if (count() != seen) {
            seen = count();
            last = now;
          }
          return ready() && now - last >= quiet;
        },
        limit
    );
  }

  // A row for the folder, with the facts a listing gives it.
  inline DirectoryEntry rowOf(const fs::path& path) {
    DirectoryEntry result{.place = Location::fromPath(path.native()), .name = {}, .size = {}, .modifiedSeconds = {}};
    const auto facts = readFileDetails(result.location(), {});
    result.type = facts.type;
    result.symlink = facts.type == FileType::Symlink;
    result.setIdentity(facts.identity);
    result.setEtag(facts.etag);
    return result;
  }

  // Moves the folder's modification time two seconds on, as a change after the walk that saw it leaves it, whatever the
  // resolution of the clock.
  inline void markChanged(const fs::path& folder) {
    std::error_code error;
    fs::last_write_time(folder, fs::last_write_time(folder) + std::chrono::seconds(2), error);
    TEST_CHECK(!error);
  }

  inline void put(const fs::path& path, std::size_t bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << std::string(bytes, 'x');
    TEST_CHECK(out.good());
  }

  // Holds a walk at each partial table while armed, until released. step(n) lets the walk through n more partial
  // tables and holds it at the next, so a test can look at the tables the walk publishes before the walk goes on.
  struct Gate {
    std::mutex mutex;
    std::condition_variable changed;
    std::atomic<bool> armed = false;
    bool open = false;
    int held = 0;
    int allowed = 0;
    void hold() {
      if (!armed) {
        return;
      }
      std::unique_lock lock(mutex);
      ++held;
      changed.wait_for(lock, std::chrono::seconds(30), [&] { return open || held <= allowed; });
    }
    void step(int tables) {
      const std::scoped_lock lock(mutex);
      allowed += tables;
      changed.notify_all();
    }
    int allowedNow() {
      const std::scoped_lock lock(mutex);
      return allowed;
    }
    void release() {
      const std::scoped_lock lock(mutex);
      open = true;
      armed = false;
      changed.notify_all();
    }
    int heldNow() {
      const std::scoped_lock lock(mutex);
      return held;
    }
  };

  // With the gate armed before the walk starts: lets the walk through `stride` partial tables at a time. At each stop
  // it waits until the cache shows the table the walk is held at, then calls `ready`; true when `ready` held with the
  // walk held at that table. The walk's other threads go on while it is held, so a walk can end before `ready` holds:
  // false then, when no table comes or shows for `kStall`. At most `kMaxRounds` stops.
  inline bool
  stepUntil(Gate& gate, MeasureCache& cache, const Location& place, int stride, const std::function<bool()>& ready) {
    constexpr int kMaxRounds = 10'000;
    constexpr auto kStall = std::chrono::seconds(3);
    const void* shown = nullptr;
    for (int round = 0; round < kMaxRounds; ++round) {
      const int target = gate.allowedNow() + 1;
      if (!pumpWithin([&] { return gate.heldNow() >= target; }, kStall)) {
        return false;
      }
      if (!pumpWithin([&] { return cache.own(place).table.get() != shown; }, kStall)) {
        return false;
      }
      shown = cache.own(place).table.get();
      if (ready()) {
        return true;
      }
      gate.step(stride);
    }
    return false;
  }

  inline MeasureServiceOptions
  serviceOptions(Gate& gate, std::uint64_t entryBudget, std::uint64_t ancestorBudget = 200'000) {
    MeasureServiceOptions options;
    options.ancestorBudget = ancestorBudget;
    options.publishInterval = std::chrono::milliseconds(0);
    options.walk.progressPace = 0;
    options.walk.entryBudget = entryBudget;
    options.afterPartial = [&gate] { gate.hold(); };
    return options;
  }

  // A measure service and cache with the source installed. Closing and removing the source comes first when it goes.
  struct Rig {
    explicit Rig(
        Gate& gate, std::size_t limit = std::numeric_limits<std::size_t>::max(), std::size_t recordBudget = 250'000,
        std::uint64_t ancestorBudget = 200'000
    )
        : service(serviceOptions(gate, limit, ancestorBudget)),
          cache(
              service,
              {.recordBudget = recordBudget, .checkAge = std::chrono::hours(1), .maxAge = std::chrono::hours(1)}
          ),
          source(SharedFolderTotals::make(cache, limit)) {
      installFolderTotalsSource(source);
    }
    ~Rig() {
      removeFolderTotalsSource(source.get());
      source->close();
    }
    Rig(const Rig&) = delete;
    Rig& operator=(const Rig&) = delete;

    SubtreeMeasureService service;
    MeasureCache cache;
    std::shared_ptr<SharedFolderTotals> source;
  };

  // One call of the bridge from a thread of its own, as FolderTotalsService makes it.
  class Call {
  public:
    Call(const DirectoryEntry& row, std::size_t itemLimit = std::numeric_limits<std::size_t>::max())
        : m_thread([this, row, itemLimit] {
            const auto started = std::chrono::steady_clock::now();
            const std::span<const DirectoryEntry> roots(&row, 1);
            auto answer = detail::sharedFolderTotals(roots, m_token, itemLimit, [](const FolderTotalsSnapshot&) {});
            m_took = std::chrono::steady_clock::now() - started;
            m_answer = std::move(answer);
            m_done.store(true);
          }) {}
    ~Call() {
      m_token.cancel();
      if (m_thread.joinable()) {
        m_thread.join();
      }
    }
    Call(const Call&) = delete;
    Call& operator=(const Call&) = delete;

    bool done() const { return m_done.load(); }
    void cancel() { m_token.cancel(); }
    // Pumps the main context until the call has returned.
    Answer wait() {
      pumpUntil([this] { return done(); });
      m_thread.join();
      return m_answer;
    }
    std::chrono::steady_clock::duration took() const { return m_took; }

  private:
    CancelToken m_token;
    std::atomic<bool> m_done{false};
    Answer m_answer;
    std::chrono::steady_clock::duration m_took{};
    std::thread m_thread; // last: it starts using the members above
  };

  inline MeasureFind settle(MeasureCache& cache, const fs::path& folder) {
    const auto place = Location::fromPath(folder.native());
    MeasureFind found;
    pumpUntil([&] {
      found = cache.measure(place, MeasurePriority::Current);
      return found.entry() != nullptr && !found.measuring && !found.stale;
    });
    return found;
  }
} // namespace luciole::test::shared
