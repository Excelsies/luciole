#include "app/page/edit_recovery.h"
#include "app/page/preview_edit_controller.h"
#include "app/page/preview_edit_text.h"
#include "fs/background_job.h"
#include "fs/gio_ptr.h"
#include "fs/xdg_dirs.h"
#include "i18n/i18n.h"

#include <filesystem>
#include <glib.h>
#include <memory>
#include <utility>

// The saves that are not a plain replacement of the file that was opened: of a file that changed or went since, where
// nothing is written until the user says that it may be, and of a text whose engine failed, which goes to a new file.
namespace luciole {
  namespace {
    std::string shownName(const std::filesystem::path& path) {
      const GString name(g_filename_display_name(path.c_str()));
      return name.get();
    }
  } // namespace

  void PreviewEditController::changedUnderSave(const UserFileSaveResult& result) {
    // What could not be told is not replaced: a save over the revision that was opened finds it again.
    tellOf(
        {.missing = result.missing, .revision = result.missing ? UserFileIdentity{} : result.found.value_or(m_identity)}
    );
    const bool asking = m_gate.asking();
    apply(m_gate.saveFinished(std::unexpected(asking ? sentenceOnDisk(true) : saveSentence(result))));
    if (m_gate.asking()) {
      // The question about leaving is open: its Save, pressed again with this sentence shown, is the answer.
      m_agreed = m_told;
      if (!asking) {
        failed(sentenceOnDisk(true)); // a leave waited for this save
      }
      return;
    }
    m_replaceQuestion = QuestionState::Wanted;
    m_hooks.frameNeeded();
  }

  void PreviewEditController::tellOf(const OnDisk& found) { m_before = std::exchange(m_told, found); }

  std::string PreviewEditController::sentenceOnDisk(bool leaves) const {
    if (m_told->missing) {
      return i18n::tr(leaves ? "editing.engine.save-again-to-write" : "editing.engine.missing-sentence");
    }
    if (!m_before) {
      return i18n::tr(leaves ? "editing.engine.save-again-to-replace" : "editing.engine.replace-sentence");
    }
    if (m_before->missing) {
      return i18n::tr(
          leaves ? "editing.engine.save-again-to-replace-returned" : "editing.engine.replace-returned-sentence"
      );
    }
    return i18n::tr(leaves ? "editing.engine.save-again-to-replace-newer" : "editing.engine.replace-newer-sentence");
  }

  void PreviewEditController::updateQuestion() {
    if (!m_told || m_gate.saving()) {
      return; // the save tells what it finds
    }
    startUserFileRead(
        *m_file, 0, CancelToken{},
        [this, alive = std::weak_ptr<int>(m_alive),
         asked = *m_told](const std::expected<UserFileContent, FileError>& read) {
          if (alive.expired() || m_told != asked || m_gate.saving()) {
            return;
          }
          const OnDisk now{
              .missing = !read && read.error().kind == FileErrorKind::Missing,
              .revision = read ? read->identity : UserFileIdentity{}
          };
          if (now == asked || (!read && !now.missing)) {
            return;
          }
          tellOf(now);
          if (m_gate.asking()) {
            m_agreed = m_told;
            failed(sentenceOnDisk(true));
          } else if (std::exchange(m_replaceQuestion, QuestionState::Wanted) == QuestionState::Shown) {
            m_hooks.dismiss();
          }
          m_hooks.frameNeeded();
        }
    );
  }

  void PreviewEditController::askToReplace() {
    if (m_replaceQuestion != QuestionState::Wanted || !m_session || m_gate.asking() || !m_hooks.mayAsk()) {
      return;
    }
    const auto alive = std::weak_ptr<int>(m_alive);
    Question question{
        .name = m_name,
        .sentence = sentenceOnDisk(false),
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
                m_told.reset();
              }
            },
        .no = [] {},
        .replaces = true,
        .missing = m_told->missing,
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
    m_agreed = m_told;
    save();
  }

  void PreviewEditController::write(std::string bytes, const UserFileIdentity& revision) {
    startUserFileSave(
        *m_file, std::move(bytes), revision, m_saveToken,
        [this, alive = std::weak_ptr<int>(m_alive)](UserFileSaveResult saveResult) {
          if (!alive.expired()) {
            saved(std::move(saveResult));
          }
        }
    );
  }

  void PreviewEditController::writeAnew(std::string bytes) {
    startUserFileCreate(
        *m_file, std::move(bytes), m_fileMode, m_saveToken,
        [this, alive = std::weak_ptr<int>(m_alive)](UserFileSaveResult saveResult) {
          if (!alive.expired()) {
            saved(std::move(saveResult));
          }
        }
    );
  }

  void PreviewEditController::writeCopy(std::string bytes) {
    using Reply = std::expected<RescuedCopy, std::string>;
    runJob<Reply>(
        CancelToken{},
        [file = *m_file, bytes = std::move(bytes)] {
          return writeRescuedCopy(file, bytes, stateHome() / "luciole" / "rescued");
        },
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
          const auto& copy = **reply;
          m_notice = copy.notBeside.empty()
              ? i18n::tr("editing.engine.copy-saved", "name", shownName(copy.path.filename()))
              : i18n::tr("editing.engine.copy-saved-elsewhere", "path", shownName(copy.path), "reason", copy.notBeside);
          apply(m_gate.saveFinished(editing::SaveSucceeded{.changedSinceStart = m_session->modified()}));
        }
    );
  }
} // namespace luciole
