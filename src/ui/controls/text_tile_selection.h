#pragma once

#include "formats/styled_text.h"
#include "imaging/text_tile_renderer.h"

#include <optional>
#include <string>
#include <utility>

// What is selected in a text document: an anchor and a caret as positions in the document's own blocks, lines and
// columns, so a selection survives a new width, a new text size and new colors. Columns count code points; a position
// is the place before the character at its column. No widget, no clock: the keys and the pointer of a view call it.
namespace luciole {
  class TextTileSelection {
  public:
    enum class Move : std::uint8_t { Left, Right, Up, Down, LineStart, LineEnd };

    // A press: the selection is empty at the position, and the caret is there for the keys.
    void press(const TextPosition& position);
    // A drag: the caret moves, the anchor stays.
    void drag(const TextPosition& position);
    // The caret moves, the anchor stays (the anchor starts at the document's top if nothing was pressed). Left and
    // Right go by a column and over the line breaks; Up and Down by a line of the document, keeping the column they
    // started at as far as the line reaches; on the first line Up goes to its start and on the last Down to its end.
    void extend(Move move, const formats::StyledDocument& document);
    void selectAll(const formats::StyledDocument& document);
    void clear();

    // The end of the selection the keys move; none before a press or a select-all.
    const std::optional<TextPosition>& caret() const { return m_caret; }
    bool empty() const { return !m_anchor || !m_caret || *m_anchor == *m_caret; }
    // The selected range in document order, its end not included; none when empty.
    std::optional<std::pair<TextPosition, TextPosition>> range() const;

    // What the selected text is when copied: lines joined with a line break, the cells of a table row with a tab and
    // its rows with a line break, the segments of one long line with nothing. Table cells are taken whole from the
    // first to the last. Empty for an empty selection.
    std::string text(const formats::StyledDocument& document) const;

  private:
    std::optional<TextPosition> m_anchor;
    std::optional<TextPosition> m_caret;
    std::optional<std::size_t> m_goal; // the column Up and Down try to keep
  };

  // The whole text of a document as copied.
  std::string documentText(const formats::StyledDocument& document);
} // namespace luciole
