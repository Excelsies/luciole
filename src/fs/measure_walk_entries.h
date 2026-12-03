#pragma once

#include "fs/parallel_tree_walk.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace luciole::measure_walk {
  // What a measure walk examines. The root's own entries are all examined and counted here; the entries below them are
  // reserved from the traversal against the budget. The traversal's limit is one above the budget, so that a budget of
  // 0 still lists the root, and the entry found past the budget is the one that marks the walk limited.
  class EntryCount {
  public:
    explicit EntryCount(std::uint64_t budget, std::uint64_t most)
        : m_budget(static_cast<std::size_t>(std::min(budget, most))) {}

    // The item limit the traversal is given.
    std::size_t traversalLimit() const { return m_budget + 1; }

    // Whether the entry of a listing at `depth` is examined; an entry past the budget marks the walk limited.
    bool admit(ParallelTreeWalk& walk, std::size_t depth) {
      if (depth == 0) {
        m_root.fetch_add(1, std::memory_order_relaxed);
        return true;
      }
      if (const auto item = walk.reserveItem(); item && *item < m_budget) {
        return true;
      }
      walk.markLimited();
      return false;
    }

    // The entries examined so far: the root's and those below it, up to the budget.
    std::uint64_t examined(const ParallelTreeWalk& walk) const {
      return m_root.load(std::memory_order_relaxed) + std::min(walk.reservedItems(), m_budget);
    }

  private:
    std::size_t m_budget;
    std::atomic<std::uint64_t> m_root = 0;
  };
} // namespace luciole::measure_walk
