#include "ui/controls/engine_editor_completion.h"

#include "core/input/key_modifiers.h"
#include "core/input/key_symbols.h"
#include "ui/controls/drop_later.h"
#include "ui/controls/name_list.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <variant>

// The names that may be meant at the caret. What is typed narrows them at once, so what Enter takes always starts with
// what is in the text, and the engine is asked again for those it left out.
namespace {
  namespace incant = luciole::incant;
  namespace request = luciole::incant::request;

  // Whether it may go on in a name of some language. Which one it does the engine tells.
  bool namelike(std::string_view text) {
    return !text.empty() && std::ranges::all_of(text, [](unsigned char c) {
      return c >= 0x80
          || (c >= '0' && c <= '9')
          || (c >= 'a' && c <= 'z')
          || (c >= 'A' && c <= 'Z')
          || std::string_view("_$-@#").contains(static_cast<char>(c));
    });
  }

  // The text of a request that types, without the length before it.
  std::string_view typedText(const incant::Request& request) {
    constexpr std::size_t kLength = 4;
    return request.operation == request::kType ? std::string_view(request.fields).substr(kLength) : std::string_view();
  }

  bool erasesCharacter(const incant::Request& wanted) {
    static const auto kBackspace = request::erase(incant::Direction::Backward, incant::EraseUnit::Character);
    return wanted.operation == kBackspace.operation && wanted.fields == kBackspace.fields;
  }

  void dropLastCharacter(std::string& text) {
    // At most three continuation bytes, and the byte they follow.
    while (!text.empty() && (static_cast<unsigned char>(text.back()) & 0xC0U) == 0x80U) {
      text.pop_back();
    }
    if (!text.empty()) {
      text.pop_back();
    }
  }
} // namespace

EngineEditorView::Completion& EngineEditorView::completion() {
  if (!m_completion) {
    m_completion = std::make_unique<Completion>();
  }
  return *m_completion;
}

bool EngineEditorView::completes() const {
  return m_text.offers(request::kComplete) && m_text.offers(request::kPutName);
}

const luciole::NameList* EngineEditorView::names() const noexcept {
  return m_completion ? m_completion->list : nullptr;
}

void EngineEditorView::setCompletesWhileTyping(bool completes) {
  if (completes) {
    completion().whileTyping = true;
  } else if (m_completion && std::exchange(m_completion->whileTyping, false) && m_completion->byItself) {
    closeNames(); // a list that was asked for stays
  }
}

void EngineEditorView::completeName(const Turn& turn) {
  if (turn.valid() && !sayClosed()) {
    closeNames();
    completion().byItself = false;
    askNames(true);
  }
}

void EngineEditorView::askNames(bool withoutPart) {
  auto& c = *m_completion;
  c.pause.stop();
  c.waiting = true;
  c.revision = m_text.revision();
  whenSettled([this, question = ++c.question, withoutPart] {
    if (!m_completion || m_completion->question != question) {
      return;
    }
    const auto at = caretAnywhere();
    m_text.ask(
        request::complete(at), [this, alive = std::weak_ptr<int>(m_alive), question, withoutPart](incant::Reply reply) {
          if (alive.expired() || !m_completion || m_completion->question != question) {
            return; // the text has moved on, or the names are not wanted any more
          }
          m_completion->waiting = false;
          calmer();
          auto* names = std::get_if<incant::Names>(&reply);
          const bool current = m_completion->revision == m_text.revision() && visible();
          if (names == nullptr || !current || (names->start == names->end && !withoutPart)) {
            closeNames();
            return;
          }
          // Each starts with it, which the row may not hold in a very long line.
          const auto part = names->end - names->start;
          m_completion->start = names->start;
          m_completion->part = names->names.empty() ? std::string() : names->names.front().text.substr(0, part);
          m_completion->names = std::move(names->names);
          narrowNames();
        }
    );
  });
}

void EngineEditorView::narrowNames() {
  auto& c = *m_completion;
  std::optional<std::string> marked;
  if (c.list != nullptr && c.moved && c.list->marked()) {
    marked = c.list->item(*c.list->marked()).text;
  }
  c.shown.clear();
  std::vector<luciole::NameList::Item> items;
  std::optional<std::size_t> kept;
  std::optional<std::size_t> whole; // the name is typed already
  for (std::size_t i = 0; i < c.names.size(); ++i) {
    const auto& name = c.names[i];
    // With several carets the part at each is a name to the others.
    if (!name.text.starts_with(c.part) || (name.text == c.part && rows().selections.size() > 1)) {
      continue;
    }
    if (name.text == marked) {
      kept = items.size();
    }
    if (name.text == c.part) {
      whole = items.size();
    }
    c.shown.push_back(i);
    items.push_back({.text = name.text, .color = m_painter.color(name.kind)});
  }
  if (items.empty() || (items.size() == 1 && whole)) {
    dropNameList();
    return;
  }
  c.moved = kept.has_value();
  if (!kept && !c.byItself) {
    kept = whole.value_or(0);
  }
  if (c.list == nullptr) {
    auto list = std::make_unique<luciole::NameList>();
    list->onChosen = [this](std::size_t index) { takeName(m_line->turn(), index); };
    list->onDismissed = [this] { closeNames(); };
    c.list = static_cast<luciole::NameList*>(addChild(std::move(list)));
    if (m_reveal == Reveal::None) {
      m_reveal = Reveal::Near; // the caret may have been scrolled away
      m_dirty = true;
    }
  }
  c.list->show(std::move(items), kept);
  markLayoutDirty();
  needFrame();
}

