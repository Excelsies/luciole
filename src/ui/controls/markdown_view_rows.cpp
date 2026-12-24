#include "render/core/renderer.h"
#include "render/scene/text_node.h"
#include "ui/controls/glyph.h"
#include "ui/controls/glyph_batch_node.h"
#include "ui/controls/markdown_view.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <format>
#include <numeric>
#include <utility>

// The parts of the text as they are laid out and drawn. Texts are nodes; code and every line and area around the texts
// are one mesh.
namespace {
  namespace incant = luciole::incant;
  using incant::BlockKind;
  using luciole::MarkdownItem;
  using luciole::MarkdownItems;

  constexpr std::chrono::microseconds kDrawBudget{2000};
  constexpr float kMargin = 12; // logical pixels around the text
  // In text sizes, all of them.
  constexpr std::array kHeadingSizes{1.7F, 1.4F, 1.2F, 1.1F, 1.0F, 1.0F};
  constexpr float kHeadingGap = 1.1F;
  constexpr float kGap = 0.7F;
  constexpr float kTightGap = 0.25F; // between two parts without an empty line between them
  constexpr float kCodePadding = 0.5F;
  constexpr float kCellPadding = 0.5F;
  constexpr float kCellPaddingV = 0.3F;
  constexpr float kRuleHeight = 1.0F;
  constexpr float kQuoteIndent = 1.2F;
  constexpr float kListIndent = 1.9F;
  constexpr float kDigitWidth = 0.65F;
  constexpr float kSignGap = 0.5F;
  constexpr float kNarrowestColumn = 3;
  constexpr float kWidestCell = 40; // one with more text is not what decides how wide the columns are

  constexpr float kMostIndent = 0.5F;       // of the view's width
  constexpr std::size_t kRowsMeasured = 50; // of a table, for the widths of its columns
  constexpr double kQuoteBar = 3;           // logical pixels

  bool codeKind(BlockKind kind) { return kind == BlockKind::Code || kind == BlockKind::FrontMatter; }

  TextAlign alignOf(const incant::Block& table, std::size_t column) {
    const auto align = column < table.alignments.size() ? table.alignments[column] : incant::CellAlign::None;
    return align == incant::CellAlign::Center ? TextAlign::Center
        : align == incant::CellAlign::Right   ? TextAlign::End
                                              : TextAlign::Start;
  }
} // namespace

MarkdownView::Row& MarkdownView::row(Renderer& renderer, std::size_t item) {
  const auto [at, made] = m_rows.try_emplace(item);
  if (made) {
    buildRow(renderer, item, at->second);
  }
  return at->second;
}

void MarkdownView::dropRow(Row& row) {
  m_hit.reset();
  m_hitText = nullptr;
  for (const auto& text : row.texts) {
    (void)m_layer->removeChild(text.node);
  }
  for (auto* sign : row.signs) {
    (void)m_layer->removeChild(sign);
  }
}

void MarkdownView::dropRows() {
  for (auto& [item, row] : m_rows) {
    dropRow(row);
  }
  m_rows.clear();
  m_columns.clear();
}

float MarkdownView::indentOf(const incant::Block& block) const {
  if (block.kind == BlockKind::Quote) {
    return kQuoteIndent * m_textSize;
  }
  const auto digits = block.numbered ? std::format("{}", block.number).size() : 0;
  return std::max(kListIndent, (static_cast<float>(digits + 1) * kDigitWidth) + kSignGap) * m_textSize;
}

float MarkdownView::leftOf(std::uint32_t block) const {
  float left = kMargin;
  for (auto at = m_parts.parents[block]; at != MarkdownItems::kNone; at = m_parts.parents[at]) {
    left += indentOf(m_blocks[at]);
  }
  return std::min(left, std::max(kMargin, m_viewWidth * kMostIndent));
}

float MarkdownView::gapAbove(std::size_t item) const {
  if (item == 0) {
    return atStart() ? kMargin : 0;
  }
  const auto& own = m_parts.items[item];
  const auto& before = m_parts.items[item - 1];
  if (own.block == before.block) {
    return 0;
  }
  if (m_blocks[own.block].kind == BlockKind::Heading) {
    return kHeadingGap * m_textSize;
  }
  const bool tight = own.line <= before.line + 1 && own.kind != MarkdownItem::Kind::TableRow;
  return (tight ? kTightGap : kGap) * m_textSize;
}

