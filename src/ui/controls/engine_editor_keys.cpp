#include "core/input/key_modifiers.h"
#include "core/input/key_symbols.h"
#include "core/text_clipboard.h"
#include "ui/controls/engine_editor_view.h"
#include "ui/controls/place_list.h"

#include <algorithm>
#include <cmath>
#include <glib.h>
#include <utility>
#include <variant>

namespace {
  namespace incant = luciole::incant;
  namespace request = luciole::incant::request;
  using incant::Direction;
  using incant::MoveUnit;

  bool letter(std::uint32_t sym, char lower) {
    return sym == static_cast<std::uint32_t>(lower) || sym == static_cast<std::uint32_t>(lower - 'a' + 'A');
  }

  // A character a key types: printable, not DEL and within Unicode.
  bool typed(std::uint32_t utf32) { return utf32 >= 0x20U && utf32 != 0x7FU && g_unichar_validate(utf32) != FALSE; }

  std::string utf8(std::uint32_t codePoint) {
    std::string out(6, '\0');
    out.resize(static_cast<std::size_t>(g_unichar_to_utf8(codePoint, out.data())));
    return out;
  }
} // namespace

bool EngineEditorView::key(const InputArea::KeyData& key) {
  if (!visible()) {
    return false;
  }
  if (m_pointer && (key.sym == XKB_KEY_Control_L || key.sym == XKB_KEY_Control_R)) {
    point(m_pointer, key.pressed);
  }
  if (!key.pressed || KeySymbol::isModifier(key.sym)) {
    return false;
  }
  // Folded lines are passed over from where the caret is, which is known once the motions before are answered.
  const bool vertical = KeySymbol::isUp(key.sym)
      || KeySymbol::isDown(key.sym)
      || KeySymbol::isPageUp(key.sym)
      || KeySymbol::isPageDown(key.sym);
  if (!m_text.settled() && (m_escaping || m_heldKeys > 0 || (vertical && m_lineRows.hidesAny()))) {
    hold(key);
    return true;
  }
  return heldKey(key);
}

void EngineEditorView::hold(const InputArea::KeyData& key) {
  ++m_heldKeys;
  whenSettled([this, key] {
    --m_heldKeys;
    (void)heldKey(key);
  });
}

bool EngineEditorView::heldKey(const InputArea::KeyData& key) {
  if (m_places != nullptr) {
    m_places->key(key);
    return true;
  }
  if (completionKey(key)) {
    return true;
  }
  if (!key.preedit && extensionKey(key)) {
    return true;
  }
  constexpr auto kChord = KeyMod::Ctrl | KeyMod::Alt;
  if (key.sym == XKB_KEY_minus && (key.modifiers & (kChord | KeyMod::Super | KeyMod::Shift)) == kChord) {
    goBack();
    return true;
  }
  if ((key.modifiers & (KeyMod::Alt | KeyMod::Super)) != 0) {
    return false;
  }
  const bool ctrl = (key.modifiers & KeyMod::Ctrl) != 0;
  const bool shift = (key.modifiers & KeyMod::Shift) != 0;
  const bool saves = ctrl && !shift && letter(key.sym, 's');
  if (!saves && findKey(key, ctrl, shift)) {
    return true;
  }
  if (key.preedit) {
    if (ctrl || !typed(key.utf32)) {
      return false;
    }
    auto text = utf8(key.utf32);
    const auto size = text.size();
    setComposing(std::move(text), size); // a dead key's preview
    return true;
  }
  setComposing({}, 0);
  if (ctrl && !shift && letter(key.sym, 's')) {
    if (hooks.saveRequested) {
      hooks.saveRequested();
    }
    return true;
  }
  if (!ctrl && !shift && KeySymbol::isEscape(key.sym)) {
    return escape();
  }
  if (!ctrl && key.sym == XKB_KEY_F12) {
    shift ? findUses() : followCaret();
    return true;
  }
  if (!ctrl && !shift && key.sym == XKB_KEY_F2 && renames()) {
    renameName();
    return true;
  }
  if (ctrl && shift && letter(key.sym, 'o')) {
    openOutline();
    return true;
  }
  if (ctrl && !shift && letter(key.sym, 'g') && goesToLines()) {
    openGoToLine();
    return true;
  }
  return editKey(key, ctrl, shift) || moveKey(key.sym, ctrl, shift);
}

bool EngineEditorView::escape() {
  // How many carets there are, and where, is known once every motion is answered.
  m_escaping = !m_text.settled();
  if (m_escaping) {
    whenSettled([this] {
      m_escaping = false;
      (void)escape();
    });
    return true;
  }
  if (rows().selections.size() > 1) {
    // The one that moved last stays, as a plain caret.
    const auto at = caretPosition().value_or(rows().selections.front().head);
    act(request::select({{.anchor = at, .head = at}}), false);
    return true;
  }
  if (m_find) {
    closeFind();
    return true;
  }
  if (hooks.escape) {
    hooks.escape();
  }
  return true;
}

