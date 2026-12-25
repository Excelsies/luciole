#include "core/input/key_modifiers.h"
#include "cursor-shape-v1-client-protocol.h"
#include "i18n/i18n.h"
#include "ui/controls/engine_editor_folds.h"
#include "ui/controls/glyph_batch_node.h"
#include "ui/controls/place_list.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <variant>

// The commands of the context menu, going to a place, and the name under the pointer while Ctrl is held.
namespace {
  namespace incant = luciole::incant;
  namespace request = luciole::incant::request;
  using i18n::tr;

  // Whether a click on such a token may lead anywhere.
  bool leads(incant::TokenKind kind) {
    using incant::TokenKind;
    switch (kind) {
    case TokenKind::Comment:
    case TokenKind::String:
    case TokenKind::Escape:
    case TokenKind::Number:
    case TokenKind::Keyword:
    case TokenKind::Operator:
    case TokenKind::Punctuation:
      return false;
    default:
      return true;
    }
  }

  bool startsName(unsigned char c) {
    return c == '_' || c == '$' || c >= 0x80 || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
  }
} // namespace

void EngineEditorView::goTo(std::uint32_t position) {
  closePlaces();
  selectShown({.anchor = position, .head = position});
}

void EngineEditorView::jump(std::uint32_t position) {
  if (const auto from = caretPosition(); from && hooks.jumping) {
    hooks.jumping(*from);
  }
  goTo(position);
}

void EngineEditorView::goBack() {
  if (hooks.goBack && hooks.mayGoBack && hooks.mayGoBack()) {
    hooks.goBack();
  }
}

void EngineEditorView::followCaret() {
  whenSettled([this] {
    if (const auto at = caretPosition()) {
      followName(*at);
    }
  });
}

void EngineEditorView::findUses() {
  askUses([this](incant::Places uses) {
    if (hooks.usesWanted) {
      hooks.usesWanted(std::move(uses));
    } else {
      choose(std::move(uses));
    }
  });
}

void EngineEditorView::askUses(std::move_only_function<void(incant::Places uses)> use) {
  whenSettled([this, use = std::move(use)] mutable {
    const auto at = caretPosition();
    if (!at) {
      return;
    }
    const auto revision = m_text.revision();
    m_text.ask(
        request::uses(*at),
        [this, alive = std::weak_ptr<int>(m_alive), revision, use = std::move(use)](incant::Reply reply) mutable {
          auto* uses = std::get_if<incant::Places>(&reply);
          if (alive.expired() || uses == nullptr || !visible() || revision != m_text.revision()) {
            return; // no name is at the caret, or the text has changed since
          }
          use(std::move(*uses));
        }
    );
  });
}

void EngineEditorView::openMenu(float x, float y) {
  if (!hooks.menuWanted) {
    return;
  }
  measureRows();
  const auto at = positionAt(x, y, false);
  if (!at) {
    return;
  }
  const auto selected = [&](const incant::Selection& s) { return !s.empty() && *at >= s.start() && *at <= s.end(); };
  if (std::ranges::none_of(rows().selections, selected)) {
    act(request::pick(*at, incant::PickUnit::Cursor, false), false);
  }
  whenSettled([this, x, y, at = *at] {
    const std::weak_ptr<int> alive = m_alive;
    auto offered = commands(at);
    if (!alive.expired()) { // an extension that was asked may have closed the view
      hooks.menuWanted(std::move(offered), {.x = x, .y = y, .width = 1, .height = 1});
    }
  });
}

