#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Where each character of a line stands in a grid of equally wide cells. A character is a cluster as text_motion.h
// describes it. Wide characters (East Asian wide and full width, pictures, flags) take two cells, a tab goes on to
// the next stop, and everything else takes one. Characters go left to right in the order they are stored.
namespace luciole::editing {
  inline constexpr std::uint32_t kTabCells = 4;

  // What stands in for a character that would show as nothing: a control character, or a mark that only changes the
  // direction or the joining of its neighbors. Empty for a character that shows as itself.
  std::string standInFor(std::string_view cluster);

  struct RowCell {
    std::uint32_t byte = 0;
    std::uint32_t end = 0; // byte after the cluster
    std::uint32_t column = 0;
    std::uint32_t cells = 1;
    bool operator==(const RowCell&) const = default;
  };

  class RowCells {
  public:
    RowCells() = default;
    // `text` is valid UTF-8 of one line, below 4 GB, without its line ending.
    explicit RowCells(std::string_view text);

    std::uint32_t columns() const noexcept { return m_columns; }
    // Every byte is a character of one cell, so measuring the text again costs next to nothing.
    bool plain() const noexcept { return m_plain; }
    // The column of the character `byte` lies in, and of the text's end for a byte at or past it.
    std::uint32_t columnAt(std::size_t byte) const;
    // The byte at the character edge nearest to `column`, which may lie between two cells.
    std::uint32_t byteNear(double column) const;
    // The start of the character that covers `column`; the text's end past the last one.
    std::uint32_t byteUnder(double column) const;
    // The characters that touch the columns [first, last), in order.
    std::vector<RowCell> between(std::uint32_t first, std::uint32_t last) const;
    // The same, put at the end of `out`.
    void addBetween(std::uint32_t first, std::uint32_t last, std::vector<RowCell>& out) const;

  private:
    RowCell cellAt(std::size_t index) const;
    std::size_t count() const noexcept { return m_plain ? m_columns : m_cells.size(); }
    // Index of the character that covers the column; count() past the end.
    std::size_t indexAt(double column) const;

    bool m_plain = true; // every byte is a character of one cell, and m_cells is empty
    std::uint32_t m_columns = 0;
    std::uint32_t m_bytes = 0;
    std::vector<RowCell> m_cells;
  };

  // The word, the blanks or the punctuation around `byte` in one line, as [first, second); for a drag after a double
  // click. At the text's end it is the run before it.
  std::pair<std::size_t, std::size_t> runAround(std::string_view text, std::size_t byte);
} // namespace luciole::editing
