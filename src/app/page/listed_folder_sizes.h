#pragma once

#include "browser/measure_cache.h"
#include "fs/location.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>

namespace luciole {
  // The one walk of the folder a page lists, which the Size cells and the Size sort of its rows are answered from
  // (see SharedFolderTotals): the folder is scanned once, not once for every row. The walk is wanted for as long as the
  // folder is registered, whichever view shows it. When a newer walk of the folder replaces the table the rows were
  // answered from, `changed` runs, so the rows ask again. Main context only.
  class ListedFolderSizes {
  public:
    // `changed` runs on the main context after the cache has taken the table of a newer walk of the registered folder.
    ListedFolderSizes(MeasureCache& cache, std::function<void()> changed);
    ~ListedFolderSizes();
    ListedFolderSizes(const ListedFolderSizes&) = delete;
    ListedFolderSizes& operator=(const ListedFolderSizes&) = delete;

    // Registers `folder`, or none when no sizes are wanted. A new folder is held before the old one is let go, so a
    // walk both wanted is not cancelled in between.
    void sync(const std::optional<Location>& folder);
    // The user asks for the registered folder to be measured again; rows ask again when that walk ends.
    void remeasure();
    const std::optional<Location>& folder() const { return m_folder; }

  private:
    void check();

    MeasureCache& m_cache;
    std::function<void()> m_changed;
    std::optional<Location> m_folder;
    MeasureCache::Lease m_lease;
    // The walk time of the table the rows were last answered from; zero while the folder has none.
    std::chrono::steady_clock::time_point m_measured{};
    std::uint64_t m_listener = 0;
  };
} // namespace luciole