std::vector<std::vector<EditorCommand>> EngineEditorView::commands(std::uint32_t position) {
  const auto command =
      [this](std::string label, std::optional<std::string> shortcut, bool enabled, void (EngineEditorView::*run)()) {
        return EditorCommand{
            .label = std::move(label),
            .shortcut = std::move(shortcut),
            .enabled = enabled,
            .run = [this, alive = std::weak_ptr<int>(m_alive), run] {
              if (!alive.expired()) {
                (this->*run)();
              }
            },
        };
      };
  const bool selecting = std::ranges::any_of(rows().selections, [](const auto& s) { return !s.empty(); });
  std::vector<std::vector<EditorCommand>> out;
  out.push_back({
      command(tr("actions.clipboard.cut"), "Ctrl+X", selecting, &EngineEditorView::cutSelected),
      command(tr("actions.clipboard.copy"), "Ctrl+C", selecting, &EngineEditorView::copySelected),
      command(tr("actions.clipboard.paste"), "Ctrl+V", true, &EngineEditorView::paste),
      command(tr("actions.selection.all"), "Ctrl+A", true, &EngineEditorView::selectAll),
  });
  if (selectsNext()) {
    out.back().push_back(command(tr("editing.command.next"), "Ctrl+D", true, &EngineEditorView::selectNext));
  }
  if (completes()) {
    out.back().push_back(command(tr("editing.command.complete"), "Ctrl+Space", true, &EngineEditorView::completeName));
  }
  if (hooks.focusWanted) {
    out.push_back({
        command(tr("editing.command.find"), "Ctrl+F", true, &EngineEditorView::find),
        command(tr("editing.command.replace"), "Ctrl+H", true, &EngineEditorView::findAndReplace),
    });
  }
  out.push_back({
      command(tr("editing.command.declaration"), "F12", true, &EngineEditorView::followCaret),
      command(tr("editing.command.uses"), "Shift+F12", true, &EngineEditorView::findUses),
  });
  if (renames()) {
    out.back().push_back(command(tr("editing.command.rename"), "F2", true, &EngineEditorView::renameName));
  }
  if (hooks.focusWanted) {
    out.back().push_back(command(tr("editing.command.outline"), "Ctrl+Shift+O", true, &EngineEditorView::openOutline));
  }
  if (goesToLines()) {
    out.back().push_back(command(tr("editing.command.go-to-line"), "Ctrl+G", true, &EngineEditorView::openGoToLine));
  }
  if (hooks.goBack && hooks.mayGoBack) {
    out.back().push_back(
        command(tr("editing.command.back"), "Ctrl+Alt+-", hooks.mayGoBack(), &EngineEditorView::goBack)
    );
  }
  const bool closed = m_folds && m_folds->closedAt(rows().caretLine) != nullptr;
  out.push_back({
      closed ? command(tr("editing.command.unfold"), "Ctrl+Shift+]", true, &EngineEditorView::unfold)
             : command(tr("editing.command.fold"), "Ctrl+Shift+[", true, &EngineEditorView::fold),
      command(tr("editing.command.fold-all"), {}, true, &EngineEditorView::foldAll),
      command(tr("editing.command.unfold-all"), {}, m_lineRows.hidesAny(), &EngineEditorView::unfoldAll),
  });
  addExtensionCommands(out, position);
  return out;
}

void EngineEditorView::point(std::optional<std::pair<float, float>> at, bool ctrl) {
  m_pointer = std::move(at);
  m_seeksLink = ctrl;
  if (seekLink()) {
    m_dirty = true;
    needFrame();
  }
  seekMark();
  hoverFolds();
}

bool EngineEditorView::seekLink() {
  std::optional<Link> found;
  // Past a line's end there is nothing under the pointer, though a position is near.
  if (m_seeksLink && m_pointer && m_places == nullptr && m_measured == m_text.heard()) {
    const auto line = lineAt(m_pointer->second);
    const double column = columnAt(m_pointer->first);
    const auto index = rowOf(line);
    const bool inside = index
        && column >= 0
        && column < cellsAt(*index).columns()
        && m_pointer->first * m_scale >= gutter()
        && ((m_pointer->second * m_scale) - lineTop(line)) < cellHeight()
        && (m_pointer->second * m_scale) >= lineTop(line);
    if (inside) {
      const auto& row = rowAt(*index);
      const auto byte = cellsAt(*index).byteUnder(column);
      const auto [first, last] = luciole::editing::runAround(row.text, byte);
      const auto token =
          std::ranges::find_if(row.tokens, [&](const auto& t) { return t.start <= byte && byte < t.end; });
      if (first < last
          && startsName(static_cast<unsigned char>(row.text[first]))
          && (token == row.tokens.end() || leads(token->kind))) {
        found =
            Link{.line = line, .first = static_cast<std::uint32_t>(first), .last = static_cast<std::uint32_t>(last)};
      }
    }
  }
  if (found == m_link) {
    return false;
  }
  m_link = found;
  m_area->setCursorShape(m_link ? WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER : WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT);
  return true;
}

void EngineEditorView::addLink() {
  const auto index = m_link ? rowOf(m_link->line) : std::nullopt;
  if (!index) {
    return;
  }
  const auto& cells = cellsAt(*index);
  const auto from = cells.columnAt(m_link->first);
  const auto to = cells.columnAt(m_link->last);
  const double thick = std::max(1.0, std::round(m_scale));
  m_textBatch->addRect(
      margin() - m_shownLeft + (static_cast<double>(from) * cellWidth()), lineTop(m_link->line) + cellHeight() - thick,
      static_cast<double>(to - from) * cellWidth(), thick, m_caretColor
  );
}
