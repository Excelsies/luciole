#pragma once

#include "fs/measure_amend.h"
#include "fs/subtree_measure_walk.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace luciole {
  // Lower values run first; equal priorities run in request order. Held is a folder the open folder's walk left
  // unfinished: it runs when no other request waits.
  enum class MeasurePriority : std::uint8_t { Current, Ahead, Jump, Ancestor, Held };

  // measureSubtree, and when the walk found a folder changed under it (`changed` not zero) and was not cancelled, once
  // more. The first result goes to `progress` as a table still in progress, so a caller never shows it as final;
  // without a progress callback it is not handed out at all. The second walk hands out no progress tables, so numbers
  // shown only grow, and its result is returned as it is, however many changes it saw: there is never a third walk.
  // The second walk has a fresh time budget of the same length as the first's.
  MeasureTable
  measureSubtreeStable(const Location& root, const MeasureOptions& options, const MeasureProgress& progress = {});

  struct MeasureServiceOptions {
    MeasureOptions walk; // caps and budget of every walk; its deadline, interval and token are set per walk
    std::uint64_t ancestorBudget = 200'000;         // entry budget of an Ancestor walk
    std::chrono::milliseconds ancestorTime{2000};   // time budget of an Ancestor walk
    std::chrono::milliseconds publishInterval{100}; // partial tables of walks still running
    // Records one table may hold once the tables of known child folders are amended in; a folder over it stays one
    // record with its totals. The measure cache's own amend takes half its record budget.
    std::size_t amendRecordLimit = 125'000;
    std::size_t workers = 2;                        // walks at once, clamped to 1..2
    // For tests: runs on the worker thread after each partial table of a walk is stored; the walk waits for it.
    std::function<void()> afterPartial;
  };

  struct MeasureServiceStatus {
    std::size_t queued = 0;
    std::size_t running = 0;
    bool operator==(const MeasureServiceStatus&) const = default;
  };

  namespace detail {
    struct MeasureJob;
    struct MeasureServiceState;
  } // namespace detail

  // Keeps one request alive. Dropping the last handle of a walk that has not finished cancels it.
  class [[nodiscard]] MeasureHandle {
  public:
    MeasureHandle() = default;
    ~MeasureHandle();
    MeasureHandle(MeasureHandle&& other) noexcept;
    MeasureHandle& operator=(MeasureHandle&& other) noexcept;
    MeasureHandle(const MeasureHandle&) = delete;
    MeasureHandle& operator=(const MeasureHandle&) = delete;

    bool valid() const { return m_job != nullptr; }
    // The latest published table: null before the first publication, partial while the walk runs.
    std::shared_ptr<const MeasureTable> table() const;
    // True once the final table is published.
    bool done() const;
    // The priority the published table was walked with; an Ancestor walk runs under the ancestor budget.
    MeasurePriority walkPriority() const;
    void reset();

  private:
    friend class SubtreeMeasureService;
    std::shared_ptr<detail::MeasureJob> m_job;
    std::weak_ptr<detail::MeasureServiceState> m_service;
  };

  // Measures folders on worker threads of its own, so long walks never occupy the shared pool that listings and
  // thumbnails use. Requests and publication belong to the default main context.
  class SubtreeMeasureService {
  public:
    explicit SubtreeMeasureService(MeasureServiceOptions options = {});
    // Cancels running walks and waits for their threads.
    ~SubtreeMeasureService();
    SubtreeMeasureService(const SubtreeMeasureService&) = delete;
    SubtreeMeasureService& operator=(const SubtreeMeasureService&) = delete;

    // Shares a queued or running walk of the same location, raising its priority when this one is more urgent.
    // A finished walk is never shared: a later request walks again. `known` are tables of child folders of the root
    // that are current: a new walk leaves them out and amends them in, charging their examined entries to its budget,
    // so the table is the one a walk of the whole tree gives. A table whose entries do not fit the budget is walked.
    // Ignored when the request joins a walk that exists.
    MeasureHandle request(const Location& root, MeasurePriority priority, std::vector<MeasureAmendment> known = {});
    // The entry budget of every walk that starts from now on, in place of the one in the options; a walk already
    // running keeps its own. An Ancestor walk still runs under the smaller of this and its own budget. Any thread.
    void setEntryBudget(std::uint64_t budget);
    MeasureServiceStatus status() const;
    // A walk of `root` or of a folder below it is queued or still reading, cancelled or not.
    bool reading(const Location& root) const;
    // Runs on the main context after new tables were published: a finished walk as soon as it ends, walks that end
    // together in one call, and the partial tables of running walks at most once per publish interval.
    void setChangedCallback(std::function<void()> changed);

  private:
    std::shared_ptr<detail::MeasureServiceState> m_state;
  };
} // namespace luciole
