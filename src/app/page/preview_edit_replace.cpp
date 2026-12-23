#include "app/page/edit_recovery.h"
#include "app/page/preview_edit_controller.h"
#include "app/page/preview_edit_text.h"
#include "fs/background_job.h"
#include "i18n/i18n.h"

#include <memory>
#include <utility>

// The two saves that are not a plain replacement of the file that was opened: of a file that changed since, where
// nothing is written until the user says that it may be replaced, and of a text whose engine failed, which goes to a
// new file.
namespace luciole {
  void PreviewEditController::changedUnderSave() {
    if (m_gate.asking()) {
      // The question about leaving is open: its Save, pressed again with this sentence shown, is the answer.
      m_replaces = true;
      apply(m_gate.saveFinished(std::unexpected(i18n::tr("editing.engine.save-again-to-replace"))));
      return;
    }
    apply(m_gate.saveFinished(std::unexpected(i18n::tr("editing.save.changed-on-disk"))));
    if (m_gate.asking()) {
      m_replaces = true; // a leave waited for this save: its question shows the sentence
      failed(i18n::tr("editing.engine.save-again-to-replace"));
      return;
    }
    m_replaceQuestion = QuestionState::Wanted;
    m_hooks.frameNeeded();
  }

  void PreviewEditController::askToReplace() {
    if (m_replaceQuestion != QuestionState::Wanted || !m_session || m_gate.asking() || !m_hooks.mayAsk()) {
      return;
    }
    const auto alive = std::weak_ptr<int>(m_alive);
    Question question{
        .name = m_name,
        .sentence = i18n::tr("editing.engine.replace-sentence"),
        .save =
            [this, alive] {
              if (!alive.expired()) {
                replaceChanged();
              }
            },
        .closed =
            [this, alive] {
              if (!alive.expired() && m_replaceQuestion == QuestionState::Shown) {
                m_replaceQuestion = QuestionState::None;
              }
            },
        .no = [] {},
        .replaces = true,
    };
    if (m_hooks.ask(std::move(question))) {
      m_replaceQuestion = QuestionState::Shown;
    }
  }

  void PreviewEditController::replaceChanged() {
    if (std::exchange(m_replaceQuestion, QuestionState::None) != QuestionState::Shown) {
      return;
    }
    m_hooks.dismiss(); // the question goes, and with it the function that called
    m_replaces = true;
    save();
  }

  void PreviewEditController::write(std::string bytes) {
    startUserFileSave(
        *m_file, std::move(bytes), m_identity, m_saveToken,
        [this, alive = std::weak_ptr<int>(m_alive)](UserFileSaveResult saveResult) {
          if (!alive.expired()) {
            saved(std::move(saveResult));
          }
        }
    );
  }

  // The revision on disk now is the one replaced. One that changes again before the bytes are in place is asked about
  // again.
  void PreviewEditController::writeOver(std::string bytes) {
    startUserFileRead(
        *m_file, 0, m_saveToken,
        [this, alive = std::weak_ptr<int>(m_alive), bytes = std::move(bytes)](auto read) mutable {
          if (alive.expired()) {
            return;
          }
          if (!read) {
            saved({.status = UserFileSaveStatus::Failed, .identity = {}, .message = read.error().message});
            return;
          }
          m_identity = read->identity;
          write(std::move(bytes));
        }
    );
  }

  void PreviewEditController::writeCopy(std::string bytes) {
    using Reply = std::expected<std::string, std::string>;
    runJob<Reply>(
        CancelToken{}, [file = *m_file, bytes = std::move(bytes)] { return writeRescuedCopy(file, bytes); },
        [this, alive = std::weak_ptr<int>(m_alive)](JobResult<Reply> reply) {
          if (alive.expired() || !m_session) {
            return;
          }
          if (!reply || !*reply) {
            const auto& reason = reply ? reply->error() : reply.error().message;
            apply(m_gate.saveFinished(std::unexpected(i18n::tr("editing.engine.copy-failed", "reason", reason))));
            return;
          }
          m_session->saved(m_saveRevision);
          m_notice = i18n::tr("editing.engine.copy-saved", "name", **reply);
          apply(m_gate.saveFinished(editing::SaveSucceeded{.changedSinceStart = m_session->modified()}));
        }
    );
  }
} // namespace luciole
