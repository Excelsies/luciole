#include "ui/controls/engine_editor_markdown.h"

#include "imaging/glyph_raster.h"
#include "ui/controls/glyph_batch_node.h"
#include "ui/palette.h"

#include <algorithm>
#include <utility>
#include <variant>

// Markdown is styled as in Luciole's own editor: strong text bold, emphasis italic, and a shade behind code. The
// engine's tokens tell the first three, and its blocks where code blocks are, in which the same kinds mean other
// things.
namespace {
  namespace incant = luciole::incant;
  using incant::TokenKind;
  using Face = luciole::GlyphFace;
} // namespace

bool EngineEditorView::showsMarkdown() const { return m_text.language() == "Markdown"; }

std::optional<std::pair<std::uint32_t, std::uint32_t>> EngineEditorView::linesHeard() const {
  const auto& known = rows().rows;
  if (known.empty()) {
    return std::nullopt;
  }
  return std::pair{known.front().line, known.back().line + 1};
}

bool EngineEditorView::markdownCurrent() const {
  const auto lines = linesHeard();
  return !lines
      || (m_markdown
          && m_markdown->edits == m_text.answeredEdits()
          && lines->first >= m_markdown->asked.first
          && lines->second <= m_markdown->asked.last);
}

bool EngineEditorView::markdownSettled() const {
  return !showsMarkdown() || m_text.closed() || (markdownCurrent() && (!m_markdown || !m_markdown->asking));
}

void EngineEditorView::askMarkdown() {
  if (!showsMarkdown() || m_text.closed() || (m_markdown && m_markdown->asking) || markdownCurrent()) {
    return;
  }
  if (!m_markdown) {
    m_markdown = std::make_unique<Markdown>();
  }
  const auto [first, last] = *linesHeard();
  m_markdown->asked = {.first = first, .last = last};
  m_markdown->edits = m_text.answeredEdits();
  m_markdown->asking = true;
  m_text.ask(
      incant::request::blocks(first, last - first),
      [this, alive = std::weak_ptr<int>(m_alive)](const incant::Reply& reply) {
        if (!alive.expired()) {
          heardBlocks(reply);
        }
      }
  );
}

void EngineEditorView::heardBlocks(const incant::Reply& reply) {
  m_markdown->asking = false;
  m_markdown->code.clear();
  m_markdown->plain.clear();
  m_markdown->fences.clear();
  // A text too long to be read this way stays unstyled.
  const auto* const found = std::get_if<incant::Blocks>(&reply);
  m_markdown->answered = found != nullptr;
  if (found != nullptr) {
    for (const auto& block : found->blocks) {
      const bool code = block.kind == incant::BlockKind::Code;
      if (!code && block.kind != incant::BlockKind::FrontMatter) {
        continue;
      }
      m_markdown->plain.push_back({.first = block.firstLine, .last = block.lastLine + 1});
      if (code) {
        const auto count = static_cast<std::uint32_t>(block.code.size());
        m_markdown->code.push_back({.first = block.codeLine, .last = block.codeLine + count});
        if (block.firstLine < block.codeLine) {
          m_markdown->fences.push_back(block.firstLine);
        }
      }
    }
  }
  needRedraw();
}

// The first character of the token, which for one that goes on from the rows above is in one of those.
char EngineEditorView::opening(std::size_t index, const incant::Token& token) const {
  const auto row = shownRow(index);
  if (token.start > 0 || !rowAt(index).goneOn) {
    return token.start < row.text.size() ? row.text[token.start] : '\0';
  }
  auto start = token.start;
  auto at = index;
  // At most the rows known.
  while (start == 0 && at > 0 && at < rows().rows.size() && rowAt(at).goneOn) {
    const auto& above = rowAt(at - 1);
    if (above.tokens.empty()
        || above.tokens.back().kind != token.kind
        || above.tokens.back().end != above.text.size()) {
      return '\0';
    }
    start = above.tokens.back().start;
    --at;
  }
  return start < rowAt(at).text.size() ? rowAt(at).text[start] : '\0';
}

std::vector<luciole::RowPainter::Styled> EngineEditorView::styledStretches(std::size_t index) const {
  std::vector<luciole::RowPainter::Styled> out;
  if (!m_markdown || !m_markdown->answered || Markdown::within(m_markdown->plain, rowAt(index).line)) {
    return out;
  }
  for (const auto& token : shownRow(index).tokens) {
    if (token.kind != TokenKind::Constant && token.kind != TokenKind::Annotation && token.kind != TokenKind::String) {
      continue;
    }
    const char mark = opening(index, token);
    const bool emphasis = mark == '*' || mark == '_';
    std::uint8_t face = 0;
    if (token.kind == TokenKind::Constant && emphasis) {
      face = Face::kBold;
    } else if (token.kind == TokenKind::Annotation && emphasis) {
      face = Face::kItalic;
    } else if (token.kind != TokenKind::String || mark != '`') {
      continue;
    }
    out.push_back({.from = token.start, .to = token.end, .face = face, .code = mark == '`'});
  }
  return out;
}

void EngineEditorView::addShades(RowRange range) {
  if (!m_markdown || !m_markdown->answered) {
    return;
  }
  const auto color = colorForRole(ColorRole::SurfaceContainerHigh);
  const auto shade = [&](std::size_t index, std::uint32_t number, std::uint32_t from, std::uint32_t to) {
    const auto& cells = shownRow(index).cells;
    const auto first = cells.columnAt(from);
    const auto last = cells.columnAt(to);
    m_textBatch->addRect(
        originOf(index) + (static_cast<double>(first) * cellWidth()), rowTop(number),
        static_cast<double>(last - first) * cellWidth(), cellHeight(), color
    );
  };
  for (auto number = range.first; number < range.last; number = nextShown(number)) {
    const auto index = indexOf(number);
    if (!index) {
      continue;
    }
    const auto row = shownRow(*index);
    const auto line = rowAt(*index).line;
    if (Markdown::within(m_markdown->code, line)) {
      shade(*index, number, 0, static_cast<std::uint32_t>(row.text.size()));
    } else if (std::ranges::contains(m_markdown->fences, line)) {
      for (const auto& token : row.tokens) {
        if (token.kind == TokenKind::Annotation) {
          shade(*index, number, token.start, token.end);
        }
      }
    } else {
      for (const auto& stretch : styledStretches(*index)) {
        if (stretch.code) {
          shade(*index, number, stretch.from, stretch.to);
        }
      }
    }
  }
}
