#include "ui/controls/editor_picture.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

namespace luciole {
  std::optional<std::uint32_t> EditorPicture::Place::under() const {
    return first && last && *last - *first == size ? first : std::nullopt;
  }

  void EditorPicture::Place::follow(const incant::Moved& moved) {
    for (auto* const byte : {&first, &last, &line}) {
      if (*byte) {
        *byte = moved.of(**byte);
      }
    }
  }

  void EditorPicture::begin(const Frame& frame) {
    m_frame = frame;
    m_lines.clear();
    m_cells.clear();
    m_edits.clear();
  }

  void EditorPicture::add(const Line& line, const editing::RowCells& cells) {
    Drawn drawn{.line = line, .columns = cells.columns(), .plain = cells.plain(), .cells = m_cells.size()};
    if (!drawn.plain) {
      const double first = std::max(0.0, -m_frame.left / m_frame.cellWidth);
      const double last = std::max(0.0, (m_frame.width - m_frame.left) / m_frame.cellWidth);
      cells.addBetween(static_cast<std::uint32_t>(first), static_cast<std::uint32_t>(std::ceil(last)) + 1, m_cells);
    }
    drawn.cellsEnd = m_cells.size();
    m_lines.push_back(drawn);
  }

  void EditorPicture::addUnknown(double top) { m_lines.push_back({.line = {.top = top}, .known = false}); }

  void EditorPicture::clear() {
    m_lines = {};
    m_cells = {};
    m_edits = {};
  }

  void EditorPicture::follow(const incant::Moved& moved) {
    std::erase_if(m_held, [&](const std::weak_ptr<Place>& held) {
      const auto place = held.lock();
      if (place) {
        place->follow(moved);
      }
      return !place;
    });
    if (!m_lines.empty() && m_edits.size() <= kMostEdits) {
      m_edits.push_back(m_edits.size() < kMostEdits ? moved : incant::Moved());
    }
  }

  editing::RowCell EditorPicture::cellAt(const Drawn& drawn, double column) const {
    if (drawn.plain) {
      const auto at = static_cast<std::uint32_t>(std::max(0.0, column));
      return {.byte = at, .end = at + 1, .column = at, .cells = 1};
    }
    const auto first = m_cells.begin() + static_cast<std::ptrdiff_t>(drawn.cells);
    const auto last = m_cells.begin() + static_cast<std::ptrdiff_t>(drawn.cellsEnd);
    const auto after = std::upper_bound(first, last, column, [](double at, const editing::RowCell& cell) {
      return at < static_cast<double>(cell.column);
    });
    return *(after == first ? first : std::prev(after));
  }

  EditorPicture::Held EditorPicture::at(float x, float y) {
    if (m_lines.empty()) {
      return nullptr;
    }
    const double height = y * m_frame.scale;
    const auto below = std::ranges::upper_bound(m_lines, height, {}, [](const Drawn& drawn) { return drawn.line.top; });
    const auto& drawn = below == m_lines.begin() ? m_lines.front() : *std::prev(below);
    if (!drawn.known) {
      return nullptr;
    }
    const auto& line = drawn.line;
    const double column = ((x * m_frame.scale) - m_frame.left) / m_frame.cellWidth;
    Place place{
        .first = line.position + line.bytes,
        .last = {},
        .line = line.position,
        .past = column - drawn.columns,
        .inside = ((x * m_frame.scale) - m_frame.gutter) / m_frame.cellWidth,
        .level = height >= line.top && height < line.top + m_frame.cellHeight,
        .closed = line.closed,
    };
    if (column < drawn.columns && (drawn.plain || drawn.cells < drawn.cellsEnd)) {
      auto cell = cellAt(drawn, column);
      place.after = column - cell.column >= cell.cells / 2.0;
      const auto composedEnd = line.composedAt + line.composed;
      if (cell.end > line.composedAt && cell.byte < composedEnd) {
        return nullptr; // it goes with the press
      }
      const auto by = cell.byte >= composedEnd ? line.composed : 0;
      place.first = line.position + cell.byte - by;
      place.size = cell.end - cell.byte - 1;
    }
    place.last = *place.first + place.size;
    for (const auto& moved : m_edits) {
      place.follow(moved);
    }
    return hold(place);
  }

  EditorPicture::Held EditorPicture::hold(std::uint32_t position, bool after) {
    const auto at = after ? position - 1 : position;
    return hold(Place{.first = at, .last = at, .line = {}, .after = after});
  }

  EditorPicture::Held EditorPicture::hold(Place place) {
    auto held = std::make_shared<Place>(place);
    std::erase_if(m_held, [](const std::weak_ptr<Place>& other) { return other.expired(); });
    m_held.push_back(held);
    return held;
  }
} // namespace luciole
