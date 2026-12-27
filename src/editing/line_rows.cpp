#include "editing/line_rows.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <utility>

namespace luciole::editing {
  void LineRows::setGaps(std::vector<Gap> gaps) {
    std::erase_if(gaps, [](const Gap& gap) { return !(gap.height > 0) || !std::isfinite(gap.height); });
    std::ranges::stable_sort(gaps, {}, &Gap::line);
    m_given = std::move(gaps);
    place();
  }

  void LineRows::setHidden(std::vector<Range> lines) {
    std::ranges::sort(lines, {}, &Range::first);
    m_hidden.clear();
    for (auto range : lines) {
      range.first = std::max(range.first, 1U);
      if (range.last < range.first) {
        continue;
      }
      if (!m_hidden.empty() && range.first <= m_hidden.back().lines.last + 1) {
        m_hidden.back().lines.last = std::max(m_hidden.back().lines.last, range.last);
        continue;
      }
      std::uint32_t before = 0;
      if (!m_hidden.empty()) {
        const auto& above = m_hidden.back();
        before = above.before + above.lines.last - above.lines.first + 1;
      }
      m_hidden.push_back({.lines = range, .before = before});
    }
    place();
  }

  void LineRows::place() {
    m_gaps.clear();
    double sum = 0;
    for (const auto& gap : m_given) {
      if (hidden(gap.line)) {
        continue;
      }
      sum += gap.height;
      const auto row = rowOf(gap.line);
      if (!m_gaps.empty() && m_gaps.back().row == row) {
        m_gaps.back().height = sum;
      } else {
        m_gaps.push_back({.row = row, .height = sum});
      }
    }
  }

  std::vector<LineRows::Hidden>::const_iterator LineRows::after(std::uint32_t line) const {
    return std::ranges::upper_bound(m_hidden, line, {}, [](const Hidden& range) { return range.lines.first; });
  }

  bool LineRows::hidden(std::uint32_t line) const { return shownAt(line) != line; }

  std::uint32_t LineRows::shownAt(std::uint32_t line) const {
    const auto next = after(line);
    if (next == m_hidden.begin() || std::prev(next)->lines.last < line) {
      return line;
    }
    return std::prev(next)->lines.first - 1;
  }

  std::uint32_t LineRows::rowOf(std::uint32_t line) const {
    const auto next = after(line);
    if (next == m_hidden.begin()) {
      return line;
    }
    const auto& range = *std::prev(next);
    return line - range.before - (std::min(line, range.lines.last + 1) - range.lines.first);
  }

  std::uint32_t LineRows::lineOf(double row) const {
    // The first range with more shown lines above it than that.
    const auto next = std::ranges::upper_bound(m_hidden, row, {}, [](const Hidden& range) {
      return static_cast<double>(range.lines.first - range.before);
    });
    double line = row;
    if (next != m_hidden.begin()) {
      const auto& range = *std::prev(next);
      line += static_cast<double>(range.before) + range.lines.last - range.lines.first + 1;
    }
    return static_cast<std::uint32_t>(std::clamp<double>(line, 0, std::numeric_limits<std::uint32_t>::max()));
  }

  std::uint32_t LineRows::step(std::uint32_t line, std::int64_t by) const {
    return lineOf(std::max(0.0, static_cast<double>(rowOf(shownAt(line))) + static_cast<double>(by)));
  }

  double LineRows::top(std::uint32_t line, double lineHeight) const {
    const auto row = rowOf(line);
    const auto next = std::ranges::lower_bound(m_gaps, row, {}, &Placed::row);
    return (row * lineHeight) + (next == m_gaps.begin() ? 0 : std::prev(next)->height);
  }

  std::uint32_t LineRows::lineAt(double y, double lineHeight) const {
    if (!(y > 0) || !(lineHeight > 0)) {
      return 0;
    }
    // The first gap that ends below y: the line is the one over it, or one before that.
    const auto gap = std::ranges::upper_bound(m_gaps, y, {}, [&](const Placed& g) {
      return ((g.row + 1.0) * lineHeight) + g.height;
    });
    const double above = gap == m_gaps.begin() ? 0 : std::prev(gap)->height;
    const double most = gap == m_gaps.end() ? std::numeric_limits<std::uint32_t>::max() : gap->row;
    return lineOf(std::clamp(std::floor((y - above) / lineHeight), 0.0, most));
  }
} // namespace luciole::editing
