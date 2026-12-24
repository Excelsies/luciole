#pragma once

#include "browser/browser_controller.h"
#include "browser/measure_cache.h"
#include "browser/walk_gap.h"
#include "fs/change_reach.h"
#include "fs/location.h"
#include "fs/transfer_types.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <glib.h>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace luciole {
  class LookaheadColumns;
  class WorkbenchModel;

  struct LiveReachOptions {
    std::chrono::milliseconds delay{0};           // how long a notice waits for the ones that follow it
    std::chrono::milliseconds columnDelay{300};   // the same for a change inside a column ahead
    std::chrono::milliseconds mostWait{2000};     // the longest a held change waits, however many follow it
    std::chrono::milliseconds sweepEvery{30'000}; // the shortest time between two sweeps when the window gets focus
    std::chrono::milliseconds viewEvery{2000};    // the same when a view that shows the rows is entered
    std::chrono::milliseconds settleFor{10'000};  // how long after a sweep its rows are compared with the listing
    WalkGapLimits listGap = {};                   // the gap of the list's own walk when no model measures it
    std::function<std::chrono::steady_clock::time_point()>
        now{}; // NOLINT(readability-redundant-member-init): designated initializers omit it. The steady clock when
               // empty
  };

  // What the Workbench of a page measures and shows, which a reach tells of a change; each is optional.
  struct LiveParts {
    WorkbenchModel* model = nullptr; // measures the page's folder and its children
    MeasureCache* cache = nullptr;   // the cache the model measures into
    LookaheadColumns* columns = nullptr;
  };

  // Carries what changed below the folder a page lists to the parts that show it. The page's folder monitor sees the
  // direct children only, and the application's own change notice names a folder or its direct children, so a change
  // two or more levels down reaches no row: a file made in a child folder changes the child's folder time, which
  // neither tells. Each notice, and each change a column ahead reports inside its own folder, is turned into the
  // direct children that hold a change (see reachBelow). Those rows are read again by the listing that shows them,
  // which publishes a row only when it differs, and those children are measured again by the model, each under its
  // gap (see WalkGap); more than it can name reads the folder as a whole. A listing no monitor watches gets the
  // application's notices and, while the page is live, the page's polling. Nothing runs at rest: the one timer exists
  // only while something is held, and nothing is applied while the page is hidden, deferred or in Columns view. What is
  // held belongs to the folder the page lists: another folder starts over. Main context only.
  class LiveReach {
  public:
    explicit LiveReach(BrowserController& list, LiveReachOptions options = {});
    ~LiveReach();
    LiveReach(const LiveReach&) = delete;
    LiveReach& operator=(const LiveReach&) = delete;
    LiveReach(LiveReach&&) = delete;
    LiveReach& operator=(LiveReach&&) = delete;

    // The parts the Workbench shows now, or none. They must outlive the attachment.
    void attach(LiveParts parts);
    // Without a model, the walk of the page's folder is asked for by this call (the F5 of the sizes of its rows),
    // under its gap of that folder; `listWalkEnded` tells when a walk of the listed folder ended, whoever asked.
    void setListMeasure(std::function<void()> measure) { m_listMeasure = std::move(measure); }
    void listWalkEnded(const Location& listed, std::chrono::steady_clock::duration took, bool stale);

    // The page is `active` (visible, no overlay) and updates are `deferred` (a drag, a menu, an inline rename). What
    // is held is applied once the page is active and not deferred. Cheap when nothing changed.
    void setLive(bool active, bool deferred);
    // The page lists its folder in the Columns (Miller) view, whose columns are not the controller this follows: it
    // holds and applies nothing, and what it held is dropped.
    void setSuspended(bool suspended);
    // Items an operation changed.
    void mutated(std::span<const Location> changed);
    void mutated(const std::vector<TransferResult>& results);
    // The application's own notice, which the columns ahead are given as the page's listing is.
    void notifyLocationsChanged(
        const std::function<LocationImpact(const Location&, const DirectorySession&, bool recursive)>& impact,
        bool visible, bool metadataOnly, bool includeMonitored
    );
    // The page shows again: what waited is applied.
    void refreshIfStale();
    // The window got (`entered`) or lost the keyboard focus. Getting it back means other programs may have changed
    // what the page shows, which no notice told: the first folder rows of the list in its order (at most
    // Reach::kMaxSwept of them within the first Reach::kMaxScanned rows) are read again, once per `sweepEvery`, and
    // only while the page is live. A return that comes before the page is live (the window shows again after it)
    // waits for that, until the focus is lost again.
    void focusChanged(bool entered);
    // The page enters a view that shows the rows of its folder (the Workbench mounted, the List): the same check, once,
    // whatever the thirty seconds, which then start over, but not within `viewEvery` of the last check. Not in Columns
    // view, and not before the page is live.
    void viewShown();
    // Once per frame of the page: hands over again what the model had no picture for, and measures again the rows of
    // a sweep that the listing published changed. Cheap unless one of the two is waiting.
    void frame();
    // Something is held, or the timer runs.
    bool pending() const { return hasWork() || unhanded() || m_timer != nullptr; }
    // The timer source exists: only between a change that may be applied and its application.
    bool armed() const { return m_timer != nullptr; }

  private:
    using Clock = std::chrono::steady_clock;

    // A child whose walk is awaited, with the time its table was last taken.
    struct Awaited {
      Location folder;
      Clock::time_point measured;
    };
    // A folder row a sweep read again, with what its listing knew of it before; none while its facts were not loaded.
    struct Swept {
      EntryId id;
      std::string name;
      std::optional<std::string> stamp;
    };
    // Where more changed below the folder than were kept: all of it, or everything below `root`.
    struct Overflow {
      bool all = false;
      std::optional<Location> root;
    };

    bool live() const { return m_active && !m_deferred && !m_suspended; }
    bool heldWork() const {
      return m_overflow.all
          || m_overflow.root
          || !m_changed.empty()
          || !m_inside.empty()
          || m_farOverflow
          || !m_far.empty();
    }
    bool hasWork() const { return heldWork() || m_listDue; }
    bool unhanded() const { return m_unhanded.whole || !m_unhanded.children.empty(); }
    Clock::time_point now() const;
    // The folder the page lists; what is held for another folder is dropped first.
    const std::optional<Location>& folder();
    void forgetHeld();
    void add(const Location& location);
    void columnChanged(const Location& column);
    // A shown column listed its folder for the first time, with `rows` entries: the row above it must tell the same.
    void columnListed(const Location& column, std::size_t rows);
    void scheduleHeld(std::chrono::milliseconds delay);
    // Runs the one timer at the earliest time something is due, or none.
    void arm();
    void apply();
    void applyHeld();
    Reach reachOn(
        const Location& folder, const Overflow& overflow, std::span<const Location> changed,
        std::span<const Location> inside
    ) const;
    void measureAgain(const Reach& reach);
    // The model has no picture of the folder yet, so it cannot take the children a reach found: they wait for it.
    void keepForModel(const Reach& reach);
    void retryUnhanded();
    void requestListMeasure();
    void walked();
    void sweep(bool force);
    std::vector<Swept> sweptRows() const;
    void stopTimer();

    BrowserController& m_list;
    LiveReachOptions m_options;
    LiveParts m_parts;
    std::uint64_t m_listener = 0;
    std::function<void()> m_listMeasure;
    bool m_active = false;
    bool m_deferred = false;
    bool m_suspended = false;
    bool m_returnPending = false;     // the window got focus back before the page was live
    bool m_shownPending = false;      // a view was entered before the page was live
    std::optional<Location> m_folder; // the folder what is held belongs to
    std::vector<Location> m_changed;  // at most Reach::kMaxLocations
    Overflow m_overflow;              // the changes past that
    std::vector<Location> m_far;      // inside a level above the folder or a Jump folder; at most Reach::kMaxLocations
    bool m_farOverflow = false;       // more than that: every level and Jump folder is told
    std::vector<Location> m_inside;   // shown columns whose entries changed
    std::optional<Clock::time_point> m_heldSince;
    std::optional<Clock::time_point> m_holdDue; // when what is held is applied
    std::optional<Clock::time_point> m_sweptAt;
    std::vector<Swept> m_swept;                 // rows of the last sweep not yet compared
    std::uint64_t m_sweptGeneration = 0;        // the listing's generation when they were last compared
    std::vector<Awaited> m_awaited;             // at most Reach::kMaxChildren
    Reach m_unhanded;                           // found changed, waiting for the model's first picture of the folder
    WalkGap m_listGap;                          // of the page's folder
    std::optional<Clock::time_point> m_listDue; // the list's walk waits for its gap until then
    GSource* m_timer = nullptr;
    Clock::time_point m_timerAt;
  };
} // namespace luciole
