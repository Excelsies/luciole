#include "app/page/preview_edit_controller.h"
#include "core/deferred_call.h"

#include <chrono>
#include <utility>

// Leaving a file that is edited, and what closing the question about it without a choice means.
namespace luciole {
  namespace {
    // A file the list does not name again by then is gone from it.
    constexpr auto kReturns = std::chrono::seconds(10);
  } // namespace

  bool PreviewEditController::dismissed() {
    if (std::exchange(m_noChosen, false)) {
      return false;
    }
    if (m_gate.cancel().refusal == editing::Refusal::SaveRunning) {
      m_question = QuestionState::Wanted; // closed while its save runs: no answer, it comes back
      return true;
    }
    m_leaving = false;
    m_stops = false; // a later leave is not the user's own stop
    // The changes are still unsaved, so each waiting request gives up, the page's own leave and Stop Editing too.
    for (auto& resume : std::exchange(m_resumes, {})) {
      DeferredCall::callLater(std::move(resume));
    }
    comeBack();
    refresh();
    return true;
  }

  void PreviewEditController::comeBack() {
    m_returnsUntil = std::chrono::steady_clock::now() + kReturns;
    m_takesKeyboard = true;
    if (m_slot.uncover) {
      m_slot.uncover();
    }
    if (m_view == nullptr) {
      m_hooks.showEditor();
    }
    // Another folder, or a filter that hides the file: it is opened anew, from the recent files when it was edited from
    // there. A file the preview still shows, from a column ahead, is left where it is though the list does not have it.
    if (!m_hooks.select(*m_file) && !m_aimedAt) {
      m_hooks.open(*m_file, m_fromRecent ? std::optional(Location::recent()) : std::nullopt);
    }
    m_hooks.frameNeeded();
  }

  bool PreviewEditController::leave(std::function<void()> resume) {
    if (!m_session) {
      return true;
    }
    requestLeave();
    if (!m_session) {
      return true; // nothing was unsaved: the editor closed at once
    }
    m_resumes.push_back(std::move(resume));
    return false;
  }

  void PreviewEditController::requestLeave() {
    if (!m_session) {
      return;
    }
    countTyped();
    if (!m_leaving) {
      settle();
      m_leaving = true;
      apply(m_gate.leave());
    }
  }
} // namespace luciole
