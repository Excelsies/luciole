#include "i18n/i18n.h"
#include "render/core/renderer.h"
#include "render/scene/text_node.h"
#include "ui/controls/glyph.h"
#include "ui/controls/glyph_batch_node.h"
#include "ui/controls/markdown_view.h"
#include "ui/controls/page_text.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <format>
#include <numeric>
#include <string>
#include <string_view>
#include <utility>

// The parts of the text as they are laid out and drawn. Texts are nodes; code and every line and area around the texts
// are one mesh.
namespace {
  namespace incant = luciole::incant;
  using incant::BlockKind;
  using luciole::MarkdownItem;
  using luciole::MarkdownItems;

  constexpr std::chrono::microseconds kDrawBudget{2000};
  constexpr float kMargin = luciole::kPageTextMargin;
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
  constexpr float kWidestCell = 40;    // one with more text is not what decides how wide the columns are
  constexpr float kWidestWord = 14;    // nor is a word that is longer, such as an address
  constexpr float kWidestPartly = 20;  // of a table that is only shown in part, where a word is not longer
  constexpr float kCaptionSize = 0.9F; // over such a table
  constexpr float kCaptionGap = 0.4F;

  constexpr float kMostIndent = 0.5F;        // of the view's width
  constexpr std::size_t kRowsMeasured = 50;  // of a table, for the widths of its columns
  constexpr std::size_t kCellMeasured = 200; // bytes of a cell, for the same
  constexpr std::size_t kLongestCells = 3;   // of a column, the only ones that are measured
  constexpr double kQuoteBar = 3;            // logical pixels

  // The highest of the scores given, with what they belong to.
  class Longest {
  public:
    void add(std::size_t score, std::size_t line) {
      auto* const least = std::ranges::min_element(m_all, {}, &Entry::score);
      if (score > least->score) {
        *least = {.score = score, .line = line};
      }
    }
    template <typename Take> void each(Take take) const {
      for (const auto& entry : m_all) {
        if (entry.score > 0) {
          take(entry.line);
        }
      }
    }

  private:
    struct Entry {
      std::size_t score = 0; // 0 for none
      std::size_t line = 0;
    };
    std::array<Entry, kLongestCells> m_all{};
  };

  bool codeKind(BlockKind kind) { return kind == BlockKind::Code || kind == BlockKind::FrontMatter; }

  // Whether a part of the code is at its start and at its end.
  std::pair<bool, bool> endsOfCode(const incant::Block& block, const MarkdownItem& part) {
    const bool last = part.part + 1 >= block.code.size();
    return {
        part.part == 0 && part.text.from.byte == 0,
        last && (block.code.empty() || part.text.to.byte >= block.code[part.part].text.size()),
    };
  }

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
  m_tables.clear();
}

float MarkdownView::indentOf(const incant::Block& block) const {
  if (block.kind == BlockKind::Quote) {
    return kQuoteIndent * m_textSize;
  }
  int digits = block.numbered ? 1 : 0;
  for (auto rest = block.number; block.numbered && rest >= 10; rest /= 10) {
    ++digits;
  }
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
        renderer, row, part.block, luciole::markdownLabel(block.text, m_targets, part.text, m_inks),
        {.size = size, .strong = heading}, {.x = row.left, .y = row.gap, .width = width}
    );
    first = renderer.fontRowExtent(fontSize(size));
    break;
  }
  case MarkdownItem::Kind::Code: {
    buildCode(block, part, row);
    const float cell = static_cast<float>(m_painter.cellHeight()) / m_scale;
    const auto [head, tail] = endsOfCode(block, part);
    const float padding = kCodePadding * m_textSize;
    high = (static_cast<float>(row.code.size()) * cell) + (head ? padding : 0) + (tail ? padding : 0);
    break;
  }
  case MarkdownItem::Kind::TableRow:
    high = buildTableRow(renderer, part, width, row);
    break;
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

// Over a table of which only some columns are shown: which ones, and the way to the others.
float MarkdownView::addCaption(Renderer& renderer, std::uint32_t block, const Table& table, LayoutRect at, Row& row) {
  luciole::MarkdownLabel label;
  const auto words = [](std::uint32_t number) { return std::to_string(number); };
  luciole::addWords(
      label,
      table.first + 1 == table.last()
          ? i18n::tr("editing.formatted.column", "number", words(table.last()), "count", words(table.count))
          : i18n::tr(
                "editing.formatted.columns", "first", words(table.first + 1), "last", words(table.last()), "count",
                words(table.count)
            ),
      m_inks.quiet
  );
  constexpr std::string_view kApart = "\u2003"; // a wide blank
  if (table.first > 0) {
    luciole::addWords(label, kApart, m_inks.quiet);
    luciole::addLink(label, i18n::tr("editing.formatted.columns-before"), {.address = {}, .columns = -1}, m_inks.link);
  }
  if (table.last() < table.count) {
    luciole::addWords(label, kApart, m_inks.quiet);
    luciole::addLink(label, i18n::tr("editing.formatted.columns-after"), {.address = {}, .columns = 1}, m_inks.link);
  }
  return addText(renderer, row, block, std::move(label), {.size = kCaptionSize * m_textSize}, at)
      + (kCaptionGap * m_textSize);
}

