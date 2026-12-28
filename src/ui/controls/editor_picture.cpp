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
    m_rows.clear();
    m_cells.clear();
    m_edits.clear();
  }

  void EditorPicture::add(const Row& row, const editing::RowCells& cells) {
    Drawn drawn{.row = row, .columns = cells.columns(), .plain = cells.plain(), .cells = m_cells.size()};
    if (!drawn.plain) {
      const double left = m_frame.left - row.shift;
      const double first = std::max(0.0, -left / m_frame.cellWidth);
      const double last = std::max(0.0, (m_frame.width - left) / m_frame.cellWidth);
      cells.addBetween(static_cast<std::uint32_t>(first), static_cast<std::uint32_t>(std::ceil(last)) + 1, m_cells);
    }
    drawn.cellsEnd = m_cells.size();
    m_rows.push_back(drawn);
  }

  void EditorPicture::addUnknown(double top) { m_rows.push_back({.row = {.top = top}, .known = false}); }

  void EditorPicture::clear() {
    m_rows = {};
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
    if (!m_rows.empty() && m_edits.size() <= kMostEdits) {
      m_edits.push_back(m_edits.size() < kMostEdits ? moved : incant::Moved());
    }
  }

  editing::RowCell EditorPicture::cellAt(const Drawn& drawn, double column) const {
    if (drawn.plain) {
      const auto indent = drawn.columns - drawn.row.bytes - drawn.row.composed;
      const auto at = static_cast<std::uint32_t>(std::max(0.0, column - indent));
      return {.byte = at, .end = at + 1, .column = indent + at, .cells = 1};
    }
    const auto first = m_cells.begin() + static_cast<std::ptrdiff_t>(drawn.cells);
    const auto last = m_cells.begin() + static_cast<std::ptrdiff_t>(drawn.cellsEnd);
    const auto after = std::upper_bound(first, last, column, [](double at, const editing::RowCell& cell) {
      return at < static_cast<double>(cell.column);
    });
    return *(after == first ? first : std::prev(after));
  }

  EditorPicture::Held EditorPicture::at(float x, float y) {
    if (m_rows.empty()) {
      return nullptr;
    }
    const double height = y * m_frame.scale;
    const auto below = std::ranges::upper_bound(m_rows, height, {}, [](const Drawn& drawn) { return drawn.row.top; });
    const auto& drawn = below == m_rows.begin() ? m_rows.front() : *std::prev(below);
    if (!drawn.known) {
      return nullptr;
    }
    const auto& row = drawn.row;
    const double column = ((x * m_frame.scale) - m_frame.left + row.shift) / m_frame.cellWidth;
    Place place{
        .first = row.position + row.bytes,
        .last = {},
        .line = row.line,
        .past = column - drawn.columns,
        .inside = ((x * m_frame.scale) - m_frame.gutter) / m_frame.cellWidth,
        .level = height >= row.top && height < row.top + m_frame.cellHeight,
        .starts = row.starts,
        .closed = row.closed,
    };
    const bool beyond = row.goesOn && column >= drawn.columns;
    if ((column < drawn.columns || beyond) && (drawn.plain || drawn.cells < drawn.cellsEnd)) {
      auto cell = cellAt(drawn, beyond ? drawn.columns - 0.5 : column);
      place.after = !beyond && column - cell.column >= cell.cells / 2.0;
      const auto composedEnd = row.composedAt + row.composed;
      if (cell.end > row.composedAt && cell.byte < composedEnd) {
        return nullptr; // it goes with the press
      }
      const auto by = cell.byte >= composedEnd ? row.composed : 0;
      place.first = row.position + cell.byte - by;
      place.size = cell.end - cell.byte - 1;
      place.beyond = beyond;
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
