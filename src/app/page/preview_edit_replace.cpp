#include "app/page/edit_recovery.h"
#include "app/page/preview_edit_controller.h"
#include "app/page/preview_edit_text.h"
#include "fs/background_job.h"
#include "fs/gio_ptr.h"
#include "fs/xdg_dirs.h"
#include "i18n/i18n.h"
#include "workbench/format.h"

#include <cstdlib>
#include <filesystem>
#include <format>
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

    // A path as a sentence names it: the file's name whole, and its folder with the home folder as ~, shortened in the
    // middle when it is long.
    std::string shownPlace(const std::filesystem::path& path) {
      constexpr std::size_t kFolderLength = 48;
      auto folder = path.parent_path();
      if (const char* home = std::getenv("HOME"); home != nullptr && *home != '\0') {
        const auto below = folder.lexically_relative(home);
        if (!below.empty() && *below.begin() != "..") {
          folder = below == "." ? std::filesystem::path("~") : "~" / below;
        }
      }
      return std::format(
          "{}/{}", workbench::middleEllipsis(shownName(folder), kFolderLength), shownName(path.filename())
      );
    }

    // `missing` first, so that it is read before what comes after it.
    std::string after(const std::string& missing, std::string sentence) {
      return missing.empty() ? sentence : std::format("{} {}", missing, sentence);
    }
  } // namespace

  void PreviewEditController::changedUnderSave(const UserFileSaveResult& result) {
    // What could not be told is not replaced: a save over the revision that was opened finds it again.
    tellOf(
        {.missing = result.missing, .revision = result.missing ? UserFileIdentity{} : result.found.value_or(m_identity)}
    );
    const bool asking = m_gate.asking();
    const auto leaving = sentenceOnDisk(true);
    const auto finished = m_gate.saveFinished(std::unexpected(asking ? leaving : saveSentence(result)));
    if (m_gate.asking()) {
      // The question about leaving is open: its Save, pressed again with this sentence shown, is the answer.
      m_agreed = m_replacing->told;
    } else {
      m_replacing->question = QuestionState::Wanted;
    }
    apply(finished);
    if (m_gate.asking() && !asking) {
      failed(leaving); // a leave waited for this save
    }
    // What is there may be another one soon, and the bar then says that.
    if (!m_refusal.empty()) {
      m_notice = std::exchange(m_refusal, {});
    }
    m_hooks.frameNeeded();
  }

  void PreviewEditController::tellOf(const OnDisk& found) {
    if (!m_replacing) {
      m_replacing.emplace(found);
    } else if (m_replacing->told != found) {
      m_replacing->before = std::exchange(m_replacing->told, found);
    }
  }

  std::string PreviewEditController::sentenceOnDisk(bool leaves) const {
    const auto& [told, before, question] = *m_replacing;
    if (told.missing) {
      return i18n::tr(leaves ? "editing.engine.save-again-to-write" : "editing.engine.missing-sentence");
    }
    if (!before) {
      return i18n::tr(leaves ? "editing.engine.save-again-to-replace" : "editing.engine.replace-sentence");
    }
    if (before->missing) {
      return i18n::tr(
          leaves ? "editing.engine.save-again-to-replace-returned" : "editing.engine.replace-returned-sentence"
      );
    }
    return i18n::tr(leaves ? "editing.engine.save-again-to-replace-newer" : "editing.engine.replace-newer-sentence");
  }

  void PreviewEditController::updateQuestion() {
    // A save tells what it finds, and one that only writes a new file asks nothing of the old one.
    if (!m_replacing || m_gate.saving() || m_session->savesCopy()) {
      return;
    }
    startUserFileLook(
        {.location = *m_file, .place = m_place},
        [this, alive = std::weak_ptr<int>(m_alive), asked = m_replacing->told](const UserFileSaveResult& look) {
          if (alive.expired()
              || !m_replacing
              || m_replacing->told != asked
              || m_gate.saving()
              || m_session->savesCopy()) {
            return;
          }
          if (look.status == UserFileSaveStatus::LeadsElsewhere) {
            withdrawQuestion(saveSentence(look));
            return;
          }
          const OnDisk now{.missing = look.missing, .revision = look.found.value_or(UserFileIdentity{})};
          if (now == asked || (!look.found && !look.missing)) {
            return;
          }
          tellOf(now);
          if (m_gate.asking()) {
            m_agreed = m_replacing->told;
            failed(sentenceOnDisk(true));
          } else if (std::exchange(m_replacing->question, QuestionState::Wanted) == QuestionState::Shown) {
            m_hooks.dismiss();
          }
          m_hooks.frameNeeded();
        }
    );
  }

  void PreviewEditController::withdrawQuestion(const std::string& sentence) {
    const bool shown = replaceQuestionShown();
    m_agreed.reset();
    m_replacing.reset();
    if (shown) {
      m_hooks.dismiss();
    }
    failed(sentence);
    refresh();
    m_hooks.frameNeeded();
  }

  void PreviewEditController::askToReplace() {
    if (!m_replacing
        || m_replacing->question != QuestionState::Wanted
        || !m_session
        || m_gate.asking()
        || !m_hooks.mayAsk()) {
      return;
    }
    if (m_session->savesCopy()) {
      m_replacing.reset(); // Save replaces nothing from now on
      return;
    }
    const auto alive = std::weak_ptr<int>(m_alive);
    Question question{
        .name = m_name,
        .sentence = sentenceOnDisk(false),
        .save =
            [this, alive, told = m_replacing->told] {
              if (!alive.expired()) {
                replaceChanged(told);
              }
            },
        .closed =
            [this, alive] {
              if (!alive.expired() && replaceQuestionShown()) {
                m_replacing.reset();
              }
            },
        .no = [] {},
        .replaces = true,
        .missing = m_replacing->told.missing,
    };
    if (m_hooks.ask(std::move(question)) && m_replacing) {
      m_replacing->question = QuestionState::Shown;
    }
  }

  void PreviewEditController::replaceChanged(const OnDisk& asked) {
    if (!replaceQuestionShown()) {
      return;
    }
    m_replacing->question = QuestionState::None;
    m_agreed = asked;  // a version heard of since is asked about again
    m_hooks.dismiss(); // the question goes, and with it the function that called
    if (!m_gate.asking()) {
      save();
      return;
    }
    // A leave waits: this answers its question too, which is not shown while the save runs.
    m_question = QuestionState::None;
    settle();
    apply(m_gate.answer(editing::Answer::Save));
  }

  void PreviewEditController::write(std::string bytes, const UserFileIdentity& revision) {
    startUserFileSave(
        {.location = *m_file, .place = m_place}, std::move(bytes), revision, m_saveToken,
        [this, alive = std::weak_ptr<int>(m_alive)](UserFileSaveResult saveResult) {
          if (!alive.expired()) {
            saved(std::move(saveResult));
          }
        }
    );
  }

  void PreviewEditController::writeAnew(std::string bytes) {
    startUserFileCreate(
        {.location = *m_file, .place = m_place}, std::move(bytes), m_fileMode, m_saveToken,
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
          const auto name = shownName(copy.path.filename());
          const auto path = shownPlace(copy.path);
          const auto missing = m_session->missingFromBytes();
          m_copied = Copied{
              .revision = m_saveRevision,
              .notice = after(
                  missing,
                  copy.notBeside.empty()
                      ? i18n::tr("editing.engine.copy-saved", "name", name)
                      : i18n::tr("editing.engine.copy-saved-elsewhere", "path", path, "reason", copy.notBeside)
              ),
              .leaving = after(
                  missing,
                  copy.notBeside.empty()
                      ? i18n::tr("editing.engine.copy-saved-leaving", "name", name)
                      : i18n::tr("editing.engine.copy-saved-elsewhere-leaving", "path", path, "reason", copy.notBeside)
              ),
          };
          m_notice = m_copied->notice;
          if (!tellsOfLost(m_remark)) {
            m_remark.clear(); // what it said of the failure would hide where the copy is
          }
          if (m_gate.asking() || m_gate.pending() > 0) {
            m_copied->asked = true;
            // The editor stays until the user has read where the text is: Save, pressed again, goes on.
            apply(m_gate.saveFinished(std::unexpected(m_copied->leaving)));
          } else {
            apply(m_gate.saveFinished(editing::SaveSucceeded{.changedSinceStart = m_session->modified()}));
          }
        }
    );
  }
} // namespace luciole
