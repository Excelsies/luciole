#include "core/input/key_modifiers.h"
#include "core/input/key_symbols.h"
#include "core/text_clipboard.h"
#include "i18n/i18n.h"
#include "ui/controls/engine_editor_view.h"
#include "ui/controls/find_bar.h"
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
  if (m_line->keeps(key)) {
    return true;
  }
  const auto turn = m_line->turn();
  if (hangsOnAnswers(key) && !calm()) {
    m_line->waitsItself();
    whenCalm(turn, [this, key](const Turn& /*turn*/) { m_line->give(key); });
    return true;
  }
  return take(turn, key);
}

bool EngineEditorView::take(const Turn& turn, const InputArea::KeyData& key) {
  if (m_places != nullptr) {
    m_places->key(key);
    return true;
  }
  const bool ctrl = (key.modifiers & KeyMod::Ctrl) != 0;
  const bool shift = (key.modifiers & KeyMod::Shift) != 0;
  const bool chord = (key.modifiers & (KeyMod::Alt | KeyMod::Super)) != 0;
  const bool saves = !chord && ctrl && !shift && letter(key.sym, 's');
  // A field of the find bar has all keys but these two while it has the keyboard.
  const bool inField = m_find && m_find->bar->focused() != nullptr;
  if (inField && !saves && !chord) {
    return findKey(turn, key, ctrl, shift);
  }
  if (!inField && !key.preedit && (namesKey(key) || extensionKey(key))) {
    return true;
  }
  if (key.sym == XKB_KEY_minus && ctrl && !shift && (key.modifiers & KeyMod::Super) == 0 && chord) {
    goBack(turn);
    return true;
  }
  if (chord) {
    return false;
  }
  if (!saves && findKey(turn, key, ctrl, shift)) {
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
  if (!m_composing.empty() && KeySymbol::isEscape(key.sym)) {
    setComposing({}, 0); // which is all it ends
    return true;
  }
  setComposing({}, 0);
  return commandKey(turn, key, ctrl, shift) || editKey(turn, key, ctrl, shift) || moveKey(turn, key.sym, ctrl, shift);
}

bool EngineEditorView::commandKey(const Turn& turn, const InputArea::KeyData& key, bool ctrl, bool shift) {
  const auto sym = key.sym;
  if (ctrl && !shift && letter(sym, 's')) {
    if (hooks.saveRequested) {
      hooks.saveRequested();
    }
  } else if (!ctrl && !shift && KeySymbol::isEscape(sym)) {
    escape(turn);
  } else if (!ctrl && sym == XKB_KEY_F12) {
    shift ? findUses(turn) : followCaret(turn);
  } else if (!ctrl && !shift && sym == XKB_KEY_F2 && renames()) {
    renameName(turn);
  } else if (ctrl && shift && letter(sym, 'o')) {
    openOutline(turn);
  } else if (ctrl && !shift && letter(sym, 'g') && goesToLines()) {
    openGoToLine(turn);
  } else if (ctrl && !shift && sym == XKB_KEY_space && completes()) {
    completeName(turn);
  } else if (!ctrl && hooks.menuWanted && (sym == XKB_KEY_Menu || (shift && sym == XKB_KEY_F10))) {
    openMenuAtCaret(turn);
    // Some keyboards have the brackets on their third level, where Shift gives another character.
  } else if (ctrl && (sym == XKB_KEY_bracketleft || sym == XKB_KEY_braceleft)) {
    foldAtCaret(turn);
  } else if (ctrl && (sym == XKB_KEY_bracketright || sym == XKB_KEY_braceright)) {
    unfoldAtCaret(turn);
  } else {
    return false;
  }
  return true;
}

void EngineEditorView::escape(const Turn& turn) {
  if (rows().selections.size() > 1) {
    // The one that moved last stays, as a plain caret.
    const auto at = caretAnywhere();
    act(turn, request::select({{.anchor = at, .head = at}}), false);
  } else if (m_find) {
    closeFind();
  } else if (hooks.escape) {
    hooks.escape();
  }
}

bool EngineEditorView::editKey(const Turn& turn, const InputArea::KeyData& key, bool ctrl, bool shift) {
  const auto sym = key.sym;
  if (ctrl && letter(sym, 'z')) {
    act(turn, shift ? request::redo() : request::undo(), true);
  } else if (ctrl && !shift && letter(sym, 'y')) {
    act(turn, request::redo(), true);
  } else if (ctrl && !shift && letter(sym, 'a')) {
    selectAll(turn);
  } else if (ctrl && !shift && letter(sym, 'd') && selectsNext()) {
    selectNext(turn);
  } else if (ctrl && !shift && (letter(sym, 'c') || KeySymbol::isInsert(sym))) {
    copy(turn);
  } else if ((ctrl && !shift && letter(sym, 'x')) || (!ctrl && shift && KeySymbol::isDelete(sym))) {
    cut(turn);
  } else if ((ctrl && !shift && letter(sym, 'v')) || (!ctrl && shift && KeySymbol::isInsert(sym))) {
    paste(turn);
  } else if (ctrl && (sym == XKB_KEY_slash || sym == XKB_KEY_KP_Divide)) {
    act(turn, request::lines(incant::LineAction::ToggleComment), true);
  } else if (KeySymbol::isBackspace(sym) || KeySymbol::isDelete(sym)) {
    const auto direction = KeySymbol::isBackspace(sym) ? Direction::Backward : Direction::Forward;
    act(turn, request::erase(direction, ctrl ? incant::EraseUnit::Word : incant::EraseUnit::Character), true);
  } else if (!ctrl && KeySymbol::isEnter(sym)) {
    act(turn, request::type("\n"), true);
  } else if (!ctrl && KeySymbol::isTab(sym)) {
    const bool outward = shift || sym != XKB_KEY_Tab;
    act(turn, request::lines(outward ? incant::LineAction::Outdent : incant::LineAction::Indent), true);
  } else if (!ctrl && typed(key.utf32)) {
    act(turn, request::type(utf8(key.utf32)), true);
  } else {
    return false;
  }
  return true;
}

void EngineEditorView::selectAll(const Turn& turn) {
  m_nextReveal = Reveal::None; // the view stays where it is
  act(turn, request::pick(0, incant::PickUnit::Document, false), false);
}

bool EngineEditorView::moveKey(const Turn& turn, std::uint32_t sym, bool ctrl, bool shift) {
  const auto go = [&](bool backward, MoveUnit unit, std::uint32_t count = 1) {
    act(turn, request::move(backward ? Direction::Backward : Direction::Forward, unit, count, shift), false);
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
    if (!wantsLayout() && m_lineRows.hidesAny() && rows().selections.size() == 1) {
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

void EngineEditorView::copyThen(Turn turn, std::move_only_function<void()> done) {
  if (std::ranges::all_of(rows().selections, &incant::Selection::empty) || sayClosed()) {
    return;
  }
  // The turn lasts until the clipboard has it, so that a paste right after this gets it.
  m_text.ask(
      request::copy(),
      [this, alive = std::weak_ptr<int>(m_alive), turn = std::move(turn),
       done = std::move(done)](incant::Reply reply) mutable {
        auto* copied = std::get_if<incant::Copied>(&reply);
        if (!alive.expired() && copied != nullptr && !copied->wholeLines) {
          m_clipboard.setClipboardText(std::move(copied->text));
          done();
        }
      }
  );
}

void EngineEditorView::copy(const Turn& turn) {
  copyThen(turn, [] {});
}

void EngineEditorView::cut(const Turn& turn) {
  const bool takes = !std::ranges::all_of(rows().selections, &incant::Selection::empty) && !m_text.closed();
  copyThen(turn, [this, turn] { act(turn, request::insert({}), true); });
  if (takes) {
    m_line->waitsForText(); // what leaves the text is owed to it until then, as a key would be
  }
}

void EngineEditorView::paste(const Turn& turn) {
  const auto losses = m_focusLosses;
  const auto answered = std::make_shared<bool>(false);
  m_clipboard.requestClipboardText([this, alive = std::weak_ptr<int>(m_alive), turn = turn, losses,
                                    answered](std::optional<std::string> text) {
    *answered = true;
    if (!text) {
      return;
    }
    std::erase(*text, '\0'); // no text has one
    if (text->empty()) {
      return;
    }
    if (alive.expired()) {
      turn.giveUp(); // the view was taken away, and the line says that it was dropped
      return;
    }
    const bool elsewhere = losses != m_focusLosses || !m_area->focused() || !visible();
    if (elsewhere && !(hooks.leaving && hooks.leaving())) {
      say(i18n::tr("editing.keys.given-up")); // the keyboard went elsewhere while the clipboard answered
      return;
    }
    setComposing({}, 0);
    act(turn, request::insert(*text), true);
  });
  // What a paste brings is owed to the text for as long as a key would be.
  if (!*answered) {
    m_line->waitsForText();
  }
}