void MarkdownView::buildRow(Renderer& renderer, std::size_t item, Row& row) {
  const auto& part = m_parts.items[item];
  const auto& block = m_blocks[part.block];
  // What a list item or quote without content would hold starts where theirs does.
  const bool marker = part.kind == MarkdownItem::Kind::Marker;
  row.left = leftOf(part.block) + (marker ? indentOf(block) : 0);
  row.gap = gapAbove(item);
  const float width = std::max(m_textSize, m_viewWidth - row.left - kMargin - Style::scrollbarWidth);
  const auto line = renderer.fontRowExtent(fontSize(m_textSize));
  float high = line;
  float first = line;
  switch (part.kind) {
  case MarkdownItem::Kind::Text: {
    const bool heading = block.kind == BlockKind::Heading;
    const auto level = std::clamp<std::size_t>(block.level, 1, kHeadingSizes.size());
    const float size = m_textSize * (heading ? kHeadingSizes.at(level - 1) : 1);
    high = addText(
        renderer, row, luciole::markdownLabel(block.text, m_targets, part.from, part.to, m_inks), size, heading,
        TextAlign::Start, {.x = row.left, .y = row.gap, .width = width}
    );
    first = renderer.fontRowExtent(fontSize(size));
    break;
  }
  case MarkdownItem::Kind::Code: {
    buildCode(block, part.part, row);
    const float cell = static_cast<float>(m_painter.cellHeight()) / m_scale;
    const bool last = part.part + 1 >= block.code.size();
    const float padding = kCodePadding * m_textSize;
    high = (static_cast<float>(row.code.size()) * cell) + (part.part == 0 ? padding : 0) + (last ? padding : 0);
    break;
  }
  case MarkdownItem::Kind::TableRow: {
    const auto& widths = columns(renderer, part.block, width);
    const auto& cells = block.rows[part.part];
    float x = row.left;
    for (std::size_t column = 0; column < widths.size(); ++column) {
      if (column < cells.size()) {
        const float padding = kCellPadding * m_textSize;
        const float text = addText(
            renderer, row,
            luciole::markdownLabel(
                cells[column], m_targets, 0,
                std::min(luciole::markdownBytes(cells[column]), luciole::kMarkdownTextBytes), m_inks
            ),
            m_textSize, part.part == 0, alignOf(block, column),
            {.x = x + padding, .y = row.gap + (kCellPaddingV * m_textSize), .width = widths[column] - (2 * padding)}
        );
        high = std::max(high, text);
      }
      x += widths[column];
    }
    high += 2 * kCellPaddingV * m_textSize;
    break;
  }
  case MarkdownItem::Kind::Rule:
    high = kRuleHeight * m_textSize;
    break;
  case MarkdownItem::Kind::Marker:
    break;
  }
  addSigns(renderer, item, row, first);
  row.high = high;
  row.height = row.gap + high + (atEnd() && item + 1 == m_parts.items.size() ? kMargin : 0);
}

float MarkdownView::addText(
    Renderer& renderer, Row& row, luciole::MarkdownLabel label, float size, bool strong, TextAlign align, LayoutRect at
) {
  if (label.markup.empty()) {
    return 0;
  }
  const TextFont font{.weight = strong ? FontWeight::SemiBold : FontWeight::Normal, .family = {}, .features = {}};
  // A width in whole pixels, so that measuring and drawing wrap alike.
  const float wide = std::max(1.0F, std::floor(at.width));
  const auto metrics =
      renderer.measureText(label.markup, fontSize(size), font, wide, 0, align, TextEllipsize::End, true);
  auto node = std::make_unique<TextNode>();
  node->setFontSize(fontSize(size));
  node->setFontWeight(font.weight);
  node->setColor(m_painter.plainColor());
  node->setMaxWidth(wide);
  node->setTextAlign(align);
  node->setUseMarkup(true);
  node->setText(std::move(label.markup));
  at.x += metrics.alignOffsetX;
  at.width = metrics.width;
  at.height = metrics.bottom - metrics.top;
  auto* const added = static_cast<TextNode*>(m_layer->addChild(std::move(node)));
  row.texts.push_back({.node = added, .links = std::move(label.links), .at = at, .baseline = -metrics.top});
  return at.height;
}

