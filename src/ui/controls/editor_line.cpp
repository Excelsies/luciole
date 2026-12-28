#include "ui/controls/editor_line.h"

#include "core/deferred_call.h"

#include <algorithm>
#include <utility>

namespace luciole {
  struct EditorLine::Held {
    explicit Held(std::weak_ptr<EditorLine*> in) : line(std::move(in)) {}
    Held(const Held&) = delete;
    Held& operator=(const Held&) = delete;
    Held(Held&&) = delete;
    Held& operator=(Held&&) = delete;
    ~Held() {
      if (auto* const still = owner()) {
        still->ended(this);
      }
    }
    EditorLine* owner() const {
      const auto still = line.lock();
      return still ? *still : nullptr;
    }
    std::weak_ptr<EditorLine*> line;
  };

  bool EditorLine::Turn::valid() const noexcept {
    const auto* const line = m_held ? m_held->owner() : nullptr;
    return line != nullptr && line->m_held == m_held.get();
  }

  void EditorLine::Turn::giveUp() const {
    if (valid()) {
      m_held->owner()->giveUp();
    }
  }

  EditorLine::~EditorLine() {
    *m_self = nullptr; // for who holds it now
    m_patience.stop();
  }

  EditorLine::Turn EditorLine::turn() {
    if (m_held != nullptr) {
      return Turn(m_current.lock());
    }
    auto held = std::make_shared<Held>(m_self);
    m_current = held;
    m_held = held.get();
    return Turn(std::move(held));
  }

  void EditorLine::run(Step step) {
    if (idle() || m_gives) {
      step(turn());
    } else {
      add(std::move(step));
    }
  }

  bool EditorLine::keepsItem(const auto& item) {
    if (idle() || m_gives) {
      return false;
    }
    add(item);
    goOn();
    return true;
  }

  bool EditorLine::keeps(const Key& key) { return keepsItem(key); }
  bool EditorLine::keeps(const Text& text) { return keepsItem(text); }

  void EditorLine::waitsItself() {
    m_itself = true;
    if (!m_patience.active()) {
      wait();
    }
  }

  void EditorLine::waitsForText() {
    m_forText = true;
    waitsItself();
  }

  void EditorLine::add(Item next) {
    m_waiting.push_back(std::move(next));
    if (!m_patience.active()) {
      wait();
    }
  }

  void EditorLine::wait() {
    m_patience.start(m_wait, [this] { giveUp(); });
  }

  void EditorLine::ended(const Held* held) {
    if (m_held != held) {
      return; // it was given up
    }
    m_held = nullptr;
    m_itself = false;
    const bool text = std::exchange(m_forText, false);
    if (m_waiting.empty()) {
      m_patience.stop();
    }
    goOn();
    if (text && m_waiting.empty() && onEmptied) {
      onEmptied();
    }
  }

  // From the main loop: whoever ends a turn is not done yet itself, and a dialog that closes is gone by then.
  void EditorLine::goOn() {
    if (m_held != nullptr || m_waiting.empty() || std::exchange(m_goesOn, true)) {
      return;
    }
    DeferredCall::callLater([self = std::weak_ptr(m_self)] {
      if (const auto line = self.lock(); line && *line != nullptr) {
        (*line)->m_goesOn = false;
        (*line)->next();
      }
    });
  }

  void EditorLine::next() {
    if (m_held != nullptr || m_waiting.empty()) {
      return; // the turn that was taken goes on when it ends
    }
    const auto self = m_self;
    auto step = std::move(m_waiting.front());
    m_waiting.pop_front();
    const bool last = m_waiting.empty();
    if (last) {
      m_patience.stop();
    } else {
      wait();
    }
    const auto now = turn();
    m_delivers = true;
    if (auto* const key = std::get_if<Key>(&step)) {
      give(*key);
    } else if (auto* const text = std::get_if<Text>(&step)) {
      give(*text);
    } else {
      std::get<Step>(step)(now);
    }
    if (*self != nullptr) {
      m_delivers = false;
    }
    if (last && *self != nullptr && !owes() && onEmptied) {
      onEmptied();
    }
  }

  void EditorLine::give(const Key& key) { giveItem(onKey, key); }
  void EditorLine::give(const Text& text) { giveItem(onText, text); }

  void EditorLine::giveItem(const auto& to, const auto& item) {
    const auto self = m_self;
    m_itself = false; // it is done now, unless it asks for something itself
    m_forText = false;
    m_gives = true;
    const auto taker = to; // which may end the line, and itself with it
    const bool taken = taker && taker(item);
    if (*self == nullptr) {
      return; // it ended the line
    }
    m_gives = false;
    if (!taken && onGivenUp) {
      onGivenUp(1);
    }
  }

  void EditorLine::giveUp() {
    m_patience.stop();
    const auto gone = std::exchange(m_waiting, {}).size() + (std::exchange(m_itself, false) ? 1 : 0);
    m_held = nullptr;
    m_forText = false;
    if (gone == 0) {
      return;
    }
    const auto self = m_self;
    if (onGivenUp) {
      onGivenUp(gone);
    }
    if (*self != nullptr && m_waiting.empty() && onEmptied) {
      onEmptied();
    }
  }
} // namespace luciole