float MarkdownView::buildTableRow(Renderer& renderer, const MarkdownItem& part, float width, Row& row) {
  const auto& block = m_blocks[part.block];
  const auto& shown = table(renderer, part.block, width);
  if (part.part == 0 && shown.partly) {
    row.above = addCaption(renderer, part.block, shown, {.x = row.left, .y = row.gap, .width = width}, row);
  }
  const auto& cells = block.rows[part.part];
  const float padding = kCellPadding * m_textSize;
  float high = renderer.fontRowExtent(fontSize(m_textSize));
  float x = row.left;
  for (std::size_t i = 0; i < shown.widths.size(); x += shown.widths[i++]) {
    const auto column = shown.first + i;
    if (column >= cells.size()) {
      continue;
    }
    const auto& cell = cells[column];
    const auto held = luciole::markdownPart(cell, {}, luciole::kMarkdownTextBytes);
    auto label = luciole::markdownLabel(cell, m_targets, held, m_inks);
    if (held.to.run < cell.size()) {
      luciole::addWords(label, " " + i18n::tr("editing.formatted.cut"), m_inks.quiet);
    }
    const LayoutRect at{
        .x = x + padding,
        .y = row.gap + row.above + (kCellPaddingV * m_textSize),
        .width = shown.widths[i] - (2 * padding),
    };
    const Look look{.size = m_textSize, .strong = part.part == 0, .align = alignOf(block, column)};
    high = std::max(high, addText(renderer, row, part.block, std::move(label), look, at));
  }
  return row.above + high + (2 * kCellPaddingV * m_textSize);
}

