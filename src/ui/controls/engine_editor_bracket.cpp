#include "ui/controls/engine_editor_view.h"
#include "ui/controls/glyph_batch_node.h"
#include "ui/palette.h"

#include <algorithm>
#include <cmath>
#include <string_view>
#include <utility>
#include <variant>

// The bracket at the caret and its partner.
namespace {
  namespace incant = luciole::incant;
  namespace request = luciole::incant::request;

  constexpr std::string_view kBrackets = "()[]{}";
} // namespace

void EngineEditorView::seekBracket() {
  // What is on its way asks again with its answer, and a hidden view once it is shown.
  const auto& known = rows();
  const bool plain = m_text.settled() && visible() && known.selections.size() == 1 && known.selections.front().empty();
  const auto of = std::pair(m_text.revision(), known.selections.front().head);
  if (plain && m_bracketOf == of) {
    return;
  }
  m_bracketOf.reset();
  if (m_bracket) {
    m_bracket.reset();
    m_dirty = true;
  }
  const auto index = plain ? caretIndex() : std::nullopt;
  if (!index) {
    return; // asked once the caret's line is known
  }
  m_bracketOf = of;
  const auto& text = rowAt(*index).text;
  const auto at = caretByte();
  const auto bracket = [&](std::size_t byte) { return byte < text.size() && kBrackets.contains(text[byte]); };
  const auto endsRowBefore = [&] { // or may do so
    const auto before = *index > 0 ? std::string_view(rowAt(*index - 1).text) : std::string_view();
    return rowAt(*index).goneOn && (before.empty() || kBrackets.contains(before.back()));
  };
  if (!bracket(at) && (at == 0 ? !endsRowBefore() : !bracket(at - 1))) {
    return;
  }
  m_seeksBracket = true;
  m_text.ask(request::bracket(of.second), [this, alive = std::weak_ptr<int>(m_alive)](const incant::Reply& reply) {
    if (alive.expired()) {
      return;
    }
    // Answers come in order, so this one is about the rows heard last.
    m_seeksBracket = false;
    const auto* const found = std::get_if<incant::Bracket>(&reply);
    if (found != nullptr
        && (found->state == incant::BracketState::Pair || found->state == incant::BracketState::Alone)) {
      m_bracket = *found;
      m_dirty = true;
      needFrame();
    }
  });
}

void EngineEditorView::addBrackets(RowRange range) {
  if (!m_bracket) {
    return;
  }
  const double thick = std::max(1.0, std::round(m_scale));
  const bool pair = m_bracket->state == incant::BracketState::Pair;
  const auto color = colorForRole(pair ? ColorRole::OnSurfaceVariant : ColorRole::Error);
  const auto frame = [&](std::uint32_t position) {
    const auto index = indexHolding(position);
    if (!index) {
      return;
    }
    const auto number = numberOf(*index);
    const auto byte = position - rowAt(*index).position;
    const bool inView = number >= range.first && number < range.last && !m_lineRows.hidden(number);
    if (byte >= rowAt(*index).text.size() || !inView) {
      return;
    }
    const double x = originOf(*index) + (static_cast<double>(shownRow(*index).cells.columnAt(byte)) * cellWidth());
    const double y = rowTop(number);
    m_textBatch->addRect(x, y, cellWidth(), thick, color);
    m_textBatch->addRect(x, y + cellHeight() - thick, cellWidth(), thick, color);
    m_textBatch->addRect(x, y, thick, cellHeight(), color);
    m_textBatch->addRect(x + cellWidth() - thick, y, thick, cellHeight(), color);
  };
  frame(m_bracket->position);
  if (pair) {
    frame(m_bracket->partner);
  }
}
