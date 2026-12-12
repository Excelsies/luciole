#pragma once

#include "browser/browser_controller.h"
#include "fs/location.h"
#include "fs/transfer_types.h"

#include <chrono>
#include <glib.h>
#include <span>
#include <vector>

namespace luciole {
  struct LiveReachOptions {
    std::chrono::milliseconds delay{0}; // how long a notice waits for the ones that follow it
  };

  // Carries what the application changed below the folder a page lists to the parts that show it. The page's folder
  // monitor sees the direct children only, and the application's own change notice names a folder or its direct
  // children, so a change two or more levels down reaches no row: a file made in a child folder changes the child's
  // folder time, which neither tells. Each notice is turned into the direct children that hold a change (see
  // reachBelow) and those rows are read again by the page's browser, which publishes a row only when it differs.
  // Nothing runs at rest: the one timer source exists only between a notice and its application, and nothing is
  // applied while the page is hidden or deferred; it waits and is applied when the page is live again. Main context
  // only.
  class LiveReach {
  public:
    explicit LiveReach(BrowserController& list, LiveReachOptions options = {});
    ~LiveReach();
    LiveReach(const LiveReach&) = delete;
    LiveReach& operator=(const LiveReach&) = delete;
    LiveReach(LiveReach&&) = delete;
    LiveReach& operator=(LiveReach&&) = delete;

    // The page is `active` (visible, no overlay) and updates are `deferred` (a drag, a menu, an inline rename). What
    // waited is applied once the page is active and not deferred. Cheap when nothing changed.
    void setLive(bool active, bool deferred);
    // Items an operation changed.
    void mutated(std::span<const Location> changed);
    void mutated(const std::vector<TransferResult>& results);
    // The page shows again: what waited is applied.
    void refreshIfStale();
    // A notice is held, or its timer runs.
    bool pending() const { return m_overflow || !m_changed.empty() || m_timer != nullptr; }
    // The timer source exists: only between a notice that may be applied and its application.
    bool armed() const { return m_timer != nullptr; }

  private:
    void add(const Location& location);
    void arm();
    void apply();
    void stopTimer();

    BrowserController& m_list;
    LiveReachOptions m_options;
    bool m_active = false;
    bool m_deferred = false;
    std::vector<Location> m_changed; // at most Reach::kMaxLocations
    bool m_overflow = false;         // more than that changed: the folder is read again as a whole
    GSource* m_timer = nullptr;
  };
} // namespace luciole
