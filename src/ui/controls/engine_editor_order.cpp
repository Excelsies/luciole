#include "core/deferred_call.h"
#include "core/input/key_modifiers.h"
#include "core/input/key_symbols.h"
#include "i18n/i18n.h"
#include "ui/controls/engine_editor_completion.h"
#include "ui/controls/engine_editor_folds.h"
#include "ui/controls/find_bar.h"

#include <memory>
#include <utility>

// The order in which keys and commands are done, and what they wait for. A new command is one more function that takes
// a Turn: it comes to the line through inLine() or a key, and can neither act nor open a list without the turn.
namespace incant = luciole::incant;

void EngineEditorView::act(const Turn& turn, incant::Request request, bool edits) {
  if (turn.valid() && !sayClosed()) {
    send(std::move(request), edits);
  }
}

void EngineEditorView::send(incant::Request request, bool edits) {
  m_inputMethodAnswers += m_inputMethodEdit ? 1 : 0;
  completionSends(request, edits);
  if (edits) {
    m_text.edit(std::move(request));
  } else {
    m_text.move(std::move(request));
  }
  completionSent();
}

void EngineEditorView::inLine(std::move_only_function<void(Turn turn)> step) {
  m_line->run([this, alive = std::weak_ptr<int>(m_alive), step = std::move(step)](Turn turn) mutable {
    if (!alive.expired()) {
      whenCalm(std::move(turn), std::move(step));
    }
  });
}

void EngineEditorView::inLine(Command command) {
  inLine([this, command](const Turn& turn) { (this->*command)(turn); });
}

bool EngineEditorView::findOwes() const {
  // A pattern may take seconds; what needs its matches waits for them itself.
  return m_find && m_find->waiting && !m_find->bar->options().pattern;
}

bool EngineEditorView::namesOwed() const { return m_completion && m_completion->waiting && !m_completion->byItself; }

bool EngineEditorView::calm() const {
  return m_text.closed()
      || (m_text.settled()
          && (!m_folds || (m_folds->anchors.settled() && m_folds->waiting.empty()))
          && !findOwes()
          && !namesOwed()
          && !m_listOwed
          && !layoutOwed());
}

void EngineEditorView::whenCalm(Turn turn, std::move_only_function<void(Turn turn)> step) {
  if (m_waiting.empty() && calm()) {
    step(std::move(turn));
    return;
  }
  m_waiting.push_back({.turn = std::move(turn), .step = std::move(step)});
  // Once the text is closed no answer comes; it then drops this.
  auto last = std::shared_ptr<void>(nullptr, [this, alive = std::weak_ptr<int>(m_alive)](void*) {
    if (!alive.expired()) {
      calmer();
    }
  });
  m_text.whenSettled([last = std::move(last)] {});
}

void EngineEditorView::calmer() {
  if (m_waiting.empty() || std::exchange(m_looksForCalm, true)) {
    return;
  }
  // Once everything that follows from the answer is done, which may ask anew.
  DeferredCall::callLater([this, alive = std::weak_ptr<int>(m_alive)] {
    if (alive.expired()) {
      return;
    }
    m_looksForCalm = false;
    seekLayout();
    if (!calm()) {
      return;
    }
    for (auto& [turn, step] : std::exchange(m_waiting, {})) {
      if (!alive.expired() && turn.valid()) {
        whenCalm(std::move(turn), std::move(step));
      }
    }
  });
}

bool EngineEditorView::hangsOnAnswers(const InputArea::KeyData& key) const {
  const auto sym = key.sym;
  const bool ctrl = (key.modifiers & KeyMod::Ctrl) != 0;
  if ((key.modifiers & (KeyMod::Alt | KeyMod::Super)) != 0) {
    return true;
  }
  const bool types = key.preedit || (!ctrl && key.utf32 >= 0x20U && key.utf32 != 0x7FU);
  const bool erases = KeySymbol::isBackspace(sym) || KeySymbol::isDelete(sym);
  const bool alongLine =
      KeySymbol::isLeft(sym) || KeySymbol::isRight(sym) || KeySymbol::isHome(sym) || KeySymbol::isEnd(sym);
  const bool saves = ctrl && (key.modifiers & KeyMod::Shift) == 0 && (sym == 's' || sym == 'S');
  if (saves && m_places == nullptr) {
    return false; // the text as it is once what was sent before is done
  }
  if (&keyArea() != m_area) {
    return !types && !erases && !alongLine; // which the field does by itself
  }
  if (m_places != nullptr) {
    return true;
  }
  if (types) {
    return false;
  }
  if (namesOwed()) {
    return true;
  }
  const bool cuts = !ctrl && (key.modifiers & KeyMod::Shift) != 0 && KeySymbol::isDelete(sym);
  if (erases && !cuts) {
    return false;
  }
  const bool vertical =
      KeySymbol::isUp(sym) || KeySymbol::isDown(sym) || KeySymbol::isPageUp(sym) || KeySymbol::isPageDown(sym);
  if (alongLine || vertical) {
    // Lines a fold hides are passed over from where the caret is, and a caret that gets into them opens it. The rows
    // of a layout are the engine's once it was asked for them.
    return layoutOwed() || (m_folds && (!m_folds->closed.empty() || !m_folds->anchors.settled()));
  }
  const bool undoes = ctrl && (sym == 'z' || sym == 'Z' || sym == 'y' || sym == 'Y');
  const bool comments = ctrl && (sym == XKB_KEY_slash || sym == XKB_KEY_KP_Divide);
  return !undoes && !comments && (ctrl || (!KeySymbol::isEnter(sym) && !KeySymbol::isTab(sym)));
}

void EngineEditorView::say(const std::string& sentence) const {
  if (hooks.said) {
    hooks.said(sentence);
  }
}

bool EngineEditorView::sayClosed() const {
  if (m_text.closed()) {
    say(i18n::tr("editing.engine.stopped"));
  }
  return m_text.closed();
}