void EngineEditorView::takeName(const Turn& turn, std::size_t index) {
  const auto name = m_completion->names.at(m_completion->shown.at(index)).text;
  const bool typed = name == m_completion->part;
  closeNames();
  if (!typed) {
    act(turn, request::putChosen(name), true);
  }
}

void EngineEditorView::dropNameList() {
  auto& c = *m_completion;
  c.moved = false;
  if (c.list != nullptr) {
    luciole::dropLater(removeChild(std::exchange(c.list, nullptr))); // it may be what is calling
    markLayoutDirty();
    needFrame();
  }
}

void EngineEditorView::closeNames() {
  if (!m_completion) {
    return;
  }
  auto& c = *m_completion;
  c.pause.stop();
  c.waiting = false;
  calmer();
  ++c.question;
  c.part.clear();
  c.names = {};
  c.shown = {};
  dropNameList();
}

bool EngineEditorView::namesKey(const InputArea::KeyData& key) {
  if (names() == nullptr) {
    return false;
  }
  if (m_text.closed()) {
    closeNames();
    return false;
  }
  const bool marked = m_completion->list->marked().has_value();
  if (!m_composing.empty() || !m_completion->list->key(key)) {
    return false;
  }
  if (!marked) {
    // Escape closed a list that came by itself. Of several carets it leaves one all the same, as it does without the
    // list; what it does with one caret, such as to end editing, is not meant with the list in view.
    return rows().selections.size() == 1;
  }
  if (m_completion && m_completion->list != nullptr) {
    m_completion->moved = true;
  }
  return true;
}

void EngineEditorView::completionSends(const incant::Request& request, bool edits) {
  if (!m_completion) {
    return;
  }
  auto& c = *m_completion;
  const bool plain = std::ranges::all_of(rows().selections, &incant::Selection::empty);
  if (!plain && c.list != nullptr) {
    closeNames(); // what is selected goes, and the part of the name with it
  }
  const bool open = c.list != nullptr || c.waiting;
  const auto typed = edits ? typedText(request) : std::string_view();
  const bool grows = namelike(typed);
  const bool shrinks = edits && c.list != nullptr && erasesCharacter(request);
  if (!grows && !shrinks) {
    closeNames();
    return;
  }
  if (!open && !c.whileTyping) {
    return;
  }
  if (!open) {
    c.byItself = true;
  }
  if (grows) {
    c.part += typed;
  } else {
    dropLastCharacter(c.part);
  }
  if (shrinks && c.part.empty()) {
    closeNames();
    return;
  }
  if (c.list != nullptr) {
    narrowNames();
  }
  // Until the names for the new text are here those known stay. An answer on its way is for the old one.
  ++c.question;
  c.revision = m_text.revision() + 1; // the edit is about to be sent
  c.waiting = true;
  c.due = true;
}

void EngineEditorView::completionSent() {
  if (!m_completion || !std::exchange(m_completion->due, false)) {
    return;
  }
  if (m_completion->byItself) {
    m_completion->pause.start(Completion::kPause, [this] { askNames(false); });
  } else {
    askNames(false);
  }
}

void EngineEditorView::completionHeard() {
  // Something else has changed the text, such as the file taken over again.
  if (m_completion
      && (m_completion->list != nullptr || m_completion->waiting)
      && m_completion->revision != m_text.revision()) {
    closeNames();
  }
}

void EngineEditorView::layoutNames(Renderer& renderer) {
  if (names() == nullptr) {
    return;
  }
  constexpr float kEdge = 4;
  auto& list = *m_completion->list;
  const auto caret = caretRect();
  const bool inView = caret && caret->y + caret->height > 0 && caret->y < m_viewportHeight;
  const bool scrolledAway = !inView && m_reveal == Reveal::None && m_shownTop == m_top && m_text.settled();
  if (scrolledAway || m_text.closed()) {
    closeNames();
    return;
  }
  list.setVisible(inView);
  if (!inView) {
    return;
  }
  const auto size = list.sizeWithin(renderer, m_viewportWidth - (2 * kEdge), m_viewportHeight - (2 * kEdge));
  // It starts where the name does.
  const auto line = rows().caretLine;
  const auto from = rowAt(*indexOf(line)).position;
  const float x = m_completion->start < from ? caret->x : cellRect(line, m_completion->start - from).value_or(*caret).x;
  float y = caret->y + caret->height + (kEdge / 2);
  if (y + size.height > m_viewportHeight - kEdge && caret->y - size.height - (kEdge / 2) >= kEdge) {
    y = caret->y - size.height - (kEdge / 2); // over the caret's line when there is no room under it
  }
  list.setPosition(
      std::clamp(x, kEdge, std::max(kEdge, m_viewportWidth - size.width - kEdge)),
      std::clamp(y, kEdge, std::max(kEdge, m_viewportHeight - size.height - kEdge))
  );
  list.setFrameSize(size.width, size.height);
  list.layout(renderer);
}
