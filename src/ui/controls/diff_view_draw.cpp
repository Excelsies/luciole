#include "i18n/i18n.h"
#include "ui/change_colors.h"
#include "ui/color_mix.h"
#include "ui/controls/diff_view.h"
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
  using luciole::contrastRatio;
  using luciole::mixOklab;
  using luciole::RowPainter;

  constexpr double kMarkWidth = 3;      // logical pixels, beside the change gone to
  constexpr std::uint32_t kNoteGap = 2; // cells between a line and the note after it
  constexpr std::array kWhole{RowPainter::Columns{.from = 0, .to = RowPainter::kRowEnd}}; // of a selected row

  // How strongly a color lies over the surface: at most this much of it, and less where text would keep less than this
  // part of its contrast. Colored text has less of it than plain text, so what is left is above what text needs where
  // the palette allows that.
  struct Strength {
    float most;
    float kept;
  };
  constexpr Strength kLine{.most = 0.16F, .kept = 0.9F};
  constexpr Strength kWord{.most = 0.38F, .kept = 0.8F};

  Color tinted(const Color& surface, const Color& tint, const Color& text, Strength strength) {
    constexpr int kSteps = 16;
    const float needed = std::clamp(contrastRatio(surface, text) * strength.kept, 4.5F, 6.0F);
    for (int step = kSteps; step > 0; --step) {
      const auto mixed = mixOklab(surface, tint, strength.most * static_cast<float>(step) / kSteps);
      if (contrastRatio(mixed, text) >= needed) {
        return mixed;
      }
    }
    return surface;
  }

  // Quiet text of any characters: RowPainter draws comments in a quiet color.
  std::vector<incant::Token> quiet(std::string_view text) {
    return {{.start = 0, .end = static_cast<std::uint32_t>(text.size()), .kind = incant::TokenKind::Comment}};
  }
} // namespace

void DiffView::readPalette() {
  const auto surface = colorForRole(ColorRole::SurfaceContainerLow);
  const auto text = colorForRole(ColorRole::OnSurface);
  const auto removed = colorForRole(ColorRole::Error);
  const auto added = colorForRole(luciole::addedRole());
  m_colors.removedLine = tinted(surface, removed, text, kLine);
  m_colors.removedWord = tinted(surface, removed, text, kWord);
  m_colors.addedLine = tinted(surface, added, text, kLine);
  m_colors.addedWord = tinted(surface, added, text, kWord);
  m_colors.blank = colorForRole(ColorRole::SurfaceContainer);
  m_colors.fold = colorForRole(ColorRole::SurfaceContainerHigh);
  m_colors.inView = colorForRole(ColorRole::Primary);
  m_colors.removedSign = luciole::readableColor(removed, text, std::array{m_colors.removedLine});
  m_colors.addedSign = luciole::readableColor(added, text, std::array{m_colors.addedLine});
  m_painter.readPalette(
      std::array{
          surface, m_colors.removedLine, m_colors.removedWord, m_colors.addedLine, m_colors.addedWord, m_colors.fold
      }
  );
  m_colors.selection = m_painter.selectionColor();
}

void DiffView::buildMeshes() {
  const auto rows = rowsAt(m_shownTop);
  const auto widest = m_widest;
  const bool drawn = m_painter.draw(kDrawBudget, m_dirty, [&] {
    buildPane(0, rows);
    if (m_layout.sideBySide()) {
      buildPane(1, rows);
    } else {
      m_panes[1].text->clear();
      m_panes[1].gutter->clear();
    }
    buildFolds(rows);
  });
  if (!drawn) {
    return; // tried again with the next frame that is asked for
  }
  m_dirty = false;
  m_drawn = rows.first < rows.last;
  if (m_painter.missing() || widest != m_widest) {
    needFrame();
  }
}

