#include "app/page/preview_edit_controller.h"
#include "app/page/preview_edit_engine.h"
#include "app/page/preview_edit_keys.h"
#include "core/input/key_modifiers.h"
#include "core/input/key_symbols.h"
#include "i18n/i18n.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <format>
#include <optional>
#include <string>

// What is typed while the editor waits for an answer, a dialog or another file. It stands in one line with the editor's
// own keys and commands, and never goes to the file list: that would open, rename or remove files.
namespace luciole {
  namespace {
    constexpr std::uint32_t kChord = KeyMod::Ctrl | KeyMod::Alt | KeyMod::Super | KeyMod::Shift;
    // So long the bar says that a command led nowhere or that keys were dropped, whatever is typed, and on until
    // nothing was typed for a while: the user may be typing for the other file.
    constexpr auto kReadable = std::chrono::seconds(3);
    constexpr auto kPause = std::chrono::seconds(1);
  } // namespace

  void PreviewEditController::waitForEditor() {
    heard(); // what the bar says is of something before this
    m_editorComes = m_line->turn();
    m_lags = true; // until it is there, whatever it is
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
    endHold();
    m_takesKeyboard = false;
    dropAwaited();
  }

  void PreviewEditController::dropAwaited() {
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

  // A key that leaves or saves while it is given has behind it what was typed after it, which is not of this text.
  bool PreviewEditController::typedHere() const { return !m_line->gives() && m_line->owes() && !m_editorComes; }

  void PreviewEditController::countTyped() {
    if (typedHere()) {
      m_typedAhead = true;
      (void)m_gate.setDirty(true);
    }
  }

  void PreviewEditController::takeTyped() {
    if (!m_session || typedHere() || !std::exchange(m_typedAhead, false)) {
      return;
    }
    (void)m_gate.setDirty(m_session->modified() || (copyWritten() && m_copied->asked));
    if (m_gate.asking() && !m_gate.dirty() && !m_gate.saving()) {
      apply(m_gate.answer(editing::Answer::Save)); // nothing came of them: what waited for the answer goes on
    } else {
      refresh();
    }
  }

  bool PreviewEditController::asksNow() const {
    const bool answered = m_editorComes && (m_noChosen || m_gate.saving());
    return (m_question == QuestionState::Shown && !answered) || replaceQuestionShown();
  }

  void PreviewEditController::heard() {
    const auto now = std::chrono::steady_clock::now();
    if (now < m_remarkStays) {
      m_remarkStays = std::max(m_remarkStays, now + kPause);
    } else if (!std::exchange(m_remark, {}).empty()) {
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
    if (m_hooks.lateKey ? m_hooks.lateKey(key) : textFocused() && (this->key(key), true)) {
      return true;
    }
    return leaving() && this->key(key);
  }

  bool PreviewEditController::lateText(const TextInputEdit& edit) {
    if (m_hooks.lateText && m_hooks.lateText(edit)) {
      return true;
    }
    // A view out of sight takes no text.
    const auto* const area = leaving() && m_editorNode != nullptr && m_editorShown ? m_session->focusArea() : nullptr;
    auto* const client = area != nullptr ? area->textInputClient() : nullptr;
    if (client == nullptr) {
      return false;
    }
    client->textInputApplyEdit(edit);
    return true;
  }

  void PreviewEditController::remark(const std::string& sentence) {
    m_remark = withUnread(sentence);
    refresh();
    m_hooks.frameNeeded();
  }

  bool PreviewEditController::tellsOfLost(const std::string& sentence) {
    return sentence.contains(i18n::tr("editing.keys.given-up")) || sentence.contains(i18n::tr("editing.keys.dropped"));
  }

  std::string PreviewEditController::withUnread(const std::string& sentence) const {
    const bool unread = std::chrono::steady_clock::now() < m_remarkStays && tellsOfLost(m_remark);
    return unread && !tellsOfLost(sentence) ? sentence + " " + i18n::tr("editing.keys.given-up") : sentence;
  }

  void PreviewEditController::tellOfLost() {
    const auto dropped = i18n::tr("editing.keys.dropped");
    const auto givenUp = i18n::tr("editing.keys.given-up");
    if (m_remark.empty()) {
      remark(givenUp);
    } else if (m_remark != givenUp && !m_remark.contains(dropped)) {
      auto reason = m_remark;
      if (const auto before = " " + givenUp; reason.ends_with(before)) {
        reason.resize(reason.size() - before.size()); // which goes for these keys as well
      }
      staysHere(std::format("{} {}", reason, dropped)); // where what is typed next goes
    }
    m_remarkStays = std::chrono::steady_clock::now() + kReadable;
  }

  bool PreviewEditController::opensWindow() {
    if (!m_hooks.mayOpen || m_hooks.mayOpen()) {
      return true;
    }
    m_line->turn().giveUp();
    return false;
  }

  void PreviewEditController::staysHere(const std::string& sentence) {
    const auto still = m_session ? " " + i18n::tr("editing.target.still-in", "name", m_name) : std::string();
    remark(sentence.ends_with(still) ? sentence : sentence + still);
    m_remarkStays = std::chrono::steady_clock::now() + kReadable;
  }

  void PreviewEditController::goesNowhere(const std::string& sentence) {
    m_remark = withUnread(sentence);
    stopWaiting(); // which tells of dropped keys as well
    staysHere(m_remark);
  }
} // namespace luciole
