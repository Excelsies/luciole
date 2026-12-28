#include "ui/controls/engine_editor_folds.h"
#include "ui/controls/engine_editor_view.h"
#include "ui/controls/glyph_batch_node.h"
#include "ui/palette.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <string_view>

namespace {
  namespace editing = luciole::editing;
  namespace incant = luciole::incant;

  constexpr double kCaretWidth = 1.25;
} // namespace

void EngineEditorView::readPalette() {
  m_lineColor = colorForRole(ColorRole::SurfaceContainer);
  m_caretColor = colorForRole(ColorRole::Primary);
  m_painter.readPalette(std::array{colorForRole(ColorRole::SurfaceContainerLow), m_lineColor});
}

void EngineEditorView::buildMeshes() {
  const auto range = rowsAt(m_shownTop);
  const bool drawn = m_painter.draw(kDrawBudget, m_dirty, [&] {
    buildText(range);
    buildGutter(range);
    addCarets();
  });
  if (!drawn) {
    return; // tried again with the next frame that is asked for
  }
  m_dirty = false;
  m_pointed = false;
  keepPicture(range);
  // A caret that is not in view does not blink.
  if (m_caretBatch->quads() == 0) {
    m_blinkTimer.stop();
  } else if (m_area->focused() && !m_blinkTimer.active() && m_blinks < kMostBlinks) {
    restartBlink();
  }
  if (m_painter.missing()) {
    needFrame();
  }
}

void EngineEditorView::keepPicture(RowRange range) {
  m_picture.begin({
      .left = gutter() + margin() - m_shownLeft,
      .top = m_shownTop,
      .gutter = static_cast<double>(gutter()),
      .scale = m_scale,
      .cellWidth = std::max(1, cellWidth()),
      .cellHeight = cellHeight(),
      .width = m_viewportWidth * m_scale,
      .layout = rows().layout,
      .edits = m_text.answeredEdits(),
  });
  std::optional<std::uint32_t> start; // of the line the last row is of
  for (auto number = range.first; number < range.last; number = nextShown(number)) {
    const auto index = indexOf(number);
    if (!index) {
      start.reset();
      m_picture.addUnknown(rowTop(number));
      continue;
    }
    const auto& row = rowAt(*index);
    if (!row.goneOn) {
      start = row.position;
    } else if (!start) {
      auto first = *index;
      while (first > 0 && rowAt(first).goneOn) {
        --first;
      }
      start = rowAt(first).position; // or of the part of it that is known
    }
    const auto ended = lineTo(number);
    const bool composed = m_composedRow == index;
    m_picture.add(
        {
            .top = rowTop(number),
            .position = row.position,
            .bytes = static_cast<std::uint32_t>(row.text.size()),
            .line = *start,
            .starts = !row.goneOn,
            .goesOn = row.goesOn,
            .closed = m_folds && ended && m_folds->closedAt(*ended) != nullptr,
            .composedAt = composed ? std::min(caretByte(), static_cast<std::uint32_t>(row.text.size())) : 0,
            .composed = composed ? static_cast<std::uint32_t>(m_composing.size()) : 0,
            .shift = composed ? m_composedShift : 0,
        },
        shownRow(*index).cells
    );
  }
}

luciole::RowPainter::Row EngineEditorView::shownRow(std::size_t index) const {
  const auto& row = rowAt(index);
  const auto next = row.goesOn && index + 1 < rows().rows.size() ? std::string_view(rowAt(index + 1).text) : "";
  if (m_composedRow == index) {
    return {
        .text = m_composedText,
        .cells = m_composedCells,
        .tokens = m_composedTokens,
        .cut = row.cut,
        .next = next,
    };
  }
  return {.text = row.text, .cells = cellsAt(index), .tokens = row.tokens, .cut = row.cut, .next = next};
}

void EngineEditorView::compose() {
  const auto index = caretIndex();
  if (m_composing.empty() || !index) {
    m_composedRow.reset();
    m_composedShift = 0;
    return;
  }
  const auto& row = rowAt(*index);
  const auto at = std::min<std::size_t>(caretByte(), row.text.size());
  const auto length = static_cast<std::uint32_t>(m_composing.size());
  m_composedText = row.text;
  m_composedText.insert(at, m_composing);
  m_composedCells = laidOut() ? cellsAt(*index).with(at, m_composing) : editing::RowCells(m_composedText, m_tab);
  m_composedTokens.clear();
  for (auto token : row.tokens) {
    if (token.start < at && token.end > at) {
      m_composedTokens.push_back({.start = token.start, .end = static_cast<std::uint32_t>(at), .kind = token.kind});
      token.start = static_cast<std::uint32_t>(at);
    }
    if (token.start >= at) {
      token.start += length;
      token.end += length;
    }
    m_composedTokens.push_back(token);
  }
  m_composedRow = index;
  // A broken line has no room for more, so its row alone gives way, as far as the caret needs it.
  const double caret = (m_composedCells.columnAt(at + m_composingCursor) + 1.0) * cellWidth();
  const double view = (m_viewportWidth * m_scale) - gutter() - (Style::scrollbarWidth * m_scale);
  const double room = std::max(view, leastWidth()) - (2.0 * margin());
  m_composedShift = laidOut() ? std::max(0.0, std::ceil(caret - room)) : 0;
}

double EngineEditorView::originOf(std::size_t index) const {
  return margin() - m_shownLeft - (m_composedRow == index ? m_composedShift : 0);
}

