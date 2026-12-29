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
    m_refusal.clear();
    if (copyWritten()) {
      m_notice = m_copied->notice;
      m_copied->asked = false;
      apply(m_gate.saveFinished(editing::SaveSucceeded{}));
      return;
    }
    m_session->requestSave([this, alive = std::weak_ptr<int>(m_alive), agreed = std::exchange(m_agreed, std::nullopt),
                            said = closedQuestionSentence()](PreviewEditSession::SaveBytes save) {
      if (!alive.expired()) {
        m_saveRevision = save.revision;
        m_saveRemark = std::move(save.remark);
        saveBytes(std::move(save.bytes), agreed, said);
      }
    });
  }

  void PreviewEditController::saveBytes(
      std::expected<std::string, std::string> bytes, const std::optional<OnDisk>& agreed, const std::string& said
  ) {
    if (!bytes) {
      // The text cannot be written as the file is: nothing was written, and the editor keeps the text.
      m_replacing.reset();
      // When the engine stopped or failed under this save, Save does another thing from now on, and that is said.
      auto now = closedQuestionSentence();
      apply(m_gate.saveFinished(std::unexpected(now.empty() || now == said ? std::move(bytes.error()) : now)));
      return;
    }
    if (m_session->savesCopy()) {
      writeCopy(std::move(*bytes));
      return;
    }
    m_listed.value().saveStarted();
    m_saveToken = CancelToken{};
    m_savingShape = m_session->shape(*bytes);
    if (agreed && agreed->missing) {
      writeAnew(std::move(*bytes));
    } else {
      write(std::move(*bytes), agreed ? agreed->revision : m_identity);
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
      if (m_session->savesCopy()) {
        // The engine stopped or failed under this save: what Save does from now on is said, not what went wrong.
        m_replacing.reset();
        apply(m_gate.saveFinished(std::unexpected(closedQuestionSentence())));
        return;
      }
      if (result.status == UserFileSaveStatus::ChangedOnDisk && m_session->mayReplaceChanged()) {
        changedUnderSave(result);
        return;
      }
      m_replacing.reset();
      apply(m_gate.saveFinished(std::unexpected(saveSentence(result))));
      return;
    }
    m_replacing.reset();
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
    m_fileShape = m_savingShape;
    m_hooks.saved(*m_file);
    m_notice = saveSentence(result);
    if (m_notice.empty()) {
      m_notice = std::exchange(m_saveRemark, {});
    }
    countTyped();
    apply(m_gate.saveFinished(editing::SaveSucceeded{.changedSinceStart = m_session->modified() || typedHere()}));
    // A question that stays for newer typing tells no more of the file that was there before.
    if (m_session && m_gate.asking()) {
      failed(closedQuestionSentence());
    }
  }

  std::optional<PreviewEditController::SavedEncoding> PreviewEditController::takeSavedEncoding() {
    return std::exchange(m_savedEncoding, std::nullopt);
  }
} // namespace luciole
