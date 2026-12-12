#pragma once

#include "browser/measure_cache.h"
#include "fs/measure_amend.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <vector>

namespace luciole {
  struct UnreachedLimits {
    std::size_t children = 1000; // folders planned in one round
    // Sizes reach the table in batches, at most this often; the last batch at once.
    std::chrono::milliseconds applyEvery{100};
    // A batch costs time proportional to the records of the table. The next one waits at least this many times the
    // time the last took, the callbacks of the cache included; 0 leaves only the interval. The last batch is never
    // held.
    std::uint32_t pace = 4;
    // Walks queued behind the free slots, each holding a cache lease, so the workers find the next folder waiting
    // when a walk ends. They run after every other walk of the cache.
    std::size_t ahead = 16;
  };

  // The second pass of a folder's measure. When the walk of a folder ended with its entry budget used up, the folders
  // it listed and did not finish, never entered or cut inside, are given back with only the sums the walk counted in
  // them. The pass walks each of them alone, with the walk's own budget, and puts the sizes into the folder's table in
  // the cache, so every reader of the table, the Size cells and the picture, takes them together. A folder that is
  // itself cut by its own budget ends as a lower bound; a folder the first walk finished is never walked again. The
  // pass has no total of its own: each folder is walked alone under the same limit as a folder row's own size.
  //
  // The pass plans in rounds of at most `children` folders, the first by name, which bounds the memory of a round. When
  // a round is applied, the next one takes the folders the amended table still holds never entered, until none is
  // left, so a folder ends measured whatever the number of its subfolders. Each folder applied stops being never
  // entered, exact or a lower bound, and is not planned again, so a round measures at least one folder or ends the
  // pass. Folders past the walk's cap of named folded folders have no name to plan and stay counted in the remainder.
  // Their folder stays a lower bound. A batch the cache does not take, because it serves another table, drops the plan
  // and marks that table as given up, so a caller that keeps passing it starts no walk; the next table is planned as
  // usual. Leaving the folder or measuring it again ends the pass. Main context only.
  class UnreachedPass {
  public:
    explicit UnreachedPass(MeasureCache& cache, UnreachedLimits limits = {});
    ~UnreachedPass();
    UnreachedPass(const UnreachedPass&) = delete;
    UnreachedPass& operator=(const UnreachedPass&) = delete;

    // Drops the plan: running walks are cancelled and sizes not yet applied are lost.
    void reset();
    // `table` is the finished, not stale table of `folder`, or null when there is none: another table than the
    // planned one is a new plan, and none drops the plan. Takes the sizes of finished walks, applies them, and starts
    // walks while fewer than `slots` plus the limits' `ahead` are queued or running; none when `slots` is 0.
    void update(const Location& folder, const std::shared_ptr<const MeasureTable>& table, std::size_t slots);

    // Walks started and not taken yet: queued, running, or ended and not read.
    std::size_t running() const { return m_running.size(); }
    // Folders still to walk, walking, or walked and not applied yet.
    bool pending() const { return !m_queue.empty() || !m_running.empty() || !m_batch.empty(); }

  private:
    struct Child {
      std::string name;
      Location location;
      MeasureFind found;
      MeasureCache::Lease lease;
    };

    void plan(const std::shared_ptr<const MeasureTable>& table);
    void harvest();
    bool apply(const Location& folder, bool last); // whether the cache took a batch
    void start(const Location& folder, std::size_t slots);

    MeasureCache& m_cache;
    UnreachedLimits m_limits;
    std::shared_ptr<const MeasureTable> m_table; // what the plan was made for, then what the last batch made
    std::weak_ptr<const MeasureTable> m_old;     // a table whose amendments did not apply: never planned again
    std::deque<std::string> m_queue;
    std::vector<Child> m_running;
    std::vector<MeasureAmendment> m_batch;
    std::chrono::steady_clock::time_point m_next; // no batch is applied before it, but the last
  };
} // namespace luciole
