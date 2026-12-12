#include "browser/walk_gap.h"

#include <algorithm>

void luciole::WalkGap::ended(Clock::time_point now, Clock::duration took, bool stale, const WalkGapLimits&) {
  m_known = true;
  m_end = now;
  m_took = took;
  m_doublings = stale ? std::min(m_doublings + 1, kMostDoublings) : 0;
}

std::optional<luciole::WalkGap::Clock::time_point> luciole::WalkGap::earliest(const WalkGapLimits& limits) const {
  if (!m_known) {
    return Clock::time_point::min();
  }
  if (m_took > limits.longest) {
    return std::nullopt;
  }
  auto wait = std::max<Clock::duration>(limits.base, m_took * limits.factor);
  for (int i = 0; i < m_doublings && wait < limits.cap; ++i) {
    wait *= 2;
  }
  return m_end + std::min<Clock::duration>(wait, limits.cap);
}
