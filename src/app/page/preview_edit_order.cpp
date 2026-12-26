#include "app/page/preview_edit_controller.h"
#include "app/page/preview_edit_engine.h"
#include "app/page/preview_edit_keys.h"
#include "core/input/key_modifiers.h"
#include "core/input/key_symbols.h"
#include "i18n/i18n.h"

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

// What is typed while the editor waits for an answer, a dialog or another file. It stands in one line with the editor's
// own keys and commands, and never goes to the file list: that would open, rename or remove files.
namespace luciole {
  namespace {
    constexpr std::uint32_t kChord = KeyMod::Ctrl | KeyMod::Alt | KeyMod::Super | KeyMod::Shift;
  }

  void PreviewEditController::waitForEditor() {
    m_editorComes = m_line->turn();
    if (m_hooks.awaited) {
      m_hooks.awaited();
    }
  }

  void PreviewEditController::stopWaiting() {
    if (const auto turn = std::exchange(m_editorComes, std::nullopt)) {
      turn->giveUp();
    }
  }

  void PreviewEditController::stay() {
    m_destination.reset();
    if (const auto looks = std::exchange(m_looksAhead, std::nullopt)) {
      looks->cancel();
    }
    if (m_opening) {
      m_opening->cancel();
      m_opening.reset();
      m_engineOpening.reset();
    }
    stopWaiting();
    refresh();
  }

  bool PreviewEditController::waitsForEditor() {
    const bool late = m_destination && std::chrono::steady_clock::now() >= m_destination->until;
    if (m_editorComes && (!m_editorComes->valid() || (late && !m_opening))) {
      stopWaiting();
    }
    return m_editorComes.has_value();
  }

  bool PreviewEditController::asksNow() const {
    const bool answered = m_editorComes && (m_noChosen || m_gate.saving());
    return (m_question == QuestionState::Shown && !answered) || replaceQuestionShown();
  }

  void PreviewEditController::heard() {
    if (std::chrono::steady_clock::now() >= m_remarkStays && !std::exchange(m_remark, {}).empty()) {
      refresh();
    }
  }

  bool PreviewEditController::keepsText(const TextInputEdit& edit) {
    return !asksNow() && waitsForEditor() && m_line->keeps(edit);
  }

  bool PreviewEditController::keeps(const InputArea::KeyData& key, bool popup) {
    if (!key.pressed || KeySymbol::isModifier(key.sym)) {
      return false;
    }
    const bool waits = waitsForEditor();
    if (asksNow()) {
      return false;
    }
    if (const auto listed = popup && !m_line->waits() ? m_declarationListed.lock() : nullptr) {
      // A search may take long, so it can be ended, and what it has found be chosen, before it is through.
      const bool chooses = KeySymbol::isEnter(key.sym)
          || KeySymbol::isUp(key.sym)
          || KeySymbol::isDown(key.sym)
          || KeySymbol::isPageUp(key.sym)
          || KeySymbol::isPageDown(key.sym);
      if (KeySymbol::isEscape(key.sym) || (*listed && chooses)) {
        return false;
      }
    }
    // A folder or a view that the user asks for now ends it.
    if (waits && !popup && leavesEditedFile(key.sym, key.modifiers)) {
      stay();
      return false;
    }
    // It can be ended, as long as nothing was typed for it.
    if (waits
        && !popup
        && (m_destination || m_opening || m_looksAhead)
        && !m_line->waits()
        && KeySymbol::isEscape(key.sym)
        && (key.modifiers & kChord) == 0) {
      stay();
      return true;
    }
    return (popup || waits || textFocused()) && m_line->keeps(key);
  }

  bool PreviewEditController::late(const InputArea::KeyData& key) {
    if (m_hooks.lateKey) {
      return m_hooks.lateKey(key);
    }
    return textFocused() && (this->key(key), true);
  }

  void PreviewEditController::remark(const std::string& sentence) {
    m_remark = sentence;
    refresh();
    m_hooks.frameNeeded();
  }
} // namespace luciole