float MarkdownView::addText(
    Renderer& renderer, Row& row, std::uint32_t block, luciole::MarkdownLabel label, Look look, LayoutRect at
) {
  if (label.markup.empty()) {
    return 0;
  }
  const TextFont font{.weight = look.strong ? FontWeight::SemiBold : FontWeight::Normal, .family = {}, .features = {}};
  // A width in whole pixels, so that measuring and drawing wrap alike.
  const float wide = std::max(1.0F, std::floor(at.width));
  const auto metrics =
      renderer.measureText(label.markup, fontSize(look.size), font, wide, 0, look.align, TextEllipsize::End, true);
  m_measured += label.bytes;
  row.bytes += label.bytes;
  auto node = std::make_unique<TextNode>();
  node->setFontSize(fontSize(look.size));
  node->setFontWeight(font.weight);
  node->setColor(m_painter.plainColor());
  node->setMaxWidth(wide);
  node->setTextAlign(look.align);
  node->setUseMarkup(true);
  node->setText(std::move(label.markup));
  at.x += metrics.alignOffsetX;
  at.width = metrics.width;
  at.height = metrics.bottom - metrics.top;
  auto* const added = static_cast<TextNode*>(m_layer->addChild(std::move(node)));
  row.texts.push_back(
      {.node = added, .links = std::move(label.links), .at = at, .baseline = -metrics.top, .block = block}
  );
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
    if (left < 0) {
      break; // and so are all around it
    }
    if (block.kind != BlockKind::ListItem) {
      continue;
    }
    // Beside code and in a table the text starts lower.
    const float lower = codeKind(own.kind)          ? kCodePadding * m_textSize
        : part.kind == MarkdownItem::Kind::TableRow ? kCellPaddingV * m_textSize
                                                    : 0;
    const float top = row.gap + row.above + lower;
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

void MarkdownView::buildCode(const incant::Block& block, const MarkdownItem& part, Row& row) {
  static const incant::CodeLine kEmpty;
  const auto& line = part.part < block.code.size() ? block.code[part.part] : kEmpty;
  const auto begin = part.text.from.byte;
  const auto text = std::string_view(line.text).substr(begin, part.text.to.byte - begin);
  row.bytes += text.size();
  const float room = m_viewWidth - row.left - kMargin - Style::scrollbarWidth - (2 * kCodePadding * m_textSize);
  const auto across = static_cast<std::uint32_t>(
      std::max(8.0F, std::floor(room * m_scale / static_cast<float>(std::max(1, m_painter.cellWidth()))))
  );
  const luciole::editing::RowCells whole(text);
  // The tokens are in order and none is in another, so those before this part are passed over at once.
  auto token = std::ranges::partition_point(line.tokens, [&](const incant::Token& each) { return each.end <= begin; });
  std::uint32_t from = 0;
  const auto size = static_cast<std::uint32_t>(text.size());
  do {
    const auto column = whole.columnAt(from) + across;
    const auto to = column >= whole.columns() ? size : std::max(whole.byteUnder(column), from + 1);
    CodeRow made{.text = std::string(text.substr(from, to - from)), .cells = {}, .tokens = {}};
    made.cells = luciole::editing::RowCells(made.text);
    while (token != line.tokens.end() && token->end <= begin + from) {
      ++token;
    }
    for (auto each = token; each != line.tokens.end() && each->start < begin + to; ++each) {
      made.tokens.push_back({
          .start = std::max(each->start, begin + from) - begin - from,
          .end = std::min(each->end, begin + to) - begin - from,
          .kind = each->kind,
      });
    }
    row.code.push_back(std::move(made));
    from = to;
  } while (from < size);
}

// Of the cells of a column, the longest say how wide it is, by what they show and by their longest words.
MarkdownView::ColumnWidth
MarkdownView::columnWidth(Renderer& renderer, const incant::Block& table, std::uint32_t column) {
  const auto measure = [&](const std::string& markup, std::size_t bytes, bool head) {
    if (markup.empty()) {
      return 0.0F;
    }
    m_measured += bytes;
    const TextFont font{.weight = head ? FontWeight::SemiBold : FontWeight::Normal, .family = {}, .features = {}};
    const auto metrics =
        renderer.measureText(markup, fontSize(m_textSize), font, 0, 0, TextAlign::Start, TextEllipsize::End, true);
    return std::ceil(metrics.width) + 1;
  };
  const auto lines = std::min(table.rows.size(), kRowsMeasured);
  const auto partOf = [&](std::size_t line) {
    return luciole::markdownPart(table.rows[line][column], {}, kCellMeasured);
  };
  Longest texts;
  Longest words;
  for (std::size_t line = 1; line < lines; ++line) {
    if (column < table.rows[line].size()) {
      const auto length = luciole::markdownLength(table.rows[line][column], partOf(line));
      texts.add(length.all, line);
      words.add(length.word, line);
    }
  }
  const auto widest = [&](const Longest& longest, bool apart) {
    std::string markup;
    std::size_t bytes = 0;
    longest.each([&](std::size_t line) {
      const auto label = luciole::markdownLabel(table.rows[line][column], m_targets, partOf(line), m_inks, apart);
      markup += (markup.empty() ? "" : "\n") + label.markup;
      bytes += label.bytes;
    });
    return measure(markup, bytes, false);
  };
  const auto head = [&](bool apart) {
    const auto label = luciole::markdownLabel(table.rows.front()[column], m_targets, partOf(0), m_inks, apart);
    return measure(label.markup, label.bytes, true);
  };
  const float beside = 2 * kCellPadding * m_textSize;
  const float least = std::max(head(true), widest(words, true)) + beside;
  const float most = std::max(head(false), widest(texts, false)) + beside;
  ColumnWidth out;
  out.least = std::clamp(least, kNarrowestColumn * m_textSize, kWidestWord * m_textSize);
  out.most = std::clamp(most, out.least, kWidestCell * m_textSize);
  return out;
}

const MarkdownView::Table& MarkdownView::table(Renderer& renderer, std::uint32_t block, float width) {
  const auto [at, made] = m_tables.try_emplace(block);
  auto& out = at->second;
  if (!made) {
    return out;
  }
  const auto& source = m_blocks[block];
  out.count = source.rows.empty() ? 0 : static_cast<std::uint32_t>(source.rows.front().size());
  // No more columns are measured than it takes to know that not all fit.
  std::map<std::uint32_t, ColumnWidth> known;
  const auto widthOf = [&](std::uint32_t column) {
    const auto [found, isNew] = known.try_emplace(column);
    if (isNew) {
      found->second = columnWidth(renderer, source, column);
    }
    return found->second;
  };
  float least = 0;
  float most = 0;
  for (std::uint32_t column = 0; column < out.count && least <= width; ++column) {
    least += widthOf(column).least;
    most += widthOf(column).most;
  }
  if (least <= width) {
    // What is left after the words of every column goes to those that would like to be wider.
    const float share = most > width ? (width - least) / (most - least) : 1;
    for (const auto& [column, each] : known) {
      out.widths.push_back(each.least + ((each.most - each.least) * share));
    }
    m_columnGoals.erase(source.firstLine);
    return out;
  }
  const auto own = [&](std::uint32_t column) {
    const auto each = widthOf(column);
    return std::min(width, std::max(each.least, std::min(each.most, kWidestPartly * m_textSize)));
  };
  const auto wanted = m_columnGoals.find(source.firstLine);
  const auto goal = wanted != m_columnGoals.end() ? wanted->second : ColumnGoal{};
  auto first = std::min(goal.column, out.count);
  auto end = first;
  float all = 0;
  if (!goal.before) {
    while (end < out.count && (end == first || all + own(end) <= width)) {
      all += own(end++);
    }
  }
  // At the end, and for a goal to stop at, it is filled from there.
  while (first > 0 && (goal.before || end == out.count) && (first == end || all + own(first - 1) <= width)) {
    all += own(--first);
  }
  while (end < out.count && (end == first || all + own(end) <= width)) {
    all += own(end++);
  }
  for (auto column = first; column < end; ++column) {
    out.widths.push_back(own(column) * width / all);
  }
  out.first = first;
  out.partly = end - first < out.count;
  if (first > 0) {
    m_columnGoals[source.firstLine] = {.column = first};
  } else {
    m_columnGoals.erase(source.firstLine);
  }
  return out;
}

void MarkdownView::moveColumns(std::uint32_t block, int side, bool all) {
  const auto known = m_tables.find(block);
  if (known == m_tables.end() || !known->second.partly) {
    return;
  }
  const auto& now = known->second;
  if (side < 0 && now.first == 0) {
    return; // at the other end a goal past it shows the same columns again
  }
  m_columnGoals[m_blocks[block].firstLine] = side < 0
      ? ColumnGoal{.column = all ? now.first : now.first - 1, .before = all}
      : ColumnGoal{.column = all ? now.last() : now.first + 1};
  keepPart();
  m_tables.erase(known);
  std::erase_if(m_rows, [&](auto& row) {
    const bool own = m_parts.items[row.first].block == block;
    if (own) {
      dropRow(row.second);
    }
    return own;
  });
  relayout();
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
  const double top = edge(row.y + row.gap + row.above);
  const double bottom = edge(row.y + row.gap + row.high);
  const double left = edge(row.left);
  const double right = edge(std::max(row.left, m_viewWidth - kMargin - Style::scrollbarWidth));

  // A quote's bar goes on through the gap to the part before it when that is in the quote as well.
  const bool marker = part.kind == MarkdownItem::Kind::Marker;
  std::array<std::uint32_t, 256> around{}; // the quotes and lists, from the inside; a depth is one byte
  std::size_t depth = 0;
  for (auto at = marker ? part.block : m_parts.parents[part.block]; at != MarkdownItems::kNone && depth < around.size();
       at = m_parts.parents[at]) {
    around.at(depth++) = at;
  }
  const float most = std::max(kMargin, m_viewWidth * kMostIndent);
  for (float x = kMargin; depth > 0 && x < most;) {
    const auto at = around.at(--depth);
    if (m_blocks[at].kind == BlockKind::Quote) {
      const double from = m_parts.firstOf[at] == item ? edge(row.y + row.gap) : edge(row.y);
      m_batch->addRect(edge(x), from, edge(kQuoteBar), bottom - from, outline);
    }
    x += indentOf(m_blocks[at]);
  }
  switch (part.kind) {
  case MarkdownItem::Kind::Code: {
    m_batch->addRect(left, top, right - left, bottom - top, m_inks.codeBehind);
    const double padding = edge(kCodePadding * m_textSize);
    double y = top + (endsOfCode(m_blocks[part.block], part).first ? padding : 0);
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
    const auto& table = m_tables.at(part.block);
    const auto& widths = table.widths;
    const double end = std::min(right, edge(row.left + std::accumulate(widths.begin(), widths.end(), 0.0F)));
    if (part.part == 0) {
      m_batch->addRect(left, top, end - left, bottom - top, m_inks.codeBehind);
      m_batch->addRect(left, top, end - left, thick, outline);
    }
    m_batch->addRect(left, bottom - thick, end - left, thick, outline);
    // A side where the table goes on is open.
    if (table.first == 0) {
      m_batch->addRect(left, top, thick, bottom - top, outline);
    }
    float x = row.left;
    for (std::size_t i = 0; i < widths.size(); ++i) {
      x += widths[i];
      if (i + 1 < widths.size() || table.last() == table.count) {
        m_batch->addRect(std::min(edge(x), end) - thick, top, thick, bottom - top, outline);
      }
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
