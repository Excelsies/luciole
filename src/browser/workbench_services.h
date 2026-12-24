#pragma once

#include "browser/measure_cache.h"
#include "browser/unreached_pass.h"
#include "browser/walk_gap.h"
#include "fs/subtree_measure.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <glib.h>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace luciole {
  class SharedFolderTotals;
  class TextTileService;
  class ThumbnailService;

  // The preview workers of the modules above this one, which the application owns beside these services and lends
  // to every page's column previews. Null until the application sets them.
  struct WorkbenchPreviewWorkers {
    TextTileService* text = nullptr;
    ThumbnailService* thumbnails = nullptr;
  };

  // The folder measures every Workbench page of the application shares: one measure service and the cache over it.
  // Main context only; destroying it cancels running walks and waits for their threads.
  class WorkbenchServices {
  public:
    static constexpr std::size_t kWalks = 2;              // walks running at once
    static constexpr std::size_t kRecordBudget = 250'000; // records the cache keeps over every table

    // `entryLimit` is the item limit of every walk, as folderSizeItemLimit gives it from the setting.
    explicit WorkbenchServices(std::size_t entryLimit);
    // A new limit for the walks started from now on; every cached table and running walk goes, and every
    // WorkbenchModel on the cache measures again by itself. False, and nothing changes, when it is the limit already.
    // The application calls it once for each change of the setting.
    bool setFolderSizeLimit(std::size_t entryLimit);
    ~WorkbenchServices();
    WorkbenchServices(const WorkbenchServices&) = delete;
    WorkbenchServices& operator=(const WorkbenchServices&) = delete;

    // Installs the source that answers FolderTotalsService from the cache's measures (see SharedFolderTotals), until
    // this object goes. Once only.
    void shareFolderTotals();
    SubtreeMeasureService& measureService() { return m_service; }
    MeasureCache& measureCache() { return m_cache; }
    // Borrowed; they must outlive every page.
    void setPreviewWorkers(WorkbenchPreviewWorkers workers) { m_previewWorkers = workers; }
    const WorkbenchPreviewWorkers& previewWorkers() const { return m_previewWorkers; }

  private:
    SubtreeMeasureService m_service; // declared first: the cache must go before it
    MeasureCache m_cache;
    WorkbenchPreviewWorkers m_previewWorkers;
    std::size_t m_limit;
    std::shared_ptr<SharedFolderTotals> m_sharedTotals; // closed before the cache goes
  };

  // What a page's walks read from outside: the clock, and the gap a walk asked for by a reach waits for.
  struct WorkbenchWalkOptions {
    std::function<std::chrono::steady_clock::time_point()>
        now{}; // NOLINT(readability-redundant-member-init): designated initializers omit it. The steady clock when
               // empty
    WalkGapLimits reach = {};                                         // children of the folder, and the folder
    WalkGapLimits far = {.longest = std::chrono::milliseconds(2000)}; // ancestors and Jump ahead folders
    // How long a finished table's walk ran; the table's own time when empty.
    std::function<std::chrono::steady_clock::duration(const MeasureTable&)>
        took{}; // NOLINT(readability-redundant-member-init): designated initializers omit it
  };

  // The walks one Workbench page asks of the shared cache, started in this order: the folder, then its invalidated
  // children, then Jump ahead folders once the folder's walk ended, then the ancestors, nearest first, once the Jump
  // folders were planned. At most kWalks of its own are queued or running at once; the pass below queues up to its free
  // slots plus UnreachedLimits::ahead more. Each started walk holds a cache lease, so a
  // walk the page drops, by leaving its folder or by going, is cancelled unless another page holds it too. A walk is
  // not started again because it ended stale, unless its own folder was invalidated while it ran. A walk asked again
  // starts no sooner than kAgainGap after its last one ended, nor sooner than kAgainFactor times as long as that one
  // took, so a folder that keeps changing is walked a few times, not back to back. A walk without the ancestor budget
  // that ends with a table that budget cut short is walked again in full. A folder whose finished walk left folders
  // never entered has them walked one by one by an UnreachedPass, in the walks no other want takes, with more queued
  // behind them after every other walk; it ends when the page leaves the folder or the folder is walked again, and the
  // folder counts as waiting until it is done. Main context only.
  class WorkbenchWalks {
  public:
    using Clock = std::chrono::steady_clock;

    static constexpr std::size_t kWalks = 2;
    static constexpr std::size_t kRefreshedChildren = 16; // children walked again alone; one more walks the folder
    static constexpr std::chrono::milliseconds kAgainGap{1000};
    static constexpr int kAgainFactor = 4;

    enum class Want : std::uint8_t { Folder, Child, Jump, Ancestor };

    struct Walk {
      Location location;
      Want want = Want::Folder;
      std::string name; // the child's name for Want::Child
      MeasureFind found;
      bool started = false;
      bool finished = false;
      bool again = false;          // its folder changed while it ran: walked again once it ends
      bool soon = false;           // the user asked for the walk again: it starts as soon as this one ends
      Clock::time_point startedAt; // when its last walk was asked for
      Clock::time_point due;       // when it may be walked again
      WalkGap gap;                 // what its finished walks say about a walk a reach asks for
      MeasureCache::Lease lease;
    };

    // `wake` runs on the main context once a walk held back until its due time may start; the owner then calls
    // update(). It may destroy the walks.
    WorkbenchWalks(
        MeasureCache& cache, std::function<void()> wake, UnreachedLimits limits = {}, WorkbenchWalkOptions options = {}
    );
    ~WorkbenchWalks();
    WorkbenchWalks(const WorkbenchWalks&) = delete;
    WorkbenchWalks& operator=(const WorkbenchWalks&) = delete;

    // Starts over at `folder` with its ancestors, nearest first. A started walk the new folder also wants goes on for
    // it; the other walks of the folder left are dropped.
    void enter(const Location& folder, std::span<const Location> ancestors);
    // Adds Jump ahead folders until `limit` Jump walks are planned; ancestors may start from now on.
    void planJumps(std::span<const Location> folders, std::size_t limit);
    // The folder's child `name` changed: it is walked again alone, or the whole folder is once kRefreshedChildren
    // children were.
    void refreshChild(const std::string& name);
    // A reach found a change below the folder's child `name`: as refreshChild(), but the walk waits for the child's gap
    // (see WalkGap), and a child whose last walk took too long is left alone.
    void reachChild(const std::string& name);
    // Drops the refreshed children and walks the folder again: at once when its walk ended, else once it ends.
    void walkFolderAgain();
    // A reach found a change inside an ancestor or a Jump ahead folder at `where`: a walk of it that ended is walked
    // again under the far gap (see WorkbenchWalkOptions), left alone when its last one took too long. One that has not
    // ended measures the folder as it is when it starts.
    void reachWalk(const Location& where);
    // A reach found more change than it can name: as walkFolderAgain(), under the folder's gap.
    void reachFolder();
    // The same for a request of the user: the folder's walk starts at once, or as soon as the one that runs ends,
    // whatever its last one took.
    void remeasure();
    // Drops the walks of `root` and of folders below it, started or not, so a started one is cancelled and none starts
    // again; the next enter() plans the walks of the folder the page goes to.
    void release(const Location& root);
    // Drops every walk and stops waiting for one: the page is on a location that is not measured.
    void clear();
    // Reads the started walks from the cache and starts what may start. The folder is walked again when a child
    // turned out to be a file, or when its finished table folds folders into a remainder and does not record a
    // refreshed child, since only the folder's walk measures those.
    void update();

    std::span<const Walk> walks() const { return m_walks; }
    const Walk* folder() const;
    bool folderFinished() const;
    bool jumpsPlanned() const { return m_jumpsPlanned; }
    // The folder's walk or a refreshed child's has not finished.
    bool waiting() const;

  private:
    void poll();
    Clock::time_point now() const;
    void ask(Walk& walk, Clock::time_point now);
    std::size_t running() const;
    Walk* next(Clock::time_point now);
    void start();
    void updatePass();
    void wakeForDue(Clock::time_point now);
    void stopTimer();
    bool folderMeasuresChild() const;

    MeasureCache& m_cache;
    UnreachedPass m_pass;
    std::function<void()> m_wake;
    WorkbenchWalkOptions m_options;
    std::vector<Walk> m_walks; // for the current folder
    bool m_jumpsPlanned = false;
    GSource* m_timer = nullptr; // runs m_wake at m_wakeAt
    Clock::time_point m_wakeAt;
  };

  // The direct entries of a page's folder that change on disk, handed over at most once per interval: their names,
  // or only `whole` once the folder itself changed or more than kNames entries did. A folder that is not local, or
  // that cannot be watched, reports nothing. Main context only; nothing runs while the folder is quiet.
  class FolderChanges {
  public:
    static constexpr std::size_t kNames = WorkbenchWalks::kRefreshedChildren;
    using Changed = std::function<void(std::span<const std::string> names, bool whole)>;

    explicit FolderChanges(std::chrono::milliseconds interval);
    ~FolderChanges();
    FolderChanges(const FolderChanges&) = delete;
    FolderChanges& operator=(const FolderChanges&) = delete;

    // Watches `folder` from now on; what the previous folder collected is dropped.
    void watch(const Location& folder);
    void stop();
    void setChangedCallback(Changed changed);

  private:
    struct State;
    std::shared_ptr<State> m_state;
  };
} // namespace luciole
