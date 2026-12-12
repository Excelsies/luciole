#include "ui/controls/text_tile_selection.h"

#include "formats/text_lines.h"

#include <algorithm>
#include <limits>
#include <tuple>
#include <vector>

namespace luciole {
  namespace {
    using formats::BlockKind;
    using formats::StyledDocument;

    struct LineRef {
      std::size_t block = 0;
      std::size_t line = 0;
    };

    // Every line of the document in order, table cells included.
    std::vector<LineRef> linesOf(const StyledDocument& document) {
      std::vector<LineRef> out;
      for (std::size_t block = 0; block < document.blocks.size(); ++block) {
        for (std::size_t line = 0; line < document.blocks[block].lines.size(); ++line) {
          out.push_back({.block = block, .line = line});
        }
      }
      return out;
    }

    std::size_t indexOf(const std::vector<LineRef>& lines, const TextPosition& at) {
      const auto found = std::ranges::lower_bound(lines, std::pair(at.block, at.line), {}, [](const LineRef& ref) {
        return std::pair(ref.block, ref.line);
      });
      return found != lines.end() && found->block == at.block && found->line == at.line
          ? static_cast<std::size_t>(found - lines.begin())
          : lines.size();
    }

    std::string textOf(const StyledDocument& document, const LineRef& ref) {
      return formats::joinedText(document.blocks[ref.block].lines[ref.line]);
    }

    std::size_t columnsOf(const StyledDocument& document, const LineRef& ref) {
      return formats::tokenize::codePoints(textOf(document, ref), std::numeric_limits<std::size_t>::max());
    }

    TextPosition at(const LineRef& ref, std::size_t column) {
      return {.block = ref.block, .line = ref.line, .column = column};
    }

    // What follows a line in the copied text: a tab between cells, a line break after a row, a line, or a block, and
    // nothing after a segment of a long line.
    std::string_view separatorAfter(const StyledDocument& document, const LineRef& ref) {
      const auto& block = document.blocks[ref.block];
      if (block.kind == BlockKind::Table && block.columns > 0) {
        return (ref.line + 1) % block.columns == 0 ? "\n" : "\t";
      }
      return block.lines[ref.line].joinsNext ? "" : "\n";
    }

    auto order(const TextPosition& p) { return std::tuple(p.block, p.line, p.column); }
  } // namespace

  void TextTileSelection::press(const TextPosition& position) {
    m_anchor = position;
    m_caret = position;
    m_goal.reset();
  }

  void TextTileSelection::drag(const TextPosition& position) {
    if (!m_anchor) {
      m_anchor = position;
    }
    m_caret = position;
    m_goal.reset();
  }

  void TextTileSelection::clear() {
    m_anchor.reset();
    m_caret.reset();
    m_goal.reset();
  }

  void TextTileSelection::selectAll(const StyledDocument& document) {
    const auto lines = linesOf(document);
    if (lines.empty()) {
      clear();
      return;
    }
    m_anchor = at(lines.front(), 0);
    m_caret = at(lines.back(), columnsOf(document, lines.back()));
    m_goal.reset();
  }

  void TextTileSelection::extend(Move move, const StyledDocument& document) {
    const auto lines = linesOf(document);
    if (lines.empty()) {
      clear();
      return;
    }
    if (!m_caret) {
      m_caret = at(lines.front(), 0);
    }
    if (!m_anchor) {
      m_anchor = m_caret;
    }
    const auto index = indexOf(lines, *m_caret);
    if (index == lines.size()) {
      clear(); // the position belongs to a document that is gone
      return;
    }
    const auto length = columnsOf(document, lines[index]);
    const auto column = std::min(m_caret->column, length);
    const bool vertical = move == Move::Up || move == Move::Down;
    const auto goal = vertical ? m_goal.value_or(column) : column;
    m_goal.reset();
    switch (move) {
    case Move::Left:
      m_caret = column > 0 ? at(lines[index], column - 1)
          : index > 0      ? at(lines[index - 1], columnsOf(document, lines[index - 1]))
                           : at(lines[index], 0);
      break;
    case Move::Right:
      m_caret = column < length      ? at(lines[index], column + 1)
          : index + 1 < lines.size() ? at(lines[index + 1], 0)
                                     : at(lines[index], length);
      break;
    case Move::LineStart:
      m_caret = at(lines[index], 0);
      break;
    case Move::LineEnd:
      m_caret = at(lines[index], length);
      break;
    case Move::Up:
      m_caret =
          index > 0 ? at(lines[index - 1], std::min(goal, columnsOf(document, lines[index - 1]))) : at(lines[index], 0);
      m_goal = goal;
      break;
    case Move::Down:
      m_caret = index + 1 < lines.size() ? at(lines[index + 1], std::min(goal, columnsOf(document, lines[index + 1])))
                                         : at(lines[index], length);
      m_goal = goal;
      break;
    }
  }

  std::optional<std::pair<TextPosition, TextPosition>> TextTileSelection::range() const {
    if (empty()) {
      return std::nullopt;
    }
    return order(*m_caret) < order(*m_anchor) ? std::pair(*m_caret, *m_anchor) : std::pair(*m_anchor, *m_caret);
  }

  std::string TextTileSelection::text(const StyledDocument& document) const {
    const auto selected = range();
    if (!selected) {
      return {};
    }
    const auto lines = linesOf(document);
    const auto first = indexOf(lines, selected->first);
    const auto last = indexOf(lines, selected->second);
    if (first == lines.size() || last == lines.size()) {
      return {};
    }
    std::string out;
    for (std::size_t index = first; index <= last; ++index) {
      const auto& ref = lines[index];
      const auto line = textOf(document, ref);
      const bool cell = document.blocks[ref.block].kind == BlockKind::Table;
      const auto from = cell || index != first ? 0 : selected->first.column;
      const auto to = cell || index != last ? std::numeric_limits<std::size_t>::max() : selected->second.column;
      const auto begin = formats::tokenize::prefixBytes(line, from);
      const auto end = formats::tokenize::prefixBytes(line, to);
      out += std::string_view(line).substr(begin, end - begin);
      if (index != last) {
        out += separatorAfter(document, ref);
      }
    }
    return out;
  }

  std::string documentText(const StyledDocument& document) {
    TextTileSelection all;
    all.selectAll(document);
    return all.text(document);
  }
} // namespace luciole
