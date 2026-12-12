#pragma once

#include "browser/measure_cache.h"
#include "fs/shared_folder_totals.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <optional>
#include <thread>

namespace luciole {
  // Answers the folder totals of FolderTotalsService from the folder measures the Workbench cache keeps, so a folder
  // is walked once for every view. The call comes from a worker thread and waits there; the cache is read and
  // walks are asked for on the main context only, where the call is handed over and every notification of the cache
  // tries the waiting calls again. For a folder, in this order:
  //  1. its record in a cached ancestor's table, or its entry in the folded list of its parent's, when that is
  //     closed exact and the row still has the stamp the walk saw;
  //  2. its own table, when it is complete, not stale, not being walked and has the row's stamp (otherwise the table
  //     is marked for a new walk);
  //  3. wait while its parent is being walked, holding a lease on that walk;
  //  4. a walk of its own, held by a lease for as long as the call waits.
  // An answer cut by the item limit is declined when the caller's limit is larger than the cache's: the caller then
  // counts the folder in full itself. Folders the measure cannot answer (an error table) are declined too.
  class SharedFolderTotals final : public FolderTotalsSource, public std::enable_shared_from_this<SharedFolderTotals> {
  public:
    // Main context. `limit` is the item limit of the cache's walks.
    static std::shared_ptr<SharedFolderTotals> make(MeasureCache& cache, std::size_t limit);
    ~SharedFolderTotals() override = default;
    SharedFolderTotals(const SharedFolderTotals&) = delete;
    SharedFolderTotals& operator=(const SharedFolderTotals&) = delete;

    // Main context. The limit of the cache's walks changed; the cache is emptied right after, which tries the waiting
    // calls again.
    void setLimit(std::size_t limit);
    // Main context, before the cache goes: ends every waiting call without an answer, drops their leases and leaves
    // the cache alone from then on. A call that arrives later is declined. Safe to call twice.
    void close();
    // Main context: calls handed over and still waiting for an answer.
    std::size_t waiting() const { return m_waiters.size(); }

    // Worker thread.
    std::optional<FolderTotalsSnapshot>
    totals(const DirectoryEntry& root, std::size_t itemLimit, const CancelToken& token) override;
    // Main context. The folder's record in a cached ancestor's table, or its own table's root, when it is closed exact,
    // was not cut and is the folder the row shows now (device, inode and modification time to the nanosecond, which
    // the row must carry): its direct names under `rules`. A record that saw a folder change, a never-entered,
    // unreadable or other-filesystem folder, and a folder folded away give nothing. Reads the cache; never asks for a
    // walk. Throws std::logic_error when called from another thread than the one that made the source.
    std::optional<FolderItemCount> items(const DirectoryEntry& folder, FolderItemRules rules) override;

  private:
    struct Call;
    struct Waiter {
      std::shared_ptr<Call> call;
      DirectoryEntry root;
      std::size_t itemLimit = 0;
      MeasureCache::Lease lease;       // while its own walk is wanted
      MeasureCache::Lease parentLease; // while the walk of its parent is waited for
    };
    struct Verdict;

    SharedFolderTotals(MeasureCache& cache, std::size_t limit);
    void enlist(const std::shared_ptr<Call>& call, const DirectoryEntry& root, std::size_t itemLimit);
    void abandon(const std::shared_ptr<Call>& call);
    void retry();
    std::optional<Verdict> resolve(Waiter& waiter);
    std::optional<Verdict> fromRecord(const Waiter& waiter) const;
    std::optional<Verdict> fromOwnTable(Waiter& waiter);
    std::optional<Verdict> fromOwnWalk(Waiter& waiter);
    static std::optional<FolderItemCount>
    itemsOf(const MeasureFind& found, const DirectoryEntry& row, FolderItemRules rules);

    MeasureCache* m_cache;
    std::size_t m_limit;
    std::uint64_t m_listener = 0;
    std::list<Waiter> m_waiters;
    bool m_retrying = false;
    bool m_again = false;
    std::atomic<bool> m_closed{false};
    std::thread::id m_owner = std::this_thread::get_id(); // the thread that made it: the main context
  };
} // namespace luciole
