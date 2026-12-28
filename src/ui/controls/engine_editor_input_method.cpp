#include "ui/controls/engine_editor_view.h"
#include "wayland/text_input_service.h"

#include <algorithm>
#include <cmath>
#include <glib.h>
#include <iterator>
#include <limits>
#include <utility>

namespace {
  namespace incant = luciole::incant;
  namespace request = luciole::incant::request;

  std::int32_t protocolInt(std::size_t value) {
    return static_cast<std::int32_t>(std::min<std::size_t>(value, std::numeric_limits<std::int32_t>::max()));
  }

  // The start of the code point at or before `byte`.
  std::size_t codePointStart(std::string_view text, std::size_t byte) {
    byte = std::min(byte, text.size());
    // Steps back over at most three continuation bytes of valid UTF-8.
    while (byte > 0 && byte < text.size() && (static_cast<unsigned char>(text[byte]) & 0xC0U) == 0x80U) {
      --byte;
    }
    return byte;
  }
} // namespace

TextInputState EngineEditorView::textInputState() const {
  TextInputState out;
  if (const auto index = caretIndex()) {
    auto line = lineAround(*index);
    const auto caret = rowAt(*index).position + caretByte() - line.position;
    out.cursor = protocolInt(std::min<std::size_t>(caret, line.text.size()));
    out.anchor = out.cursor;
    for (const auto& selection : rows().selections) {
      const bool here = selection.anchor >= line.position && selection.anchor - line.position <= line.text.size();
      if (selection.head == line.position + caret && here) {
        out.anchor = protocolInt(selection.anchor - line.position);
      }
    }
    out.surroundingText = std::move(line.text);
  }
  float x = 0;
  float y = 0;
  Node::absolutePosition(this, x, y);
  const auto caret = caretRect().value_or(LayoutRect{});
  out.cursorRectX = static_cast<std::int32_t>(std::round(x + caret.x));
  out.cursorRectY = static_cast<std::int32_t>(std::round(y + caret.y));
  out.cursorRectWidth = static_cast<std::int32_t>(std::max(1.0F, std::round(caret.width)));
  out.cursorRectHeight = static_cast<std::int32_t>(std::max(1.0F, std::round(caret.height)));
  return out;
}

void EngineEditorView::textInputApplyEdit(const TextInputEdit& edit) {
  if (!visible() || m_line->keeps(edit)) {
    return;
  }
  const auto turn = m_line->turn();
  if (!calm()) {
    // As a key: what is asked for now may open a field, and the text is for what has the keyboard then.
    if (edit.hasCommitText) {
      m_line->waitsForText();
    } else {
      m_line->waitsItself();
    }
    whenCalm(turn, [this, edit](const Turn& /*turn*/) { m_line->give(edit); });
    return;
  }
  if (m_places == nullptr) { // a list that has the keys has a field for texts, or takes none
    applyInputMethod(turn, edit);
  }
}

void EngineEditorView::applyInputMethod(const Turn& turn, const TextInputEdit& edit) {
  m_inputMethodEdit = true;
  setComposing({}, 0);
  const auto index = caretIndex();
  if (edit.hasDelete && index && (edit.deleteBeforeLength > 0 || edit.deleteAfterLength > 0)) {
    const auto line = lineAround(*index); // what the input method was told
    const auto caret = std::min<std::size_t>(rowAt(*index).position + caretByte() - line.position, line.text.size());
    const auto before = codePointStart(line.text, caret - std::min<std::size_t>(edit.deleteBeforeLength, caret));
    const auto after = codePointStart(line.text, caret + edit.deleteAfterLength);
    act(turn,
        request::select({{
            .anchor = line.position + static_cast<std::uint32_t>(before),
            .head = line.position + static_cast<std::uint32_t>(after),
        }}),
        false);
    act(turn, request::insert({}), true);
  }
  if (edit.hasCommitText && !edit.commitText.empty()) {
    // An input method passes plain keys on as commits of one character.
    const bool key = !edit.hasDelete && g_utf8_strlen(edit.commitText.data(), std::ssize(edit.commitText)) == 1;
    act(turn, key ? request::type(edit.commitText) : request::insert(edit.commitText), true);
  }
  if (edit.hasPreedit && !edit.preeditText.empty()) {
    const auto size = edit.preeditText.size();
    const auto cursor = edit.preeditCursorBegin < 0 ? size : static_cast<std::size_t>(edit.preeditCursorBegin);
    setComposing(edit.preeditText, codePointStart(edit.preeditText, std::min(cursor, size)));
  }
  m_inputMethodEdit = false;
}

void EngineEditorView::textInputResetPreedit() { setComposing({}, 0); }

void EngineEditorView::textInputActivated(TextInputService& service) { m_textInput = &service; }

void EngineEditorView::textInputDeactivated(TextInputService& service) {
  if (m_textInput == &service) {
    m_textInput = nullptr;
  }
}

void EngineEditorView::setComposing(std::string text, std::size_t cursor) {
  if (text == m_composing && cursor == m_composingCursor) {
    return;
  }
  m_composing = std::move(text);
  m_composingCursor = std::min(cursor, m_composing.size());
  if (visible()) {
    m_dirty = true;
    m_reveal = Reveal::Near;
    restartBlink();
    needFrame();
  }
}

void EngineEditorView::notifyInputMethod() {
  const bool own = m_inputMethodAnswers > 0;
  m_inputMethodAnswers = m_text.settled() ? 0 : m_inputMethodAnswers - (own ? 1 : 0);
  if (m_textInput != nullptr) {
    m_textInput->notifyClientStateChanged(this, own ? TextInputChangeCause::InputMethod : TextInputChangeCause::Other);
  }
}
