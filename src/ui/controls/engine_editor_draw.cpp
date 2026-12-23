#include "ui/controls/engine_editor_view.h"
#include "ui/controls/glyph_batch_node.h"
#include "ui/palette.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace {
  namespace editing = luciole::editing;
  namespace incant = luciole::incant;
  using incant::TokenKind;

  constexpr double kCaretWidth = 1.25;
  constexpr std::string_view kMore = "…"; // after a line that was cut
} // namespace

void EngineEditorView::readPalette() {
  m_plainColor = colorForRole(ColorRole::OnSurface);
  m_quietColor = colorForRole(ColorRole::OnSurfaceVariant);
  m_selectionColor = colorForRole(ColorRole::PrimaryContainer);
  m_lineColor = colorForRole(ColorRole::SurfaceContainer);
  m_caretColor = colorForRole(ColorRole::Primary);
  const auto primary = colorForRole(ColorRole::Primary);
  const auto secondary = colorForRole(ColorRole::Secondary);
  const auto tertiary = colorForRole(ColorRole::Tertiary);
  // The palette has three hues. A kind close to another one takes its hue, nearer to the color of plain text.
  const auto softer = [&](const Color& color) { return lerpColor(color, m_plainColor, 0.45F); };
  const auto set = [&](TokenKind kind, const Color& color) { m_colors.at(static_cast<std::size_t>(kind)) = color; };
  set(TokenKind::Comment, m_quietColor);
  set(TokenKind::String, tertiary);
  set(TokenKind::Escape, secondary);
  set(TokenKind::Number, secondary);
  set(TokenKind::Keyword, primary);
  set(TokenKind::Type, softer(secondary));
  set(TokenKind::Function, softer(primary));
  set(TokenKind::Constant, secondary);
  set(TokenKind::Name, m_plainColor);
  set(TokenKind::Property, softer(tertiary));
  set(TokenKind::Annotation, softer(primary));
  set(TokenKind::Directive, primary);
  set(TokenKind::Operator, m_quietColor);
  set(TokenKind::Punctuation, m_quietColor);
}

const luciole::GlyphSlot* EngineEditorView::glyph(std::string_view character, std::uint32_t cells) {
  if (const auto* slot = m_atlas->find(character, cells)) {
    return slot;
  }
  if (std::chrono::steady_clock::now() >= m_drawUntil) {
    m_missing = true;
    return nullptr;
  }
  return m_atlas->add(character, cells);
}

void EngineEditorView::buildMeshes() {
  m_drawUntil = std::chrono::steady_clock::now() + kDrawBudget;
  const auto lines = linesAt(m_shownTop);
  if (!m_atlas->ready()) {
    return; // tried again with the next frame that is asked for
  }
  // A texture that starts over voids what was put in the meshes before it. It does so again within one pass only when
  // it cannot hold the characters in view; those left out then stay out.
  for (int pass = 0; pass < 2; ++pass) {
    m_missing = false;
    m_meshGeneration = m_atlas->generation();
    buildText(lines);
    buildGutter(lines);
    addCarets();
    if (m_meshGeneration == m_atlas->generation()) {
      break;
    }
  }
  m_meshGeneration = m_atlas->generation();
  m_dirty = false;
  // A caret that is not in view does not blink.
  if (m_caretBatch->quads() == 0) {
    m_blinkTimer.stop();
  } else if (m_area->focused() && !m_blinkTimer.active() && m_blinks < kMostBlinks) {
    restartBlink();
  }
  if (m_missing) {
    needFrame();
  }
}

EngineEditorView::ShownRow EngineEditorView::shownRow(std::size_t index) const {
  const auto& row = rows().rows[index];
  if (m_composedRow == index) {
    return {.text = &m_composedText, .cells = &m_composedCells, .tokens = &m_composedTokens, .cut = row.cut};
  }
  return {.text = &row.text, .cells = &m_cells[index], .tokens = &row.tokens, .cut = row.cut};
}

void EngineEditorView::compose() {
  const auto index = rowOf(rows().caretLine);
  if (m_composing.empty() || !index) {
    m_composedRow.reset();
    return;
  }
  const auto& row = rows().rows[*index];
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
  m_textBatch->begin(m_atlas->texture().id, m_atlas->white(), m_scale);
  const double width = m_viewportWidth * m_scale;
  const auto caret = rows().caretLine;
  const bool selecting = std::ranges::any_of(rows().selections, [](const auto& s) { return !s.empty(); });
  if (!selecting && caret >= lines.first && caret < lines.last) {
    m_textBatch->addRect(0, lineTop(caret), width, cellHeight(), m_lineColor);
  }
  addSelections(lines);
  for (auto line = lines.first; line < lines.last; ++line) {
    if (const auto index = rowOf(line)) {
      addRow(shownRow(*index), lineTop(line));
    }
  }
  m_textBatch->end();
}

