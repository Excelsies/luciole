#include "ui/controls/engine_editor_folds.h"
#include "ui/controls/engine_editor_view.h"
#include "ui/controls/glyph_batch_node.h"
#include "ui/palette.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>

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
  const auto lines = linesAt(m_shownTop);
  const bool drawn = m_painter.draw(kDrawBudget, m_dirty, [&] {
    buildText(lines);
    buildGutter(lines);
    addCarets();
  });
  if (!drawn) {
    return; // tried again with the next frame that is asked for
  }
  m_dirty = false;
  keepPicture(lines);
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

void EngineEditorView::keepPicture(LineRange lines) {
  m_picture.begin({
      .left = gutter() + margin() - m_shownLeft,
      .top = m_shownTop,
      .gutter = static_cast<double>(gutter()),
      .scale = m_scale,
      .cellWidth = std::max(1, cellWidth()),
      .cellHeight = cellHeight(),
      .width = m_viewportWidth * m_scale,
      .edits = m_text.answeredEdits(),
  });
  for (auto line = lines.first; line < lines.last; line = nextShown(line)) {
    const auto index = rowOf(line);
    if (!index) {
      m_picture.addUnknown(lineTop(line));
      continue;
    }
    const auto& row = rowAt(*index);
    const bool composed = m_composedRow == index;
    m_picture.add(
        {
            .top = lineTop(line),
            .position = row.position,
            .bytes = static_cast<std::uint32_t>(row.text.size()),
            .closed = m_folds && m_folds->closedAt(line) != nullptr,
            .composedAt = composed ? std::min(rows().caretColumn, static_cast<std::uint32_t>(row.text.size())) : 0,
            .composed = composed ? static_cast<std::uint32_t>(m_composing.size()) : 0,
        },
        shownRow(*index).cells
    );
  }
}

luciole::RowPainter::Row EngineEditorView::shownRow(std::size_t index) const {
  const auto& row = rowAt(index);
  if (m_composedRow == index) {
    return {.text = m_composedText, .cells = m_composedCells, .tokens = m_composedTokens, .cut = row.cut};
  }
  return {.text = row.text, .cells = cellsAt(index), .tokens = row.tokens, .cut = row.cut};
}

void EngineEditorView::compose() {
  const auto index = rowOf(rows().caretLine);
  if (m_composing.empty() || !index) {
    m_composedRow.reset();
    return;
  }
  const auto& row = rowAt(*index);
  const auto at = std::min<std::size_t>(rows().caretColumn, row.text.size());
  const auto length = static_cast<std::uint32_t>(m_composing.size());
  m_composedText = row.text;
  m_composedText.insert(at, m_composing);
  m_composedCells = editing::RowCells(m_composedText);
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
}

void EngineEditorView::buildText(LineRange lines) {
  m_painter.begin(*m_textBatch);
  const double width = m_viewportWidth * m_scale;
  const auto caret = rows().caretLine;
  const bool selecting = std::ranges::any_of(rows().selections, [](const auto& s) { return !s.empty(); });
  if (!selecting && caret >= lines.first && caret < lines.last) {
    m_textBatch->addRect(0, lineTop(caret), width, cellHeight(), m_lineColor);
  }
  addSelections(lines);
  addMatches(lines);
  for (auto line = lines.first; line < lines.last; line = nextShown(line)) {
    if (const auto index = rowOf(line)) {
      m_painter.addRow(*m_textBatch, shownRow(*index), margin() - m_shownLeft, lineTop(line), width);
      if (m_composedRow == index) {
        addComposingLine(lineTop(line));
      }
    }
  }
  addHiddenSigns(lines);
  addMarks(lines);
  addBrackets(lines);
  addLink();
  m_textBatch->end();
}

void EngineEditorView::addSelections(LineRange lines) {
  const auto& known = rows();
  const double origin = margin() - m_shownLeft;
  const double right = m_viewportWidth * m_scale;
  for (auto line = lines.first; line < lines.last; line = nextShown(line)) {
    const auto index = rowOf(line);
    if (!index) {
      continue;
    }
    const auto& row = rowAt(*index);
    const auto shown = shownRow(*index);
    const auto end = row.position + static_cast<std::uint32_t>(row.text.size());
    for (const auto& selection : known.selections) {
      if (selection.empty() || selection.start() > end || selection.end() < row.position) {
        continue;
      }
      const auto from = std::max(selection.start(), row.position) - row.position;
      const double x = origin + (static_cast<double>(shown.cells.columnAt(from)) * cellWidth());
      // A selection that goes on past the line's end takes the rest of the line.
      const double to = selection.end() > end
          ? right
          : origin + (static_cast<double>(shown.cells.columnAt(selection.end() - row.position)) * cellWidth());
      m_textBatch->addRect(x, lineTop(line), to - x, cellHeight(), m_painter.selectionColor());
    }
  }
}

void EngineEditorView::addComposingLine(double y) {
  const double origin = margin() - m_shownLeft;
  const auto start = m_composedCells.columnAt(rows().caretColumn);
  const auto end = m_composedCells.columnAt(rows().caretColumn + m_composing.size());
  const double thick = std::max(1.0, std::round(m_scale));
  m_textBatch->addRect(
      origin + (start * cellWidth()), y + cellHeight() - thick, (end - start) * cellWidth(), thick,
      m_painter.plainColor()
  );
}

void EngineEditorView::addCarets() {
  m_painter.begin(*m_caretBatch);
  const auto& known = rows();
  const double origin = margin() - m_shownLeft;
  const double thick = std::max(1.0, std::round(kCaretWidth * m_scale));
  for (const auto& selection : known.selections) {
    const auto holding = rowHolding(selection.head);
    if (!holding || m_lineRows.hidden(lineOfRow(*holding))) {
      continue;
    }
    const auto index = *holding;
    const auto& row = rowAt(index);
    auto byte = selection.head - row.position;
    if (byte > row.text.size()) {
      continue; // below the rows known, or in the part of a line that was cut off
    }
    if (m_composedRow == index && byte >= known.caretColumn) {
      byte += static_cast<std::uint32_t>(byte == known.caretColumn ? m_composingCursor : m_composing.size());
    }
    const auto column = shownRow(index).cells.columnAt(byte);
    const double x = origin + (static_cast<double>(column) * cellWidth());
    const double y = lineTop(lineOfRow(index));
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

void EngineEditorView::buildGutter(LineRange lines) {
  m_painter.begin(*m_gutterBatch);
  addLineMarks(lines);
  addFoldSigns(lines);
  for (auto line = lines.first; line < lines.last; line = nextShown(line)) {
    const auto number = std::format("{}", line + 1);
    const double x = static_cast<double>(1 + digits() - number.size()) * cellWidth();
    const auto& color = line == rows().caretLine ? m_painter.plainColor() : m_painter.quietColor();
    m_painter.addPlain(*m_gutterBatch, number, x, lineTop(line), color);
  }
  m_gutterBatch->end();
}
