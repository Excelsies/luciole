#pragma once

#include "core/timer_manager.h"

#include <chrono>
#include <functional>

// Scrolling while a drag is held past an edge of a view: faster the farther it is past it, at the same speed whatever
// the time between two frames. Its timer runs only then.
class EdgeScroll {
public:
  static constexpr std::chrono::milliseconds kInterval{16};
  // Logical pixels a second right at the edge, for each pixel past it, and at most.
  static constexpr float kSlowest = 90;
  static constexpr float kFaster = 14;
  static constexpr float kFastest = 4000;

  // How far a place is past the edges of [0, end): below 0 before it, 0 inside.
  static float past(float place, float end) { return place < 0 ? place : place > end ? place - end : 0; }

  // The drag is this far past the edges. While that is not nothing, `scroll` is called again and again with the logical
  // pixels to go. It may call this again, and stop().
  void drag(float pastX, float pastY, std::function<void(float x, float y)> scroll);
  void stop() { m_timer.stop(); }
  bool active() const noexcept { return m_timer.active(); }

private:
  void step();

  float m_x = 0;
  float m_y = 0;
  std::function<void(float x, float y)> m_scroll;
  std::chrono::steady_clock::time_point m_last;
  Timer m_timer;
};
