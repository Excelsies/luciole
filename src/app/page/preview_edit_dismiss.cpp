#include "app/page/preview_edit_controller.h"
#include "core/deferred_call.h"

#include <utility>

// Leaving a file that is edited, and what closing the question about it without a choice means.
namespace luciole {
  void PreviewEditController::noteRequest(bool dismissCancels) {
    if (!m_gate.asking() && m_gate.pending() == 0) {
      m_cancelLeaves = false;
    }
    m_cancelLeaves = m_cancelLeaves || dismissCancels;
  }

  bool PreviewEditController::dismissCancelsLeave() {
    const bool chosen = std::exchange(m_noChosen, false);
    if (chosen || !m_cancelLeaves) {
      return false;
    }
    if (m_gate.cancel().refusal == editing::Refusal::SaveRunning) {
      m_question = QuestionState::Wanted; // closed while its save runs: no answer, it comes back
      return true;
    }
    m_leaving = false;
    m_cancelLeaves = false;
    m_stops = false; // a later leave is not the user's own stop
    // The changes are still unsaved, so each waiting request gives up, the page's own leave and Stop Editing too.
    for (auto& resume : std::exchange(m_resumes, {})) {
      DeferredCall::callLater(std::move(resume));
    }
    // The list and the editor must name the same file again, or the next frame asks about leaving it once more.
    if (m_file && !m_hooks.select(*m_file)) {
      m_holding = true;
    }
    refresh();
    return true;
  }

  bool PreviewEditController::leave(std::function<void()> resume, bool dismissCancels) {
    if (!m_session) {
      return true;
    }
    requestLeave(dismissCancels);
    if (!m_session) {
      return true; // nothing was unsaved: the editor closed at once
    }
    m_resumes.push_back(std::move(resume));
    return false;
  }

  void PreviewEditController::requestLeave(bool dismissCancels) {
    if (!m_session) {
      return;
    }
    noteRequest(dismissCancels);
    countTyped();
    if (!m_leaving) {
      settle();
      m_leaving = true;
      apply(m_gate.leave());
    }
  }
} // namespace luciole
