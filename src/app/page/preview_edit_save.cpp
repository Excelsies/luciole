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
    m_replaced.reset();
    if (!std::exchange(m_replaces, false)) {
      requestSave();
      return;
    }
    // What is on disk as the user answers is what the answer is for, and not what it may be once the bytes are there.
    m_saveToken = CancelToken{};
    startUserFileRead(*m_file, 0, m_saveToken, [this, alive = std::weak_ptr<int>(m_alive)](auto read) {
      if (!alive.expired()) {
        m_replaced = std::move(read);
        requestSave();
      }
    });
  }

  void PreviewEditController::requestSave() {
    m_session->requestSave([this, alive = std::weak_ptr<int>(m_alive)](PreviewEditSession::SaveBytes save) {
      if (!alive.expired()) {
        m_saveRevision = save.revision;
        m_saveRemark = std::move(save.remark);
        saveBytes(std::move(save.bytes));
      }
    });
  }

  void PreviewEditController::saveBytes(std::expected<std::string, std::string> bytes) {
    const auto replaced = std::exchange(m_replaced, std::nullopt);
    if (!bytes) {
      // The text cannot be written as the file is: nothing was written, and the editor keeps the text.
      apply(m_gate.saveFinished(std::unexpected(std::move(bytes.error()))));
      return;
    }
    if (m_session->savesCopy()) {
      writeCopy(std::move(*bytes));
      return;
    }
    m_listed.value().saveStarted();
    m_saveToken = CancelToken{};
    m_savingShape = m_session->shape(*bytes);
    if (replaced) {
      writeOver(*replaced, std::move(*bytes));
    } else {
      write(std::move(*bytes));
    }
  }

  void PreviewEditController::saved(UserFileSaveResult result) {
    if (!m_session) {
      return;
    }
    if (result.status != UserFileSaveStatus::Saved && result.status != UserFileSaveStatus::SavedNotFlushed) {
      if (m_listed) {
        m_listed->saveRefused();
      }
      if (result.status == UserFileSaveStatus::ChangedOnDisk && m_session->mayReplaceChanged()) {
        changedUnderSave(result);
        return;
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
    if (m_notice.empty()) {
      m_notice = std::exchange(m_saveRemark, {});
    }
    apply(m_gate.saveFinished(editing::SaveSucceeded{.changedSinceStart = m_session->modified()}));
  }

  std::optional<PreviewEditController::SavedEncoding> PreviewEditController::takeSavedEncoding() {
    return std::exchange(m_savedEncoding, std::nullopt);
  }
} // namespace luciole