void EngineEditorView::buildText(RowRange range) {
  m_painter.begin(*m_textBatch);
  const double width = m_viewportWidth * m_scale;
  const auto caret = rows().caretRow;
  const bool selecting = std::ranges::any_of(rows().selections, [](const auto& s) { return !s.empty(); });
  if (!selecting && caret >= range.first && caret < range.last) {
    m_textBatch->addRect(0, rowTop(caret), width, cellHeight(), m_lineColor);
  }
  addShades(range);
  addSelections(range);
  addMatches(range);
  for (auto number = range.first; number < range.last; number = nextShown(number)) {
    if (const auto index = indexOf(number)) {
      auto shown = shownRow(*index);
      const auto selected = selectedColumns(*index);
      shown.selected = selected;
      const auto styled = styledStretches(*index);
      shown.styled = styled;
      m_painter.addRow(*m_textBatch, shown, originOf(*index), rowTop(number), width);
      if (m_composedRow == index) {
        addComposingLine(originOf(*index), rowTop(number));
      }
    }
  }
  addHiddenSigns(range);
  addMarks(range);
  addBrackets(range);
  addLink();
  m_textBatch->end();
}

std::vector<luciole::RowPainter::Columns> EngineEditorView::selectedColumns(std::size_t index) const {
  std::vector<luciole::RowPainter::Columns> out;
  const auto& row = rowAt(index);
  const auto& cells = shownRow(index).cells;
  const auto end = row.position + static_cast<std::uint32_t>(row.text.size());
  // The engine gives them in order, and they do not overlap.
  const auto& all = rows().selections;
  for (auto one = std::ranges::upper_bound(all, row.position, {}, &incant::Selection::end); one != all.end(); ++one) {
    // The end of a row that goes on is the start of the next one.
    if (row.goesOn ? one->start() >= end : one->start() > end) {
      break;
    }
    if (!one->empty()) {
      out.push_back({
          .from = cells.columnAt(std::max(one->start(), row.position) - row.position),
          .to = one->end() > end ? luciole::RowPainter::kRowEnd : cells.columnAt(one->end() - row.position),
      });
    }
  }
  return out;
}

void EngineEditorView::addSelections(RowRange range) {
  const double right = m_viewportWidth * m_scale;
  for (auto number = range.first; number < range.last; number = nextShown(number)) {
    const auto index = indexOf(number);
    if (!index) {
      continue;
    }
    const double origin = originOf(*index);
    for (const auto& [from, to] : selectedColumns(*index)) {
      const double x = origin + (static_cast<double>(from) * cellWidth());
      // A selection that goes on past the row's end takes the rest of the row.
      const double end = to == luciole::RowPainter::kRowEnd ? right : origin + (static_cast<double>(to) * cellWidth());
      m_textBatch->addRect(x, rowTop(number), end - x, cellHeight(), m_painter.selectionColor());
    }
  }
}

void EngineEditorView::addComposingLine(double origin, double y) {
  const auto start = m_composedCells.columnAt(caretByte());
  const auto end = m_composedCells.columnAt(caretByte() + m_composing.size());
  const double thick = std::max(1.0, std::round(m_scale));
  m_textBatch->addRect(
      origin + (start * cellWidth()), y + cellHeight() - thick, (end - start) * cellWidth(), thick,
      m_painter.plainColor()
  );
}

void EngineEditorView::addCarets() {
  m_painter.begin(*m_caretBatch);
  const auto& known = rows();
  const double thick = std::max(1.0, std::round(kCaretWidth * m_scale));
  for (const auto& selection : known.selections) {
    const auto holding = indexHolding(selection.head);
    if (!holding || m_lineRows.hidden(numberOf(*holding))) {
      continue;
    }
    const auto index = *holding;
    const auto& row = rowAt(index);
    auto byte = selection.head - row.position;
    if (byte > row.text.size()) {
      continue; // below the rows known, or in the part of a line that was cut off
    }
    if (m_composedRow == index && byte >= caretByte()) {
      byte += static_cast<std::uint32_t>(byte == caretByte() ? m_composingCursor : m_composing.size());
    }
    const auto column = shownRow(index).cells.columnAt(byte);
    const double x = originOf(index) + (static_cast<double>(column) * cellWidth());
    const double y = rowTop(numberOf(index));
    const bool inView = x + thick > 0
        && x < (m_viewportWidth * m_scale) - gutter()
        && y + cellHeight() > 0
        && y < m_viewportHeight * m_scale;
    if (inView) {
      m_caretBatch->addRect(x, y, thick, cellHeight(), m_caretColor);
    }
  }
  m_caretBatch->end();
}

void EngineEditorView::buildGutter(RowRange range) {
  m_painter.begin(*m_gutterBatch);
  addLineMarks(range);
  addFoldSigns(range);
  for (auto number = range.first; number < range.last; number = nextShown(number)) {
    const auto line = lineFrom(number);
    if (!line) {
      continue;
    }
    const auto label = std::format("{}", *line + 1);
    const double x = static_cast<double>(1 + digits() - label.size()) * cellWidth();
    const auto& color = *line == rows().caretLine ? m_painter.plainColor() : m_painter.quietColor();
    m_painter.addPlain(*m_gutterBatch, label, x, rowTop(number), color);
  }
  m_gutterBatch->end();
}
