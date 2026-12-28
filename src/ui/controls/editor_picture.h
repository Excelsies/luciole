#pragma once

#include "editing/row_cells.h"
#include "incant/moved.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace luciole {
  // The rows an editor drew last, and what a pointer over them means. While an answer is on its way, or is here and
  // not drawn yet, the text is another one than what the user sees and points at. So a place is taken from the picture,
  // and goes along with each edit answered since it was drawn and from then on. A place whose text an edit took away,
  // or of which it is not known where it went, is lost and stays so: it never becomes another one.
  //
  // The picture is no copy of the text: for a row of plain characters it holds its place and its length, and for any
  // other the characters in view as well. Main thread only.
  class EditorPicture {
  public:
    // Edits a place is followed through between two pictures; it is lost with more.
    static constexpr std::size_t kMostEdits = 64;

    // How the text was drawn, in device pixels.
    struct Frame {
      double left = 0;   // of the first column
      double top = 0;    // how far the text is scrolled down
      double gutter = 0; // the width of the line numbers
      double scale = 1;
      int cellWidth = 1;
      int cellHeight = 1;
      double width = 0;         // of the view
      std::uint32_t layout = 0; // the rows are of
      std::uint64_t edits = 0;  // of the text, before it
      bool operator==(const Frame&) const = default;
    };
    struct Row {
      double top = 0;
      std::uint32_t position = 0;
      std::uint32_t bytes = 0;
      std::uint32_t line = 0; // the position its line starts at
      bool starts = true;     // the line does, in this row
      bool goesOn = false;    // the line does, in the next row
      bool closed = false;    // it ends in this row, and a fold hides the lines after it
      // Text of an input method that is drawn in it and is not in the text yet.
      std::uint32_t composedAt = 0;
      std::uint32_t composed = 0;
      double shift = 0; // device pixels it is drawn further to the left for that text
    };

    // A character, or the end of a row, that something points at. The end of a row its line goes on after is before its
    // last character, where the End key goes, as the place behind that one is the start of the next row.
    struct Place {
      // Its first and its last byte, and the first of its line. Each is gone when it is lost.
      std::optional<std::uint32_t> first;
      std::optional<std::uint32_t> last;
      std::optional<std::uint32_t> line;
      std::uint32_t size = 0; // from the first byte to the last
      bool after = false;     // nearer to its end than to its start
      // Where in the picture it was.
      double past = 0;     // columns past the end of the row; negative inside it
      double inside = 0;   // columns past the line numbers; negative over them
      bool level = false;  // at the height of the row, and not in the room under it or past the text
      bool starts = false; // of the row
      bool closed = false;
      bool beyond = false; // past the end of a row that goes on

      // The place of the character, and of the edge of it that is nearest. None when it is lost.
      std::optional<std::uint32_t> under() const;
      std::optional<std::uint32_t> near() const { return after && under() ? std::optional(*last + 1) : under(); }
      // The place after its character, which a selection that ends past such a row takes too.
      std::optional<std::uint32_t> through() const {
        return beyond && under() ? std::optional(*last + 1) : std::nullopt;
      }
      void follow(const incant::Moved& moved);
    };
    using Held = std::shared_ptr<const Place>;

    // A new picture is drawn: begin(), and every row in view from the top. `cells` are those of the row as drawn.
    void begin(const Frame& frame);
    void add(const Row& row, const editing::RowCells& cells);
    // One whose text is not known yet and is not drawn.
    void addUnknown(double top);
    const Frame& frame() const noexcept { return m_frame; }
    // It shows the text as the last edit answered left it.
    bool current() const noexcept { return !m_rows.empty() && m_edits.empty(); }
    // Nothing is drawn any more. Places held already still go along with the edits.
    void clear();

    // An edit was answered.
    void follow(const incant::Moved& moved);

    // What is at a point, in logical pixels: of the row nearest to it, and in that of the character nearest to it.
    // None without a picture, and where no text is drawn yet. The place goes along with edits as long as it is held.
    Held at(float x, float y);
    // The same for a place in the text as it is now, and for an edge of it: before the byte there, or after the one
    // before it.
    Held hold(Place place);
    Held hold(std::uint32_t position, bool after);

  private:
    struct Drawn {
      Row row;
      std::uint32_t columns = 0;
      bool known = true;
      bool plain = true;
      std::size_t cells = 0; // the first of its own in m_cells
      std::size_t cellsEnd = 0;
    };
    editing::RowCell cellAt(const Drawn& drawn, double column) const;

    Frame m_frame;
    std::vector<Drawn> m_rows;
    std::vector<editing::RowCell> m_cells;
    std::vector<incant::Moved> m_edits; // answered since the picture was drawn
    std::vector<std::weak_ptr<Place>> m_held;
  };
} // namespace luciole
