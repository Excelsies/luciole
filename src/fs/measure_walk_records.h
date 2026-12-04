#pragma once

#include "fs/measure_walk_state.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <utility>
#include <vector>

namespace luciole::measure_walk {
  // The records of a walk, appended by whichever thread meets a folder and read by every thread. A RecordState does
  // not move once added.
  class Records {
  public:
    // Keeps record numbers below kRecordLimit, which the names of linked files pack with their kind, and so below
    // kNoMeasureRecord: a record needs at least one examined entry.
    static constexpr std::uint64_t kMost = kRecordLimit - 0x10U;

    struct Added {
      std::uint32_t index = 0;
      RecordState* state = nullptr;
    };

    // Throws std::length_error past kMost records.
    Added add(std::unique_ptr<RecordState> state) {
      const std::scoped_lock lock(m_mutex);
      if (m_states.size() >= kMost) {
        throw std::length_error("too many records");
      }
      m_states.push_back(std::move(state));
      return {.index = static_cast<std::uint32_t>(m_states.size() - 1), .state = m_states.back().get()};
    }

    RecordState* at(std::uint32_t index) const {
      const std::scoped_lock lock(m_mutex);
      return m_states[index].get();
    }

    std::vector<RecordState*> all() const {
      const std::scoped_lock lock(m_mutex);
      std::vector<RecordState*> records;
      records.reserve(m_states.size());
      for (const auto& state : m_states) {
        records.push_back(state.get());
      }
      return records;
    }

  private:
    mutable std::mutex m_mutex;
    std::vector<std::unique_ptr<RecordState>> m_states;
  };

  // The workers of a walk, each listed by its own thread's first call so snapshots can read them.
  class WorkerList {
  public:
    // Only the thread of `worker` calls this for it.
    void add(Worker& worker) {
      if (worker.listed) {
        return;
      }
      const std::scoped_lock lock(m_mutex);
      m_workers.push_back(&worker);
      worker.listed = true;
    }

    std::vector<Worker*> all() const {
      const std::scoped_lock lock(m_mutex);
      return m_workers;
    }

  private:
    mutable std::mutex m_mutex;
    std::vector<Worker*> m_workers;
  };
} // namespace luciole::measure_walk
