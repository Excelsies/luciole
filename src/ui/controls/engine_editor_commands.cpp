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

void EngineEditorView::goTo(const Turn& turn, std::uint32_t position) {
  closePlaces();
  selectShown(turn, {.anchor = position, .head = position});
}

void EngineEditorView::goToLine(const Turn& turn, std::uint32_t line) {
  closePlaces();
  moveShown(turn, incant::request::go(line, 0));
}

std::uint32_t EngineEditorView::caretAnywhere() const {
  // Of several, the engine gives the one that moved last at the end.
  return caretPosition().value_or(rows().selections.back().head);
}

void EngineEditorView::goTo(std::uint32_t position) {
  if (m_waiting.empty() && (!m_folds || m_folds->waiting.empty())) {
    goTo(m_line->turn(), position);
  } else { // after the command that waits
    whenCalm(m_line->turn(), [this, position](const Turn& turn) { goTo(turn, position); });
  }
}

namespace {
  // Above the layers of the extensions, which are two for each.
  constexpr std::uint32_t kSpotLayers = 1U << 30U;
} // namespace

std::optional<std::uint64_t> EngineEditorView::keepSpot(std::uint32_t position) {
  static std::uint64_t kept = 0; // so that no view takes another's number for one of its own
  if (m_text.heard() == 0 || m_text.closed()) {
    return std::nullopt;
  }
  // A layer that no place holds, else a new one, else that of the place kept longest, which goes nowhere from now.
  auto slot = std::ranges::min_element(m_spots);
  if (slot == m_spots.end() || (*slot != 0 && m_spots.size() < kMostSpots)) {
    slot = m_spots.insert(m_spots.end(), 0);
  }
  *slot = ++kept;
  const auto layer = kSpotLayers + static_cast<std::uint32_t>(slot - m_spots.begin());
  sendMarks(layer, {{.layer = layer, .start = position, .end = position}});
  return kept;
}

bool EngineEditorView::goToSpot(std::uint64_t spot) {
  const auto found = std::ranges::find(m_spots, spot);
  if (found == m_spots.end() || m_text.closed()) {
    return false;
  }
  const auto layer = kSpotLayers + static_cast<std::uint32_t>(found - m_spots.begin());
  inLine([this, layer, spot](const Turn& turn) {
    m_text.ask(
        incant::request::marks(layer), [this, alive = std::weak_ptr<int>(m_alive), turn, spot](incant::Reply reply) {
          if (alive.expired()) {
            return;
          }
          std::ranges::replace(m_spots, spot, std::uint64_t{0}); // gone back to, so its layer is free
          const auto* const marks = std::get_if<incant::Marks>(&reply);
          if (marks != nullptr && !marks->marks.empty()) {
            goTo(turn, marks->marks.front().start);
          }
        }
    );
  });
  return true;
}

void EngineEditorView::jump(const Turn& turn, std::uint32_t position) {
  if (hooks.jumping) {
    hooks.jumping(caretAnywhere());
  }
  goTo(turn, position);
}

void EngineEditorView::goBack(const Turn& /*turn*/) {
  if (!hooks.goBack || !hooks.mayGoBack) {
    return;
  }
  if (hooks.mayGoBack()) {
    hooks.goBack();
  } else {
    say(tr("editing.back.none"));
  }
}

void EngineEditorView::followCaret(const Turn& turn) { followName(turn, caretAnywhere()); }

void EngineEditorView::findUses(const Turn& turn) {
  askUses(turn, [this](const Turn& turn, incant::Places uses) {
    if (hooks.usesWanted) {
      hooks.usesWanted(std::move(uses));
    } else {
      choose(turn, std::move(uses));
    }
  });
}

void EngineEditorView::askUses(Turn turn, std::move_only_function<void(const Turn& turn, incant::Places uses)> use) {
  if (!turn.valid() || sayClosed()) {
    return;
  }
  const auto revision = m_text.revision();
  m_text.ask(
      request::uses(caretAnywhere()),
      [this, alive = std::weak_ptr<int>(m_alive), turn = std::move(turn), revision,
       use = std::move(use)](incant::Reply reply) mutable {
        if (alive.expired() || !visible()) {
          return;
        }
        if (revision != m_text.revision()) { // the file was taken over again, and the caret stayed on its text
          whenCalm(std::move(turn), [this, use = std::move(use)](Turn turn) mutable {
            askUses(std::move(turn), std::move(use));
          });
        } else if (auto* uses = std::get_if<incant::Places>(&reply); uses != nullptr && !uses->places.empty()) {
          use(turn, std::move(*uses));
        } else if (!sayClosed()) {
          say(tr("editing.name.none"));
          turn.giveUp(); // what was typed is for the window, and not for the text
        }
      }
  );
}