bool EngineEditorView::editKey(const InputArea::KeyData& key, bool ctrl, bool shift) {
  const auto sym = key.sym;
  if (ctrl && letter(sym, 'z')) {
    act(shift ? request::redo() : request::undo(), true);
  } else if (ctrl && !shift && letter(sym, 'y')) {
    act(request::redo(), true);
  } else if (ctrl && !shift && letter(sym, 'a')) {
    selectAll();
  } else if (ctrl && !shift && letter(sym, 'd') && selectsNext()) {
    selectNext();
  } else if (ctrl && !shift && (letter(sym, 'c') || KeySymbol::isInsert(sym))) {
    copy(false);
  } else if ((ctrl && !shift && letter(sym, 'x')) || (!ctrl && shift && KeySymbol::isDelete(sym))) {
    copy(true);
  } else if ((ctrl && !shift && letter(sym, 'v')) || (!ctrl && shift && KeySymbol::isInsert(sym))) {
    paste();
  } else if (ctrl && shift && (sym == XKB_KEY_bracketleft || sym == XKB_KEY_braceleft)) {
    fold();
  } else if (ctrl && shift && (sym == XKB_KEY_bracketright || sym == XKB_KEY_braceright)) {
    unfold();
  } else if (ctrl && (sym == XKB_KEY_slash || sym == XKB_KEY_KP_Divide)) {
    act(request::lines(incant::LineAction::ToggleComment), true);
  } else if (KeySymbol::isBackspace(sym) || KeySymbol::isDelete(sym)) {
    const auto direction = KeySymbol::isBackspace(sym) ? Direction::Backward : Direction::Forward;
    act(request::erase(direction, ctrl ? incant::EraseUnit::Word : incant::EraseUnit::Character), true);
  } else if (!ctrl && KeySymbol::isEnter(sym)) {
    act(request::type("\n"), true);
  } else if (!ctrl && KeySymbol::isTab(sym)) {
    const bool outward = shift || sym != XKB_KEY_Tab;
    act(request::lines(outward ? incant::LineAction::Outdent : incant::LineAction::Indent), true);
  } else if (!ctrl && typed(key.utf32)) {
    act(request::type(utf8(key.utf32)), true);
  } else {
    return false;
  }
  return true;
}

void EngineEditorView::selectAll() {
  m_nextReveal = Reveal::None; // the view stays where it is
  act(request::pick(0, incant::PickUnit::Document, false), false);
}

bool EngineEditorView::moveKey(std::uint32_t sym, bool ctrl, bool shift) {
  const auto go = [&](bool backward, MoveUnit unit, std::uint32_t count = 1) {
    act(request::move(backward ? Direction::Backward : Direction::Forward, unit, count, shift), false);
    return true;
  };
  if (KeySymbol::isLeft(sym) || KeySymbol::isRight(sym)) {
    return go(KeySymbol::isLeft(sym), ctrl ? MoveUnit::Word : MoveUnit::Character);
  }
  if (KeySymbol::isHome(sym) || KeySymbol::isEnd(sym)) {
    return go(KeySymbol::isHome(sym), ctrl ? MoveUnit::Document : MoveUnit::LineEdge);
  }
  if (ctrl) {
    return false;
  }
  // By shown lines, which are all the lines there are when none is hidden.
  const auto goLines = [&](bool up, std::uint32_t count) {
    if (m_lineRows.hidesAny() && rows().selections.size() == 1) {
      const auto from = rows().caretLine;
      const auto by = up ? -static_cast<std::int64_t>(count) : static_cast<std::int64_t>(count);
      const auto to = m_lineRows.shownAt(std::min(m_lineRows.step(from, by), rows().lineCount - 1));
      if (from != to) {
        count = up ? from - to : to - from;
      } else if (from + 1 < rows().lineCount && !up) {
        return true; // only hidden lines are left that way
      }
    }
    return go(up, MoveUnit::Line, count);
  };
  if (KeySymbol::isUp(sym) || KeySymbol::isDown(sym)) {
    return goLines(KeySymbol::isUp(sym), 1);
  }
  if (KeySymbol::isPageUp(sym) || KeySymbol::isPageDown(sym)) {
    const bool up = KeySymbol::isPageUp(sym);
    const double high = std::max(1, cellHeight());
    const double page = std::max(1.0, std::floor((m_viewportHeight * m_scale) / high) - 1);
    scrollToDevice(m_left, m_top + ((up ? -page : page) * high));
    return goLines(up, static_cast<std::uint32_t>(page));
  }
  return false;
}

void EngineEditorView::copy(bool cut) {
  const bool plain = std::ranges::all_of(rows().selections, &incant::Selection::empty);
  if (m_text.settled() && plain) {
    return;
  }
  m_text.ask(request::copy(), [this, alive = std::weak_ptr<int>(m_alive)](incant::Reply reply) {
    auto* copied = std::get_if<incant::Copied>(&reply);
    if (!alive.expired() && copied != nullptr && !copied->wholeLines) {
      m_clipboard.setClipboardText(std::move(copied->text));
    }
  });
  if (cut) {
    act(request::insert({}), true); // takes away what is selected, and nothing at a plain caret
  }
}

void EngineEditorView::paste() {
  const auto revision = m_text.revision();
  const auto losses = m_focusLosses;
  m_clipboard.requestClipboardText([this, alive = std::weak_ptr<int>(m_alive), revision,
                                    losses](std::optional<std::string> text) {
    if (alive.expired() || !text) {
      return;
    }
    std::erase(*text, '\0'); // no text has one
    if (text->empty() || revision != m_text.revision() || losses != m_focusLosses || !m_area->focused() || !visible()) {
      return; // the text or the focus changed while the clipboard answered
    }
    setComposing({}, 0);
    act(request::insert(*text), true);
  });
}