void DiffView::buildPane(std::size_t index, RowRange rows) {
  auto& pane = m_panes.at(index);
  m_painter.begin(*pane.text);
  m_painter.begin(*pane.gutter);
  const double width = std::max(0, textWidth());
  // Every color under a text comes first: a character may reach into the row below.
  for (const bool texts : {false, true}) {
    for (auto at = rows.first; at < rows.last; ++at) {
      const auto row = m_layout.row(at);
      if (row.kind == RowKind::Fold) {
        continue;
      }
      const auto side = m_layout.sideBySide() ? (index == 0 ? Side::Older : Side::Newer) : shownSide(row);
      const double y = rowTop(at);
      if (!texts) {
        addGround(pane, at, row, side, y, width);
      } else if (row.line(side)) {
        addLine(pane, at, row, side, y, width);
        addNumbers(pane, row, side, y);
      }
    }
  }
  pane.text->end();
  pane.gutter->end();
}

void DiffView::addGround(const Pane& pane, std::uint32_t at, const Row& row, Side side, double y, double width) {
  if (!row.line(side) || row.change) {
    const auto& color = !row.line(side) ? m_colors.blank
        : side == Side::Older           ? m_colors.removedLine
                                        : m_colors.addedLine;
    pane.text->addRect(0, y, width, cellHeight(), color);
    pane.gutter->addRect(0, y, gutter(), cellHeight(), color);
  }
  if (!row.line(side)) {
    return;
  }
  if (row.change && row.change == m_goneTo) {
    pane.gutter->addRect(0, y, std::round(kMarkWidth * m_scale), cellHeight(), m_colors.inView);
  }
  const auto* line = m_texts.line(side, *row.line(side));
  if (line == nullptr) {
    return; // on its way
  }
  if (row.change) {
    addWords(pane, row, side, *line, y);
  }
  if (const auto selected = selectedColumns(at, side, *line)) {
    const auto place = [&](std::uint32_t column) { return (static_cast<double>(column) * cellWidth()) - m_shownLeft; };
    const double from = std::max(place(selected->from), 0.0);
    const double to = selected->to == RowPainter::kRowEnd ? width : place(selected->to);
    if (to > from) {
      pane.text->addRect(from, y, to - from, cellHeight(), m_colors.selection);
    }
  }
}

std::optional<RowPainter::Columns>
DiffView::selectedColumns(std::uint32_t at, Side side, const luciole::DiffLine& line) const {
  const auto selected = extent();
  if (!selected
      || at < selected->first
      || at > selected->last
      || (m_layout.sideBySide() && selected->from.side != side)) {
    return std::nullopt;
  }
  return RowPainter::Columns{
      .from = at == selected->first ? line.cells.columnAt(selected->from.byte) : 0,
      .to = at == selected->last ? line.cells.columnAt(selected->to.byte) : RowPainter::kRowEnd,
  };
}

void DiffView::addLine(const Pane& pane, std::uint32_t at, const Row& row, Side side, double y, double width) {
  const auto* line = m_texts.line(side, *row.line(side));
  if (line == nullptr) {
    return; // on its way
  }
  const double origin = -m_shownLeft;
  const auto columns = line->cells.columns();
  std::vector<RowPainter::Columns> selected;
  if (const auto part = selectedColumns(at, side, *line)) {
    selected.push_back(*part);
  }
  m_painter.addRow(
      *pane.text,
      {.text = line->row.text,
       .cells = line->cells,
       .tokens = line->row.tokens,
       .cut = line->row.cut,
       .selected = selected},
      origin, y, width
  );
  m_widest = std::max(m_widest, columns);
  if (const auto note = breakNote(row, *line); !note.empty()) {
    const editing::RowCells cells(note);
    const auto start = columns + kNoteGap;
    // It stands on a selection that goes on past the line.
    const bool on = !selected.empty() && selected.back().to == RowPainter::kRowEnd;
    m_painter.addRow(
        *pane.text,
        {.text = note, .cells = cells, .tokens = quiet(note), .selected = std::span(kWhole).first(on ? 1 : 0)},
        origin + (static_cast<double>(start) * cellWidth()), y, width
    );
    m_widest = std::max(m_widest, start + cells.columns());
  }
}

