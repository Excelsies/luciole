#include "editing/row_cells.h"

#include "editing/text_motion.h"
#include "editing/unseen.h"

#include <algorithm>
#include <cmath>
#include <glib.h>
#include <utility>

namespace luciole::editing {
  namespace {
    constexpr gunichar kPictureSelector = 0xFE0F;
    constexpr std::string_view kJoiner = "\xE2\x80\x8D";

    bool flagHalf(gunichar c) { return c >= 0x1F1E6 && c <= 0x1F1FF; }

    gunichar first(std::string_view text) { return g_utf8_get_char(text.data()); }

    // Whether `c` belongs to the character before it: a combining mark of any script, the vowel or the end of a Hangul
    // syllable in parts, or what keeps two letters from joining.
    bool marks(gunichar c) {
      const auto type = g_unichar_type(c);
      return type == G_UNICODE_NON_SPACING_MARK
          || type == G_UNICODE_ENCLOSING_MARK
          || c == 0x200C
          || (c >= 0x1160 && c <= 0x11FF)
          || (c >= 0xD7B0 && c <= 0xD7FF);
    }

    // Where the first blank is that a joiner has put to what is before it; the end of `cluster` when there is none.
    std::size_t joinedBlank(std::string_view cluster) {
      const auto joiner = cluster.find(kJoiner);
      return joiner == std::string_view::npos ? cluster.size()
                                              : std::min(cluster.find_first_of(" \t", joiner), cluster.size());
    }

    // The end of the character that starts at `at`.
    std::size_t characterEnd(std::string_view text, std::size_t at) {
      auto end = std::max({clusterEnd(text, at), flagEnd(text, at), at + 1});
      // Each pass takes a mark and what goes on from it.
      while (end < text.size() && static_cast<unsigned char>(text[end]) >= 0x80U && marks(first(text.substr(end)))) {
        end = std::max(clusterEnd(text, end), end + 1);
      }
      return at + joinedBlank(text.substr(at, end - at));
    }

    // Letters that a joiner puts together still stand side by side.
    bool joinsLetters(std::string_view cluster) {
      const auto at = cluster.find(kJoiner);
      const auto next = at + kJoiner.size();
      return at != std::string_view::npos && next < cluster.size() && g_unichar_isalnum(first(cluster.substr(next)));
    }

    std::uint32_t cellsOf(std::string_view cluster) {
      if (static_cast<unsigned char>(cluster.front()) < 0x80U && cluster.size() == 1) {
        return 1;
      }
      const auto c = first(cluster);
      if (g_unichar_iswide(c) != FALSE || flagHalf(c) || joinsLetters(cluster)) {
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

  RowCells::RowCells(std::string_view text, std::uint32_t tab) : m_bytes(static_cast<std::uint32_t>(text.size())) {
    m_plain = std::ranges::none_of(text, [](char c) { return static_cast<unsigned char>(c) >= 0x80U || c == '\t'; });
    if (m_plain) {
      m_columns = m_bytes;
      return;
    }
    m_cells.reserve(text.size());
    // Each pass takes at least one byte.
    for (std::size_t at = 0; at < text.size();) {
      const auto end = characterEnd(text, at);
      const auto cluster = text.substr(at, end - at);
      const auto cells = cluster.front() == '\t' ? tab - (m_columns % tab) : cellsOf(cluster);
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

  RowCells::RowCells(std::string_view text, std::string_view characters, std::uint32_t indent, std::uint32_t most)
      : m_plain(characters.empty()), m_indent(indent), m_columns(indent) {
    if (m_plain) {
      m_bytes = static_cast<std::uint32_t>(text.size());
      m_columns += m_bytes;
      return;
    }
    m_cells.reserve(characters.size() / 2);
    auto needed = indent;
    for (std::size_t i = 1; i < characters.size(); i += 2) {
      needed += static_cast<unsigned char>(characters[i]);
    }
    for (std::size_t i = 0; i + 1 < characters.size() && m_bytes < text.size(); i += 2) {
      const auto bytes = static_cast<std::uint32_t>(static_cast<unsigned char>(characters[i]));
      const auto cells = static_cast<std::uint32_t>(static_cast<unsigned char>(characters[i + 1]));
      const auto alone = static_cast<std::uint32_t>(needed < most ? joinedBlank(text.substr(m_bytes, bytes)) : bytes);
      put(alone, cells);
      if (alone < bytes) {
        put(bytes - alone, 1);
        ++needed;
      }
    }
  }

  void RowCells::put(std::uint32_t bytes, std::uint32_t cells) {
    m_cells.push_back({.byte = m_bytes, .end = m_bytes + bytes, .column = m_columns, .cells = cells});
    m_bytes += bytes;
    m_columns += cells;
  }

  RowCells RowCells::with(std::size_t byte, std::string_view more) const {
    const RowCells added(more);
    RowCells out;
    out.m_indent = m_indent;
    out.m_columns = m_indent;
    out.m_plain = m_plain && added.m_plain;
    if (out.m_plain) {
      out.m_bytes = m_bytes + added.m_bytes;
      out.m_columns += out.m_bytes;
      return out;
    }
    out.m_cells.reserve(count() + added.count());
    const auto putAll = [&out](const RowCells& from, std::size_t first, std::size_t last) {
      for (auto i = first; i < last; ++i) {
        const auto cell = from.cellAt(i);
        out.put(cell.end - cell.byte, cell.cells);
      }
    };
    std::size_t before = 0;
    while (before < count() && cellAt(before).byte < byte) {
      ++before;
    }
    putAll(*this, 0, before);
    putAll(added, 0, added.count());
    putAll(*this, before, count());
    return out;
  }

  RowCell RowCells::cellAt(std::size_t index) const {
    const auto at = static_cast<std::uint32_t>(index);
    return m_plain ? RowCell{.byte = at, .end = at + 1, .column = m_indent + at, .cells = 1} : m_cells[index];
  }

  std::size_t RowCells::indexAt(double column) const {
    if (!(column >= m_indent)) {
      return 0;
    }
    if (column >= m_columns) {
      return count();
    }
    if (m_plain) {
      return static_cast<std::size_t>(column) - m_indent;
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
      return m_indent + static_cast<std::uint32_t>(byte);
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
    if (column - cell.column < cell.cells / 2.0) {
      return cell.byte;
    }
    // Those without a cell of their own belong to the character before them.
    auto next = index + 1;
    while (next < count() && cellAt(next).cells == 0) {
      ++next;
    }
    return next < count() ? cellAt(next).byte : m_bytes;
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
    auto index = indexAt(first);
    while (index > 0 && cellAt(index - 1).cells == 0) {
      --index;
    }
    for (; index < count(); ++index) {
      const auto cell = cellAt(index);
      if (cell.column >= last && cell.cells > 0) {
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
