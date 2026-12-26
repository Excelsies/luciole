#include "editing/row_cells.h"

#include "editing/text_motion.h"

#include <algorithm>
#include <cmath>
#include <glib.h>
#include <utility>

namespace luciole::editing {
  namespace {
    constexpr gunichar kPictureSelector = 0xFE0F;

    bool flagHalf(gunichar c) { return c >= 0x1F1E6 && c <= 0x1F1FF; }

    gunichar first(std::string_view text) { return g_utf8_get_char(text.data()); }

    std::uint32_t cellsOf(std::string_view cluster) {
      if (static_cast<unsigned char>(cluster.front()) < 0x80U && cluster.size() == 1) {
        return 1;
      }
      const auto c = first(cluster);
      if (g_unichar_iswide(c) != FALSE || flagHalf(c)) {
        return 2;
      }
      const auto* const last = g_utf8_find_prev_char(cluster.data(), cluster.data() + cluster.size());
      return last != nullptr && g_utf8_get_char(last) == kPictureSelector ? 2 : 1;
    }

    enum class Class : std::uint8_t { Blank, Word, Mark };

    Class classOf(char c) {
      const auto byte = static_cast<unsigned char>(c);
      if (c == ' ' || c == '\t') {
        return Class::Blank;
      }
      return byte >= 0x80U || c == '_' || g_ascii_isalnum(c) ? Class::Word : Class::Mark;
    }
  } // namespace

  std::string standInFor(std::string_view cluster) {
    if (cluster.empty()) {
      return {};
    }
    const auto c = first(cluster);
    if (c < 0x20 || c == 0x7F) {
      // The pictures of the control characters.
      std::string out(6, '\0');
      out.resize(static_cast<std::size_t>(g_unichar_to_utf8(c == 0x7F ? 0x2421 : 0x2400 + c, out.data())));
      return out;
    }
    const auto type = g_unichar_type(c);
    const bool unseen = type == G_UNICODE_CONTROL
        || type == G_UNICODE_FORMAT
        || type == G_UNICODE_LINE_SEPARATOR
        || type == G_UNICODE_PARAGRAPH_SEPARATOR;
    return unseen ? "\xEF\xBF\xBD" : std::string(); // U+FFFD
  }

  RowCells::RowCells(std::string_view text) : m_bytes(static_cast<std::uint32_t>(text.size())) {
    m_plain = std::ranges::none_of(text, [](char c) { return static_cast<unsigned char>(c) >= 0x80U || c == '\t'; });
    if (m_plain) {
      m_columns = m_bytes;
      return;
    }
    m_cells.reserve(text.size());
    // Each pass takes a cluster of at least one byte.
    for (std::size_t at = 0; at < text.size();) {
      const auto end = std::max(clusterEnd(text, at), at + 1);
      const auto cluster = text.substr(at, end - at);
      const auto cells = cluster.front() == '\t' ? kTabCells - (m_columns % kTabCells) : cellsOf(cluster);
      m_cells.push_back({
          .byte = static_cast<std::uint32_t>(at),
          .end = static_cast<std::uint32_t>(end),
          .column = m_columns,
          .cells = cells,
      });
      m_columns += cells;
      at = end;
    }
  }

  RowCell RowCells::cellAt(std::size_t index) const {
    const auto at = static_cast<std::uint32_t>(index);
    return m_plain ? RowCell{.byte = at, .end = at + 1, .column = at, .cells = 1} : m_cells[index];
  }

  std::size_t RowCells::indexAt(double column) const {
    if (!(column >= 0)) {
      return 0;
    }
    if (column >= m_columns) {
      return count();
    }
    if (m_plain) {
      return static_cast<std::size_t>(column);
    }
    const auto after = std::ranges::upper_bound(m_cells, column, {}, [](const RowCell& cell) {
      return static_cast<double>(cell.column);
    });
    return static_cast<std::size_t>(after - m_cells.begin()) - 1;
  }

  std::uint32_t RowCells::columnAt(std::size_t byte) const {
    if (byte >= m_bytes) {
      return m_columns;
    }
    if (m_plain) {
      return static_cast<std::uint32_t>(byte);
    }
    const auto after = std::ranges::upper_bound(m_cells, byte, {}, &RowCell::byte);
    return std::prev(after)->column;
  }

  std::uint32_t RowCells::byteNear(double column) const {
    const auto index = indexAt(column);
    if (index >= count()) {
      return m_bytes;
    }
    const auto cell = cellAt(index);
    return column - cell.column < cell.cells / 2.0 ? cell.byte : cell.end;
  }

  std::uint32_t RowCells::byteUnder(double column) const {
    const auto index = indexAt(column);
    return index >= count() ? m_bytes : cellAt(index).byte;
  }

  std::vector<RowCell> RowCells::between(std::uint32_t first, std::uint32_t last) const {
    std::vector<RowCell> out;
    addBetween(first, last, out);
    return out;
  }

  void RowCells::addBetween(std::uint32_t first, std::uint32_t last, std::vector<RowCell>& out) const {
    for (auto index = indexAt(first); index < count(); ++index) {
      const auto cell = cellAt(index);
      if (cell.column >= last) {
        break;
      }
      out.push_back(cell);
    }
  }

  std::pair<std::size_t, std::size_t> runAround(std::string_view text, std::size_t byte) {
    if (text.empty()) {
      return {0, 0};
    }
    std::size_t begin = std::min(byte, text.size() - 1);
    const auto wanted = classOf(text[begin]);
    auto end = begin;
    while (end < text.size() && classOf(text[end]) == wanted) {
      ++end;
    }
    while (begin > 0 && classOf(text[begin - 1]) == wanted) {
      --begin;
    }
    return {begin, end};
  }
} // namespace luciole::editing
