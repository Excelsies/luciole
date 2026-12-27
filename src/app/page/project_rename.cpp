#include "app/page/project_rename.h"

#include "app/page/preview_edit_engine.h"
#include "app/page/preview_edit_text.h"
#include "app/page/project_files.h"
#include "core/deferred_call.h"
#include "fs/background_job.h"
#include "i18n/i18n.h"

#include <expected>
#include <utility>
#include <variant>

namespace luciole {
  namespace {
    // Blocking. The file's bytes when it still is the one that was searched and a save may replace it.
    std::expected<std::string, std::string>
    readAgain(const std::filesystem::path& root, const RenameFile& file, const CancelToken& token) {
      // Without links on the way, so it is a file of the project. What the path below leads to is another one unless
      // its identity is the same.
      if (projectFileIdentity(root, file.name) != file.identity) {
        return std::unexpected(i18n::tr("editing.rename.changed"));
      }
      auto read = readEngineFile(Location::fromPath((root / file.name).native()), token);
      if (!read) {
        return std::unexpected(std::move(read.error()));
      }
      if (read->identity != file.identity) {
        return std::unexpected(i18n::tr("editing.rename.changed"));
      }
      return std::move(read->bytes);
    }
  } // namespace

  ProjectRename::ProjectRename(
      std::filesystem::path program, Wanted wanted, std::function<void(const Told&)> told, std::function<void()> ended
  )
      : m_program(std::move(program)), m_wanted(std::move(wanted)), m_told(std::move(told)), m_ended(std::move(ended)) {
    DeferredCall::callLater([this, alive = std::weak_ptr<int>(m_alive)] {
      if (!alive.expired()) {
        next();
      }
    });
  }

  ProjectRename::~ProjectRename() { m_token.cancel(); }

  void ProjectRename::stop() {
    if (!m_stopped.empty()) {
      return;
    }
    m_stopped = i18n::tr("editing.rename.not-reached");
    m_token.cancel();
    if (std::exchange(m_asked, false)) {
      m_document.reset(); // with the answer, for which it could take as long as an engine may be silent
      DeferredCall::callLater([this, alive = std::weak_ptr<int>(m_alive)] {
        if (!alive.expired()) {
          next();
        }
      });
    }
  }

  void ProjectRename::next() {
    while (!m_stopped.empty() && m_at < m_wanted.files.size()) {
      if (!tell(false, m_stopped)) {
        return;
      }
    }
    if (m_at == m_wanted.files.size()) {
      // The engine may be what is calling, so it goes once it has returned.
      if (m_document) {
        DeferredCall::callLater([document = std::shared_ptr<incant::Document>(std::move(m_document))] {});
      }
      const auto ended = m_ended; // which may destroy this
      ended();
      return;
    }
    using Reply = std::expected<std::string, std::string>;
    runJob<Reply>(
        m_token,
        [root = m_wanted.root, file = m_wanted.files[m_at], token = m_token] { return readAgain(root, file, token); },
        [this, alive = std::weak_ptr<int>(m_alive)](JobResult<Reply> reply) {
          if (alive.expired()) {
            return;
          }
          if (!m_stopped.empty()) {
            next();
          } else if (!reply || !*reply) {
            goOn(false, reply ? std::move(reply->error()) : reply.error().message);
          } else {
            rewrite(std::move(**reply));
          }
        }
    );
  }

  void ProjectRename::rewrite(std::string bytes) {
    if (!m_document) {
      auto engine = incant::Engine::start(m_program);
      if (!engine) {
        m_stopped = i18n::tr("editing.rename.engine-failed", "reason", engine.error());
        next();
        return;
      }
      m_document = std::make_unique<incant::Document>(std::move(*engine));
    }
    m_asked = true;
    m_document->send(
        incant::request::rewrite(m_wanted.from, m_wanted.to, m_wanted.files[m_at].starts, std::move(bytes)),
        [this](incant::Reply reply) {
          m_asked = false;
          if (auto* content = std::get_if<incant::Content>(&reply)) {
            write(std::move(content->bytes));
            return;
          }
          if (m_document->stopped()) {
            m_stopped = i18n::tr("editing.rename.engine-failed", "reason", m_document->engine().reason());
          }
          const auto* const failure = std::get_if<incant::Failure>(&reply);
          if (!m_stopped.empty()) {
            next();
          } else {
            goOn(
                false,
                i18n::tr(
                    "editing.engine.edit-refused", "reason",
                    failure != nullptr ? failure->message : std::string("an answer of another kind")
                )
            );
          }
        }
    );
  }

  void ProjectRename::write(std::string bytes) {
    const auto& file = m_wanted.files[m_at];
    startUserFileSaveBelow(
        m_wanted.root, file.name, std::move(bytes), file.identity, m_token,
        [this, alive = std::weak_ptr<int>(m_alive)](const UserFileSaveResult& result) {
          if (!alive.expired()) {
            const bool changed =
                result.status == UserFileSaveStatus::Saved || result.status == UserFileSaveStatus::SavedNotFlushed;
            goOn(
                changed,
                result.status == UserFileSaveStatus::Cancelled           ? m_stopped
                    : result.status == UserFileSaveStatus::ChangedOnDisk ? i18n::tr("editing.rename.changed")
                                                                         : saveSentence(result)
            );
          }
        }
    );
  }

  bool ProjectRename::tell(bool changed, std::string remark) {
    const std::weak_ptr<int> alive = m_alive;
    const auto told = m_told; // which may destroy this
    told({.name = m_wanted.files[m_at++].name, .changed = changed, .remark = std::move(remark)});
    return !alive.expired();
  }

  void ProjectRename::goOn(bool changed, std::string remark) {
    if (tell(changed, std::move(remark))) {
      next();
    }
  }
} // namespace luciole