void EngineEditorView::offerMenu(std::uint32_t position, LayoutRect at) {
  const std::weak_ptr<int> alive = m_alive;
  auto offered = commands(position);
  if (!alive.expired()) { // an extension that was asked may have closed the view
    hooks.menuWanted(std::move(offered), at);
  }
}

void EngineEditorView::openMenu(const Turn& turn, const Place& place, float x, float y) {
  if (!hooks.menuWanted) {
    return;
  }
  measureRows();
  const auto at = positionOf(place, false);
  if (!at) {
    return;
  }
  const auto selected = [&](const incant::Selection& s) { return !s.empty() && *at >= s.start() && *at <= s.end(); };
  if (std::ranges::none_of(rows().selections, selected)) {
    act(turn, request::pick(*at, incant::PickUnit::Cursor, false), false);
  }
  whenCalm(turn, [this, place, x, y](const Turn& /*turn*/) {
    if (const auto at = positionOf(place, false)) {
      offerMenu(*at, {.x = x, .y = y, .width = 1, .height = 1});
    }
  });
}

void EngineEditorView::openMenuAtCaret(const Turn& /*turn*/) {
  closePlaces();
  auto at = caretRect().value_or(LayoutRect{});
  // At the edge of the view when the caret is scrolled away.
  at.x = std::clamp(at.x, 0.0F, std::max(0.0F, m_viewportWidth - 1));
  at.y = std::clamp(at.y, 0.0F, std::max(0.0F, m_viewportHeight - at.height - 1));
  offerMenu(caretAnywhere(), at);
}

std::vector<std::vector<EditorCommand>> EngineEditorView::commands(std::uint32_t position) {
  const auto command =
      [this](std::string glyph, std::string label, std::optional<std::string> shortcut, bool enabled, Command run) {
        return EditorCommand{
            .label = std::move(label),
            .shortcut = std::move(shortcut),
            .enabled = enabled,
            .run =
                [this, alive = std::weak_ptr<int>(m_alive), run] {
                  if (!alive.expired()) {
                    inLine(run);
                  }
                },
            .glyph = std::move(glyph),
        };
      };
  const bool selecting = std::ranges::any_of(rows().selections, [](const auto& s) { return !s.empty(); });
  std::vector<std::vector<EditorCommand>> out;
  out.push_back({
      command("scissors", tr("actions.clipboard.cut"), "Ctrl+X", selecting, &EngineEditorView::cut),
      command("copy", tr("actions.clipboard.copy"), "Ctrl+C", selecting, &EngineEditorView::copy),
      command("clipboard", tr("actions.clipboard.paste"), "Ctrl+V", true, &EngineEditorView::paste),
      command("select-all", tr("actions.selection.all"), "Ctrl+A", true, &EngineEditorView::selectAll),
  });
  if (selectsNext()) {
    out.back().push_back(command("select", tr("editing.command.next"), "Ctrl+D", true, &EngineEditorView::selectNext));
  }
  if (completes()) {
    out.back().push_back(
        command("cursor-text", tr("editing.command.complete"), "Ctrl+Space", true, &EngineEditorView::completeName)
    );
  }
  if (hooks.focusWanted) {
    out.push_back({
        command("search", tr("editing.command.find"), "Ctrl+F", true, &EngineEditorView::find),
        command("replace", tr("editing.command.replace"), "Ctrl+H", true, &EngineEditorView::findAndReplace),
    });
  }
  out.push_back({
      command("focus-2", tr("editing.command.declaration"), "F12", true, &EngineEditorView::followCaret),
      command("list-search", tr("editing.command.uses"), "Shift+F12", true, &EngineEditorView::findUses),
  });
  if (renames()) {
    out.back().push_back(command("pencil", tr("editing.command.rename"), "F2", true, &EngineEditorView::renameName));
  }
  if (hooks.focusWanted) {
    out.back().push_back(
        command("list-tree", tr("editing.command.outline"), "Ctrl+Shift+O", true, &EngineEditorView::openOutline)
    );
  }
  if (goesToLines()) {
    out.back().push_back(
        command("hash", tr("editing.command.go-to-line"), "Ctrl+G", true, &EngineEditorView::openGoToLine)
    );
  }
  if (hooks.goBack && hooks.mayGoBack) {
    out.back().push_back(
        command("arrow-back", tr("editing.command.back"), "Ctrl+Alt+-", hooks.mayGoBack(), &EngineEditorView::goBack)
    );
  }
  const bool folded = m_folds && !m_folds->closed.empty();
  const bool closed = folded && m_folds->closedAt(rows().caretLine) != nullptr;
  out.push_back({
      closed
          ? command("fold-down", tr("editing.command.unfold"), "Ctrl+Shift+]", true, &EngineEditorView::unfoldAtCaret)
          : command("fold-up", tr("editing.command.fold"), "Ctrl+Shift+[", true, &EngineEditorView::foldAtCaret),
      command("fold", tr("editing.command.fold-all"), {}, true, &EngineEditorView::foldEvery),
      command("arrows-vertical", tr("editing.command.unfold-all"), {}, folded, &EngineEditorView::unfoldEvery),
  });
  if (hooks.wrapWanted && mayWrap()) {
    out.push_back({
        {.label = tr("editing.command.wrap"),
         .shortcut = std::nullopt,
         .run =
             [this, alive = std::weak_ptr<int>(m_alive), wanted = hooks.wrapWanted, on = !wrapped()] {
               if (alive.expired()) {
                 wanted(on); // it is a choice for other texts as well
               } else {
                 inLine([wanted, on](const Turn& /*turn*/) { wanted(on); });
               }
             },
         .on = wrapped(),
         .glyph = "text-wrap"},
    });
  }
  addExtensionCommands(out, position);
  return out;
}