void EngineEditorView::addSelections(LineRange lines) {
  const auto& known = rows();
  const double origin = margin() - m_shownLeft;
  const double right = m_viewportWidth * m_scale;
  for (auto line = lines.first; line < lines.last; ++line) {
    const auto index = rowOf(line);
    if (!index) {
      continue;
    }
    const auto& row = known.rows[*index];
    const auto shown = shownRow(*index);
    const auto end = row.position + static_cast<std::uint32_t>(row.text.size());
    for (const auto& selection : known.selections) {
      if (selection.empty() || selection.start() > end || selection.end() < row.position) {
        continue;
      }
      const auto from = std::max(selection.start(), row.position) - row.position;
      const double x = origin + (static_cast<double>(shown.cells->columnAt(from)) * cellWidth());
      // A selection that goes on past the line's end takes the rest of the line.
      const double to = selection.end() > end
          ? right
          : origin + (static_cast<double>(shown.cells->columnAt(selection.end() - row.position)) * cellWidth());
      m_textBatch->addRect(x, lineTop(line), to - x, cellHeight(), m_selectionColor);
    }
  }
}

void EngineEditorView::addRow(const ShownRow& row, double y) {
  const double origin = margin() - m_shownLeft;
  const double width = cellWidth();
  const auto columnOf = [&](double x) {
    return static_cast<std::uint32_t>(std::clamp(x / width, 0.0, static_cast<double>(row.cells->columns())));
  };
  // One cell more on each side: a character may reach out of its cell.
  const auto first = columnOf(std::floor(-origin) - width);
  const auto last = columnOf(-origin + (m_viewportWidth * m_scale) + (2 * width));
  const std::string_view text = *row.text;
  auto token = row.tokens->begin();
  for (const auto& cell : row.cells->between(first, last)) {
    const auto character = text.substr(cell.byte, cell.end - cell.byte);
    if (character == " " || character == "\t") {
      continue;
    }
    while (token != row.tokens->end() && token->end <= cell.byte) {
      ++token;
    }
    const bool covered = token != row.tokens->end() && token->start <= cell.byte;
    const auto standIn = editing::standInFor(character);
    const auto* slot = glyph(standIn.empty() ? character : std::string_view(standIn), cell.cells);
    if (slot != nullptr) {
      const auto& color = !standIn.empty() ? m_quietColor
          : covered                        ? m_colors.at(static_cast<std::size_t>(token->kind))
                                           : m_plainColor;
      m_textBatch->addGlyph(*slot, origin + (cell.column * width), y, color);
    }
  }
  if (row.cut) {
    if (const auto* slot = glyph(kMore, 1)) {
      m_textBatch->addGlyph(*slot, origin + (row.cells->columns() * width), y, m_quietColor);
    }
  }
  if (m_composedRow && row.text == &m_composedText) {
    const auto start = row.cells->columnAt(rows().caretColumn);
    const auto end = row.cells->columnAt(rows().caretColumn + m_composing.size());
    const double thick = std::max(1.0, std::round(m_scale));
    m_textBatch->addRect(
        origin + (start * width), y + cellHeight() - thick, (end - start) * width, thick, m_plainColor
    );
  }
}

void EngineEditorView::addCarets() {
  m_caretBatch->begin(m_atlas->texture().id, m_atlas->white(), m_scale);
  const auto& known = rows();
  const double origin = margin() - m_shownLeft;
  const double thick = std::max(1.0, std::round(kCaretWidth * m_scale));
  for (const auto& selection : known.selections) {
    // The last row that starts at or before the head.
    const auto after = std::ranges::upper_bound(known.rows, selection.head, {}, &incant::Row::position);
    if (after == known.rows.begin()) {
      continue;
    }
    const auto index = static_cast<std::size_t>(after - known.rows.begin()) - 1;
    const auto& row = known.rows[index];
    auto byte = selection.head - row.position;
    if (byte > row.text.size()) {
      continue; // below the rows known, or in the part of a line that was cut off
    }
    if (m_composedRow == index && byte >= known.caretColumn) {
      byte += static_cast<std::uint32_t>(byte == known.caretColumn ? m_composingCursor : m_composing.size());
    }
    const auto column = shownRow(index).cells->columnAt(byte);
    const double x = origin + (static_cast<double>(column) * cellWidth());
    const double y = lineTop(known.firstLine + static_cast<std::uint32_t>(index));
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

void EngineEditorView::addPlain(GlyphBatchNode& batch, std::string_view text, double x, double y, const Color& color) {
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (const auto* slot = glyph(text.substr(i, 1), 1)) {
      batch.addGlyph(*slot, x + (static_cast<double>(i) * cellWidth()), y, color);
    }
  }
}

void EngineEditorView::buildGutter(LineRange lines) {
  m_gutterBatch->begin(m_atlas->texture().id, m_atlas->white(), m_scale);
  for (auto line = lines.first; line < lines.last; ++line) {
    const auto number = std::format("{}", line + 1);
    const double x = static_cast<double>(1 + digits() - number.size()) * cellWidth();
    addPlain(*m_gutterBatch, number, x, lineTop(line), line == rows().caretLine ? m_plainColor : m_quietColor);
  }
  m_gutterBatch->end();
}
