#include "editing/line_rows.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace luciole::editing {
  void LineRows::setGaps(std::vector<Gap> gaps) {
    std::erase_if(gaps, [](const Gap& gap) { return !(gap.height > 0) || !std::isfinite(gap.height); });
    std::ranges::stable_sort(gaps, {}, &Gap::line);
    m_gaps.clear();
    double sum = 0;
    for (const auto& gap : gaps) {
      sum += gap.height;
      if (!m_gaps.empty() && m_gaps.back().line == gap.line) {
        m_gaps.back().height = sum;
      } else {
        m_gaps.push_back({.line = gap.line, .height = sum});
      }
    }
  }

  double LineRows::top(std::uint32_t line, double lineHeight) const {
    const auto after = std::ranges::lower_bound(m_gaps, line, {}, &Gap::line);
    return (line * lineHeight) + (after == m_gaps.begin() ? 0 : std::prev(after)->height);
  }

  std::uint32_t LineRows::lineAt(double y, double lineHeight) const {
    if (!(y > 0) || !(lineHeight > 0)) {
      return 0;
    }
    // The first gap that ends below y: the line is the one over it, or one before that.
    const auto gap =
        std::ranges::upper_bound(m_gaps, y, {}, [&](const Gap& g) { return ((g.line + 1.0) * lineHeight) + g.height; });
    const double above = gap == m_gaps.begin() ? 0 : std::prev(gap)->height;
    const double most = gap == m_gaps.end() ? std::numeric_limits<std::uint32_t>::max() : gap->line;
    return static_cast<std::uint32_t>(std::clamp(std::floor((y - above) / lineHeight), 0.0, most));
  }
} // namespace luciole::editing