void DiffView::addWords(const Pane& pane, const Row& row, Side side, const luciole::DiffLine& line, double y) {
  const auto* words = m_texts.words(*row.change);
  if (words == nullptr) {
    return;
  }
  const auto& spans = side == Side::Older ? words->older : words->newer;
  const auto start = line.row.position;
  const auto end = start + static_cast<std::uint32_t>(line.row.text.size());
  for (auto span = std::ranges::upper_bound(spans, start, {}, &incant::Span::end);
       span != spans.end() && span->start < end; ++span) {
    const auto from = line.cells.columnAt(std::max(span->start, start) - start);
    const auto to = line.cells.columnAt(std::min(span->end, end) - start);
    pane.text->addRect(
        (static_cast<double>(from) * cellWidth()) - m_shownLeft, y, static_cast<double>(to - from) * cellWidth(),
        cellHeight(), side == Side::Older ? m_colors.removedWord : m_colors.addedWord
    );
  }
}

void DiffView::addNumbers(const Pane& pane, const Row& row, Side side, double y) {
  const int width = gutter();
  if (row.change) {
    m_painter.addPlain(
        *pane.gutter, side == Side::Older ? "-" : "+", width - (2 * cellWidth()), y,
        side == Side::Older ? m_colors.removedSign : m_colors.addedSign
    );
  }
  // The last cell of a column of numbers is `end` cells from the left.
  const auto number = [&](std::uint32_t line, std::uint32_t end) {
    const auto text = std::format("{}", line + 1);
    m_painter.addPlain(
        *pane.gutter, text, static_cast<double>(end - text.size()) * cellWidth(), y, m_painter.quietColor()
    );
  };
  if (!twoNumbers()) {
    number(*row.line(side), digits() + 1);
    return;
  }
  if (row.older) {
    number(*row.older, digits() + 1);
  }
  if (row.newer) {
    number(*row.newer, (2 * digits()) + 2);
  }
}

DiffView::FoldRow DiffView::foldRow(const Row& row) const {
  FoldRow out;
  const bool start = *row.older == 0;
  const bool end = *row.older + row.hidden == m_layout.lines(Side::Older);
  // An arrow shows the lines that come next in its direction, which takes something to go on from. One that would
  // show all there is says no more than the row itself.
  if (row.hidden > Layout::kPart) {
    if (!start || end) {
      out.text += " ↓ ";
      out.aboveEnd = 3;
    }
    out.belowEnd = out.aboveEnd;
    if (!end || start) {
      out.text += " ↑ ";
      out.belowEnd += 3;
    }
  }
  out.text += std::format(" ⋯ {}", i18n::trp("diff-view.fold.hidden", static_cast<long>(row.hidden)));
  out.cells = editing::RowCells(out.text);
  out.tokens = quiet(out.text);
  return out;
}

void DiffView::buildFolds(RowRange rows) {
  m_painter.begin(*m_foldBatch);
  const double width = m_viewportWidth * m_scale;
  const auto selected = extent();
  for (auto at = rows.first; at < rows.last; ++at) {
    const auto row = m_layout.row(at);
    if (row.kind != RowKind::Fold) {
      continue;
    }
    const bool within = selected && at >= selected->first && at < selected->last;
    m_foldBatch->addRect(0, rowTop(at), width, cellHeight(), within ? m_colors.selection : m_colors.fold);
    const auto shown = foldRow(row);
    m_painter.addRow(
        *m_foldBatch,
        {.text = shown.text,
         .cells = shown.cells,
         .tokens = shown.tokens,
         .selected = std::span(kWhole).first(within ? 1 : 0)},
        0, rowTop(at), width
    );
  }
  m_foldBatch->end();
}

std::string DiffView::breakNote(const Row& row, const luciole::DiffLine& line) const {
  if (!row.change || !line.breakBytes) {
    return {};
  }
  if (*line.breakBytes == 0) {
    return i18n::tr("diff-view.note.no-last-break");
  }
  if (m_layout.changes()[*row.change].kind != editing::DiffChangeKind::LineBreaks) {
    return {};
  }
  return *line.breakBytes == 2 ? "CR LF" : "LF";
}
