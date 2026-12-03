#pragma once

#include "fs/measure_walk_state.h"
#include "fs/subtree_measure_walk.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>

namespace luciole::measure_walk {
  // A thread looks at the clock for a progress table once per this many entries.
  inline constexpr std::uint32_t kCheckEvery = 64;

  // When the walk hands out a progress table: one thread at a time, once the interval has passed and the time the last
  // table took, times the pace, has too. The mutex also guards what the builder of the table reads and writes besides
  // the workers, which are under their own mutexes.
  class ProgressPace {
  public:
    ProgressPace(const MeasureOptions& options, const MeasureProgress& progress)
        : m_options(options), m_progress(progress), m_on(static_cast<bool>(progress)) {}

    // Whether a progress callback exists, so threads lock their accumulators for readers.
    bool on() const { return m_on; }

    // Calls the progress callback with `build()` when it is time: checked after every kCheckEvery entries of `worker`,
    // or at once when `listed`.
    template <class Build> void tick(Worker& worker, bool listed, const Build& build) {
      if (!m_on || (!listed && ++worker.sinceCheck < kCheckEvery)) {
        return;
      }
      worker.sinceCheck = 0;
      if (m_options.cancel.cancelled() || !due(std::chrono::steady_clock::now())) {
        return;
      }
      std::unique_lock lock(m_mutex, std::try_to_lock);
      if (!lock.owns_lock()) {
        return; // another thread is publishing
      }
      // Read again under the lock: a thread that passed the check with this one may have published since.
      const auto now = std::chrono::steady_clock::now();
      if (!due(now)) {
        return;
      }
      m_progress(build());
      const auto ended = std::chrono::steady_clock::now();
      const auto next = std::max(now + m_options.progressInterval, ended + ((ended - now) * m_options.progressPace));
      m_next.store(next.time_since_epoch().count(), std::memory_order_relaxed);
    }

  private:
    bool due(std::chrono::steady_clock::time_point now) const {
      return now.time_since_epoch().count() >= m_next.load(std::memory_order_relaxed);
    }

    const MeasureOptions& m_options;
    const MeasureProgress& m_progress;
    const bool m_on;
    std::mutex m_mutex;
    std::atomic<std::int64_t> m_next = 0;
  };
} // namespace luciole::measure_walk