void EngineEditorView::point(std::optional<std::pair<float, float>> at, bool ctrl) {
  m_pointer = std::move(at);
  m_seeksLink = ctrl;
  if (seekLink()) {
    needRedraw();
  }
  seekMark();
  hoverFolds();
}

bool EngineEditorView::seekLink() {
  std::optional<Link> found;
  // Past a line's end there is nothing under the pointer, though a position is near.
  if (m_seeksLink && m_pointer && m_places == nullptr && m_measured == m_text.heard()) {
    const auto number = rowAtHeight(m_pointer->second);
    const double column = columnAt(m_pointer->first);
    const auto index = indexOf(number);
    const bool inside = index
        && column >= 0
        && column < cellsAt(*index).columns()
        && m_pointer->first * m_scale >= gutter()
        && ((m_pointer->second * m_scale) - rowTop(number)) < cellHeight()
        && (m_pointer->second * m_scale) >= rowTop(number);
    if (inside) {
      const auto& row = rowAt(*index);
      const auto byte = cellsAt(*index).byteUnder(column);
      const auto line = lineAround(*index);
      const auto [first, last] = luciole::editing::runAround(line.text, row.position - line.position + byte);
      const auto token =
          std::ranges::find_if(row.tokens, [&](const auto& t) { return t.start <= byte && byte < t.end; });
      if (first < last
          && startsName(static_cast<unsigned char>(line.text[first]))
          && (token == row.tokens.end() || leads(token->kind))) {
        found = Link{
            .first = line.position + static_cast<std::uint32_t>(first),
            .last = line.position + static_cast<std::uint32_t>(last),
        };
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
  const auto first = m_link ? indexHolding(m_link->first) : std::nullopt;
  if (!first) {
    return;
  }
  const double thick = std::max(1.0, std::round(m_scale));
  for (auto index = *first; index < rows().rows.size() && rowAt(index).position < m_link->last; ++index) {
    const auto& row = rowAt(index);
    const auto& cells = cellsAt(index);
    const auto from = cells.columnAt(std::max(m_link->first, row.position) - row.position);
    const auto to = cells.columnAt(m_link->last - row.position);
    m_textBatch->addRect(
        originOf(index) + (static_cast<double>(from) * cellWidth()), rowTop(numberOf(index)) + cellHeight() - thick,
        static_cast<double>(to - from) * cellWidth(), thick, m_caretColor
    );
  }
}
