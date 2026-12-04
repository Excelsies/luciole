#include "app/page/preview_edit_controller.h"
#include "app/page/preview_edit_text.h"

#include <memory>
#include <utility>

// The controller's save: the session's bytes go through the save layer, and the answer settles the gate.
namespace luciole {
  void PreviewEditController::save() {
    if (m_session) {
      settle();
      apply(m_gate.save());
    }
  }

  void PreviewEditController::startSave() {
    m_saveRevision = m_session->revision();
    auto bytes = m_session->fileBytes();
    if (!bytes) {
      // The text cannot be written as the file is: nothing was written, and the editor keeps the text.
      apply(m_gate.saveFinished(std::unexpected(std::move(bytes.error()))));
      return;
    }
    m_listed.value().saveStarted();
    m_saveToken = CancelToken{};
    m_savingShape = m_session->shape(*bytes);
    startUserFileSave(
        *m_file, std::move(*bytes), m_identity, m_saveToken,
        [this, alive = std::weak_ptr<int>(m_alive)](UserFileSaveResult saveResult) {
          if (!alive.expired()) {
            saved(std::move(saveResult));
          }
        }
    );
  }

  void PreviewEditController::saved(UserFileSaveResult result) {
    if (!m_session) {
      return;
    }
    if (result.status != UserFileSaveStatus::Saved && result.status != UserFileSaveStatus::SavedNotFlushed) {
      if (m_listed) {
        m_listed->saveRefused();
      }
      apply(m_gate.saveFinished(std::unexpected(saveSentence(result))));
      return;
    }
    if (result.identity) {
      m_identity = *result.identity;
      if (m_listed) {
        m_listed->saved(*result.identity);
      }
      if (!m_session->charset().empty()) {
        m_savedEncoding =
            SavedEncoding{.file = *m_file, .identity = *result.identity, .charset = std::string(m_session->charset())};
      }
    }
    m_session->saved(m_saveRevision);
    m_savedShape = m_savingShape;
    m_hooks.saved(*m_file);
    m_notice = saveSentence(result);
    apply(m_gate.saveFinished(editing::SaveSucceeded{.changedSinceStart = m_session->modified()}));
  }

  std::optional<PreviewEditController::SavedEncoding> PreviewEditController::takeSavedEncoding() {
    return std::exchange(m_savedEncoding, std::nullopt);
  }
} // namespace luciole
