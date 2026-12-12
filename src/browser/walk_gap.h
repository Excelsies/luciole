#pragma once

#include <chrono>
#include <optional>

namespace luciole {
  // How soon a walk that a reach asks for may start after the last walk of the same folder.
  struct WalkGapLimits {
    std::chrono::milliseconds base{2000};      // the shortest gap
    int factor = 8;                            // the gap is this many times as long as the walk that ended
    std::chrono::milliseconds cap{60'000};     // the longest gap, however often walks end already stale
    std::chrono::milliseconds longest{10'000}; // a walk that took longer is not asked for again by a reach
  };

  // What one folder's walks say about the next walk a reach asks for. A folder that keeps changing while it is
  // walked gets a gap twice as long each time a walk ends already stale, up to the cap, and the first walk that ends
  // current starts over from the base. A folder whose last walk took longer than the limit is not walked again by a
  // reach at all: it keeps its numbers until the user asks.
  class WalkGap {
  public:
    using Clock = std::chrono::steady_clock;

    // A walk of the folder ended at `now` after `took`; `stale` when it was already out of date.
    void ended(Clock::time_point now, Clock::duration took, bool stale, const WalkGapLimits& limits);
    // When a reach may start the next walk: at once for a folder never walked here, none when the last walk was too
    // long.
    std::optional<Clock::time_point> earliest(const WalkGapLimits& limits) const;

  private:
    static constexpr int kMostDoublings = 10; // far past the cap for any base

    bool m_known = false;
    Clock::time_point m_end{};
    Clock::duration m_took{};
    int m_doublings = 0;
  };
} // namespace luciole
