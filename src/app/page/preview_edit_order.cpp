#include "app/page/preview_edit_controller.h"
#include "app/page/preview_edit_engine.h"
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

  void PreviewEditController::waitForEditor() { m_editorComes = m_line->turn(); }

  void PreviewEditController::stopWaiting() {
    if (const auto turn = std::exchange(m_editorComes, std::nullopt)) {
      turn->giveUp();
    }
  }

  // The file that was to be edited is only shown.
  void PreviewEditController::stay() {
    m_destination.reset();
    if (m_opening) {
      m_opening->cancel();
      m_opening.reset();
      m_engineOpening.reset();
    }
    stopWaiting();
    refresh();
  }

  void PreviewEditController::pressed() { stopWaiting(); }

  bool PreviewEditController::keeps(const InputArea::KeyData& key, bool popup) {
    if (!key.pressed || KeySymbol::isModifier(key.sym)) {
      return false;
    }
    if (!popup && !std::exchange(m_remark, {}).empty()) {
      refresh();
    }
    const bool late = m_destination && std::chrono::steady_clock::now() >= m_destination->until;
    if (m_editorComes && (!m_editorComes->valid() || (late && !m_opening))) {
      stopWaiting();
    }
    if (m_question == QuestionState::Shown || m_replaceQuestion == QuestionState::Shown) {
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
    // It can be ended, as long as nothing was typed for it.
    if (m_editorComes
        && (m_destination || m_opening)
        && !m_line->waits()
        && KeySymbol::isEscape(key.sym)
        && (key.modifiers & kChord) == 0) {
      stay();
      return true;
    }
    return (popup || m_editorComes || textFocused()) && m_line->keeps(key);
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