void MarkdownView::addSigns(Renderer& renderer, std::size_t item, Row& row, float line) {
  const auto& part = m_parts.items[item];
  const auto& own = m_blocks[part.block];
  const bool marker = part.kind == MarkdownItem::Kind::Marker;
  auto holder = marker ? part.block : m_parts.parents[part.block];
  float right = row.left;
  for (; holder != MarkdownItems::kNone && m_parts.firstOf[holder] == item; holder = m_parts.parents[holder]) {
    const auto& block = m_blocks[holder];
    const float left = right - indentOf(block);
    const float end = std::exchange(right, left) - (kSignGap * m_textSize);
    if (block.kind != BlockKind::ListItem || left < 0) {
      continue;
    }
    // Beside code and in a table the text starts lower.
    const float lower = codeKind(own.kind)          ? kCodePadding * m_textSize
        : part.kind == MarkdownItem::Kind::TableRow ? kCellPaddingV * m_textSize
                                                    : 0;
    const float top = row.gap + lower;
    if (block.task != incant::TaskState::None) {
      const bool done = block.task == incant::TaskState::Done;
      auto sign = std::make_unique<Glyph>();
      sign->setGlyph(done ? "square-check" : "square");
      sign->setGlyphSize(m_textSize * 1.1F);
      sign->setColor(colorSpecFromRole(done ? ColorRole::Primary : ColorRole::OnSurfaceVariant));
      sign->measure(renderer);
      const LayoutRect at{
          .x = end - sign->width(),
          .y = top + ((line - sign->height()) / 2),
          .width = sign->width(),
          .height = sign->height(),
      };
      row.signs.push_back(m_layer->addChild(std::move(sign)));
      row.signsAt.push_back(at);
      continue;
    }
    const auto words = block.numbered ? std::format("{}.", block.number) : std::string("•");
    const auto metrics = renderer.measureText(words, fontSize(m_textSize));
    auto sign = std::make_unique<TextNode>();
    sign->setFontSize(fontSize(m_textSize));
    sign->setColor(m_inks.quiet);
    sign->setText(words);
    const float baseline = top + ((line - (metrics.bottom - metrics.top)) / 2) - metrics.top;
    row.signs.push_back(m_layer->addChild(std::move(sign)));
    row.signsAt.push_back({.x = end - metrics.width, .y = baseline});
  }
}

void MarkdownView::buildCode(const incant::Block& block, std::size_t part, Row& row) {
  static const incant::CodeLine kEmpty;
  const auto& line = part < block.code.size() ? block.code[part] : kEmpty;
  const float room = m_viewWidth - row.left - kMargin - Style::scrollbarWidth - (2 * kCodePadding * m_textSize);
  const auto across = static_cast<std::uint32_t>(
      std::max(8.0F, std::floor(room * m_scale / static_cast<float>(std::max(1, m_painter.cellWidth()))))
  );
  const luciole::editing::RowCells whole(line.text);
  if (whole.columns() <= across) {
    row.code.push_back({.text = line.text, .cells = whole, .tokens = line.tokens});
    return;
  }
  auto token = line.tokens.begin();
  std::uint32_t from = 0;
  const auto size = static_cast<std::uint32_t>(line.text.size());
  while (from < size) {
    const auto column = whole.columnAt(from) + across;
    const auto to = column >= whole.columns() ? size : std::max(whole.byteUnder(column), from + 1);
    CodeRow made{.text = line.text.substr(from, to - from), .cells = {}, .tokens = {}};
    made.cells = luciole::editing::RowCells(made.text);
    while (token != line.tokens.end() && token->end <= from) {
      ++token;
    }
    for (auto each = token; each != line.tokens.end() && each->start < to; ++each) {
      made.tokens.push_back({
          .start = std::max(each->start, from) - from,
          .end = std::min(each->end, to) - from,
          .kind = each->kind,
      });
    }
    row.code.push_back(std::move(made));
    from = to;
  }
}

