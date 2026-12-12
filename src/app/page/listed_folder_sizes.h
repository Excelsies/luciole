#pragma once

#include "browser/measure_cache.h"
#include "fs/location.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>

namespace luciole {
  class WorkbenchModel;

  // The one walk of the folder a page lists, which the Size cells and the Size sort of its rows are answered from
  // (see SharedFolderTotals): the folder is scanned once, not once for every row. The walk is wanted for as long as the
  // folder is registered, whichever view shows it. When a newer walk of the folder replaces the table the rows were
  // answered from, `changed` runs, so the rows ask again. Main context only.
  class ListedFolderSizes {
  public:
    // `changed` runs on the main context after the cache has taken the table of a newer walk of the registered folder;
    // `walked`, when given, runs after each table the cache takes for it, the first included, with how long the walk
    // took and whether it ended already out of date.
    ListedFolderSizes(
        MeasureCache& cache, std::function<void()> changed,
        std::function<void(const Location&, std::chrono::steady_clock::duration, bool)> walked = {}
    );
    ~ListedFolderSizes();
    ListedFolderSizes(const ListedFolderSizes&) = delete;
    ListedFolderSizes& operator=(const ListedFolderSizes&) = delete;

    // The page shows `folder` (null for none), and sizes are `wanted` for it by a setting, a view or a sort. Called on
    // every frame: nothing is copied or looked up while neither changed. The folder is registered when it is a native
    // folder outside the Trash. A new folder is held before the old one is let go, so a walk both wanted is not
    // cancelled in between.
    void sync(const Location* folder, bool wanted);
    // The user asks for the registered folder to be measured again; rows ask again when that walk ends. A Workbench
    // model that shows the folder measures it as part of its own reload, with the walks of its children and its second
    // pass, so it is given the request and the cache is told once; the cache cannot tell the two reports of one
    // request from two changes, and the second would flag the table the first one walks as already out of date. A
    // request while the folder's walk runs is followed by one more walk, since that walk may have read the folder
    // before the change.
    void remeasure(WorkbenchModel* model);
    const std::optional<Location>& folder() const { return m_folder; }

  private:
    void hold(const std::optional<Location>& folder);
    void check();

    MeasureCache& m_cache;
    std::function<void()> m_changed;
    std::function<void(const Location&, std::chrono::steady_clock::duration, bool)> m_walked;
    std::optional<Location> m_shown; // what sync() was last given
    bool m_wanted = false;
    std::optional<Location> m_folder; // the registered folder
    MeasureCache::Lease m_lease;
    std::uint64_t m_drops = 0; // MeasureCache::drops() when the folder was registered or its table last dropped
    bool m_again = false;      // a walk was running when a new measure was asked for

    // The walk time of the table the rows were last answered from; zero while the folder has none.
    std::chrono::steady_clock::time_point m_measured;
    std::uint64_t m_listener = 0;
  };
} // namespace luciole
