#include "ui/controls/edge_scroll.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace {
  // Pixels a second, with the sign of `past`.
  float speed(float past) {
    if (past == 0) {
      return 0;
    }
    const float pace = EdgeScroll::kSlowest + (EdgeScroll::kFaster * std::abs(past));
    return std::copysign(std::min(pace, EdgeScroll::kFastest), past);
  }
} // namespace

void EdgeScroll::drag(float pastX, float pastY, std::function<void(float x, float y)> scroll) {
  m_x = pastX;
  m_y = pastY;
  if (pastX == 0 && pastY == 0) {
    stop();
    return;
  }
  if (!active()) {
    m_scroll = std::move(scroll);
    m_last = std::chrono::steady_clock::now();
    m_timer.startRepeating(kInterval, [this] { step(); });
  }
}

void EdgeScroll::step() {
  constexpr float kLongest = 0.05F; // seconds; after a pause the text does not leap
  const auto now = std::chrono::steady_clock::now();
  const float passed = std::min(std::chrono::duration<float>(now - std::exchange(m_last, now)).count(), kLongest);
  m_scroll(speed(m_x) * passed, speed(m_y) * passed);
}