const std::vector<float>& MarkdownView::columns(Renderer& renderer, std::uint32_t block, float width) {
  const auto [at, made] = m_columns.try_emplace(block);
  auto& widths = at->second;
  if (!made) {
    return widths;
  }
  const auto& table = m_blocks[block];
  const float narrow = kNarrowestColumn * m_textSize;
  widths.assign(table.rows.empty() ? 0 : table.rows.front().size(), narrow);
  for (std::size_t line = 0; line < std::min(table.rows.size(), kRowsMeasured); ++line) {
    const TextFont font{.weight = line == 0 ? FontWeight::SemiBold : FontWeight::Normal, .family = {}, .features = {}};
    for (std::size_t column = 0; column < std::min(table.rows[line].size(), widths.size()); ++column) {
      const auto& cell = table.rows[line][column];
      const auto label = luciole::markdownLabel(
          cell, m_targets, 0, std::min(luciole::markdownBytes(cell), luciole::kMarkdownTextBytes), m_inks
      );
      const auto metrics = renderer.measureText(
          label.markup, fontSize(m_textSize), font, 0, 0, TextAlign::Start, TextEllipsize::End, true
      );
      const float natural = std::ceil(metrics.width) + 1 + (2 * kCellPadding * m_textSize);
      widths[column] = std::max(widths[column], std::min(natural, kWidestCell * m_textSize));
    }
  }
  const float all = std::accumulate(widths.begin(), widths.end(), 0.0F);
  if (all > width) {
    // Narrow columns keep their width, and the wide ones share what is left.
    const float fair = width / static_cast<float>(widths.size());
    float kept = 0;
    float wide = 0;
    for (const float each : widths) {
      (each <= fair ? kept : wide) += each;
    }
    for (float& each : widths) {
      if (each > fair) {
        each = std::max(std::min(narrow, fair), each * (width - kept) / wide);
      }
    }
  }
  return widths;
}

void MarkdownView::drawShapes() {
  for (const auto& [item, row] : m_rows) {
    for (const auto& text : row.texts) {
      text.node->setPosition(text.at.x, row.y + text.at.y + text.baseline);
    }
    for (std::size_t i = 0; i < row.signs.size(); ++i) {
      row.signs[i]->setPosition(row.signsAt[i].x, row.y + row.signsAt[i].y);
    }
  }
  (void)m_painter.draw(kDrawBudget, m_dirty, [&] {
    m_painter.begin(*m_batch);
    for (const auto& [item, row] : m_rows) {
      drawRow(item, row);
    }
    m_batch->end();
  });
}

void MarkdownView::drawRow(std::size_t item, const Row& row) {
  const auto& part = m_parts.items[item];
  const auto outline = colorForRole(ColorRole::OutlineVariant);
  const double scale = m_scale;
  const auto edge = [&](double at) { return std::round(at * scale); };
  const double thick = std::max(1.0, std::round(scale));
  const double top = edge(row.y + row.gap);
  const double bottom = edge(row.y + row.gap + row.high);
  const double left = edge(row.left);
  const double right = edge(std::max(row.left, m_viewWidth - kMargin - Style::scrollbarWidth));

  // A quote's bar goes on through the gap to the part before it when that is in the quote as well.
  const bool marker = part.kind == MarkdownItem::Kind::Marker;
  for (auto at = marker ? part.block : m_parts.parents[part.block]; at != MarkdownItems::kNone;
       at = m_parts.parents[at]) {
    if (m_blocks[at].kind == BlockKind::Quote) {
      const double from = m_parts.firstOf[at] == item ? top : edge(row.y);
      m_batch->addRect(edge(leftOf(at)), from, edge(kQuoteBar), bottom - from, outline);
    }
  }
  switch (part.kind) {
  case MarkdownItem::Kind::Code: {
    m_batch->addRect(left, top, right - left, bottom - top, m_inks.codeBehind);
    const double padding = edge(kCodePadding * m_textSize);
    double y = top + (part.part == 0 ? padding : 0);
    for (const auto& line : row.code) {
      m_painter.addRow(
          *m_batch, {.text = line.text, .cells = line.cells, .tokens = line.tokens}, left + padding, y,
          m_viewWidth * scale
      );
      y += m_painter.cellHeight();
    }
    break;
  }
  case MarkdownItem::Kind::TableRow: {
    const auto& widths = m_columns.at(part.block);
    const double end = std::min(right, edge(row.left + std::accumulate(widths.begin(), widths.end(), 0.0F)));
    if (part.part == 0) {
      m_batch->addRect(left, top, end - left, bottom - top, m_inks.codeBehind);
      m_batch->addRect(left, top, end - left, thick, outline);
    }
    m_batch->addRect(left, bottom - thick, end - left, thick, outline);
    float x = row.left;
    m_batch->addRect(left, top, thick, bottom - top, outline);
    for (const float width : widths) {
      x += width;
      m_batch->addRect(std::min(edge(x), end) - thick, top, thick, bottom - top, outline);
    }
    break;
  }
  case MarkdownItem::Kind::Rule:
    m_batch->addRect(left, std::round((top + bottom) / 2), right - left, thick, outline);
    break;
  case MarkdownItem::Kind::Text:
  case MarkdownItem::Kind::Marker:
    break;
  }
}
